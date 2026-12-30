def run_operations(check):
    def operation(name, parameters, dimensions, body, postcondition, *,
                  requires="", failure="", type_error="", experimental=False, gate=False):
        source = f"def {name}({parameters}): Tensor<Double, {dimensions}>\n"
        if requires:
            source += f"    requires {requires}\n"
        source += f"    ensures {postcondition}\n{{\n    {body}\n}}\n"
        if gate:
            check(name + "_disabled", source, "inconclusive", "--experimental-verify-shapes")
        if type_error:
            check(name, source, "type-error", type_error, experimental=experimental)
        elif failure:
            check(name, source, "counterexample", failure, experimental=experimental)
        else:
            check(name, source, "verified", rf"verified: {name}\b", experimental=experimental)

    matrix = "a: &Tensor<Double, 2, 3>"
    symbolic = "a: &Tensor<Double, :_m, :_n>"
    preserved = "extent(result, 0) == extent(a, 0) and extent(result, 1) == extent(a, 1)"
    transposed = "extent(result, 0) == extent(a, 1) and extent(result, 1) == extent(a, 0)"
    wrong_post = "may return without satisfying 'ensures"

    operation("transposeNamed", symbolic, ":_n, :_m", "return transpose(a);", transposed)
    operation("transposeFixed", matrix, "3, 2", "return transpose(a);", transposed)
    operation("transposeWrong", matrix, "3, 2", "return a + 0;", transposed, failure=wrong_post)
    operation("adjointShape", matrix, "3, 2", "return adjoint(a);", transposed)
    operation("transposeVector", "a: &Tensor<Double, 3>", "3", "return transpose(a);",
              "extent(result, 0) == 3")
    operation("transposeRankThree", "a: &Tensor<Double, 2, 3, 4>", "2, 4, 3", "return transpose(a);",
              "extent(result, 0) == 2 and extent(result, 1) == 4 and extent(result, 2) == 3")
    for fn in ["clone", "conjugate", "zerosLike", "onesLike", "sqrt", "exp", "ln", "tanh"]:
        operation(fn + "Shape", matrix, "2, 3", f"return {fn}(a);", preserved)
    operation("scalarShift", symbolic, ":_m, :_n", "return a + 1;", preserved)
    operation("equalAxes", symbolic + ", b: &Tensor<Double, :_m, :_n>", ":_m, :_n",
              "return a + b;", preserved)
    operation("sameCountWrongAxes", matrix + ", b: &Tensor<Double, 3, 2>", "2, 3",
              "return a + b;", preserved, failure="(?i)shape: .*elementwise")

    product = "extent(result, 0) == extent(a, 0) and extent(result, 1) == extent(b, 1)"
    operands = "a: &Tensor<Double, :_m, :_k>, b: &Tensor<Double, :_k, :_n>"
    bounded = "extent(a, 0) <= 64 and extent(b, 1) <= 64"
    operation("matmulShared", operands, ":_m, :_n", "return a @ b;", product, requires=bounded)
    operation("matmulWrongPost", operands, ":_m, :_n", "return a @ b;", preserved,
              requires=bounded, failure=wrong_post)
    operation("matmulMismatch", matrix + ", b: &Tensor<Double, 2, 4>", "2, 4",
              "return a @ b;", product, failure="(?i)shape: .*matmul")
    operation("contiguous", matrix + ", b: &Tensor<Double, 3, 4>", "2, 4",
              "return mmContiguous(a, b);", product)
    operation("contiguousMismatch", matrix + ", b: &Tensor<Double, 2, 4>", "2, 4",
              "return mmContiguous(a, b);", product, failure="(?i)shape: .*matmul")

    bias = ("val m = new Tensor<Double, 2, 3>(0.0);\n"
            "    val v = new Tensor<Double, n>(0.0);\n"
            "    return addAxis(m, v, {axis});")
    matrix_shape = "extent(result, 0) == 2 and extent(result, 1) == 3"
    for axis, length in [(0, 2), (1, 3)]:
        operation(f"biasAxis{axis}", "n: Int", "2, 3", bias.format(axis=axis), matrix_shape,
                  requires=f"n == {length}")
        operation(f"biasMissingEquality{axis}", "n: Int", "2, 3", bias.format(axis=axis),
                  matrix_shape, requires="1 <= n and n <= 3", failure="(?i)shape: .*addAxis")
    operation("biasBadAxis", "n: Int", "2, 3", bias.format(axis=2), matrix_shape,
              requires="n == 2", type_error="addAxis.*literal axis 0 or 1")

    grid = "a: &Tensor<Double, 4, 3>"
    operation("sliceRow", grid, "3", "return a[2, :];", "extent(result, 0) == extent(a, 1)")
    operation("sliceMiddle", grid, "2, 3", "return a[1:3, :];", matrix_shape)
    operation("sliceTrailing", grid, "2, 3", "return a[1:3:1];", matrix_shape)
    operation("sliceEmpty", grid, "0, 3", "return a[4:4, :];",
              "extent(result, 0) == 0 and extent(result, 1) == 3")
    operation("sliceEmptyNotPositive", grid, "0, 3", "return a[4:4, :];",
              "extent(result, 0) > 0", failure=wrong_post)
    operation("sliceBounded", grid + ", stop: Int", "2, 3", "return a[:stop, :];",
              "extent(result, 0) == stop and extent(result, 1) == 3",
              requires="0 <= stop and stop <= extent(a, 0)")
    operation("sliceBeyond", grid + ", stop: Int", "2, 3", "return a[:stop, :];",
              "extent(result, 0) == stop", requires="0 <= stop and stop <= 5",
              failure="(?i)shape: .*slice")
    for name, selection in [("Negative", "-1:1, :"), ("Reversed", "3:2, :"),
                            ("IndexAtEnd", "0:1, 3")]:
        target = "1" if name == "IndexAtEnd" else "1, 3"
        operation("slice" + name, grid, target, f"return a[{selection}];",
                  "extent(result, 0) == 1", failure="(?i)shape: .*slice")

    operation("sliceCeil", grid, "2", "return a[0:3:2, 1];", "extent(result, 0) == 2",
              experimental=True, gate=True)
    operation("sliceCeilWrong", grid, "2", "return a[0:3:2, 1];", "extent(result, 0) == 1",
              experimental=True, failure=wrong_post)
    operation("sliceStepEmpty", grid, "0, 3", "return a[4:4:3, :];", "extent(result, 0) == 0",
              experimental=True)
    operation("sliceStepSymbol", grid + ", step: Long", "2, 3", "return a[0:4:step, :];",
              matrix_shape, requires="step == 2", experimental=True, gate=True)
    for name, step in [("Zero", 0), ("Negative", -1)]:
        operation("sliceStep" + name, grid, "2", f"return a[0:4:{step}, 1];",
                  "extent(result, 0) == 2", experimental=True, failure="(?i)shape: .*slice")

    operation("broadcastPrefix", symbolic + ", b: &Tensor<Double, :_m>", ":_m, :_n",
              "return $a + b$;", preserved, experimental=True, gate=True)
    operation("broadcastSuffix", matrix + ", b: &Tensor<Double, 3>", "2, 3",
              "return $b - a$;", preserved, experimental=True)
    operation("scalarFraction", matrix, "2, 3", "return frac(1, a);", preserved)
    operation("broadcastFraction", matrix + ", b: &Tensor<Double, 2>", "2, 3",
              "return frac(a, b);", preserved, experimental=True, gate=True)
    for name, rhs in [("NoMatch", "4"), ("NoSingleton", "1, 3")]:
        operation("broadcast" + name, matrix + f", b: &Tensor<Double, {rhs}>", "2, 3",
                  "return $a + b$;", preserved, experimental=True, failure="(?i)shape: .*broadcast")
    block = "a: &Tensor<Double, 2, 3, 4>, b: &Tensor<Double, "
    block_shape = "extent(result, 0) == 2 and extent(result, 1) == 3 and extent(result, 2) == 4"
    operation("broadcastBlock", block + "3, 4>", "2, 3, 4", "return $a + b$;",
              block_shape, experimental=True)
    operation("broadcastMixed", block + "2, 4>", "2, 3, 4", "return $a + b$;",
              block_shape, experimental=True, failure="(?i)shape: .*broadcast")

    packed = "extent(result, 0) == 3 and extent(result, 1) == 2"
    operation("reshapeFixed", matrix, "3, 2", "return reshape(a, 3, 2);", packed)
    linear = "a: &Tensor<Double, :_m, 3>"
    operation("reshapeLinear", linear, "3, 2", "return reshape(a, 3, 2);", packed,
              requires="extent(a, 0) == 2")
    operation("reshapeLinearWrong", linear, "3, 2", "return reshape(a, 3, 2);", packed,
              requires="extent(a, 0) == 3", failure="(?i)shape: .*reshape")
    operation("reshapeLinearPartial", linear, "3, 2", "return reshape(a, 3, 2);", packed,
              requires="0 <= extent(a, 0) and extent(a, 0) <= 2", failure="(?i)shape: .*reshape")
    operation("reshapeWrongPost", matrix, "3, 2", "return reshape(a, 3, 2);", preserved,
              failure=wrong_post)
    operation("reshapeWrongSize", matrix, "2, 4", "return reshape(a, 2, 4);",
              "extent(result, 0) == 2 and extent(result, 1) == 4", failure="(?i)shape: .*reshape")
    for name, args in [("Zero", "0, 3"), ("Dynamic", "k, 3"),
                       ("TooLarge", "1073741824, 1073741824")]:
        operation("reshapeTarget" + name, matrix + ", k: Int", "3, 2",
                  f"return reshape(a, {args});", packed, type_error="reshape expects.*positive literal")
    factors = "extent(a, 0) <= 6 and extent(a, 1) <= 6"
    operation("reshapeSymbolic", symbolic, "3, 2", "return reshape(a, 3, 2);", packed,
              requires=f"{factors} and extent(a, 0) * extent(a, 1) == 6", experimental=True, gate=True)
    operation("reshapeUnproved", symbolic, "3, 2", "return reshape(a, 3, 2);", packed,
              requires=factors, experimental=True, gate=True, failure="(?i)shape: .*reshape")
