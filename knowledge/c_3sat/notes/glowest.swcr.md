# Glowest (Simplest Way for Conflict Relaxation) file: glowest.swcr.c

1. 1st round is just plain Glowest, get asz (already sat zone).
2. Get next rogue:
```text
for var in given_rogue 
   { 
        flip var; 
        run glowest;  
        if asz is fine 
         {
            freeze var; //var can't be flipped anymore
            break;
        } else { restore asz; }
     }
     if given_rogue ain't sat Return UNKNOWN;
     goto #2;
```
