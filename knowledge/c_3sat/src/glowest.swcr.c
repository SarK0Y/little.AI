/* Glowest SWCR (Simplest Way for Conflict Relaxation).
 * Plain glowest, then repair rogues one var at a time: flip a var, redo glowest
 * with that var frozen, keep the result only if the already-satisfied zone stays
 * satisfied and the target rogue is fixed.
 */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

typedef struct { size_t nv,nc; size_t *off,*occ; } Occ2;

static bool occ_build(const Cnf *cnf, Occ2 *o){
    o->nv=cnf->n_vars; o->nc=cnf->n_clauses;
    o->off=calloc(o->nv+1,sizeof*o->off);
    if(!o->off) return false;
    for(size_t ci=0;ci<o->nc;ci++){
        const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        for(size_t k=0;k<n;k++) o->off[cl[k].var+1]++;
    }
    for(size_t v=0;v<o->nv;v++) o->off[v+1]+=o->off[v];
    o->occ=malloc((o->off[o->nv]?o->off[o->nv]:1)*sizeof*o->occ);
    if(!o->occ){ free(o->off); o->off=NULL; return false; }
    size_t *fill=calloc(o->nv?o->nv:1,sizeof*fill);
    if(!fill){ free(o->occ); free(o->off); o->occ=o->off=NULL; return false; }
    for(size_t ci=0;ci<o->nc;ci++){
        const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        for(size_t k=0;k<n;k++){ size_t v=cl[k].var; o->occ[o->off[v]+fill[v]++]=ci; }
    }
    free(fill); return true;
}
static void occ_free(Occ2 *o){ free(o->off); free(o->occ); o->off=o->occ=NULL; }

/* glowest with frozen vars: starts from a[] values for frozen vars (assigned),
 * assigns all other vars by glowest, writes result back into a[]. */
static bool glowest_frozen(const Cnf *cnf,const Occ2 *o,const bool *frozen,bool *a){
    size_t nv=cnf->n_vars,nc=cnf->n_clauses;
    unsigned char *assigned=calloc(nv?nv:1,1), *done=calloc(nc?nc:1,1);
    uint32_t *unset=malloc((nc?nc:1)*sizeof*unset), *pos=calloc(nv?nv:1,sizeof*pos), *neg=calloc(nv?nv:1,sizeof*neg);
    if(!assigned||!done||!unset||!pos||!neg){ free(assigned);free(done);free(unset);free(pos);free(neg); return false; }
    for(size_t v=0;v<nv;v++) assigned[v]=frozen[v]?1:0;
    for(size_t ci=0;ci<nc;ci++){
        const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        bool sat=false; unset[ci]=0;
        for(size_t k=0;k<n;k++){
            size_t v=cl[k].var;
            if(assigned[v]){
                if((a[v]==cl[k].positive)) sat=true;
            } else unset[ci]++;
        }
        done[ci]=sat?1:0;
    }
    for(size_t ci=0;ci<nc;ci++){
        if(done[ci]) continue;
        const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        for(size_t k=0;k<n;k++) if(!assigned[cl[k].var]){
            if(cl[k].positive) pos[cl[k].var]++; else neg[cl[k].var]++;
        }
    }
    for(size_t step=0;step<nv;step++){
        size_t v=SIZE_MAX; size_t best=0;
        for(size_t u=0;u<nv;u++) if(!assigned[u]){
            size_t m=pos[u]>neg[u]?pos[u]:neg[u];
            if(v==SIZE_MAX||m>best){ v=u; best=m; }
        }
        if(v==SIZE_MAX) break;
        size_t fp=0,fn=0,op=0,on=0,tp=0,tn=0;
        for(size_t q=o->off[v];q<o->off[v+1];q++){
            size_t ci=o->occ[q];
            bool found=false;
            const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
            for(size_t k=0;k<n;k++) if(cl[k].var==v){ found=cl[k].positive; break; }
            if(found) tp++; else tn++;
            if(done[ci]) continue;
            if(unset[ci]==1){ if(found) fp++; else fn++; }
            else { if(found) op++; else on++; }
        }
        bool val;
        if(fp!=fn) val=fp>fn;
        else if(op!=on) val=op>on;
        else if(tp!=tn) val=tp>tn;
        else val=false;
        a[v]=val; assigned[v]=1;
        for(size_t q=o->off[v];q<o->off[v+1];q++){
            size_t ci=o->occ[q];
            if(unset[ci]>0) unset[ci]--;
            if(done[ci]) continue;
            bool found=false;
            const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
            for(size_t k=0;k<n;k++) if(cl[k].var==v){ found=cl[k].positive; break; }
            if(found!=val) continue;
            done[ci]=1;
            for(size_t k=0;k<n;k++) if(!assigned[cl[k].var]){
                if(cl[k].positive) pos[cl[k].var]--; else neg[cl[k].var]--;
            }
        }
    }
    free(assigned);free(done);free(unset);free(pos);free(neg); return true;
}

static size_t eval(const Cnf *cnf,const bool *a,unsigned char *sat){
    size_t rogue=0;
    for(size_t ci=0;ci<cnf->n_clauses;ci++){
        const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci); bool ok=false;
        for(size_t k=0;k<n;k++) if(a[cl[k].var]==cl[k].positive){ ok=true; break; }
        sat[ci]=ok?1:0; if(!ok) rogue++;
    }
    return rogue;
}

bool solver_init_glowest_swcr(Solver *s,const SolverConfig *cfg){
    (void)cfg;
    const Cnf *cnf=solver_cnf(s); size_t nv=cnf->n_vars,nc=cnf->n_clauses;
    bool *best=malloc(nv?nv:1); bool *trial=malloc(nv?nv:1);
    unsigned char *sat0=malloc(nc?nc:1),*sat1=malloc(nc?nc:1);
    bool *frozen=calloc(nv?nv:1,1); Occ2 o={0};
    if(!best||!trial||!sat0||!sat1||!frozen||!occ_build(cnf,&o)){
        free(best);free(trial);free(sat0);free(sat1);free(frozen);occ_free(&o); return false;
    }
    if(!solver_init_glowest(s)){ free(best);free(trial);free(sat0);free(sat1);free(frozen);occ_free(&o); return false; }
    memcpy(best,solver_assignment(s),nv);
    size_t rogue0=eval(cnf,best,sat0);

    while(rogue0>0){   /* each accept freezes a var, so this is bounded by nv */
        size_t target=SIZE_MAX;
        for(size_t ci=0;ci<nc;ci++) if(!sat0[ci]){ target=ci; break; }
        if(target==SIZE_MAX) break;
        bool accepted=false;
        const Lit*cl=cnf_clause(cnf,target); size_t n=cnf_clause_len(cnf,target);
        for(size_t k=0;k<n && !accepted;k++){
            size_t v=cl[k].var;
            if(frozen[v]) continue;
            memcpy(trial,best,nv);
            trial[v]=!trial[v];
            frozen[v]=true;
            bool ok=glowest_frozen(cnf,&o,frozen,trial);
            if(!ok){ frozen[v]=false; continue; }
            size_t rogue1=eval(cnf,trial,sat1);
            bool fine=sat1[target];   /* target fixed and no already-sat clause lost */
            if(fine) for(size_t ci=0;ci<nc;ci++) if(sat0[ci]&&!sat1[ci]){ fine=false; break; }
            if(fine){ memcpy(best,trial,nv); memcpy(sat0,sat1,nc); rogue0=rogue1; accepted=true; }
            else frozen[v]=false;
        }
        if(!accepted) break;
    }
    solver_set_assignment(s,best);
    free(best);free(trial);free(sat0);free(sat1);free(frozen);occ_free(&o);
    return true;
}
