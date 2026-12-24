# Good Positional Pressure.

* PS (Player’s Status) \= NAV / RR.  
* RR (Rival Resistance) \= sum \[0, NCP\] (DCP) \* AD.  
* NAV \- number of shortest vectors to attack a rival king.  
* NCP \- number of choke points.  
* DCP \- density of choke point: it's the number of rival pieces to guard a given square (CP).  
* AD \- average distance from player’s heavy pieces to rival king.

# Flag.

* –good-positional-pressure, it interacts w/ prefixes the way the –piece-economy does. Actually, it's an alternative mode to search for the best moves.

# Remark:

* If the choke point is the player's piece \- its DCP \== 1\.