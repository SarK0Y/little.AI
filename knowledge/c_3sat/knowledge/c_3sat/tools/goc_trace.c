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
typedef struct{int8_t*best,*run;size_t bc,rc;int nd,nd_ext,sat;int best_ext_len_exists;size_t best_ext_len;int rank_longer,rank_ties; size_t cor_rp,cor_rf; int rp_less,rp_tie,rf_less,rf_tie; size_t mc[4]; int ml[4],mt[4];}Round;
static void do_round(int8_t*known,Round*R,int check_all){
    GV*vars=malloc(NV*sizeof*vars); size_t*order=malloc(NV*sizeof*order); int8_t*val=malloc(NV);
    for(size_t v=0;v<NV;v++){vars[v].v=v;vars[v].occ=0;}
    for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);for(size_t k=0;k<n;k++)vars[cl[k].var].occ++;}
    qsort(vars,NV,sizeof*vars,cmp); size_t nu=0;
    for(size_t i=0;i<NV;i++) if(known[vars[i].v]<0) order[nu++]=vars[i].v;
    size_t take=nu<M?nu:M, nc=(size_t)1<<take; if(check_all) memcpy(G_ORD,order,take*sizeof(size_t));
    size_t*dets=calloc(nc,sizeof*dets); unsigned char*exts=calloc(nc,1); size_t*rps=calloc(nc,sizeof*rps),*rfs=calloc(nc,sizeof*rfs); size_t*mm=calloc(nc*4,sizeof*mm);
    R->bc=R->rc=0;R->nd=R->nd_ext=R->sat=0;R->rank_longer=R->rank_ties=0;R->cor_rp=R->cor_rf=0;R->rp_less=R->rp_tie=R->rf_less=R->rf_tie=0; memset(R->mc,0,sizeof R->mc); memset(R->ml,0,sizeof R->ml); memset(R->mt,0,sizeof R->mt);R->best_ext_len_exists=0;R->best_ext_len=0;
    for(size_t combo=0;combo<nc;combo++){
        memcpy(val,known,NV); for(size_t i=0;i<take;i++)val[order[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        if(allsat(val)){memcpy(R->best,val,NV);R->sat=1;break;}
        size_t det=0; for(size_t v=0;v<NV;v++)det+=val[v]>=0;
        R->nd++;
        if(check_all){ int e=ext_dpll(val); dets[combo]=det; exts[combo]=e;
            { size_t rp=0,rf=0; for(size_t ci=0;ci<C->n_clauses;ci++){ const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci); int tp=0,tf=0,nun=0;
                for(size_t k=0;k<n;k++){ int v=val[cl[k].var]; if(v>=0){ if((bool)v==cl[k].positive){tp=1;tf=1;} } else { nun++; if(!cl[k].positive) tf=1; } }
                if(!tp){ if(nun==0)mm[combo*4+0]++; else if(nun==1)mm[combo*4+1]++; else if(nun==2)mm[combo*4+2]++; else mm[combo*4+3]++; }
                if(!tp)rp++; if(!tf)rf++; } rps[combo]=rp; rfs[combo]=rf; } R->nd_ext+=e; if(e&&det>R->best_ext_len){R->best_ext_len=det;R->best_ext_len_exists=1;} }
        if(det>R->bc){ if(R->bc>R->rc){R->rc=R->bc;memcpy(R->run,R->best,NV);} R->bc=det;memcpy(R->best,val,NV);}
        else if(det>R->rc){R->rc=det;memcpy(R->run,val,NV);}
    }
    if(check_all&&!R->sat){ size_t cd=0; for(size_t i=0;i<nc;i++) if(exts[i]) cd=dets[i];
        for(size_t i=0;i<nc;i++) if(dets[i]&&!exts[i]){ if(dets[i]>cd)R->rank_longer++; else if(dets[i]==cd)R->rank_ties++; } }
    if(check_all&&!R->sat){ size_t cp=0,cf=0; for(size_t i=0;i<nc;i++) if(exts[i]){cp=rps[i];cf=rfs[i];} R->cor_rp=cp;R->cor_rf=cf;
        for(int q=0;q<4;q++){ size_t c=0; for(size_t i=0;i<nc;i++) if(exts[i]) c=mm[i*4+q]; R->mc[q]=c;
            for(size_t i=0;i<nc;i++) if(dets[i]&&!exts[i]){ if(mm[i*4+q]<c)R->ml[q]++; else if(mm[i*4+q]==c)R->mt[q]++; } }
        for(size_t i=0;i<nc;i++) if(dets[i]&&!exts[i]){ if(rps[i]<cp)R->rp_less++; else if(rps[i]==cp)R->rp_tie++; if(rfs[i]<cf)R->rf_less++; else if(rfs[i]==cf)R->rf_tie++; } }
    free(dets);free(exts);free(rps);free(rfs);free(mm);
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

/* pure rogues (clauses with every literal false) of the assignment a branch ends with:
 * continue plain GOC from each round-1 candidate, complete unknowns with false. */
static size_t pure_rogues(const int8_t*k){
    size_t r=0; for(size_t ci=0;ci<C->n_clauses;ci++){ const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci); int ok=0;
        for(size_t j=0;j<n;j++){ int v=k[cl[j].var]; int val=v>=0?v:0; if((bool)val==cl[j].positive){ok=1;break;} }
        if(!ok)r++; } return r; }
static void final_mode(void){
    size_t take=M<NV?M:NV; int8_t*val=malloc(NV),*k=malloc(NV);
    int cor_out=-1; size_t cor_rog=0,cor_len=0; int nw=0,less=0,tie=0,wsat=0; size_t minw=(size_t)-1;
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        int ext=ext_dpll(val); memcpy(k,val,NV);
        int bad,rounds; int out=run_plain(k,2,&bad,&rounds); size_t rog=out?0:pure_rogues(k);
        if(ext){ cor_out=out; cor_rog=rog; for(size_t v=0;v<NV;v++) cor_len+=k[v]>=0; }
        else { nw++; wsat+=out; if(rog<minw)minw=rog; }
    }
    /* second pass for comparison counts (needs cor_rog) */
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        if(ext_dpll(val)) continue; memcpy(k,val,NV);
        int bad,rounds; int out=run_plain(k,2,&bad,&rounds); size_t rog=out?0:pure_rogues(k);
        if(rog<cor_rog)less++; else if(rog==cor_rog)tie++;
    }
    printf("  FINAL correct_out=%s correct_pure_rogues=%zu correct_known=%zu | wrong_branches=%d wrong_sat=%d wrong_min_rogues=%zu wrong_with_fewer=%d wrong_tied=%d\n",
        cor_out==1?"SAT":(cor_out==0?"STUCK":"none"),cor_rog,cor_len,nw,wsat,nw?minw:0,less,tie);
    free(val);free(k);
}

static int dpll_sol(int8_t *a,int8_t *out){   /* ext_dpll that also returns the model */
    int8_t *b=malloc(NV); memcpy(b,a,NV);
    for(;;){ int ch=0;
        for(size_t ci=0;ci<C->n_clauses;ci++){ const Lit*cl=cnf_clause(C,ci); size_t n=cnf_clause_len(C,ci);
            int sat=0,un=0; Lit ul={0};
            for(size_t k=0;k<n;k++){int v=b[cl[k].var]; if(v<0){un++;ul=cl[k];} else if((bool)v==cl[k].positive){sat=1;break;}}
            if(sat) continue; if(un==0){free(b);return 0;} if(un==1){b[ul.var]=ul.positive; ch=1;} }
        if(!ch)break; }
    size_t pick=SIZE_MAX;
    for(size_t ci=0;ci<C->n_clauses&&pick==SIZE_MAX;ci++){ const Lit*cl=cnf_clause(C,ci); size_t n=cnf_clause_len(C,ci); int sat=0; size_t f=SIZE_MAX;
        for(size_t k=0;k<n;k++){int v=b[cl[k].var]; if(v<0){if(f==SIZE_MAX)f=cl[k].var;} else if((bool)v==cl[k].positive){sat=1;break;}}
        if(!sat) pick=f; }
    if(pick==SIZE_MAX){ for(size_t v=0;v<NV;v++) out[v]=b[v]<0?0:b[v]; free(b); return 1; }
    for(int x=0;x<2;x++){ int8_t *c=malloc(NV); memcpy(c,b,NV); c[pick]=x; int r=dpll_sol(c,out); free(c); if(r){free(b);return 1;} }
    free(b); return 0; }
static void branches_mode(void){
    size_t take=M<NV?M:NV; int8_t*val=malloc(NV),*k=malloc(NV),*sol=malloc(NV),*none=malloc(NV); memset(none,-1,NV);
    if(!dpll_sol(none,sol)){ printf("  NOSOL\n"); return; }
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        int ext=ext_dpll(val); memcpy(k,val,NV);
        int bad,rounds; int out=run_plain(k,2,&bad,&rounds);
        size_t known=0,mist=0; for(size_t v=0;v<NV;v++) if(k[v]>=0){known++; if(k[v]!=sol[v]) mist++;}
        printf("  B ext=%d out=%d known=%zu mist=%zu rog=%zu\n",ext,out,known,mist,out?0:pure_rogues(k));
    }
    free(val);free(k);free(sol);free(none);
}

static void round1_mode(void){
    size_t take=M<NV?M:NV; int8_t*val=malloc(NV),*sol=malloc(NV),*none=malloc(NV); memset(none,-1,NV);
    if(!dpll_sol(none,sol)){ printf("  NOSOL\n"); return; }
    { size_t ones=0; for(size_t v=0;v<NV;v++) ones+=sol[v]; printf("  SOLONES %zu %zu\n",ones,NV); }
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        int ext=ext_dpll(val); size_t known=0,mist=0; for(size_t v=0;v<NV;v++) if(val[v]>=0){known++; if(val[v]!=sol[v]) mist++;}
        printf("  R ext=%d known=%zu mist=%zu rog=%zu\n",ext,known,mist,pure_rogues(val));
    }
    free(val);free(sol);free(none);
}

/* follow the CORRECT path round by round; per round compare the correct candidate with the wrong ones */
static void path_mode(void){
    int8_t*known=malloc(NV),*val=malloc(NV),*sol=malloc(NV),*nxt=malloc(NV),*none=malloc(NV); memset(none,-1,NV);
    if(!dpll_sol(none,sol)){ printf("  NOSOL\n"); return; }
    memset(known,-1,NV);
    size_t*occ=calloc(NV,sizeof*occ); size_t*order=malloc(NV*sizeof*order);
    for(size_t ci=0;ci<C->n_clauses;ci++){const Lit*cl=cnf_clause(C,ci);size_t n=cnf_clause_len(C,ci);for(size_t k=0;k<n;k++)occ[cl[k].var]++;}
    GV*gv=malloc(NV*sizeof*gv);
    for(int round=1;round<=40;round++){
        for(size_t v=0;v<NV;v++){gv[v].v=v;gv[v].occ=occ[v];} qsort(gv,NV,sizeof*gv,cmp);
        size_t nu=0; for(size_t i=0;i<NV;i++) if(known[gv[i].v]<0) order[nu++]=gv[i].v;
        if(!nu) break; size_t take=nu<M?nu:M; int have=0; size_t crog=0,cknown=0,cmist=0; int nw=0,less=0,tie=0,sameN=0,sameLess=0,sameTie=0; double exc=0; int sat=0;
        /* pass 1: locate correct */
        size_t ccombo=(size_t)-1;
        for(size_t combo=0;combo<((size_t)1<<take)&&!sat;combo++){
            memcpy(val,known,NV); for(size_t i=0;i<take;i++)val[order[i]]=(combo>>i)&1u;
            if(solver_2sat_closure(C,NV,val)<=0) continue;
            if(allsat(val)){sat=1;break;}
            if(ext_dpll(val)){ ccombo=combo; have=1; crog=pure_rogues(val); cknown=0; cmist=0; for(size_t v=0;v<NV;v++) if(val[v]>=0){cknown++; if(val[v]!=sol[v])cmist++;} memcpy(nxt,val,NV);} }
        if(sat){ printf("  P round=%d SAT\n",round); break; }
        if(!have){ printf("  P round=%d NOCORRECT\n",round); break; }
        for(size_t combo=0;combo<((size_t)1<<take);combo++){
            if(combo==ccombo) continue;
            memcpy(val,known,NV); for(size_t i=0;i<take;i++)val[order[i]]=(combo>>i)&1u;
            if(solver_2sat_closure(C,NV,val)<=0) continue;
            if(allsat(val)) continue;
            size_t rg=pure_rogues(val), kn=0; for(size_t v=0;v<NV;v++) kn+=val[v]>=0;
            nw++; exc+=(double)rg-(double)crog; if(rg<crog)less++; else if(rg==crog)tie++;
            if(kn==cknown){ sameN++; if(rg<crog)sameLess++; else if(rg==crog)sameTie++; }
        }
        printf("  P round=%d cand=%d correct_known=%zu correct_mist=%zu correct_rog=%zu wrong=%d wrong_fewer=%d wrong_tie=%d mean_excess=%.2f same_len=%d same_fewer=%d same_tie=%d\n",
            round,nw+1,cknown,cmist,crog,nw,less,tie,nw?exc/nw:0.0,sameN,sameLess,sameTie);
        memcpy(known,nxt,NV);
    }
    free(known);free(val);free(sol);free(nxt);free(none);free(occ);free(order);free(gv);
}

/* lookahead: advance every round-1 branch t more plain-GOC rounds; report rogues/known at each t */
static void look_mode(void){
    size_t take=M<NV?M:NV; int8_t*val=malloc(NV),*k=malloc(NV); Round R={malloc(NV),malloc(NV)};
    for(size_t combo=0;combo<((size_t)1<<take);combo++){
        memset(val,-1,NV); for(size_t i=0;i<take;i++)val[G_ORD[i]]=(combo>>i)&1u;
        if(solver_2sat_closure(C,NV,val)<=0) continue;
        if(allsat(val)) continue;
        int ext=ext_dpll(val); memcpy(k,val,NV);
        printf("  L ext=%d",ext); int state=0; /* 0 alive, 1 stuck, 2 sat */
        for(int tt=0;tt<=4;tt++){
            if(tt>0 && state==0){ do_round(k,&R,0); if(R.sat){ memcpy(k,R.best,NV); state=2; } else if(R.bc==0) state=1; else memcpy(k,R.best,NV); }
            size_t kn=0; for(size_t v=0;v<NV;v++) kn+=k[v]>=0;
            if(state==1) printf(" t%d=X",tt); else printf(" t%d=%zu/%zu",tt,state==2?0:pure_rogues(k),kn);
        }
        printf("\n");
    }
    free(val);free(k);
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
    printf("f_cor=%zu f_less=%d f_tie=%d u1_cor=%zu u1_less=%d u1_tie=%d u2_cor=%zu u2_less=%d u2_tie=%d u3_cor=%zu u3_less=%d u3_tie=%d rp_cor=%zu rp_less=%d rp_tie=%d rf_cor=%zu rf_less=%d rf_tie=%d rank_longer=%d rank_ties=%d goc=%s r1_variants=%d r1_extendable=%d r1_adopted_ext=%d r1_adopted_len=%zu r1_best_ext_len=%zu bad_round=%d",
        R.mc[0],R.ml[0],R.mt[0],R.mc[1],R.ml[1],R.mt[1],R.mc[2],R.ml[2],R.mt[2],R.mc[3],R.ml[3],R.mt[3],R.cor_rp,R.rp_less,R.rp_tie,R.cor_rf,R.rf_less,R.rf_tie,R.rank_longer,R.rank_ties,out?"SAT":"FAIL",R.nd,R.nd_ext,b1_ext,R.bc,R.best_ext_len,b1_ext?bad:1);
    int out2=out;
    if(!out && fbready){ memcpy(known,fb,NV); int bad2,r2; out2=run_plain(known,2,&bad2,&r2);
        printf(" | fallback_ext=%d goc2=%s fb_bad_round=%d",fb_ext,out2?"SAT":"FAIL",fb_ext?bad2:1);}
    else if(!out) printf(" | no_fallback goc2=FAIL");
    printf("\n"); if(argc>3){ if(argv[3][0]=='f') final_mode(); else if(argv[3][0]=='b') branches_mode(); else if(argv[3][0]=='r') round1_mode(); else if(argv[3][0]=='p') path_mode(); else if(argv[3][0]=='l') look_mode(); else deep(known0); } return 0;
}
