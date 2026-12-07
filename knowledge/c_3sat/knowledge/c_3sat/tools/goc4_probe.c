/* goc4_probe: run goc.4's search with a given budget/seed; print result and statistics. */
#include "../src/goc.4.c"
#include <stdio.h>
int main(int argc,char**argv){
    ResultCnf rc=cnf_from_dimacs_file(argv[1]); if(!rc.ok)return 1;
    uint64_t budget=argc>2?strtoull(argv[2],0,10):G4_BUDGET; uint64_t seed=argc>3?strtoull(argv[3],0,10):1;
    Rng rng=rng_new(seed); bool*best=calloc(rc.val.n_vars,1); G4Stats st;
    G4Result r=g4_search(&rc.val,&rng,budget,best,&st);
    printf("%s decisions=%llu conflicts=%llu work=%llu best_rogue=%zu\n",r==G4_SAT?"SAT":r==G4_UNSAT?"UNSAT":r==G4_TIMEOUT?"TIMEOUT":"NOMEM",
        (unsigned long long)st.decisions,(unsigned long long)st.conflicts,(unsigned long long)st.work,st.best_rogue);
    return 0;}
