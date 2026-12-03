# Acid.3 (acid.3.c)

1. initial splitting as in Acid.2 

2.  makes main table per branch - it's 1st 2-sat sub-sys (like in Acid.2) 

3. pick base tail (T1) & substitute others from main table (T(j), T(m)..) in orig cnf w/ T1 (tails must be 1-sat) 

4. run partial dissolver on modified cnf 

5. then attack it w/ glowest.swcr 

6. use high-ranked voted value to reduce main table + it provides next 2-sat results. all that data, put into "maybe" table - so, "maybe" table contains 2-sat equations, 1-sat equations a-la p = s & units (m = 0 or h = 1) of prev table (prev table is "maybe" one)

    1. if "maybe" gets conflict in sub-sys - try flipped voted value, otherwise backjump to prev "maybe"

    2. if backjump - flip voted value on current "maybe", recalc all dependent reductions, move to next "maybe" (in short, "maybe" gets brute-forced from deepest level to higher ones) 

       

# Remark
make warm-up machinery in devoted thread - it starts 1st of the all & share voted values w/ main thread (use faav - func as a variable to share)
