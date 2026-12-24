import Frame

open Frame

example : check .skip 0 = .noWrite := by decide
example : check (.write 1) 0 = .noWrite := by decide
example : check (.write 0) 0 = .mayWrite := by decide
example : check (.branch .skip (.write 0)) 0 = .mayWrite := by decide
example : check (.seq (.write 1) .skip) 0 = .noWrite := by decide
example : check (.seq (.write 0) .unsupported) 0 = .unknown := by decide
example : check (.call 1 3 0 (.write 3)) 0 = .mayWrite := by decide
example : check (.call 1 3 2 (.write 3)) 0 = .noWrite := by decide
example : check (.call 1 3 0 (.write 0)) 0 = .noWrite := by decide
example : check (.call 1 3 2 .unsupported) 0 = .unknown := by decide
example : check .unsupported 0 = .unknown := by decide

def badRule (_ : Stmt) (_ : Nat) : Verdict := .noWrite

example : ∃ (p : Stmt) (σ σ' : State) (r : Nat),
    wellFormed p ∧ validBinding σ r ∧ badRule p r = .noWrite ∧
    Exec p σ .normal σ' ∧ observe σ' r ≠ observe σ r := by
  let σ : State := fun _ => some 0
  exact ⟨.write 0, σ, store σ 0 (some 1), 0, by decide, by decide, rfl,
    .write 0 1 σ, by decide⟩

example : ∀ (p : Stmt) (σ σ' : State) (r : Nat) (o : Outcome),
    wellFormed p → validBinding σ r → check p r = .noWrite →
    Exec p σ o σ' → observe σ' r = observe σ r := by
  intro p σ σ' r o wf valid safe run
  exact sound wf valid safe run

#print axioms Frame.sound
