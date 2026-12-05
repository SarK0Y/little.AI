/* goc_trace: replicate goc/goc.2 round logic; after each adoption ask an exact DPLL
 * whether the adopted `known` still extends to a satisfying assignment. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sat.h"

static const Cnf *C; static size_t NV;

static int ext_dpll(int8_t *a){           /* 1 if a extends to a model */
    int8_t *b = malloc(NV); memcpy(b,a,NV);
    for(;;){ int ch=0;
        for(size_t ci=0;ci<C->n_clauses;ci++){
            const Lit*cl=cnf_clause(C,ci); size_t n=cnf_clause_len(C,ci);
            int sat=0,un=0; Lit ul={0};
            for(size_t k=0;k<n;k++){int v=b[cl[k].var];
                if(v<0){un++;ul=cl[k];} else if((bool)v==cl[k].positive){sat=1;break;}}
            if(sat) continue; if(un==0){free(b);return 0;}
            if(un==1){b[ul.var]=ul.positive; ch=1;}
        } if(!ch)break; }
    size_t pick=SIZE_MAX;
    for(size_t ci=0;ci<C->n_clauses&&pick==SIZE_MAX;ci++){
        const Lit*cl=cnf_clause(C,ci); size_t n=cnf_clause_len(C,ci); int sat=0; size_t f=SIZE_MAX;
        for(size_t k=0;k<n;k++){int v=b[cl[k].var]; if(v<0){if(f==SIZE_MAX)f=cl[k].var;} else if((bool)v==cl[k].positive){sat=1;break;}}
        if(!sat) pick=f; }
    if(pick==SIZE_MAX){free(b);return 1;}
    for(int x=0;x<2;x++){ int8_t *c=malloc(NV); memcpy(c,b,NV); c[pick]=x; int r=ext_dpll(c); free(c); if(r){free(b);return 1;} }
    free(b); return 0;
}
typedef struct{size_t v,occ;}GV;
static int cmp(const void*a,const void*b){const GV*x=a,*y=b; if(x->occ!=y->occ)return x->occ<y->occ?1:-1; return x->v<y->v?-1:x->v>y->v;}
static int allsat(const int8_t*val){
    for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);int s=0;
        for(size_t k=0;k<n;k++) if(val[cl[k].var]>=0&&(bool)val[cl[k].var]==cl[k].positive){s=1;break;}
        if(!s)return 0;} return 1; }
static size_t M; static size_t G_ORD[4096];
/* one round from `known`. fills best/runner (with chains), returns 1 SAT, 0 stuck, 2 progressed */
typedef struct{int8_t*best,*run;size_t bc,rc;int nd,nd_ext,sat;int best_ext_len_exists;size_t best_ext_len;}Round;
static void do_round(int8_t*known,Round*R,int check_all){
    GV*vars=malloc(NV*sizeof*vars); size_t*order=malloc(NV*sizeof*order); int8_t*val=malloc(NV);
    for(size_t v=0;v<NV;v++){vars[v].v=v;vars[v].occ=0;}
    for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);for(size_t k=0;k<n;k++)vars[cl[k].var].occ++;}
    qsort(vars,NV,sizeof*vars,cmp); size_t nu=0;
    for(size_t i=0;i<NV;i++) if(known[vars[i].v]<0) order[nu++]=vars[i].v;
    size_t take=nu<M?nu:M, nc=(size_t)1<<take; if(check_all) memcpy(G_ORD,order,take*sizeof(size_t));
    R->bc=R->rc=0;R->nd=R->nd_ext=R->sat=0;R->best_ext_len_exists=0;R->best_ext_len=0;
    for(size_t combo=0;combo<nc;combo++){
        memcpy(val,known,NV); for(size_t i=0;i<take;i++)val[order[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        if(allsat(val)){memcpy(R->best,val,NV);R->sat=1;break;}
        size_t det=0; for(size_t v=0;v<NV;v++)det+=val[v]>=0;
        R->nd++;
        if(check_all){ int e=ext_dpll(val); R->nd_ext+=e; if(e&&det>R->best_ext_len){R->best_ext_len=det;R->best_ext_len_exists=1;} }
        if(det>R->bc){ if(R->bc>R->rc){R->rc=R->bc;memcpy(R->run,R->best,NV);} R->bc=det;memcpy(R->best,val,NV);}
        else if(det>R->rc){R->rc=det;memcpy(R->run,val,NV);}
    }
    free(vars);free(order);free(val);
}
/* continue plain goc from known; return outcome, set *bad_round = first round (1-based, counting from start_round) whose adoption was inconsistent (0 = never) */
static int run_plain(int8_t*known,int start_round,int*bad_round,int*rounds){
    Round R={malloc(NV),malloc(NV)}; int r=start_round; *bad_round=0; int out;
    for(;;){
        size_t nu=0; for(size_t v=0;v<NV;v++) nu+=known[v]<0; if(!nu){out=1;break;}
        do_round(known,&R,0);
        if(R.sat){memcpy(known,R.best,NV);out=1;break;}
        if(R.bc==0){out=0;break;}
        memcpy(known,R.best,NV); if(!*bad_round && !ext_dpll(known)) *bad_round=r;
        r++;
    } *rounds=r-start_round; free(R.best);free(R.run); return out;
}
static void deep(int8_t*known){   /* round-1 correct chains -> plain goc outcome */
    size_t nu=0; for(size_t v=0;v<NV;v++) nu+=known[v]<0; (void)nu;
    size_t take=M<NV?M:NV; int8_t*val=malloc(NV); int tried=0,okc=0;
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        if(!ext_dpll(val)) continue;
        int bad,rounds; int8_t*k=malloc(NV); memcpy(k,val,NV);
        int out=run_plain(k,2,&bad,&rounds);
        printf("  correct r1 chain: plain goc from it -> %s, rounds=%d, first_bad_round=%d\n",out?"SAT":"STUCK",rounds,bad);
        free(k); tried++; (void)okc;
    } free(val); if(!tried) printf("  (no correct round-1 chain found)\n");
}
int main(int argc,char**argv){
    ResultCnf rc=cnf_from_dimacs_file(argv[1]); if(!rc.ok){fprintf(stderr,"parse\n");return 1;}
    C=&rc.val; NV=C->n_vars; M=atoi(argv[2]);
    int8_t*known=malloc(NV); memset(known,-1,NV); int8_t*known0=malloc(NV); memset(known0,-1,NV);
    Round R={malloc(NV),malloc(NV)};
    do_round(known,&R,1);
    int8_t*fb=malloc(NV); int fbready=R.rc>0; if(fbready)memcpy(fb,R.run,NV);
    if(R.sat){printf("SAT_ROUND1\n");return 0;}
    int b1_ext = R.bc? ext_dpll(R.best):0;
    int fb_ext = fbready? ext_dpll(fb):0;
    memcpy(known,R.best,NV);
    int bad,rounds; int out=run_plain(known,2,&bad,&rounds);
    printf("goc=%s r1_variants=%d r1_extendable=%d r1_adopted_ext=%d r1_adopted_len=%zu r1_best_ext_len=%zu bad_round=%d",
        out?"SAT":"FAIL",R.nd,R.nd_ext,b1_ext,R.bc,R.best_ext_len,b1_ext?bad:1);
    int out2=out;
    if(!out && fbready){ memcpy(known,fb,NV); int bad2,r2; out2=run_plain(known,2,&bad2,&r2);
        printf(" | fallback_ext=%d goc2=%s fb_bad_round=%d",fb_ext,out2?"SAT":"FAIL",fb_ext?bad2:1);}
    else if(!out) printf(" | no_fallback goc2=FAIL");
    printf("\n"); if(argc>3) deep(known0); return 0;
}
