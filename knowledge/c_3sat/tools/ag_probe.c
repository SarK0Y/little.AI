/* ag_probe: round-1 effect of acid.3's dissolver on top of 2-SAT closure.
 * Per variant (m top variables): dead by closure? dead only after dissolve? extra forced vars?
 * Soundness: is the variant consistent with a model (exact DPLL) ever declared dead? */
#include "../src/acidic.goc.c"
#include <stdio.h>
static const Cnf *C; static size_t NV;
static int ext_dpll(int8_t *a){
    int8_t *b=malloc(NV); memcpy(b,a,NV);
    for(;;){int ch=0;
        for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);int sat=0,un=0;Lit ul={0};
            for(size_t k=0;k<n;k++){int v=b[cl[k].var];if(v<0){un++;ul=cl[k];}else if((bool)v==cl[k].positive){sat=1;break;}}
            if(sat)continue;if(un==0){free(b);return 0;}if(un==1){b[ul.var]=ul.positive;ch=1;}}
        if(!ch)break;}
    size_t pick=SIZE_MAX;
    for(size_t ci=0;ci<C->n_clauses&&pick==SIZE_MAX;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);int sat=0;size_t f=SIZE_MAX;
        for(size_t k=0;k<n;k++){int v=b[cl[k].var];if(v<0){if(f==SIZE_MAX)f=cl[k].var;}else if((bool)v==cl[k].positive){sat=1;break;}}
        if(!sat)pick=f;}
    if(pick==SIZE_MAX){free(b);return 1;}
    for(int x=0;x<2;x++){int8_t*c=malloc(NV);memcpy(c,b,NV);c[pick]=x;int r=ext_dpll(c);free(c);if(r){free(b);return 1;}}
    free(b);return 0;}
int main(int argc,char**argv){
    ResultCnf rc=cnf_from_dimacs_file(argv[1]); if(!rc.ok)return 1; C=&rc.val; NV=C->n_vars; size_t M=atoi(argv[2]);
    AgVar*vars=malloc(NV*sizeof*vars); size_t*order=malloc(NV*sizeof*order); int8_t*known=malloc(NV),*sc=malloc(NV),*v1=malloc(NV),*v2=malloc(NV);
    memset(known,-1,NV);
    int save=0; (void)save;
    /* orig-popularity order (AG_REDUCED_ORDER irrelevant at round 1 for random 3-SAT, but force plain) */
    for(size_t v=0;v<NV;v++){vars[v].v=v;vars[v].occ=0;}
    for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);for(size_t k=0;k<n;k++)vars[cl[k].var].occ++;}
    qsort(vars,NV,sizeof*vars,ag_var_cmp); size_t nu=0; for(size_t i=0;i<NV;i++)order[nu++]=vars[i].v;
    size_t take=nu<M?nu:M, nc=(size_t)1<<take;
    int dead_cl=0,dead_extra=0,alive=0,unsound=0; long extra=0,base_total=0; int gained=0; int complete_cnt=0;
    for(size_t combo=0;combo<nc;combo++){
        memcpy(v1,known,NV); for(size_t i=0;i<take;i++)v1[order[i]]=(combo>>i)&1u;
        memcpy(v2,v1,NV);
        int r1=solver_2sat_closure(C,NV,v1);
        if(r1<=0){dead_cl++;continue;}
        bool comp; int r2=ag_strengthen(C,NV,v2,&comp);
        /* soundness: use the *assumption* (guess) for ext check */
        memcpy(sc,known,NV); for(size_t i=0;i<take;i++)sc[order[i]]=(combo>>i)&1u;
        if(r2<=0){dead_extra++; if(ext_dpll(sc))unsound++; continue;}
        alive++; size_t d1=ag_known(v1,NV),d2=ag_known(v2,NV); base_total+=d1; extra+=d2-d1; if(d2>d1)gained++; if(comp)complete_cnt++;
    }
    printf("variants=%zu dead_by_closure=%d dead_only_by_dissolve=%d alive=%d  alive_with_extra_forced=%d mean_extra_forced=%.2f (mean base chain %.1f) complete=%d UNSOUND_kills=%d\n",
        nc,dead_cl,dead_extra,alive,gained,alive?(double)extra/alive:0.0,alive?(double)base_total/alive:0.0,complete_cnt,unsound);
    return 0;}
