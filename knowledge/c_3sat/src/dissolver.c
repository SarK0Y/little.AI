/* Dissolver: extraction (resolution + unit prop) then North-powered solve. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

typedef struct { Lit l[4]; uint8_t n; bool alive; } Cl;
typedef struct { Cl *c; size_t n, cap; size_t nvars; } F;

static void cl_kill(Cl*c){ c->alive=false; c->n=0; }
static int lit_cmp(const void *a,const void *b){
    const Lit *x=a,*y=b;
    if(x->var!=y->var) return x->var<y->var?-1:1;
    return (x->positive==y->positive)?0:(x->positive?1:-1);
}
static bool cl_taut(const Cl*c){ for(uint8_t i=0;i<c->n;i++) for(uint8_t j=i+1;j<c->n;j++) if(c->l[i].var==c->l[j].var && c->l[i].positive!=c->l[j].positive) return true; return false; }
static void cl_norm(Cl*c){
    qsort(c->l,c->n,sizeof*c->l,lit_cmp);
    uint8_t w=0; for(uint8_t i=0;i<c->n;i++){ if(w && c->l[w-1].var==c->l[i].var && c->l[w-1].positive==c->l[i].positive) continue; c->l[w++]=c->l[i]; }
    c->n=w;
}
static bool cl_eq(const Cl*a,const Cl*b){ if(a->n!=b->n) return false; for(uint8_t i=0;i<a->n;i++) if(a->l[i].var!=b->l[i].var||a->l[i].positive!=b->l[i].positive) return false; return true; }
static bool f_push(F*f,const Lit*l,size_t n){
    if(n>4) n=4;
    if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn) return false; f->c=nn; f->cap=nc; }
    Cl*c=&f->c[f->n]; memset(c,0,sizeof*c);
    memcpy(c->l,l,n*sizeof*c->l); c->n=(uint8_t)n; c->alive=true; cl_norm(c);
    if(cl_taut(c)){ cl_kill(c); return true; }
    for(size_t i=0;i<f->n;i++) if(f->c[i].alive && cl_eq(&f->c[i],c)){ cl_kill(c); return true; }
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
static void f_free(F*f){ if(!f) return; free(f->c); f->c=NULL; f->n=0; f->cap=0; }

static bool f_add_unique(F*f,const Lit*l,size_t n){
    if(n>4) return true;
    Cl c; memset(&c,0,sizeof(c)); memcpy(c.l,l,n*sizeof*l); c.n=(uint8_t)n; c.alive=true; cl_norm(&c);
    if(cl_taut(&c)) return true;
    for(size_t i=0;i<f->n;i++) if(f->c[i].alive && cl_eq(&f->c[i],&c)) return true;
    if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn) return false; f->c=nn; f->cap=nc; }
    fprintf(stderr,"DISS add c%zu n=%u:",f->n,n); for(uint8_t kk=0;kk<c.n;kk++) fprintf(stderr," %s%u",c.l[kk].positive?"":"-",c.l[kk].var+1); fprintf(stderr,"\n");
    f->c[f->n++]=c; return true;
}

static void f_compact(F*f){
    size_t w=0; for(size_t i=0;i<f->n;i++){ if(f->c[i].alive){ if(w!=i) f->c[w]=f->c[i]; w++; } }
    f->n=w;
}

static bool unit_propagate(F*f,int8_t *val,bool *contradiction){
    bool changed=false; *contradiction=false;
    for(;;){
        bool progress=false;
        for(size_t i=0;i<f->n;i++){
            Cl*c=&f->c[i]; if(!c->alive) continue;
            if(c->n==0){ *contradiction=true; return changed; }
            if(c->n==1){
                uint32_t v=c->l[0].var; bool pos=c->l[0].positive; int8_t want=pos?1:0;
                if(val[v]>=0){ if(val[v]!=want){ *contradiction=true; return changed; } cl_kill(c); progress=true; continue; }
                val[v]=want; cl_kill(c); changed=true; progress=true;
                for(size_t j=0;j<f->n;j++){
                    Cl*d=&f->c[j]; if(!d->alive) continue;
                    bool sat=false; uint8_t w=0;
                    for(uint8_t k=0;k<d->n;k++){
                        Lit lk=d->l[k];
                        if(lk.var==v){ if((lk.positive?1:0)==want){ sat=true; break; } else continue; }
                        d->l[w++]=lk;
                    }
                    if(sat){ cl_kill(d); continue; }
                    if(w!=d->n){
                        d->n=w; cl_norm(d);
                        if(d->n==0){ *contradiction=true; return changed; }
                    }
                }
            }
        }
        if(!progress) break;
    }
    return changed;
}

typedef struct TN { Lit k; struct TN *child,*sib; uint32_t ci; int8_t pol; } TN;
typedef struct { TN *buf; size_t n, cap; } TA;
static bool ta_reserve(TA*a,size_t need){
    if(a->n+need <= a->cap) return true;
    size_t nc=a->cap?a->cap*2:1024; while(nc < a->n+need) nc*=2;
    TN*nb=realloc(a->buf,nc*sizeof*nb); if(!nb) return false; a->buf=nb; a->cap=nc; return true;
}
static TN *tn_child(TA*a,TN*n,Lit k){
    for(TN*c=n->child;c;c=c->sib) if(c->k.var==k.var && c->k.positive==k.positive) return c;
    if(!ta_reserve(a,1)) return NULL;
    TN*c=&a->buf[a->n++]; memset(c,0,sizeof*c); c->k=k; c->ci=UINT32_MAX; c->sib=n->child; n->child=c; return c;
}

/* Try one resolution extraction round. Returns true if changed. */
static bool extract_round(F*f){
    TA a={0}; TN root; memset(&root,0,sizeof(root)); root.ci=UINT32_MAX;
    for(size_t i=0;i<f->n;i++){
        Cl*cl=&f->c[i]; if(!cl->alive) continue;
        for(uint8_t ai=0;ai<cl->n;ai++){
            TN *cur=&root; bool ok=true;
            for(uint8_t k=0;k<cl->n;k++){
                if(k==ai) continue;
                TN *ch=tn_child(&a,cur,cl->l[k]); if(!ch){ ok=false; break; } cur=ch;
            }
            if(!ok){ free(a.buf); return false; }
            int8_t pol = cl->l[ai].positive ? 1 : -1;
            if(cur->pol == -pol && cur->ci!=UINT32_MAX && cur->ci!=i && f->c[cur->ci].alive){
                uint8_t rn=cl->n-1;
                if(rn <= 2){
                    Lit rl[4]; uint8_t rwn=0; for(uint8_t k=0;k<cl->n;k++) if(k!=ai) rl[rwn++]=cl->l[k];
                    /* check if resolvent exists; only remove parents when resolvent present/added */
                    Cl rc; memset(&rc,0,sizeof(rc)); memcpy(rc.l,rl,rwn*sizeof*rl); rc.n=rwn; rc.alive=true; cl_norm(&rc);
                    bool exists=cl_taut(&rc);
                    for(size_t x=0;x<f->n && !exists;x++) if(f->c[x].alive && cl_eq(&f->c[x],&rc)) exists=true;
                    if(!exists){
                        if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn){ free(a.buf); return false; } f->c=nn; f->cap=nc; }
                        f->c[f->n++]=rc;
                        free(a.buf); return true; /* keep parents; sound but may not shrink */
                    }
                }
            }
            if(cur->pol==0 || cur->ci==UINT32_MAX || !f->c[cur->ci].alive){ cur->ci=(uint32_t)i; cur->pol=pol; }
        }
    }
    free(a.buf);
    return false;
}

static bool build_reduced_cnf(const F*f,const int8_t *val,Cnf *out){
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
        for(uint8_t k=0;k<c->n;k++){ out->lits[li].var=id[c->l[k].var]; out->lits[li].positive=c->l[k].positive; li++; }
    }
    out->off[oi]=li;
    free(id);
    return true;
}

/* 1=ok/ran, 0=UNSAT, -1=OOM */
int solver_init_dissolver(Solver *s, const SolverConfig *cfg){
    const Cnf *cnf=solver_cnf(s);
    F f;
    if(!f_from_cnf(&f,cnf)) return -1;
    int8_t *val=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*val);
    if(!val){ f_free(&f); return -1; }
    for(size_t v=0;v<cnf->n_vars;v++) val[v]=-1;

    bool contradiction=false;
    for(;;){
        unit_propagate(&f,val,&contradiction);
        if(contradiction) break;
        f_compact(&f);
        if(!extract_round(&f)) break;
    }
    if(contradiction){ f_free(&f); free(val); return 0; }

    Cnf red={0};
    if(!build_reduced_cnf(&f,val,&red)){ f_free(&f); free(val); return -1; }
    f_free(&f);

    if(red.n_clauses==0){
        bool *as=malloc(cnf->n_vars?cnf->n_vars:1);
        if(!as){ cnf_free(&red); free(val); return -1; }
        for(size_t v=0;v<cnf->n_vars;v++) as[v]=val[v]>0;
        solver_set_assignment(s,as); free(as); cnf_free(&red); free(val); return 1;
    }

    ResultSolver rs=solver_new(&red, cfg?cfg->seed:1);
    if(!rs.ok){ cnf_free(&red); free(val); return -1; }
    SolverConfig nc = cfg ? *cfg : solver_config_default();
    nc.init = INIT_NORTH;
    nc.initial = NULL;
    ResultSolve rr = solver_solve(rs.val, &nc);
    uint32_t *rid=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*rid);
    bool *as=malloc(cnf->n_vars?cnf->n_vars:1);
    if(!rid || !as){ free(rid); free(as); if(rr.ok) solve_result_free(&rr.val); solver_free(rs.val); cnf_free(&red); free(val); return -1; }
    size_t nn=0; for(size_t v=0;v<cnf->n_vars;v++) rid[v]=(val[v]<0)?(uint32_t)(nn++):UINT32_MAX;
    bool has=rr.ok && rr.val.status==SOLVE_SAT;
    for(size_t v=0;v<cnf->n_vars;v++){
        if(val[v]>=0) as[v]=val[v]>0;
        else { uint32_t rv=rid[v]; as[v]=(has && rv<red.n_vars)?rr.val.assignment[rv]:false; }
    }
    solver_set_assignment(s,as);
    free(rid); free(as);
    if(rr.ok) solve_result_free(&rr.val);
    solver_free(rs.val);
    cnf_free(&red);
    free(val);
    return 1;
}
