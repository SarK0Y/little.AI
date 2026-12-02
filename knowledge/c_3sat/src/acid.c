/* Acid: Casino's baddymove vote/fix/reduce pipeline, narrowed by a truth table
 * of clause-pair tail relations.  For two clauses sharing x:
 *   (x v T1) & (x v T2)   -> T1 == T2; both false pins x=true.
 *   (x v T1) & (~x v T2)  -> T1 == ~T2; then exactly one tail is true and x=T2.
 * Rows contradicted by the vote are dropped.  A surviving pin that disagrees
 * with the vote drops that variable from the prime fix pool (the variant), so
 * only voted primes whose clause pairs agree with the vote are fixed.
 * The remaining CNF is solved by glowest, exactly like casino. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

static bool tail_true(const Cnf *cnf, size_t ci, uint32_t pivot, const bool *voted){
    const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
    for(size_t k=0;k<n;k++){
        Lit l=cl[k];
        if(l.var==pivot) continue;
        if(voted[l.var]==l.positive) return true;
    }
    return false;
}

bool solver_init_acid(Solver *s, const SolverConfig *cfg){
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
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        size_t sole=0, ntrue=0;
        for(size_t k=0;k<n;k++){
            Lit l=cl[k];
            if(voted[l.var]==l.positive){ ntrue++; sole=l.var; if(ntrue>1) break; }
        }
        if(ntrue==1) prime[sole]=true;
    }

    /* Occurrence lists split by polarity, so clause pairs meet on one pivot. */
    size_t *po=calloc(nv+1,sizeof*po), *no=calloc(nv+1,sizeof*no);
    size_t *pfill=calloc(nv?nv:1,sizeof*pfill), *nfill=calloc(nv?nv:1,sizeof*nfill);
    if(!po||!no||!pfill||!nfill){ free(vote1);free(voted);free(prime);free(po);free(no);free(pfill);free(nfill);return false; }
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        for(size_t k=0;k<n;k++){
            if(cl[k].positive) po[cl[k].var+1]++;
            else               no[cl[k].var+1]++;
        }
    }
    for(size_t v=0;v<nv;v++){ po[v+1]+=po[v]; no[v+1]+=no[v]; }
    size_t *pos=malloc((po[nv]?po[nv]:1)*sizeof*pos);
    size_t *neg=malloc((no[nv]?no[nv]:1)*sizeof*neg);
    if(!pos||!neg){ free(vote1);free(voted);free(prime);free(po);free(no);free(pfill);free(nfill);free(pos);free(neg);return false; }
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        for(size_t k=0;k<n;k++){
            size_t v=cl[k].var;
            if(cl[k].positive) pos[po[v]+pfill[v]++]=ci;
            else               neg[no[v]+nfill[v]++]=ci;
        }
    }
    free(pfill); free(nfill);

    /* Keep only primes with no row that pins them against the vote. */
    bool *bad=calloc(nv?nv:1,1);
    if(!bad){ free(vote1);free(voted);free(prime);free(po);free(no);free(pos);free(neg);return false; }
    /* shortcut: pair scan is capped so a hostile CNF cannot go quadratic;
     * normal 3-CNF formulas stay far below the cap. */
    size_t budget = 64*cnf->n_clauses + 100000;
    size_t ndrop=0;
    for(size_t x=0;x<nv && budget;x++){
        if(!prime[x]) continue;
        uint32_t px=(uint32_t)x;
        size_t p0=po[x], p1=po[x+1], n0=no[x], n1=no[x+1];
        for(size_t i=p0;i<p1 && !bad[x];i++){
            bool t1=tail_true(cnf,pos[i],px,voted);
            for(size_t j=i+1;j<p1;j++){
                if(!budget) break;
                budget--;
                bool t2=tail_true(cnf,pos[j],px,voted);
                if(t1==t2 && !t1 && !voted[x]){ bad[x]=true; break; }
            }
        }
        for(size_t i=n0;i<n1 && !bad[x];i++){
            bool t1=tail_true(cnf,neg[i],px,voted);
            for(size_t j=i+1;j<n1;j++){
                if(!budget) break;
                budget--;
                bool t2=tail_true(cnf,neg[j],px,voted);
                if(t1==t2 && !t1 && !voted[x]){ bad[x]=true; break; }
            }
        }
        for(size_t i=p0;i<p1 && !bad[x];i++){
            bool t1=tail_true(cnf,pos[i],px,voted);
            for(size_t j=n0;j<n1;j++){
                if(!budget) break;
                budget--;
                bool t2=tail_true(cnf,neg[j],px,voted);
                if(t1!=t2 && voted[x]!=t2){ bad[x]=true; break; }
            }
        }
        if(bad[x]) ndrop++;
    }
    free(po); free(no); free(pos); free(neg);

    bool *fix=calloc(nv?nv:1,1);
    size_t *pool=malloc(nv*sizeof*pool);
    if(!fix||!pool){ free(vote1);free(voted);free(prime);free(bad);free(fix);free(pool);return false; }
    size_t pn=0;
    for(size_t v=0;v<nv;v++) if(prime[v] && !bad[v]) pool[pn++]=v;
    if(getenv("ACID_STATS")){
        size_t nprime=0;
        for(size_t v=0;v<nv;v++) nprime+=prime[v];
        fprintf(stderr,"ACID_STATS m=%zu nv=%zu primes=%zu dropped=%zu pool=%zu\n",m,nv,nprime,ndrop,pn);
    }
    if(pick_n > pn) pick_n = pn;
    Rng rng=rng_new(cfg?cfg->seed:0);
    for(size_t i=0;i<pick_n;i++){
        size_t j=i + rng_index(&rng, pn-i);
        size_t t=pool[i]; pool[i]=pool[j]; pool[j]=t;
        fix[pool[i]]=true;
    }
    free(pool); free(prime); free(bad); free(vote1);

    /* Reduce CNF by fixing selected vars to voted values (casino pipeline). */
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
        if(keep==0){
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
            solver_init_glowest(rs.val);
            const bool *ra=solver_assignment(rs.val);
            for(size_t v=0;v<nv;v++) if(!fix[v] && id[v]<red.n_vars) out[v]=ra[id[v]];
            solver_free(rs.val);
        }
    }
    solver_set_assignment(s,out);
    cnf_free(&red); free(out); free(voted); free(fix); free(id);
    return true;
}
