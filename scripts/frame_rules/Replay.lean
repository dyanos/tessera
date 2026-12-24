import Frame

open Frame
namespace Replay

def select (keepNo keepMay : Bool) : Verdict → Verdict
  | .noWrite => if keepNo then .noWrite else .unknown
  | .mayWrite => if keepMay then .mayWrite else .unknown
  | .unknown => .unknown

theorem sound {p : Stmt} {r : Nat} {σ σ' : State} {o : Outcome} {n m : Bool}
    (wf : wellFormed p) (bound : validBinding σ r) (h : select n m (check p r) = .noWrite)
    (e : Exec p σ o σ') : observe σ' r = observe σ r := by
  apply Frame.sound wf bound _ e
  cases hx : check p r <;> cases n <;> cases m <;> simp [hx, select] at h ⊢

end Replay

#print axioms Frame.sound
#print axioms Replay.sound
