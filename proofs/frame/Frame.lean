import Std

namespace Frame

inductive Stmt where
  | skip
  | write (location : Nat)
  | unsupported
  | seq (first second : Stmt)
  | branch (yes no : Stmt)
  | call (declId formal actual : Nat) (body : Stmt)
  deriving Repr, DecidableEq

inductive Verdict where
  | noWrite
  | mayWrite
  | unknown
  deriving Repr, DecidableEq

inductive Outcome where
  | normal
  | error
  deriving Repr, DecidableEq

abbrev State := Nat → Option Int

def observe (σ : State) (r : Nat) := σ r

abbrev validBinding (σ : State) (r : Nat) := observe σ r ≠ none

def store (σ : State) (r : Nat) (v : Option Int) : State :=
  fun k => if k = r then v else σ k

def enter (σ : State) (formal actual : Nat) : State :=
  store (fun _ => none) formal (σ actual)

def acyclic (active : List Nat) : Stmt → Bool
  | .call d _ _ p => !(active.contains d) && acyclic (d :: active) p
  | .seq a b | .branch a b => acyclic active a && acyclic active b
  | _ => true

abbrev wellFormed (p : Stmt) := acyclic [] p = true

inductive Exec : Stmt → State → Outcome → State → Prop where
  | skip (σ : State) (o : Outcome) : Exec .skip σ o σ
  | write (k : Nat) (v : Int) (σ : State) : Exec (.write k) σ .normal (store σ k (some v))
  | unsupported (σ τ : State) (o : Outcome) : Exec .unsupported σ o τ
  | seq {a b σ μ τ o} : Exec a σ .normal μ → Exec b μ o τ → Exec (.seq a b) σ o τ
  | stop {a b σ τ} : Exec a σ .error τ → Exec (.seq a b) σ .error τ
  | yes {a b σ τ o} : Exec a σ o τ → Exec (.branch a b) σ o τ
  | no {a b σ τ o} : Exec b σ o τ → Exec (.branch a b) σ o τ
  | call {d formal actual body σ τ o} :
      Exec body (enter σ formal actual) o τ →
      Exec (.call d formal actual body) σ o (store σ actual (τ formal))

def merge : Verdict → Verdict → Verdict
  | .unknown, _ | _, .unknown => .unknown
  | .noWrite, .noWrite => .noWrite
  | _, _ => .mayWrite

def check : Stmt → Nat → Verdict
  | .skip, _ => .noWrite
  | .write k, r => if r = k then .mayWrite else .noWrite
  | .unsupported, _ => .unknown
  | .seq a b, r | .branch a b, r => merge (check a r) (check b r)
  | .call _ formal actual body, r =>
      let effect := check body formal
      if r = actual then effect else if effect = .unknown then .unknown else .noWrite

theorem merge_safe (x y : Verdict) :
    merge x y = .noWrite ↔ x = .noWrite ∧ y = .noWrite := by
  cases x <;> cases y <;> decide

theorem preserve {p : Stmt} {r : Nat} {σ σ' : State} {o : Outcome}
    (e : Exec p σ o σ') (h : check p r = .noWrite) : σ' r = σ r := by
  induction e generalizing r with
  | skip => rfl
  | write k v σ =>
      by_cases he : r = k
      · simp [check, he] at h
      · simp [store, he]
  | unsupported => simp [check] at h
  | seq _ _ ih₁ ih₂ =>
      simp only [check, merge_safe] at h
      exact (ih₂ h.2).trans (ih₁ h.1)
  | stop _ ih | yes _ ih =>
      simp only [check, merge_safe] at h
      exact ih h.1
  | no _ ih =>
      simp only [check, merge_safe] at h
      exact ih h.2
  | @call d formal actual body σ τ o run ih =>
      by_cases he : r = actual
      · subst r
        simp only [check, if_pos rfl] at h
        simpa [store, enter] using (ih (r := formal) h)
      · simp [store, he]

theorem sound {p : Stmt} {r : Nat} {σ σ' : State} {outcome : Outcome}
    (_wf : wellFormed p) (_bound : validBinding σ r) (h : check p r = .noWrite)
    (e : Exec p σ outcome σ') : observe σ' r = observe σ r := by
  exact preserve e h

end Frame
