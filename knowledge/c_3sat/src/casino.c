/* Casino: vote per var via baddymove warmups, fix random vars, glowest on reduced CNF.
 * swcr=true swaps the final glowest for glowest.swcr (casino.glowest.swcr). */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

bool solver_init_casino_impl(Solver *s, const SolverConfig *cfg, bool swcr){
    const Cnf *cnf=solver_cnf(s);
    size_t nv=cnf->n_vars;
    size_t m = cfg && cfg->casino_warmup ? cfg->casino_warmup : 8;
    size_t pick_n = cfg ? cfg->casino_pick : 8;
    if(nv==0){ solver_set_assignment(s, NULL); return true; }
    size_t *vote1=calloc(nv,sizeof*vote1);
    if(!vote1) return false;
    for(size_t i=0;i<m;i++){
        SolverConfig bc = cfg ? *cfg : solver_config_default();
        bc.init = INIT_BADDYMOVE; bc.max_steps = 0; bc.restarts = 0;
        bc.seed = (cfg?cfg->seed:0) + 1009*(i+1);
        ResultSolver rs = solver_new(cnf, bc.seed);
        if(!rs.ok){ free(vote1); return false; }
        solver_init_majority(rs.val);
        solver_baddymove(rs.val, bc.terminator_rounds?bc.terminator_rounds:16, bc.terminator_order, bc.baddymove_allow);
        const bool *a=solver_assignment(rs.val);
        for(size_t v=0;v<nv;v++) if(a[v]) vote1[v]++;
        solver_free(rs.val);
    }
    bool *voted=malloc(nv?nv:1);
    if(!voted){ free(vote1); return false; }
    for(size_t v=0;v<nv;v++) voted[v] = vote1[v]*2 >= m; /* tie -> true */
    /* Prime under the voted assignment: sole true literal in some clause. */
    bool *prime=calloc(nv?nv:1,1);
    if(!prime){ free(vote1); free(voted); return false; }
    size_t nprime=0;
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        size_t sole=0, ntrue=0;
        for(size_t k=0;k<n;k++){
            Lit l=cl[k];
            if(voted[l.var]==l.positive){ ntrue++; sole=l.var; if(ntrue>1) break; }
        }
        if(ntrue==1 && !prime[sole]){ prime[sole]=true; nprime++; }
    }
    if(getenv("CASINO_STATS")){
        size_t strong0=0,strong1=0,tie=0,mid=0;
        for(size_t v=0;v<nv;v++){
            size_t y=vote1[v], no=m-vote1[v];
            size_t hi=y>no?y:no, lo=y>no?no:y;
            if(hi==m){ if(y==m) strong1++; else strong0++; }
            else if(hi==lo) tie++;
            else if(hi*10 >= m*8) mid++; /* 80%+ but not unanimous */
        }
        fprintf(stderr,"CASINO_STATS m=%zu nv=%zu primes=%zu unanimous1=%zu unanimous0=%zu tie=%zu strong80=%zu\n",m,nv,nprime,strong1,strong0,tie,mid);
        for(size_t v=0;v<nv;v++){
            size_t y=vote1[v];
            fprintf(stderr,"V v=%zu y=%zu n=%zu\n",v+1,y,m-y);
        }
    }
    if(pick_n > nv) pick_n = nv;
    bool *fix=calloc(nv?nv:1,1);
    size_t *pool=malloc(nv*sizeof*pool);
    if(!fix||!pool){ free(vote1); free(voted); free(prime); free(fix); free(pool); return false; }
    /* accept only primes: fix vars that are sole support of a clause */
    size_t pn=0;
    for(size_t v=0;v<nv;v++) if(prime[v]) pool[pn++]=v;
    free(prime);
    if(pick_n > pn) pick_n = pn;
    Rng rng=rng_new(cfg?cfg->seed:0);
    for(size_t i=0;i<pick_n;i++){
        size_t j=i + rng_index(&rng, pn-i);
        size_t t=pool[i]; pool[i]=pool[j]; pool[j]=t;
        fix[pool[i]]=true;
    }
    free(pool);
    free(vote1);

    /* reduce CNF by fixing selected vars to voted values */
    size_t *id=malloc(nv*sizeof*id); size_t nn=0;
    if(!id){ free(voted); free(fix); return false; }
    for(size_t v=0;v<nv;v++) id[v]=fix[v]?SIZE_MAX:nn++;
    size_t nc=0,nl=0;
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        bool sat=false; size_t keep=0;
        for(size_t k=0;k<n;k++){
            Lit l=cl[k];
            if(fix[l.var]){ if(l.positive==voted[l.var]) sat=true; }
            else keep++;
        }
        if(sat) continue;
        if(keep==0){ /* conflict: fall back to voted assignment */
            solver_set_assignment(s, voted); free(voted); free(fix); free(id); return true;
        }
        nc++; nl+=keep;
    }
    Cnf red={0}; red.n_vars=nn; red.n_clauses=nc;
    red.off=malloc((nc+1)*sizeof*red.off); red.lits=malloc((nl?nl:1)*sizeof*red.lits);
    if(!red.off||!red.lits){ cnf_free(&red); solver_set_assignment(s,voted); free(voted); free(fix); free(id); return true; }
    size_t oi=0,li=0;
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        bool sat=false;
        for(size_t k=0;k<n;k++){ Lit l=cl[k]; if(fix[l.var] && l.positive==voted[l.var]){ sat=true; break; } }
        if(sat) continue;
        red.off[oi++]=li;
        for(size_t k=0;k<n;k++){ Lit l=cl[k]; if(fix[l.var]) continue; red.lits[li].var=(uint32_t)id[l.var]; red.lits[li].positive=l.positive; li++; }
    }
    red.off[oi]=li;
    bool *out=malloc(nv?nv:1);
    if(!out){ cnf_free(&red); solver_set_assignment(s,voted); free(voted); free(fix); free(id); return true; }
    for(size_t v=0;v<nv;v++) out[v]=voted[v];
    if(red.n_clauses>0 && red.n_vars>0){
        ResultSolver rs=solver_new(&red, cfg?cfg->seed:0);
        if(rs.ok){
            if(swcr) solver_init_glowest_swcr(rs.val, cfg); else solver_init_glowest(rs.val);
            const bool *ra=solver_assignment(rs.val);
            for(size_t v=0;v<nv;v++) if(!fix[v] && id[v]<red.n_vars) out[v]=ra[id[v]];
            solver_free(rs.val);
        }
    }
    solver_set_assignment(s,out);
    cnf_free(&red); free(out); free(voted); free(fix); free(id);
    return true;
}

bool solver_init_casino(Solver *s, const SolverConfig *cfg){
    return solver_init_casino_impl(s, cfg, false);
}
