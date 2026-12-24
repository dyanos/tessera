import Frame

open Frame

def parseStmt (tokens : List String) : Option Stmt := do
  let mut stack : List Stmt := []
  for token in tokens do
    match token.splitOn ":" with
    | ["s"] => stack := .skip :: stack
    | ["u"] => stack := .unsupported :: stack
    | ["w", loc] => stack := .write (← loc.toNat?) :: stack
    | ["c", declId, formal, actual] =>
        let body :: rest := stack | none
        stack := .call (← declId.toNat?) (← formal.toNat?) (← actual.toNat?) body :: rest
    | [";"] | ["b"] =>
        let b :: a :: rest := stack | none
        stack := (if token = ";" then .seq a b else .branch a b) :: rest
    | _ => none
  let [body] := stack | none
  return body

def verdictName : Verdict → String
  | .noWrite => "NO_WRITE"
  | .mayWrite => "MAY_WRITE"
  | .unknown => "UNKNOWN"

def validate (line : String) : Option String := do
  let [left, right] := line.splitOn "|" | none
  let words := fun (s : String) => (s.trim.splitOn " ").filter (· != "")
  let "F1" :: declId :: index :: size :: claim :: source := words left | none
  let candidate := words right
  let d ← declId.toNat?
  let r ← index.toNat?
  guard (source.length = (← size.toNat?) ∧ source.length ≤ 4096)
  guard (source = candidate)
  let body ← parseStmt source
  guard (acyclic [d] body)
  let result := verdictName (check body r)
  guard (result = claim)
  return s!"OK {d} {r} {result}"

def main (args : List String) : IO UInt32 := do
  let input ← match args with
    | [] => do
        let stdin ← IO.getStdin
        let mut text := ""
        repeat
          let line ← stdin.getLine
          if line.isEmpty then break
          text := text ++ line
        pure text
    | [file] => IO.FS.readFile file
    | _ => return 1
  let mut results := #[]
  for line in input.trim.splitOn "\n" do
    let some result := validate line | return 1
    results := results.push result
  for result in results do IO.println result
  return 0
