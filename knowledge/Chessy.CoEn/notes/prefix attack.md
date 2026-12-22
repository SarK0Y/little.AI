# Chessy follows prefix iff..

1. The next move is legal.  
2. The king stays safe.  
3. A material loss is less than –piece-economy provides or equal to.  
4. Number of moves per piece remains within acceptable value.

# Otherwise..

* Chessy falls back to original way of –piece-economy.

# Flag..

* –tolerance-ratio \<Float\> sets acceptable value \==   
  MIN (PreV, PeV) / MAX (PeV, PreV)  
  Where PeV is a number of moves per piece from original –piece-economy.  
  & PreV is a number of moves per piece from active prefix at given ply.