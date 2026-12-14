# Chessy.CoEn (logic of attack & defence).

1. Assault Potential (of opponent): it must decrease w/ each move (at worst case, it becomes constant).  
2. Incremental Choking: each move must decrease the area where the opponent can hold own position w/ less or equal losses (at worst cases, it’s constant).  
3. No Jerky: move can be repeated many times if no other left.  
4. Acceptable loss: fair exchange or less valuable pieces.

# Special cases.

1. How to chase king when almost all pieces of both players killed: king must push king to dead zone (in given direction), other pieces have to cut area where rival king can escape.  
2. Before chasing the king, kill all pawns.  
3. PKT - Prevent Knight's Threat: for a non-king square, set AP = AP * 80,000,000. If a direct threat to the king is going on, set AP = 0 instead.
