# std.logic

Build formulas and proofs with the native compiler. Variables denote mathematical integers. Term comparisons build formulas, while `sameAs` compares structure. Use the constructors and rules below to obtain valid handles. The `csec_*` functions implement the runtime interface.

Solver queries and `decide` require libz3. Set `CSEC_Z3_LIBRARY` to its path if necessary. A misapplied proof rule reports `LogicError` and exits with status 1. The example proves an implication without loading Z3.

[Standard library](README.md) · [Source](../../lib/std/logic.csec)

```tessera
import std.logic

def main(): Int {
    val p = prop("p");
    val t = impIntro(p, assume(p));
    println(t.toString());
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `def prop(name: String): Formula` | Named propositional variable. |
| `def trueFormula(): Formula` | Logical truth. |
| `def falseFormula(): Formula` | Logical falsity. |
| `def intVar(name: String): Term` | Named integer variable. |
| `def intVal(value: Long): Term` | Integer literal. |
| `def forAll(x: Term, body: Formula): Formula` | Universal quantification over variable x. |
| `def exists(x: Term, body: Formula): Formula` | Existential quantification over variable x. |
| `def z3Available(): Boolean` | Check whether the runtime can load Z3. |
| `def isValid(f: Formula): Boolean` | Ask whether f holds for every assignment. |
| `def isSatisfiable(f: Formula): Boolean` | Ask whether some assignment satisfies f. |
| `def counterexample(f: Formula): String` | Falsifying assignment, empty for a valid formula. |
| `def model(f: Formula): String` | Satisfying assignment, empty for an unsatisfiable formula. |
| `def equivalent(f: Formula, g: Formula): Boolean` | Ask whether the biconditional of f and g is valid. |
| `def assume(f: Formula): Thm` | Assume f and conclude f. |
| `def trueIntro(): Thm` | Prove truth without assumptions. |
| `def impIntro(a: Formula, t: Thm): Thm` | Discharge a and conclude that a implies the conclusion of t. |
| `def impElim(tImp: Thm, tA: Thm): Thm` | Apply a proved implication to a proof of its premise. |
| `def modusPonens(tImp: Thm, tA: Thm): Thm` | Alias of impElim. |
| `def andIntro(t1: Thm, t2: Thm): Thm` | Conjoin the two conclusions. |
| `def andElim1(t: Thm): Thm` | Extract the left conjunct. |
| `def andElim2(t: Thm): Thm` | Extract the right conjunct. |
| `def orIntro1(t: Thm, b: Formula): Thm` | Add b as the right disjunct. |
| `def orIntro2(a: Formula, t: Thm): Thm` | Add a as the left disjunct. |
| `def orElim(tOr: Thm, fromA: Thm, fromB: Thm): Thm` | Prove the same conclusion in both cases of a disjunction, discharging the respective assumptions. |
| `def notIntro(a: Formula, t: Thm): Thm` | Discharge a from a proof of false to prove its negation. |
| `def notElim(tA: Thm, tNotA: Thm): Thm` | Derive false from contradictory conclusions. |
| `def exFalso(t: Thm, f: Formula): Thm` | Derive f from false. |
| `def byContradiction(a: Formula, t: Thm): Thm` | Discharge the negation of a from a proof of false to prove a. |
| `def iffIntro(tAB: Thm, tBA: Thm): Thm` | Combine opposite implications into a biconditional. |
| `def iffElim1(t: Thm): Thm` | Extract the forward implication. |
| `def iffElim2(t: Thm): Thm` | Extract the reverse implication. |
| `def allIntro(x: Term, t: Thm): Thm` | Generalize x when it is free in no hypothesis. |
| `def allElim(t: Thm, witness: Term): Thm` | Instantiate a universal theorem at witness. |
| `def existsIntro(f: Formula, witness: Term, t: Thm): Thm` | Prove existential f using a proof of its body at witness. |
| `def refl(t: Term): Thm` | Prove t equals itself. |
| `def rewrite(tEq: Thm, t: Thm): Thm` | Replace the left side of a proved equality with its right side in the conclusion of t. |
| `def decide(f: Formula): Thm` | Prove f with Z3 and mark the oracle dependency, failing if validity cannot be established. |

## Formula

| Signature | Behavior |
| --- | --- |
| `def handle(): Long` | Opaque runtime identifier. |
| `def toString(): String` | Format the formula. |
| `def sameAs(o: Formula): Boolean` | Test structural identity. |
| `def implies(o: Formula): Formula` | Build an implication. |
| `def iff(o: Formula): Formula` | Build a biconditional. |
| `def substitute(x: Term, t: Term): Formula` | Replace free occurrences of x with t. |
| `def isValid(): Boolean` | Check validity with Z3. |
| `def isSatisfiable(): Boolean` | Check satisfiability with Z3. |
| `def counterexample(): String` | Request a falsifying assignment. |
| `def model(): String` | Request a satisfying assignment. |
| `def operator &(o: Formula): Formula` | Conjunction. |
| `def operator \|(o: Formula): Formula` | Disjunction. |
| `def operator !(): Formula` | Negation. |

## Term

| Signature | Behavior |
| --- | --- |
| `def handle(): Long` | Opaque runtime identifier. |
| `def toString(): String` | Format an integer expression. |
| `def sameAs(o: Term): Boolean` | Test structural identity. |
| `def eq(o: Term): Formula` | Build equality. |
| `def ne(o: Term): Formula` | Build inequality. |
| `def operator +(o: Term): Term` | Add. |
| `def operator -(o: Term): Term` | Subtract. |
| `def operator *(o: Term): Term` | Multiply. |
| `def operator +(k: Long): Term` | Add. |
| `def operator -(k: Long): Term` | Subtract. |
| `def operator *(k: Long): Term` | Multiply. |
| `def operator -(): Term` | Negate. |
| `def operator ==(o: Term): Formula` | Equality formula. |
| `def operator !=(o: Term): Formula` | Inequality formula. |
| `def operator <(o: Term): Formula` | Less than formula. |
| `def operator <=(o: Term): Formula` | Less than or equal formula. |
| `def operator >(o: Term): Formula` | Greater than formula. |
| `def operator >=(o: Term): Formula` | Greater than or equal formula. |
| `def operator ==(k: Long): Formula` | Equality formula. |
| `def operator !=(k: Long): Formula` | Inequality formula. |
| `def operator <(k: Long): Formula` | Less than formula. |
| `def operator <=(k: Long): Formula` | Less than or equal formula. |
| `def operator >(k: Long): Formula` | Greater than formula. |
| `def operator >=(k: Long): Formula` | Greater than or equal formula. |

## Thm

| Signature | Behavior |
| --- | --- |
| `def conclusion(): Formula` | Formula proved under the current assumptions. |
| `def hypothesisCount(): Long` | Number of undischarged hypotheses. |
| `def hypothesis(i: Long): Formula` | Read a hypothesis by zero-based index. |
| `def isClosed(): Boolean` | Test whether all assumptions have been discharged. |
| `def isProofOf(f: Formula): Boolean` | Test for a closed proof with exactly conclusion f. |
| `def usesOracle(): Boolean` | Check for a dependency on solver proofs. |
| `def toString(): String` | Format the hypotheses and conclusion. |
