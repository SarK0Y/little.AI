/* Partial Dissolver Glowest (pad.glowest): eliminate vars in glowest order; no North. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>
#include <signal.h>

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
    if(n>4) return true; /* ignore oversized in partial mode */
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
static void f_compact(F*f){ size_t w=0; for(size_t i=0;i<f->n;i++){ if(f->c[i].alive){ if(w!=i) f->c[w]=f->c[i]; w++; } } f->n=w; }

static bool f_add_unique(F*f,const Lit*l,size_t n){
    if(n>4) return true;
    Cl c; memset(&c,0,sizeof(c)); memcpy(c.l,l,n*sizeof*l); c.n=(uint8_t)n; c.alive=true; cl_norm(&c);
    if(cl_taut(&c)) return true;
    for(size_t i=0;i<f->n;i++) if(f->c[i].alive && cl_eq(&f->c[i],&c)) return true;
    if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn) return false; f->c=nn; f->cap=nc; }
    f->c[f->n++]=c; return true;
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
                    if(w!=d->n){ d->n=w; if(d->n==0){ *contradiction=true; return changed; } }
                }
            }
        }
        if(!progress) break;
    }
    return changed;
}

static bool eliminate_var(F*f,uint32_t v,bool *changed,bool *contradiction){
    *changed=false; *contradiction=false;
    /* collect clauses containing v */
    for(size_t i=0;i<f->n;i++){
        Cl*a=&f->c[i]; if(!a->alive) continue;
        int ai=-1; for(uint8_t k=0;k<a->n;k++) if(a->l[k].var==v){ ai=(int)k; break; }
        if(ai<0) continue;
        bool apos=a->l[ai].positive;
        for(size_t j=i+1;j<f->n;j++){
            Cl*b=&f->c[j]; if(!b->alive) continue;
            int bi=-1; for(uint8_t k=0;k<b->n;k++) if(b->l[k].var==v){ bi=(int)k; break; }
            if(bi<0) continue;
            if(b->l[bi].positive==apos) continue;
            if(a->n != b->n) continue; /* simple: same length only */
            bool ok=true;
            for(uint8_t k=0;k<a->n;k++){
                if((int)k==ai) continue;
                Lit la=a->l[k];
                bool found=false;
                for(uint8_t m=0;m<b->n;m++){ if((int)m==bi) continue; if(b->l[m].var==la.var && b->l[m].positive==la.positive){ found=true; break; } }
                if(!found){ ok=false; break; }
            }
            if(!ok) continue;
            uint8_t rn=a->n-1; if(rn>4) continue;
            Lit rl[4]; uint8_t rwn=0; for(uint8_t k=0;k<a->n;k++) if((int)k!=ai) rl[rwn++]=a->l[k];
            Cl rc; memset(&rc,0,sizeof(rc)); memcpy(rc.l,rl,rwn*sizeof*rl); rc.n=rwn; rc.alive=true; cl_norm(&rc);
            bool exists=cl_taut(&rc);
            for(size_t x=0;x<f->n && !exists;x++) if(f->c[x].alive && cl_eq(&f->c[x],&rc)) exists=true;
            if(!exists){
                if(f->n==f->cap){ size_t nc=f->cap?f->cap*2:64; Cl*nn=realloc(f->c,nc*sizeof*nn); if(!nn) return false; f->c=nn; f->cap=nc; }
                f->c[f->n++]=rc;
            }
            cl_kill(&f->c[i]);
            cl_kill(&f->c[j]);
            *changed=true;
            return true;
        }
    }
    return true;
}

static bool build_reduced_cnf(const F*f,const int8_t *val,Cnf *out){
    size_t nv=f->nvars;
    uint32_t *id=malloc((nv?nv:1)*sizeof*id); if(!id) return false;
    size_t nn=0; for(size_t v=0;v<nv;v++) id[v]=(val[v]<0)?(uint32_t)(nn++):UINT32_MAX;
    size_t nc=0,nl=0; for(size_t i=0;i<f->n;i++){ const Cl*c=&f->c[i]; if(!c->alive) continue; nc++; nl+=c->n; }
    out->n_vars=nn; out->n_clauses=nc;
    out->off=malloc((nc+1)*sizeof*out->off); out->lits=malloc((nl?nl:1)*sizeof*out->lits);
    if(!out->off||!out->lits){ free(id); cnf_free(out); out->off=NULL; out->lits=NULL; out->n_clauses=0; out->n_vars=0; return false; }
    size_t oi=0,li=0;
    for(size_t i=0;i<f->n;i++){
        const Cl*c=&f->c[i]; if(!c->alive) continue;
        out->off[oi++]=li;
        for(uint8_t k=0;k<c->n;k++){ out->lits[li].var=id[c->l[k].var]; out->lits[li].positive=c->l[k].positive; li++; }
    }
    out->off[oi]=li; free(id); return true;
}

/* 1=sat,0=unsat,-1=unknown/timeout,-2=oom/err */
static int run_north_budget(const Cnf *cnf, const SolverConfig *cfg, bool *asgn){
    size_t budget = cfg && cfg->timeout_n_rerun_ms ? cfg->timeout_n_rerun_ms : 2;
    size_t attempts = cfg && cfg->timeout_n_rerun_attempts ? cfg->timeout_n_rerun_attempts : 1;
    char tpath[] = "/tmp/opencode/pad-XXXXXX";
    int fd = mkstemp(tpath);
    if(fd < 0) return -2;
    close(fd);
    for(size_t attempt=0; attempt<attempts; attempt++){
        pid_t pid = fork();
        if(pid < 0){ unlink(tpath); return -2; }
        if(pid == 0){
            ResultSolver rs = solver_new(cnf, cfg?cfg->seed:1);
            if(!rs.ok) _exit(2);
            SolverConfig nc = cfg ? *cfg : solver_config_default();
            nc.init = INIT_NORTH; nc.initial = NULL; nc.timeout_n_rerun_ms = 0; nc.timeout_n_rerun_attempts = 0;
            ResultSolve rr = solver_solve(rs.val, &nc);
            int code = 3;
            if(rr.ok){
                if(rr.val.status==SOLVE_SAT){
                    FILE *f=fopen(tpath,"wb");
                    if(f){ fwrite(rr.val.assignment,1,cnf->n_vars,f); fclose(f); }
                    code=0;
                } else if(rr.val.status==SOLVE_UNSAT) code=4;
                else code=3;
                solve_result_free(&rr.val);
            }
            solver_free(rs.val);
            _exit(code);
        }
        struct timespec t0; clock_gettime(CLOCK_MONOTONIC,&t0);
        int st=0; bool timed_out=false;
        for(;;){
            pid_t w=waitpid(pid,&st,WNOHANG);
            if(w==pid) break;
            if(w<0){ if(errno==EINTR) continue; kill(pid,SIGKILL); waitpid(pid,&st,0); unlink(tpath); return -2; }
            struct timespec now; clock_gettime(CLOCK_MONOTONIC,&now);
            size_t ms=(size_t)((now.tv_sec-t0.tv_sec)*1000 + (now.tv_nsec-t0.tv_nsec)/1000000);
            if(ms >= budget){ timed_out=true; kill(pid,SIGKILL); waitpid(pid,&st,0); break; }
            struct timespec sl={0,10000000}; nanosleep(&sl,NULL);
        }
        if(timed_out) continue;
        if(WIFEXITED(st)){
            int code=WEXITSTATUS(st);
            if(code==0){
                FILE *f=fopen(tpath,"rb");
                if(f){ fread(asgn,1,cnf->n_vars,f); fclose(f); }
                unlink(tpath); return 1;
            }
            if(code==4){ unlink(tpath); return 0; }
            if(code==3){ unlink(tpath); return -1; }
            unlink(tpath); return -2;
        }
        unlink(tpath); return -2;
    }
    unlink(tpath);
    return -1;
}

static uint32_t *glowest_order(const F*f, size_t *out_n){
    size_t n=f->nvars;
    size_t *cnt=calloc(n?n:1,sizeof*cnt);
    uint32_t *order=malloc((n?n:1)*sizeof*order);
    if(!cnt||!order){ free(cnt); free(order); *out_n=0; return NULL; }
    for(size_t i=0;i<f->n;i++){
        Cl*c=&f->c[i]; if(!c->alive) continue;
        for(uint8_t k=0;k<c->n;k++) if(c->l[k].var<n) cnt[c->l[k].var]++;
    }
    for(size_t i=0;i<n;i++) order[i]=(uint32_t)i;
    for(size_t i=0;i<n;i++){
        size_t best=i;
        for(size_t j=i+1;j<n;j++) if(cnt[order[j]]>cnt[order[best]]) best=j;
        if(best!=i){ uint32_t t=order[i]; order[i]=order[best]; order[best]=t; }
    }
    free(cnt); *out_n=n; return order;
}

int solver_init_pad_glowest(Solver *s, const SolverConfig *cfg){
    const Cnf *cnf=solver_cnf(s);
    F f; if(!f_from_cnf(&f,cnf)) return -1;
    int8_t *val=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*val);
    if(!val){ f_free(&f); return -1; }
    for(size_t v=0;v<cnf->n_vars;v++) val[v]=-1;
    bool contra=false;
    unit_propagate(&f,val,&contra);
    if(contra){ f_free(&f); free(val); return 0; }

    size_t on=0; uint32_t *order=glowest_order(&f,&on);
    if(!order && cnf->n_vars){ f_free(&f); free(val); return -1; }
    for(size_t oi=0; oi<on; oi++){
        uint32_t vi=order[oi];
        bool changed=false;
        do {
            changed=false;
            bool ok = eliminate_var(&f, vi, &changed, &contra);
            if(!ok){ free(order); f_free(&f); free(val); return -1; }
            if(contra){ free(order); f_free(&f); free(val); return 0; }
            if(changed){ unit_propagate(&f,val,&contra); if(contra){ free(order); f_free(&f); free(val); return 0; } f_compact(&f); }
        } while(changed);

    }
    Cnf red={0};
    if(!build_reduced_cnf(&f,val,&red)){ free(order); f_free(&f); free(val); return -1; }
    bool *as=malloc(cnf->n_vars?cnf->n_vars:1);
    if(!as){ cnf_free(&red); free(order); f_free(&f); free(val); return -1; }
    if(red.n_clauses==0){
        for(size_t v=0;v<cnf->n_vars;v++) as[v]=val[v]>0;
    } else {
        ResultSolver rs=solver_new(&red, cfg?cfg->seed:1);
        if(!rs.ok){ free(as); cnf_free(&red); free(order); f_free(&f); free(val); return -1; }
        solver_init_glowest(rs.val);
        uint32_t *rid=malloc((cnf->n_vars?cnf->n_vars:1)*sizeof*rid);
        if(!rid){ solver_free(rs.val); free(as); cnf_free(&red); free(order); f_free(&f); free(val); return -1; }
        size_t nn=0; for(size_t v=0;v<cnf->n_vars;v++) rid[v]=(val[v]<0)?(uint32_t)(nn++):UINT32_MAX;
        const bool *ra=solver_assignment(rs.val);
        for(size_t v=0;v<cnf->n_vars;v++){
            if(val[v]>=0) as[v]=val[v]>0;
            else { uint32_t rv=rid[v]; as[v]=(rv<red.n_vars)?ra[rv]:false; }
        }
        free(rid); solver_free(rs.val);
    }
    solver_set_assignment(s,as); free(as);
    cnf_free(&red); free(order); f_free(&f); free(val);
    return 1;
}
