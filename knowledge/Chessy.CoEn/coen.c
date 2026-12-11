#include "coen.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

void co_init(Co *c) { memset(c, 0, sizeof *c); c->defaults = 1; co_reset(c); }

int co_find(const Co *c, const char *n) {
    for (int i = 0; i < c->natoms; i++) if (!strcmp(c->name[i], n)) return i;
    return -1;
}
int co_atom(Co *c, const char *n) {
    int i = co_find(c, n);
    if (i >= 0) return i;
    if (c->natoms >= CO_MAXATOM) { fprintf(stderr, "coen: too many atoms\n"); exit(1); }
    snprintf(c->name[c->natoms], 16, "%s", n);
    return c->natoms++;
}

void co_rule(Co *c, int module, const char *lits) {
    if (c->nrules >= CO_MAXRULE) { fprintf(stderr, "coen: too many rules\n"); exit(1); }
    CoRule *r = &c->rules[c->nrules++];
    char buf[128]; snprintf(buf, sizeof buf, "%s", lits);
    r->n = 0; r->module = module;
    for (char *t = strtok(buf, " "); t; t = strtok(NULL, " ")) {
        if (r->n >= 3) { fprintf(stderr, "coen: rule wider than 3: %s\n", lits); exit(1); }
        CoLit *l = &r->l[r->n++];
        l->neg = (*t == '-'); if (l->neg) t++;
        l->e = (t[0] == 'e' && t[1] == ':'); if (l->e) t += 2;
        l->atom = co_atom(c, t);
    }
}

void co_reset(Co *c) {
    for (int i = 0; i < CO_MAXATOM; i++) { c->mask[i] = (CoMask){1, 0, CO_CONTENT}; c->obs[i] = -1; }
    for (int i = 0; i < CO_MAXMOD; i++) c->module_on[i] = 0;
    c->emptied = 0;
}

#define V(a) (2 * (a) + 1)
#define E(a) (2 * (a) + 2)

static void add(CoCnf *f, int n, int a, int b, int d) {
    if (f->nc >= CO_MAXCL) { fprintf(stderr, "coen: cnf overflow\n"); exit(1); }
    f->lit[f->nc][0] = a; f->lit[f->nc][1] = b; f->lit[f->nc][2] = d; f->len[f->nc++] = n;
}

void co_compile(Co *c, CoCnf *f) {
    f->nv = 2 * c->natoms; f->nc = 0; c->emptied = 0;
    for (int i = 0; i < c->nrules; i++) {
        CoRule *r = &c->rules[i];
        if (!c->module_on[r->module]) continue;              /* rule atom switched off */
        int out[3], n = 0;
        for (int k = 0; k < r->n; k++) {
            CoLit *l = &r->l[k]; CoMask *m = &c->mask[l->atom];
            if (!l->e && !m->on) continue;                   /* L1: v(A) deleted */
            if (l->e && m->emp == CO_REMOVED) continue;      /* L3: e(A) deleted */
            int var = l->e ? E(l->atom) : V(l->atom);
            out[n++] = (l->neg ^ m->flip) ? -var : var;      /* L2: polarity */
        }
        if (!n) { c->emptied++; continue; }
        add(f, n, out[0], n > 1 ? out[1] : 0, n > 2 ? out[2] : 0);
    }
    for (int a = 0; a < c->natoms; a++) {                    /* raw data, unless the mask overrides */
        CoMask *m = &c->mask[a];
        if (c->obs[a] >= 0) {
            if (m->on) add(f, 1, c->obs[a] ? V(a) : -V(a), 0, 0);
            if (m->emp == CO_CONTENT) add(f, 1, c->obs[a] ? -E(a) : E(a), 0, 0);
        }
        if (m->emp == CO_EMPTY) add(f, 1, E(a), 0, 0);
        else if (m->emp == CO_NONEMPTY) add(f, 1, -E(a), 0, 0);
        if (c->defaults && m->on && m->emp != CO_REMOVED) add(f, 2, -V(a), -E(a), 0);
    }
}

/* ---- DPLL ---- */
#define NVMAX (2 * CO_MAXATOM + 2)

static int propagate(const CoCnf *f, signed char *a) {
    for (int ch = 1; ch;) {
        ch = 0;
        for (int i = 0; i < f->nc; i++) {
            int sat = 0, un = 0, ul = 0;
            for (int k = 0; k < f->len[i]; k++) {
                int l = f->lit[i][k], s = a[abs(l)];
                if (s < 0) { un++; ul = l; } else if ((l > 0) == (s == 1)) { sat = 1; break; }
            }
            if (sat) continue;
            if (!un) return 0;
            if (un == 1) { a[abs(ul)] = ul > 0; ch = 1; }
        }
    }
    return 1;
}

static int dpll(const CoCnf *f, signed char *a) {
    if (!propagate(f, a)) return 0;
    int pick = 0;
    for (int i = 0; i < f->nc && !pick; i++) {
        int sat = 0, cand = 0;
        for (int k = 0; k < f->len[i]; k++) {
            int l = f->lit[i][k], s = a[abs(l)];
            if (s < 0) { if (!cand) cand = abs(l); } else if ((l > 0) == (s == 1)) { sat = 1; break; }
        }
        if (!sat) pick = cand;
    }
    if (!pick) return 1;
    signed char b[NVMAX];
    for (int val = 1; val >= 0; val--) {
        memcpy(b, a, NVMAX); b[pick] = (signed char)val;
        if (dpll(f, b)) return 1;
    }
    return 0;
}

int co_sat(const CoCnf *f, int var, int val) {
    signed char a[NVMAX]; memset(a, -1, sizeof a);
    if (var) a[var] = (signed char)val;
    return dpll(f, a);
}

int co_forced(const CoCnf *f, int atom) {
    int v = 2 * atom + 1;
    int t = co_sat(f, v, 1), n = co_sat(f, v, 0);
    if (t && n) return 2;
    if (t) return 1;
    if (n) return 0;
    return -1;
}
