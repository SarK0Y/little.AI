# GOC.2

`goc.2` follows plain GOC, with one recovery path:

1. On the first round, evaluate the same `2^m` variants and retain both the longest and second-longest successful chains.
2. Continue from the longest chain using the ordinary GOC round logic.
3. If that continuation gets stuck (no variant extends the current known assignment), restart from the retained second-longest first-round chain.
4. Continue that branch using plain GOC logic. There is no further fallback.

SAT detection, closure, popularity ordering, and `-goc-m` are unchanged.
