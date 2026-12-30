# Named tensor axes at direct calls

The native compiler and [CMake selfhost targets](../selfhost/README.md) implement
`:_name` constraints on direct calls to non-overloaded top-level functions.
Both LLVM execution modes and emitted native code use the same checks.
The independent bootstrap compiler does not support these signatures.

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

## Checking the same call with Z3

In a [tensor shape contract](syntax.md#tensor-shape-contracts), the shared
`:_k` above corresponds to `extent(a, 1) == extent(b, 0)`. The runtime
diagnostic numbers axes from 1. The contract numbers them from 0.

The [contract example](../examples/tensor_shape_contracts.csec) adds
`requires left == right` to `product` and states the output dimensions in
`multiply`'s postconditions. Run `tess --verify examples/tensor_shape_contracts.csec`
from the repository root with a Z3-enabled compiler. Changing the call in `main`
to `product(3, 4)` now fails verification at the call site. Ordinary compilation
erases the contract and keeps the runtime check for `:_k` inside `product`.
