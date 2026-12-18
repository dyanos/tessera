# Named tensor axes at direct calls

The native compiler implements `:_name` constraints on direct calls to
non-overloaded top-level functions. Both LLVM execution modes and emitted
native code use the same checks. The self-hosted compiler does not support
these signatures.

```ts
def multiply(a: &Tensor<Float, :_m, :_k>, b: &Tensor<Float, :_k, :_n>): Tensor<Float, :_m, :_n> = a @ b

def product(left: Int, right: Int): Tensor<Float, 2, 5> {
    val a = new Tensor<Float, 2, left>(1.0);
    val b = new Tensor<Float, right, 5>(2.0);
    return multiply(&a, &b) + 1;
}

def main(): Int {
    val result = product(3, 3);
    return 0;
}
```

The caller evaluates each argument once. Equal constants and identical
tracked integer values need no guard. Conflicting constants are type errors.
For independent runtime sizes, the caller reads the tensor dimensions before
the call. A mismatch terminates execution with exit status 1. For example,
`product(3, 4)` reports the following one-based positions.

```text
Tensor error in multiply (:_k): argument 1 axis 2 = 3, argument 2 axis 1 = 4
```

After a successful call each occurrence of a result axis uses the same
input size, preferring a known constant. In the example, `multiply` and the
subsequent addition both produce shape `[2, 5]`. The checker still requires
tracked tensor shapes, matching ranks and element types, and a statically
verified function return shape.
