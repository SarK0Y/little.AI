- # Goc.0 (based on goc.4, file: goc.0.c).

  - Key difference: it picks the next var which belongs to a clause w/ maximum hits where that var becomes 0.

  # Core Goal.

  - It pushes the DoU effect.

  # Definition.

  - DoU - Domino of Units.

  # Implementation (src/goc.0.c)

  - hit = fixed var counted on every clause holding it (as in goc.4); a hit "becomes 0" when it makes its literal false (nfalse).
  - Candidate clauses: no hit has made them true, and an unhit variable is left. Level = nfalse (capped at 7). Levels are kept incrementally (O(1) per touched clause in assign/undo), so a pick is O(1)+clause length.
  - Pick: random clause of the highest non-empty level, random unhit var inside it.
  - First branch makes the picked literal 0 (-DG0_LITFALSE=0: x = 0 as in goc.4); second branch is the other value.
  - Reduce / Verify / Dead_Branch / Luby restarts: unchanged, so soundness and completeness (UNSAT proof) are goc.4's.