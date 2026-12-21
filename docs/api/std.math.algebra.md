# std.math.algebra

Use the native compiler. Prefer the factory functions below so the runtime checks moduli and normalizes residues. The `csec_*` declarations are runtime bindings.

Arithmetic requires matching rings or fields. Division requires an invertible divisor, and negative powers of ring or field elements require a unit. Invalid operations can terminate with `AlgebraError`. With `new Mod<12>(5)` and `new GF<7>(3)`, the modulus is part of the type. For extension fields use prime p and positive k with `p^(k+1) < 2^62`.

[Standard library](README.md) · [Source](../../lib/std/math/algebra.csec)

```tessera
import std.math.algebra

def main(): Int {
    val F = primeField(7);
    val a = F.of(3);
    println((a * a).value());
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def isPrimeLong(n: Long): Boolean` | Deterministic primality test for Long inputs. |
| `def gcdLong(a: Long, b: Long): Long` | Greatest common divisor. |
| `def eulerPhi(n: Long): Long` | Number of invertible residues modulo n. |
| `def integersMod(n: Long): IntegersMod` | Create the ring of residues for n at least one. |
| `def zmod(v: Long, n: Long): Zmod` | Reduce v modulo n into the ring. |
| `def primeField(p: Long): PrimeField` | Create a field of prime order p. |
| `def galoisField(p: Long, k: Long): GaloisField` | Construct a field of order p^k with a monic irreducible modulus selected by the runtime. |
| `def galoisField(modulus: PolyFp): GaloisField` | Use the supplied irreducible polynomial as the field modulus. |

## Zmod

| Signature | Behavior |
| --- | --- |
| `def value(): Long` | Least nonnegative residue. |
| `def modulus(): Long` | Ring modulus. |
| `def isZero(): Boolean` | Test for the additive identity. |
| `def isUnit(): Boolean` | Test for an inverse. |
| `def inverse(): Zmod` | Multiplicative inverse of a unit. |
| `def order(): Long` | Multiplicative order of a unit. |
| `def toString(): String` | Format the residue and modulus. |
| `def operator +(o: Zmod): Zmod` | Add. |
| `def operator -(o: Zmod): Zmod` | Subtract. |
| `def operator *(o: Zmod): Zmod` | Multiply. |
| `def operator /(o: Zmod): Zmod` | Divide. |
| `def operator +(k: Long): Zmod` | Add. |
| `def operator -(k: Long): Zmod` | Subtract. |
| `def operator *(k: Long): Zmod` | Multiply. |
| `def operator /(k: Long): Zmod` | Divide. |
| `def operator -(): Zmod` | Negate. |
| `def operator **(e: Long): Zmod` | Raise to an integer power. |
| `def operator ==(o: Zmod): Boolean` | Equality. |
| `def operator !=(o: Zmod): Boolean` | Inequality. |
| `def operator ==(k: Long): Boolean` | Equality. |
| `def operator !=(k: Long): Boolean` | Inequality. |

## IntegersMod

| Signature | Behavior |
| --- | --- |
| `def of(v: Long): Zmod` | Reduce v modulo n. |
| `def zero(): Zmod` | Additive identity. |
| `def one(): Zmod` | Multiplicative identity. |
| `def modulus(): Long` | Ring modulus. |
| `def order(): Long` | Number of elements. |
| `def unitCount(): Long` | Number of invertible elements. |
| `def isField(): Boolean` | Test whether n is prime. |

## `Mod<N>`

| Signature | Behavior |
| --- | --- |
| `def value(): Long` | Reduce the stored integer modulo N. |
| `def modulus(): Long` | Type parameter N. |
| `def isZero(): Boolean` | Test for a zero residue. |
| `def isUnit(): Boolean` | Test whether the residue has an inverse. |
| `def inverse(): Mod<N>` | Multiplicative inverse of a unit. |
| `def order(): Long` | Multiplicative order of a unit. |
| `def toString(): String` | Format the residue and modulus. |
| `def operator +(o: Mod<N>): Mod<N>` | Add. |
| `def operator -(o: Mod<N>): Mod<N>` | Subtract. |
| `def operator *(o: Mod<N>): Mod<N>` | Multiply. |
| `def operator /(o: Mod<N>): Mod<N>` | Divide. |
| `def operator +(k: Long): Mod<N>` | Add. |
| `def operator -(k: Long): Mod<N>` | Subtract. |
| `def operator *(k: Long): Mod<N>` | Multiply. |
| `def operator -(): Mod<N>` | Negate. |
| `def operator **(e: Long): Mod<N>` | Raise to an integer power. |
| `def operator ==(o: Mod<N>): Boolean` | Equality. |
| `def operator !=(o: Mod<N>): Boolean` | Inequality. |
| `def operator ==(k: Long): Boolean` | Equality. |
| `def operator !=(k: Long): Boolean` | Inequality. |

## `GF<P>`

| Signature | Behavior |
| --- | --- |
| `def value(): Long` | Residue in [0, P). |
| `def characteristic(): Long` | Prime modulus P. |
| `def isZero(): Boolean` | Test for zero. |
| `def inverse(): GF<P>` | Inverse of a nonzero element. |
| `def order(): Long` | Multiplicative order of a nonzero element. |
| `def isSquare(): Boolean` | Test whether a square root exists. |
| `def sqrt(): GF<P>` | Return a square root of a square. |
| `def legendre(): Long` | Legendre symbol. |
| `def toString(): String` | Format the residue and modulus. |
| `def operator +(o: GF<P>): GF<P>` | Add. |
| `def operator -(o: GF<P>): GF<P>` | Subtract. |
| `def operator *(o: GF<P>): GF<P>` | Multiply. |
| `def operator /(o: GF<P>): GF<P>` | Divide. |
| `def operator +(k: Long): GF<P>` | Add. |
| `def operator -(k: Long): GF<P>` | Subtract. |
| `def operator *(k: Long): GF<P>` | Multiply. |
| `def operator /(k: Long): GF<P>` | Divide. |
| `def operator -(): GF<P>` | Negate. |
| `def operator **(e: Long): GF<P>` | Raise to an integer power. |
| `def operator ==(o: GF<P>): Boolean` | Equality. |
| `def operator !=(o: GF<P>): Boolean` | Inequality. |
| `def operator ==(k: Long): Boolean` | Equality. |
| `def operator !=(k: Long): Boolean` | Inequality. |

## Fp

| Signature | Behavior |
| --- | --- |
| `def value(): Long` | Residue in [0, p). |
| `def characteristic(): Long` | Prime modulus p. |
| `def isZero(): Boolean` | Test for zero. |
| `def inverse(): Fp` | Inverse of a nonzero element. |
| `def order(): Long` | Multiplicative order of a nonzero element. |
| `def legendre(): Long` | Legendre symbol. |
| `def isSquare(): Boolean` | Test whether a square root exists. |
| `def sqrt(): Fp` | Return a square root of a square. |
| `def toString(): String` | Format the residue and modulus. |
| `def operator +(o: Fp): Fp` | Add. |
| `def operator -(o: Fp): Fp` | Subtract. |
| `def operator *(o: Fp): Fp` | Multiply. |
| `def operator /(o: Fp): Fp` | Divide. |
| `def operator +(k: Long): Fp` | Add. |
| `def operator -(k: Long): Fp` | Subtract. |
| `def operator *(k: Long): Fp` | Multiply. |
| `def operator /(k: Long): Fp` | Divide. |
| `def operator -(): Fp` | Negate. |
| `def operator **(e: Long): Fp` | Raise to an integer power. |
| `def operator ==(o: Fp): Boolean` | Equality. |
| `def operator !=(o: Fp): Boolean` | Inequality. |
| `def operator ==(k: Long): Boolean` | Equality. |
| `def operator !=(k: Long): Boolean` | Inequality. |
| `def operator *(f: PolyFp): PolyFp` | Multiply. |

## PrimeField

| Signature | Behavior |
| --- | --- |
| `def of(v: Long): Fp` | Reduce v modulo p. |
| `def zero(): Fp` | Additive identity. |
| `def one(): Fp` | Multiplicative identity. |
| `def characteristic(): Long` | Prime modulus p. |
| `def order(): Long` | Number of elements. |
| `def generator(): Fp` | Generator of the nonzero multiplicative group. |
| `def x(): PolyFp` | Polynomial indeterminate x. |
| `def constant(c: Long): PolyFp` | Constant polynomial c. |
| `def monomial(c: Long, k: Long): PolyFp` | Polynomial c times x^k. |

## PolyFp

| Signature | Behavior |
| --- | --- |
| `def handle(): String` | Opaque polynomial representation for runtime calls. |
| `def characteristic(): Long` | Prime modulus of the coefficients. |
| `def degree(): Int` | Largest exponent with nonzero coefficient, negative for zero. |
| `def isZero(): Boolean` | Test for the zero polynomial. |
| `def coeff(i: Long): Fp` | Coefficient of x^i. |
| `def leading(): Fp` | Coefficient of the highest power. |
| `def eval(v: Fp): Fp` | Evaluate at a field element of the same characteristic. |
| `def eval(v: Long): Fp` | Evaluate at an integer reduced into the field. |
| `def derivative(): PolyFp` | Formal derivative. |
| `def monic(): PolyFp` | Normalize a nonzero polynomial to leading coefficient one. |
| `def gcd(o: PolyFp): PolyFp` | Polynomial greatest common divisor. |
| `def isIrreducible(): Boolean` | Check irreducibility over the coefficient field. |
| `def toString(): String` | Format as a polynomial. |
| `def operator +(o: PolyFp): PolyFp` | Add. |
| `def operator -(o: PolyFp): PolyFp` | Subtract. |
| `def operator *(o: PolyFp): PolyFp` | Multiply. |
| `def operator /(o: PolyFp): PolyFp` | Polynomial quotient. |
| `def operator %(o: PolyFp): PolyFp` | Polynomial remainder. |
| `def operator +(k: Long): PolyFp` | Add. |
| `def operator -(k: Long): PolyFp` | Subtract. |
| `def operator *(k: Long): PolyFp` | Multiply. |
| `def operator +(c: Fp): PolyFp` | Add. |
| `def operator -(c: Fp): PolyFp` | Subtract. |
| `def operator *(c: Fp): PolyFp` | Multiply. |
| `def operator -(): PolyFp` | Negate. |
| `def operator **(e: Long): PolyFp` | Raise to an integer power. |
| `def operator ==(o: PolyFp): Boolean` | Equality. |
| `def operator !=(o: PolyFp): Boolean` | Inequality. |

## GFq

| Signature | Behavior |
| --- | --- |
| `def packed(): Long` | Polynomial coefficients packed as base-p digits. |
| `def characteristic(): Long` | Prime characteristic. |
| `def isZero(): Boolean` | Test for zero. |
| `def inverse(): GFq` | Inverse of a nonzero element. |
| `def order(): Long` | Multiplicative order of a nonzero element. |
| `def poly(): PolyFp` | Polynomial representative. |
| `def toString(): String` | Format using a for the class of x. |
| `def operator +(o: GFq): GFq` | Add. |
| `def operator -(o: GFq): GFq` | Subtract. |
| `def operator *(o: GFq): GFq` | Multiply. |
| `def operator /(o: GFq): GFq` | Divide. |
| `def operator +(k: Long): GFq` | Add. |
| `def operator -(k: Long): GFq` | Subtract. |
| `def operator *(k: Long): GFq` | Multiply. |
| `def operator -(): GFq` | Negate. |
| `def operator **(e: Long): GFq` | Raise to an integer power. |
| `def operator ==(o: GFq): Boolean` | Equality. |
| `def operator !=(o: GFq): Boolean` | Inequality. |
| `def operator ==(k: Long): Boolean` | Equality. |
| `def operator !=(k: Long): Boolean` | Inequality. |

## GaloisField

| Signature | Behavior |
| --- | --- |
| `def characteristic(): Long` | Prime characteristic p. |
| `def degree(): Long` | Extension degree k. |
| `def order(): Long` | Number of elements p^k. |
| `def modulus(): PolyFp` | Defining polynomial. |
| `def zero(): GFq` | Additive identity. |
| `def one(): GFq` | Multiplicative identity. |
| `def of(c: Long): GFq` | Embed c as a constant from the prime field. |
| `def of(f: PolyFp): GFq` | Reduce f modulo the defining polynomial. |
| `def generator(): GFq` | Residue class of x, which need not be primitive. |
| `def primitiveElement(): GFq` | Generator of the multiplicative group. |
| `def element(packed: Long): GFq` | Interpret base-p digits as coefficients and reduce the polynomial. |
