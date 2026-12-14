/* Acid.2: branch the most popular variable, reduce each branch to a 2-SAT
 * subsystem plus units, then attack whatever is left with glowest in one
 * thread per branch; the branch that reaches SAT wins.  Votes never fix a
 * variable: they only order the fallback and seed unanimous literals in the
 * glowest start. */
#include "sat.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Forced-literal extraction is O(nv^2) here; skip it on big CNFs (still sound,
 * just less reduction). */
#define ACID2_MAX_2SAT_VARS 512
#define ACID2_DEFAULT_STEPS 100000

typedef struct {
    Cnf red;
    size_t *id;      /* original var -> residual var, SIZE_MAX when forced */
    int8_t *val;     /* original var: -1 unset, 0/1 fixed */
    bool dead;       /* branch contradicted by units / 2-SAT */
    bool sat;        /* residual empty: every clause already satisfied */
} Branch;

typedef struct {
    const Cnf *red;
    const bool *seed;        /* residual-size vote values */
    const uint8_t *seed_fix; /* residual-size: 1 = unanimous vote */
    uint64_t rng_seed;
    const SolverConfig *cfg;
    bool sat;
    bool *assignment;        /* owned when set, residual-size */
    size_t best;
} Attack;

static bool acid2_reaches(const size_t *off, const uint32_t *adj, size_t n,
                          size_t src, size_t dst, uint8_t *seen, size_t *q) {
    if (src == dst) return true;
    memset(seen, 0, n);
    size_t head = 0, tail = 0;
    seen[src] = 1; q[tail++] = (size_t)src;
    while (head < tail) {
        size_t u = q[head++];
        for (size_t k = off[u]; k < off[u + 1]; k++) {
            size_t w = adj[k];
            if (w == dst) return true;
            if (!seen[w]) { seen[w] = 1; q[tail++] = w; }
        }
    }
    return false;
}

/* 1 ok, 0 contradiction, -1 OOM. */
static int unit_propagate(const Cnf *cnf, int8_t *val) {
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
            const Lit *cl = cnf_clause(cnf, ci);
            size_t n = cnf_clause_len(cnf, ci), un = 0;
            Lit last = {0};
            bool sat = false;
            for (size_t k = 0; k < n; k++) {
                int8_t v = val[cl[k].var];
                if (v >= 0) {
                    if ((bool)v == cl[k].positive) { sat = true; break; }
                } else { un++; last = cl[k]; }
            }
            if (sat) continue;
            if (un == 0) return 0;
            if (un == 1) {
                int8_t want = last.positive ? 1 : 0;
                if (val[last.var] >= 0 && val[last.var] != want) return 0;
                if (val[last.var] < 0) { val[last.var] = want; changed = true; }
            }
        }
    }
    return 1;
}

/* Force the literals implied by the current binary subsystem. 1 ok, 0
 * contradiction, -1 OOM. Only unset variables are written. */
static int forced_2sat(const Cnf *cnf, int8_t *val, size_t nv) {
    if (nv == 0) return 1;
    if (nv > ACID2_MAX_2SAT_VARS) return 1; /* shortcut: skip, still sound */
    size_t n = 2 * nv, ne = 0;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t len = cnf_clause_len(cnf, ci), un = 0;
        bool sat = false;
        for (size_t k = 0; k < len; k++) {
            int8_t v = val[cl[k].var];
            if (v >= 0) {
                if ((bool)v == cl[k].positive) { sat = true; break; }
            } else un++;
        }
        if (sat) continue;
        if (un == 0) return 0;
        if (un <= 2) ne += un == 1 ? 1 : 2;
    }
    for (size_t v = 0; v < nv; v++) if (val[v] >= 0) ne++;

    size_t *off = calloc(n + 1, sizeof *off);
    uint32_t *adj = malloc((ne ? ne : 1) * sizeof *adj);
    if (!off || !adj) { free(off); free(adj); return -1; }
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t len = cnf_clause_len(cnf, ci), un = 0;
        Lit l[2] = {{0}, {0}};
        bool sat = false;
        for (size_t k = 0; k < len; k++) {
            int8_t v = val[cl[k].var];
            if (v >= 0) {
                if ((bool)v == cl[k].positive) { sat = true; break; }
            } else if (un < 2) l[un++] = cl[k];
            else un++;
        }
        if (sat || un > 2) continue;
        size_t a = 2 * l[0].var + (l[0].positive ? 0 : 1);
        if (un == 1) {
            off[(a ^ 1) + 1]++;
        } else {
            size_t b = 2 * l[1].var + (l[1].positive ? 0 : 1);
            off[(a ^ 1) + 1]++;
            off[(b ^ 1) + 1]++;
        }
    }
    for (size_t v = 0; v < nv; v++) {
        if (val[v] < 0) continue;
        size_t lit = 2 * v + (val[v] ? 0 : 1);
        off[(lit ^ 1) + 1]++;
    }
    for (size_t i = 0; i < n; i++) off[i + 1] += off[i];
    size_t *fill = malloc(n * sizeof *fill);
    uint8_t *seen = malloc(n);
    size_t *q = malloc(n * sizeof *q);
    if (!fill || !seen || !q) { free(off); free(adj); free(fill); free(seen); free(q); return -1; }
    memcpy(fill, off, n * sizeof *fill);
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t len = cnf_clause_len(cnf, ci), un = 0;
        Lit l[2] = {{0}, {0}};
        bool sat = false;
        for (size_t k = 0; k < len; k++) {
            int8_t v = val[cl[k].var];
            if (v >= 0) {
                if ((bool)v == cl[k].positive) { sat = true; break; }
            } else if (un < 2) l[un++] = cl[k];
            else un++;
        }
        if (sat || un > 2) continue;
        size_t a = 2 * l[0].var + (l[0].positive ? 0 : 1);
        if (un == 1) {
            adj[fill[a ^ 1]++] = (uint32_t)a;
        } else {
            size_t b = 2 * l[1].var + (l[1].positive ? 0 : 1);
            adj[fill[a ^ 1]++] = (uint32_t)b;
            adj[fill[b ^ 1]++] = (uint32_t)a;
        }
    }
    for (size_t v = 0; v < nv; v++) {
        if (val[v] < 0) continue;
        size_t lit = 2 * v + (val[v] ? 0 : 1);
        adj[fill[lit ^ 1]++] = (uint32_t)lit;
    }
    free(fill);

    int rc = 1;
    for (size_t v = 0; v < nv && rc == 1; v++) {
        if (val[v] >= 0) continue;
        size_t t = 2 * v, f = 2 * v + 1;
        bool force_true = acid2_reaches(off, adj, n, f, t, seen, q);
        bool force_false = acid2_reaches(off, adj, n, t, f, seen, q);
        if (force_true && force_false) rc = 0;
        else if (force_true) val[v] = 1;
        else if (force_false) val[v] = 0;
    }
    free(off); free(adj); free(seen); free(q);
    return rc;
}

/* Unit propagation + sound forced 2-SAT literals on a preset assignment.
 * 1 ok, 0 dead, -1 OOM. */
static int reduce_closure(const Cnf *cnf, size_t nv, int8_t *val) {
    int r = unit_propagate(cnf, val);
    if (r <= 0) return r;
    for (;;) {
        size_t before = 0;
        for (size_t v = 0; v < nv; v++) before += val[v] >= 0;
        r = forced_2sat(cnf, val, nv);
        if (r <= 0) return r;
        r = unit_propagate(cnf, val);
        if (r <= 0) return r;
        size_t after = 0;
        for (size_t v = 0; v < nv; v++) after += val[v] >= 0;
        if (after == before) break;
    }
    return 1;
}

/* Fix the given variables, then close the 2-SAT table to fixpoint. */
static int reduce_fixed(const Cnf *cnf, size_t nv, const size_t *fv, const int8_t *fval,
                        size_t nf, int8_t *val) {
    memset(val, -1, (nv ? nv : 1) * sizeof *val);
    for (size_t i = 0; i < nf; i++) val[fv[i]] = fval[i];
    return reduce_closure(cnf, nv, val);
}

/* Acid.3/Acid.4 maybe level: add one voted fix and re-derive the 2-SAT table. */
int solver_2sat_closure(const Cnf *cnf, size_t nv, int8_t *val) {
    return reduce_closure(cnf, nv, val);
}

/* Acid.3's branch "main table": one fixed variable. */
int solver_acid2_reduce(const Cnf *cnf, size_t nv, size_t x, int xv, int8_t *val) {
    return reduce_fixed(cnf, nv, &x, (int8_t[]){ (int8_t)xv }, 1, val);
}

/* Acid.4's branch "main table": two fixed variables. */
int solver_acid2_reduce2(const Cnf *cnf, size_t nv, size_t x0, int xv0,
                         size_t x1, int xv1, int8_t *val) {
    size_t fv[2] = { x0, x1 };
    int8_t fval[2] = { (int8_t)xv0, (int8_t)xv1 };
    return reduce_fixed(cnf, nv, fv, fval, 2, val);
}

/* Reduce one branch and build its residual CNF. false only on OOM. */
static bool reduce_branch(const Cnf *cnf, size_t nv, size_t x, int xv, Branch *br) {
    memset(br, 0, sizeof *br);
    br->val = malloc((nv ? nv : 1) * sizeof *br->val);
    br->id = malloc((nv ? nv : 1) * sizeof *br->id);
    if (!br->val || !br->id) return false;
    int r = solver_acid2_reduce(cnf, nv, x, xv, br->val);
    if (r < 0) return false;
    if (r == 0) { br->dead = true; return true; }

    size_t nn = 0, nc = 0, nl = 0;
    for (size_t v = 0; v < nv; v++)
        br->id[v] = br->val[v] >= 0 ? SIZE_MAX : nn++;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t len = cnf_clause_len(cnf, ci), un = 0;
        bool sat = false;
        for (size_t k = 0; k < len; k++) {
            int8_t v = br->val[cl[k].var];
            if (v >= 0) {
                if ((bool)v == cl[k].positive) { sat = true; break; }
            } else un++;
        }
        if (sat) continue;
        if (un == 0) { br->dead = true; return true; }
        nc++; nl += un;
    }
    if (nc == 0) { br->sat = true; return true; }

    br->red.n_vars = nn;
    br->red.n_clauses = nc;
    br->red.off = malloc((nc + 1) * sizeof *br->red.off);
    br->red.lits = malloc((nl ? nl : 1) * sizeof *br->red.lits);
    if (!br->red.off || !br->red.lits) return false;
    size_t oi = 0, li = 0;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t len = cnf_clause_len(cnf, ci);
        bool sat = false;
        for (size_t k = 0; k < len; k++) {
            int8_t v = br->val[cl[k].var];
            if (v >= 0 && (bool)v == cl[k].positive) { sat = true; break; }
        }
        if (sat) continue;
        br->red.off[oi++] = li;
        for (size_t k = 0; k < len; k++) {
            if (br->val[cl[k].var] >= 0) continue;
            br->red.lits[li].var = (uint32_t)br->id[cl[k].var];
            br->red.lits[li].positive = cl[k].positive;
            li++;
        }
    }
    br->red.off[oi] = li;
    return true;
}

static void branch_free(Branch *br) {
    cnf_free(&br->red);
    free(br->id);
    free(br->val);
}

/* Casino-style baddymove votes; used only as the fallback start. */
static bool acid2_votes(const Cnf *cnf, const SolverConfig *cfg,
                        size_t **vote1_out, bool **voted_out, size_t *m_out) {
    size_t nv = cnf->n_vars;
    size_t m = cfg->casino_warmup ? cfg->casino_warmup : 8;
    if (m == 0) m = 1;
    size_t *vote1 = calloc(nv ? nv : 1, sizeof *vote1);
    bool *voted = malloc(nv ? nv : 1);
    if (!vote1 || !voted) { free(vote1); free(voted); return false; }
    for (size_t i = 0; i < m; i++) {
        SolverConfig bc = *cfg;
        bc.init = INIT_BADDYMOVE;
        bc.max_steps = 0;
        bc.restarts = 0;
        bc.initial = NULL;
        bc.seed = cfg->seed + 1009 * (i + 1);
        ResultSolver rs = solver_new(cnf, bc.seed);
        if (!rs.ok) { free(vote1); free(voted); return false; }
        solver_init_majority(rs.val);
        solver_baddymove(rs.val, bc.terminator_rounds ? bc.terminator_rounds : 16,
                         bc.terminator_order, bc.baddymove_allow);
        const bool *a = solver_assignment(rs.val);
        for (size_t v = 0; v < nv; v++) if (a[v]) vote1[v]++;
        solver_free(rs.val);
    }
    for (size_t v = 0; v < nv; v++) voted[v] = vote1[v] * 2 >= m;
    *vote1_out = vote1;
    *voted_out = voted;
    *m_out = m;
    return true;
}

static void *acid2_attack(void *arg) {
    Attack *at = arg;
    ResultSolver rs = solver_new(at->red, at->rng_seed);
    if (!rs.ok) return NULL;
    SolverConfig sc = *at->cfg;
    sc.init = INIT_GLOWEST;
    sc.path_rider = 0;
    sc.m_tables = 1;
    sc.max_steps = at->cfg->max_steps ? at->cfg->max_steps : ACID2_DEFAULT_STEPS;
    sc.restarts = 0;
    sc.timeout_n_rerun_ms = 0;
    sc.timeout_n_rerun_attempts = 1;
    sc.on_progress = NULL;
    sc.progress_ctx = NULL;
    sc.progress_every = 0;

    bool *start = NULL;
    if (at->seed) {
        if (!solver_init_glowest(rs.val)) { solver_free(rs.val); return NULL; }
        size_t n = at->red->n_vars;
        start = malloc(n ? n : 1);
        if (!start) { solver_free(rs.val); return NULL; }
        memcpy(start, solver_assignment(rs.val), n ? n : 1);
        for (size_t i = 0; i < n; i++)
            if (at->seed_fix[i]) start[i] = at->seed[i];
        sc.initial = start;
    }

    ResultSolve r = solver_solve(rs.val, &sc);
    if (r.ok) {
        if (r.val.status == SOLVE_SAT) {
            at->sat = true;
            at->assignment = r.val.assignment;
            r.val.assignment = NULL;
        } else if (r.val.status == SOLVE_UNKNOWN && r.val.assignment &&
                   r.val.best_unsatisfied < at->best) {
            at->best = r.val.best_unsatisfied;
            free(at->assignment);
            at->assignment = r.val.assignment;
            r.val.assignment = NULL;
        }
        solve_result_free(&r.val);
    }
    free(start);
    solver_free(rs.val);
    return NULL;
}

bool solver_init_acid2(Solver *s, const SolverConfig *cfg) {
    SolverConfig def = cfg ? *cfg : solver_config_default();
    cfg = &def;
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars;
    if (nv == 0) { solver_set_assignment(s, NULL); return true; }

    /* 1. most popular variable (ties by id) */
    size_t *occ = calloc(nv, sizeof *occ);
    if (!occ) return false;
    for (size_t ci = 0; ci < cnf->n_clauses; ci++) {
        const Lit *cl = cnf_clause(cnf, ci);
        size_t n = cnf_clause_len(cnf, ci);
        for (size_t k = 0; k < n; k++) occ[cl[k].var]++;
    }
    size_t x = 0;
    for (size_t v = 1; v < nv; v++) if (occ[v] > occ[x]) x = v;
    free(occ);

    /* 2. two branches, each reduced to 2-SAT + units */
    Branch br[2];
    if (!reduce_branch(cnf, nv, x, 1, &br[0])) { branch_free(&br[0]); return false; }
    if (!reduce_branch(cnf, nv, x, 0, &br[1])) {
        branch_free(&br[0]); branch_free(&br[1]); return false;
    }

    for (int b = 0; b < 2; b++) {
        if (!br[b].sat) continue;
        bool *out = malloc(nv ? nv : 1);
        if (!out) { branch_free(&br[0]); branch_free(&br[1]); return false; }
        for (size_t v = 0; v < nv; v++)
            out[v] = br[b].val[v] >= 0 ? (bool)br[b].val[v] : false;
        solver_set_assignment(s, out);
        free(out);
        branch_free(&br[0]); branch_free(&br[1]);
        return true;
    }

    /* 3. votes, only now that the reductions did not finish */
    size_t *vote1 = NULL, m = 0;
    bool *voted = NULL;
    if (!acid2_votes(cnf, cfg, &vote1, &voted, &m)) {
        branch_free(&br[0]); branch_free(&br[1]); return false;
    }

    Attack at[2];
    memset(at, 0, sizeof at);
    bool *seedarr[2] = {NULL, NULL};
    uint8_t *fix[2] = {NULL, NULL};
    pthread_t tid[2];
    bool started[2] = {false, false};
    bool oom = false;

    for (int b = 0; b < 2 && !oom; b++) {
        if (br[b].dead) continue;
        size_t nn = br[b].red.n_vars;
        seedarr[b] = malloc(nn ? nn : 1);
        fix[b] = malloc(nn ? nn : 1);
        if (!seedarr[b] || !fix[b]) { oom = true; break; }
        for (size_t v = 0; v < nv; v++) {
            size_t r = br[b].id[v];
            if (r == SIZE_MAX) continue;
            seedarr[b][r] = voted[v];
            fix[b][r] = (vote1[v] == 0 || vote1[v] == m);
        }
        at[b].red = &br[b].red;
        at[b].seed = seedarr[b];
        at[b].seed_fix = fix[b];
        at[b].rng_seed = cfg->seed + 104729 * (uint64_t)(b + 1);
        at[b].cfg = cfg;
        at[b].best = SIZE_MAX;
        /* 4. one thread per branch; a failed spawn just runs it here */
        if (pthread_create(&tid[b], NULL, acid2_attack, &at[b]) != 0)
            acid2_attack(&at[b]);
        else
            started[b] = true;
    }
    for (int b = 0; b < 2; b++) if (started[b]) pthread_join(tid[b], NULL);

    if (oom) {
        for (int b = 0; b < 2; b++) { free(seedarr[b]); free(fix[b]); free(at[b].assignment); }
        free(vote1); free(voted);
        branch_free(&br[0]); branch_free(&br[1]);
        return false;
    }

    /* 5. SAT thread wins; otherwise the least-rogue residual assignment,
     * otherwise the votes. */
    int win = -1;
    for (int b = 0; b < 2; b++) if (at[b].sat) { win = b; break; }
    int pick = -1;
    size_t best = SIZE_MAX;
    if (win < 0) {
        for (int b = 0; b < 2; b++) {
            if (br[b].dead || !at[b].assignment) continue;
            if (at[b].best < best) { best = at[b].best; pick = b; }
        }
    }
    int bpick = win >= 0 ? win : pick;
    bool *out = malloc(nv ? nv : 1);
    if (!out) {
        for (int b = 0; b < 2; b++) { free(seedarr[b]); free(fix[b]); free(at[b].assignment); }
        free(vote1); free(voted);
        branch_free(&br[0]); branch_free(&br[1]);
        return false;
    }
    for (size_t v = 0; v < nv; v++) {
        bool val = voted[v];
        if (bpick >= 0) {
            if (br[bpick].val[v] >= 0)
                val = (bool)br[bpick].val[v];
            else if (at[bpick].assignment && br[bpick].id[v] != SIZE_MAX)
                val = at[bpick].assignment[br[bpick].id[v]];
        }
        out[v] = val;
    }
    solver_set_assignment(s, out);
    free(out);
    for (int b = 0; b < 2; b++) { free(seedarr[b]); free(fix[b]); free(at[b].assignment); }
    free(vote1); free(voted);
    branch_free(&br[0]); branch_free(&br[1]);
    return true;
}
