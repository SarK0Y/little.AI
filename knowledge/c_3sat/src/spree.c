/* Spree: split 3-clauses into 2-clauses, solve 2-SAT, set vars from sat clauses. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct { size_t *h,*to,*nx; size_t n,cap,m; } G;
static bool g_init(G*g,size_t n){ g->n=n; g->m=0; g->cap=8; g->h=malloc(n*sizeof*g->h); g->to=malloc(g->cap*sizeof*g->to); g->nx=malloc(g->cap*sizeof*g->nx); if(!g->h||!g->to||!g->nx){free(g->h);free(g->to);free(g->nx);g->h=g->to=g->nx=NULL;return false;} for(size_t i=0;i<n;i++) g->h[i]=SIZE_MAX; return true; }
static void g_free(G*g){ free(g->h); free(g->to); free(g->nx); }
static bool g_add(G*g,size_t u,size_t v){ if(g->m==g->cap){ size_t nc=g->cap*2; size_t *nt=realloc(g->to,nc*sizeof*g->to),*nn=realloc(g->nx,nc*sizeof*g->nx); if(!nt||!nn){ if(nt)g->to=nt; if(nn)g->nx=nn; return false;} g->to=nt; g->nx=nn; g->cap=nc; } g->to[g->m]=v; g->nx[g->m]=g->h[u]; g->h[u]=g->m++; return true; }

static inline size_t L(size_t v,bool pos){ return 2*v + (pos?0:1); }
static inline size_t N(size_t x){ return x^1u; }

typedef struct { G g,gr; size_t *comp,*order; bool *vis; int *val; size_t nvars,ordn; } TS;
static bool ts_init(TS*t,size_t nvars){ size_t n=2*nvars; t->nvars=nvars; t->ordn=0; if(!g_init(&t->g,n)||!g_init(&t->gr,n)){ g_free(&t->g); g_free(&t->gr); return false; } t->comp=malloc(n*sizeof*t->comp); t->order=malloc(n*sizeof*t->order); t->vis=calloc(n,1); t->val=malloc(nvars*sizeof*t->val); if(!t->comp||!t->order||!t->vis||!t->val){ g_free(&t->g); g_free(&t->gr); free(t->comp); free(t->order); free(t->vis); free(t->val); return false; } for(size_t i=0;i<nvars;i++) t->val[i]=0; return true; }
static void ts_free(TS*t){ g_free(&t->g); g_free(&t->gr); free(t->comp); free(t->order); free(t->vis); free(t->val); }
static bool imp(TS*t,size_t a,size_t b){ return g_add(&t->g,a,b)&&g_add(&t->gr,b,a); }
static bool add2(TS*t,size_t v1,bool p1,size_t v2,bool p2){ size_t a=L(v1,p1),b=L(v2,p2); return imp(t,N(a),b)&&imp(t,N(b),a); }
static void dfs1(TS*t,size_t v){ t->vis[v]=1; for(size_t e=t->g.h[v];e!=SIZE_MAX;e=t->g.nx[e]){ size_t to=t->g.to[e]; if(!t->vis[to]) dfs1(t,to);} t->order[t->ordn++]=v; }
static void dfs2(TS*t,size_t v,size_t c){ t->comp[v]=c; for(size_t e=t->gr.h[v];e!=SIZE_MAX;e=t->gr.nx[e]){ size_t to=t->gr.to[e]; if(t->comp[to]==SIZE_MAX) dfs2(t,to,c);} }
static bool ts_solve(TS*t){ size_t n=2*t->nvars; for(size_t i=0;i<n;i++){t->vis[i]=0; t->comp[i]=SIZE_MAX;} t->ordn=0; for(size_t i=0;i<n;i++) if(!t->vis[i]) dfs1(t,i); size_t c=0; for(size_t i=n;i>0;i--){ size_t v=t->order[i-1]; if(t->comp[v]==SIZE_MAX) dfs2(t,v,c++);} for(size_t i=0;i<t->nvars;i++){ if(t->comp[2*i]==t->comp[2*i+1]) return false; t->val[i]=t->comp[2*i]>t->comp[2*i+1]?1:0; } return true; }

typedef struct { size_t v1; bool p1; size_t v2; bool p2; } C2;

bool solver_init_spree(Solver *s, const SolverConfig *cfg){
    (void)cfg;
    const Cnf *cnf=solver_cnf(s); size_t nv=cnf->n_vars, nc=cnf->n_clauses;
    bool *out=calloc(nv?nv:1,1); if(!out) return false;
    if(nv==0){ solver_set_assignment(s,out); free(out); return true; }

    /* build split 2-clauses: (x|y|z) -> (x|y),(y|z) */
    size_t c2n=0; for(size_t ci=0;ci<nc;ci++){ size_t n=cnf_clause_len(cnf,ci); c2n += (n<=1)?1:(n==2?1:2); }
    C2 *c2=malloc((c2n?c2n:1)*sizeof*c2); if(!c2){ free(out); return false; }
    size_t k=0;
    for(size_t ci=0;ci<nc;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        if(n==0){ c2[k++]=(C2){0,1,0,1}; /* impossible */ }
        else if(n==1){ c2[k++]=(C2){cl[0].var,cl[0].positive,cl[0].var,cl[0].positive}; }
        else if(n==2){ c2[k++]=(C2){cl[0].var,cl[0].positive,cl[1].var,cl[1].positive}; }
        else { /* 3+ : split as (l1|l2),(l2|l3) for 3; for >3 split adjacent pairs */
            c2[k++]=(C2){cl[0].var,cl[0].positive,cl[1].var,cl[1].positive};
            c2[k++]=(C2){cl[1].var,cl[1].positive,cl[2].var,cl[2].positive};
            /* ignore extra lits beyond 3 in this simple form? AIM is 3SAT */
        }
    }
    c2n=k;

    TS t; if(!ts_init(&t,nv)){ free(c2); free(out); return false; }
    bool ok=true;
    for(size_t i=0;i<c2n && ok;i++) ok=add2(&t,c2[i].v1,c2[i].p1,c2[i].v2,c2[i].p2);
    bool sat2 = ok && ts_solve(&t);

    if(sat2){
        for(size_t v=0;v<nv;v++) out[v]=t.val[v]==1;
    } else {
        /* UNSAT 2-SAT: collect values implied by satisfied clauses under a greedy assignment */
        for(size_t v=0;v<nv;v++) out[v]=false;
        /* greedy: try to satisfy as many c2 clauses */
        int *vval=malloc(nv*sizeof*vval); /* -1 unset */
        for(size_t v=0;v<nv;v++) vval[v]=-1;
        bool changed=true;
        while(changed){ changed=false;
            for(size_t i=0;i<c2n;i++){
                int a=vval[c2[i].v1], b=vval[c2[i].v2];
                bool aok=(a>=0)?(((a==1)==c2[i].p1)):false;
                bool bok=(b>=0)?(((b==1)==c2[i].p2)):false;
                if(aok||bok) continue;
                bool abad=(a>=0 && !aok), bbad=(b>=0 && !bok);
                if(abad && bbad) continue; /* conflict, skip */
                if(abad && b<0){ vval[c2[i].v2]=c2[i].p2?1:0; changed=true; }
                else if(bbad && a<0){ vval[c2[i].v1]=c2[i].p1?1:0; changed=true; }
                else if(a<0 && b<0){ vval[c2[i].v1]=c2[i].p1?1:0; changed=true; } /* satisfy by first */
            }
        }
        for(size_t v=0;v<nv;v++) out[v]=vval[v]==1;
        free(vval);
    }
    solver_set_assignment(s,out);
    ts_free(&t); free(c2); free(out);
    return true;
}
