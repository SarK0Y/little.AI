# Gold/Good Chain (goc.4.c)

1. Set all vars randomly.  
2. Take var x randomly & make two branches to compute where, for 1st branch, x \= 0 &, for 2nd one, x \= 1\.  
3. Reduce CNF for each branch.  
4. Verify() the result, then SAT or return Dead\_Branch or Grow\_Branch\_Further.  
5. If Grow\_Branch\_Further, goto \#2.  
6. If all branches get Dead\_Branch, return UNSAT or Timeout or Out-of-Memory.

# Verify().

1. # If at least one clause has gotten three hits & has remained the rogue \- return Dead\_Branch.

2. If all clauses SAT \- return SAT.  
3. Otherwise return Grow\_Branch\_Further.

#  Definitions.

- “Hit” means that flipped var belongs to a given clause.  
- “Rogue” means clause \== false.  
- “Reduction” \- clause can be reduced, iff it gets two hits & every hit sets 0\.

# Core Conception.

Good steps cannot break a clause three times in a row for 3sat.