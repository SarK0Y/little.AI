# GOC (Gold/Good Chain) — hard-18 results

Algo: `--init goc -goc-m M` (`src/goc.c`, spec `notes/goc.md`).  
Sort unknown vars by popularity desc; for the `m` most popular unknowns try all `2^m` value variants, run 2-SAT closure (`solver_2sat_closure` = unit prop + forced 2-SAT) per variant; SAT if any variant satisfies all clauses, else adopt the longest chain (most determined vars) and repeat. Deterministic (no RNG in the chain choice).

Corpus: AIM hard-18 (`aim-{50,100,200}-{1_6,2_0}-yes1-*`, 18 satisfiable instances), init-only (`--steps 0 --restarts 0`).

## Init-only sweep (hard-18)

| m | SAT/18 | time (sum) | notes |
|--:|--:|--:|---|
| 4 | 6 | 0.07s | deterministic across seeds 1-3 |
| 6 | 7 | 0.17s | |
| 8 | 8 | 0.50s | |
| 10 | 10 | 1.45s | includes `aim-200-2_0-yes1-1` |
| 11 | 12 | 2.22s | |
| 12 | 12 | 3.51s | no gain over m=11 |
| 13 | 13 | 7.24s | |
| 14 | 13 | 12.70s | plateau (same set as m=13) |

Solved at m=13 (13/18):
`aim-100-1_6-yes1-1..4, aim-100-2_0-yes1-1..4, aim-200-1_6-yes1-1..2, aim-200-2_0-yes1-1, aim-50-1_6-yes1-1..2`.

Still unsolved at m=14 (5/18):
`aim-200-1_6-yes1-3, aim-200-1_6-yes1-4, aim-200-2_0-yes1-2, aim-200-2_0-yes1-3, aim-200-2_0-yes1-4`.

## Notes

- Larger `m` pays until m=13, then plateaus at 13/18 (m=14 same set, ~1.75x slower). `m` capped at 16 in code (`shortcut: 2^m cap; raise for deeper chains`).
- Complementarity (from `playground/0.md`): acid.v union (seeds 1-19) solves 13/18 but misses `200-1_6-3/4, 200-2_0-1/4, 100-2_0-2`; plain `--init knots` solves those four at 0 steps. goc m=13 solves `200-2_0-yes1-1` and all `100-2_0-*` but misses `200-1_6-3/4, 200-2_0-2/3/4`. Overlaps differ — portfolio material.
- `solver_2sat_closure` returns -1 on OOM; goc propagates that as init failure (false).

## Shell

Build / test:

```sh
cd knowledge/c_3sat
TMPDIR=/home/evg/tmp make build
TMPDIR=/home/evg/tmp make test   # 184120 checks, 0 failures
```

Single run:

```sh
./build/3sat /home/evg/i_C_u/little.AI/cnf/aim/aim-200-2_0-yes1-1.cnf \
  --init goc -goc-m 10 --steps 0 --restarts 0 --seed 1
```

Hard-18 sweep (init-only, deterministic; seeds don't affect goc):

```sh
cd knowledge/c_3sat
for m in 4 6 8 10 11 12 13 14; do
  sat=0; tot=0; solved=''
  for b in aim-100-1_6-yes1-{1..4} aim-100-2_0-yes1-{1..4} \
           aim-200-1_6-yes1-{1..4} aim-200-2_0-yes1-{1..4} \
           aim-50-1_6-yes1-{1..2}; do
    out=$(timeout 600 ./build/3sat /home/evg/i_C_u/little.AI/cnf/aim/$b.cnf \
      --init goc -goc-m $m --steps 0 --restarts 0 --seed 1 2>&1 | head -1)
    t=$(echo "$out" | grep -oE '[0-9]+\.[0-9]+s' | tail -1 | tr -d s); [ -z "$t" ] && t=0
    tot=$(awk "BEGIN{print $tot+$t}")
    case "$out" in SAT*) sat=$((sat+1)); solved="$solved $b";; esac
  done
  echo "goc m=$m init: SAT=$sat/18 total=$(awk "BEGIN{printf \"%.2f\",$tot}")s solved:$solved"
done
```
