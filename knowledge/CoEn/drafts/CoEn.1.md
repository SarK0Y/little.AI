# CoEn.1: Context Engine (spec draft)

Core idea (from CoEn.0): CoEn handles contexts with 3-SAT.
CoEn.1 pins down the data model and the mask (LCM) semantics agreed so far.
Everything compiles to plain 3-CNF, so `c_3sat` is used unchanged.

## 1. Principles

1. **One format.** Every context, however abstract, ends up as a 3-CNF (DIMACS) for the solver.
2. **Atoms are CNFs.** An atom is a whole CNF. A CNF of one clause, or of one unit `(l)`, is still an atom.
3. **Atoms nest.** A CNF whose literals are atoms is itself an atom. Abstraction depth = nesting depth.
4. **Emptiness is information.** The empty state of an atom is an object of its own and can be used by rules ("no detector triggered" is evidence).
5. **Sharp edges get smoothed by layers.** If a rule of the engine is too hard (e.g. "an empty atom can never hold"), it is not hard-coded: it becomes a clause set that a mask layer can switch, flip or drop.

## 2. Objects

For every atom `A` there are two boolean variables:

| Var | Meaning |
|---|---|
| `v(A)` | the CNF of `A` holds |
| `e(A)` | `A` is empty: nothing in it fired / was triggered / is active |

- **Base atom:** a unit over a raw datum. `v` = the datum's literal, `e` = the datum was not triggered.
- **Composite atom:** `v(A)` is the conjunction of its clauses, each clause a disjunction of child literals (`v(child)`, `e(child)` or negations). `e(A)` is true when all of its children are empty.
- **Default consistency rule (a layer, see 4):** `(¬v(A) ∨ ¬e(A))`: an empty atom does not hold in the normal sense.

Raw data and metadata (CoEn.0) hang off base atoms; they are never touched by masks.

## 2.1 Maybe atoms

A maybe atom is a conditional rule `M: A0, ..., Am |- B0, ..., Bn (P)` where `P = P(B | A)`.

- **Gate.** `M` has one gate variable `g_M`, independent of everything else, with `P(g_M) = P`. One gate per rule instance; a rule used on several premise sets is several instances.
- **Hard part (CNF).** For each conclusion: `(!A0 | ... | !Am | !g_M | Bj)`, chained to width 3 as in section 3. Given the premises, `P(Bj) = P`; the conclusions fire together (one `P` for the whole output).
- **Soft part (SCM).** `P` is the weight of `g_M` (`P` when on, `1 - P` when off). The solver never sees it.
- **Closure (optional layer).** `P(B|A) = P` leaves `B` unconstrained when the gate is off. To say "`B` holds only through this rule", add `(!Bj | A0) ... (!Bj | g_M)` style closure clauses (`Bj => A and g_M`). This is a switchable default like the consistency rule.
- **Masks.** `M` is an atom like the others: `v(M)`, `e(M)` (`e(M)` = premises not all true, the rule did not fire). L2 flip on `g_M` reads the rule as `P(B|A) = 1 - P`.
- **Probabilities.** The solver finds worlds; `P(query)` is the weighted count of satisfying worlds. Evidence updates automatically (`A` true and `B` observed false leave only worlds with `g_M` off).

## 3. Encoding to 3-CNF

Composite atoms are encoded Tseitin-style, so clause width stays at 3:

- each clause `C_j = (l1 ∨ ... ∨ lk)` gets an auxiliary `c_j ⇔ C_j`; clauses with `k > 3` are split with fresh chain variables;
- `v(A) ⇔ c_1 ∧ ... ∧ c_m` is encoded as `(¬v(A) ∨ c_j)` for each `j`, and `(v(A) ∨ ¬c_1 ∨ ... ∨ ¬c_m)` chained into width 3 with auxiliaries;
- `e(A)` likewise as the conjunction of the children's `e`.

Auxiliary variables are bookkeeping and are dropped when a model is mapped back.

## 4. LCM: Logic Context Mask

The LCM is a stack of layers. It does not change the raw data; it changes how atoms read in a given context.

| Layer | Switch | Effect |
|---|---|---|
| 1 | presence, per atom: on / off | an off atom's `v(A)` is removed from the CNF |
| 2 | polarity, per atom: normal / flipped | flipped: "false is true". Literals of `A` are inverted in every clause |
| 3 | emptiness setting, per atom: content / empty / non-empty / removed | decides `e(A)`: defined by content, asserted true, asserted false, or deleted |
| 4-6 | counting policy: where, when, how | how `P` of maybe atoms is counted from raw data (section 5) |
| 7+ | custom layers | not predefined: a custom layer is an atom built through abstractions (see below) |

Per-atom result (L3 is set per atom and applies whether the atom is on or off):

| L1 | L3 | `v(A)` | `e(A)` | Reading |
|---|---|---|---|---|
| on | content | live (polarity from L2) | defined by content (see 2) | the object is present, silence means what its content says |
| on | empty / non-empty | live | asserted true / false | context overrides what the silence means |
| off | empty | deleted | asserted true | absence is itself an object ("no clouds" = sunny day) |
| off | non-empty | deleted | asserted false | the object is absent, yet its silence is asserted to not hold |
| off | removed | deleted | deleted | irrelevant in this context |

- L2 acts on both `v(A)` and `e(A)`: the same silence can read as "all clear" in one context and "sensors dead" in another.
- Masks apply at every nesting level, with their own bits per atom. A clause or a unit that forms an atom is masked like any other atom.
- **Custom layers.** Layers 1-6 are built in. Any further layer is constructed through abstractions: it is an atom (a CNF) like all others, so it can be nested, switched, flipped or dropped by other layers, and a mask can be switched by another mask. Engine defaults (consistency rule, closure, `P` at `n = 0`) are such atoms: a context includes them or not, and has no hard-coded "smoothing layers".
- **Two-way.** Mask bits (`on_i`, `flip_i`, the L3 setting) are ordinary CNF variables. A masked literal is `on_i AND (v_i XOR flip_i)`, encoded to width 3 with auxiliaries. A **context** is a set of unit clauses fixing the mask bits; left free, the solver can search for a mask. A custom layer is a CNF over atoms *and* mask bits, so masks act on atoms and atoms act on masks.
- Emptied clauses are never dropped or declared UNSAT by the engine. They are `e`-objects and the context decides their meaning.

Application order for one query with fixed masks (with free mask bits, steps 1-3 are part of the encoding and the solver decides them):

1. select atoms (L1 on, or L1 off with L3 kept);
2. apply L2 flips to the literals of selected atoms;
3. delete literals of removed atoms, assert `e(A)` for off-kept atoms;
4. add the atoms of the custom layers (defaults and user-defined);
5. encode to 3-CNF (section 3), run the solver;
6. map the model back (undo flips by XOR, drop auxiliaries).

## 5. SCM: Statistical Context Mask

The SCM holds the probabilities of maybe atoms (section 2.1). `P` is an input: **written** from external data, or **counted** from raw data.

- Store counts, not just `P`: `n(A)` and `n(A and B)`. `P = n(A and B) / n(A)` is derived; `n(A)` is the confidence. A written `P` is a context with the counting layers switched off.
- Counting reads the raw data **through the LCM**: "the premises held" is evaluated under the current mask, so the same data gives different counts and different `P` in different contexts.
- How, where and when to count are layers (proposal, extends the layer table in section 4):

| Layer | Question | Examples |
|---|---|---|
| 4 | where (scope) | all data, one source, time window, records matching the context |
| 5 | when (timing) | live, recount on mask change, frozen, cached with incremental updates |
| 6 | how (estimator) | plain ratio, prior / smoothing, minimum `n` (below it `P` is unknown), decay of old records |

- Engine defaults (consistency rule, closure, `P` at `n = 0`) are custom layers (section 4), not built-in ones.
- Weighted counting of worlds is an optional back end, not part of the core: `P` is mostly given, not inferred.

## 6. Mapping to the repo

- `knowledge/c_3sat/build/3sat <file.cnf>` is the back end. Exit codes: 0 SAT, 3 UNKNOWN (budget), 4 structural UNSAT. Local search cannot prove UNSAT; use `goc.*` / `tools/dpll_solve.c` for refutation at moderate sizes.
- Milestone 1 (proposal): a small CoEn front end that
  1. loads atoms (nested CNFs) and an LCM,
  2. compiles masked context to DIMACS,
  3. calls `3sat`,
  4. maps the model back to atoms and reports `v`/`e` per atom.

## 7. Bootstrap: instincts and reflexes

The first atoms are written by developers by hand. They are the initial instincts and reflexes with which the system acquires new knowledge from its environment:

- **Readers:** base atoms that define how to evaluate raw input (the detectors). The raw record format is whatever the seed readers consume; the engine does not fix it.
- **Seed rules and maybe atoms:** innate knowledge, with written `P`.
- **Seed templates:** reflexes that create new atoms from data, e.g. "count how often A and B co-occur and create a maybe atom `A |- B (P)`" (counting layers, section 5).
- **Seed masks and layers:** the initial contexts and the engine defaults as custom layers.

Acquired atoms are ordinary atoms afterwards: nested, masked and counted like hand-written ones.
