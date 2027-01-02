# Chessy.CoEn

First CoEn application: a chess engine in C whose move choice is a context query (see `../CoEn/drafts` and `CoEn.1.md`).

| File | Role |
|---|---|
| `chess.c/.h` | board, legal movegen, castling/ep/promotion, FEN, perft (verified on 5 standard positions) |
| `coen.c/.h` | CoEn core: atoms with `v`/`e`, rule atoms grouped in modules, LCM L1 (on/off), L2 (polarity flip), L3 (emptiness setting), compile to 3-CNF, built-in DPLL |
| `chessy.c` | detectors (seed reflexes), context selector, move choice, game memory, UCI loop |
| `kaa/` | bootstrap atom rules and the home for acquired knowledge |
| `match.py` | plays two UCI engines against each other (`pip install chess`) |
| `lichess_bot.py` | streams Lichess bot events and plays standard-chess games through the UCI engine |

## How a move is chosen
1. **Detectors** observe each legal move: MATE, STALE, CHECK, WINS/LOSES (static exchange), HANG, TRADE, DEVELOP, CENTER, CASTLE, KINGACT, PUSH, REPEAT, plus the memory atoms and the derived `_castle`, `No_moves_left`, `Move_king`, `fair_exchange`, `AL`, `good_potential`, `attack`, `blockade`, `clearance`, `mutual`, `mate_threat`, and `fast_karma` atoms. Each atom is *triggered* (`v`) or *silent* (`e`); silence is used as information (`-e:HANG` = "nothing hangs").
2. **Seed rules** (3-CNF) derive the output atoms STRONG / GOOD / BAD / FORBID.
3. **Context (LCM)** from phase and material switches rule modules (opening / middlegame / endgame, draw-avoid vs draw-seek, trades) and flips the polarity of TRADE when behind.
4. Per move the masked CNF plus observations is compiled and DPLL asks which outputs are *forced*. Candidate ordering uses the derived outputs and the strategic and per-atom Kaa instincts, then the CoEn score; optional policies can further change how the workable set is selected.

## Search depth

Set the brute-force iterative-deepening limit directly on the Chessy executable with `--depth N` (valid range 1–64; default 6). Both `./chessy --depth 8 bestmove` and `./chessy --depth=8 bestmove` work; the flag may appear before or after the mode. The command-line value overrides `CHESSY_DEPTH`. This controls the existing narrowed-root alpha-beta search, not the CoEn candidate-generation stage; the node budget remains controlled by `CHESSY_NODES` (default 6000).

### Piece economy and tempo (experimental)

Enable the BF horizon evaluator with `--piece-economy` (disable explicitly with `--no-piece-economy`). It tracks each piece by identity through the search and charges a repeated-move cost whenever the same piece moves for a second or later time in the searched line. The default is 32 centipawns per repeat; tune it with `--pe-repeat-cost N` (1–64). At the horizon it also rewards legal checking continuations (34 cp each) and a smaller capped mobility term (2 cp per legal move, up to 24 moves). King safety is represented by a 10 cp penalty per attacked square in the king's adjacent ring and a 60 cp penalty when currently in check. Negamax still searches the opponent's legal replies full-width, so initiative is assessed adversarially rather than assuming the opponent cooperates.

This is deliberately an experiment, not a claim that raw legal mobility equals initiative. In a fixed-ply search the total number of moves per side is largely fixed, so the first version measures *move concentration*: it discourages repeatedly spending tempi on one piece while other pieces remain undeveloped. The feature affects BF search only; it does not alter CoEn atoms, AL, forest data, or candidate generation. Example: `CHESSY_POLICY=bf CHESSY_SMALL=32 ./chessy --piece-economy --pe-repeat-cost 32 --depth 8 bestmove`.

### pawn-1st (--pawn-1st)

A protected pawn runs as far as it can, and the rear keeps up. The lead pawn is the most advanced open pawn of the lowest file tier (d/e pawns may run to the 6th rank, c/f to the 5th, b/g and a/h to the 4th; with at most four pieces left, every pawn runs). Each turn, among the moves that pass a shallow material search (within `FA_MARGIN` of the best, `gain >= threat`) and leave the pawn safe: a **breached** pawn (attacked beyond its defence) is mended by the cheapest patch; otherwise the pawn is **pushed** when the new square holds; otherwise a **prepare** move is made — the cheapest move after which a push would hold. The further the pawn has run, the more **rear** must stand behind it (developed knights/bishops, a castled king, the king's pawn shield, a defender of the lead pawn): when the rear is short, a **build-rear** move is made instead of pushing. Nothing fits: the decision passes on to the normal policy path. `--pawn-1st` is the **top of the decision stack**: the strong opening, the perhaps prefix, the sub-prefix, fusion and the book PREFIX all fall behind it — only the `EXACT_PREFIX` instinct (a remembered line against this very opponent) and a mate in hand outrank the pawn run. `CHESSY_P1_MIN`, `CHESSY_P1_MARGIN` and `CHESSY_P1_SUPPORT=0` tune the gate; the UCI info string reports the reason as `pawn-1st="push of the pawn on d2 (support 2/0)"`.

**Rear-material mobility.** The build-rear, prepare and patch choices rank ties by how many squares our knights, bishops, rooks and queen could reach after the move — the development that leaves the rear material most mobile wins over an equally-supportive shuffle. `CHESSY_P1_MOB=0` switches these mobility tiebreakers off (the first version, for comparison). The note reports the gain, e.g. `pawn-1st="build-rear of the pawn on d5 (support 1/2, mob 23->29)"`.

**The rear rules.** (1) *Pieces stay behind pawns — their role is to support the backyard.* Every piece move the layer picks ends strictly behind the pawn front (the most advanced own pawn); a piece may cross the front only when no behind variant exists. `CHESSY_P1_BACK=0` switches it off. (2) *No pawn twice in a row.* When the lead pawn is the one our own previous move just pushed, re-pushing it is the last resort: first another pawn runs (centre first, as the lead itself is chosen), then a prepare, and the same-pawn push only when nothing else fits. `CHESSY_P1_REPEAT=0` switches it off. In direct play (60 games, alternating colours), the version with both rules beats the version without them +15 =45 -0 (62.5% of the points, no losses).

**The five rules.** All five are on by default; `CHESSY_P1_RULES=0` switches them off together (the two-rule version, for comparison).

1. **Prevent check.** A candidate that leaves the rival a materially safe check (its checking piece lands unattacked, or defended) is refused in the strict pass; when nothing can prevent the check, the pass relaxes. Example: after `1.d4 e6` the rival already threatens `...Bb4+` through the emptied c3/d2 squares, so the strict pass refuses `2.e4` (the check stays open) and plays `2.c3` (it blocks the checking line).
2. **Occupy the centre with pieces, behind the pawns as long as possible.** Among equal candidates the piece move that lands on the d/e files wins the tiebreak, still subject to the pieces-behind-pawns rule above.
3. **When the centre is occupied, move flanked pawns to block or prevent rival actions.** Once both own centre pawns are advanced, a flank pawn push that lands directly in front of a free enemy pawn (blocking its advance; a centre pawn counts more) or where it attacks enemy material (heavier material counts more) outranks the centre push: `pawn-1st="flank (block the rival) of the pawn on d4 (support 1/1)"`.
4. **Watch the rival's preparation and concentrate where the breach is most possible.** Every attack needs its plies, so the piece the rival's *last move* put on the board is the assault signal (the FA logic in miniature): our material it now attacks beyond defence marks the breach spots, and the layer plays a **cover** move — retreating that material to a safe square (still behind the pawn front) or defending it so the attack no longer wins — above pushing: `pawn-1st="cover (guard the rival's target) of the pawn on d4 (support 3/1)"`.
5. **Keep our material as safe as possible; make exchanges with minimal losses.** Ties among equal candidates break by the least material left hanging (`threat` ascending) before the search score.
6. **The kick list tops the whole stack, then `--pawn-1st`.** Before any step runs, a move the kick list ranks below `--wall-kick` (default 50) is refused, and every step respects that: the exact prefix and its instinct, the strong opening, `--pawn-1st` and all the steps after it. The next step then supplies another move. `why` prints `kick-list (top): n of m moves refused` when it refuses any.
7. **`--pawn-1st` tops the decision stack** — see above: the prefix, sub-prefix, fusion, book PREFIX and even the strong opening all fall behind the pawn run.

In direct play (60 games, alternating colours), the five-rule version beats the two-rule version +16 =44 -0 (63.3% of the points, no losses) and stays far ahead of the no-flag baseline. The earlier mobility version had beaten the first pawn-1st version +28 =172 -0 over 200 games and the baseline +59 =41 -0 over 100.

**Formation durability (`dur`).** How crackable our current formation is: `CHESSY_DURABLE=file` loads a table of lines `key crack-rate` (the share of sampled lines in which that exact formation of ours was later cracked — the score fell by 100 cp or more within 20 moves); unknown formations count as the class average, so only measured ones move the order. It feeds two places: the **`dur` voter** (among the moves a shallow material search accepts, the one that reaches the most durable formation; it abstains when none differs, and votes only when explicitly named in `--voters LIST`) and a **durability tiebreaker inside the sub-prefix step** (at equal won/draw standing, the sub-prefix move that reaches the least crackable formation wins). With no table loaded the class average applies — measured on 7,500 forest lines, the least crackable class is no advanced d/e pawns with the king queenside (0.10) and the most crackable an advanced e-pawn without its d-neighbour with the king queenside (0.45).

### Strong openings (-strong-opening)

`-strong-opening [NAME]` (also `--strong-opening`, `--strong-opening=NAME`) makes the engine run a built-in, well-established opening line from the start of the game, ahead of every guidance step except `--pawn-1st` (which tops the whole stack — see its section). The full guidance order becomes:

0. **pawn-1st** (`--pawn-1st`): the pawn run outranks the opening line itself; only the `EXACT_PREFIX` instinct and a mate in hand are above it.
1. **Strong opening**: with a NAME the named opening runs; with the bare flag one of the built-in openings is drawn at random on the engine's first move of every game (`CHESSY_SEED=N` makes the draw repeatable). While the game stays on the line, the line's next move is played.
1.1. **Standard defense/attack for the strong opening**: the line gave no move this turn (the game left it, the line is exhausted, or a gate refused it) but the game is still in its opening phase, so the position is settled the way theory settles a deviation — material first, before any recorded perhaps line is consulted:
    - **attack** — a mate in hand, or the best capture that wins material outright (static `net > 0`): the standard refutation of a loose deviation;
    - **defense** — the opponent wins material on its next move if we pass: a move that leaves nothing behind and passes a shallow material search, else the search's best move
2. Fallback to the **prefix** (the usual piece-economy opening guidance below).
3. Fallback to the **sub-prefix**.
4. Fallback to **fusion**.
Last, when no later step (including racy assaults) gave a move in the opening phase: a normal development move (a knight or bishop from its home rank, castling, a `c`–`f` pawn) that passes the same search.
With the bare flag the opening is drawn only among those that fit the moves already played, and redrawn if the game leaves it but still fits another.
5. The other modes (the mode's own behavior: voters, racy assaults, the policy fallback).

A mate in hand and the explicit `EXACT_PREFIX` instinct still take precedence over the opening line. The opening is matched by Chessy's full position hash, so either colour can follow any opening — the engine plays the line's moves for its own side, and an opponent deviation simply leaves the line (a transposition back into it resumes it). Once the game leaves the line, or the line is exhausted, step 1.1 applies first, then the engine falls through to steps 2–5 in their usual order. Because the strong openings are built-in (not forest data), the step also works with `CHESSY_PERHAPS=none` and after `-no-forest` — then the fallback goes straight to the mode's own behavior. Safety gates still apply: the move must be legal, leave the king safe and not walk into mate in one; unlike the perhaps prefix, a curated line may offer material (the Queen's Gambit `c2c4` is exactly that), so the static material-loss and pace gates of the prefix layer do not apply. Step 1.1 runs only while the game is still in the LCM opening phase (≤ 10 full moves with non-pawn material on both sides) and only in a game that carries a strong opening.

Example: after `1.e4 e5 2.Nf3` the Italian line's move is `3.Bc4`, but the deviation `2...d5!?` attacks the undefended e4 pawn, so 1.1's defense answers `3.Nc3` (defends e4 while developing) instead of consulting a recorded line; after `1.e4 e5 2.Nf3 Nc6 3.Bc4 f5??` the 1.1 attack punishes it with `4.exf5` before the prefix is consulted.

NAME is matched case-insensitively, in full or as a unique prefix (`sicilian` → Sicilian Defence); an unknown or ambiguous name is an error listing the available openings. The built-in table (22 openings): Italian Game, Ruy Lopez, Scotch Game, Vienna Game, Sicilian Defence (Najdorf setup), French Defence, Caro-Kann Defence, Pirc Defence, Scandinavian Defence, Queen's Gambit, Slav Defence, King's Indian Defence, Grünfeld Defence, Nimzo-Indian Defence, Queen's Indian Defence, Catalan Opening, English Opening, King's Indian Attack, London System, Réti Opening, Dutch Defence, Petrov Defence. The UCI `info string Chessy ...` line reports the source as `strong-opening=<name>` for the line itself and `strong-opening-std=attack|defense` for the 1.1 step, and `./chessy -strong-opening 'Italian Game' why` prints `path: strong-opening (Italian Game): e2e4` / `path: strong-opening standard attack (...): ...` / `path: strong-opening standard defense (...): ...` plus the reason when a gate refuses a move. The lines are legality-checked when first used; a bad line is dropped, never fatal.

### Piece-economy opening guidance (forest/perhaps prefixes)

With `--piece-economy`, from the start of the game the engine first follows a recorded opening line from `forest/perhaps` instead of searching. The archive is a set of SQLite shards in the `forest/perhaps/` directory (`*.db` files, read directly by the engine via system `libsqlite3` — no JSON, no `stable.tsv`, no Python needed at play time). The `-forest /path/to/forest` flag (also `--forest`) points the engine at another archive directory or single `.db` file; it wins over `CHESSY_PERHAPS` and the default. `CHESSY_PERHAPS` controls loading when no flag is given: unset defaults to `forest/perhaps`, a directory loads every `*.db` in it (in `alphasort` order), a file path loads that single `.db`, and `CHESSY_PERHAPS=none` (or an empty value) turns loading off. `-no-forest` (also `--no-forest`) switches all of it off: no archive or kick loading, no exact prefix, sub-prefix or fusion guidance, and no book-prefix or `CHESSY_OPPONENT_PREFIX` moves — the engine uses its normal policy path (`forest_enabled=0` in `-log` decision logs). The built-in strong openings are not forest data, so `-strong-opening` keeps working after it (with steps 2–4 of its order simply skipped).

Guidance runs whenever any guided mode is active (`guided()` = `--piece-economy`, `--good-positional-pressure`, `--max-legal-moves`, `--q-mobility`, `--pawn-1st`, the default-on racy assaults, `--voters`, or `-strong-opening`) and `perhaps` loaded at least one line. When it runs it applies in this order (and `--piece-economy` supplies the fallback evaluator when it is enabled; `--pawn-1st` tops the whole stack, and the strong opening and its standard defense/attack step run ahead of the rest):

1. Among prefixes that cover the current position, follow the one with the **fewest moves per piece** — the same move-concentration idea as the BF evaluator, measured on the recorded side's own moves of the line (first the smallest maximum moves by a single piece, then the fewest repeated moves).
1.1. Prefer prefixes recorded for the **won side** (result `"win"`).
1.2. Fall back to **draw** prefixes (result `"draw"`) when no won-side prefix covers the position.
1.3. When no exact prefix move is usable, try the **sub-prefix** and **fusion** steps (see "Sub-prefix switch" and "Fusion"), then fall back to the mode's own behavior — with `--piece-economy` and `--no-fa`, the original piece-economy horizon evaluator above.

**Random initial prefix.** On its first move of a game the engine draws one line at random among the prefixes that are long enough to be played, share the best available result (won before draw) and satisfy `lowest max moves per piece / line max moves per piece >= --tolerance-ratio` (default `0.75`, must be in `(0, 1]`). It then follows that line while it remains usable, after which the ranking above applies. `CHESSY_SEED=N` makes the draw repeatable and `CHESSY_SEED=0` turns it off.

Positions are matched by Chessy's full position hash (side to move, castling rights, en-passant state), so a branch can be consulted again after transpositions, and exact-prefix guidance naturally ends once the game leaves every stored line. Within one concentration class, prefixes with more observations win. The layer is a preference, not an obligation: an explicit `EXACT_PREFIX` instinct move and a mate in hand still take precedence. The UCI `info string Chessy ...` line reports the source as `piece-economy=prefix(perhaps-won, minimal moves per piece)` (or `perhaps-draw`), and `./chessy --piece-economy why` prints `path: piece-economy prefix (forest/perhaps, won side, minimal moves per piece): ...` and the reason when a gate refuses a move. An absent, empty or malformed archive is never an error — it simply means fallback applies.

**Length rule.** Every perhaps line keeps the whole-game length `nm` it was recorded from, and **`--prefix-len m`** (also `--prefix-len=m`; default **`m = 100`** plies) sets the **minimum** length of an acceptable prefix. A line with fewer than `m` plies (`nm < m`) is too short and is **cut off from contributing to the next move** in all three guidance steps — exact prefix (including the initial random draw), sub-prefix (none of its formations or moves match) and fusion (neither its positions nor its formations are re-entry targets, even via `--forest-bin`). A line of exactly `m` plies is acceptable. Raising `m` restricts guidance to longer recorded games; lowering it (e.g. `--prefix-len 1`) lets short lines guide again. Built-in `-strong-opening` lines and the kick list are separate and are not affected by `--prefix-len`. The value must be a positive integer, otherwise the engine exits with status 2 (`chessy: --prefix-len requires a positive integer (plies)`); it is logged in `-log` files (`prefix_len=` on the `perhaps:` line, and `prefix-len=` in compact logs when non-default). Exact prefix gate 0 also requires the line to reach at least the new game's ply count plus the 2nd moment (2 plies): once only one ply remains, the exact prefix is exhausted and sub-prefix / fusion / fallback take over. Lines are stored up to `PE_PFX_MOVES` = **768 plies** at load time (longer lines are truncated, never fatal), and at most `PE_PFX_MAX` = **200,000** lines are loaded. **Legality rule.** Every line is replayed from the initial position and checked for legality at load time — a line with an illegal ply is dropped outright — and the suggested move is still re-checked against the legal moves and safety gates at every consultation.

**Kicks and fast attack in tests.** Kicks (`### Kick list` below) are computed from the loaded `perhaps` lines and apply in every mode unless `CHESSY_KICK=none` or `CHESSY_PERHAPS=none`. Racy assaults (`fa`) are on by default and run after `perhaps` guidance; for pure piece-economy-versus-fallback checks use `--piece-economy` together with `--no-fa` (and `CHESSY_KICK=none` to isolate prefix moves from kicks). `CHESSY_PERHAPS=none` also skips archive loading and kick building, which makes engine startup ~0.05 s instead of ~7–11 s on the full archive.

## Additional move atoms

- **`_castle`** is a separate composite signal: it fires when any of `AP`, `IC`, or `PKT` fires. The original **`CASTLE`** atom remains the ordinary king-side/queen-side castling move detector.
- **`No_moves_left`** fires when the opponent has no legal reply after the candidate move (checkmate or stalemate).
- **`Move_king`** is the composite `No_moves_left OR _castle`.
- **`fair_exchange`** fires on a capture when the capturing piece and captured piece are the same class: queen-for-queen, rook-for-rook, pawn-for-pawn; bishop and knight count as interchangeable.
- **`AL`** now explores every legal capture continuation on the candidate move's destination square (a one-square exchange tree, not a general/deep search). It fires only when a line contains a `fair_exchange` by the player or ends in checkmate. Stalemate does not qualify. A check by itself is not enough: an empty check, or a checking line that can only continue by leaving the target square, is rejected. Among qualifying lines, AL chooses the one with the smallest net material sacrifice; that `AL` cost is also used as a ranking penalty between candidate moves, so a lower-cost accepted exchange is preferred. When `AL` is true and `AP` is false, a qualifying line that captures an enemy heavy piece (queen, rook, bishop, or knight) receives an additional urgency bonus; taking it on the candidate move is preferred over taking it later in the same exchange sequence. The bonus is applied only to accepted AL lines. Mate overrides material loss and has zero `AL` cost. `--atom-off fair_exchange` and `--atom-off MATE` disable those respective qualifying outcomes.
- **`blockade`** fires when the candidate lands on the square directly in front of an enemy pawn that was still free to advance, stopping its push. The ranking adds a small positional bonus for such moves, so the engine prefers to restrict enemy pawn expansion; `--atom-off blockade` removes both the observation and the bonus.
- **`clearance`** fires on a pawn move that opens lines for the mover's rooks, bishops, and queen (their total ray reach grows; promotions are excluded). The ranking adds a bonus graded by the number of squares the sliders gain, so our own pawns stop blocking the heavy pieces; `--atom-off clearance` removes both the observation and the bonus.
- **`mutual`** fires on any candidate move (piece and colour alike) that raises S(P), the number of directed protection relations between friendly pieces: a relation (defender, defended) exists when the defender attacks the defended piece's square, so a recapture is geometrically available if that piece is taken. The full protection graph is compared across the move with piece identity, so castling, en passant and promotions are handled and a defended piece that keeps its defender on a new square does not count as broken. The ranking adds `Score_support = alpha*dS - beta*B_existing`, where `dS = S(P_after) - S(P_before)` rewards newly established support and `B_existing` counts broken protection relations; the formula orders candidates exactly like `alpha*S_after - beta*B_existing` because `alpha*S_before` is constant within one position. `--atom-off mutual` removes both the observation and the bonus; `CHESSY_MUTUAL=0` switches the layer off, and `CHESSY_MUTUAL_A` / `CHESSY_MUTUAL_B` (default 2000 / 3000) tune alpha and beta.
- **`fast_karma`** is evaluated on the position after each candidate move. It fires when an opponent pawn attacks any friendly non-pawn piece, or when an opponent bishop/knight attacks the friendly queen. Pawn and bishop rays require the proper attack geometry (bishop rays must be clear); this is a next-move pressure signal, not a capture search. The atom is editable at `kaa/instincts/atoms/41-fast_karma.md` and can be masked with `--atom-off fast_karma`.

- **`good_potential`** fires when the mover has at least as many attacking pieces as the opponent on the move's destination square, measured after the move.
- **`attack`** is `(good_potential OR No_moves_left OR MATE) AND (AL OR No_moves_left OR MATE)`.

All these atoms are visible in `explain`/`why` output and can be masked with `--atom-off NAME` like other input atoms.

## Kaa rules and active instincts
Kaa has two distinct inputs at startup; changing one does not replace or disable the other:

| Input | What it controls |
|---|---|
| `kaa/seed.rules` (default), or the file selected by `KAA_RULES` | CoEn CNF rules that derive STRONG / GOOD / BAD / FORBID / NOGO. `kaa/legacy.rules` is the older, larger rule set; select it explicitly with `KAA_RULES=kaa/legacy.rules`. |
| `kaa/instincts/00-exact-prefix.md` through `04-ic.md` | Five strategic editable conjunctions. EXACT_PREFIX and PREFIX retain their direct-move behavior and top-level precedence; PKT/AP/IC keep their original ranking roles. |
| `kaa/instincts/atoms/` | One editable conjunction per registered input atom (42 files). Loaded into the expanded `INSTINCT_FILE` table and checked after the five strategic slots; the first matching atom file wins. These guide candidate ordering separately from CNF derivation and load regardless of `KAA_RULES`. |

The strategic and per-atom instinct expressions are editable in their respective files. Use any input atom listed below, joined with `/\`; prefix a name with `!` to require that atom to be false. Atom names are case-insensitive. Output atoms (`STRONG`, `GOOD`, `BAD`, `FORBID`, `NOGO`) are not observations and cannot be used in instinct expressions. Parameterized ply predicates are also available: `ply<N>` matches exactly ply N, `ply_more<N>` matches plies greater than N, and `ply_less<N>` matches plies less than N. Ply numbering is zero-based: the initial White-to-move position is ply 0, then Black-to-move is ply 1. For example, `ply<12> /\ attack` applies only on ply 12 when ATTACK fires, while `ply_more<20> /\ !check` applies after ply 20 when CHECK is silent. Combine predicates with `/\` (AND) and `\/` (OR); use parentheses for grouping. Prefix ordinary atoms with `!` for NOT. Ply predicates remain positive-only; use the complementary comparison rather than prefixing a ply predicate with `!`.

All 42 registered input atoms have their own editable file under `kaa/instincts/atoms/`, in addition to being usable in the five strategic files. Each per-atom file defaults to its atom name; edit its expression to add positive/negative observations or ply predicates. Their current definitions and dependencies are documented in [`kaa/05-good_potential.md`](kaa/05-good_potential.md). The five derived output atoms (`STRONG`, `GOOD`, `BAD`, `FORBID`, `NOGO`) are not candidate observations and remain unavailable in instinct expressions. For example: `attack /\ good_potential /\ !no_moves_left`.

The default instinct expressions are:

| Instinct | Condition | Meaning |
|---|---|---|
| EXACT_PREFIX | `exact_prefix` | Candidate is the next move from the opponent-specific saved line at the current ply. It ignores the opponent’s chosen move and does not require a position-hash match; the move is played if it is legal in the current position. |
| PREFIX | `prefix` | Candidate is the stable move recorded in the global opening book. If available, that book move is played directly. |
| PKT | `!prefix /\ pkt` | Assigns the PKT rank when the candidate leaves a friendly non-king piece under a knight threat. |
| AP | `!pkt /\ !prefix /\ ap` | Assigns the AP rank when assault pressure is detected but PKT does not apply. |
| IC | `!prefix /\ !pkt /\ !ap /\ ic` | Assigns the IC rank when neither risk signal applies and the candidate reduces the opponent's distinct legal destinations that are not immediately capturable without a defender. |

EXACT_PREFIX is an independent atom from PREFIX: the former marks the opponent-specific saved line, while the latter marks the global opening book. The exact-prefix instinct is ranked first and plays the saved line’s move for the current ply, regardless of the opponent’s deviations, provided that move remains legal; `--atom-off EXACT_PREFIX` disables that instinct without disabling the book prefix. For non-book choices, candidate ordering prioritizes STRONG, then non-NOGO moves, then non-negative tiers. It next orders instinct ranks as PKT, AP, neutral, atom-specific instincts, then IC; the first matching atom file in registry order wins within the atom-specific layer. The CoEn score breaks ties within each rank; IC ties prefer a larger reduction. PKT/AP observations also feed the CNF and AP score, so their rank is only one part of the resulting decision—not a simple reward for a safer move. Instincts are active ranking guidance, not learned CNF rules. `CHESSY_AP=0` disables AP/PKT detection and scoring; `--atom-off` can mask an instinct's atoms.

The prefix trial runner is separate from the live instinct loader. `--extend-prefix` extends an opponent-specific experiment, and `--crystallize` writes its recorded outcomes to a unit-CNF file; neither automatically updates the opening book, the strategic or per-atom instinct files, or the rules loaded by Chessy.

## Legacy hand-written knowledge
The older full rule set is preserved in `kaa/legacy.rules` for comparison. Load it with `KAA_RULES=kaa/legacy.rules`; it is not the default seed.

- **CTRSTEP, min steps to attack the center:** for N/B/R/Q a table gives the minimal number of moves (empty board) to reach a square that attacks d4/e4/d5/e5. A move that strictly reduces it for the moved piece triggers CTRSTEP, which is GOOD when nothing hangs (opening, middlegame).
- **PROTECT / LOOSE, pieces protect each other:** counts non-pawn pieces defended by a friendly piece. A move that raises the count triggers PROTECT (GOOD when safe); a move that creates an undefended piece triggers LOOSE (BAD). Module COHESION, opening and middlegame only.
- Within a tier, moves are ranked by net material, then by the number of independent positive reasons (phase-aware), then position.

## Reading a decision: `./chessy why [fen]`
Prints the whole path for one position: (1) the context and the modules it switched on, (2) the decision path: book move / STRONG move / workable set and which branch it took, with the brute-force search depth by depth, (3) the move played, (4) its atoms, numbers (material, Poc, support), forced outputs and the rules that fired (`[MODULE] antecedent -> output`), (5) the ranking table of the top moves. `explain [fen]` lists every move with its atoms and forced outputs. During normal UCI play Chessy also emits a protocol-safe line before `bestmove`, for example `info string Chessy atoms=CHECK,DEVELOP gain=0 loss=0 net=0`. The atom list contains every observed input atom fired for the chosen move. `gain` is immediate captured/promotion material; `loss` is the opponent's best immediate material threat after the move (a one-ply estimate, not a guaranteed eventual loss); `net = gain - loss`. `fatal_loss`, when present, is the worst fatal reply found by the optional fatal checker.
Example, back-rank check (2 workable moves): the tier ranking prefers `e1d2` (Poc 0.50, support 2), the brute force finds it loses more at depth 5 (-600 vs -500) and plays `e1e2`:
    workable set: 2 legal moves, 2 not NOGO, 2 after dropping soft-bad ones; policy bf, small = 4 -> brute force
      depth 4: e1d2:-500 e1e2:<=-500   [733 nodes]
      depth 5: e1d2:-600 e1e2:-500   [4637 nodes]
      depth 6: node budget (6000) exhausted, keeping the result of depth 5
    engine plays: e1e2

## Decision logs: `-log /path/to/log_dir`

Pass `-log DIR` (alias `--log DIR`) to write one maximally detailed plain-text log file for **every move decision** into `DIR`. It works in UCI mode (`./chessy -log DIR`) and in CLI modes (`bestmove`, `why`, `vsrandom`, `selfplay`, `duel`, `arena`, `train`), before or after the mode and FEN like the other flags:

    ./chessy -log /path/to/log_dir                      # UCI: one .log file per `go` decision
    ./chessy bestmove "6k1/5ppp/8/8/8/8/5PPP/3Q2K1 w - - 0 1" -log /path/to/log_dir
    ./chessy -log /path/to/log_dir --piece-economy vsrandom 10

- **Directory handling.** `DIR` is created (including missing parent directories) if it does not exist, and may already exist. If the `-log` argument is missing/empty or `DIR` cannot be created or is an existing regular file, Chessy prints a message to stderr and exits with code 2 before starting. If `DIR` becomes unwritable mid-run, Chessy warns on stderr and still plays the move.
- **UCI stdout stays clean.** All decision trace output is routed into the log file, so stdout carries only protocol lines (`id`, `uciok`, `info string ...`, `bestmove ...`). Without `-log`, `trace` still defaults to stdout, so `./chessy why` output is unchanged. (`why` combined with `-log` captures the live `choose` trace into the `.log` file and still prints `why`'s numbered explanation sections on stdout.)
- **What counts as a decision.** Each real move decision made through `choose()` is logged once, including UCI `go`, `bestmove`, `why`, and game loops (`vsrandom`, `selfplay`, `duel`, `arena`, `train`). Internal counterfactual branch playouts in `replay_losses` and prefix-growth rollout playouts in `prefix_iteration` are suppressed so training rollouts do not flood the directory, and search-tree nodes never create files.
- **File names (collision-safe across processes).** Each log is written to a hidden `.decision-<pid>-<seq>.tmp` file and atomically renamed once complete, to:

      [<sanitized CHESSY_GAME_ID>-]<YYYYMMDD-HHMMSS>-<pid>-<seq6>-ply<N>-<w|b>-<move>.log

  `<seq6>` restarts at 1 per process and `<pid>` is the process id, so several Chessy processes (for example concurrent bot games) can share one `DIR` without overwriting each other's `.log` files. Positions with no legal moves (checkmate/stalemate) also get a log, with `CHOSEN MOVE: none` and `legal move count: 0`.
- **`index.tsv`.** Appended to in `DIR` after each completed log (header `epoch\tseq\tpid\tply\tmove\tms\tfen_before\tfen_after` written once when the file is empty), giving a quick tab-separated index of all logged decisions.

Each `.log` file has a header block plus seven numbered sections:

1. **Position** — header metadata (wall-clock timestamp and epoch, caller such as `uci:go depth 4` or `cli:bestmove`, full command line, working directory, PID, per-process sequence, `CHESSY_GAME_ID`/`CHESSY_GAME_COLOR`), FEN before the move, position hash, fullmove number and side to move, halfmove clock, castling rights, en-passant square, whether the side to move is in check, how often the position hash occurs in history, legal move count, root FEN and game ply `gnm`, the UCI moves played from root, history hash count, an ASCII board, and the complete list of legal moves in UCI notation.
2. **Engine configuration at decision time** — policy (`POLNAME`), `small_set`, `node_limit`, `max_depth`, `threads`, `guided()` and `mode_name()`, piece-economy / GPP / MLM / QM settings (`pe_repeat_cost`, `tolerance_ratio`, etc.), `fa` / `fa_search` / `fa_squeeze` / `fa_paths` / sub-prefix / fusion flags, voter flags and per-voter on/off states, memory and book stats and the self-play book entry at this hash (if any), `explore` / `pe_random_on` / `pick_longest`, `perhaps` lines loaded and `CHESSY_PERHAPS`, kick-list counts and thresholds, opponent prefix state, key `CHESSY_*` environment variables, disabled atoms, and the full piece list with squares.
3. **Live decision trace** — the full `choose` trace captured with `trace` enabled into the file: `path:` lines (which instinct/prefix/sub-prefix/fusion/voter/STRONG branch ran, plus prefix gate refusals and kick-list/mate-in-one guard replacements), `workable set:` line, brute-force `depth N:` lines with node counts (or `fa_move` racy-assault path analysis), and guard overrides. Because this trace comes from `choose` itself, the move logged here is exactly the move played, including post-`choose_move` guard replacements.
4. **Chosen move summary** — `CHOSEN MOVE` in UCI, numeric move code, from/to squares and promotion, position hash after, FEN after, side to move and check status after, resulting game state (`ongoing`, `checkmate`, `stalemate`, `50-move rule reached`) and opponent legal reply count, post-move repetition count, `from_prefix`, `kick_rank`, `allows_mate_in_one(chosen)`, `fa_last`/`fa_note` and `voters_last`/`voters_note`, elapsed decision time in ms, and node/search counter deltas (`nodes`, `bf_calls`, `bf_nodes`).
5. **LCM context and atom masks** — phase (opening/middlegame/endgame), material balance, TRADE polarity flip, modules on/off, and for every atom (`N_ATOMS`): `atom_enabled`, L1 `mask.on`, L2 `mask.flip`, L3 `mask.emp`.
6. **Chosen candidate in detail** and 7. **All root candidates** — section 6 breaks down the chosen candidate; section 7 prints a summary table of **all** legal candidates in CoEn best-first order (rank, move, tier, instinct rank name and number, key, gain, loss, net, AP, IC, Poc, forced NOGO/STRONG, `<-- CHOSEN` marker) followed by a full individual breakdown of **every** candidate: move code and squares, tier, instinct rank, key, support, all five DPLL forced outputs (`STRONG GOOD BAD FORBID NOGO` as `forced-true(1)` / `false(0)` / `open(2)` / `contradiction(-1)`), material metrics (`gain`, `threat`, `net`, `al_loss`, `al_heavy_ply`), mobility/tempo/position metrics (`ourmob`, `oppmoves`, `poc`, `ic_delta`, `pst`, `clr_delta`), `ap`, memory (`memn`, `mempct`), fatal checker (`offense`, `nfatal`, `fatal_loss`, `fatal_kind`), mate-threat checker (`h2_mate`, `h2_ply`), mutual support (`ms_after`, `ms_delta`, `ms_broken`, `ms_fresh`), `kick_rank`/`kicked`/`allows_mate_in_one`, active atoms, masked atoms, non-zero raw observations `obs[]`, and every CoEn rule that fired for that candidate (`[MODULE] antecedent -> output`).

Notes: sections 6–7 re-run `evaluate_moves` on the root position after `choose` finishes (without re-running `choose`, so the played move is never changed); raw integer sentinels are printed verbatim (for example `al_heavy_ply=2147483647` when no heavy loss applies). Logging adds one extra `evaluate_moves` pass plus file I/O per decision and typically writes tens of KB per `.log` file.

### Compact game logs: `-compact-log /path/to/dir` (also `--compact-log`)

Writes one small file per game (only information that affects each move) instead of one large file per decision. Each logged ply records `-- ply N (side)`, `fen`, `after` (opponent's last move), `active` (non-default flags, when changed), the live `path:` trace lines, `move`, and a kick summary over all legal variants in that position:

```
kicked variants: 0/26 (kick_rank < kick_min 1.000), 1/26 (kick_rank < wall_kick 50.000); kick-listed: b8c6(3.000)
```

The denominators are the number of legal moves at that ply. The first count is how many variants fail `kicked()` (`kick_rank < CHESSY_KICK_MIN`, default 1); the second is how many fail `--wall-kick` (`kick_rank < wall_kick`, default 50), which refuses sub-prefix, fusion, voters, racy-assault, strong-opening-development and fallback picks. `kick-listed` lists every legal move that has any kick rank (`kick_rank < KICK_NONE` — the set the end-of-pick `kick-list` guard avoids when `from_prefix=0`, even if both thresholds are set lower) as `uci(rank)` (or `none`). Unranked moves (`kick_rank = KICK_NONE`) always count as not kicked. With `CHESSY_KICK=none` or `-no-forest` the table is empty, so the line reads `0/N ... 0/N ... kick-listed: none`.

### Logging Lichess bot decisions

`lichess_bot.py` forwards engine flags unchanged, so `-log` works there too (use an absolute path so it does not depend on the bot's working directory):

    python3 lichess_bot.py ./chessy -log /path/to/log_dir
    python3 lichess_bot.py ./chessy -recording ./lichess-recordings -log /path/to/log_dir

When `CHESSY_GAME_ID` is set (as with `-recording` on the bot), its sanitized form is included in each log's filename so logs can be matched to recorded games.

## Policy: the workable set narrows with every move
Chess is a game of prefixes: stay on a workable line or collapse. For each position CoEn derives the **workable set** W: legal moves not marked NOGO (loses material by static exchange, or forbidden), and not soft-BAD if that leaves anything. Then:
1. a STRONG move (mate, free material) is always taken;
2. **W small** (at most `CHESSY_SMALL`, default 4): **brute force**: iterative-deepening alpha-beta (full width for the replies, quiescence on captures, node budget `CHESSY_NODES` default 6000, depth `--depth N` (default 6; `CHESSY_DEPTH` is the environment fallback) over the workable moves only;
3. **W large**: the CoEn tier ranking (tiers, net material, support, position).
Select with `CHESSY_POLICY=base|bf|rng|rngbf|violent|kill` (default `base`); `./chessy duel N POL_A POL_B` plays two policies against each other (CHESSY_POC, CHESSY_FATAL and CHESSY_NARROW apply to side A only there; CHESSY_B_POC=1 gives side B Poc too). AP/PKT instincts are on by default (`CHESSY_AP=0` disables their detector and score); `CHESSY_POC`, `CHESSY_FATAL`, and `CHESSY_NARROW` default to off.

Tested against `base` (CoEn tiers only), rules only, no memory (100-200 games):
| Policy A | Score vs base |
|---|---|
| bf: brute force on small W, tiers otherwise | 59.5-67% |
| rngbf: RNG over W when large, brute force when small | 33% |
| violent: kill-rate ranking when large (captures, checks, opponent replies removed), brute force when small | 46.5% |
| kill: kill-rate ranking always | 35% |
| rng: uniform over W | 19.5% |
| bf with a narrowing bonus in the ranking (side A only, 10 / 30 per reply removed) | 58.5% / 63.0% (no gain over plain bf) |
So brute force on the narrowed set is what pays off; replacing the tier ranking with RNG or with a kill rate costs strength, and the violent idea gave nothing as a ranking term at this level. Complementary with learning (arena vs the plain memoryless base engine, 200 games): brute force only 62.0%, trained memory + statistics only 62.5%, both 70.2%.

## fatal_move_checker: can the opponent run an offensive on the next move?
For every candidate move the checker looks at all replies of the opponent in the position after it. A reply is **fatal** if it (1) mates, (2) wins at least 300 by capture (static exchange), or (3) gives check and every escape still loses at least 300 (royal fork). Exchange recaptures are checked with legal move generation, not geometric attack maps, so a king cannot be counted as a recapturer when the destination is protected by another enemy piece. It also counts the offensive replies (captures and checks). The atom FATAL fires when any reply is fatal; module GUARD turns it into NOGO (not a workable move) and BAD. The ranking additionally subtracts the severity of the worst fatal reply and 5 per offensive reply, so the preventive position wins, and when every move is fatal the least bad one is played. Among the preventive moves AP (default on) is applied first as a danger penalty; Poc is off by default and can be enabled as the next positional term. **Off by default** (deep checkers are avoided on purpose); `CHESSY_FATAL=1` switches it on, `./chessy why` shows its verdict for the played move when it is on.
Examples: after 1.f3 e5, `g2g4` is FATAL (mate in 1: Qh4#); with a black knight on b4 aiming at c2, every move that ignores it is FATAL (royal fork of Ke1 and Ra1) while `e1d1`, `a1c1`, `a1b1` stay workable.
Measured when switched on (`CHESSY_FATAL=1` for side A only in `duel`), same `bf` policy and Poc on both sides, 100 games per seed: 58.5% and 59.5% (about +9 points over 200 games). Games get longer (fewer quick collapses).

## AP: Assault Potential
AP measures attacking pressure against the player's occupied squares after a candidate move. For each friendly piece, it counts the opponent's geometrically attacking vectors (sliding vectors count only with a clear path). The king square contributes `n * 80`; every other occupied square contributes `n * 80 / D`, where `D` is its Chebyshev distance from the king (minimum 1). Contributions are summed into the move's AP score. Any positive AP triggers the AP atom and the AP module marks that move BAD; the ranking also subtracts `AP * CHESSY_AP / 10` (default weight 10, `0` disables AP/PKT). AP is evaluated and applied before Poc; Poc's existing calculation and rule are unchanged. `./chessy explain` and `./chessy why` show the AP value.

**PKT: Prevent Knight's Threat.** When a knight geometrically attacks a friendly non-king occupied square, that square's AP contribution is multiplied by `80,000,000`; the PKT atom fires and the PKT module marks the move BAD. If the candidate position gives the friendly king a direct check threat, PKT/AP is suppressed and returns `0`, so the king-defense side can be handled normally.

## Dynamic enemy-heavy ranking

Each opposing queen, rook, bishop and knight receives a live mobility rank in every evaluated position. The metric is that piece's number of geometrically reachable squares hidden behind the first blocker on each ray (`piece_choke_points`); knights have no occupancy-blocked destinations in this metric. Fewer blocked destinations means a higher rank. Ties prefer the more valuable piece (queen, rook, bishop, knight), then the lower square for deterministic ordering.

Candidate moves are rewarded for capturing a ranked target, newly attacking it, or increasing its blocked-destination count. Capturing is weighted most strongly; attacks and additional restriction are smaller bonuses so the existing opening-queen guard and tactical safeguards remain effective. The rank is calculated from the position before the candidate move, then each candidate is scored against those same targets. The feature is active while either the `attack` or `blockade` atom is enabled; disabling both turns this scoring layer off. The existing AP choke-point balance is unchanged.

## Action map: per-mover kill/block priorities

The action map (`action.map.md`) turns the mover's own piece type into a priority rule, layered on top of the dynamic enemy-heavy ranking:

| Mover | Enemy piece | Preferred action |
|---|---|---|
| pawn | pawn | prefer to **block** (occupy the enemy pawn's push square) |
| pawn | queen\|rook\|bishop\|knight | **kill asap** (capture it, or attack it with the pawn) |
| knight | knight\|bishop\|rook\|queen | prefer to **kill** |
| bishop | knight\|bishop\|rook\|queen | prefer to **kill** |

The **kill_list** orders the enemy non-pawn pieces the closer they stand to OUR king: the nearer a heavy piece is to our king, the earlier (shorter) it is written in the list, so it is killed first. The list keeps the four closest heavies; ties prefer the more valuable piece, then the lower square. Capturing a listed target is weighted above newly attacking one, and both bonuses are graded by the target's list position (rank 1 = closest to our king = strongest). The pawn-block bonus requires the existing `blockade` observation, so a pawn capture of a pawn never counts as blocking.

Scores stay well below material and the tactical safeguards (net, AL urgency, fatal, AP), so the map reorders quiet decisions rather than overriding tactics. The layer runs with the `attack`/`blockade` gate like the heavy ranking and is switched off with `CHESSY_ACTIONMAP=0`; `CHESSY_ACTIONMAP=1` (default) restores it. Measured check: with the map on, a pawn attacks a kill-listed knight instead of drifting (`h7h6` over `g7h8`), and with `CHESSY_ACTIONMAP=0` the old choice returns.

## mate_threat_checker: forced mate by the four highest-ranked enemy heavies
After a candidate move the checker takes up to four opponent pieces with the highest dynamic rank from the enemy-heavy ranking above (if fewer than four heavy pieces exist, all available heavy pieces are used), and runs a **restricted brute-force search of depth 4**: at the attacker's plies only those four tracked pieces may move (a tracked square follows its piece), while every defensive reply of ours is full width. A score above 29000 proves a forced mate within the horizon; the atom `mate_threat` fires and the module THREAT turns it into NOGO and BAD, so a move that allows the mate leaves the workable set. The ranking additionally subtracts `(30000 - mate ply) * 1000`, which sinks every mate-threatened move below the safe alternatives and prefers the slowest mate when every move is threatened. Mates that need more than 4 plies are not seen by design; escapes that keep the mate beyond the horizon (for example opening a king flight square) correctly do not fire the atom.

**Off by default** (like the fatal checker); `CHESSY_THREAT=1` switches it on, `./chessy why` shows the verdict for the played move together with the node count of the restricted search. Example: with a white queen guarding the back rank (`4r3/6k1/b7/8/8/8/5PPP/3Q2K1 w`), every queen sortie is flagged (the black rook, the top-ranked heavy, mates on e1) and the engine keeps the guard with `g1h1`; without the checker it plays the sortie `d1d6`. The atom can also be used in instinct expressions; `mate_threat=N` is included in the UCI info line when the chosen move is threatened.

## Mutual support optimization

Friendly piece-to-piece protection is maximized for every candidate move. The protection graph of the side to move is built before and after each legal move: every friendly piece is a node, and a directed edge (defender, defended) is drawn when the defender attacks the defended piece's square (sliders defend the first piece on each ray, pawns defend their two forward diagonals, king and knight defend their geometric neighbours). So

```
S(P)       = number of directed protection relations between friendly pieces
dS         = S(P_after) - S(P_before)
B_existing = protection relations that held before the move and no longer hold
Score_support = alpha * dS - beta * B_existing
```

Equivalently, up to the per-position constant `alpha*S_before`, this is the `alpha*S_after - beta*B_existing` formulation; the ordering of candidates within one position is identical. `dS` rewards newly established support (a mutually protecting pair contributes 2 to S), `B_existing` penalizes moves that strip defenders - including a mover that interposes on its own side's defending ray. The graph is compared with piece identity across the move, so castling (two pieces move), en passant and promotions are handled correctly, and a defended piece that stays defended on a new square does not count as broken.

The term is deliberately small relative to material (`net * 1000`), the AL urgency bonus and the dynamic enemy-heavy ranking (weights 2000 / 3000, capped at 30000), so captures, accepted exchanges and the heavy-piece hunt keep precedence; among quiet moves it is the tie-breaker that keeps the army connected. The atom `mutual` triggers when `dS > 0`; it is also an editable Kaa instinct (`kaa/instincts/atoms/39-mutual.md`) and a reason in favour in all phases. Mask with `--atom-off mutual`, switch off with `CHESSY_MUTUAL=0`, tune with `CHESSY_MUTUAL_A` (alpha) and `CHESSY_MUTUAL_B` (beta); for asymmetric tests side B can be given the layer with `CHESSY_B_MUTUAL=1`. Example: from `4k3/8/8/8/8/8/8/4K1N1 w - - 0 1` the engine plays `Ng1-f3` (the knight steps to a square where it defends the king) instead of the aimless `Ng1-h3` it chooses when the layer is masked.

## Poc: positional coefficient
`Poc = (free moves of the player) / (free moves of the opponent)`, measured after the move: the player's legal moves as if it were to move again, over the opponent's legal replies. Rule: the move(s) with the maximal Poc (within 3%) fire the atom POCMAX (`-POCMAX -e:HANG GOOD`, module POC), and Poc is added to the ranking inside each tier right after net material (`CHESSY_POC` = weight, default 0/off). Set `CHESSY_POC=10` to enable the rule. It favours moves that open lines and restrict the opponent (after 1.e4: 30 vs 20 moves, Poc 1.50).
Measured with rules only (no memory), same `bf` policy on both sides, Poc for side A only, 100 games each: weight 3: 57.5%, 10: 59.5% and 51.5% (second seed), 30: 56.0%; about 56% over 400 games (about +6 points, 2.4 sigma).
Caveat: memory, statistics and the book are learned from the games the engine plays, so they belong to the policy that produced them. The shipped `trained.games` was learned before Poc existed: with it, Poc on gives 63.2% vs the plain base engine, Poc off (`CHESSY_POC=0`) 70.2%, because under Poc the memory fires on 1% of moves instead of 7%. For the best combination, retrain under the final policy (`./chessy train ...` with Poc on, starting from an empty log).

## Learning
Bootstrap decision rules are loaded from `kaa/seed.rules` at startup (`KAA_RULES` selects another file). The default seed is deliberately minimal: checkmate/free material, avoid material-losing moves, and honor explicit FORBID. Chessy does not yet invent or validate new CNF rules. Game observations are still stored separately in the `$CHESSY_MEM` log (`chessy.games` by default; `none` disables it): one line per game, result, optional `@k`, then UCI moves. Position memory and piece statistics are rebuilt from this log.

**1. Self-play and failure replay** (`./chessy train ROUNDS GAMES ARENA [ALTS [DECISIONS]]`, or `selfplay N` with `CHESSY_REPLAY=<alts>`)
- Chessy plays itself with random choice among near-equal moves (`CHESSY_SEED`, default 1 in selfplay).
- Every lost game is **replayed counterfactually**: at the last `DECISIONS` own moves before the collapse (material falling for good, or the mate), the best `ALTS` alternatives are played out to the end. The decision whose alternatives improved the result most is the one that mattered; there the original move and its alternatives get the **lesson weight** (`CHESSY_LESSON`, default 5) and the game lines are marked `@k`. All branches are logged. (Blaming the material-collapse move itself did not work: the side that lost lost again 69% of the time from there.)

**2. Position memory.** Counts per position (n, points). A position seen at least `CHESSY_MINN` times (default 5, the confidence) with >=75% for the mover fires MEMGOOD, <=25% MEMBAD.

**3. Statistics of pieces and support** (`./chessy stats` prints them). Generalizes across positions:
- *Moves:* piece type x net support of the destination (defenders - attackers) x phase -> how the mover's game ended. Cells with n >= `CHESSY_PSN` (300) and a score >= 50+`CHESSY_PSMARGIN`% (6) fire PSGOOD, <= 50-margin fire PSBAD ("good moves with the best support").
- *Losses:* piece type lost x its defenders -> was the position kept (material after the reply no worse than -50)? A moved piece that is attacked and sits in a low-keep cell fires KEEPLOW. Typical learned values: a knight lost undefended keeps the position 3% of the time, with one defender 32%, with two 86%.
Rules (`-PSGOOD -e:HANG GOOD`, `-PSBAD BAD`, `-KEEPLOW BAD`, MEMGOOD/MEMBAD likewise) live in modules STATS and MEMORY, so the context can switch them like everything else.

**4. The prefix: stable moves, grown by replay.** A game's *prefix* is its stable part, like an opening: moves that both sides keep playing because they stay good enough. `chessy.book` (`CHESSY_BOOK`, `none` disables, `CHESSY_BOOK_OFF=1` ignores it) maps a position to its stable move with `n` playouts and the mover's score. This book is the source of the PREFIX instinct's observation; PREFIX does not itself extend the book. Each replay (`./chessy prefix ITER [ARENA EVERY ALTS ROLLS]`):
1. walks the book from the start (with probability `CHESSY_PFX_EPS`, default 25%, it samples another line, so the book becomes a tree) until the first position without a stable move: the frontier;
2. tries the top `ALTS` candidates there with `ROLLS` playouts each, and commits the best one, so the prefix grows by one ply (limit `CHESSY_PFX_MAXPLY`, default 16);
3. credits those playouts to every stable move above (cumulative score over everything that went through it), and demotes the first one that fell below 38% after n >= 48 (re-explored later; demotions persist);
4. logs the playouts as games with the lesson weight on the frontier decision, so position memory and piece statistics keep learning from them.
The engine plays book moves directly (for the learned side). `./chessy book` prints the main line; `explain` shows the book move of the position. The existing book-growth command remains self-play; use the Kaa trial runner below for opponent-specific alternating-color frontier experiments.

For an external-opponent experiment, run `python3 kaa/prefix_trial.py ./chessy "/path/to/opponent" 2 --prefix "e2e4 e7e5" --frontier`. The runner tests every legal next move after the supplied prefix, plays each continuation against the named UCI opponent for the requested even number of games (Chessy white, then black, repeated), and appends one JSONL record per game to `kaa/prefix-trials.jsonl`. Chessy's game log defaults to `kaa/prefix-games.log` and is reloaded between games. The frontier is called empirically draw-stable only when every tested game is an actual draw; ply-limit unfinished games do not count as draws. `--extend-prefix` recursively appends the first lexicographic continuation only after every candidate at a frontier is draw-stable, bounded by `--max-prefix-plies` (default 16). `--crystallize` writes the recorded outcomes as deterministic unit-CNF atoms to `kaa/prefix-atoms.cnf` (override with `--crystallize-output`). These remain opponent- and prefix-specific observations and are not automatically loaded as Chessy's rules or book.

`./chessy arena N` plays the learned engine against the same engine with learning switched off (frozen, colors alternate); `memory` prints log statistics.

## Game archive: `./forest` (`perhaps` in SQLite)

`forest/perhaps/` holds whole-game lines in SQLite shards (`perhaps-000.db`,
`perhaps-001.db`, ...) read directly by the C engine at startup. The old stable
prefix code, `learn` command, JSON archives, `stable.tsv` index,
`observations.json` cache and `forest-line` / `forest-batch` engine commands have
been removed.

Every `.db` file stays **under 100 MB** (`MAX_DB_BYTES = 90_000_000`, enforced
inside SQLite via `PRAGMA page_size = 4096` and `PRAGMA max_page_count`, with
autocommit per row so a full shard never rolls back earlier rows). Full shards
rotate to the next `perhaps-NNN.db`; rows already present are merged in place by
raising `observations` under `UNIQUE (side, result, moves)`. Each row stores
`side` (`white`/`black`), `result` (`win`/`draw`), `observations`, `length`
(whole-game plies), packed `moves` BLOB (little-endian `uint16` per ply:
`from | to<<6 | promo<<12`), and `source`.

Games are stored as-is (no replay, diagnosis or scoring in Python): a loss is
kept as the winner's `win` line, a draw for both sides as `draw`, and a Chessy win
is skipped. Moves are packed with Python's stdlib `sqlite3` / `struct` (`forest.py`
uses system `libsqlite3`; the engine links `-lsqlite3`). `pgn-extract` is used
only for `.pgn` input.

    python3 forest.py add game.game                 # add a finished .game record
    python3 forest.py add games.pgn --chessy-name ChessyBot
    python3 forest.py show --limit 20               # or --all
    python3 forest.py import-scid --dir /media/evgeney/bkp1/Chess.db --name Engines --count 60000
    python3 forest.py --forest /other/forest add game.game
    python3 -m unittest -v test_forest.py

`import-scid` reads the Scid 4 index (`<name>.si4`) and game blobs (`<name>.sg4`)
read-only, picks the `--count` longest standard-start games, decodes main lines
in parallel processes (skipping variations, NAGs and corrupt blobs) and writes
shards into `<--forest>/perhaps/` (default `forest/perhaps/` beside `forest.py`).

The checked-in `forest/perhaps/` contains **91,748 rows in 4 shards** (89,997,312 /
89,997,312 / 33,480,704 / 65,536 bytes): 59,995 of the 60,000 longest Scid games
(5 corrupt source blobs skipped; 343–721 plies, 91,595 rows including both sides
of draws) plus 153 non-duplicate legacy rows. The engine loads up to 200,000 lines
of up to 768 plies, checks every ply for legality on load and silently drops bad
lines or unreadable/missing databases. See [`forest/README.md`](forest/README.md)
for the exact schema, packing, shard rotation and Scid format details.

## Use
Toggle CoEn atoms with repeatable CLI flags: `--atom-off AP` masks an atom and `--atom-on AP` re-enables it. Flags can appear before or after the command; atom names are case-sensitive (for example `./chessy --atom-off AP why`). All atoms are enabled by default except `good_potential`, which is opt-in because its detector can be noisy. Use `--atom-on good_potential` to enable its detection and influence; `--atom-off good_potential` keeps it fully disabled.
Set `KAA_RULES=path` to load a different bootstrap rule file; its format is documented in `kaa/README.md`.

    make test                 # builds chessy/perft (+ -lsqlite3), unit tests, instinct checks, perft + vsrandom
    ./chessy                  # UCI (cutechess-cli, Arena, ...)
    ./chessy explain [fen]    # context, modules, and every move with its atoms and forced outputs
    ./chessy why [fen]        # the decision path, rules fired, ranking
    ./chessy bestmove [fen]
    ./chessy -log /path/to/log_dir   # write one maximally detailed log per decision (UCI or CLI)
    ./chessy duel 100 bf base  # policy against policy (CHESSY_MEM=none CHESSY_BOOK=none for rules only)
    ./chessy vsrandom N
    ./chessy train 6 100 400 2 4   # self-play + failure replay, measures each round (about 40 s/round)
    ./chessy prefix 40 300 20  # grow the stable-move prefix by replay, measure every 20 replays
    ./chessy book             # the learned opening line
    ./chessy stats            # learned piece/support tables
    ./chessy memory
    CHESSY_MEM=trained.games ./chessy      # start from the shipped trained log (copy it first: UCI games are appended)
    python3 match.py ./chessy /path/to/other_uci_engine 30

### Play on Lichess

Use a Lichess bot account and create an API token with the `bot:play` scope. The default Kaa seed and all four instinct files load automatically. Against a known opponent, Chessy first follows that opponent's saved longest line for the color Chessy is playing, then falls back to the global book, then ordinary instinct/rule ranking:

    make chessy
    export LICHESS_TOKEN='your-token'
    python3 lichess_bot.py ./chessy

To select a different Kaa rule file, set `KAA_RULES` for the bot process. The instincts remain enabled:

    KAA_RULES=kaa/legacy.rules CHESSY_POLICY=bf python3 lichess_bot.py ./chessy

The bot also works when started outside the engine directory; Kaa paths are resolved relative to the Chessy executable:

    # From the repository root, after exporting LICHESS_TOKEN:
    python3 knowledge/Chessy.CoEn/lichess_bot.py knowledge/Chessy.CoEn/chessy

To record bot games, pass `-recording` and a directory:

    python3 lichess_bot.py ./chessy -recording ./lichess-recordings

All other command-line arguments are forwarded unchanged to Chessy. This
includes repeatable atom switches and future engine options; their values are
preserved too:

    python3 lichess_bot.py ./chessy \
        -recording ./lichess-recordings \
        -prefix-store ./prefix/stockfish.json \
        -start-prefix-from 3 \
        --atom-on IC --atom-off CASTLE

The bridge-specific `-recording`, `-prefix-store`, and `-start-prefix-from`
options can appear before or after engine options. `-start-prefix-from N`
sets the maximum initial prefix length to N plies; the actual seed is
`min(N, floor(first_capture_ply / 2))`. If omitted, the existing half-capture
rule is used without a cap. Later losses still grow the saved prefix by one
ply each, regardless of this initial cap. The option also accepts
`-start-prefix-from=N`. If the engine path is omitted, `./chessy` is used.
Use `--` to explicitly mark the remaining arguments as engine arguments.

Chessy writes each game to a separate `<game-id>.game` file in that directory
using its raw game-log format. Recorded games are available to Chessy's memory.
Without `-recording`, the runner sets `CHESSY_MEM=none`, so games do not modify
local learning data; Kaa rules and instincts are still used. The runner accepts
standard-chess challenges and plays through the UCI engine. For every move,
the bridge captures Chessy's `info string Chessy atoms=... gain=... loss=...`
line and prints a compact report to stderr immediately after the move:

    <game-id>: e2e4 (white)
      atoms: CTRSTEP,PROTECT
      gain: 0  loss: 100  net: -100

If Chessy emits `fatal_loss`, that is printed as an additional line. Reports
are per selected move; if no diagnostic is emitted, the bridge simply prints
the move. Keep the token out of source control; stop the runner with Ctrl-C.

The prefix-store file identifies the opponent (for example,
`-prefix-store ./prefix/stockfish.json`); Lichess opponent IDs are not needed.
Each file keeps separate White and Black lines. Chessy uses the line for the
color it is playing; the two color lines are independent chronological game
records and are never mirrored or borrowed across colors (rank-flipping and
swapping plies can reverse captures and create illegal moves). If Chessy loses,
that game's line replaces the saved line for that color. Wins and draws do not
change the saved lines. If the selected line has no move at a position, the
global book and then normal ranking remain available. The default file is
`kaa/opponent-prefixes.json`; override it with `-prefix-store /path/file.json`
or `CHESSY_PREFIX_STORE`.

## Measured
- The measurements below describe the previous full-rule, brute-force-default configuration, not the new minimal bootstrap. Reproduce it with `KAA_RULES=kaa/legacy.rules CHESSY_POLICY=bf CHESSY_AP=10`.
- Perft: 5 standard positions exact. Versus a random mover: 40/40 wins.
- Learning curve, fresh log, 100 self-play games per round + counterfactual replay (2 alternatives at 4 decisions per loss), arena 400 games per round vs the memoryless engine: round 0 (nothing learned) 47.0%, then 62.2, 57.9, 58.2, 64.1% (3250 logged games). Standard error about 2.4%.
- Ablation on that log (600 games, same random stream; identical engines score 46.2% here): memory + statistics 63.7%, statistics alone 41.2% (many draws), position memory alone 51.1%. The parts only work together.
- Independent check over UCI, 30 games each, 0.1 s/move, against the earlier engine v0: trained 22-8, same engine without memory 16.5-13.5 (about +18 points; samples are small, +-8%).
- Prefix book alone (no memory, empty start): 60 replays grew a coherent opening on its own (`g1f3 b8c6 d2d4 g8f6 b1c3 d7d5 c1e3 c8f5 ...`, every move scoring about 50%), arena 48-54%: no measurable gain, the book was used on 3.5% of moves.
- Prefix on top of the learned log (6136 games, 58 stable moves; 600 games, same random stream): memory + statistics + book 58.8%, memory + statistics without book 63.0%, book alone 50.4%, nothing 46.2%. So the book does not add strength yet. Likely reasons: coverage (the opponent leaves the book by move 2-3, 3-7% of moves), and 12 playouts cannot tell apart opening moves that differ by a point or two at this playing strength. It needs far more replays, or an engine for which the opening matters.
- Earlier attempts that did not work: whole-game results on exact positions (flat at about 50% after 5000 games), blaming the material-collapse move (flat).
- Bug found on the way: the position table (4M entries now, no inserts above 70% load) had silently filled up at 524k positions, which made everything slow.

## Limits (honest)
Search only on narrowed sets (at most 4 workable moves, 6000 nodes); on larger sets it is one ply plus a static threat check, so any engine that searches every move two plies deep will beat it. COHESION also marks natural moves like Bc4 as BAD because the bishop is not yet defended; that is what the rule says. The learned effect is measured against the engine itself and one older engine, not against outside engines. Masks are fixed per query (context chosen in C); free mask bits, nested atoms, emptied clauses as objects, and the statistics as proper maybe atoms `A |- B (P)` with `n` kept per atom are not implemented yet (the tables are their first form).


### Automatic forest feedback from Lichess games

When the bot is launched with `-recording <directory>`, every completed Lichess game is
written with its authoritative result (`1-0`, `0-1`, or `1/2`) and `@chessy=white|black`
metadata. This replaces the engine's provisional unfinished-game record, so resignations
and timeouts are classified correctly. After each completed game the bridge runs only
`python3 <bot dir>/forest.py add <record>` (serialized under `FOREST_LOCK`), which writes
the game straight into SQLite shards under `<bot dir>/forest/perhaps/` (`perhaps-NNN.db`,
each < 100 MB). There is no learning step after a game — no replay, no diagnosis, no
quality ranking. The next game's engine process loads the refreshed shards at startup;
an already-running game keeps its startup snapshot. When `-recording` is supplied the
bot also defaults `CHESSY_PERHAPS` for its engine child to `<bot dir>/forest/perhaps`
(overridable by setting `CHESSY_PERHAPS` in the environment), so it works from any cwd.

```bash
python3 ./lichess_bot.py ./chessy -recording ./games \
  -prefix-store ./prefix/stockfish.json
```

The append is only enabled when `-recording` is supplied. Aborted and no-start games are
not added to the forest. Games Chessy did not win are stored in `forest/perhaps` with
the whole game line: a loss is stored for the side that won it (`side=<winner>,
result='win'`), a draw for both sides (`result='draw'`), and a Chessy win is not recorded.
Untagged records keep their recorded winner. Wins and draws are retained separately, and
re-adding an identical side/result/move line only raises its `observations` count in the
shard where that row already lives — different lines stay separate alternatives. The
engine reads `forest/perhaps` directly through `CHESSY_PERHAPS` (default `forest/perhaps`,
`<dir|file|none>`), after EXACT_PREFIX and before ordinary instinct/fallback ranking.

## Good positional pressure (`--good-positional-pressure`)

An alternative to `--piece-economy` (the two exclude each other; the last flag wins). It uses the same `forest/perhaps` prefixes, safety gates, random initial pick, `--tolerance-ratio` and `CHESSY_SEED`. Off the prefix, brute force adds `100 * (PS_side - PS_rival)` centipawns, capped at ±150, to the material score at the end of each line. It affects the search only under the brute-force policies (`CHESSY_POLICY=bf` and friends).

`PS = NAV / RR`, `RR = sum over choke points of DCP * AD`. These readings of the definition are choices of this implementation:

- A vector is a shortest route (at most 4 moves) of one piece, king excluded, to the rival king's square on the frozen board. Rival pieces block it and may be captured on the way (not by pawns); own pieces can be passed through. `NAV` counts the shortest routes of every piece.
- A choke point is a square a vector crosses or lands on with `DCP > 0`: 1 if the player's own piece is there, otherwise the number of rival pieces guarding it (pins ignored).
- `AD` is the mean king-move distance of the player's queens and rooks to the rival king, or 7 without any. `RR` below 1 counts as 1.

`why` prints `PS` and its parts for both sides.

## Max legal moves (`--max-legal-moves`)

A third alternative to `--piece-economy` (last flag wins), sharing its prefixes and gates. Positions the policy brute-forces add 2 cp per legal move of your side at the end of each line, on top of material, using `--threads` workers. Otherwise the move is picked directly: mate; then avoid mate in one and stalemate; then best immediate gain minus loss; then most legal moves on your next turn (assuming the rival changed nothing), counted on the same workers.

### Kick list: ranked deviations from forest/perhaps

At startup Chessy ranks the losing side's deviations in the `forest/perhaps` SQLite archive (`CHESSY_PERHAPS`, `<dir|file|none>`). No extra file is written. It applies in every mode when `perhaps` lines are loaded; prefix following itself is unchanged.

A `win` line is also a loss for the other side. A deviation is where the loser left a line in which that side won or drew, or lost more slowly. If the opponent diverged, the loser's reply is ranked.

1. **Immediate damage** (mate, or a piece or more gone right after the move): rank 0, the worst.
2. **Otherwise:** the rank is `d`, the number of plies from the deviation to the fatal loss. The fatal loss is the move after which the loser stays at least 3 points of material down, or else the last move.

Over several games, `d` is averaged: games with 14 and 20 plies give rank 17. **A higher rank is better**, and a move with no rank is best. A prefix and move that has drawn or won is not ranked. Ranks below 1 (`CHESSY_KICK_MIN`) are refused when an alternative exists, except in the exact prefix.

**Priority.** The exact prefix comes first and ignores rank. Everywhere else (sub-prefix, fusion, every fallback) the best rank wins before any other preference; a fallback never walks into mate in one to get it.

`-pick-longest-prefix` (or `--pick-longest-prefix`) picks the longest recorded line: among exact prefixes, and among equal ranks in sub-prefix and fusion.

`CHESSY_KICK=none` turns ranking off.

**Wall kick (`--wall-kick N`, also `--wall-kick=N`).** A move with kick rank below `N` (`wall_refused`) is refused by every step after the exact prefix: sub-prefix and fusion skip it in favour of the next variant, while a refused voters' or racy-assault pick falls through to the fallback. If the fallback's own pick is refused, it is replaced by the highest-ranked unrefused legal move (ties broken by the normal CoEn candidate order), and `why` traces `wall-kick: ... refused, ... takes its place`. Moves with no kick rank (`KICK_NONE`) always pass. Default `50.0`: since a rank is `0` for immediate damage and otherwise the average plies from deviation to fatal loss, `50` refuses moves ranked below 50 plies (use `--wall-kick 0` to refuse nothing, since ranks are never negative). `N` must be a non-negative number up to `1e6`; invalid values exit with status 2. The threshold is logged in `-log` files as `wall_kick=...` (`kicks:` line).

Playing strength of this version has not been measured.

## Sub-prefix switch

With any guided mode (`--piece-economy`, `--good-positional-pressure`, `--max-legal-moves`, `--q-mobility`) a move is chosen in four steps: (1) the prefix move for this exact position; (2) if there is none or a gate refuses it, the next move of a same-side line from the moment its own pieces stood as yours do now (rival pieces and move number are ignored), won lines before draws, subject to the same gates (the 2nd-moment length rule does not apply; `--tolerance-ratio` compares the pace at the game's current ply, while `--prefix-len` still cuts off lines shorter than `m` plies); (3) fusion, below, a move that tries to get back into a line (`--no-fusion` turns it off); (4) the mode's own behaviour. A mate in hand still comes first.

## Fusion

The third guidance step, when neither the exact prefix nor the sub-prefix applies: steer the game back into a forest/perhaps line. A move qualifies when the rival's sensible replies (within 50 cp of their best in a shallow search) reach a same-side line position, directly or through a second move of ours (counted half). Failing that, a move that puts our own pieces into a line's formation, so the sub-prefix applies next turn. Won lines come first, then the larger share of replies. Candidates are within 50 cp of a depth-3 material search, the prefix gates still apply, only lines at least `--prefix-len` (default 100) plies long are eligible re-entry targets, and positions or formations this game already had are not targets. `--no-fusion` turns it off. This step promises an attempt, not a forced return: the info line shows the share of replies that lead back.

## Voters (`--voters`, off by default)

notes/voters.md. With the flag on the metrics vote for the next move instead of a single one deciding. The eight voters are the piece-economy horizon search (`pe`), the max-legal-moves root rule (`mlm`), the racy-assaults pick (`fa`, which abstains when neither side has a fast attack), its `fa-search` variant (the search's own move when the race gains nothing), its `fa-squeeze` variant (the attrition pick over the fa-paths lists, whatever the race), the q-mobility horizon search (`qm`), the IC preference (`ic`, the most tempo-gaining move by `ic_delta`) and the formation-durability pick (`dur`, described with pawn-1st's durability layer above: among the moves a shallow material search accepts, the one that reaches the least crackable formation — it votes only when named in `--voters LIST`). `--voters LIST` selects which voters are on the ballot — a comma-separated list of the names just given, e.g. `--voters fa-search,fa,fa-squeeze,ic,mlm`; without a list every voter except `dur` votes (it joins only when named), and `--voters=LIST` also works. The mirror rule weights only the selected voters. Each voter names one legal move for the side to move, or abstains; the move with the largest weight is played, ties keep the voter order just listed and then the CoEn key. The forest guidance (prefix, sub-prefix, fusion) still comes first, a mate in hand still outranks the vote, and the mate-in-one guard still applies afterwards. The searching voters run over the same workable set as the policy (not NOGO, then also not soft-bad, then every legal move), and each voter saves and restores the mode flags and trace, so one voter's search cannot change another's settings. The info line reports the election (`voters=pe(w1)+fa(w1)`) and `why` prints every ballot with its weight.

Voting roughly doubles the per-move cost of a metric search (two voters search, not one); `CHESSY_NODES` scales it down. With `--threads N` the ballots run on up to N workers, each with its own mode flags and node budget.

### Mirror rule (`--mirror-rule`, off by default)

The voters are ranked by how well they would have predicted the opponent's actual moves so far in this game. Each of the opponent's unscored turns is replayed, every voter names its move for the opponent there (the metrics evaluate the side to move, so the same ballot serves both sides), and every exact match raises that voter's weight by one. The vote shifts to the most knowledgeable experts — a cheap way to overcome the Horizon Problem versus a strong opponent, because the metrics that read the opponent right are the ones steering. Until the first hit every voter weighs one; once there is a hit, a voter without hits weighs zero, and if every named move carries zero weight the vote falls back to one ballot one vote. The bookkeeping is kept per side and starts over when the game, its root position or its line changes; it needs the played moves, so it is active over the UCI game loop (and selfplay/arena/duel), not in `why`-on-a-FEN diagnostics. The mirror roughly doubles the voters' cost again, since every opponent turn is predicted too. With `--threads N` the opponent turns are replayed on up to N workers and their hits are merged before the vote.

## Racy assaults (`ra.md`)

Move order of decisions: prefix (exact line, forest) → sub-prefix (`--no-sub-prefix` turns it off) → fusion (`--no-fusion` turns it off) → the voters' election (`--voters` turns the vote on; it replaces the fast-attack step and the policy) → fast attack (on by default, `--no-fa`) → the engine's policy and any metric flag (`--piece-economy` etc., off by default).

For each side, `T` is the tempo count of its quickest allowed attack on the king zone: a queen, a rook, or two of N, B, R, Q. It is one per move of each attacker, one per own piece or pawn to move aside, one per rival guardian (push `0` if worth more than the attacker, else kill `1`; listed nearest to their king first) and one per rival pawn (choke point). Only `T <= 3` counts as fast. With `T_us <= T_them` the engine picks a move that lowers `T_us`, otherwise one that raises `T_them`, among moves within 50 cp of the best in a depth-3 material search. If no such move gains time, the decision passes on. With `--fa-search` (off by default) the best move of that material search is played instead, also when neither attack is fast; this applies only with no metric flag and `CHESSY_POLICY` unset or `base`. `why` prints both attacks.

### FA paths (`--fa-paths N`, off by default)

Lists the N (at most 64) fastest FA paths of each side (`T <= 5`); `why` prints the top three. A move's value is the change in the weighted lists (path k weighs `(6 - T) / k`): the slower side counts the rival's paths slowing in full and its own speeding up by half, the faster side the reverse. Candidates are still limited to 50 cp of the best search score. That search goes one ply deeper (4), and looks first one ply less deeply at quiet moves whose from and to squares are on no listed path.

While weighing the candidate moves of a turn, the lists are updated, not rebuilt: after a pawn move (no piece or king moved or was captured, no promotion) the stored routes are re-costed (choke points, blockers, guardians) without searching for new routes; any other move recalculates them in full. This is an approximation for pawn moves that open a new route.

With `--fa-paths`, each side's first 8 paths are also played out (two attacker moves, every defender reply): winning ones (material gained over what stands on the board, or mate) move to the top, ones that lose material are dropped, and a piece already in attacking position is kept. A move that leaves the rival a winning path is rejected when another move within 150 cp of the search's best avoids it. The FA search counts checking mates on its last ply, and the lists' move must still be within 50 cp of the search's favourite five plies deep.

### FA squeeze (`--fa-squeeze`, off by default)

An attrition rule over the `--fa-paths` lists (turning it on sets `--fa-paths 8` if no number was given): every move should take good paths off the rival's list, with an empty list as the goal, while our own stays open. A move's squeeze rank is 4 points per path removed from the rival's list, +8 when their list collapses to zero, and +1 while our own list still holds a path (or had none to lose). Among the safe candidates (not losing material, no winning path handed over) the largest squeeze rank wins; the weighted-list gain and then the search score break ties. The one-ply-deeper check of the lists' choice still applies, and `why` prints both lists' path counts. Playing strength of this version has not been measured.

## forest.bin (optional fast start)

`./chessy build-forest [dir|file]` (default `forest/perhaps`) replays the shards once and writes `forest.bin` beside them: the lines at their real length, the kick table and the fusion index. Pass `--forest-bin` to memory-map it instead of replaying; processes running at the same time share it. Without the flag the file is never read or written and the shards are loaded as usual. With the flag, a missing file means a normal load; a file that no longer matches the shards (name, size or time) is rewritten after a normal load, which takes longer than usual, so run `build-forest` after updating the forest. The file is large (about 0.7 GB for 92k lines): keep it out of git.
