# Gold/Good Chain (goc.c).

- Goc is knots-based algo.  
- Keyful differences..  
1. It sorts all vars by its popularity (from most down to least ones)  
2. Generates 2^m variants of values for m most popular **UNKNOWN** vars  
3. Runs plain knots for each variant  
4. Gets length of each SAT chain or returns SAT or returns UNKNOWN  
5. Picks longest one & goto \#2

# Gold Rule/Idea.

The more vars are known the less chance to fall into rogue clauses due to wrong assumptions.