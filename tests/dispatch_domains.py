from pathlib import Path
import re
import subprocess
import sys
import tempfile


attention = """
def combine(a: &Tensor<Double, :_m, :_k>, x: &Tensor<Double, :_k, :_n>): Tensor<Double, :_m, :_n> = a @ x

[@Dispatch]
def self_attention(x: &Tensor<Double, 2, :_head>, causal: Bool): Tensor<Double, 2, :_head> {
    val scores = x @ transpose(x);
    val scale = sqrt(sum(onesLike(x)) / 2.0);
    val probs = new Tensor<Double, 2, 2>(0.0);
    var i = 0;
    while (i < 2) {
        val a = exp(scores[i, 0] / scale);
        var b = exp(scores[i, 1] / scale);
        if (causal and i == 0) { b = 0.0; }
        probs[i, 0] = a / (a + b);
        probs[i, 1] = b / (a + b);
        i = i + 1;
    }
    return combine(&probs, &x);
}

[@Specialize(self_attention, 100, _head == 64)]
def causal64(x: &Tensor<Double, 2, :_head>, causal: Bool): Tensor<Double, 2, :_head>
    requires causal == true
{
    val scores = x @ transpose(x);
    val a = exp(scores[1, 0] / 8.0);
    val b = exp(scores[1, 1] / 8.0);
    val probs = new Tensor<Double, 2, 2>(0.0);
    probs[0, 0] = 1.0;
    probs[1, 0] = a / (a + b);
    probs[1, 1] = b / (a + b);
    return combine(&probs, &x);
}

def main(): Int {
    val x = new Tensor<Double, 2, 64>(0.0);
    x[1, 0] = 1.0;
    val masked = self_attention(&x, true);
    val plain = self_attention(&x, false);
    if (masked[0, 0] != 0.0 or plain[0, 0] != 0.5) { return 1; }
    val expected = exp(0.125) / (1.0 + exp(0.125));
    if (!(abs(masked[1, 0] - expected) < 0.000000000001)) { return 2; }
    if (!(abs(plain[1, 0] - expected) < 0.000000000001)) { return 3; }
    if (masked[1, 63] != 0.0 or plain[1, 63] != 0.0) { return 4; }
    return 0;
}
"""

sorting = """
[@Dispatch]
def sort_keys(n: Int, a: Int, b: Int, c: Int, d: Int, budget: Int): Array<Int> {
    var xs = [a, b, c, d];
    var i = 0;
    while (i < n) {
        var j = i + 1;
        while (j < n) {
            if (xs[j] < xs[i]) {
                val tmp = xs[i];
                xs[i] = xs[j];
                xs[j] = tmp;
            }
            j = j + 1;
        }
        i = i + 1;
    }
    return xs;
}

[@Specialize(sort_keys, 100)]
def insertion(n: Int, a: Int, b: Int, c: Int, d: Int, budget: Int): Array<Int>
    requires n >= 0 and n <= 3
{
    var xs = [a, b, c, d];
    var i = 1;
    while (i < n) {
        val key = xs[i];
        var j = i;
        while (j > 0 and xs[j - 1] > key) {
            xs[j] = xs[j - 1];
            j = j - 1;
        }
        xs[j] = key;
        i = i + 1;
    }
    return xs;
}

[@Specialize(sort_keys, 50)]
def counting(n: Int, a: Int, b: Int, c: Int, d: Int, budget: Int): Array<Int>
    requires n == 4 and budget >= 12
    requires a >= 0 and a < 3 and b >= 0 and b < 3
    requires c >= 0 and c < 3 and d >= 0 and d < 3
{
    var xs = [a, b, c, d];
    var counts = [0, 0, 0];
    var i = 0;
    while (i < 4) {
        val k = xs[i];
        counts[k] = counts[k] + 1;
        i = i + 1;
    }
    var key = 0;
    var j = 0;
    while (key < 3) {
        while (counts[key] > 0) {
            xs[j] = key;
            counts[key] = counts[key] - 1;
            j = j + 1;
        }
        key = key + 1;
    }
    return xs;
}

def unknown_key(k: Int): Array<Int> = sort_keys(4, k, 1, 0, 2, 12)

def main(): Int {
    val small = sort_keys(3, 9, 1, 3, 0, 0);
    val limited = sort_keys(4, 2, 1, 0, 2, 12);
    val tight = sort_keys(4, 2, 1, 0, 2, 8);
    val unknown = unknown_key(7);
    if (small[0] != 1 or small[1] != 3 or small[2] != 9 or small[3] != 0) { return 1; }
    if (limited[0] != 0 or limited[1] != 1 or limited[2] != 2 or limited[3] != 2) { return 2; }
    if (tight[0] != 0 or tight[1] != 1 or tight[2] != 2 or tight[3] != 2) { return 3; }
    if (unknown[0] != 0 or unknown[1] != 1 or unknown[2] != 2 or unknown[3] != 7) { return 4; }
    return 0;
}
"""


def check(folder, name, source, flags, expected):
    file = folder / (name + ".t")
    ir = file.with_suffix(".ll")
    file.write_text(source, encoding="utf-8")
    subprocess.run([sys.argv[1], *flags, "--emit-ir", file, "-o", ir], check=True)
    subprocess.run([sys.argv[1], "--run-ir", ir], check=True)
    calls = re.findall(r"\bcall [^\n@]*@_?(\w+)\(", ir.read_text(encoding="utf-8"))
    actual = [callee for callee in calls if callee in set(expected)]
    if actual != expected:
        raise AssertionError((name, flags, expected, actual))


with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    check(folder, "attention", attention, [], ["self_attention"] * 2)
    check(folder, "sorting", sorting, [], ["sort_keys"] * 4)
    flags = ["--experimental-dispatch"]
    check(folder, "attention", attention, flags, ["causal64", "self_attention"])
    check(folder, "sorting", sorting, flags, ["sort_keys", "insertion", "counting", "sort_keys"])
