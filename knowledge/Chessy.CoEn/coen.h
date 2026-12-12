/* coen.h - Context Engine core (CoEn.1): atoms with v/e, rule atoms in modules,
 * LCM masks (L1 on/off, L2 polarity flip, L3 emptiness setting), 3-CNF compile, DPLL.
 * Variables: v(atom) = 2*atom+1, e(atom) = 2*atom+2. */
#ifndef COEN_H
#define COEN_H
#define CO_MAXATOM 40
#define CO_MAXRULE 64
#define CO_MAXMOD  12
#define CO_MAXCL   400

typedef struct { int atom, e, neg; } CoLit;            /* e=1: emptiness literal */
typedef struct { CoLit l[3]; int n, module; } CoRule;  /* a rule is an atom: one clause */
typedef struct { int on, flip, emp; } CoMask;
enum { CO_CONTENT = 0, CO_EMPTY, CO_NONEMPTY, CO_REMOVED };   /* L3 */

typedef struct {
    char    name[CO_MAXATOM][16]; int natoms;
    CoRule  rules[CO_MAXRULE];    int nrules;
    int     module_on[CO_MAXMOD]; /* a module = CNF atom made of rules; off = not asserted */
    CoMask  mask[CO_MAXATOM];
    int     obs[CO_MAXATOM];      /* -1 none, 0 silent, 1 triggered (raw data) */
    int     defaults;             /* consistency rule (-v | -e) */
    int     emptied;              /* clauses emptied by masks (dropped, counted) */
} Co;

typedef struct { int nv, nc; int lit[CO_MAXCL][3]; int len[CO_MAXCL]; } CoCnf;

void co_init(Co *c);
int  co_atom(Co *c, const char *name);
int  co_find(const Co *c, const char *name);
void co_rule(Co *c, int module, const char *lits);   /* e.g. "-TRADE -e:HANG GOOD" */
void co_reset(Co *c);                                /* masks neutral, modules off, no observations */
void co_compile(Co *c, CoCnf *f);
int  co_sat(const CoCnf *f, int assume_var, int val);
int  co_forced(const CoCnf *f, int atom);            /* 1 forced true, 0 forced false, 2 open, -1 contradiction */
#endif
