# Linear Harmony (based on gob-recult, file: liha.c).

1. Maps CNF to LS (Linear System).  
2. Calcs Baseline w/ statistical model o/a brute-force.

# Mapping.

1. x becomes x.  
2. \!x becomes 1 \- x.  
3. 0 \=\< x \=\< 1\.

# Normalization.

- Each result is rounded to the nearest integer.

# UNSAT.

- If no solution is found from 0 up to B / n \== 3 where B is Baseline, n is the number of clauses. 

# Returns.

- SAT/UNSAT/Timeout/OOM.

# Valuable Remark..

- algo can miserably fail due to round-off errors.
