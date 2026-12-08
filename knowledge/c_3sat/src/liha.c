/* Linear Harmony (liha.c) — see notes/liha.md.
 *
 * Based on gob-recult: the linear system keeps an extra variable per clause (plus
 * the j1/j2 coupling), the baseline is applied to the sum of those y variables.
 *
 * 1. Map the CNF: a literal is x (positive) or 1 - x (negative), 0 <= x <= 1.
 * 2. Cyclic Kaczmarz sweeps over
 *        sum(literals of ci) = 1 + y[ci] + s1*y[j1] + y[j2]
 *    followed by the baseline row  sum(y) = baseline.
 *    x starts at the uniform 1/2 "statistical model" point, y at 0.
 * 3. Baseline scan: B from 0 to 3 clauses (the note's B/n == 3 bound).
 * 4. Decode: x >= 1/2+eps is true, x <= 1/2-eps is false, the rest are
 *    VAGUE.  Rounding vague vars by a coin flip is what breaks the model, so
 *    an assignment lists them and they are brute-forced (confident vars stay
 *    fixed) while checking only the clauses the confident part leaves open.
 * 5. B/n == 3 with no model is the note's UNSAT rule.
 *
 * Return: -1 out of memory, 0 UNSAT (scan bound), 1 assignment set.
 *
 * shortcut: 16 Kaczmarz passes; raise LIHA_SWEEPS if convergence is the bottleneck.
 * shortcut: UNSAT follows the note's scan bound, it is not a proof; see the
 * notes for whether that rule is meant to be trusted.
 */
#include "sat.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifndef LIHA_SWEEPS
#define LIHA_SWEEPS 16
#endif
#ifndef LIHA_VAGUE_EPS
#define LIHA_VAGUE_EPS 0.1     /* |x - 1/2| below this is undecided */
#endif
#ifndef LIHA_VAGUE_MAX
#define LIHA_VAGUE_MAX 12      /* 2^12 vague assignments per baseline at most */
#endif
#ifndef LIHA_CAND_BUDGET
#define LIHA_CAND_BUDGET 4000000u  /* total brute-force assignments per call */
#endif

/* Same coupling as gob-recult's k/h picker. */
static void liha_kh(size_t nc, Rng *rng, size_t *k_out, size_t *h_out) {
    size_t k = 2;
    if (nc > 0) {
        k = (size_t)rng_next_u64(rng) % nc;
        if (k == 0) k = 1 % nc;
        if (k == 0) k = 1;
        if (k % 2 == 1) k = (k + 1 <= nc ? k + 1 : k - 1);
        if (k == 0) k = 2;
    }
    *k_out = k; *h_out = k / 2;
}

static void liha_run(const Cnf *cnf, size_t nv, size_t nc, size_t k, size_t h,
                     double baseline, double *x, double *y) {
    for (size_t v = 0; v < nv; v++) x[v] = 0.5;
    for (size_t ci = 0; ci < nc; ci++) y[ci] = 0.0;
    for (int sweep = 0; sweep < LIHA_SWEEPS; sweep++) {
        for (size_t ci = 0; ci < nc; ci++) {
            const Lit *cl = cnf_clause(cnf, ci);
            size_t len = cnf_clause_len(cnf, ci);
            size_t j1 = (ci + k) % nc, j2 = (ci + h) % nc;
            double s1 = ((ci + k) % 2 == 0) ? 1.0 : -1.0;
            double sum = 0.0;
            for (size_t t = 0; t < len; t++)
                sum += cl[t].positive ? x[cl[t].var] : 1.0 - x[cl[t].var];
            double rhs = 1.0 + y[ci] + s1 * y[j1] + y[j2];
            double step = (sum - rhs) / ((double)len + 3.0);
            if (step == 0.0) continue;
            for (size_t t = 0; t < len; t++) {
                double nx = x[cl[t].var] - step * (cl[t].positive ? 1.0 : -1.0);
                if (nx < 0.0) nx = 0.0;              /* 0 <= x <= 1 */
                if (nx > 1.0) nx = 1.0;
                x[cl[t].var] = nx;
            }
            y[ci] += step;
            y[j1] += step * s1;
            y[j2] += step;
        }
        if (nc > 0) {                                 /* baseline row */
            double sumy = 0.0;
            for (size_t i = 0; i < nc; i++) sumy += y[i];
            double step = (sumy - baseline) / (double)nc;
            if (step != 0.0) for (size_t i = 0; i < nc; i++) y[i] -= step;
        }
    }
}

int solver_init_liha(Solver *s, const SolverConfig *cfg) {
    const Cnf *cnf = solver_cnf(s);
    size_t nv = cnf->n_vars, nc = cnf->n_clauses;
    if (nv == 0) { solver_set_assignment(s, NULL); return 1; }
    for (size_t ci = 0; ci < nc; ci++)
        if (cnf_clause_len(cnf, ci) == 0) return 0; /* empty clause: UNSAT */

    double *x = malloc(nv * sizeof *x), *y = malloc(nc * sizeof *y);
    bool *a = malloc(nv * sizeof *a);
    size_t *vague = malloc(nv * sizeof *vague);
    size_t *open = malloc(nc * sizeof *open);
    if (!x || !y || !a || !vague || !open) {
        free(x); free(y); free(a); free(vague); free(open);
        return -1;
    }

    Rng rng = rng_new(cfg && cfg->seed ? cfg->seed : 0x9e3779b97f4a7c15ULL);
    size_t k, h;
    liha_kh(nc, &rng, &k, &h);

    unsigned long long cands = 0;
    bool sat = false;
    size_t bmax = 3 * nc;                            /* the note: B/n == 3 */
    for (size_t b = 0; b <= bmax && !sat; b++) {
        liha_run(cnf, nv, nc, k, h, (double)b, x, y);

        /* 4a. decode: confident bits fixed, vague vars listed */
        size_t nvague = 0;
        for (size_t v = 0; v < nv; v++) {
            double d = x[v] - 0.5;
            if (d >= LIHA_VAGUE_EPS) a[v] = true;
            else if (d <= -LIHA_VAGUE_EPS) a[v] = false;
            else { vague[nvague++] = v; a[v] = false; }
        }

        /* 4b. clauses the confident part leaves open; each must hold a vague var */
        size_t nopen = 0;
        bool dead = false;
        for (size_t ci = 0; ci < nc; ci++) {
            const Lit *cl = cnf_clause(cnf, ci);
            size_t n = cnf_clause_len(cnf, ci);
            bool ok = false, has_vague = false;
            for (size_t t = 0; t < n; t++) {
                size_t v = cl[t].var;
                double d = x[v] - 0.5;
                if (d >= LIHA_VAGUE_EPS) { if (cl[t].positive) ok = true; }
                else if (d <= -LIHA_VAGUE_EPS) { if (!cl[t].positive) ok = true; }
                else has_vague = true;
            }
            if (!ok) {
                if (!has_vague) { dead = true; break; }
                open[nopen++] = ci;
            }
        }
        if (getenv("LIHA_DEBUG")) {
            double lo = 1e9, hi = -1e9;
            for (size_t v = 0; v < nv; v++) { if (x[v] < lo) lo = x[v]; if (x[v] > hi) hi = x[v]; }
            size_t *ink = calloc(nv, sizeof *ink);
            for (size_t o = 0; o < nopen; o++) {
                const Lit *cl = cnf_clause(cnf, open[o]); size_t n = cnf_clause_len(cnf, open[o]);
                for (size_t t = 0; t < n; t++) {
                    double d = x[cl[t].var] - 0.5;
                    if (d < LIHA_VAGUE_EPS && d > -LIHA_VAGUE_EPS) ink[cl[t].var] = 1;
                }
            }
            size_t kv = 0; for (size_t v = 0; v < nv; v++) kv += ink[v];
            free(ink);
            fprintf(stderr, "b=%zu nvague=%zu kv=%zu nopen=%zu dead=%d x[%.3f,%.3f]\n", b, nvague, kv, nopen, dead, lo, hi);
        }
        if (dead) continue;
        if (nopen == 0) { sat = true; break; }       /* confident part is a model */

        /* 4c. brute-force the vague bits over the open clauses */
        if (nvague > LIHA_VAGUE_MAX) continue;
        size_t combos = (size_t)1 << nvague;
        for (size_t mask = 0; mask < combos && !sat; mask++) {
            if (++cands > LIHA_CAND_BUDGET) break;
            for (size_t i = 0; i < nvague; i++) a[vague[i]] = (mask >> i) & 1u;
            bool ok = true;
            for (size_t o = 0; o < nopen && ok; o++) {
                const Lit *cl = cnf_clause(cnf, open[o]);
                size_t n = cnf_clause_len(cnf, open[o]);
                ok = false;
                for (size_t t = 0; t < n; t++) {
                    size_t v = cl[t].var;
                    double d = x[v] - 0.5;
                    /* This clause is open, so every confident literal in it is false. */
                    if (d >= LIHA_VAGUE_EPS || d <= -LIHA_VAGUE_EPS) continue;
                    if (a[v] == cl[t].positive) { ok = true; break; }
                }
            }
            if (ok) sat = true;
        }
        if (cands > LIHA_CAND_BUDGET) break;         /* keep the call bounded */
    }

    if (sat) solver_set_assignment(s, a);
    free(x); free(y); free(a); free(vague); free(open);
    return sat ? 1 : 0;                              /* B/n == 3: note's UNSAT rule */
}
