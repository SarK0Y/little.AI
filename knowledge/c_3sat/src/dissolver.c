/* Dissolver: extraction (resolution + unit prop) then North-powered solve. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

typedef struct { Lit *l; size_t n, cap; bool alive; } Cl;
typedef struct { Cl *c; size_t n, cap; size_t nvars; } F;

static int lit_cmp(const void *a,const void *b){
    const Lit *x=a,*y=b;
    if(x->var!=y->var) return x->var<y->var?-1:1;
    return (x->positive==y->positive)?0:(x->positive?1:-1);
}
static bool cl_taut(const Cl*c){ for(size_t i=0;i<c->n;i++) for(size_t j=i+1;j<c->n;j++) if(c->l[i].var==c->l[j].var && c->l[i].positive!=c->l[j].positive) return true; return false; }
static void cl_norm(Cl*c){
    qsort(c->l,c->n,sizeof*c->l,lit_cmp);
    size_t w=0; for(size_t i=0;i<c->n;i++){ if(w && c->l[w-1].var==c->l[i].var && c->l[w-1].positive==c->l[i].positive) continue; c->l[w++]=c->l[i]; }
    c->n=w;
}
static bool cl_eq(const Cl*a,const Cl*b){ if(a->n!=b->n) return false; for(size_t i=0;i<a->n;i++) if(a->l[i].var!=b->l[i].var||a->l[i].positive!=b->l[i].positive) return false; return true; }
static bool f_push(F*f,const Lit*l,size_t n){
    if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn) return false; f->c=nn; f->cap=nc; }
    Cl*c=&f->c[f->n]; c->l=malloc((n?n:1)*sizeof*c->l); if(!c->l) return false;
    memcpy(c->l,l,n*sizeof*c->l); c->n=n; c->cap=n?n:1; c->alive=true; cl_norm(c);
    if(cl_taut(c)){ free(c->l); c->l=NULL; c->n=0; c->alive=false; return true; }
    for(size_t i=0;i<f->n;i++) if(f->c[i].alive && cl_eq(&f->c[i],c)){ free(c->l); c->l=NULL; c->n=0; c->alive=false; return true; }
    f->n++; return true;
}
static bool f_from_cnf(F*f,const Cnf*cnf){
    f->c=NULL; f->n=0; f->cap=0; f->nvars=cnf->n_vars;
    for(size_t i=0;i<cnf->n_clauses;i++){
        const Lit*cl=cnf_clause(cnf,i); size_t n=cnf_clause_len(cnf,i);
        if(!f_push(f,cl,n)) return false;
    }
    return true;
}
static void f_free(F*f){ if(!f) return; for(size_t i=0;i<f->n;i++) free(f->c[i].l); free(f->c); f->c=NULL; f->n=0; f->cap=0; }

static bool f_add_unique(F*f,const Lit*l,size_t n){
    Lit *cp=malloc((n?n:1)*sizeof*cp); if(!cp) return false; memcpy(cp,l,n*sizeof*cp);
    Cl c={.l=cp,.n=n,.cap=n?n:1,.alive=true}; cl_norm(&c);
    if(cl_taut(&c)){ free(cp); return true; }
    for(size_t i=0;i<f->n;i++) if(f->c[i].alive && cl_eq(&f->c[i],&c)){ free(cp); return true; }
    if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn){ free(cp); return false; } f->c=nn; f->cap=nc; }
    f->c[f->n++]=c; return true;
}

/* Unit propagation: set units, remove satisfied clauses, remove false lits. */
static bool unit_propagate(F*f,int8_t *val,bool *contradiction){
    bool changed=false; *contradiction=false;
    for(;;){
        bool progress=false;
        for(size_t i=0;i<f->n;i++){
            Cl*c=&f->c[i]; if(!c->alive) continue;
            if(c->n==0){ *contradiction=true; return changed; }
            if(c->n==1){
                uint32_t v=c->l[0].var; bool pos=c->l[0].positive; int8_t want=pos?1:0;
                if(val[v]>=0){ if(val[v]!=want){ *contradiction=true; return changed; } c->alive=false; progress=true; continue; }
                val[v]=want; c->alive=false; changed=true; progress=true;
                for(size_t j=0;j<f->n;j++){
                    Cl*d=&f->c[j]; if(!d->alive) continue;
                    bool sat=false; size_t w=0;
                    for(size_t k=0;k<d->n;k++){
                        Lit lk=d->l[k];
                        if(lk.var==v){ if((lk.positive?1:0)==want){ sat=true; break; } else continue; }
                        d->l[w++]=lk;
                    }
                    if(sat){ d->alive=false; continue; }
                    if(w!=d->n){ d->n=w; if(d->n==0){ *contradiction=true; return changed; } }
                }
            }
        }
        if(!progress) break;
    }
    return changed;
}

typedef struct TN { Lit k; struct TN *child,*sib; size_t ci; int8_t pol; } TN;
static TN *tn_child(TN*n,Lit k){
    for(TN*c=n->child;c;c=c->sib) if(c->k.var==k.var && c->k.positive==k.positive) return c;
    TN*c=calloc(1,sizeof*c); if(!c) return NULL; c->k=k; c->ci=SIZE_MAX; c->sib=n->child; n->child=c; return c;
}
static void tn_free(TN*n){ for(TN*c=n->child;c;){TN*nx=c->sib; tn_free(c); c=nx;} free(n); }

/* Try one resolution extraction round. Returns true if changed. */
static bool extract_round(F*f){
    TN root={0}; root.ci=SIZE_MAX;
    for(size_t i=0;i<f->n;i++){
        Cl*a=&f->c[i]; if(!a->alive) continue;
        for(size_t ai=0;ai<a->n;ai++){
            TN *cur=&root; bool ok=true;
            for(size_t k=0;k<a->n;k++){
                if(k==ai) continue;
                TN *ch=tn_child(cur,a->l[k]); if(!ch){ ok=false; break; } cur=ch;
            }
            if(!ok){ tn_free(root.child); return false; }
            int8_t pol = a->l[ai].positive ? 1 : -1;
            if(cur->pol == -pol && cur->ci!=SIZE_MAX && cur->ci!=i && f->c[cur->ci].alive){
                Cl *b=&f->c[cur->ci];
                size_t rn=a->n-1; Lit *rl=malloc((rn?rn:1)*sizeof*rl);
                if(!rl){ tn_free(root.child); return false; }
                size_t rwn=0; for(size_t k=0;k<a->n;k++) if(k!=ai) rl[rwn++]=a->l[k];
                a->alive=false; b->alive=false;
                bool ok2=f_add_unique(f,rl,rwn);
                free(rl); tn_free(root.child); return ok2;
            }
            if(cur->pol==0 || cur->ci==SIZE_MAX || !f->c[cur->ci].alive){ cur->ci=i; cur->pol=pol; }
        }
    }
    tn_free(root.child);
    return false;
}

static bool build_reduced_cnf(const F*f,const int8_t *val,Cnf *out){
    /* map unset vars to compact ids */
    size_t nv=f->nvars;
    uint32_t *id=malloc((nv?nv:1)*sizeof*id);
    if(!id) return false;
    size_t nn=0;
    for(size_t v=0;v<nv;v++) id[v]=(val[v]<0)?(uint32_t)(nn++):UINT32_MAX;
    size_t nc=0; size_t nl=0;
    for(size_t i=0;i<f->n;i++){ const Cl*c=&f->c[i]; if(!c->alive) continue; nc++; nl+=c->n; }
    out->n_vars=nn; out->n_clauses=nc;
    out->off=malloc((nc+1)*sizeof*out->off);
    out->lits=malloc((nl?nl:1)*sizeof*out->lits);
    if(!out->off||!out->lits){ free(id); cnf_free(out); out->off=NULL; out->lits=NULL; out->n_clauses=0; out->n_vars=0; return false; }
    size_t oi=0, li=0;
    for(size_t i=0;i<f->n;i++){
        const Cl*c=&f->c[i]; if(!c->alive) continue;
        out->off[oi++]=li;
        for(size_t k=0;k<c->n;k++){ out->lits[li].var=id[c->l[k].var]; out->lits[li].positive=c->l[k].positive; li++; }
    }
    out->off[oi]=li;
    free(id);
    return true;
}

bool solver_init_dissolver(Solver *s, const SolverConfig *cfg){
    const Cnf *cnf=solver_cnf(s);
    F f;
    if(!f_from_cnf(&f,cnf)) return false;
    int8_t *val=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*val);
    if(!val){ f_free(&f); return false; }
    for(size_t v=0;v<cnf->n_vars;v++) val[v]=-1;

    bool contradiction=false;
    for(;;){
        unit_propagate(&f,val,&contradiction);
        if(contradiction) break;
        if(!extract_round(&f)) break;
        /* extraction changed clauses; unit prop next loop */
    }
    if(contradiction){ f_free(&f); free(val); return false; }

    Cnf red={0};
    if(!build_reduced_cnf(&f,val,&red)){ f_free(&f); free(val); return false; }
    f_free(&f);

    bool ok=false;
    if(red.n_clauses==0){
        /* all satisfied by unit prop */
        bool *as=malloc(cnf->n_vars?cnf->n_vars:1);
        if(as){ for(size_t v=0;v<cnf->n_vars;v++) as[v]=val[v]>0; solver_set_assignment(s,as); free(as); ok=true; }
        cnf_free(&red); free(val); return ok;
    }

    ResultSolver rs=solver_new(&red, cfg?cfg->seed:1);
    if(!rs.ok){ cnf_free(&red); free(val); return false; }
    SolverConfig nc = cfg ? *cfg : solver_config_default();
    nc.init = INIT_NORTH; /* north-powered routine */
    nc.initial = NULL;
    ResultSolve rr = solver_solve(rs.val, &nc);
    if(rr.ok && rr.val.status==SOLVE_SAT){
        /* map back: reduced vars are compacted over unset vars */
        uint32_t *rid=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*rid);
        if(rid){
            size_t nn=0; for(size_t v=0;v<cnf->n_vars;v++) rid[v]=(val[v]<0)?(uint32_t)(nn++):UINT32_MAX;
            bool *as=malloc(cnf->n_vars?cnf->n_vars:1);
            if(as){
                for(size_t v=0;v<cnf->n_vars;v++){
                    if(val[v]>=0) as[v]=val[v]>0;
                    else { uint32_t rv=rid[v]; as[v]=(rv<red.n_vars)?rr.val.assignment[rv]:false; }
                }
                solver_set_assignment(s,as); free(as); ok=true;
            }
            free(rid);
        }
    }
    if(rr.ok) solve_result_free(&rr.val);
    solver_free(rs.val);
    cnf_free(&red);
    free(val);
    return ok;
}
