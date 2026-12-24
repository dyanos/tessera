open Batch
set_option format.width 300
variable {α β μ : Type} (jobs : Callbacks α β μ) (h : Preserves jobs)
    (s : State α β μ)

include h in
example (n : Nat) (hn : n ≤ s.frame.pending.length) :
    Exact s n (run jobs n s) := Batch.prefix jobs h n s hn

include h in
example (x : α) (xs : List α) (hp : s.frame.pending = x :: xs) :
    (step jobs s x).1.frame.pending.length < s.frame.pending.length :=
  Batch.decreases jobs h s x xs hp

include h in
example : Exact s s.frame.pending.length (run jobs s.frame.pending.length s) ∧
    (run jobs s.frame.pending.length s).1.frame.pending = [] ∧
    (run jobs s.frame.pending.length s).2.length = s.frame.pending.length :=
  Batch.complete jobs h s

def demo : Callbacks Nat Nat Unit where
  work x st := (if x == 2 then .error () else .ok x, st)
  recover _ st := st

def initial : State Nat Nat Unit := ⟨⟨[1, 2, 3], [], [], [], 0⟩, ()⟩

example : Preserves demo := by constructor <;> intros <;> rfl
example : (run demo 3 initial).1.frame.attempts = [1, 2, 3] := by decide
example : (run demo 3 initial).1.frame.success = [1, 3] := by decide
example : (run demo 3 initial).1.frame.errors = [2] := by decide

def broken : Callbacks Nat Nat Unit :=
  {demo with recover := fun _ st => {st with frame := {st.frame with success := []}}}

example : ¬ Preserves broken := by
  intro hbad
  have he := congrArg Frame.success (hbad.2 2 ⟨⟨[2], [1], [1], [], 1⟩, ()⟩)
  simp [broken] at he

#print axioms Batch.prefix
#print axioms Batch.decreases
#print axioms Batch.complete
