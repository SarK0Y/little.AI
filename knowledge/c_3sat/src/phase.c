/* Phase: branch on ordinary vars, big vars derived by definition. */
#include "sat.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct { uint32_t a_var,b_var; uint8_t a_pos,b_pos; } Def;

typedef struct {
    const Cnf *cnf; /* tmp cnf: nv+nd vars */
    size_t nv, nd, nc;
    Def *def;
    int8_t *val;      /* -1/0/1, nv+nd */
    uint8_t *sat;     /* clause satisfied */
    int *nsat;        /* n true lits per clause */
    int *nunk;        /* n unset lits per clause */
    /* occurrence lists */
    size_t *occ_off, *occ; /* clause indices per var */
    /* trail */
    size_t *trail_var; int8_t *trail_old; size_t tv, tvcap;
    size_t *trail_csat; uint8_t *trail_csat_old;
    size_t *trail_ns; int *trail_nsat_old, *trail_nunk_old; size_t tcs, tcscap;
} P;

static inline bool lit_true(int8_t v, bool pos){ return v>=0 && ((v==1)==pos); }
static inline bool lit_false(int8_t v, bool pos){ return v>=0 && ((v==1)!=pos); }



static bool ensure_tv(P *p){ if(p->tv<p->tvcap) return true; size_t nc=p->tvcap?p->tvcap*2:1024; size_t *nv=realloc(p->trail_var,nc*sizeof*p->trail_var); int8_t *no=realloc(p->trail_old,nc*sizeof*p->trail_old); if(!nv||!no){ if(nv)p->trail_var=nv; if(no)p->trail_old=no; return false; } p->trail_var=nv; p->trail_old=no; p->tvcap=nc; return true; }
static bool ensure_tcs(P *p){ if(p->tcs<p->tcscap) return true; size_t nc=p->tcscap?p->tcscap*2:1024; size_t *a=realloc(p->trail_csat,nc*sizeof*p->trail_csat); uint8_t *b=realloc(p->trail_csat_old,nc*sizeof*p->trail_csat_old); size_t *c=realloc(p->trail_ns,nc*sizeof*p->trail_ns); int *d=realloc(p->trail_nsat_old,nc*sizeof*p->trail_nsat_old); int *e=realloc(p->trail_nunk_old,nc*sizeof*p->trail_nunk_old); if(!a||!b||!c||!d||!e){ if(a)p->trail_csat=a; if(b)p->trail_csat_old=b; if(c)p->trail_ns=c; if(d)p->trail_nsat_old=d; if(e)p->trail_nunk_old=e; return false; } p->trail_csat=a; p->trail_csat_old=b; p->trail_ns=c; p->trail_nsat_old=d; p->trail_nunk_old=e; p->tcscap=nc; return true; }

static bool assign(P *p, size_t v, int8_t val){
    if(p->val[v]>=0) return p->val[v]==val;
    if(!ensure_tv(p)) return false;
    p->trail_var[p->tv]=v; p->trail_old[p->tv]=p->val[v]; p->tv++;
    p->val[v]=val;
    /* update clauses */
    for(size_t i=p->occ_off[v]; i<p->occ_off[v+1]; i++){
        size_t ci=p->occ[i]; if(p->sat[ci]) continue;
        const Lit *cl=cnf_clause(p->cnf,ci); size_t n=cnf_clause_len(p->cnf,ci);
        if(!ensure_tcs(p)) return false;
        p->trail_csat[p->tcs]=ci; p->trail_csat_old[p->tcs]=p->sat[ci];
        p->trail_ns[p->tcs]=ci; p->trail_nsat_old[p->tcs]=p->nsat[ci]; p->trail_nunk_old[p->tcs]=p->nunk[ci]; p->tcs++;
        bool became_sat=false;
        int ns=0, nu=0;
        for(size_t k=0;k<n;k++){
            int8_t lv=p->val[cl[k].var];
            if(lit_true(lv,cl[k].positive)){ ns++; became_sat=true; }
            else if(lv<0) nu++;
        }
        p->nsat[ci]=ns; p->nunk[ci]=nu;
        if(became_sat){ p->sat[ci]=1; continue; }
        if(ns==0 && nu==0) return false;
    }
    /* definition propagation */
    if(v < p->nv){
        /* check big vars using this ordinary var */
        for(size_t bi=0; bi<p->nd; bi++){
            Def *d=&p->def[bi];
            if(d->a_var!=v && d->b_var!=v) continue;
            size_t B=p->nv+bi;
            int8_t va=p->val[d->a_var], vb=p->val[d->b_var], vB=p->val[B];
            int8_t la=(va<0)?-1:((va==1)==d->a_pos?1:0);
            int8_t lb=(vb<0)?-1:((vb==1)==d->b_pos?1:0);
            if(la==1||lb==1){ if(!assign(p,B,1)) return false; }
            else if(la==0&&lb==0){ if(!assign(p,B,0)) return false; }
            vB=p->val[B];
            if(vB==0){ if(la!=0 && !assign(p,d->a_var,d->a_pos?0:1)) return false;
                       if(lb!=0 && !assign(p,d->b_var,d->b_pos?0:1)) return false; }
            if(vB==1 && la==0 && lb<0){ if(!assign(p,d->b_var,d->b_pos?1:0)) return false; }
            if(vB==1 && lb==0 && la<0){ if(!assign(p,d->a_var,d->a_pos?1:0)) return false; }
        }
    } else {
        size_t bi=v-p->nv; Def *d=&p->def[bi];
        int8_t va=p->val[d->a_var], vb=p->val[d->b_var];
        int8_t la=(va<0)?-1:((va==1)==d->a_pos?1:0);
        int8_t lb=(vb<0)?-1:((vb==1)==d->b_pos?1:0);
        if(val==1){
            if(la==0 && lb==0) return false;
            if(la==0 && lb<0){ if(!assign(p,d->b_var,d->b_pos?1:0)) return false; }
            if(lb==0 && la<0){ if(!assign(p,d->a_var,d->a_pos?1:0)) return false; }
        } else {
            if(la==1||lb==1) return false;
            if(la<0){ if(!assign(p,d->a_var,d->a_pos?0:1)) return false; }
            if(lb<0){ if(!assign(p,d->b_var,d->b_pos?0:1)) return false; }
        }
    }
    /* unit propagation */
    for(size_t i=p->occ_off[v]; i<p->occ_off[v+1]; i++){
        size_t ci=p->occ[i]; if(p->sat[ci]) continue;
        if(p->nsat[ci]==0 && p->nunk[ci]==1){
            const Lit *cl=cnf_clause(p->cnf,ci); size_t n=cnf_clause_len(p->cnf,ci);
            for(size_t k=0;k<n;k++){
                if(p->val[cl[k].var]<0){ if(!assign(p,cl[k].var,cl[k].positive?1:0)) return false; break; }
            }
        } else if(p->nsat[ci]==0 && p->nunk[ci]==0) return false;
    }
    return true;
}

static void undo_to(P *p, size_t tv0, size_t tcs0){
    while(p->tcs>tcs0){ p->tcs--; size_t ci=p->trail_ns[p->tcs]; p->sat[ci]=p->trail_csat_old[p->tcs]; p->nsat[ci]=p->trail_nsat_old[p->tcs]; p->nunk[ci]=p->trail_nunk_old[p->tcs]; }
    while(p->tv>tv0){ p->tv--; size_t v=p->trail_var[p->tv]; p->val[v]=p->trail_old[p->tv]; }
}

static bool all_sat(P *p){ for(size_t i=0;i<p->nc;i++) if(!p->sat[i]) return false; return true; }

static bool solve(P *p){
    /* initial propagation: unit clauses */
    for(size_t ci=0;ci<p->nc;ci++){
        if(p->sat[ci]) continue;
        if(p->nsat[ci]==0 && p->nunk[ci]==0) return false;
        if(p->nsat[ci]==0 && p->nunk[ci]==1){
            const Lit *cl=cnf_clause(p->cnf,ci); size_t n=cnf_clause_len(p->cnf,ci);
            for(size_t k=0;k<n;k++) if(p->val[cl[k].var]<0){ if(!assign(p,cl[k].var,cl[k].positive?1:0)) return false; break; }
        }
    }
    size_t *ord=malloc(p->nv*sizeof*ord); if(!ord) return false;
    for(size_t i=0;i<p->nv;i++) ord[i]=i;
    /* order by occurrence count desc */
    for(size_t i=0;i<p->nv;i++){ size_t best=i; size_t bc=p->occ_off[ord[i]+1]-p->occ_off[ord[i]]; for(size_t j=i+1;j<p->nv;j++){ size_t c=p->occ_off[ord[j]+1]-p->occ_off[ord[j]]; if(c>bc){bc=c;best=j;} } size_t t=ord[i]; ord[i]=ord[best]; ord[best]=t; }

    typedef struct { size_t oi; int8_t tried; size_t tv,tcs; } D;
    D *st=malloc((p->nv+1)*sizeof*st); if(!st){ free(ord); return false; }
    size_t sp=0, oi=0;
    for(;;){
        while(oi<p->nv && p->val[ord[oi]]>=0) oi++;
        if(oi>=p->nv){
            /* set remaining big vars by def */
            bool ok=true;
            for(size_t bi=0;bi<p->nd && ok;bi++){ size_t B=p->nv+bi; if(p->val[B]>=0) continue; Def*d=&p->def[bi]; int8_t va=p->val[d->a_var],vb=p->val[d->b_var]; int8_t la=(va<0)?-1:((va==1)==d->a_pos?1:0); int8_t lb=(vb<0)?-1:((vb==1)==d->b_pos?1:0); int8_t want=(la==1||lb==1)?1:0; ok=assign(p,B,want); }
            if(ok && all_sat(p)){ free(ord); free(st); return true; }
            /* if not ok, backtrack */
            if(sp==0){ free(ord); free(st); return false; }
            sp--; oi=st[sp].oi; undo_to(p,st[sp].tv,st[sp].tcs);
            if(st[sp].tried==0){ st[sp].tried=1; size_t v=ord[oi]; size_t tv0=p->tv,tcs0=p->tcs; if(assign(p,v,1)){ st[sp].tv=tv0; st[sp].tcs=tcs0; sp++; oi++; continue; } undo_to(p,tv0,tcs0); }
            continue;
        }
        size_t v=ord[oi]; size_t tv0=p->tv,tcs0=p->tcs;
        if(assign(p,v,0)){ st[sp]=(D){oi,0,tv0,tcs0}; sp++; oi++; continue; }
        undo_to(p,tv0,tcs0);
        tv0=p->tv; tcs0=p->tcs;
        if(assign(p,v,1)){ st[sp]=(D){oi,1,tv0,tcs0}; sp++; oi++; continue; }
        undo_to(p,tv0,tcs0);
        while(sp>0){
            sp--; oi=st[sp].oi; undo_to(p,st[sp].tv,st[sp].tcs);
            if(st[sp].tried==0){ st[sp].tried=1; v=ord[oi]; tv0=p->tv; tcs0=p->tcs; if(assign(p,v,1)){ st[sp].tv=tv0; st[sp].tcs=tcs0; sp++; oi++; goto cont; } undo_to(p,tv0,tcs0); }
        }
        break;
        cont:;
    }
    free(ord); free(st); return false;
}

bool solver_init_phase(Solver *s, const SolverConfig *cfg){
    (void)cfg;
    const Cnf *cnf=solver_cnf(s); size_t nv=cnf->n_vars, nc=cnf->n_clauses;
    if(nv==0){ solver_set_assignment(s,NULL); return true; }

    /* pair counting (same as before, compact) */
    size_t cap=1024; uint64_t *keys=calloc(cap,8); uint32_t *cnt=calloc(cap,4),*k1v=calloc(cap,4),*k1s=calloc(cap,4),*k2v=calloc(cap,4),*k2s=calloc(cap,4); uint8_t *u=calloc(cap,1);
    if(!keys||!cnt||!k1v||!k1s||!k2v||!k2s||!u){ free(keys);free(cnt);free(k1v);free(k1s);free(k2v);free(k2s);free(u); return false; }
    size_t pn=0;
    for(size_t ci=0;ci<nc;ci++){
        const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci); if(n!=3) continue;
        for(int i=0;i<3;i++) for(int j=i+1;j<3;j++){
            uint32_t v1=cl[i].var,s1=cl[i].positive?1:0,v2=cl[j].var,s2=cl[j].positive?1:0;
            if(v2<v1||(v2==v1&&s2<s1)){uint32_t tv=v1,ts=s1;v1=v2;s1=s2;v2=tv;s2=ts;}
            uint64_t h=((uint64_t)v1*1315423911u)^((uint64_t)s1*2654435761u)^((uint64_t)v2*97u)^s2;
            size_t pos=(size_t)h&(cap-1);
            for(;;){ if(!u[pos]){ u[pos]=1; keys[pos]=h; k1v[pos]=v1;k1s[pos]=s1;k2v[pos]=v2;k2s[pos]=s2; cnt[pos]=1; pn++; break; }
                     if(k1v[pos]==v1&&k1s[pos]==s1&&k2v[pos]==v2&&k2s[pos]==s2){ cnt[pos]++; break; } pos=(pos+1)&(cap-1); }
            if(pn*2>cap){ size_t nc2c=cap*2; uint64_t *nk=calloc(nc2c,8); uint32_t *nn=calloc(nc2c,4),*a1=calloc(nc2c,4),*b1=calloc(nc2c,4),*a2=calloc(nc2c,4),*b2=calloc(nc2c,4); uint8_t *nu=calloc(nc2c,1);
                if(!nk||!nn||!a1||!b1||!a2||!b2||!nu){free(nk);free(nn);free(a1);free(b1);free(a2);free(b2);free(nu); goto fail;}
                for(size_t i2=0;i2<cap;i2++) if(u[i2]){ size_t p2=(size_t)keys[i2]&(nc2c-1); while(nu[p2]) p2=(p2+1)&(nc2c-1); nu[p2]=1; nk[p2]=keys[i2]; nn[p2]=cnt[i2]; a1[p2]=k1v[i2]; b1[p2]=k1s[i2]; a2[p2]=k2v[i2]; b2[p2]=k2s[i2]; }
                free(keys);free(cnt);free(u);free(k1v);free(k1s);free(k2v);free(k2s); keys=nk;cnt=nn;u=nu;k1v=a1;k1s=b1;k2v=a2;k2s=b2;cap=nc2c; }
        }
    }
    typedef struct { uint32_t v1,s1,v2,s2,cnt; } Pair;
    Pair *ps=malloc((pn?pn:1)*sizeof*ps); if(!ps) goto fail;
    size_t nps=0; for(size_t i=0;i<cap;i++) if(u[i]) ps[nps++]=(Pair){k1v[i],k1s[i],k2v[i],k2s[i],cnt[i]};
    for(size_t i=0;i<nps;i++) for(size_t j=i+1;j<nps;j++) if(ps[j].cnt>ps[i].cnt){ Pair t=ps[i]; ps[i]=ps[j]; ps[j]=t; }

    size_t *cl_big=malloc(nc*sizeof*cl_big); int *cl_rem=malloc(nc*sizeof*cl_rem);
    Def *defs=NULL; size_t dn=0,dcap=0;
    if(!cl_big||!cl_rem){ free(ps); goto fail; }
    for(size_t i=0;i<nc;i++){ cl_big[i]=SIZE_MAX; cl_rem[i]=-1; }
    for(size_t pi=0;pi<nps;pi++){
        Pair pp=ps[pi]; if(pp.cnt<2) continue;
        bool made=false;
        for(size_t ci=0;ci<nc;ci++){
            if(cl_big[ci]!=SIZE_MAX) continue;
            const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci); if(n!=3) continue;
            int i1=-1,i2=-1,i3=-1;
            for(int k=0;k<3;k++){
                if(cl[k].var==pp.v1 && (cl[k].positive?1:0)==(int)pp.s1) i1=k;
                else if(cl[k].var==pp.v2 && (cl[k].positive?1:0)==(int)pp.s2) i2=k;
            }
            if(i1<0||i2<0) continue;
            for(int k=0;k<3;k++) if(k!=i1&&k!=i2) i3=k;
            if(!made){ if(dn==dcap){ size_t ndc=dcap?dcap*2:8; Def *nd=realloc(defs,ndc*sizeof*nd); if(!nd){ free(ps); free(cl_big); free(cl_rem); free(defs); goto fail;} defs=nd; dcap=ndc; } defs[dn]=(Def){pp.v1,pp.v2,(uint8_t)pp.s1,(uint8_t)pp.s2}; made=true; dn++; }
            cl_big[ci]=dn-1; cl_rem[ci]=i3;
        }
    }
    free(ps); free(keys);free(cnt);free(u);free(k1v);free(k1s);free(k2v);free(k2s);

    /* build tmp CNF */
    size_t tnl=0; for(size_t ci=0;ci<nc;ci++) tnl += (cl_big[ci]!=SIZE_MAX)?2:cnf_clause_len(cnf,ci);
    Cnf tmp={0}; tmp.n_vars=nv+dn; tmp.n_clauses=nc;
    tmp.off=malloc((nc+1)*sizeof*tmp.off); tmp.lits=malloc((tnl?tnl:1)*sizeof*tmp.lits);
    if(!tmp.off||!tmp.lits){ cnf_free(&tmp); free(cl_big); free(cl_rem); free(defs); return false; }
    size_t li=0;
    for(size_t ci=0;ci<nc;ci++){
        tmp.off[ci]=li; const Lit *cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci);
        if(cl_big[ci]!=SIZE_MAX){ tmp.lits[li].var=(uint32_t)(nv+cl_big[ci]); tmp.lits[li].positive=true; li++; tmp.lits[li++]=cl[cl_rem[ci]]; }
        else for(size_t k=0;k<n;k++) tmp.lits[li++]=cl[k];
    }
    tmp.off[nc]=li;

    P p={0}; p.cnf=&tmp; p.nv=nv; p.nd=dn; p.nc=nc; p.def=defs;
    size_t total=nv+dn;
    p.val=malloc(total*sizeof*p.val); p.sat=calloc(nc?nc:1,1); p.nsat=malloc(nc*sizeof*p.nsat); p.nunk=malloc(nc*sizeof*p.nunk);
    p.occ_off=calloc((total+1),sizeof*p.occ_off);
    /* count occ */
    for(size_t ci=0;ci<nc;ci++){ const Lit*cl=cnf_clause(&tmp,ci); size_t n=cnf_clause_len(&tmp,ci); for(size_t k=0;k<n;k++) p.occ_off[cl[k].var+1]++; }
    for(size_t i=0;i<total;i++) p.occ_off[i+1]+=p.occ_off[i];
    p.occ=malloc((tmp.off[nc])*sizeof*p.occ); size_t *fill=calloc(total,sizeof*fill);
    if(!p.val||!p.sat||!p.nsat||!p.nunk||!p.occ_off||!p.occ||!fill){ free(p.val);free(p.sat);free(p.nsat);free(p.nunk);free(p.occ_off);free(p.occ);free(fill); cnf_free(&tmp); free(cl_big); free(cl_rem); free(defs); return false; }
    for(size_t ci=0;ci<nc;ci++){ const Lit*cl=cnf_clause(&tmp,ci); size_t n=cnf_clause_len(&tmp,ci); for(size_t k=0;k<n;k++){ size_t v=cl[k].var; p.occ[p.occ_off[v]+fill[v]++]=ci; } }
    free(fill);
    for(size_t i=0;i<total;i++) p.val[i]=-1;
    for(size_t ci=0;ci<nc;ci++){ p.nsat[ci]=0; p.nunk[ci]=(int)cnf_clause_len(&tmp,ci); p.sat[ci]=0; }
    p.tvcap=total+1024; p.tcscap=nc*4+1024;
    p.trail_var=malloc(p.tvcap*sizeof*p.trail_var); p.trail_old=malloc(p.tvcap*sizeof*p.trail_old);
    p.trail_csat=malloc(p.tcscap*sizeof*p.trail_csat); p.trail_csat_old=malloc(p.tcscap*sizeof*p.trail_csat_old);
    p.trail_ns=malloc(p.tcscap*sizeof*p.trail_ns); p.trail_nsat_old=malloc(p.tcscap*sizeof*p.trail_nsat_old); p.trail_nunk_old=malloc(p.tcscap*sizeof*p.trail_nunk_old);
    p.tv=p.tcs=0;
    if(!p.trail_var||!p.trail_old||!p.trail_csat||!p.trail_csat_old||!p.trail_ns||!p.trail_nsat_old||!p.trail_nunk_old){ goto cleanup; }

    bool sat=solve(&p);
    bool *out=malloc(nv?nv:1); if(!out) goto cleanup;
    for(size_t v=0;v<nv;v++) out[v]=p.val[v]>=0?(p.val[v]==1):false;
    if(sat){
        bool ok=true;
        for(size_t ci=0;ci<nc && ok;ci++){ const Lit*cl=cnf_clause(cnf,ci); size_t n=cnf_clause_len(cnf,ci); bool cs=false; for(size_t k=0;k<n;k++){ bool vv=out[cl[k].var]; if(cl[k].positive?vv:!vv){cs=true;break;} } if(!cs) ok=false; }
        if(!ok) sat=false;
    }
    solver_set_assignment(s,out);
    free(out);
    bool ret=true;
    free(p.val);free(p.sat);free(p.nsat);free(p.nunk);free(p.occ_off);free(p.occ);
    free(p.trail_var);free(p.trail_old);free(p.trail_csat);free(p.trail_csat_old);free(p.trail_ns);free(p.trail_nsat_old);free(p.trail_nunk_old);
    cnf_free(&tmp); free(cl_big); free(cl_rem); free(defs);
    return ret;
cleanup:
    free(p.val);free(p.sat);free(p.nsat);free(p.nunk);free(p.occ_off);free(p.occ);
    free(p.trail_var);free(p.trail_old);free(p.trail_csat);free(p.trail_csat_old);free(p.trail_ns);free(p.trail_nsat_old);free(p.trail_nunk_old);
    cnf_free(&tmp); free(cl_big); free(cl_rem); free(defs);
    return false;
fail:
    free(keys);free(cnt);free(u);free(k1v);free(k1s);free(k2v);free(k2s);
    return false;
}
