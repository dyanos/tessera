import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path


def inputs(check):
    square = """
def square(a: &Tensor<Float, :_m, :_n>): Bool
    requires extent(a, 0) == extent(a, 1)
    ensures result and extent(a, 0) == extent(a, 1)
{ return true; }
"""
    check("square", square, "verified", "verified: square")
    independent = square.replace("requires extent(a, 0) == extent(a, 1)", "")
    log = check("independent", independent, "counterexample", "square.*may return")
    dims = re.findall(r"extent\(a, [01]\) = (\d+)", log)
    if len(dims) != 2 or dims[0] == dims[1]:
        raise AssertionError(f"missing rectangular counterexample\n{log}")
    check("square_wrap", square, "verified", "verified: square", flags=["--verify-wrap"])
    check("independent_wrap", independent, "counterexample", "square.*may return",
          flags=["--verify-wrap"])
    check("shared", """
def shared(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Int
    ensures extent(a, 1) == extent(b, 0)
    ensures extent(a, 0) >= 0 and extent(b, 1) >= 0
{ return 0; }
""", "verified", "verified: shared")
    check("zero_possible", """
def nonempty(a: &Tensor<Float, :_m>): Int
    ensures extent(a, 0) > 0
{ return 0; }
""", "counterexample", r"extent\(a, 0\) = 0")
    check("isolated", """
def one(a: &Tensor<Float, :_m>): Int
    requires extent(a, 0) == 3
    ensures extent(a, 0) == 3
{ return 0; }
def two(a: &Tensor<Float, :_m>): Int
    ensures extent(a, 0) == 3
{ return 0; }
""", "counterexample", "two.*may return", absent=["verified: two"])
    check("contradiction", square.replace("ensures", "requires extent(a, 0) != extent(a, 1)\n    ensures"),
          "rejected", "contradict")
    check("fixed", """
def width(a: &Tensor<Double, 2, 5>): Long
    ensures result == extent(a, 1)
{ return 5; }
""", "verified", "verified: width")
    for name, expr in [
        ("negative_axis", "extent(a, -1)"),
        ("large_axis", "extent(a, 2)"),
        ("huge_axis", "extent(a, 18446744073709551616)"),
        ("variable_axis", "extent(a, i)"),
        ("bad_tensor", "extent(i, 0)"),
        ("arity", "extent(a)"),
        ("extra_axis", "extent(a, 0, 1)"),
        ("bad_result", "extent(result, 0)"),
    ]:
        check(name, f"""
def bad(a: &Tensor<Double, 2, 3>, i: Int): Int
    ensures {expr} >= 0
{{ return i; }}
""", "type-error", "extent")
    check("mutable", """
def bad(a: &mut Tensor<Float, 2>): Int
    ensures extent(a, 0) == 2
{ return 1; }
""", "type-error", "extent.*(immutable|mutable|read-only)")
    check("runtime_extent", """
def bad(a: &Tensor<Float, 2>): Long { return extent(a, 0); }
""", "type-error", "extent.*contract")
    check("rank_zero", """
def bad(a: &Tensor<Float, 0>): Int ensures extent(a, 0) == 0 { return 1; }
""", "type-error", "extent.*rank 0")
    check("extent_global", """
val x = new Tensor<Float, 2>;
def bad(): Int ensures extent(x, 0) == 2 { return 1; }
""", "type-error", "extent.*parameter")
    check("extent_overloaded", """
def bad(a: &Tensor<Float, 2>): Int ensures extent(a, 0) == 2 { return 1; }
def bad(a: Int): Int { return a; }
""", "type-error", "extent.*direct")
    check("extent_on_expression", """
def bad(a: &Tensor<Float, 2, 3>): Int ensures extent(transpose(a), 0) == 3 { return 1; }
""", "type-error", "extent.*parameter")
    check("axis_maximum", """
def impossible(a: &Tensor<Double, :_m>): Int
    requires extent(a, 0) > 576460752303423488
{ return 0; }
""", "rejected", "contradict")
    check("axis_at_limit", """
def atLimit(a: &Tensor<Double, :_m>): Int
    requires extent(a, 0) == 576460752303423488
    ensures extent(a, 0) > 0
{ return 0; }
""", "verified", "verified: atLimit")
    capacity = """
def capacity(a: &Tensor<Double, 3, :_n, 2>): Int
    requires extent(a, 1) == 96076792050570581
    ensures extent(a, 1) > 0
{ return 0; }
"""
    for mode, flags in [("math", []), ("wrap", ["--verify-wrap"])]:
        check("capacity_" + mode, capacity, "verified", "verified: capacity", flags=flags)
        check("capacity_exceeded_" + mode, capacity.replace("70581", "70582"),
              "rejected", "contradict", flags=flags)
    check("oversized_fixed", """
def impossible(a: &Tensor<Double, 1073741824, 1073741824>): Int
    ensures extent(a, 0) > 0
{ return 1; }
""", "rejected", "allocation limit", absent=["verified: impossible"])
    check("capacity_empty_axis", """
def empty(a: &Tensor<Double, 0, :_m>): Int
    requires extent(a, 1) == 576460752303423488
    ensures extent(a, 0) == 0
{ return 0; }
""", "verified", "verified: empty")
    check("user_extent", """
def extent(x: Int, i: Int): Int ensures result == x { return x; }
def ordinary(x: Int): Int ensures result == extent(x, 0) { return x; }
""", "verified", "verified: ordinary")


def returns(check):
    branch = """
def flip(a: &Tensor<Double, 2, 3>, choose: Bool): Tensor<Double, 3, 2>
    ensures extent(result, 0) == extent(a, 1)
    ensures extent(result, 1) == extent(a, 0)
{
    if (choose) { return transpose(a); }
    return a + 0;
}
"""
    check("bad_branch", branch, "counterexample", "choose = false", absent=["verified: flip"])
    check("unreachable_branch", branch.replace("ensures", "requires choose\n    ensures", 1),
          "verified", "verified: flip")
    check("local", branch.replace("return a + 0;", "val b = transpose(a); return b;"),
          "verified", "verified: flip")
    check("if_expression", branch.replace(
        "if (choose) { return transpose(a); }\n    return a + 0;",
        "return if (choose) { transpose(a) } else { a + 0 };"),
          "counterexample", "choose = false")
    check("rank", """
def rankBug(a: &Tensor<Float, 2>): Tensor<Float, 2, 2>
    ensures extent(result, 0) == 2
{ return a + 0; }
""", "rejected", "shape: .*rank")
    check("shadow", """
def shadow(a: &Tensor<Double, 2, 3>): Int
    ensures extent(a, 0) == 3
{
    val a = new Tensor<Double, 3, 2>(0.0);
    return 1;
}
""", "counterexample", "shadow.*may return")
    allocation = """
def allocate(n: Int): Tensor<Double, 2, 3>
    requires n > 0 and n <= 100
    ensures extent(result, 0) == n
    ensures extent(result, 1) == 3
{
    var k = n;
    val a = new Tensor<Double, k, 3>(0.0);
    k = 1;
    return a + 0;
}
"""
    check("allocation_snapshot", allocation, "verified", "verified: allocate")
    check("allocation_changed", allocation.replace("== n", "== 1"), "counterexample",
          "allocate.*may return")
    check("allocation_invalid", allocation.replace("n > 0", "n >= 0"), "counterexample",
          "shape: .*positive")
    check("replacement", """
def replaced(): Tensor<Double, 2, 3>
    ensures extent(result, 0) == 2
{
    var a = new Tensor<Double, 2, 3>(0.0);
    val b = new Tensor<Double, 3, 2>(0.0);
    a = <- b;
    return a + 0;
}
""", "counterexample", "replaced.*may return")
    check("unknown", """
def opaque(a: &Tensor<Double, 2, 3>): Tensor<Double, 2>
    ensures extent(result, 0) == 2
{ return sum(a, 1); }
""", "inconclusive", "inconclusive", absent=["verified: opaque"])
    conditional = """
def conditional(a: &Tensor<Double, 2, 3>, yes: Bool): Tensor<Double, 2>
    requires yes
    ensures extent(result, 0) == 2
{ return if (yes) { a[:, 1] } else { sum(a, 1) }; }
"""
    check("inactive_else", conditional, "verified", "verified: conditional")
    check("inactive_then", conditional.replace("if (yes) { a[:, 1] } else { sum(a, 1) }",
          "if (!yes) { sum(a, 1) } else { a[:, 1] }"), "verified", "verified: conditional")
    check("reachable_unknown", conditional.replace("requires yes", ""), "inconclusive",
          "inconclusive.*sum", absent=["verified: conditional"])


def calls(check):
    nested = """
def flip(a: &Tensor<Double, :_m, :_n>): Tensor<Double, :_n, :_m>
    requires extent(a, 0) > 0
    ensures extent(result, 0) == extent(a, 1)
    ensures extent(result, 1) == extent(a, 0)
{ return transpose(a); }
def twice(a: &Tensor<Double, :_x, :_y>): Tensor<Double, :_x, :_y>
    requires extent(a, 0) > 0 and extent(a, 1) > 0
    ensures extent(result, 0) == extent(a, 0)
    ensures extent(result, 1) == extent(a, 1)
{
    val t = flip(&a);
    return flip(&t);
}
"""
    check("nested", nested, "verified", "verified: twice")
    check("precondition", nested.replace(" and extent(a, 1) > 0", ""), "counterexample",
          "may violate the requirement", absent=["verified: twice"])
    plain = """
def transform(a: &Tensor<Double, 2, 3>): Tensor<Double, 3, 2>
    ensures extent(result, 0) == extent(a, 1)
{ return transpose(a); }
def client(a: &Tensor<Double, 2, 3>): Tensor<Double, 3, 2>
    ensures extent(result, 0) == 3
{ return transform(&a); }
"""
    check("modular", plain, "verified", "verified: client")
    check("broken_callee", plain.replace("transpose(a)", "a + 0"), "counterexample",
          "transform.*may return", absent=["verified: transform", "verified: client"])
    check("missing_post", plain.replace("ensures extent(result, 0) == extent(a, 1)", ""),
          "counterexample", "client.*may return", absent=["verified: client"])
    check("wrong_fixed_arg", plain.replace("client(a: &Tensor<Double, 2, 3>", "client(a: &Tensor<Double, 3, 2>"),
          "rejected", "shape: .*argument")
    check("from_unannotated", """
def square(a: &Tensor<Float, :_m, :_n>): Int
    requires extent(a, 0) == extent(a, 1)
{ return 1; }
def main(): Int {
    val a = new Tensor<Float, 3, 2>(0.0);
    return square(&a);
}
""", "rejected", "may violate the requirement")
    guarded = """
def combine(a: &Tensor<Float, :_m>, b: &Tensor<Float, :_m>): Int
    ensures extent(a, 0) == extent(b, 0)
{ return 1; }
def caller(a: &Tensor<Float, :_x>, b: &Tensor<Float, :_y>): Int
    requires extent(a, 0) == extent(b, 0)
{ return combine(&a, &b); }
"""
    check("guard_proved", guarded, "verified", "verified: caller")
    check("guard_unproved", guarded.replace("requires extent(a, 0) == extent(b, 0)", ""),
          "counterexample", "shape: .*guard")
    check("scalar_scope", """
def identity(n: Int): Int ensures result == n { return n; }
def rows(a: &Tensor<Double, 2>): Int ensures result == extent(a, 0) { return identity(2); }
def unrelated(): Int { val values = [1, 2]; return identity(1); }
""", "verified", "verified: rows", allow_notes=True, absent=["inconclusive"])
    scalar = """
def identity(n: Long): Long ensures result == n { return n; }
def passing(a: &Tensor<Double, 2>, k: Long): Long
    requires identity(k) == extent(a, 0)
    ensures result == extent(a, 0)
{ return identity(k); }
"""
    check("scalar_in_clause", scalar, "verified", "verified: passing")
    check("scalar_in_clause_bad", scalar.replace("return identity(k);", "return identity(1);"),
          "counterexample", "passing.*may return", absent=["verified: passing", "inconclusive"])
    local = """
def scoped(a: &Tensor<Double, 2>, b: Long): Long [%
    requires extent(a, 0) == b
    def plus(n: Long): Long = n + 1
    ensures result == plus(b)
%] { return b + 1; }
"""
    check("local_spec", local, "verified", "verified: scoped", absent=["unconstrained"])
    check("local_spec_bad", local.replace("return b + 1", "return b + 2"), "counterexample",
          "scoped.*may return", absent=["inconclusive", "verified: scoped"])
    printed = """
def rows(a: &Tensor<Double, 2>, k: Int): Int
    requires extent(a, 0) == k
    ensures result == k
{ return 2; }
def main(): Int {
    val a = new Tensor<Double, 2>;
    println(rows(&a, 2));
    return 0;
}
"""
    check("print_call", printed, "verified", "verified: main")
    check("print_error", printed.replace("rows(&a, 2)", "rows(&a, 3)"), "rejected", "may violate")


def safety(check):
    params = ", ".join(f"b{i}: Bool" for i in range(9))
    branches = "\n".join(f"if (b{i}) {{ x = {i}; }}" for i in range(9))
    check("path_limit", f"""
def many(a: &Tensor<Double, 2>, {params}): Int
    ensures result == extent(a, 0)
{{
    var x = 2;
    {branches}
    return x;
}}
""", "inconclusive", "256 live paths", absent=["verified: many"])
    check("sibling_paths", """
def branch(a: &Tensor<Float, :_m>, choose: Bool): Int
    requires extent(a, 0) == 2
    ensures result == extent(a, 0)
{
    if (choose) { return 2; }
    return 3;
}
""", "counterexample", "choose = false", absent=["verified: branch"])
    check("solver_scope", """
def first(a: &Tensor<Float, :_m>): Int
    requires extent(a, 0) == 2
    ensures result == extent(a, 0)
{ return 2; }
def second(a: &Tensor<Float, :_m>): Int
    requires extent(a, 0) == 3
    ensures result == extent(a, 0)
{ return 2; }
""", "counterexample", "second.*may return", absent=["contradict", "verified: second"])
    check("fallthrough", """
def fall(a: &Tensor<Double, 2>, flag: Bool): Int
    ensures result == extent(a, 0)
{
    if (flag) { return 2; }
    2;
}
""", "counterexample", "flag = false", absent=["verified: fall"])
    check("loop_exit", """
def early(a: &Tensor<Double, 2>): Int
    ensures result == extent(a, 0)
{
    val xs = [1, 2];
    for (x <- xs) { return 0; }
    return 2;
}
""", "inconclusive", "inconclusive", absent=["verified: early"])
    check("scalar_dependency", """
def width(): Int ensures result == 3 { return 2; }
def relay(): Int ensures result == 3 { return width(); }
def wrap(): Tensor<Double, 3> ensures extent(result, 0) == 3 {
    val n = relay();
    return new Tensor<Double, n>(0.0);
}
""", "counterexample", "width.*may return", absent=["verified: wrap", "verified: relay"])
    check("indirect", """
def only(a: &Tensor<Double, 2>, k: Int): Int requires extent(a, 0) == k { return 1; }
def main(): Int {
    val a = new Tensor<Double, 2>;
    val alias = only;
    return alias(&a, 3);
}
""", "type-error", "must be called directly")
    check("untrusted", """
import shapehelper
def main(): Int {
    val a = new Tensor<Double, 2>;
    return otherWidth(&a);
}
""", "inconclusive", "inconclusive.*otherWidth", absent=["verified: main"],
          module="def otherWidth(a: &Tensor<Double, 2>): Int ensures result == extent(a, 0) { return 0; }")
    for name, body in [
        ("short_circuit", "val y = flag and change(&mut n);"),
        ("if_side_effect", "val y = if (flag) { n = 3; 1 } else { 0 };"),
        ("block_side_effect", "val y = { n = 3; 1 };"),
    ]:
        check(name, f"""
def change(p: &mut Int): Bool {{ p = 3; return true; }}
def stale(flag: Bool): Tensor<Double, 2> ensures extent(result, 0) == 2 {{
    var n = 2;
    {body}
    return new Tensor<Double, n>(0.0);
}}
""", "inconclusive", "inconclusive", absent=["verified: stale"])
    check("shape_mutation", """
def changed(flag: Bool): Tensor<Double, 4, 5> ensures extent(result, 0) == 4 {
    var x = new Tensor<Double, 4, 5>;
    if (flag) { val y = new Tensor<Double, 2, 5>; x = <- y; }
    return x + 0;
}
""", "counterexample", "flag = true")
    check("implicit_slice", """
def row(a: &Tensor<Double, 4, 3>): Tensor<Double, 3>
    ensures extent(result, 0) == 3
{ return a[1]; }
""", "verified", "verified: row")
    huge = """
def oversized(a: &Tensor<Double, :_m, :_k>, b: &Tensor<Double, :_k, :_n>): Tensor<Double, :_m, :_n>
    requires extent(a, 0) == 1073741824 and extent(b, 1) == 1073741824 and extent(a, 1) == 1
    ensures extent(result, 0) == extent(a, 0)
{ return a @ b; }
"""
    check("allocation_gate", huge, "inconclusive", "--experimental-verify-shapes")
    check("allocation_overflow", huge, "counterexample", "matmul.*allocation limit", True)
    check("allocation_boundary", huge.replace("extent(a, 0) == 1073741824", "extent(a, 0) == 536870912"),
          "verified", "verified: oversized")
    product = """
def bounded(a: &Tensor<Double, :_m, :_n>): Int
    requires extent(a, 0) * extent(a, 1) == 6
    ensures extent(a, 0) <= 6 and extent(a, 1) <= 6
{ return 0; }
"""
    check("product_gate", product, "inconclusive", "--experimental-verify-shapes")
    check("product_bound", product, "verified", "verified: bounded", True)
    check("product_zero", product.replace("== 6", "== 0"), "counterexample", "bounded.*may return", True)
    check("product_disjunction", product.replace("== 6", "== 6 or extent(a, 0) == 7"),
          "counterexample", "bounded.*may return", True)
    indirect = "[% def area(x: Long, y: Long): Long = x * y %]\n" + product.replace(
        "extent(a, 0) * extent(a, 1)", "area(extent(a, 0), extent(a, 1))")
    check("product_helper_gate", indirect, "inconclusive", "--experimental-verify-shapes")
    check("product_helper", indirect, "verified", "verified: bounded", True)
    check("constant_factor", """
def even(a: &Tensor<Double, :_m>): Int
    requires 2 * extent(a, 0) == 6
    ensures extent(a, 0) == 3
{ return 0; }
""", "verified", "verified: even")
    division = """
def ratio(a: &Tensor<Float, :_m, :_n>): Int
    requires extent(a, 1) > 0
    ensures extent(a, 0) / extent(a, 1) >= 0
{ return 0; }
"""
    check("division_gate", division, "inconclusive", "--experimental-verify-shapes")
    check("division", division, "verified", "verified: ratio", True)
    check("divide_zero", division.replace("requires extent(a, 1) > 0", ""),
          "counterexample", "possible division by zero", True)
    check("product_reverse", product.replace("extent(a, 0) * extent(a, 1) == 6",
          "6 == extent(a, 0) * extent(a, 1)"), "verified", "verified: bounded", True)
    check("wrap_product", """
def wrapped(a: &Tensor<Double, :_m>, b: &Tensor<Double, :_n>): Int
    requires extent(a, 0) == 4294967296 and extent(b, 0) == 4294967296
    ensures extent(a, 0) * extent(b, 0) == 0
{ return 0; }
""", "verified", "verified: wrapped", True, flags=["--verify-wrap"])
    check("wrap_allocation", """
def overflow(n: Long): Tensor<Double, 1, 1>
    requires n == 4294967296
    ensures extent(result, 0) == n
{ return new Tensor<Double, n, n>; }
""", "counterexample", "constructor.*allocation limit", True, flags=["--verify-wrap"])


def runtime(check, compiler, work):
    example = Path(__file__).resolve().parents[1] / "examples" / "tensor_shape_contracts.csec"
    packing = example.with_name("tensor_shape_reshape.csec")
    reshape = packing.read_text(encoding="utf-8")
    check("example_reshape_disabled", reshape, "inconclusive", "--experimental-verify-shapes",
          absent=["verified: packSix", "verified: main"])
    check("example_reshape_enabled", reshape, "verified", "verified: packSix", True)
    check("example_reshape_type", reshape.replace("reshape(a, 3, 2)", "reshape(a, 3, 3)"),
          "type-error", "tensor return: expected size 2", True)
    bad_shape = reshape.replace("3, 2", "3, 3").replace("extent(result, 1) == 2", "extent(result, 1) == 3")
    check("example_reshape_bad", bad_shape,
          "counterexample", "shape: reshape may change", True, absent=["verified: packSix", "verified: main"])
    subprocess.run([compiler, "--run", packing], check=True, capture_output=True, timeout=30)
    good = example.read_text(encoding="utf-8")
    bad = good.replace("product(3, 3)", "product(3, 4)")
    check("example", good, "verified", "verified: main")
    check("example_bad", bad, "rejected", "may violate the requirement", absent=["verified: main"])
    for name, code, status in [("example", good, 0), ("example_bad", bad, 1)]:
        path = Path(work) / (name + ".csec")
        ir = path.with_suffix(".ll")
        path.write_text(code, encoding="utf-8")
        subprocess.run([compiler, "--emit-ir", path, "-o", ir], check=True, capture_output=True, timeout=30)
        text = ir.read_text(encoding="utf-8")
        if "tensor.axis.fail:" not in text or "@extent(" in text:
            raise AssertionError(f"Unexpected guard or contract code generated in {name}")
        result = subprocess.run([compiler, "--run-ir", ir], capture_output=True, text=True,
                                errors="replace", timeout=30)
        log = result.stdout + result.stderr
        if result.returncode != status or (status and not re.search(r"multiply .*:_k.*= 3, .* = 4", log)):
            raise AssertionError(f"Runtime guard for {name}: {result.returncode}\n{log}")
    for flag in ["--experimental-verify-shapes", "--verify-stats"]:
        result = subprocess.run([compiler, "--emit-ir", flag, example, "-o", Path(work) / "disabled.ll"],
                                capture_output=True, text=True, errors="replace", timeout=30)
        if result.returncode != 1 or "require --verify" not in result.stdout + result.stderr:
            raise AssertionError(f"Expected {flag} to require --verify")


def stats(check, compiler, work):
    source = """
def width(a: &Tensor<Float, :_m, 4>, n: Long): Long
    requires extent(a, 0) == n
    ensures result == extent(a, 0)
    ensures extent(a, 1) == 4
{ return n; }
"""
    check("no_stats", source, "verified", "verified: width", absent=["verify-stats:"])
    log = check("stats", source, "verified", "verified: width", flags=["--verify-stats"])
    fields = dict(re.findall(r"(\w+)=(\S+)", log.split("verify-stats:")[-1]))
    if (int(fields["queries"]) <= 0 or int(fields["simplified"]) <= 0 or int(fields["unknown"])
            or not fields["z3"] or not int(fields["verify_us"]) >= int(fields["solver_us"]) >= 0
            or int(fields["type_us"]) < 0 or int(fields["timeout_ms"]) <= 0):
        raise AssertionError(log)
    path = Path(work) / "timeout.csec"
    path.write_text("""
def division(a: &Tensor<Double, :_m, :_n>): Int
    requires extent(a, 1) > 0
    ensures extent(a, 0) / extent(a, 1) >= 0
{ return 0; }
def main(): Int { return 0; }
""", encoding="utf-8")
    result = subprocess.run([compiler, "--verify-wrap", "--verify-stats", "--verify-timeout", "1",
                             "--experimental-verify-shapes", path], capture_output=True,
                            text=True, errors="replace", timeout=30)
    log = result.stdout + result.stderr
    fields = dict(re.findall(r"(\w+)=(\S+)", log.split("verify-stats:")[-1]))
    if int(fields["timeout_ms"]) != 1:
        raise AssertionError(log)
    if int(fields["unknown"]):
        if result.returncode != 1 or "inconclusive" not in log or "verified: division" in log or "counterexample:" in log:
            raise AssertionError(log)
        if re.search(r"\((timeout|canceled)\)", log) and not int(fields["timeouts"]):
            raise AssertionError(log)
    elif result.returncode or "verified: division" not in log:
        raise AssertionError(log)


def benchmark(compiler, work):
    from benchmark_tensor_shapes import summarize, verdict
    sample = {"type_us": 1, "verify_us": 2, "solver_us": 1, "queries": 1, "unknown": 0,
              "timeouts": 0, "timeout_ms": 10, "simplified": 0, "z3": "test"}
    if verdict(1, "shape: inconclusive in 'probe'", sample) != "inconclusive":
        raise AssertionError("unsupported proof was not classified")
    if verdict(1, "Type error: invalid rank", {}) != "type_error":
        raise AssertionError("type error was not classified")
    timeout = verdict(1, "solver could not decide (timeout)", dict(sample, unknown=1, timeouts=1))
    summary = summarize([dict(sample, status="proved"), dict(sample, status=timeout, verify_us=8)])
    if (summary["timeout_rate"] != 0.5 or summary["verify_us"]["n"] != 2
            or summary["verify_us"]["median"] != 5 or summary["verify_us"]["p95"] != 8):
        raise AssertionError(summary)
    output = Path(work) / "comparison.json"
    script = Path(__file__).with_name("benchmark_tensor_shapes.py")
    subprocess.run([sys.executable, "-B", script, compiler, "--family", "axes", "--family", "scalar_axes",
                    "--warmups", "0", "--repeats", "1", "--output", output], check=True, timeout=90)
    report = json.loads(output.read_text(encoding="utf-8"))
    observed = {(c["family"], c["level"], c["samples"][0]["status"]) for c in report["cases"]}
    expected = {(family, n, outcome) for family in ["axes", "scalar_axes"]
                for n in [1, 4, 8] for outcome in ["proved", "counterexample"]}
    if report["failures"] or observed != expected:
        raise AssertionError(observed)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--group", choices=["inputs", "returns", "calls", "safety", "operations", "stats", "runtime", "benchmark"])
    args = parser.parse_args()
    compiler = args.compiler.resolve()
    cases = set()
    with tempfile.TemporaryDirectory() as work:
        def check(name, source, outcome, pattern, experimental=False, *, flags=(), absent=(), module=None,
                  allow_notes=False):
            if name in cases:
                raise AssertionError(f"duplicate test {name}")
            cases.add(name)
            if "def main(" not in source:
                source += "\ndef main(): Int { return 0; }\n"
            path = Path(work) / (name + ".csec")
            path.write_text(source, encoding="utf-8")
            command = [compiler, "--verify", *flags]
            if module:
                (Path(work) / "shapehelper.csec").write_text(module + "\n", encoding="utf-8")
                command.extend(["--lib-path", work])
            if experimental:
                command.append("--experimental-verify-shapes")
            proc = subprocess.run([*command, path], capture_output=True, text=True,
                                  errors="replace", timeout=30)
            log = proc.stdout + proc.stderr
            expected = {"verified": (0, "verify:"), "counterexample": (1, "counterexample:"),
                        "inconclusive": (1, "inconclusive"), "type-error": (1, "Type checking found"),
                        "rejected": (1, "verify:")}
            code, marker = expected[outcome]
            excluded = list(absent)
            if outcome == "verified":
                excluded.extend(["inconclusive", "was not checked", "could not decide"])
                if not allow_notes:
                    excluded.append("not modelled")
            if (proc.returncode != code or marker not in log or not re.search(pattern, log)
                    or any(item in log for item in excluded)):
                raise AssertionError(f"{name} expected {outcome} /{pattern}/; got {proc.returncode}\n{log}\n{source}")
            return log

        for group in (inputs, returns, calls, safety):
            if not args.group or args.group == group.__name__:
                group(check)
        if args.group in (None, "operations"):
            from tensor_shape_operations import run_operations
            run_operations(check)
            def wrapped(name, *args, **kwargs):
                check(name + "_wrap", *args, **kwargs, flags=["--verify-wrap"])
            run_operations(wrapped)
        if args.group in (None, "runtime"):
            runtime(check, compiler, work)
        if args.group in (None, "stats"):
            stats(check, compiler, work)
        if args.group in (None, "benchmark"):
            benchmark(compiler, work)
    if cases:
        print(f"tensor shape verification: {len(cases)} passed")


if __name__ == "__main__":
    main()
