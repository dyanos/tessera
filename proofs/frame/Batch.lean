import Std

namespace Batch

variable {α β μ : Type}

structure Frame (α β : Type) where
  pending : List α
  attempts : List α
  success : List β
  errors : List α
  cursor : Nat

structure State (α β μ : Type) where
  frame : Frame α β
  context : μ

structure Callbacks (α β μ : Type) where
  work : α → State α β μ → Except Unit β × State α β μ
  recover : α → State α β μ → State α β μ

def Preserves (jobs : Callbacks α β μ) : Prop :=
  (∀ x s, (jobs.work x s).2.frame = s.frame) ∧
  (∀ x s, (jobs.recover x s).frame = s.frame)

abbrev Event (α β : Type) := α × Except Unit β

def successOf (ev : Event α β) : Option β :=
  match ev.2 with
  | .ok y => some y
  | .error _ => none

def errorOf (ev : Event α β) : Option α :=
  match ev.2 with
  | .ok _ => none
  | .error _ => some ev.1

def commit (f : Frame α β) (ev : Event α β) : Frame α β where
  pending := f.pending.tail
  attempts := f.attempts ++ [ev.1]
  success := f.success ++ (successOf ev).toList
  errors := f.errors ++ (errorOf ev).toList
  cursor := f.cursor + 1

def step (jobs : Callbacks α β μ) (s : State α β μ) (x : α) : State α β μ × Event α β :=
  let (out, temp) := jobs.work x s
  let next := match out with
    | .ok _ => temp
    | .error _ => jobs.recover x temp
  ({next with frame := commit next.frame (x, out)}, (x, out))

def run (jobs : Callbacks α β μ) : Nat → State α β μ → State α β μ × List (Event α β)
  | 0, s => (s, [])
  | n+1, s =>
    match s.frame.pending with
    | [] => (s, [])
    | x :: _ =>
      let first := step jobs s x
      let rest := run jobs n first.1
      (rest.1, first.2 :: rest.2)

def Exact (s : State α β μ) (n : Nat) (r : State α β μ × List (Event α β)) : Prop :=
  r.1.frame.pending = s.frame.pending.drop n ∧
  r.1.frame.attempts = s.frame.attempts ++ s.frame.pending.take n ∧
  r.1.frame.success = s.frame.success ++ r.2.filterMap successOf ∧
  r.1.frame.errors = s.frame.errors ++ r.2.filterMap errorOf ∧
  r.1.frame.cursor = s.frame.cursor + n ∧
  r.2.map Prod.fst = s.frame.pending.take n

variable (jobs : Callbacks α β μ) (h : Preserves jobs)

include h

theorem step_frame (s : State α β μ) (x : α) :
    (step jobs s x).1.frame = commit s.frame (step jobs s x).2 ∧
    (step jobs s x).2.1 = x := by
  cases hw : jobs.work x s with
  | mk out temp =>
    have hwork := h.1 x s
    rw [hw] at hwork
    change temp.frame = s.frame at hwork
    cases out <;> simp [step, hw, hwork, h.2]

theorem decreases (s : State α β μ) (x : α) (xs : List α)
    (hp : s.frame.pending = x :: xs) :
    (step jobs s x).1.frame.pending.length < s.frame.pending.length := by
  rw [(step_frame jobs h s x).1]
  simp [commit, hp]

theorem «prefix» (n : Nat) (s : State α β μ) (hn : n ≤ s.frame.pending.length) :
    Exact s n (run jobs n s) := by
  induction n generalizing s with
  | zero => simp [Exact, run]
  | succ n ih =>
    cases hp : s.frame.pending with
    | nil => simp [hp] at hn
    | cons x xs =>
      have hs := step_frame jobs h s x
      have rest := ih (step jobs s x).1 (by
        rw [hs.1]
        simpa [commit, hp] using hn)
      rcases rest with ⟨a, b, c, d, e, f⟩
      simp only [hs.1, commit, hp, List.tail_cons] at a b c d e f
      cases ho : successOf (step jobs s x).2 <;>
        cases he : errorOf (step jobs s x).2 <;>
          simp [Exact, run, hp, a, b, c, d, e, f, hs.2, List.filterMap_cons,
            ho, he, Nat.add_assoc, Nat.add_comm 1 n]

theorem complete (s : State α β μ) :
    Exact s s.frame.pending.length (run jobs s.frame.pending.length s) ∧
    (run jobs s.frame.pending.length s).1.frame.pending = [] ∧
    (run jobs s.frame.pending.length s).2.length = s.frame.pending.length := by
  have hp := Batch.prefix jobs h s.frame.pending.length s (Nat.le_refl _)
  refine ⟨hp, ?_, ?_⟩
  · rw [hp.1, List.drop_length]
  · simpa using congrArg List.length hp.2.2.2.2.2

end Batch
