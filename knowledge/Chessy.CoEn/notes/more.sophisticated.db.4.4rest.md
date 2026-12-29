# According to Practical Results..

* So, the concept of prefix attack has borne fruit damn nicely: Chessy can stand against [Stockfish (lvl 8\)](https://lichess.org/game/TFoW3fdW#120) for about 60 turns.  
* Mostly the result has gotten thanks to the forest logic to gen next move from already known games (15 000).

# Downsides..

* Forest uses json \- it’s definitely not the best choice for speed.  
* Seems forest has to be larger to gain better resolution for decision.

# TODO..

* Use SQLite instead of json (~/Downloads/sqlite-src-3550000.zip)  
* Enlarge forest/perhaps up to 60 000 games from /media/evgeney/bkp1/Chess.db/ (take longest ones).  
* Fully drop code for stable prefixes.  
* Keep each db file at size less than 100MB.  
* Update readme.
