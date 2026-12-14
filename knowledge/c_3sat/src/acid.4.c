/* Acid.4: same as Acid.3 but branches the two most popular variables, giving
 * four main tables.  Each branch substitutes 1-SAT tails, runs the partial
 * dissolver, attacks with glowest.swcr, then extends the table with a
 * vote-driven "maybe" stack brute-forced from the deepest level back up.
 * Warmup runs in a thread started first; votes are shared with the main thread
 * through a function pointer (faav). */
#include "sat.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define A4_MAX_CLAUSE 4
/* shortcut: shallow maybe-table search; raise depth/budget for exhaustive runs. */
#define A4_MAX_DEPTH 6
#define A4_NODE_BUDGET 64

typedef struct { Lit l[A4_MAX_CLAUSE]; uint8_t n; bool alive; } Cl;
typedef struct { Cl *c; size_t n, cap; size_t nvars; } F;

typedef bool (*VoteFn)(void *, size_t);
typedef struct { void *ctx; VoteFn vote; } Faav;

typedef struct {
    pthread_mutex_t mu;
    const Cnf *cnf;
    const SolverConfig *cfg;
    size_t nv, rounds;
    size_t *vote1;
    bool *voted;
    bool done;
    Faav faav;
} Warm;

typedef struct {
    const Cnf *orig;
    const Cnf *mod;
    const SolverConfig *cfg;
    Warm *warm;
    const int8_t *base; /* branch main table: sound fixed values */
    bool *used;
    size_t *nodes;
    uint64_t seed;
    bool *solution;     /* full-size, set on success */
} Search;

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
    if (n > A4_MAX_CLAUSE) return true; /* partial mode: ignore oversized */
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
            if (rn > A4_MAX_CLAUSE) continue;
            Lit rl[A4_MAX_CLAUSE];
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

/* Partial dissolver: branch table + maybe picks + re-derived 2-SAT table, then
 * unit prop + resolution to fixpoint; reduced CNF in out. */
static bool partial_dissolve(const Cnf *orig, const Cnf *mod, const int8_t *base,
                             const size_t *vars, const int8_t *vals,
                             size_t depth, Cnf *out, int8_t *val, size_t *id,
                             bool *conflict) {
    *conflict = false;
    F f;
    if (!f_from_cnf(&f, mod)) return false;
    for (size_t v = 0; v < mod->n_vars; v++) val[v] = base ? base[v] : -1;
    for (size_t i = 0; i < depth; i++) val[vars[i]] = vals[i];
    /* Each maybe fix must also reduce the main table: re-derive forced
     * 2-SAT literals on the original CNF before dissolving. */
    int rc = solver_2sat_closure(orig, orig->n_vars, val);
    if (rc < 0) { f_free(&f); return false; }
    bool contra = rc == 0;
    if (!contra) apply_assigned(&f, val, &contra);
    if (!contra) unit_propagate(&f, val, &contra);
    if (!contra) {
        size_t on = 0;
        uint32_t *order = glowest_order(&f, &on);
        if (!order && mod->n_vars) { f_free(&f); return false; }
        for (size_t oi = 0; oi < on && !contra; oi++) {
            bool changed;
            do {
                changed = false;
                if (!eliminate_var(&f, order[oi], &changed, &contra)) { free(order); f_free(&f); return false; }
                if (contra) break;
                if (changed) {
                    unit_propagate(&f, val, &contra);
                    if (contra) break;
                    f_compact(&f);
                }
            } while (changed);
        }
        free(order);
    }
    if (contra) { *conflict = true; f_free(&f); return true; }

    size_t nn = 0, nc = 0, nl = 0;
    for (size_t v = 0; v < mod->n_vars; v++) id[v] = val[v] < 0 ? nn++ : SIZE_MAX;
    for (size_t i = 0; i < f.n; i++) if (f.c[i].alive) { nc++; nl += f.c[i].n; }
    out->n_vars = nn; out->n_clauses = nc;
    out->off = malloc((nc + 1) * sizeof *out->off);
    out->lits = malloc((nl ? nl : 1) * sizeof *out->lits);
    if (!out->off || !out->lits) { cnf_free(out); f_free(&f); return false; }
    size_t oi = 0, li = 0;
    for (size_t i = 0; i < f.n; i++) {
        const Cl *c = &f.c[i];
        if (!c->alive) continue;
        out->off[oi++] = li;
        for (uint8_t k = 0; k < c->n; k++) {
            out->lits[li].var = (uint32_t)id[c->l[k].var];
            out->lits[li].positive = c->l[k].positive;
            li++;
        }
    }
    out->off[oi] = li;
    f_free(&f);
    return true;
}

static bool warm_vote(void *ctx, size_t v) {
    Warm *w = ctx;
    bool r = false;
    pthread_mutex_lock(&w->mu);
    if (w->done && v < w->nv) r = w->voted[v];
    pthread_mutex_unlock(&w->mu);
    return r;
}

static void *acid4_warmup(void *arg) {
    Warm *w = arg;
    size_t nv = w->nv, rounds = w->rounds;
    const SolverConfig *cfg = w->cfg;
    size_t *cnt = w->vote1;
    bool *voted = w->voted;
    memset(cnt, 0, (nv ? nv : 1) * sizeof *cnt);
    for (size_t i = 0; i < rounds; i++) {
        SolverConfig bc = *cfg;
        bc.init = INIT_BADDYMOVE;
        bc.max_steps = 0;
        bc.restarts = 0;
        bc.initial = NULL;
        bc.seed = cfg->seed + 1009 * (i + 1);
        ResultSolver rs = solver_new(w->cnf, bc.seed);
        if (!rs.ok) return NULL;
        solver_init_majority(rs.val);
        solver_baddymove(rs.val, bc.terminator_rounds ? bc.terminator_rounds : 16,
                         bc.terminator_order, bc.baddymove_allow);
        const bool *a = solver_assignment(rs.val);
        for (size_t v = 0; v < nv; v++) if (a[v]) cnt[v]++;
        solver_free(rs.val);
    }
    for (size_t v = 0; v < nv; v++) voted[v] = cnt[v] * 2 >= rounds;
    pthread_mutex_lock(&w->mu);
    w->done = true;
    pthread_mutex_unlock(&w->mu);
    return NULL;
}

/* Build the branch's modified CNF: every clause falsified by one of the two
 * pivot literals whose tail is 1-SAT under the branch table gets that single
 * literal replaced by T1, the most common such unit tail. */
static bool a4_modify(const Cnf *cnf, size_t x0, size_t x1, const int8_t *tval,
                      Cnf *out, Lit *base) {
    size_t nc = cnf->n_clauses;
    bool *repl = calloc(nc ? nc : 1, 1);
    Lit *rtail = calloc(nc ? nc : 1, sizeof *rtail);
    if (!repl || !rtail) { free(repl); free(rtail); return false; }

    base->var = UINT32_MAX;
    base->positive = true;
    for (size_t ci = 0; ci < nc; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        bool pivot = false;
        for (size_t k = 0; k < n; k++)
            if ((cl[k].var == x0 || cl[k].var == x1) &&
                tval[cl[k].var] >= 0 && (bool)tval[cl[k].var] != cl[k].positive) { pivot = true; break; }
        if (!pivot) continue;
        int un = 0;
        Lit last = {0};
        bool sat = false;
        for (size_t k = 0; k < n; k++) {
            int8_t v = tval[cl[k].var];
            if (v >= 0) { if ((bool)v == cl[k].positive) { sat = true; break; } }
            else { un++; last = cl[k]; }
        }
        if (sat || un != 1) continue; /* tails must be 1-SAT */
        repl[ci] = true;
        rtail[ci] = last;
    }

    size_t best_cnt = 0;
    for (size_t ci = 0; ci < nc; ci++) {
        if (!repl[ci]) continue;
        size_t cnt = 0;
        for (size_t cj = 0; cj < nc; cj++)
            if (repl[cj] && rtail[cj].var == rtail[ci].var && rtail[cj].positive == rtail[ci].positive) cnt++;
        if (cnt > best_cnt) { best_cnt = cnt; *base = rtail[ci]; }
    }

    size_t nl = 0;
    for (size_t ci = 0; ci < nc; ci++) nl += cnf_clause_len(cnf, ci);
    out->n_vars = cnf->n_vars; out->n_clauses = nc;
    out->off = malloc((nc + 1) * sizeof *out->off);
    out->lits = malloc((nl ? nl : 1) * sizeof *out->lits);
    if (!out->off || !out->lits) { free(repl); free(rtail); cnf_free(out); return false; }
    size_t oi = 0, li = 0;
    for (size_t ci = 0; ci < nc; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        out->off[oi++] = li;
        for (size_t k = 0; k < n; k++) {
            Lit l = cl[k];
            if (repl[ci] && l.var == rtail[ci].var && l.positive == rtail[ci].positive) l = *base;
            out->lits[li++] = l;
        }
    }
    out->off[oi] = li;
    free(repl); free(rtail);
    return true;
}

static bool a4_attack(Search *a, const Cnf *red, const int8_t *val, const size_t *id) {
    ResultSolver rs = solver_new(red, a->seed);
    if (!rs.ok) return false;
    SolverConfig sc = *a->cfg;
    sc.init = INIT_GLOWEST_SWCR;
    sc.initial = NULL;
    sc.path_rider = 0;
    sc.max_steps = a->cfg->max_steps ? a->cfg->max_steps : 100000;
    sc.restarts = 0;
    sc.on_progress = NULL;
    sc.progress_ctx = NULL;
    sc.progress_every = 0;
    bool ok = solver_init_glowest_swcr(rs.val, &sc);
    bool *full = NULL;
    if (ok) {
        const bool *ra = solver_assignment(rs.val);
        full = malloc(a->orig->n_vars ? a->orig->n_vars : 1);
        if (full) {
            for (size_t v = 0; v < a->orig->n_vars; v++) {
                if (val[v] >= 0) full[v] = val[v] > 0;
                else full[v] = id[v] != SIZE_MAX ? ra[id[v]] : false;
            }
            if (verify(a->orig, full, a->orig->n_vars)) {
                a->solution = full;
                full = NULL;
                ok = true;
            } else ok = false;
        } else ok = false;
    }
    free(full);
    solver_free(rs.val);
    return a->solution != NULL;
}

/* "maybe" DFS: each level fixes one high-ranked vote variable, tries the
 * voted value first and its flip second; deeper levels are recalculated from
 * scratch, and backjump is just the return from this function. */
static bool a4_search(Search *a, size_t *vars, int8_t *vals, size_t depth) {
    if (++*a->nodes > A4_NODE_BUDGET) return false;
    size_t nv = a->mod->n_vars;
    int8_t *val = malloc((nv ? nv : 1) * sizeof *val);
    size_t *id = malloc((nv ? nv : 1) * sizeof *id);
    Cnf red = {0};
    if (!val || !id) { free(val); free(id); return false; }
    bool conflict = false;
    if (!partial_dissolve(a->orig, a->mod, a->base, vars, vals, depth, &red, val, id, &conflict)) {
        cnf_free(&red); free(val); free(id); return false;
    }
    for (size_t i = 0; i < depth && !conflict; i++) if (val[vars[i]] != vals[i]) conflict = true;
    if (!conflict && red.n_clauses == 0) {
        bool *full = malloc(a->orig->n_vars ? a->orig->n_vars : 1);
        if (full) {
            for (size_t v = 0; v < a->orig->n_vars; v++) full[v] = val[v] >= 0 ? val[v] > 0 : false;
            if (verify(a->orig, full, a->orig->n_vars)) { a->solution = full; conflict = true; }
            else free(full);
        }
    }
    if (!conflict && red.n_clauses && a4_attack(a, &red, val, id)) conflict = true;
    cnf_free(&red); free(val); free(id);
    if (a->solution) return true;
    if (conflict || depth >= A4_MAX_DEPTH) return false;

    size_t pick = SIZE_MAX, rank = 0;
    for (size_t v = 0; v < nv; v++) {
        if (a->used[v]) continue;
        if (a->base && a->base[v] >= 0) continue;
        bool found = false;
        for (size_t i = 0; i < depth; i++) if (vars[i] == v) { found = true; break; }
        if (found) continue;
        size_t r = 0; /* highest-ranked voted value: stronger majority first */
        pthread_mutex_lock(&a->warm->mu);
        size_t y = a->warm->vote1[v], m = a->warm->rounds;
        r = y > m - y ? y : m - y;
        pthread_mutex_unlock(&a->warm->mu);
        if (pick == SIZE_MAX || r > rank) { pick = v; rank = r; }
    }
    if (pick == SIZE_MAX) return false;
    a->used[pick] = true;
    bool first = a->warm->faav.vote(a->warm->faav.ctx, pick);
    for (int f = 0; f < 2; f++) {
        vars[depth] = pick;
        vals[depth] = (f == 0) == first ? 1 : 0;
        if (a4_search(a, vars, vals, depth + 1)) { a->used[pick] = false; return true; }
    }
    a->used[pick] = false;
    return false;
}

bool solver_init_acid4(Solver *s, const SolverConfig *cfg) {
    SolverConfig def = cfg ? *cfg : solver_config_default();
    cfg = &def;
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return true; }

    Warm w;
    memset(&w, 0, sizeof w);
    pthread_mutex_init(&w.mu, NULL);
    w.cnf = cnf;
    w.cfg = cfg;
    w.nv = nv;
    w.rounds = cfg->casino_warmup ? cfg->casino_warmup : 8;
    if (w.rounds == 0) w.rounds = 1;
    w.vote1 = calloc(nv, sizeof *w.vote1);
    w.voted = calloc(nv, 1);
    w.faav.ctx = &w;
    w.faav.vote = warm_vote;
    if (!w.vote1 || !w.voted) { free(w.vote1); free(w.voted); pthread_mutex_destroy(&w.mu); return false; }
    pthread_t wt;
    bool thread = pthread_create(&wt, NULL, acid4_warmup, &w) == 0;
    if (!thread) acid4_warmup(&w);

    /* two most popular variables, while warmup is running */
    size_t *occ = calloc(nv, sizeof *occ);
    if (!occ) { if (thread) pthread_join(wt, NULL); free(w.vote1); free(w.voted); pthread_mutex_destroy(&w.mu); return false; }
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        for (size_t k = 0; k < n; k++) occ[cl[k].var]++;
    }
    size_t x0 = 0;
    for (size_t v = 1; v < nv; v++) if (occ[v] > occ[x0]) x0 = v;
    size_t x1 = SIZE_MAX;
    for (size_t v = 0; v < nv; v++)
        if (v != x0 && (x1 == SIZE_MAX || occ[v] > occ[x1])) x1 = v;
    if (x1 == SIZE_MAX) x1 = x0;
    free(occ);

    bool *used = calloc(nv, 1);
    size_t *vars = malloc(A4_MAX_DEPTH * sizeof *vars);
    int8_t *vals = malloc(A4_MAX_DEPTH * sizeof *vals);
    if (!used || !vars || !vals) {
        if (thread) pthread_join(wt, NULL);
        free(used); free(vars); free(vals); free(w.vote1); free(w.voted); pthread_mutex_destroy(&w.mu);
        return false;
    }
    if (thread) pthread_join(wt, NULL);

    Search a = {0};
    a.orig = cnf;
    a.cfg = cfg;
    a.warm = &w;
    a.used = used;
    a.seed = cfg->seed + 7717;
    int8_t *tval = malloc((nv ? nv : 1) * sizeof *tval);
    int8_t *fb = malloc((nv ? nv : 1) * sizeof *fb);
    bool oom = !tval || !fb;
    if (fb) memset(fb, -1, nv * sizeof *fb);
    for (int b = 0; b < 4 && !a.solution && !oom; b++) {
        bool xv0 = (b & 1) ? false : true;
        bool xv1 = (b & 2) ? false : true;
        int r = solver_acid2_reduce2(cnf, nv, x0, xv0, x1, xv1, tval);
        if (r < 0) { oom = true; break; }
        if (r == 0) continue; /* branch dead in the 2-SAT table */
        Cnf mod = {0};
        Lit base = {0};
        if (!a4_modify(cnf, x0, x1, tval, &mod, &base)) {
            cnf_free(&mod); oom = true; break;
        }
        memcpy(fb, tval, nv * sizeof *fb);
        a.mod = &mod;
        a.base = tval;
        size_t nodes = 0;
        a.nodes = &nodes;
        memset(used, 0, nv);
        a4_search(&a, vars, vals, 0);
        cnf_free(&mod);
    }
    free(tval);

    if (oom) {
        free(fb); free(a.solution);
        free(used); free(vars); free(vals);
        free(w.vote1); free(w.voted); pthread_mutex_destroy(&w.mu);
        return false;
    }
    if (a.solution) {
        solver_set_assignment(s, a.solution);
    } else {
        bool *out = malloc(nv);
        if (!out) { free(fb); free(used); free(vars); free(vals); free(w.vote1); free(w.voted); pthread_mutex_destroy(&w.mu); return false; }
        for (size_t v = 0; v < nv; v++)
            out[v] = fb[v] >= 0 ? fb[v] > 0 : (w.done && w.voted[v]);
        solver_set_assignment(s, out);
        free(out);
    }
    free(fb);
    free(a.solution);
    free(used); free(vars); free(vals);
    free(w.vote1); free(w.voted);
    pthread_mutex_destroy(&w.mu);
    return true;
}
