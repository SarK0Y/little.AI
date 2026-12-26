# Racy Assaults..

* Mechanism of FA (fast attacks) already exists in Chessy, but it must be enhanced.

# Root logic here..

* Chessy has to calculate fast attacks for both sides & pick the best one for self.  
* So, Chessy either outruns opponent if has the fastest way to rival king or delay\|block opponent’s offensive when opponent has speed advantage.  
* FA gets flagged as good if it’s possible to perform a sustainable attack w/ at least queen or any two heavy pieces from (bishop, knight, rook, queen) or just rook.  
* Any FA consists of two operations (push & kill) \- some king’s guardians can be pushed from their king & others get killed to clear the ways for mate or stalemate. Example: push, push, kill \- so, for each FA, we have binary code where “push” is 0 & “kill” is 1 🙂  
* Each guardian has dynamic rank 2^(-d) where d is distance to its own king, pawn ain’t guardian \- it’s CP.

# Possible optimizations..

* Each FA can be calculated \+ mapped just once & attack\_checker verifies CPs (choke points) & pieces (which are necessary for given FA) per move to detect which variants opponent wants to activate.

# The Structure of Decisions..

* Prefix to form stable CPs at the opening.  
* Sub-prefix (mildly useful & can be gated w/ –no-sub-prefix).  
* FA.  
* Primitive metrics a-la mlm, pe, gpp.. (useful for baseline, off by default).

# Some observations..

* In most games, Stockfish outruns Chessy, thereby FA is the missing element to enhance Chessy’s Capabilities.