# Cruel Crunch :)

The 10 random 3-SAT instances at n = 400 (m = 1,704 clauses, ratio 4.26, one fixed seed per run). Flips are in thousands, and "r" is the restart number that solved it. "best" is the lowest unsatisfied-clause count seen. All timings are wall-clock on one core.

| #    | MiniSat                      | DPLL     | goc.4 default          | goc.0 default          | Pure local search               | Long local search                |
| ---- | ---------------------------- | -------- | ---------------------- | ---------------------- | ------------------------------- | -------------------------------- |
| 1    | no (15 s)                    | no (8 s) | no, best 1 (0.85 s)    | no, best 1 (1.24 s)    | SAT, 4,798 k flips, r23, 0.62 s | –                                |
| 2    | no (50 s, 4.6 M conflicts)   | no       | SAT, 613 k, r6, 0.60 s | SAT, 613 k, r6, 0.99 s | SAT, 613 k, r3, 0.07 s          | –                                |
| 3    | no (50 s, 4.6 M conflicts)   | no       | SAT, 290 k, r2, 0.56 s | SAT, 290 k, r2, 0.95 s | SAT, 2,296 k, r11, 0.37 s       | –                                |
| 4    | no (15 s)                    | no       | no, best 2 (0.92 s)    | no, best 2 (1.26 s)    | no, best 1 (3.2 s)              | no, best 1 (200 M flips, 30 s)   |
| 5    | no (15 s)                    | no       | no, best 1 (0.82 s)    | no, best 1 (1.20 s)    | SAT, 18,894 k, r94, 2.6 s       | –                                |
| 6    | no (50 s, 4.7 M conflicts)   | no       | SAT, 867 k, r8, 0.62 s | SAT, 867 k, r8, 1.05 s | SAT, 136 k, r0, 0.02 s          | –                                |
| 7    | no (15 s)                    | no       | no, best 3 (0.92 s)    | no, best 3 (1.38 s)    | no, best 1 (3.6 s)              | no, best 1 (200 M flips, 34.5 s) |
| 8    | no (15 s)                    | no       | no, best 1 (0.83 s)    | no, best 1 (1.32 s)    | SAT, 11,611 k, r58, 1.8 s       | –                                |
| 9    | SAT, 36.8 s, 3.5 M conflicts | no       | SAT, 511 k, r5, 0.61 s | SAT, 511 k, r5, 1.04 s | SAT, 11,257 k, r56, 1.6 s       | –                                |
| 10   | no (15 s)                    | no       | no, best 2 (0.87 s)    | no, best 2 (1.30 s)    | no, best 1 (3.4 s)              | no, best 1 (200 M flips, 32 s)   |

**Totals:** pure local search solved 7 of 10, the two goc solvers solved 4 of 10, MiniSat solved 1 of 10 in 36 s, and DPLL solved 0 of 10 in 8 s.

**Observations**

- **goc.4 and goc.0 have the same flip counts on every solved instance** (613,039 on #2, 289,518 on #3, and so on). The same local-search restart solved each, so the goc phase didn't influence the result. goc.0 is only slower because of its extra bookkeeping.
- **The solved instances split into two groups.** #2, #3 and #6 fall within a few restarts. #5, #8 and #9 need 10 to 19 million flips.
- **#4, #7 and #10** never got below 1 unsatisfied clause, even after 200 M flips with a different seed. They may be UNSAT, but I can't tell.
- **#1** looks to be the one most dependent on luck: pure local search solved it at restart 23, but the default goc run didn't solve it at all.
- Results from one seed are noisy. For example, #2 was solved at restart 3 with 612,815 flips by pure local search but at restart 6 with 613,039 flips in the goc runs, because the starting assignment changed the random stream.