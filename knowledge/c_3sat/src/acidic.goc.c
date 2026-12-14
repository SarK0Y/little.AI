/* Acidic GOC (acidic.goc.c) — goc.3 + acid.3's dissolver.
 *
 * goc.3 (notes/goc.3.md) tests every first-round chain, each continued by plain GOC
 * rounds.  Here every variant (m guessed top variables) goes through
 *     2-SAT closure -> dissolve (unit propagation + resolution (x v A)(-x v A) => A,
 *     both parents killed: equivalence-preserving, as in acid.3's partial_dissolve)
 *     -> closure again, to a fixpoint.
 * Dissolving finds conflicts and forced literals the 2-SAT closure alone cannot see, so
 * wrong variants die earlier and surviving chains are longer.  acid.3's "maybe" stack
 * (fix a variable, try value and flip, re-derive, dissolve) is exactly what the 2^m
 * enumeration of the top-m variables already does at every round.
 *
 * AG_REDUCED_ORDER=1 (off by default; measured worse): the next round's top-m variables are ranked by
 * occurrences in the REDUCED formula instead of the original one.
 */
#include "sat.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef AG_REDUCED_ORDER
#define AG_REDUCED_ORDER 0
#endif
#define AG_MAX_CLAUSE 4

typedef struct { Lit l[AG_MAX_CLAUSE]; uint8_t n; bool alive; } Cl;
typedef struct { Cl *c; size_t n, cap; size_t nvars; } F;

static void cl_kill(Cl *c) { c->alive = false; c->n = 0; }

static int lit_cmp(const void *a, const void *b) {
    const Lit *x = a, *y = b;
    if (x->var != y->var) return x->var < y->var ? -1 : 1;
    return (x->positive == y->positive) ? 0 : (x->positive ? 1 : -1);
}

static bool cl_taut(const Cl *c) {
    for (uint8_t i = 0; i < c->n; i++)
        for (uint8_t j = i + 1; j < c->n; j++)
            if (c->l[i].var == c->l[j].var && c->l[i].positive != c->l[j].positive) return true;
    return false;
}

static void cl_norm(Cl *c) {
    qsort(c->l, c->n, sizeof *c->l, lit_cmp);
    uint8_t w = 0;
    for (uint8_t i = 0; i < c->n; i++) {
        if (w && c->l[w - 1].var == c->l[i].var && c->l[w - 1].positive == c->l[i].positive) continue;
        c->l[w++] = c->l[i];
    }
    c->n = w;
}

static bool cl_eq(const Cl *a, const Cl *b) {
    if (a->n != b->n) return false;
    for (uint8_t i = 0; i < a->n; i++)
        if (a->l[i].var != b->l[i].var || a->l[i].positive != b->l[i].positive) return false;
    return true;
}

static bool f_push(F *f, const Lit *l, size_t n) {
    if (n > AG_MAX_CLAUSE) return true; /* partial mode: ignore oversized */
    if (f->n == f->cap) {
        size_t nc = f->cap ? f->cap * 2 : 64;
        Cl *nn = realloc(f->c, nc * sizeof *nn);
        if (!nn) return false;
        f->c = nn; f->cap = nc;
    }
    Cl *c = &f->c[f->n];
    memset(c, 0, sizeof *c);
    memcpy(c->l, l, n * sizeof *c->l);
    c->n = (uint8_t)n; c->alive = true;
    cl_norm(c);
    if (cl_taut(c)) { cl_kill(c); return true; }
    for (size_t i = 0; i < f->n; i++)
        if (f->c[i].alive && cl_eq(&f->c[i], c)) { cl_kill(c); return true; }
    f->n++;
    return true;
}

static bool f_from_cnf(F *f, const Cnf *cnf) {
    f->c = NULL; f->n = 0; f->cap = 0; f->nvars = cnf->n_vars;
    for (size_t i = 0; i < cnf->n_clauses; i++) {
        const Lit *cl = cnf_clause(cnf, i);
        if (!f_push(f, cl, cnf_clause_len(cnf, i))) return false;
    }
    return true;
}

static void f_free(F *f) { free(f->c); f->c = NULL; f->n = f->cap = 0; }
static void f_compact(F *f) {
    size_t w = 0;
    for (size_t i = 0; i < f->n; i++) if (f->c[i].alive) { if (w != i) f->c[w] = f->c[i]; w++; }
    f->n = w;
}

static void unit_propagate(F *f, int8_t *val, bool *contradiction) {
    bool changed = true;
    *contradiction = false;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < f->n; i++) {
            Cl *c = &f->c[i];
            if (!c->alive) continue;
            if (c->n == 0) { *contradiction = true; return; }
            if (c->n != 1) continue;
            uint32_t v = c->l[0].var;
            int8_t want = c->l[0].positive ? 1 : 0;
            if (val[v] >= 0) {
                if (val[v] != want) { *contradiction = true; return; }
                cl_kill(c); changed = true; continue;
            }
            val[v] = want; cl_kill(c); changed = true;
            for (size_t j = 0; j < f->n; j++) {
                Cl *d = &f->c[j];
                if (!d->alive) continue;
                bool sat = false;
                uint8_t w = 0;
                for (uint8_t k = 0; k < d->n; k++) {
                    Lit lk = d->l[k];
                    if (lk.var == v) {
                        if ((lk.positive ? 1 : 0) == want) { sat = true; break; }
                        continue;
                    }
                    d->l[w++] = lk;
                }
                if (sat) { cl_kill(d); continue; }
                if (w != d->n) {
                    d->n = w;
                    if (d->n == 0) { *contradiction = true; return; }
                }
            }
        }
    }
}

static void apply_assigned(F *f, const int8_t *val, bool *contradiction) {
    *contradiction = false;
    for (size_t i = 0; i < f->n; i++) {
        Cl *c = &f->c[i];
        if (!c->alive) continue;
        bool sat = false;
        uint8_t w = 0;
        for (uint8_t k = 0; k < c->n; k++) {
            Lit lk = c->l[k];
            if (lk.var < f->nvars && val[lk.var] >= 0) {
                if ((lk.positive ? 1 : 0) == val[lk.var]) { sat = true; break; }
                continue;
            }
            c->l[w++] = lk;
        }
        if (sat) { cl_kill(c); continue; }
        c->n = w;
        if (c->n == 0) { *contradiction = true; return; }
    }
}

/* Resolve one opposite-polarity pair on v, killing both parents. */
static bool eliminate_var(F *f, uint32_t v, bool *changed, bool *contradiction) {
    *changed = false; *contradiction = false;
    for (size_t i = 0; i < f->n; i++) {
        Cl *a = &f->c[i];
        if (!a->alive) continue;
        int ai = -1;
        for (uint8_t k = 0; k < a->n; k++) if (a->l[k].var == v) { ai = (int)k; break; }
        if (ai < 0) continue;
        bool apos = a->l[ai].positive;
        for (size_t j = i + 1; j < f->n; j++) {
            Cl *b = &f->c[j];
            if (!b->alive) continue;
            int bi = -1;
            for (uint8_t k = 0; k < b->n; k++) if (b->l[k].var == v) { bi = (int)k; break; }
            if (bi < 0 || b->l[bi].positive == apos || a->n != b->n) continue;
            bool ok = true;
            for (uint8_t k = 0; k < a->n; k++) {
                if ((int)k == ai) continue;
                Lit la = a->l[k];
                bool found = false;
                for (uint8_t m = 0; m < b->n; m++)
                    if ((int)m != bi && b->l[m].var == la.var && b->l[m].positive == la.positive) { found = true; break; }
                if (!found) { ok = false; break; }
            }
            if (!ok) continue;
            uint8_t rn = a->n - 1;
            if (rn > AG_MAX_CLAUSE) continue;
            Lit rl[AG_MAX_CLAUSE];
            uint8_t wn = 0;
            for (uint8_t k = 0; k < a->n; k++) if ((int)k != ai) rl[wn++] = a->l[k];
            Cl rc;
            memset(&rc, 0, sizeof rc);
            memcpy(rc.l, rl, wn * sizeof *rl);
            rc.n = wn; rc.alive = true;
            cl_norm(&rc);
            if (cl_taut(&rc)) continue;
            bool exists = false;
            for (size_t x = 0; x < f->n && !exists; x++)
                if (f->c[x].alive && cl_eq(&f->c[x], &rc)) exists = true;
            if (!exists) {
                if (f->n == f->cap) {
                    size_t nc = f->cap ? f->cap * 2 : 64;
                    Cl *nn = realloc(f->c, nc * sizeof *nn);
                    if (!nn) return false;
                    f->c = nn; f->cap = nc;
                }
                f->c[f->n++] = rc;
            }
            cl_kill(a); cl_kill(b);
            *changed = true;
            return true;
        }
    }
    return true;
}

static uint32_t *glowest_order(const F *f, size_t *out_n) {
    size_t n = f->nvars;
    size_t *cnt = calloc(n ? n : 1, sizeof *cnt);
    uint32_t *order = malloc((n ? n : 1) * sizeof *order);
    if (!cnt || !order) { free(cnt); free(order); *out_n = 0; return NULL; }
    for (size_t i = 0; i < f->n; i++) {
        const Cl *c = &f->c[i];
        if (!c->alive) continue;
        for (uint8_t k = 0; k < c->n; k++) if (c->l[k].var < n) cnt[c->l[k].var]++;
    }
    for (size_t i = 0; i < n; i++) order[i] = (uint32_t)i;
    for (size_t i = 0; i < n; i++) {
        size_t best = i;
        for (size_t j = i + 1; j < n; j++) if (cnt[order[j]] > cnt[order[best]]) best = j;
        if (best != i) { uint32_t t = order[i]; order[i] = order[best]; order[best] = t; }
    }
    free(cnt); *out_n = n;
    return order;
}


typedef struct { size_t v; size_t occ; } AgVar;
typedef struct { size_t combo; size_t det; } AgCand;

static int ag_var_cmp(const void *a, const void *b) {
    const AgVar *x = a, *y = b;
    if (x->occ != y->occ) return x->occ < y->occ ? 1 : -1;
    return x->v < y->v ? -1 : x->v > y->v;
}
static int ag_cand_cmp(const void *a, const void *b) {   /* longest first, then combo id */
    const AgCand *x = a, *y = b;
    if (x->det != y->det) return x->det < y->det ? 1 : -1;
    return x->combo < y->combo ? -1 : x->combo > y->combo;
}

static bool ag_all_sat(const Cnf *cnf, const int8_t *val) {
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        bool sat = false;
        for (size_t k = 0; k < n; k++)
            if (val[cl[k].var] >= 0 && (bool)val[cl[k].var] == cl[k].positive) { sat = true; break; }
        if (!sat) return false;
    }
    return true;
}

static size_t ag_known(const int8_t *val, size_t nv) {
    size_t k = 0;
    for (size_t v = 0; v < nv; v++) k += val[v] >= 0;
    return k;
}

/* Reduce f under val: apply assigned, unit propagation, resolution elimination in
 * glowest order (the body of acid.3's partial_dissolve).  false = out of memory. */
static bool ag_reduce(F *f, int8_t *val, bool *contra) {
    apply_assigned(f, val, contra);
    if (!*contra) unit_propagate(f, val, contra);
    if (*contra) return true;
    size_t on = 0;
    uint32_t *order = glowest_order(f, &on);
    if (!order && f->nvars) return false;
    for (size_t oi = 0; oi < on && !*contra; oi++) {
        bool changed;
        do {
            changed = false;
            if (!eliminate_var(f, order[oi], &changed, contra)) { free(order); return false; }
            if (*contra) break;
            if (changed) {
                unit_propagate(f, val, contra);
                if (*contra) break;
                f_compact(f);
            }
        } while (changed);
    }
    free(order);
    return true;
}

/* closure + dissolve fixpoint on val.  1 = alive, 0 = dead, -1 = error.
 * *complete: the reduced formula is empty (every clause satisfied given val). */
static int ag_strengthen(const Cnf *cnf, size_t nv, int8_t *val, bool *complete) {
    *complete = false;
    int r = solver_2sat_closure(cnf, nv, val);
    if (r < 0) return -1;
    if (r == 0) return 0;
    for (int it = 0; it < 4; it++) {
        size_t k0 = ag_known(val, nv);
        F f;
        if (!f_from_cnf(&f, cnf)) return -1;
        bool contra = false;
        if (!ag_reduce(&f, val, &contra)) { f_free(&f); return -1; }
        size_t alive = 0;
        for (size_t i = 0; i < f.n; i++) alive += f.c[i].alive;
        f_free(&f);
        if (contra) return 0;
        *complete = alive == 0;
        if (*complete) break;
        if (ag_known(val, nv) == k0) break;
        r = solver_2sat_closure(cnf, nv, val);
        if (r < 0) return -1;
        if (r == 0) return 0;
    }
    return 1;
}

/* Unknown variables, most popular first.  Popularity counted on the reduced formula. */
static size_t ag_order(const Cnf *cnf, size_t nv, const int8_t *known, AgVar *vars,
                       size_t *order, int8_t *scratch) {
    for (size_t v = 0; v < nv; v++) { vars[v].v = v; vars[v].occ = 0; }
    bool done = false;
#if AG_REDUCED_ORDER
    memcpy(scratch, known, nv);
    F f;
    if (f_from_cnf(&f, cnf)) {
        bool contra = false;
        if (ag_reduce(&f, scratch, &contra) && !contra) {
            for (size_t i = 0; i < f.n; i++) {
                const Cl *c = &f.c[i];
                if (!c->alive) continue;
                for (uint8_t k = 0; k < c->n; k++) vars[c->l[k].var].occ++;
            }
            done = true;
        }
        f_free(&f);
    }
#endif
    if (!done) {
        for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
            const Lit *cl = cnf_clause(cnf, ci);
            size_t n = cnf_clause_len(cnf, ci);
            for (size_t k = 0; k < n; k++) vars[cl[k].var].occ++;
        }
    }
    qsort(vars, nv, sizeof *vars, ag_var_cmp);
    size_t nu = 0;
    for (size_t i = 0; i < nv; i++)
        if (known[vars[i].v] < 0) order[nu++] = vars[i].v;
    return nu;
}

typedef struct {
    const Cnf *cnf; size_t nv, m;
    AgVar *vars; size_t *order;
    int8_t *val, *best, *tmp;
} AgCtx;

/* Evaluate one variant.  1 alive (val = strengthened chain, *det its length), 0 dead,
 * -1 error.  *sat set when val (filled) is a model. */
static int ag_eval(AgCtx *x, const int8_t *known, const size_t *order, size_t take,
                   size_t combo, size_t *det, bool *sat) {
    memcpy(x->val, known, x->nv);
    for (size_t i = 0; i < take; i++) x->val[order[i]] = (int8_t)((combo >> i) & 1u);
    bool complete;
    int r = ag_strengthen(x->cnf, x->nv, x->val, &complete);
    if (r <= 0) return r;
    *sat = false;
    if (ag_all_sat(x->cnf, x->val)) { *sat = true; }
    else if (complete) {
        memcpy(x->tmp, x->val, x->nv);
        for (size_t v = 0; v < x->nv; v++) if (x->tmp[v] < 0) x->tmp[v] = 0;
        if (ag_all_sat(x->cnf, x->tmp)) { memcpy(x->val, x->tmp, x->nv); *sat = true; }
    }
    *det = ag_known(x->val, x->nv);
    return 1;
}

/* Plain acidic rounds from `known` (in place). 1 = SAT, 0 = stuck, -1 = error. */
static int ag_plain(AgCtx *x, int8_t *known) {
    for (;;) {
        size_t nu = ag_order(x->cnf, x->nv, known, x->vars, x->order, x->tmp);
        if (nu == 0) return ag_all_sat(x->cnf, known) ? 1 : 0;
        size_t take = nu < x->m ? nu : x->m, ncombo = (size_t)1 << take, best_chain = 0;
        for (size_t combo = 0; combo < ncombo; combo++) {
            size_t det = 0; bool sat = false;
            int r = ag_eval(x, known, x->order, take, combo, &det, &sat);
            if (r < 0) return -1;
            if (r == 0) continue;
            if (sat) { memcpy(known, x->val, x->nv); return 1; }
            if (det > best_chain) { best_chain = det; memcpy(x->best, x->val, x->nv); }
        }
        if (best_chain == 0) return 0;
        memcpy(known, x->best, x->nv);
    }
}

bool solver_init_acidic_goc(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return true; }

    size_t m = cfg && cfg->goc_m ? cfg->goc_m : 4;
    if (m > 16) m = 16;

    AgCtx x = {0};
    x.cnf = cnf; x.nv = nv; x.m = m;
    x.vars = malloc(nv * sizeof *x.vars);
    x.order = malloc(nv * sizeof *x.order);
    x.val = malloc(nv); x.best = malloc(nv); x.tmp = malloc(nv);
    size_t *order1 = malloc(nv * sizeof *order1);
    int8_t *known = malloc(nv), *first = malloc(nv), *fb = malloc(nv);
    bool *as = malloc(nv);
    AgCand *cands = malloc(((size_t)1 << m) * sizeof *cands);
    bool ok = x.vars && x.order && x.val && x.best && x.tmp && order1 && known && first && fb && as && cands;
    bool sat = false;

    if (ok) {
        memset(known, -1, nv);
        memcpy(first, known, nv);
        memcpy(fb, known, nv);                        /* nothing extended: all unknown */
        size_t nu = ag_order(cnf, nv, known, x.vars, x.order, x.tmp);
        memcpy(order1, x.order, nu * sizeof *order1);
        size_t take = nu < m ? nu : m, ncombo = (size_t)1 << take, nc = 0;

        for (size_t combo = 0; combo < ncombo && ok && !sat; combo++) {
            size_t det = 0; bool vs = false;
            int r = ag_eval(&x, known, order1, take, combo, &det, &vs);
            if (r < 0) { ok = false; break; }
            if (r == 0) continue;
            if (vs) { memcpy(known, x.val, nv); sat = true; break; }
            cands[nc].combo = combo; cands[nc].det = det; nc++;
        }

        if (ok && !sat) {
            qsort(cands, nc, sizeof *cands, ag_cand_cmp);
            for (size_t c = 0; c < nc && ok && !sat; c++) {
                size_t det = 0; bool vs = false;
                int r = ag_eval(&x, first /* all -1 */, order1, take, cands[c].combo, &det, &vs);
                if (r <= 0) { ok = false; break; }
                memcpy(known, x.val, nv);
                r = ag_plain(&x, known);
                if (r < 0) { ok = false; break; }
                if (r == 1) { sat = true; break; }
                if (c == 0) memcpy(fb, known, nv);   /* == plain acidic GOC's final state */
            }
            if (ok && !sat) memcpy(known, fb, nv);       /* degrade to plain acidic GOC output */
        }
    }
    if (ok) {
        for (size_t v = 0; v < nv; v++) as[v] = known[v] == 1;
        solver_set_assignment(s, as);
    }
    free(x.vars); free(x.order); free(x.val); free(x.best); free(x.tmp);
    free(order1); free(known); free(first); free(fb); free(as); free(cands);
    return ok;
}
