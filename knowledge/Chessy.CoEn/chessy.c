/* chessy.c - Chessy.CoEn: chess engine whose move choice is a CoEn context query.
 *
 * detectors (seed "reflexes", written by hand)  -> observations of base atoms (triggered / silent)
 * seed rules (3-CNF, grouped in modules)        -> define output atoms STRONG / GOOD / BAD / FORBID
 * context (phase, material balance)             -> LCM: switches modules, flips polarity of TRADE
 * per move: compile masked CNF + observations, DPLL asks which outputs are forced.
 */
#include <math.h>
#include "chess.h"
#include "coen.h"
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdatomic.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sqlite3.h>

enum { A_MATE, A_STALE, A_CHECK, A_WINS, A_LOSES, A_HANG, A_TRADE, A_DEVELOP, A_CENTER,
       A_CASTLE, A_KINGACT, A_PUSH, A_REPEAT, A_CTRSTEP, A_PROTECT, A_LOOSE, A_MEMGOOD, A_MEMBAD, A_PSGOOD, A_PSBAD, A_KEEPLOW, A_AP, A_PKT, A_POCMAX, A_FATAL, A_PREFIX, A_EXACT_PREFIX, A_IC, A_ALT_CASTLE, A_NO_MOVES_LEFT, A_MOVE_KING, A_FAIR_EXCHANGE, A_AL, A_GOOD_POTENTIAL, A_ATTACK, A_QUEEN_W, A_QUEEN_B, A_BLOCKADE, A_CLEARANCE, A_MUTUAL, A_MATE_THREAT, A_FAST_KARMA, N_INPUT,
       O_STRONG = N_INPUT, O_GOOD, O_BAD, O_FORBID, O_NOGO, N_ATOMS };
static const char *NAMES[N_ATOMS] = {"MATE", "STALE", "CHECK", "WINS", "LOSES", "HANG", "TRADE", "DEVELOP",
    "CENTER", "CASTLE", "KINGACT", "PUSH", "REPEAT", "CTRSTEP", "PROTECT", "LOOSE", "MEMGOOD", "MEMBAD", "PSGOOD", "PSBAD", "KEEPLOW", "AP", "PKT", "POCMAX", "FATAL", "PREFIX", "EXACT_PREFIX", "IC", "_castle", "No_moves_left", "Move_king", "fair_exchange", "AL", "good_potential", "attack", "queen_w", "queen_b", "blockade", "clearance", "mutual", "mate_threat", "fast_karma", "STRONG", "GOOD", "BAD", "FORBID", "NOGO"};
enum { M_CORE, M_DRAW_AVOID, M_DRAW_SEEK, M_OPENING, M_MIDDLE, M_ENDGAME, M_TRADES, M_COHESION, M_MEMORY, M_STATS, M_AP, M_PKT, M_POC, M_GUARD, M_THREAT, N_MOD };
static const char *MODNAMES[N_MOD] = {"CORE", "DRAW_AVOID", "DRAW_SEEK", "OPENING", "MIDDLE", "ENDGAME", "TRADES", "COHESION", "MEMORY", "STATS", "AP", "PKT", "POC", "GUARD", "THREAT"};

static int atom_enabled[N_ATOMS];
static int max_depth = 6;
static int threads = 1;        /* --threads N / $CHESSY_THREADS: workers for search, candidate observation, the archives, voters and the mirror rule */
static int depth_cli_set;
/* Mode flags and search bookkeeping live in a thread-local state: existing
 * search workers inherit the main state, while each voter/mirror worker gets
 * its own copy so concurrent ballots cannot override another metric's mode or
 * node budget.  A ballot's own root_worker sub-threads share its copy. */
typedef struct {
    int pe, gpp, mlm, qm;
    int mlm_side, fa_leaf, fa_reduce;
    int fa_paths, fa_squeeze;        /* per-ballot: V_FSQ overrides these while other voters run fa_move */
    uint64_t fa_mask;
    atomic_long nodes;
    long node_limit, calls, dia_nodes;
    Move fa_last;
    char fa_note[96];
} SearchState;
static SearchState main_ss = { .node_limit = 6000 };
static _Thread_local SearchState *ss = &main_ss;
#define piece_economy_enabled (ss->pe)
#define gpp_enabled           (ss->gpp)
#define mlm_enabled           (ss->mlm)
#define qm_enabled            (ss->qm)
#define mlm_side              (ss->mlm_side)
#define fa_leaf               (ss->fa_leaf)
#define fa_reduce             (ss->fa_reduce)
#define fa_paths              (ss->fa_paths)
#define fa_squeeze            (ss->fa_squeeze)
#define fa_mask               (ss->fa_mask)
#define nodes                 (ss->nodes)
#define node_limit            (ss->node_limit)
#define bf_calls              (ss->calls)
#define bf_nodes              (ss->dia_nodes)
#define fa_last               (ss->fa_last)
#define fa_note               (ss->fa_note)
/* Optional BF evaluator: penalize repeated piece moves and reward forcing
 * initiative at the search horizon. Costs are centipawns.  With --piece-economy
 * the engine additionally opens games on the forest/perhaps prefix with the
 * fewest moves per piece (won side first, draws as fallback); see the
 * piece-economy opening guidance section just before the policies. */
static int pe_repeat_cost = 32;
static int pe_use_bin;               /* --forest-bin: use forest.bin; off by default */
static int fa_enabled = 1;           /* racy assaults; --no-fa */
static int sub_enabled = 1;          /* sub-prefix step; --no-sub-prefix */
static int fusion_enabled = 1;       /* fusion step; --no-fusion */
static int forest_enabled = 1;       /* forest/perhaps guidance; -no-forest */
static int fa_search;                /* --fa-search: search when the race gains nothing */
/* fa_paths (--fa-paths N, 0 = off) and fa_squeeze (--fa-squeeze) live in SearchState (ss->fa_paths / ss->fa_squeeze). */
static char forest_path[2048];       /* -forest /path/to/forest: overrides CHESSY_PERHAPS and the forest/perhaps default */
static int pawn1_enabled;             /* --pawn-1st: a protected pawn runs ahead */
static int voters_enabled;            /* --voters: the metrics vote for the next move */
static int mirror_rule;               /* --mirror-rule: weight the votes by opponent-prediction hits */
static int strong_opening_on;         /* -strong-opening [NAME]: the built-in opening line first (see OPENINGS) */
static int strong_opening_named = -1;/* the named opening's index; -1 = draw one at random each game */
static int guided(void) { return pawn1_enabled || piece_economy_enabled || gpp_enabled || mlm_enabled || qm_enabled || fa_enabled || voters_enabled || strong_opening_on; }
static const char *mode_name(void) {
    return pawn1_enabled ? "pawn-1st" : voters_enabled ? "voters" : qm_enabled ? "q-mobility" : mlm_enabled ? "max-legal-moves" : gpp_enabled ? "good-positional-pressure"
         : piece_economy_enabled ? "piece-economy" : fa_enabled ? "racy-assaults" : strong_opening_on ? "strong-opening" : "racy-assaults";
}
/* notes/prefix attack.md, gate 4: a prefix line is followed only while its
 * moves-per-piece at the ply stays within this ratio of the game's own pace. */
static double tolerance_ratio = 0.75;
/* --wall-kick N: the rank a sub-prefix, fusion or fallback move must reach to
 * be kept.  A move the kick list ranks below this is refused in favour of the
 * next candidate, and a fallback that picks a move a variant ranks higher is
 * replaced by that variant.  Default 50: only immediate damage (rank 0) is
 * refused. */
static double wall_kick = 50.0;
/* --prefix-len m: length of an acceptable perhaps prefix in plies (default
 * 100) - a minimum: a line shorter than m plies is too short and is cut off
 * from contributing to the next move in prefix, sub-prefix and fusion alike.
 * Built-in strong openings and the kick list are separate. */
static int prefix_len = 100;

/* ---------- strong openings (-strong-opening [NAME]) ----------
 * A built-in table of well-established opening lines, followed from the start
 * of the game AHEAD of every other guidance step: the perhaps exact prefix,
 * the sub-prefix, fusion, and the mode's own behavior, in this order.  With a
 * NAME the named opening runs; with the bare flag one of the openings is
 * drawn at random on the engine's first move of every game (CHESSY_SEED=N
 * makes the draw repeatable).  Positions are matched by the full position
 * hash, so either colour can follow a line and a transposition back into it
 * resumes it; once the game leaves the line, or the line is exhausted, the
 * steps below take over in their usual order.  The lines are checked for
 * legality when they are first used; a bad line is simply not a guide. */
typedef struct { const char *name; const char *moves; } StrongOpening;
static const StrongOpening OPENINGS[] = {
    {"Italian Game",           "e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 d2d3"},
    {"Ruy Lopez",              "e2e4 e7e5 g1f3 b8c6 f1b5 a7a6 b5a4 g8f6 e1g1 f8e7"},
    {"Scotch Game",            "e2e4 e7e5 g1f3 b8c6 d2d4 e5d4 f3d4 g8f6"},
    {"Vienna Game",            "e2e4 e7e5 b1c3 g8f6 f2f4 e5f4 g1f3"},
    {"Sicilian Defence",       "e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6"},
    {"French Defence",         "e2e4 e7e6 d2d4 d7d5 b1c3 g8f6"},
    {"Caro-Kann Defence",      "e2e4 c7c6 d2d4 d7d5 b1c3 d5e4 c3e4"},
    {"Pirc Defence",           "e2e4 d7d6 d2d4 g8f6 b1c3 g7g6"},
    {"Scandinavian Defence",   "e2e4 d7d5 e4d5 d8d5 b1c3 d5a5 d2d4 g8f6"},
    {"Queen's Gambit",         "d2d4 d7d5 c2c4 e7e6 b1c3 g8f6 g1f3 f8e7"},
    {"Slav Defence",           "d2d4 d7d5 c2c4 c7c6 g1f3 g8f6 b1c3"},
    {"King's Indian Defence",  "d2d4 g8f6 c2c4 g7g6 b1c3 f8g7 e2e4 d7d6 g1f3 e8g8"},
    {"Grünfeld Defence",       "d2d4 g8f6 c2c4 g7g6 b1c3 d7d5 c4d5 f6d5"},
    {"Nimzo-Indian Defence",   "d2d4 g8f6 c2c4 e7e6 b1c3 f8b4"},
    {"Queen's Indian Defence", "d2d4 g8f6 c2c4 e7e6 g1f3 b7b6"},
    {"Catalan Opening",        "d2d4 g8f6 c2c4 e7e6 g1f3 d7d5 g2g3 f8e7 f1g2 e8g8"},
    {"English Opening",        "c2c4 e7e5 g1f3 b8c6 b1c3 g8f6 g2g3 d7d5 c4d5 f6d5"},
    {"King's Indian Attack",   "g1f3 d7d5 g2g3 c7c5 f1g2 g8f6 e1g1 b8c6"},
    {"London System",          "d2d4 d7d5 g1f3 g8f6 c1f4 e7e6 e2e3 f8d6"},
    {"Réti Opening",           "g1f3 d7d5 c2c4 g8f6 b2b3 c7c6 c1b2"},
    {"Dutch Defence",          "d2d4 f7f5 c2c4 g8f6 g1f3 e7e6 g2g3 f8e7"},
    {"Petrov Defence",         "e2e4 e7e5 g1f3 g8f6 f3e5 d7d6 e5f3 f6e4 d2d4"},
};
#define N_OPENINGS ((int)(sizeof OPENINGS / sizeof *OPENINGS))
#define SO_MAX_PLIES 16               /* the table lines are at most 16 plies */
static int so_ci_eq(const char *a, const char *b) {          /* case-insensitive equality */
    while (*a && *b) {
        char ca = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, cb = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return !*a && !*b;
}
static int so_ci_pref(const char *a, const char *b) {        /* b is a strict case-insensitive prefix of a */
    while (*b) {
        if (!*a) return 0;
        char ca = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, cb = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a != 0;                    /* the whole name is the exact form, not a prefix */
}
/* The index of the opening called NAME: an exact case-insensitive match first,
 * then a unique prefix ("sicilian" -> Sicilian Defence).  -1 = ambiguous,
 * -2 = no such opening. */
static int strong_opening_index(const char *name) {
    for (int i = 0; i < N_OPENINGS; i++) if (so_ci_eq(OPENINGS[i].name, name)) return i;
    int hit = -2;
    for (int i = 0; i < N_OPENINGS; i++)
        if (so_ci_pref(OPENINGS[i].name, name)) {
            if (hit >= 0) return -1;    /* two or more openings share the prefix */
            hit = i;
        }
    return hit;
}
/* The mode words -strong-opening may be followed by without the word being
 * taken for an opening name (then an opening is drawn at random instead). */
static int so_is_mode(const char *s) {
    static const char *modes[] = {"build-forest", "explain", "why", "bestmove", "vsrandom", "selfplay",
                                  "arena", "train", "duel", "prefix", "book", "stats", "memory"};
    for (size_t k = 0; k < sizeof modes / sizeof *modes; k++) if (!strcmp(s, modes[k])) return 1;
    return 0;
}

static int parse_depth_value(const char *s, int *out) {
    char *end = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &end, 10);
    if (*end || v < 1 || v > 64) return 0;
    *out = (int)v;
    return 1;
}

static int parse_wall_kick_value(const char *s, double *out) {
    char *end = NULL;
    double v;
    if (!s || !*s) return 0;
    v = strtod(s, &end);
    if (*end || !(v >= 0.0) || v > 1e6) return 0;
    *out = v;
    return 1;
}

static int parse_prefix_len_value(const char *s, int *out) {
    char *end = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &end, 10);
    if (*end || v < 1 || v > INT_MAX) return 0;
    *out = (int)v;
    return 1;
}

static int parse_ratio_value(const char *s, double *out) {
    char *end = NULL;
    double v;
    if (!s || !*s) return 0;
    v = strtod(s, &end);
    if (*end || !(v > 0.0) || v > 1.0) return 0;
    *out = v;
    return 1;
}

enum { I_EXACT_PREFIX, I_PREFIX, I_PKT, I_AP, I_IC, N_INSTINCT };
enum { R_PKT, R_AP, R_NEUTRAL, R_ATOM_BASE, R_IC = R_ATOM_BASE + N_INPUT,
       R_PREFIX, R_EXACT_PREFIX };
#define INSTINCT_MAX_CLAUSES 64
typedef struct { uint64_t yes, no; int ply_eq, ply_more, ply_less; } InstinctClause;
typedef struct { int count; InstinctClause clauses[INSTINCT_MAX_CLAUSES]; } InstinctRule;
/* The first five entries preserve the original strategic slots. The remaining
 * N_INPUT paths are filled from NAMES at startup, one editable file per atom. */
static char INSTINCT_FILE[N_INSTINCT + N_INPUT][96] = {
    "kaa/instincts/00-exact-prefix.md",
    "kaa/instincts/01-prefix.md",
    "kaa/instincts/02-pkt.md",
    "kaa/instincts/03-ap.md",
    "kaa/instincts/04-ic.md"
};
static InstinctRule instinct_rules[N_INSTINCT];
static InstinctRule atom_instinct_rules[N_INPUT];
static int instincts_loaded;

static int pick_longest;                     /* -pick-longest-prefix */
/* Voters (details at the voters section below).  Declared here so --voters LIST
 * can check its names while the flags are parsed.  fa-search: the race pick,
 * falling back to the search's own move; fa-squeeze: the attrition pick over
 * the fa-paths lists, whatever the race. */
enum { V_PE, V_MLM, V_FA, V_FAS, V_FSQ, V_QM, V_IC, V_DUR, N_VOTERS };
static const char *VOTER_NAME[N_VOTERS] =
    {"pe", "mlm", "fa", "fa-search", "fa-squeeze", "qm", "ic", "dur"};
static unsigned voter_mask;            /* --voters LIST: bit v set = on; 0 = every voter */
/* dur (formation durability) votes only when named in --voters LIST */
static int voter_on(int v) { return voter_mask ? (voter_mask >> v) & 1 : v != 7; }
static int voter_index(const char *n) {
    for (int v = 0; v < N_VOTERS; v++) if (!strcmp(n, VOTER_NAME[v])) return v;
    return -1;
}
static int voters_set_list(const char *s) {
    char buf[128], *save = NULL;
    snprintf(buf, sizeof buf, "%s", s);
    unsigned mask = 0;
    int any = 0;
    for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        int v = voter_index(tok);
        if (v < 0) {
            fprintf(stderr, "chessy: unknown voter '%s' (voters: %s", tok, VOTER_NAME[0]);
            for (int k = 1; k < N_VOTERS; k++) fprintf(stderr, ", %s", VOTER_NAME[k]);
            fprintf(stderr, ")\n");
            return 0;
        }
        mask |= 1u << v;
        any = 1;
    }
    if (!any) { fprintf(stderr, "chessy: empty voter list\n"); return 0; }
    voter_mask = mask;
    return 1;
}
static char log_dir[2048];             /* -log DIR: write one maximally detailed log file per decision into DIR */
static char compact_log_dir[2048];     /* -compact-log DIR: one log file per game, only info that affects each move */
static int coen_pick_kind;             /* how choose_inner decided: 0 = traced branch, 1 = CoEn candidate ranking, 2 = guard override */
static char saved_cmdline[2048];
static char log_caller[128] = "choose";

static int ensure_dir(const char *path) {
    char buf[2048];
    size_t n = strlen(path);
    if (!n || n >= sizeof buf) return 0;
    memcpy(buf, path, n + 1);
    for (char *s = buf + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        if (mkdir(buf, 0777) != 0 && errno != EEXIST) return 0;
        *s = '/';
    }
    if (mkdir(buf, 0777) != 0 && errno != EEXIST) return 0;
    struct stat st;
    return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

static int parse_atom_flags(int *argc, char **argv) {
    for (int i = 0; i < N_ATOMS; i++) atom_enabled[i] = 1;
    /* good_potential is opt-in: it is relatively noisy and can be expensive. */
    atom_enabled[A_GOOD_POTENTIAL] = 0;
    int out = 1;
    for (int i = 1; i < *argc; i++) {
        const char *arg = argv[i], *name = NULL;
        int enabled = 0, consumed = 0;
        if (!strcmp(arg, "--piece-economy")) {
            piece_economy_enabled = 1;
            gpp_enabled = mlm_enabled = qm_enabled = 0; /* alternative modes: the last one wins */
            continue;
        } else if (!strcmp(arg, "-pick-longest-prefix") || !strcmp(arg, "--pick-longest-prefix")) {
            pick_longest = 1;
            continue;
        } else if (!strcmp(arg, "--no-piece-economy")) {
            piece_economy_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--good-positional-pressure")) {
            gpp_enabled = 1;
            piece_economy_enabled = mlm_enabled = qm_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--no-good-positional-pressure")) {
            gpp_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--max-legal-moves")) {
            mlm_enabled = 1;
            piece_economy_enabled = gpp_enabled = qm_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--no-max-legal-moves")) {
            mlm_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--pawn-1st")) {
            pawn1_enabled = 1;
            piece_economy_enabled = gpp_enabled = mlm_enabled = qm_enabled = voters_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--no-pawn-1st")) {
            pawn1_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--q-mobility")) {
            qm_enabled = 1;
            piece_economy_enabled = gpp_enabled = mlm_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--no-q-mobility")) {
            qm_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--voters")) {
            voters_enabled = 1;
            if (i + 1 < *argc) {          /* a comma list (or a single name), not the next command word */
                const char *nx = argv[i + 1];
                if (strchr(nx, ',') || voter_index(nx) >= 0) {
                    if (!voters_set_list(nx)) return 0;
                    i++;
                }
            }
            continue;
        } else if (!strncmp(arg, "--voters=", 9)) {
            voters_enabled = 1;
            if (!voters_set_list(arg + 9)) return 0;
            continue;
        } else if (!strcmp(arg, "--no-voters")) {
            voters_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--mirror-rule")) {
            mirror_rule = 1;
            continue;
        } else if (!strcmp(arg, "--no-mirror-rule")) {
            mirror_rule = 0;
            continue;
        } else if (!strcmp(arg, "--no-fa") || !strcmp(arg, "--fa")) {
            fa_enabled = arg[2] == 'f';
            continue;
        } else if (!strcmp(arg, "--fa-paths")) {
            if (i + 1 >= *argc) { fprintf(stderr, "--fa-paths needs a number\n"); return 0; }
            fa_paths = atoi(argv[++i]);
            if (fa_paths < 0) fa_paths = 0;
            if (fa_paths > 64) fa_paths = 64;
            continue;
        } else if (!strcmp(arg, "-no-forest") || !strcmp(arg, "--no-forest")) {
            forest_enabled = 0;
            continue;
        } else if (!strcmp(arg, "-forest") || !strcmp(arg, "--forest")) {
            if (i + 1 >= *argc) { fprintf(stderr, "%s needs a path\n", arg); return 0; }
            snprintf(forest_path, sizeof forest_path, "%s", argv[++i]);
            setenv("CHESSY_PERHAPS", forest_path, 1);   /* the flag wins over the env and the default */
            continue;
        } else if (!strcmp(arg, "-strong-opening") || !strcmp(arg, "--strong-opening")) {
            strong_opening_on = 1;
            if (i + 1 < *argc) {          /* a name (or its unique prefix), not the next flag or mode word */
                const char *nx = argv[i + 1];
                if (nx[0] && nx[0] != '-') {
                    int idx = strong_opening_index(nx);
                    if (idx >= 0) { strong_opening_named = idx; i++; }
                    else if (!so_is_mode(nx)) {   /* not a mode word either: a real opening name that failed */
                        fprintf(stderr, "chessy: %s: %s opening '%s' (available:", arg,
                                idx == -1 ? "ambiguous" : "unknown", nx);
                        for (int k = 0; k < N_OPENINGS; k++) fprintf(stderr, "%s%s", k ? "," : "", OPENINGS[k].name);
                        fprintf(stderr, ")\n");
                        return 0;
                    }              /* a mode word: leave it in place, the opening is drawn at random */
                }
            }
            continue;
        } else if (!strncmp(arg, "--strong-opening=", 17) || !strncmp(arg, "-strong-opening=", 16)) {
            strong_opening_on = 1;
            const char *name = !strncmp(arg, "--", 2) ? arg + 17 : arg + 16;
            if (!*name) { fprintf(stderr, "chessy: %s= requires an opening name\n", arg); return 0; }
            int idx = strong_opening_index(name);
            if (idx < 0) {
                fprintf(stderr, "chessy: %s: %s opening '%s' (available:", arg,
                        idx == -1 ? "ambiguous" : "unknown", name);
                for (int k = 0; k < N_OPENINGS; k++) fprintf(stderr, "%s%s", k ? "," : "", OPENINGS[k].name);
                fprintf(stderr, ")\n");
                return 0;
            }
            strong_opening_named = idx;
            continue;
        } else if (!strcmp(arg, "-log") || !strcmp(arg, "--log")) {
            if (++i >= *argc || !argv[i][0] || !ensure_dir(argv[i])) {
                fprintf(stderr, "chessy: %s requires a writable directory path%s%s\n", arg, i < *argc ? ": " : "", i < *argc ? argv[i] : "");
                return 0;
            }
            snprintf(log_dir, sizeof log_dir, "%s", argv[i]);
            continue;
        } else if (!strcmp(arg, "-compact-log") || !strcmp(arg, "--compact-log")) {
            if (++i >= *argc || !argv[i][0] || !ensure_dir(argv[i])) {
                fprintf(stderr, "chessy: %s requires a writable directory path%s%s\n", arg, i < *argc ? ": " : "", i < *argc ? argv[i] : "");
                return 0;
            }
            snprintf(compact_log_dir, sizeof compact_log_dir, "%s", argv[i]);
            continue;
        } else if (!strcmp(arg, "--fa-squeeze")) {
            fa_squeeze = 1;
            if (!fa_paths) fa_paths = 8;      /* the squeeze needs the path lists */
            continue;
        } else if (!strcmp(arg, "--no-fa-squeeze")) {
            fa_squeeze = 0;
            continue;
        } else if (!strcmp(arg, "--forest-bin")) {
            pe_use_bin = 1;
            continue;
        } else if (!strcmp(arg, "--fa-search")) {
            fa_search = 1;
            continue;
        } else if (!strcmp(arg, "--no-sub-prefix")) {
            sub_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--no-fusion")) {
            fusion_enabled = 0;
            continue;
        } else if (!strcmp(arg, "--threads")) {
            if (++i >= *argc || !parse_depth_value(argv[i], &threads) || threads < 1) {
                fprintf(stderr, "chessy: --threads requires an integer of 1 or more\n");
                return 0;
            }
            continue;
        } else if (!strncmp(arg, "--threads=", 10)) {
            if (!parse_depth_value(arg + 10, &threads) || threads < 1) {
                fprintf(stderr, "chessy: --threads requires an integer of 1 or more\n");
                return 0;
            }
            continue;
        } else if (!strcmp(arg, "--wall-kick")) {
            if (++i >= *argc || !parse_wall_kick_value(argv[i], &wall_kick)) {
                fprintf(stderr, "chessy: --wall-kick requires a non-negative number\n");
                return 0;
            }
            continue;
        } else if (!strncmp(arg, "--wall-kick=", 12)) {
            if (!parse_wall_kick_value(arg + 12, &wall_kick)) {
                fprintf(stderr, "chessy: --wall-kick requires a non-negative number\n");
                return 0;
            }
            continue;
        } else if (!strcmp(arg, "--prefix-len")) {
            if (++i >= *argc || !parse_prefix_len_value(argv[i], &prefix_len)) {
                fprintf(stderr, "chessy: --prefix-len requires a positive integer (plies)\n");
                return 0;
            }
            continue;
        } else if (!strncmp(arg, "--prefix-len=", 13)) {
            if (!parse_prefix_len_value(arg + 13, &prefix_len)) {
                fprintf(stderr, "chessy: --prefix-len requires a positive integer (plies)\n");
                return 0;
            }
            continue;
        } else if (!strcmp(arg, "--pe-repeat-cost")) {
            if (++i >= *argc || !parse_depth_value(argv[i], &pe_repeat_cost)) {
                fprintf(stderr, "chessy: --pe-repeat-cost requires an integer from 1 to 64\n");
                return 0;
            }
            continue;
        } else if (!strncmp(arg, "--pe-repeat-cost=", 17)) {
            if (!parse_depth_value(arg + 17, &pe_repeat_cost)) {
                fprintf(stderr, "chessy: --pe-repeat-cost requires an integer from 1 to 64\n");
                return 0;
            }
            continue;
        } else if (!strcmp(arg, "--tolerance-ratio")) {
            if (++i >= *argc || !parse_ratio_value(argv[i], &tolerance_ratio)) {
                fprintf(stderr, "chessy: --tolerance-ratio requires a float greater than 0 and at most 1\n");
                return 0;
            }
            continue;
        } else if (!strncmp(arg, "--tolerance-ratio=", 18)) {
            if (!parse_ratio_value(arg + 18, &tolerance_ratio)) {
                fprintf(stderr, "chessy: --tolerance-ratio requires a float greater than 0 and at most 1\n");
                return 0;
            }
            continue;
        } else if (!strcmp(arg, "--depth")) {
            if (++i >= *argc || !parse_depth_value(argv[i], &max_depth)) {
                fprintf(stderr, "chessy: --depth requires an integer from 1 to 64\n");
                return 0;
            }
            depth_cli_set = 1;
            continue;
        } else if (!strncmp(arg, "--depth=", 8)) {
            if (!parse_depth_value(arg + 8, &max_depth)) {
                fprintf(stderr, "chessy: --depth requires an integer from 1 to 64\n");
                return 0;
            }
            depth_cli_set = 1;
            continue;
        } else if (!strcmp(arg, "--atom-on") || !strcmp(arg, "--atom-off")) {
            enabled = !strcmp(arg, "--atom-on");
            if (++i >= *argc) {
                fprintf(stderr, "chessy: %s requires an atom name\n", arg);
                return 0;
            }
            name = argv[i];
            consumed = 1;
        } else if (!strncmp(arg, "--atom-on=", 10)) {
            name = arg + 10;
            enabled = 1;
        } else if (!strncmp(arg, "--atom-off=", 11)) {
            name = arg + 11;
        }
        if (name) {
            int atom = -1;
            for (int j = 0; j < N_ATOMS; j++)
                if (!strcmp(name, NAMES[j])) { atom = j; break; }
            if (atom < 0) {
                fprintf(stderr, "chessy: unknown atom '%s'\n", name);
                return 0;
            }
            atom_enabled[atom] = enabled;
            if (consumed) continue;
        } else if (!strcmp(arg, "--")) {
            for (i++; i < *argc; i++) argv[out++] = argv[i];
            break;
        } else {
            argv[out++] = argv[i];
        }
    }
    *argc = out;
    argv[out] = NULL;
    return 1;
}

/* Parse parameterized ply atoms: ply<N>, ply_more<N>, ply_less<N>. */
static int parse_ply_atom(const char *token, int *kind, int *value) {
    const char *digits;
    if (!strncmp(token, "ply_more<", 9)) { *kind = 1; digits = token + 9; }
    else if (!strncmp(token, "ply_less<", 9)) { *kind = 2; digits = token + 9; }
    else if (!strncmp(token, "ply<", 4)) { *kind = 0; digits = token + 4; }
    else return 0;

    size_t n = strlen(digits);
    if (n < 2 || digits[n - 1] != '>') return -1;
    int v = 0;
    for (size_t i = 0; i + 1 < n; i++) {
        unsigned char c = (unsigned char)digits[i];
        if (c < '0' || c > '9') return -1;
        int d = c - '0';
        if (v > (INT_MAX - d) / 10) return -1;
        v = v * 10 + d;
    }
    *value = v;
    return 1;
}

typedef struct { const char *p; int failed; } InstinctParser;
typedef struct { int count; InstinctClause c[INSTINCT_MAX_CLAUSES]; } InstinctSet;

static void ip_space(InstinctParser *p) { while (*p->p == ' ' || *p->p == '\t' || *p->p == '\r' || *p->p == '\n') p->p++; }
static int clause_merge(InstinctClause *a, const InstinctClause *b) {
    if ((a->yes & b->no) || (a->no & b->yes)) return 0;
    a->yes |= b->yes; a->no |= b->no;
    if (b->ply_eq >= 0) { if (a->ply_eq >= 0 && a->ply_eq != b->ply_eq) return 0; a->ply_eq = b->ply_eq; }
    if (b->ply_more > a->ply_more) a->ply_more = b->ply_more;
    if (b->ply_less >= 0 && (a->ply_less < 0 || b->ply_less < a->ply_less)) a->ply_less = b->ply_less;
    if (a->ply_eq >= 0 && ((a->ply_more >= 0 && a->ply_eq <= a->ply_more) || (a->ply_less >= 0 && a->ply_eq >= a->ply_less))) return 0;
    if (a->ply_more >= 0 && a->ply_less >= 0 && (long long)a->ply_more + 1 >= a->ply_less) return 0;
    return 1;
}
static InstinctSet ip_or(InstinctParser *p);
static InstinctSet ip_primary(InstinctParser *p) {
    InstinctSet out = {0}; ip_space(p);
    if (*p->p == '(') { p->p++; out = ip_or(p); ip_space(p); if (*p->p != ')') p->failed = 1; else p->p++; return out; }
    int neg = 0; if (*p->p == '!') { neg = 1; p->p++; }
    const char *begin = p->p;
    while (*p->p && *p->p != ' ' && *p->p != '\t' && *p->p != '\r' && *p->p != '\n' && *p->p != '(' && *p->p != ')' && *p->p != '/') p->p++;
    size_t n = (size_t)(p->p - begin);
    if (!n || n >= 96) { p->failed = 1; return out; }
    char token[96]; memcpy(token, begin, n); token[n] = 0;
    InstinctClause c = {.ply_eq=-1,.ply_more=-1,.ply_less=-1};
    int kind=-1, value=-1, is_ply=parse_ply_atom(token,&kind,&value);
    if (is_ply < 0 || (neg && is_ply)) { p->failed=1; return out; }
    if (is_ply) { if (kind==0) c.ply_eq=value; else if (kind==1) c.ply_more=value; else c.ply_less=value; }
    else { int atom=-1; for(int i=0;i<N_INPUT;i++) if(!strcasecmp(token,NAMES[i])) {atom=i;break;}
        if(atom<0) {p->failed=1;return out;} uint64_t bit=UINT64_C(1)<<atom; if(neg)c.no=bit;else c.yes=bit; }
    out.count=1; out.c[0]=c; return out;
}
static InstinctSet ip_unary(InstinctParser *p) { ip_space(p); if (*p->p=='(' || *p->p=='!') return ip_primary(p); return ip_primary(p); }
static int ip_take(InstinctParser *p, const char *op) { ip_space(p); size_t n=strlen(op); if(!strncmp(p->p,op,n)){p->p+=n;return 1;} return 0; }
static InstinctSet ip_and(InstinctParser *p) {
    InstinctSet left=ip_unary(p);
    while(!p->failed && ip_take(p,"/\\")) { InstinctSet right=ip_unary(p), merged={0};
        for(int i=0;i<left.count;i++) for(int j=0;j<right.count;j++) { if(merged.count>=INSTINCT_MAX_CLAUSES){p->failed=1;break;} InstinctClause c=left.c[i]; if(clause_merge(&c,&right.c[j])) merged.c[merged.count++]=c; }
        left=merged;
    } return left;
}
static InstinctSet ip_or(InstinctParser *p) {
    InstinctSet left=ip_and(p);
    while(!p->failed && ip_take(p,"\\/")) { InstinctSet right=ip_and(p); if(left.count+right.count>INSTINCT_MAX_CLAUSES){p->failed=1;break;} for(int j=0;j<right.count;j++) left.c[left.count++]=right.c[j]; }
    return left;
}
static int parse_instinct_expr(char *expr, InstinctRule *rule) {
    InstinctParser p={.p=expr,.failed=0}; InstinctSet set=ip_or(&p); ip_space(&p);
    if(p.failed || !set.count || *p.p) return 0;
    rule->count=set.count; memcpy(rule->clauses,set.c,(size_t)set.count*sizeof set.c[0]); return 1;
}

static int instinct_file_load(const char *path, InstinctRule *rule) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "chessy: cannot read instinct '%s'\n", path);
        return 0;
    }
    char line[256];
    int found = 0, lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#' || !strncmp(p, "```", 3)) continue;
        if (!strchr(p, '\n') && !feof(f)) {
            fprintf(stderr, "chessy: instinct line too long at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
        if (found || !parse_instinct_expr(p, rule)) {
            fprintf(stderr, "chessy: invalid instinct expression at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
        found = 1;
    }
    if (ferror(f)) {
        fprintf(stderr, "chessy: error reading instinct '%s'\n", path);
        fclose(f);
        return 0;
    }
    fclose(f);
    if (!found) {
        fprintf(stderr, "chessy: empty instinct '%s'\n", path);
        return 0;
    }
    return 1;
}

static int instincts_load(void) {
    for (int i = 0; i < N_INSTINCT; i++)
        if (!instinct_file_load(INSTINCT_FILE[i], &instinct_rules[i])) return 0;

    for (int i = 0; i < N_INPUT; i++) {
        char name[64];
        size_t n = 0;
        for (const char *p = NAMES[i]; *p && n + 1 < sizeof name; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '_') name[n++] = '_';
            else if (c >= 'A' && c <= 'Z') name[n++] = (char)(c - 'A' + 'a');
            else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) name[n++] = (char)c;
            else name[n++] = '-';
        }
        name[n] = '\0';
        snprintf(INSTINCT_FILE[N_INSTINCT + i], sizeof INSTINCT_FILE[0],
                 "kaa/instincts/atoms/%02d-%s.md", i, name);
        if (!instinct_file_load(INSTINCT_FILE[N_INSTINCT + i], &atom_instinct_rules[i])) return 0;
    }
    instincts_loaded = 1;
    return 1;
}

static int position_ply(const Pos *p) {
    /* Absolute half-move index: initial White-to-move position is ply 0. */
    long long ply_index = ((long long)p->full - 1) * 2 + p->side;
    return ply_index > INT_MAX ? INT_MAX : (ply_index < 0 ? 0 : (int)ply_index);
}

static int instinct_rule_matches(const InstinctRule *r, const int observations[N_INPUT], int current_ply) {
    for (int k=0; k<r->count; k++) {
        const InstinctClause *c=&r->clauses[k];
        if (c->ply_eq >= 0 && current_ply != c->ply_eq) continue;
        if (c->ply_more >= 0 && current_ply <= c->ply_more) continue;
        if (c->ply_less >= 0 && current_ply >= c->ply_less) continue;
        int ok=1;
        for (int i=0; i<N_INPUT; i++) { uint64_t bit=UINT64_C(1)<<i; int active=atom_enabled[i] && observations[i];
            if ((c->yes & bit) && !active) {ok=0;break;} if ((c->no & bit) && active) {ok=0;break;} }
        if(ok) return 1;
    }
    return 0;
}

static int instinct_matches(int instinct, const int observations[N_INPUT], int current_ply) {
    if (!instincts_loaded || instinct < 0 || instinct >= N_INSTINCT) return 0;
    return instinct_rule_matches(&instinct_rules[instinct], observations, current_ply);
}

static int atom_instinct_matches(int atom, const int observations[N_INPUT], int current_ply) {
    if (!instincts_loaded || atom < 0 || atom >= N_INPUT) return 0;
    return instinct_rule_matches(&atom_instinct_rules[atom], observations, current_ply);
}

static const int VAL[7] = {0, 100, 320, 330, 500, 900, 0};
static int trace;                      /* ./chessy why: print the decision path; off while voter workers run */
static FILE *trace_fp;                 /* -log: trace destination while logging a decision (NULL -> stdout) */
static FILE *tout(void) { return trace_fp ? trace_fp : stdout; }
#define tprintf(...) fprintf(tout(), __VA_ARGS__)
static int fatal_cur = 0, fatal_env = 0;   /* fatal_move_checker on/off ($CHESSY_FATAL) */
static int threat_cur = 0, threat_env = 0;  /* mate_threat_checker on/off ($CHESSY_THREAT) */
static int ap_cur = 10, ap_env = 10;          /* AP/PKT instincts are active by default */
static int poc_cur = 0, poc_env = 0;            /* Poc weight in the ranking (0 = rule off); poc_env = configured ($CHESSY_POC) */
static int ms_cur = 1, ms_env = 1;              /* mutual support optimization (0 = off); ms_env = configured ($CHESSY_MUTUAL) */
static int ms_a = 2000, ms_b = 3000;            /* alpha: reward per new protection relation; beta: extra penalty per broken one ($CHESSY_MUTUAL_A/_B) */
static int am_cur = 1, am_env = 1;              /* action map: per-mover kill/block priorities (0 = off); am_env = configured ($CHESSY_ACTIONMAP) */

/* ---------- bootstrap knowledge from kaa ---------- */
static int seed(Co *co) {
    co_init(co);
    for (int i = 0; i < N_ATOMS; i++) co_atom(co, NAMES[i]);   /* fixed atom ids */
    const char *path = getenv("KAA_RULES");
    if (!path) path = "kaa/seed.rules";
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "chessy: cannot read kaa rules '%s'\n", path);
        return 0;
    }

    char line[256], module[32], rule[192];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
        if (!strchr(p, '\n') && !feof(f)) {
            fprintf(stderr, "chessy: kaa rule line too long at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
        p[strcspn(p, "\r\n")] = 0;
        if (sscanf(p, "%31s %191[^\n]", module, rule) != 2) {
            fprintf(stderr, "chessy: invalid kaa rule at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
        int mod = -1;
        for (int i = 0; i < N_MOD; i++) if (!strcmp(module, MODNAMES[i])) { mod = i; break; }
        if (mod < 0) {
            fprintf(stderr, "chessy: unknown kaa module '%s' at %s:%d\n", module, path, lineno);
            fclose(f);
            return 0;
        }
        char check[sizeof rule];
        snprintf(check, sizeof check, "%s", rule);
        int literals = 0, valid = 1;
        for (char *token = strtok(check, " \t"); token; token = strtok(NULL, " \t")) {
            if (++literals > 3) { valid = 0; break; }
            if (*token == '-') token++;
            if (token[0] == 'e' && token[1] == ':') token += 2;
            if (co_find(co, token) < 0) { valid = 0; break; }
        }
        if (!valid || !literals) {
            fprintf(stderr, "chessy: invalid atom clause at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
        if (co->nrules >= CO_MAXRULE) {
            fprintf(stderr, "chessy: too many kaa rules in '%s'\n", path);
            fclose(f);
            return 0;
        }
        int before = co->nrules;
        co_rule(co, mod, rule);
        if (co->nrules != before + 1) {
            fprintf(stderr, "chessy: failed to load kaa rule at %s:%d\n", path, lineno);
            fclose(f);
            return 0;
        }
    }
    if (ferror(f)) {
        fprintf(stderr, "chessy: error reading kaa rules '%s'\n", path);
        fclose(f);
        return 0;
    }
    fclose(f);
    if (!co->nrules) {
        fprintf(stderr, "chessy: no rules found in kaa file '%s'\n", path);
        return 0;
    }
    return 1;
}

/* ---------- context (LCM) ---------- */
typedef struct { int phase, bal; } Ctx;                          /* phase 0/1/2, bal -1/0/+1 */

static int material(const Pos *p, int side) {
    int m = 0;
    for (int i = 0; i < 64; i++) if (p->sq[i] && PCOL(p->sq[i]) == side) m += VAL[PTYPE(p->sq[i])];
    return m;
}
static int nonpawn(const Pos *p) {
    int m = 0;
    for (int i = 0; i < 64; i++) { int t = PTYPE(p->sq[i]); if (t >= KNIGHT && t <= QUEEN) m += VAL[t]; }
    return m;
}

static Ctx set_context(Co *co, const Pos *p) {
    Ctx c;
    int total = nonpawn(p), bal = material(p, p->side) - material(p, p->side ^ 1);
    c.phase = total <= 3000 ? 2 : (p->full <= 10 ? 0 : 1);
    c.bal = bal >= 200 ? 1 : (bal <= -200 ? -1 : 0);
    co_reset(co);
    for (int i = 0; i < N_ATOMS; i++) co->mask[i].on = atom_enabled[i];
    co->module_on[M_CORE] = 1;
    co->module_on[c.phase == 0 ? M_OPENING : c.phase == 1 ? M_MIDDLE : M_ENDGAME] = 1;
    co->module_on[c.bal < 0 ? M_DRAW_SEEK : M_DRAW_AVOID] = 1;
    co->module_on[M_TRADES] = c.bal != 0;
    co->module_on[M_COHESION] = c.phase < 2;
    co->module_on[M_MEMORY] = 1;
    co->module_on[M_STATS] = 1;
    co->module_on[M_AP] = ap_cur > 0;
    co->module_on[M_PKT] = ap_cur > 0;
    co->module_on[M_POC] = poc_cur > 0;
    co->module_on[M_GUARD] = fatal_cur > 0;
    co->module_on[M_THREAT] = threat_cur > 0;
    if (c.bal < 0) co->mask[A_TRADE].flip = 1;                   /* behind: trading reads reversed */
    return c;
}

/* ---------- statistics of pieces and their support (learned from logged games, incl. replay branches) ----------
 * MS[type][support][phase]: how the mover's game ended, by piece type moved, net support of its destination
 *   (defenders - attackers: <=-1, 0, 1, >=2) and phase. "good moves with the best support".
 * CS[type][defenders]: a piece of this type was captured; with 0/1/2+ defenders, was the position kept
 *   (material after the reply no worse than -50 for the side that lost the piece)?
 * Both are rebuilt from the log at startup; the decision that replay found to matter counts 1 + lesson_w. */
static int lesson_w = 5;          /* learning coefficient: extra weight of a lesson (blamed move, replay branch) */
static struct { uint32_t n, pts2; } MS[7][4][3];
static struct { uint32_t n, kept, pts2; } CS[7][3];
static int ps_n = 300, ps_margin = 6, ps_keep = 40;     /* min cell size, score margin (%), keep-rate floor (%) */

static int count_att(const Pos *p, int sq, int color) {
    int c = 0;
    for (int i = 0; i < 64; i++) {
        int pc = p->sq[i]; if (!pc || PCOL(pc) != color || i == sq) continue;
        int t = PTYPE(pc), dr = (sq >> 3) - (i >> 3), df = (sq & 7) - (i & 7), adr = abs(dr), adf = abs(df);
        if (t == PAWN) { if (adf == 1 && dr == (color == WHITE ? 1 : -1)) c++; }
        else if (t == KNIGHT) { if ((adr == 1 && adf == 2) || (adr == 2 && adf == 1)) c++; }
        else if (t == KING) { if (adr <= 1 && adf <= 1) c++; }
        else {
            int diag = adr == adf, orth = dr == 0 || df == 0;
            if (!((t == BISHOP && diag) || (t == ROOK && orth) || (t == QUEEN && (diag || orth)))) continue;
            int sr = (dr > 0) - (dr < 0), sf = (df > 0) - (df < 0), rr = (i >> 3) + sr, ff = (i & 7) + sf, clear = 1;
            while (rr != (sq >> 3) || ff != (sq & 7)) { if (p->sq[rr * 8 + ff]) { clear = 0; break; } rr += sr; ff += sf; }
            c += clear;
        }
    }
    return c;
}
/* AL evaluates every legal capture continuation on the candidate's destination.
 * It is deliberately a one-square exchange tree, not a general search. A line
 * qualifies only if one of our captures is a fair exchange (same piece class,
 * with bishop/knight interchangeable), or the line ends in checkmate. A check
 * without one of those outcomes is never sufficient. Among qualifying lines,
 * retain the smallest material sacrifice. */
typedef struct { int found, loss, heavy_ply; } ALResult;

/* A heavy piece for the AL urgency rule: queen, rook, bishop or knight.
 * A captured king cannot occur in legal play; the exclusion is defensive. */
static int is_heavy(int victim) { return victim >= KNIGHT && victim < KING; }

static int fair_capture_types(int attacker, int victim) {
    return attacker == victim ||
           ((attacker == BISHOP || attacker == KNIGHT) &&
            (victim == BISHOP || victim == KNIGHT));
}

static int capture_value(const Pos *p, Move m) {
    int from = MFROM(m), to = MTO(m), victim = PTYPE(p->sq[to]);
    int attacker = PTYPE(p->sq[from]), promo = MPROMO(m);
    if (attacker == PAWN && !p->sq[to] && (from & 7) != (to & 7))
        victim = PAWN; /* en passant */
    return VAL[victim] + (promo ? VAL[promo] - VAL[PAWN] : 0);
}

static void al_exchange_walk(const Pos *p, int target, int root_side,
                             int material_delta, int fair_seen, int ply, int line_heavy_ply, ALResult *best) {
    Move moves[256];
    int n = gen_legal(p, moves), captures = 0;
    for (int i = 0; i < n; i++) {
        Move m = moves[i];
        int from = MFROM(m), to = MTO(m);
        if (to != target || !p->sq[to] || PCOL(p->sq[to]) == p->side)
            continue;
        captures++;
        int attacker = PTYPE(p->sq[from]);
        int victim = PTYPE(p->sq[to]);
        int next_heavy_ply = line_heavy_ply;
        if (p->side == root_side && is_heavy(victim) && ply < next_heavy_ply)
            next_heavy_ply = ply;
        int fair = atom_enabled[A_FAIR_EXCHANGE] && p->side == root_side &&
                   fair_capture_types(attacker, victim);
        int delta = material_delta + (p->side == root_side ? 1 : -1) * capture_value(p, m);
        Pos next = make_move(p, m);
        Move replies[256];
        int nr = gen_legal(&next, replies);
        int mate = atom_enabled[A_MATE] && nr == 0 && in_check(&next, next.side);
        if (mate) {
            /* Mate overrides any material loss on this exchange line. */
            best->found = 1;
            best->loss = 0;
            if (next_heavy_ply < best->heavy_ply) best->heavy_ply = next_heavy_ply;
            continue;
        }
        al_exchange_walk(&next, target, root_side, delta, fair_seen || fair,
                         ply + 1, next_heavy_ply, best);
    }
    if (!captures && fair_seen) {
        int loss = material_delta < 0 ? -material_delta : 0;
        if (!best->found || loss < best->loss) {
            best->found = 1;
            best->loss = loss;
        }
        if (line_heavy_ply < best->heavy_ply) best->heavy_ply = line_heavy_ply;
    }
}

static ALResult al_exchange(const Pos *before, Move candidate, int root_side) {
    ALResult result = {0, INT_MAX, INT_MAX};
    int target = MTO(candidate);
    Pos after = make_move(before, candidate);
    int initial_delta = capture_value(before, candidate);
    int attacker = PTYPE(before->sq[MFROM(candidate)]);
    int victim = PTYPE(before->sq[target]);
    int fair = victim && fair_capture_types(attacker, victim);
    if (is_heavy(victim)) result.heavy_ply = 0; /* the candidate itself takes a heavy piece (Q/R/B/N) */
    Move replies[256];
    int nr = gen_legal(&after, replies);
    if (atom_enabled[A_MATE] && nr == 0 && in_check(&after, after.side)) {
        result.found = 1; /* the candidate itself is mate */
        result.loss = 0;
        return result;
    }
    al_exchange_walk(&after, target, root_side, initial_delta, fair, 1, result.heavy_ply, &result);
    return result;
}

/* Geometric ray reach of one side's sliders: for every rook, bishop and
 * queen, the number of squares each ray sees, counting the first occupied
 * square. A pawn move that raises this total opens lines for the heavy
 * pieces behind it. */
static int slider_reach(const Pos *p, int side) {
    static const int DIRS[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
    int total = 0;
    for (int i = 0; i < 64; i++) {
        int pc = p->sq[i];
        if (!pc || PCOL(pc) != side) continue;
        int t = PTYPE(pc);
        if (t != BISHOP && t != ROOK && t != QUEEN) continue;
        for (int d = 0; d < 8; d++) {
            if ((t == BISHOP && d < 4) || (t == ROOK && d >= 4)) continue;   /* bishops: diagonals, rooks: ranks/files */
            int r = (i >> 3) + DIRS[d][0], f = (i & 7) + DIRS[d][1];
            while (r >= 0 && r < 8 && f >= 0 && f < 8) {
                total++;
                if (p->sq[r * 8 + f]) break;
                r += DIRS[d][0]; f += DIRS[d][1];
            }
        }
    }
    return total;
}

static int support_bucket(const Pos *after, int to, int mover) {
    int net = count_att(after, to, mover) - count_att(after, to, mover ^ 1);
    return net <= -1 ? 0 : net == 0 ? 1 : net == 1 ? 2 : 3;
}
static int phase_of(const Pos *p) { return nonpawn(p) <= 3000 ? 2 : (p->full <= 10 ? 0 : 1); }

static void stats_learn(const Move *mv, int nm, int res2, int branch) {
    if (res2 < 0) return;
    Pos p; pos_from_fen(&p, START_FEN);
    int pend = 0, p_victim = 0, p_db = 0, p_side = 0, p_before = 0;
    for (int i = 0; i < nm; i++) {
        int s = i & 1, from = MFROM(mv[i]), to = MTO(mv[i]);
        Pos a = make_move(&p, mv[i]);
        if (pend) {                                           /* the reply to a capture: was the position kept? */
            int bal = material(&a, p_side) - material(&a, p_side ^ 1);
            int vres = p_side == WHITE ? res2 : 2 - res2;
            CS[p_victim][p_db].n++; CS[p_victim][p_db].pts2 += (uint32_t)vres;
            if (bal - p_before >= -50) CS[p_victim][p_db].kept++;
            pend = 0;
        }
        int t = PTYPE(p.sq[from]), victim = PTYPE(p.sq[to]);
        if (t == PAWN && !p.sq[to] && (from & 7) != (to & 7)) victim = PAWN;
        uint32_t w = (uint32_t)(i == branch ? 1 + lesson_w : 1);
        int mres = s == WHITE ? res2 : 2 - res2;
        int ph = phase_of(&p), b = support_bucket(&a, to, s);
        MS[t][b][ph].n += w; MS[t][b][ph].pts2 += w * (uint32_t)mres;
        if (victim) {
            int d = count_att(&a, to, s ^ 1);
            pend = 1; p_victim = victim; p_db = d > 2 ? 2 : d; p_side = s ^ 1;
            p_before = material(&p, s ^ 1) - material(&p, s);
        }
        p = a;
    }
}

static void print_stats(void) {
    const char *TN[] = {"", "pawn", "knight", "bishop", "rook", "queen", "king"};
    printf("moves: piece x support of destination (defenders - attackers) -> mover's score %%, games-weighted n\n");
    printf("%-7s %18s %18s %18s %18s\n", "", "support<=-1", "support 0", "support 1", "support>=2");
    for (int t = 1; t <= 6; t++) {
        printf("%-7s", TN[t]);
        for (int b = 0; b < 4; b++) {
            uint64_t n = 0, pts = 0;
            for (int ph = 0; ph < 3; ph++) { n += MS[t][b][ph].n; pts += MS[t][b][ph].pts2; }
            if (n) printf(" %9.1f%% n=%-7llu", 50.0 * pts / n, (unsigned long long)n); else printf(" %18s", "-");
        }
        printf("\n");
    }
    printf("\npiece captured: position kept (material after reply no worse than -100), by defenders of the piece\n");
    printf("%-7s %18s %18s %18s\n", "", "0 defenders", "1 defender", "2+ defenders");
    for (int t = 1; t <= 5; t++) {
        printf("%-7s", TN[t]);
        for (int d = 0; d < 3; d++)
            if (CS[t][d].n) printf(" %9.1f%% n=%-7u", 100.0 * CS[t][d].kept / CS[t][d].n, CS[t][d].n); else printf(" %18s", "-");
        printf("\n");
    }
}

/* ---------- prefix book: the stable (good enough) moves of a game, grown by replay ----------
 * book[position] = the stable move there, with n playouts and the mover's points (x2). A move is stable while its
 * cumulative score, over every playout that went through it (also those started deeper in the line), stays
 * good enough; otherwise it is demoted and the position is explored again. File $CHESSY_BOOK (default chessy.book):
 *   B <hash> <move> <n> <pts2>   committed / updated      D <hash> <move>   demoted (last line wins) */
typedef struct { uint64_t h; Move m; uint32_t n, pts2; uint8_t used, stable; } BookE;
#define BOOK_SIZE (1u << 16)
#define DEM_MAX 16384
static BookE book_tab[BOOK_SIZE];
static uint64_t dem[DEM_MAX]; static int ndem;
static int book_on = 1;
static long book_hits;

static const char *book_path(void) {
    const char *e = getenv("CHESSY_BOOK");
    if (!e) return "chessy.book";
    return strcmp(e, "none") ? e : NULL;
}
static uint64_t dkey(uint64_t h, Move m) { return h ^ ((uint64_t)(m + 1) * 0x9E3779B97F4A7C15ULL); }
static int is_demoted(uint64_t h, Move m) { for (int i = 0; i < ndem; i++) if (dem[i] == dkey(h, m)) return 1; return 0; }
static BookE *book_slot(uint64_t h, int create) {
    uint32_t i = (uint32_t)(h ^ (h >> 32)) & (BOOK_SIZE - 1);
    for (uint32_t k = 0; k < BOOK_SIZE; k++, i = (i + 1) & (BOOK_SIZE - 1)) {
        if (!book_tab[i].used) { if (!create) return NULL; book_tab[i].used = 1; book_tab[i].h = h; return &book_tab[i]; }
        if (book_tab[i].h == h) return &book_tab[i];
    }
    return NULL;
}
static long book_count(void) { long c = 0; for (uint32_t i = 0; i < BOOK_SIZE; i++) c += book_tab[i].used && book_tab[i].stable; return c; }
static void book_put(uint64_t h, Move m, uint32_t n, uint32_t pts2, int write) {
    BookE *e = book_slot(h, 1); if (!e) return;
    e->m = m; e->n = n; e->pts2 = pts2; e->stable = 1;
    const char *path = book_path();
    if (write && path) { FILE *f = fopen(path, "a"); if (f) { char b[8]; move_to_str(m, b); fprintf(f, "B %llx %s %u %u\n", (unsigned long long)h, b, n, pts2); fclose(f); } }
}
static void book_demote(uint64_t h, Move m) {
    BookE *e = book_slot(h, 0); if (e && e->m == m) e->stable = 0;
    if (ndem < DEM_MAX && !is_demoted(h, m)) dem[ndem++] = dkey(h, m);
    const char *path = book_path();
    if (path) { FILE *f = fopen(path, "a"); if (f) { char b[8]; move_to_str(m, b); fprintf(f, "D %llx %s\n", (unsigned long long)h, b); fclose(f); } }
}
static void book_load(void) {
    const char *path = book_path(); if (!path) return;
    FILE *f = fopen(path, "r"); if (!f) return;
    char line[128], mvs[16]; unsigned long long h; unsigned n, pts;
    /* a move string is turned into a Move by matching against the legal moves of the position it belongs to: the
     * position is unknown here, so the string is parsed directly (from/to/promo) */
    while (fgets(line, sizeof line, f)) {
        int isb = line[0] == 'B';
        if (!isb && line[0] != 'D') continue;
        if (isb ? sscanf(line + 2, "%llx %15s %u %u", &h, mvs, &n, &pts) != 4 : sscanf(line + 2, "%llx %15s", &h, mvs) != 2) continue;
        int from = (mvs[0] - 'a') + 8 * (mvs[1] - '1'), to = (mvs[2] - 'a') + 8 * (mvs[3] - '1'), pr = 0;
        if (mvs[4]) pr = mvs[4] == 'n' ? KNIGHT : mvs[4] == 'b' ? BISHOP : mvs[4] == 'r' ? ROOK : QUEEN;
        Move m = MV(from, to, pr);
        if (isb) book_put(h, m, n, pts, 0);
        else { BookE *e = book_slot(h, 0); if (e && e->m == m) e->stable = 0; if (ndem < DEM_MAX && !is_demoted(h, m)) dem[ndem++] = dkey(h, m); }
    }
    fclose(f);
}

/* ---------- raw data: game memory ----------
 * A game log (one line per game: result, then UCI moves) is the raw data. At startup it is replayed
 * into per-position counts n and points (win 2 / draw 1 / loss 0, white's view). The counts become
 * observations of MEMGOOD / MEMBAD. File: $CHESSY_MEM (default chessy.games, "none" disables). */
typedef struct { uint64_t h; uint32_t n, pts2; } MemE;
#define MEM_SIZE (1u << 22)          /* 4M positions x 16 bytes; no new entries above 70% load */
static MemE *mem_tab; static long mem_games, mem_decided, mem_pos;
static int mem_on = 1;            /* arena: the memoryless side runs with this off */
static int mem_minn = 5;          /* counting layer "how": below n games a remembered result is not trusted ($CHESSY_MINN) */

static const char *mem_path(void) {
    if (getenv("CHESSY_RECORDING_DIR")) return NULL;
    const char *e = getenv("CHESSY_MEM");
    if (!e) return "chessy.games";
    return strcmp(e, "none") ? e : NULL;
}
static MemE *mem_slot(uint64_t h, int create) {
    if (!mem_tab) mem_tab = calloc(MEM_SIZE, sizeof(MemE));
    uint32_t i = (uint32_t)(h ^ (h >> 32)) & (MEM_SIZE - 1);
    for (uint32_t k = 0; k < MEM_SIZE; k++, i = (i + 1) & (MEM_SIZE - 1)) {
        if (!mem_tab[i].h) {
            if (!create || mem_pos >= (long)(MEM_SIZE / 10 * 7)) return NULL;
            mem_tab[i].h = h; mem_pos++; return &mem_tab[i];
        }
        if (mem_tab[i].h == h) return &mem_tab[i];
    }
    return NULL;
}
/* the loser's move that started the collapse: last own move before material fell for good, or before the mate */
static int critical_ply(const Move *mv, int nm, int res2) {
    if (res2 != 0 && res2 != 2) return -1;
    int loser = res2 == 0 ? WHITE : BLACK, t = -1;
    Pos p; pos_from_fen(&p, START_FEN);
    for (int i = 0; i < nm; i++) {
        p = make_move(&p, mv[i]);
        if (material(&p, loser) - material(&p, loser ^ 1) >= -100) t = i;
    }
    int c = t + 1;
    if (c >= nm) c = nm - 1;
    for (int i = c; i >= 0; i--) if ((i & 1) == loser) return i;       /* ply i: even = white, odd = black */
    return -1;
}
/* learn from a decided game. Every position counts 1; the position after ply `branch` (the decision that
 * counterfactual replay found to matter: the original move and its alternatives) counts 1 + lesson_w. */
static void mem_learn(const Move *mv, int nm, int res2, int branch) {
    if (res2 < 0) return;
    stats_learn(mv, nm, res2, branch);
    int w[1024] = {0};
    for (int i = 0; i < nm; i++) w[i] = 1;
    if (branch >= 0 && branch < nm) w[branch] += lesson_w;
    Pos p; pos_from_fen(&p, START_FEN);
    for (int i = 0; i < nm; i++) {
        p = make_move(&p, mv[i]);
        MemE *e = mem_slot(pos_hash(&p), 1);
        if (e) { e->n += (uint32_t)w[i]; e->pts2 += (uint32_t)(w[i] * res2); }
    }
    mem_decided++;
}
static const char *res_str(int r) { return r == 2 ? "1-0" : r == 0 ? "0-1" : r == 1 ? "1/2" : "*"; }
static void mem_save(const Move *mv, int nm, int res2, int branch) {
    const char *record_dir = getenv("CHESSY_RECORDING_DIR");
    const char *path;
    char separate[4096];
    if (record_dir) {
        const char *game_id = getenv("CHESSY_GAME_ID");
        char safe[128];
        int n = 0;
        if (game_id) {
            for (const unsigned char *p = (const unsigned char *)game_id; *p && n < 127; p++) {
                if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')
                    safe[n++] = (char)*p;
            }
        }
        safe[n] = 0;
        if (!n) snprintf(safe, sizeof safe, "game-%ld", (long)time(NULL));
        snprintf(separate, sizeof separate, "%s/%s.game", record_dir, safe);
        path = separate;
    } else {
        path = mem_path();
        if (!path) return;
    }
    FILE *f = fopen(path, "a"); if (!f) return;
    fprintf(f, "%s", res_str(res2));
    if (branch >= 0) fprintf(f, " @%d", branch);
    const char *game_color = getenv("CHESSY_GAME_COLOR");
    if (game_color && (!strcmp(game_color, "white") || !strcmp(game_color, "black")))
        fprintf(f, " @chessy=%s", game_color);
    for (int i = 0; i < nm; i++) { char b[8]; move_to_str(mv[i], b); fprintf(f, " %s", b); }
    fputc('\n', f); fclose(f);
}
/* ---------- multithreaded game replay: lines are independent, learning stays ordered ---------- */
typedef struct { Move mv[1024]; int nm, res, branch, ok; } MemLine;
typedef struct { char **lines; int n, first, step; MemLine *out; } MemWorker;

static void *mem_worker(void *arg) {
    MemWorker *w = arg;
    for (int i = w->first; i < w->n; i += w->step) {
        MemLine *L = &w->out[i];
        L->nm = 0; L->ok = 1; L->branch = -1;
        char *t = strtok(w->lines[i], " \n"); if (!t) { L->ok = 0; continue; }
        L->res = !strcmp(t, "1-0") ? 2 : !strcmp(t, "0-1") ? 0 : !strcmp(t, "1/2") ? 1 : -1;
        Pos p; pos_from_fen(&p, START_FEN);
        for (t = strtok(NULL, " \n"); t && L->nm < 1024; t = strtok(NULL, " \n")) {
            if (*t == '@') {
                if (t[1] >= '0' && t[1] <= '9') L->branch = atoi(t + 1);
                continue;
            }
            Move m = str_to_move(&p, t); if (!m) { L->ok = 0; break; }
            p = make_move(&p, m); L->mv[L->nm++] = m;
        }
    }
    return NULL;
}

static void mem_load(void) {
    const char *record_dir = getenv("CHESSY_RECORDING_DIR");
    const char *path = mem_path();
    DIR *dir = record_dir ? opendir(record_dir) : NULL;
    FILE *f = NULL;
    struct dirent *entry;
    char line[32768];
    /* gather every game line first so the replay can be dealt out to workers */
    int nlines = 0, cap = 4096;
    char **lines = malloc(sizeof(char *) * (size_t)cap);
    if (!lines) return;
    do {
        if (dir) {
            entry = readdir(dir);
            while (entry && (entry->d_name[0] == '.' || !strstr(entry->d_name, ".game")))
                entry = readdir(dir);
            if (!entry) break;
            char file[4096];
            snprintf(file, sizeof file, "%s/%s", record_dir, entry->d_name);
            f = fopen(file, "r");
            if (!f) continue;
        } else {
            if (!path) break;
            f = fopen(path, "r");
            if (!f) break;
        }
        while (fgets(line, sizeof line, f)) {
            if (nlines == cap) {
                cap *= 2;
                char **nl = realloc(lines, sizeof(char *) * (size_t)cap);
                if (!nl) break;
                lines = nl;
            }
            lines[nlines++] = strdup(line);
        }
        fclose(f);
    } while (dir);
    if (dir) closedir(dir);
    MemLine *out = calloc((size_t)(nlines ? nlines : 1), sizeof(MemLine));
    if (!out) { for (int i = 0; i < nlines; i++) free(lines[i]); free(lines); return; }
    if (threads > 1 && nlines > 1) {
        pthread_t tid[64]; MemWorker w[64];
        int nt = threads < 64 ? threads : 64;
        for (int t = 0; t < nt; t++) {
            w[t] = (MemWorker){ lines, nlines, t, nt, out };
            if (pthread_create(&tid[t], NULL, mem_worker, &w[t]) != 0) mem_worker(&w[t]);
        }
        for (int t = 0; t < nt; t++) pthread_join(tid[t], NULL);
    } else {
        MemWorker w = { lines, nlines, 0, 1, out };
        mem_worker(&w);
    }
    for (int i = 0; i < nlines; i++) {                             /* learning is applied in file order */
        if (!out[i].ok) continue;
        mem_games++; mem_learn(out[i].mv, out[i].nm, out[i].res, out[i].branch);
        free(lines[i]);
    }
    free(out);
    free(lines);
}

/* ---------- rule 1 support: steps to attack the center (empty board) ---------- */
static int STEPS[7][64];
static int shape_ok(int t, int a, int b) {
    int dr = abs((a >> 3) - (b >> 3)), df = abs((a & 7) - (b & 7));
    if (a == b) return 0;
    switch (t) {
        case KNIGHT: return (dr == 1 && df == 2) || (dr == 2 && df == 1);
        case BISHOP: return dr == df;
        case ROOK:   return dr == 0 || df == 0;
        default:     return dr == df || dr == 0 || df == 0;
    }
}
static int hits_center(int t, int sq) {
    static const int C[4] = {27, 28, 35, 36};
    for (int i = 0; i < 4; i++) if (shape_ok(t, sq, C[i])) return 1;
    return 0;
}
static void init_steps(void) {
    for (int t = KNIGHT; t <= QUEEN; t++)
        for (int s = 0; s < 64; s++) {
            int dist[64], q[64], h = 0, tl = 0;
            for (int i = 0; i < 64; i++) dist[i] = -1;
            dist[s] = 0; q[tl++] = s; STEPS[t][s] = 9;
            while (h < tl) {
                int u = q[h++];
                if (hits_center(t, u)) { STEPS[t][s] = dist[u]; break; }
                for (int v = 0; v < 64; v++) if (dist[v] < 0 && shape_ok(t, u, v)) { dist[v] = dist[u] + 1; q[tl++] = v; }
            }
        }
}

/* ---------- rule 2 support: protection among pieces ---------- */
static void cohesion(const Pos *p, int color, int *loose, int *prot) {
    *loose = *prot = 0;
    for (int i = 0; i < 64; i++) {
        int pc = p->sq[i], t = PTYPE(pc);
        if (!pc || PCOL(pc) != color || t < KNIGHT || t > QUEEN) continue;
        if (attacked(p, i, color)) (*prot)++; else (*loose)++;
    }
}

/* ---------- Mutual Support Optimization ----------
 * S(P) counts the directed protection relations between friendly pieces:
 * every pair (defender, defended) where the defender attacks the defended
 * piece's square, so a recapture is geometrically available if that piece
 * is taken.  A mutually protecting pair contributes 2 to S(P).  Sliders
 * defend the first piece on each ray; pawns defend their two forward
 * diagonals; king and knight defend their geometric neighbours.
 *
 * For one candidate move the graph is compared across the move with piece
 * identity (castling moves two pieces; a capture removes an enemy piece,
 * so friendly pieces never disappear):
 *   dS         = S(P_after) - S(P_before)   (new relations minus broken ones)
 *   B_existing  = relations that held before the move and no longer hold
 *   fresh       = relations that did not hold before and hold after
 * Score_support = alpha*dS - beta*B_existing, which orders candidates
 * exactly like alpha*S_after - beta*B_existing because alpha*S_before is
 * constant over the candidates of one position. */
static const int SUP_DR[8] = {1, 1, -1, -1, 1, -1, 0, 0}, SUP_DF[8] = {1, -1, 1, -1, 0, 0, 1, -1};
static const int SUP_NDR[8] = {2, 2, -2, -2, 1, 1, -1, -1}, SUP_NDF[8] = {1, -1, 1, -1, 2, -2, 2, -2};
static const int SUP_KDR[8] = {1, 1, 1, 0, 0, -1, -1, -1}, SUP_KDF[8] = {-1, 0, 1, -1, 1, -1, 0, 1};

/* Mask of friendly pieces the piece on sq protects. */
static uint64_t defend_mask(const Pos *p, int sq) {
    int pc = p->sq[sq];
    if (!pc) return 0;
    int us = PCOL(pc), t = PTYPE(pc), r = sq >> 3, f = sq & 7;
    uint64_t m = 0;
    if (t == PAWN) {
        int dr = us == WHITE ? 1 : -1;
        for (int df = -1; df <= 1; df += 2) {
            int rr = r + dr, ff = f + df;
            if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) {
                int tp = p->sq[rr * 8 + ff];
                if (tp && PCOL(tp) == us) m |= UINT64_C(1) << (rr * 8 + ff);
            }
        }
    } else if (t == KNIGHT || t == KING) {
        const int *dr = t == KNIGHT ? SUP_NDR : SUP_KDR, *df = t == KNIGHT ? SUP_NDF : SUP_KDF;
        for (int i = 0; i < 8; i++) {
            int rr = r + dr[i], ff = f + df[i];
            if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) {
                int tp = p->sq[rr * 8 + ff];
                if (tp && PCOL(tp) == us) m |= UINT64_C(1) << (rr * 8 + ff);
            }
        }
    } else {
        for (int d = 0; d < 8; d++) {
            if ((t == BISHOP && d >= 4) || (t == ROOK && d < 4)) continue;
            int rr = r + SUP_DR[d], ff = f + SUP_DF[d];
            while (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) {
                int tp = p->sq[rr * 8 + ff];
                if (tp) {
                    if (PCOL(tp) == us) m |= UINT64_C(1) << (rr * 8 + ff);
                    break;                                  /* first piece on the ray ends it */
                }
                rr += SUP_DR[d]; ff += SUP_DF[d];
            }
        }
    }
    return m;
}

/* Protection graph: rel[sq] = mask of friendly pieces protected from sq. */
static void support_graph(const Pos *p, int us, uint64_t rel[64]) {
    memset(rel, 0, 64 * sizeof rel[0]);
    for (int sq = 0; sq < 64; sq++) {
        int pc = p->sq[sq];
        if (pc && PCOL(pc) == us) rel[sq] = defend_mask(p, sq);
    }
}

/* Identity of the piece now standing on q: the square it stood on before
 * the move.  Only the mover changes square, except in castling where the
 * rook is pulled to the king's landing side as well. */
static int piece_id_after(const Pos *before, Move m, int q) {
    int from = MFROM(m), to = MTO(m);
    if (q == to) return from;
    if (PTYPE(before->sq[from]) == KING && abs(to - from) == 2) {
        if (to > from && q == to - 1) return to + 1;         /* O-O: rook h-file -> f-file */
        if (to < from && q == to + 1) return to - 2;         /* O-O-O: rook a-file -> d-file */
    }
    return q;
}

/* Rewritten by piece identity, the after-graph uses the same square keys as
 * the before-graph, so both can be compared entry by entry. */
static void support_graph_ids(const Pos *before, const Pos *after, int us, Move m, uint64_t rel[64]) {
    memset(rel, 0, 64 * sizeof rel[0]);
    for (int sq = 0; sq < 64; sq++) {
        int pc = after->sq[sq];
        if (!pc || PCOL(pc) != us) continue;
        uint64_t mask = defend_mask(after, sq), remapped = 0;
        for (int b = 0; b < 64; b++)
            if (mask & (UINT64_C(1) << b)) remapped |= UINT64_C(1) << piece_id_after(before, m, b);
        rel[piece_id_after(before, m, sq)] = remapped;
    }
}

typedef struct { int before, after, delta, broken, fresh; } SupportResult;

static void mutual_support(const Pos *before, const Pos *after, int us, Move m, SupportResult *sp) {
    uint64_t pre[64], post[64];
    support_graph(before, us, pre);
    support_graph_ids(before, after, us, m, post);
    int sb = 0, sa = 0, broken = 0, fresh = 0;
    for (int i = 0; i < 64; i++) {
        sb += __builtin_popcountll(pre[i]);
        sa += __builtin_popcountll(post[i]);
        broken += __builtin_popcountll(pre[i] & ~post[i]);
        fresh += __builtin_popcountll(post[i] & ~pre[i]);
    }
    sp->before = sb; sp->after = sa; sp->delta = sa - sb; sp->broken = broken; sp->fresh = fresh;
}

/* ---------- Assault Potential: geometric choke-point balance ----------
 * Positive AP is a liability for the player being evaluated: own routes blocked
 * minus the opponent's blocked routes.  Slow king/pawn pressure is counted only
 * in pure king-and-pawn endings; it is intentionally absent in opening/middlegame. */
static int knight_attacks_to(const Pos *p, int target, int by) {
    int tr=target>>3, tf=target&7, count=0;
    for(int from=0;from<64;from++) {
        int pc=p->sq[from]; if(!pc || PCOL(pc)!=by || PTYPE(pc)!=KNIGHT) continue;
        int dr=abs(tr-(from>>3)), df=abs(tf-(from&7));
        if((dr==1&&df==2)||(dr==2&&df==1)) count++;
    }
    return count;
}
static long long assault_potential(const Pos *p, int us, int *pkt) {
    *pkt = 0;
    int own = fast_choke_points(p, us);
    int opp = fast_choke_points(p, us ^ 1);
    for (int sq=0;sq<64;sq++) {
        int pc=p->sq[sq];
        if(pc && PCOL(pc)==us && PTYPE(pc)!=KING && knight_attacks_to(p,sq,us^1)) { *pkt=1; break; }
    }
    if (is_king_pawn_endgame(p)) {
        own += slow_choke_points(p, us);
        opp += slow_choke_points(p, us ^ 1);
    }
    return (long long)own - opp;
}

/* ---------- detectors ---------- */
typedef struct { int gain, threat, net, pst, memn, mempct, oppmoves, ourmob, poc, nfatal, fatal_loss, fatal_kind, offense, ic_delta, al_loss, al_heavy_ply, clr_delta, ms_after, ms_delta, ms_broken, ms_fresh, h2_mate, h2_ply; long long ap; int obs[N_INPUT]; } Eval;   /* poc x1000 */

static int cheb(int sq, int tr, int tf) { int dr = abs((sq >> 3) - tr), df = abs((sq & 7) - tf); return dr > df ? dr : df; }
static int center_dist(int sq) {
    int a = cheb(sq, 3, 3), b = cheb(sq, 3, 4), c = cheb(sq, 4, 3), d = cheb(sq, 4, 4);
    int m = a; if (b < m) m = b; if (c < m) m = c; if (d < m) m = d; return m;
}

/* ---------- fatal_move_checker: can the opponent run an offensive on the very next move? ----------
 * Looks at every reply of the opponent in the position after our move. A reply is fatal if it
 *   (1) mates, (2) wins at least FATAL_GAIN by capture (static exchange), or
 *   (3) gives check and every escape still loses at least FATAL_GAIN (royal fork).
 * Also counts the offensive replies (captures and checks): the fewer, the more preventive the position. */
#define FATAL_GAIN 300
typedef struct { int nfatal, loss, kind, offense; } Fatal;                 /* kind: 1 wins material, 2 royal fork, 3 mate in 1 */
static const char *FATALKIND[] = {"-", "wins material", "royal fork (check, then every escape loses material)", "mate in 1"};

/* Geometric attack is not enough to establish a legal recapture: a king may
 * appear to attack the destination while that square is protected by another
 * enemy piece. Use legal move generation for exchange/fatality accounting. */
static int has_legal_capture_on(const Pos *p, int target, int side) {
    Pos turn = *p;
    turn.side = side;
    if (side != p->side) turn.ep = -1;
    Move moves[256];
    int n = gen_legal(&turn, moves);
    for (int i = 0; i < n; i++) {
        if (MTO(moves[i]) == target && turn.sq[target] &&
            PCOL(turn.sq[target]) != side)
            return 1;
    }
    return 0;
}

static int threat_of(const Pos *p, int victim_side) {                      /* best static gain of the side to move */
    Move l[256]; int n = gen_legal(p, l), best = 0;
    for (int i = 0; i < n; i++) {
        int f = MFROM(l[i]), t = MTO(l[i]), pr = MPROMO(l[i]), mt = PTYPE(p->sq[f]), v = PTYPE(p->sq[t]);
        if (mt == PAWN && !p->sq[t] && (f & 7) != (t & 7)) v = PAWN;
        int g = VAL[v] + (pr ? VAL[pr] - 100 : 0);
        if (!g) continue;
        Pos q = make_move(p, l[i]);
        if (has_legal_capture_on(&q, t, victim_side)) g -= VAL[pr ? pr : mt];
        if (g > best) best = g;
    }
    return best;
}

/* Count distinct legal destinations where the opponent can leave a piece without
 * an undefended immediate capture. This is the one-ply approximation of its
 * area for holding position used by Incremental Choking. */
static int hold_area(const Pos *p, int side) {
    Pos turn = *p;
    turn.side = side;
    if (side != p->side) turn.ep = -1;
    Move moves[256];
    int n = gen_legal(&turn, moves), area = 0;
    unsigned char seen[64] = {0};
    for (int i = 0; i < n; i++) {
        int to = MTO(moves[i]);
        if (seen[to]) continue;
        Pos after = make_move(&turn, moves[i]);
        int piece = after.sq[to];
        if (piece && PTYPE(piece) != KING &&
            attacked(&after, to, side ^ 1) && !attacked(&after, to, side))
            continue;
        seen[to] = 1;
        area++;
    }
    return area;
}

static void fatal_move_checker(const Pos *n, const Move *lm, int cnt, int us, Fatal *fi) {
    fi->nfatal = fi->loss = fi->kind = fi->offense = 0;
    for (int i = 0; i < cnt; i++) {
        int f = MFROM(lm[i]), t = MTO(lm[i]), pr = MPROMO(lm[i]), mt = PTYPE(n->sq[f]), v = PTYPE(n->sq[t]);
        if (mt == PAWN && !n->sq[t] && (f & 7) != (t & 7)) v = PAWN;
        int g = VAL[v] + (pr ? VAL[pr] - 100 : 0);
        Pos q = make_move(n, lm[i]);
        int gives_check = in_check(&q, us);
        if (g > 0 || gives_check) fi->offense++;
        int kind = 0, loss = 0;
        if (g > 0) {
            int gg = g; if (has_legal_capture_on(&q, t, us)) gg -= VAL[pr ? pr : mt];
            if (gg >= FATAL_GAIN) { kind = 1; loss = gg; }
        }
        if (gives_check) {
            Move rl[256]; int rn = gen_legal(&q, rl);
            if (rn == 0) { kind = 3; loss = 30000; }
            else if (!kind) {
                int worst = 100000;
                for (int r = 0; r < rn && worst >= FATAL_GAIN; r++) {      /* is there any escape that keeps the material? */
                    Pos q2 = make_move(&q, rl[r]);
                    int tg = threat_of(&q2, us);
                    if (tg < worst) worst = tg;
                }
                if (worst >= FATAL_GAIN) { kind = 2; loss = worst; }
            }
        }
        if (kind) { fi->nfatal++; if (loss > fi->loss) { fi->loss = loss; fi->kind = kind; } }
    }
}

static void rank_enemy_heavies(const Pos *p, int us, int rank[64]);   /* defined below; needed by the mate_threat checker */

/* ---------- mate_threat_checker: can the four opponent heavy pieces with the
 * highest dynamic rank force mate?  After our candidate move the attacker may
 * only move those four tracked pieces (a tracked square follows its piece); our
 * every defensive reply is full width.  Depth THREAT_DEPTH plies; a score above
 * 29000 proves a forced mate within the horizon.  Off by default;
 * CHESSY_THREAT=1 switches it on. ---------- */
#define THREAT_DEPTH 4
static _Atomic(long) h2_nodes;                                 /* nodes spent in the restricted search */
static int h2_search(const Pos *p, int depth, int attacker, int *trk, int ntrk, int ply, int alpha, int beta) {
    atomic_fetch_add_explicit(&h2_nodes, 1, memory_order_relaxed);
    Move l[256]; int n = gen_legal(p, l);
    if (!n) return in_check(p, p->side) ? -(30000 - ply) : 0;  /* side to move is mated / stalemated */
    if (p->half >= 100 || depth <= 0) return 0;                /* horizon: no mate proven */
    int best = -32000;
    if (p->side == attacker) {
        for (int i = 0; i < n; i++) {
            int own = -1;                                      /* attacker: only the tracked pieces move */
            for (int k = 0; k < ntrk && own < 0; k++) if (trk[k] == MFROM(l[i])) own = k;
            if (own < 0) continue;
            int t2[4];
            for (int k = 0; k < ntrk; k++) t2[k] = k == own ? MTO(l[i]) : trk[k];
            Pos c = make_move(p, l[i]);
            int v = -h2_search(&c, depth - 1, attacker, t2, ntrk, ply + 1, -beta, -alpha);
            if (v > best) best = v;
            if (best > alpha) alpha = best;
            if (alpha >= beta) break;
        }
        return best == -32000 ? 0 : best;                      /* no tracked piece can move: no threat */
    }
    for (int i = 0; i < n; i++) {                              /* defender: every legal reply */
        Pos c = make_move(p, l[i]);
        int v = -h2_search(&c, depth - 1, attacker, trk, ntrk, ply + 1, -beta, -alpha);
        if (v > best) best = v;
        if (best > alpha) alpha = best;
        if (alpha >= beta) break;
    }
    return best;
}
/* Returns the ply at which the fastest forced mate is delivered, or 0. */
static int heavy_four_mate_checker(const Pos *n, int us) {
    int ranks[64], trk[4], nt = 0;
    rank_enemy_heavies(n, us, ranks);
    for (int r = 1; r < 64 && nt < 4; r++)                     /* rank 1 through rank 4 = the four highest-ranked heavies */
        for (int sq = 0; sq < 64 && nt < 4; sq++)
            if (ranks[sq] == r) trk[nt++] = sq;
    if (!nt) return 0;
    int v = h2_search(n, THREAT_DEPTH, us ^ 1, trk, nt, 0, -32000, 32000);
    return v > 29000 ? 30000 - v : 0;
}

/* fast_karma: after our candidate move, does the opponent have an immediate
 * pawn attack against any friendly non-pawn piece, or a bishop/knight attack
 * against our queen?  This is a geometric next-move pressure detector, not a
 * capture search; sliding bishop attacks require a clear diagonal. */
static int fast_karma_threatened(const Pos *after, int us) {
    int enemy = us ^ 1;
    for (int target = 0; target < 64; target++) {
        int victim = after->sq[target];
        if (!victim || PCOL(victim) != us || PTYPE(victim) == PAWN) continue;
        int tr = target >> 3, tf = target & 7;
        for (int from = 0; from < 64; from++) {
            int attacker = after->sq[from];
            if (!attacker || PCOL(attacker) != enemy) continue;
            int type = PTYPE(attacker);
            int dr = tr - (from >> 3), df = tf - (from & 7);
            int adr = abs(dr), adf = abs(df);
            if (type == PAWN && dr == (enemy == WHITE ? 1 : -1) && adf == 1)
                return 1;
            if (PTYPE(victim) != QUEEN) continue;
            if (type == KNIGHT && ((adr == 1 && adf == 2) || (adr == 2 && adf == 1)))
                return 1;
            if (type == BISHOP && adr == adf && adr > 0) {
                int sr = dr > 0 ? 1 : -1, sf = df > 0 ? 1 : -1;
                int r = (from >> 3) + sr, f = (from & 7) + sf, clear = 1;
                while (r != tr || f != tf) {
                    if (after->sq[r * 8 + f]) { clear = 0; break; }
                    r += sr; f += sf;
                }
                if (clear) return 1;
            }
        }
    }
    return 0;
}

static void detect(const Pos *p, Move m, const uint64_t *hist, int nh, int base_hold_area, Eval *ev) {
    int from = MFROM(m), to = MTO(m), promo = MPROMO(m), s = p->side;
    int pc = p->sq[from], t = PTYPE(pc);
    int victim = PTYPE(p->sq[to]);
    if (t == PAWN && !p->sq[to] && (from & 7) != (to & 7)) victim = PAWN;
    int gain = VAL[victim] + (promo ? VAL[promo] - 100 : 0);
    int blockading = 0;
    if (atom_enabled[A_BLOCKADE] && !p->sq[to]) {
        /* The square directly in front of an enemy pawn, seen from our side:
         * our piece landing there stops that pawn from advancing. The square
         * must have been empty, so the pawn was genuinely free to push. */
        int ahead = to + (s == WHITE ? 8 : -8);
        if (ahead >= 0 && ahead < 64 && p->sq[ahead] &&
            PCOL(p->sq[ahead]) != s && PTYPE(p->sq[ahead]) == PAWN)
            blockading = 1;
    }

    Pos n = make_move(p, m);
    Move lm[256]; int cnt = gen_legal(&n, lm);
    int chk = in_check(&n, n.side);
    ev->obs[A_FAST_KARMA] = atom_enabled[A_FAST_KARMA] && fast_karma_threatened(&n, s);
    int threat = 0;
    for (int i = 0; i < cnt; i++) {
        int f2 = MFROM(lm[i]), t2 = MTO(lm[i]), pr2 = MPROMO(lm[i]);
        int mt = PTYPE(n.sq[f2]), v2 = PTYPE(n.sq[t2]);
        if (mt == PAWN && !n.sq[t2] && (f2 & 7) != (t2 & 7)) v2 = PAWN;
        int g = VAL[v2] + (pr2 ? VAL[pr2] - 100 : 0);
        if (!g) continue;
        Pos n2 = make_move(&n, lm[i]);
        if (attacked(&n2, t2, s)) g -= VAL[pr2 ? pr2 : mt];       /* we can recapture */
        if (g > threat) threat = g;
    }
    int net = gain - threat;

    uint64_t h = pos_hash(&n); int rep = 0;
    for (int i = 0; i < nh; i++) if (hist[i] == h) rep = 1;

    int cdist_from = center_dist(from), cdist_to = center_dist(to);
    int r = to >> 3, f = to & 7;
    ev->gain = gain; ev->threat = threat; ev->net = net; ev->oppmoves = cnt;
    ev->nfatal = ev->fatal_loss = ev->fatal_kind = ev->offense = 0; ev->obs[A_FATAL] = 0;
    if (fatal_cur > 0) {
        Fatal fi; fatal_move_checker(&n, lm, cnt, s, &fi);
        ev->nfatal = fi.nfatal; ev->fatal_loss = fi.loss; ev->fatal_kind = fi.kind; ev->offense = fi.offense;
        ev->obs[A_FATAL] = fi.nfatal > 0;
    }
    ev->h2_mate = 0; ev->h2_ply = 0; ev->obs[A_MATE_THREAT] = 0;
    if (threat_cur > 0) {
        int mp = heavy_four_mate_checker(&n, s);
        if (mp) { ev->h2_mate = 1; ev->h2_ply = mp; ev->obs[A_MATE_THREAT] = 1; }
    }
    int pkt = 0;
    ev->ap = ap_cur > 0 ? assault_potential(&n, s, &pkt) : 0;
    ev->obs[A_AP] = ev->ap > 0;
    ev->obs[A_PKT] = pkt;
    ev->ic_delta = 0;
    ev->obs[A_IC] = 0;
    if (atom_enabled[A_IC] && base_hold_area >= 0) {
        ev->ic_delta = base_hold_area - hold_area(&n, n.side);
        ev->obs[A_IC] = ev->ic_delta > 0;
    }
    ev->ourmob = 0; ev->poc = 0; ev->obs[A_POCMAX] = 0;
    if (poc_cur > 0) {                                         /* Poc: free moves of the player / free moves of the opponent */
        Pos q = n; q.side ^= 1; q.ep = -1; Move tl[256];
        ev->ourmob = gen_legal(&q, tl);
        ev->poc = cnt > 0 ? 1000 * ev->ourmob / cnt : ((cnt == 0 && chk) ? 5000 : 0);
        if (ev->poc > 5000) ev->poc = 5000;
    }
    ev->obs[A_NO_MOVES_LEFT] = cnt == 0;
    ev->obs[A_ALT_CASTLE] = (atom_enabled[A_AP] && ev->obs[A_AP]) ||
                            (atom_enabled[A_IC] && ev->obs[A_IC]) ||
                            (atom_enabled[A_PKT] && ev->obs[A_PKT]);
    ev->obs[A_MOVE_KING] = (atom_enabled[A_NO_MOVES_LEFT] && ev->obs[A_NO_MOVES_LEFT]) ||
                           (atom_enabled[A_ALT_CASTLE] && ev->obs[A_ALT_CASTLE]);
    /* A fair exchange captures the same class of piece that made the capture:
       bishop and knight are interchangeable; all other classes match exactly. */
    int fair_types = (t == victim) ||
                     ((t == BISHOP || t == KNIGHT) && (victim == BISHOP || victim == KNIGHT));
    ev->obs[A_FAIR_EXCHANGE] = gain > 0 && fair_types;
    ALResult al = al_exchange(p, m, s);
    ev->obs[A_AL] = al.found;
    ev->al_loss = atom_enabled[A_AL] && al.found ? al.loss : 0;
    ev->al_heavy_ply = atom_enabled[A_AL] && al.found ? al.heavy_ply : INT_MAX;
    ev->obs[A_GOOD_POTENTIAL] = atom_enabled[A_GOOD_POTENTIAL] &&
                                count_att(&n, to, s) >= count_att(&n, to, s ^ 1);
    ev->obs[A_MATE]   = cnt == 0 && chk;
    ev->obs[A_ATTACK] =
        ((atom_enabled[A_GOOD_POTENTIAL] && ev->obs[A_GOOD_POTENTIAL]) ||
         (atom_enabled[A_NO_MOVES_LEFT] && ev->obs[A_NO_MOVES_LEFT]) ||
         (atom_enabled[A_MATE] && ev->obs[A_MATE])) &&
        ((atom_enabled[A_AL] && ev->obs[A_AL]) ||
         (atom_enabled[A_NO_MOVES_LEFT] && ev->obs[A_NO_MOVES_LEFT]) ||
         (atom_enabled[A_MATE] && ev->obs[A_MATE]));
    ev->obs[A_STALE]  = cnt == 0 && !chk;
    ev->obs[A_CHECK]  = chk;
    ev->obs[A_WINS]   = net > 0;
    ev->obs[A_LOSES]  = net < 0;
    ev->obs[A_HANG]   = threat > 0;
    ev->obs[A_TRADE]  = gain > 0 && net == 0;
    ev->obs[A_DEVELOP]= (t == KNIGHT || t == BISHOP) && (from >> 3) == (s == WHITE ? 0 : 7);
    ev->obs[A_CENTER] = (r == 3 || r == 4) && f >= 2 && f <= 5;
    ev->obs[A_CASTLE] = t == KING && abs(to - from) == 2;
    ev->obs[A_KINGACT]= t == KING && cdist_to < cdist_from;
    ev->obs[A_PUSH]   = t == PAWN && !victim;
    ev->obs[A_REPEAT] = rep;
    ev->obs[A_CTRSTEP] = t >= KNIGHT && t <= QUEEN && STEPS[t][to] < STEPS[t][from];
    /* Color-specific queen atoms describe the piece moved by this candidate. */
    ev->obs[A_QUEEN_W] = t == QUEEN && s == WHITE;
    ev->obs[A_QUEEN_B] = t == QUEEN && s == BLACK;
    /* Pawn blockade: the candidate occupies the push square of an enemy
     * pawn that could still advance, restricting it. */
    ev->obs[A_BLOCKADE] = blockading;
    /* Friendly-piece clearance: a pawn move that opens lines for our
     * rooks, bishops and queen, so they can reach captures sooner. Graded
     * by how many squares the sliders gain (clr_delta). Promotions are
     * excluded: they add a piece instead of opening lines. */
    ev->clr_delta = 0;
    ev->obs[A_CLEARANCE] = 0;
    if (atom_enabled[A_CLEARANCE] && t == PAWN && !promo) {
        int before = slider_reach(p, s), after = slider_reach(&n, s);
        ev->clr_delta = after - before;
        ev->obs[A_CLEARANCE] = ev->clr_delta > 0;
    }
    /* Mutual support: full friendly protection graph before and after the
     * move.  The atom triggers when the move raises S(P); the numbers feed
     * the ranking term in evaluate_moves. */
    ev->ms_after = ev->ms_delta = ev->ms_broken = ev->ms_fresh = 0;
    ev->obs[A_MUTUAL] = 0;
    if (ms_cur > 0 && atom_enabled[A_MUTUAL]) {
        SupportResult sp;
        mutual_support(p, &n, s, m, &sp);
        ev->ms_after = sp.after; ev->ms_delta = sp.delta;
        ev->ms_broken = sp.broken; ev->ms_fresh = sp.fresh;
        ev->obs[A_MUTUAL] = sp.delta > 0;
    }
    int lb, pb, la, pa;
    cohesion(p, s, &lb, &pb); cohesion(&n, s, &la, &pa);
    ev->obs[A_PROTECT] = pa > pb;
    ev->obs[A_LOOSE]   = la > lb;
    ev->memn = 0; ev->mempct = 50; ev->obs[A_MEMGOOD] = ev->obs[A_MEMBAD] = 0;
    MemE *me = mem_tab ? mem_slot(h, 0) : NULL;
    if (mem_on && me && (int)me->n >= mem_minn) {
        int pct = (int)(50.0 * me->pts2 / me->n);            /* white's score in percent */
        if (s == BLACK) pct = 100 - pct;
        ev->memn = (int)me->n; ev->mempct = pct;
        ev->obs[A_MEMGOOD] = pct >= 75; ev->obs[A_MEMBAD] = pct <= 25;
    }
    ev->obs[A_PSGOOD] = ev->obs[A_PSBAD] = ev->obs[A_KEEPLOW] = 0;
    if (mem_on) {
        int ph = phase_of(p), b = support_bucket(&n, to, s);
        uint32_t cn = MS[t][b][ph].n;
        if ((int)cn >= ps_n) {
            double sc = 50.0 * MS[t][b][ph].pts2 / cn;
            ev->obs[A_PSGOOD] = sc >= 50 + ps_margin; ev->obs[A_PSBAD] = sc <= 50 - ps_margin;
        }
        if (attacked(&n, to, s ^ 1)) {
            int d = count_att(&n, to, s); if (d > 2) d = 2;
            if ((int)CS[t][d].n >= ps_n) ev->obs[A_KEEPLOW] = 100.0 * CS[t][d].kept / CS[t][d].n < ps_keep;
        }
    }
    int dr = r < 4 ? 3 - r : r - 4, df = f < 4 ? 3 - f : f - 4;
    ev->pst = 6 - (dr + df);
    if (t == PAWN) ev->pst = (s == WHITE ? r : 7 - r);
    if (t == KING) ev->pst = 0;
}

/* ---------- decision ---------- */
static int narrow_w_g = 0, narrow_env = 0;                         /* CHESSY_NARROW: bonus per opponent reply removed */
typedef struct { Move m; int tier, support, instinct_rank; long long key; Eval ev; int f[5]; } Cand;

#define OPPONENT_PREFIX_MAX 512
typedef struct { uint64_t h; Move m; } OpponentPrefixE;
static OpponentPrefixE opponent_prefix_tab[OPPONENT_PREFIX_MAX];
static int opponent_prefix_count;
/* UCI root context: the saved line is consumed by ply number, not position hash.
 * This deliberately ignores opponent deviations while preserving chess legality. */
static int opponent_prefix_ply = -1;
static uint64_t opponent_prefix_root_hash;

static int opponent_prefix_load(void) {
    opponent_prefix_count = 0;
    if (!forest_enabled) return 1;         /* -no-forest: no opponent prefix either */
    const char *prefix = getenv("CHESSY_OPPONENT_PREFIX");
    if (!prefix || !*prefix) return 1;
    Pos p; pos_from_fen(&p, START_FEN);
    char moves[4096];
    if (strlen(prefix) >= sizeof moves) {
        fprintf(stderr, "chessy: opponent prefix exceeds %zu bytes\n", sizeof moves - 1);
        return 0;
    }
    memcpy(moves, prefix, strlen(prefix) + 1);
    char *save = NULL;
    for (char *move = strtok_r(moves, " \t\r\n", &save); move;
         move = strtok_r(NULL, " \t\r\n", &save)) {
        if (opponent_prefix_count >= OPPONENT_PREFIX_MAX) {
            fprintf(stderr, "chessy: opponent prefix exceeds %d moves\n", OPPONENT_PREFIX_MAX);
            return 0;
        }
        Move m = str_to_move(&p, move);
        if (!m) {
            fprintf(stderr, "chessy: illegal move '%s' in opponent prefix at ply %d\n",
                    move, opponent_prefix_count + 1);
            return 0;
        }
        opponent_prefix_tab[opponent_prefix_count].h = pos_hash(&p);
        opponent_prefix_tab[opponent_prefix_count].m = m;
        opponent_prefix_count++;
        p = make_move(&p, m);
    }
    return 1;
}

static Move opponent_prefix_move(const Pos *p) {
    if (!forest_enabled) return 0;         /* -no-forest: no prefix following at all */
    if (opponent_prefix_ply < 0 || pos_hash(p) != opponent_prefix_root_hash)
        return 0; /* apply only at the current UCI root, never in search descendants */
    if (opponent_prefix_ply >= opponent_prefix_count) return 0;
    return opponent_prefix_tab[opponent_prefix_ply].m;
}

static int candidate_better(const Cand *x, const Cand *y) {
    /* EXACT_PREFIX is an explicitly requested deterministic continuation. */
    if ((x->instinct_rank == R_EXACT_PREFIX) != (y->instinct_rank == R_EXACT_PREFIX))
        return x->instinct_rank == R_EXACT_PREFIX;
    /* A mate in hand beats every other candidate, material included:
     * STRONG covers both WINS and MATE, so without this check a pawn grab
     * can outrank a mating move on the geometric tie-breakers. */
    if ((atom_enabled[A_MATE] && x->ev.obs[A_MATE]) != (atom_enabled[A_MATE] && y->ev.obs[A_MATE]))
        return atom_enabled[A_MATE] && x->ev.obs[A_MATE];
    if ((x->f[0] == 1) != (y->f[0] == 1)) return x->f[0] == 1;
    if ((x->f[4] != 1) != (y->f[4] != 1)) return x->f[4] != 1;
    if ((x->tier >= 0) != (y->tier >= 0)) return x->tier >= 0;
    /* When both moves are already judged bad (BAD/FORBID, the all-NOGO case),
     * instinct ranks must not outrank damage control: pick the smaller material
     * loss first, otherwise a geometric instinct can select a queen drop
     * (net -570) over a near-free rescue (net -10). */
    if (x->tier < 0 && x->ev.net != y->ev.net) return x->ev.net > y->ev.net;
    if ((x->instinct_rank == R_PREFIX) != (y->instinct_rank == R_PREFIX))
        return x->instinct_rank == R_PREFIX;
    if (x->instinct_rank != y->instinct_rank) return x->instinct_rank > y->instinct_rank;
    if (x->instinct_rank == R_IC && x->ev.ic_delta != y->ev.ic_delta)
        return x->ev.ic_delta > y->ev.ic_delta;
    return x->key > y->key;
}

static int cmp_desc(const void *a, const void *b) {
    const Cand *x = (const Cand *)a, *y = (const Cand *)b;
    if (candidate_better(x, y)) return -1;
    if (candidate_better(y, x)) return 1;
    return 0;
}

static int instinct_rank(const Eval *ev, int current_ply) {
    /* Keep the original five slots' precedence. Atom-specific instincts are
     * a lower-priority layer, ordered by their registry/file number. */
    if (instinct_matches(I_EXACT_PREFIX, ev->obs, current_ply)) return R_EXACT_PREFIX;
    if (instinct_matches(I_PREFIX, ev->obs, current_ply)) return R_PREFIX;
    if (instinct_matches(I_PKT, ev->obs, current_ply)) return R_PKT;
    if (instinct_matches(I_AP, ev->obs, current_ply)) return R_AP;
    if (instinct_matches(I_IC, ev->obs, current_ply)) return R_IC;
    for (int i = 0; i < N_INPUT; i++)
        if (atom_instinct_matches(i, ev->obs, current_ply)) return R_ATOM_BASE + (N_INPUT - 1 - i);
    return R_NEUTRAL;
}


/* Rank the opponent's heavy pieces by current freedom of movement.
 * Fewer blocked geometric destinations means a higher rank. Ties prefer
 * the more valuable piece, then the lower square for deterministic ordering. */
static int heavy_piece_value(int type) {
    return type == QUEEN ? 4 : type == ROOK ? 3 : type == BISHOP ? 2 :
           type == KNIGHT ? 1 : 0;
}

static void rank_enemy_heavies(const Pos *p, int us, int rank[64]) {
    int squares[16], counts[16], values[16], n = 0;
    for (int sq = 0; sq < 64; sq++) {
        int pc = p->sq[sq], t = PTYPE(pc);
        if (!pc || PCOL(pc) == us || t < KNIGHT || t > QUEEN) continue;
        if (n >= 16) break;
        squares[n] = sq;
        counts[n] = piece_choke_points(p, sq);
        values[n] = heavy_piece_value(t);
        n++;
    }
    for (int i = 0; i < 64; i++) rank[i] = 0;
    for (int i = 0; i < n; i++) {
        int before = 0;
        for (int j = 0; j < n; j++) {
            if (counts[j] < counts[i] ||
                (counts[j] == counts[i] && values[j] > values[i]) ||
                (counts[j] == counts[i] && values[j] == values[i] && squares[j] < squares[i]))
                before++;
        }
        rank[squares[i]] = before + 1;
    }
}

/* Reward moves that remove, newly attack, or further restrict the currently
 * highest-ranked enemy heavy pieces. Rank is recomputed for every position. */
static long long heavy_target_score(const Pos *before, const Pos *after, int us,
                                    const int ranks[64], Move m) {
    long long score = 0;
    int to = MTO(m);
    int captured = before->sq[to];
    if (captured && PCOL(captured) != us) {
        int r = ranks[to];
        if (r > 0) score += (long long)(5 - r) * 250000LL;
    }
    for (int sq = 0; sq < 64; sq++) {
        int r = ranks[sq];
        if (!r || !after->sq[sq]) continue; /* captured target */
        int weight = 5 - r;
        int old_choke = piece_choke_points(before, sq);
        int new_choke = piece_choke_points(after, sq);
        int delta = new_choke - old_choke;
        if (delta > 0) {
            if (delta > 12) delta = 12;
            score += (long long)delta * weight * 1000LL;
        }
        if (!attacked(before, sq, us) && attacked(after, sq, us))
            score += (long long)weight * 8000LL;
    }
    return score;
}

/* ---------- action map: per-mover kill/block priorities ----------
 * action.map.md:
 *   1. Pawn vs pawn                  - prefer to block.
 *   2. Pawn vs heavy (Q|R|B|N)       - kill asap.
 *   3. Knight vs knight|bishop|rook|queen - prefer to kill.
 *   4. Bishop vs bishop|knight|rook|queen - prefer to kill.
 * Short list: a heavy piece is written earlier in the kill_list the closer
 * it is to the king, so king-proximity orders the targets. */
#define AM_RANKS 4                          /* the kill_list keeps the four closest/heaviest targets */

/* Rank the enemy non-pawn pieces for the kill_list: an enemy heavy that is
 * closer to OUR king is more dangerous and gets the shorter (higher-priority)
 * list position. Rank 1 = the first target to kill; 0 = not on the list. */
static void kill_list_rank(const Pos *p, int us, int rank[64]) {
    int squares[16], dist[16], values[16], n = 0;
    int ksq = -1;
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] && PTYPE(p->sq[sq]) == KING && PCOL(p->sq[sq]) == us) { ksq = sq; break; }
    for (int sq = 0; sq < 64; sq++) {
        int pc = p->sq[sq], t = PTYPE(pc);
        if (!pc || PCOL(pc) == us || t < KNIGHT || t > QUEEN) continue;
        if (n >= 16) break;
        int d = ksq >= 0 ? (abs((sq >> 3) - (ksq >> 3)) > abs((sq & 7) - (ksq & 7))
                           ? abs((sq >> 3) - (ksq >> 3)) : abs((sq & 7) - (ksq & 7))) : 8;
        squares[n] = sq; dist[n] = d; values[n] = heavy_piece_value(t); n++;
    }
    for (int i = 0; i < 64; i++) rank[i] = 0;
    for (int i = 0; i < n && i < AM_RANKS; i++) {              /* only the four closest heavies are listed */
        int best = -1;
        for (int j = 0; j < n; j++) {
            if (rank[squares[j]]) continue;                    /* already listed */
            if (best < 0 || dist[j] < dist[best] ||
                (dist[j] == dist[best] && values[j] > values[best]) ||
                (dist[j] == dist[best] && values[j] == values[best] && squares[j] < squares[best]))
                best = j;
        }
        rank[squares[best]] = i + 1;
    }
}

/* Reward the action-map priorities of the mover's piece type against the
 * enemy kill_list. Capture is weighted above a new attack; both are graded
 * by the target's kill_list rank (rank 1 = closest to our king = strongest). */
static long long action_map_score(const Pos *before, const Pos *after, Move m, const int ranks[64], int pawn_blocks_pawn) {
    int from = MFROM(m), to = MTO(m), us = before->side;
    int mt = PTYPE(before->sq[from]);
    int captured = before->sq[to];
    int vt = captured && PCOL(captured) != us ? PTYPE(captured) : 0;
    long long score = 0;
    (void)after;
    if (mt == PAWN) {
        /* 1. pawn vs pawn: prefer to block the enemy pawn's push (the
         * blockade observation means our pawn landed on the push square) */
        if (vt == 0 && pawn_blocks_pawn) score += 30000;
        /* 2. pawn vs heavy: kill asap */
        if (vt >= KNIGHT && vt <= QUEEN) {
            int r = ranks[to];
            if (r > 0) score += (long long)(AM_RANKS + 1 - r) * 40000LL;
        } else if (vt == 0) {
            /* a pawn move that newly attacks a listed heavy threatens to kill it */
            for (int sq = 0; sq < 64; sq++) {
                int r = ranks[sq];
                if (!r || !after->sq[sq]) continue;
                if (!attacked(before, sq, us) && attacked(after, sq, us))
                    score += (long long)(AM_RANKS + 1 - r) * 16000LL;
            }
        }
        return score;
    }
    /* 3./4. knight and bishop: prefer to kill knight|bishop|rook|queen */
    if (mt == KNIGHT || mt == BISHOP) {
        if (vt >= KNIGHT && vt <= QUEEN) {
            int r = ranks[to];
            if (r > 0) score += (long long)(AM_RANKS + 1 - r) * 15000LL;
        } else if (vt == 0) {
            for (int sq = 0; sq < 64; sq++) {
                int r = ranks[sq];
                if (!r || !after->sq[sq]) continue;
                if (!attacked(before, sq, us) && attacked(after, sq, us))
                    score += (long long)(AM_RANKS + 1 - r) * 6000LL;
            }
        }
    }
    return score;
}

/* ---------- multithreaded candidate observation (pass 1 of evaluate_moves) ---------- */
typedef struct {
    const Pos *p;
    const uint64_t *hist;
    int nh, base_hold;
    const BookE *prefix;
    Move opponent_prefix;
    const Move *lm;
    Cand *cs;
    int n, first, step, maxp;
} EvalWorker;

static void *eval_worker(void *arg) {
    EvalWorker *w = arg;
    for (int i = w->first; i < w->n; i += w->step) {
        w->cs[i].m = w->lm[i];
        detect(w->p, w->lm[i], w->hist, w->nh, w->base_hold, &w->cs[i].ev);
        w->cs[i].ev.obs[A_EXACT_PREFIX] = w->opponent_prefix && w->opponent_prefix == w->lm[i];
        w->cs[i].ev.obs[A_PREFIX] = w->prefix && w->prefix->m == w->lm[i];
        if (w->cs[i].ev.poc > w->maxp) w->maxp = w->cs[i].ev.poc;
    }
    return NULL;
}

static int evaluate_moves(const Pos *p, const uint64_t *hist, int nh, Co *co, Cand *cs, Ctx *ctx) {
    Move lm[256]; int n = gen_legal(p, lm);
    *ctx = set_context(co, p);
    int base_hold = atom_enabled[A_IC] && !in_check(p, p->side) ? hold_area(p, p->side ^ 1) : -1;
    BookE *prefix = forest_enabled && book_on && atom_enabled[A_PREFIX] ? book_slot(pos_hash(p), 0) : NULL;
    if (prefix && !prefix->stable) prefix = NULL;
    Move opponent_prefix = atom_enabled[A_EXACT_PREFIX] ? opponent_prefix_move(p) : 0;
    if (opponent_prefix) {
        int legal = 0;
        for (int i = 0; i < n; i++) if (lm[i] == opponent_prefix) legal = 1;
        if (!legal) opponent_prefix = 0;
    }
    int nullmob = 0;
    if (narrow_w_g) { Pos q = *p; q.side ^= 1; q.ep = -1; Move tl[256]; nullmob = gen_legal(&q, tl); }
    int maxp = 0;
    int current_ply = position_ply(p);
    int enemy_heavy_rank[64];
    rank_enemy_heavies(p, p->side, enemy_heavy_rank);
    int kill_rank[64];
    if (am_cur > 0) kill_list_rank(p, p->side, kill_rank);
    else for (int i = 0; i < 64; i++) kill_rank[i] = 0;
    /* pass 1: observe every move; the Poc maximum is needed by the rule.
     * This stage is the expensive one (per-candidate legality / threat /
     * exchange trees), so with --threads it is dealt out to workers; detect
     * and the book lookups only read shared state and write cs[i]. */
    if (threads > 1) {
        pthread_t tid[64]; EvalWorker w[64];
        int nt = threads < 64 ? threads : 64;
        for (int t = 0; t < nt; t++) {
            w[t] = (EvalWorker){ p, hist, nh, base_hold, prefix, opponent_prefix,
                                 lm, cs, n, t, nt, 0 };
            if (pthread_create(&tid[t], NULL, eval_worker, &w[t]) != 0) eval_worker(&w[t]);
        }
        for (int t = 0; t < nt; t++) pthread_join(tid[t], NULL);
        for (int t = 0; t < nt; t++) if (w[t].maxp > maxp) maxp = w[t].maxp;
    } else {
        EvalWorker w = { p, hist, nh, base_hold, prefix, opponent_prefix, lm, cs, n, 0, 1, 0 };
        eval_worker(&w);
        maxp = w.maxp;
    }
    for (int i = 0; i < n; i++) {
        Cand *c = &cs[i];
        c->ev.obs[A_POCMAX] = poc_cur > 0 && maxp > 0 && c->ev.poc * 100 >= maxp * 97;
        for (int a = 0; a < N_INPUT; a++) co->obs[a] = c->ev.obs[a];
        CoCnf f; co_compile(co, &f);
        for (int k = 0; k < 5; k++) c->f[k] = co_forced(&f, O_STRONG + k);
        c->instinct_rank = instinct_rank(&c->ev, current_ply);
        int strong = c->f[0] == 1, good = c->f[1] == 1, bad = c->f[2] == 1, forbid = c->f[3] == 1;
        c->tier = forbid ? -3 : strong ? 3 : bad ? -1 : good ? 2 : 0;
        int support = 0;                                          /* independent reasons in favour */
        static const struct { int atom, phases; } PRO[] = {            /* phases: bit0 opening, bit1 middle, bit2 end */
            {A_DEVELOP, 3}, {A_CENTER, 3}, {A_CASTLE, 3}, {A_CTRSTEP, 3}, {A_PROTECT, 3},
            {A_CHECK, 7}, {A_KINGACT, 4}, {A_MEMGOOD, 7}, {A_PSGOOD, 7}, {A_POCMAX, 7},
            {A_BLOCKADE, 7}, {A_CLEARANCE, 7}, {A_MUTUAL, 7}};
        for (unsigned k = 0; k < sizeof PRO / sizeof *PRO; k++)
            if (PRO[k].phases & (1 << ctx->phase)) support += c->ev.obs[PRO[k].atom];
        c->support = support;
        c->key = (long long)c->tier * 100000000LL + (long long)c->ev.net * 1000LL;
        /* AL's prime rule: among accepted exchange lines, prefer the least
         * material sacrifice. Mate lines have al_loss=0 by definition. */
        c->key -= (long long)c->ev.al_loss * 1000LL;
        /* If AL accepts the exchange and AP is clear, make taking an enemy
         * heavy piece (queen, rook, bishop or knight) the urgent objective.
         * Captures on the candidate move are ply 0; later captures in the
         * same-square exchange tree lose priority. */
        if (atom_enabled[A_AL] && c->ev.obs[A_AL] && !c->ev.obs[A_AP] &&
            c->ev.al_heavy_ply != INT_MAX) {
            int urgency = 2000000 - c->ev.al_heavy_ply * 250000;
            if (urgency < 250000) urgency = 250000;
            c->key += urgency;
        }
        /* Dynamic enemy-heavy ranking: the least obstructed enemy piece is
         * rank 1 and receives the strongest kill/block priority. */
        if (atom_enabled[A_ATTACK] || atom_enabled[A_BLOCKADE]) {
            Pos after = make_move(p, c->m);
            c->key += heavy_target_score(p, &after, p->side, enemy_heavy_rank, c->m);
            /* Action map: per-mover priorities from action.map.md. Pawn vs
             * pawn prefers to block, pawn vs heavy kills asap, knight and
             * bishop prefer to kill non-pawns; targets are ordered by the
             * kill_list (closest to our king first).  Off via
             * CHESSY_ACTIONMAP=0; reuses the attack/blockade layer gate. */
            if (am_cur > 0)
                c->key += action_map_score(p, &after, c->m, kill_rank,
                                           atom_enabled[A_BLOCKADE] && c->ev.obs[A_BLOCKADE]);
        }
        c->key -= (c->ev.fatal_loss > 2000 ? 2000 : c->ev.fatal_loss) * 50 + c->ev.offense * 5;
        /* mate_threat: a proven forced mate by the four highest-ranked enemy
         * heavies sinks the move below every safe alternative and prefers the
         * slowest mate when every move is threatened.  Off via
         * CHESSY_THREAT=0 (the checker's switch, like CHESSY_FATAL). */
        if (c->ev.h2_mate) c->key -= (long long)(30000 - c->ev.h2_ply) * 1000;
        if (atom_enabled[A_AP] || (atom_enabled[A_PKT] && c->ev.obs[A_PKT]))
            c->key -= c->ev.ap * ap_cur / 10;
        /* Early-queen guard: the queen's long reach dominates the geometric
         * tie-breakers (the AP key term above, IC's hold-area delta), so a
         * quiet or equal-material queen sortie outranks quiet piece moves in
         * the opening. Demote any opening-phase queen move that the rules do
         * not already mark GOOD/STRONG; a materially winning queen capture
         * forces WINS -> STRONG and keeps its tier. Masking queen_w/queen_b
         * (L1) switches the guard off per color. */
        if (ctx->phase == 0 && c->tier <= 0 &&
            ((atom_enabled[A_QUEEN_W] && c->ev.obs[A_QUEEN_W]) ||
             (atom_enabled[A_QUEEN_B] && c->ev.obs[A_QUEEN_B])))
            c->key -= 50000;
        c->key += c->ev.poc * poc_cur / 10;
        /* Pawn blockade: reward stopping an enemy pawn's advance by
         * occupying its push square. Maskable with --atom-off blockade. */
        if (atom_enabled[A_BLOCKADE] && c->ev.obs[A_BLOCKADE])
            c->key += 6000;
        /* Friendly-piece clearance: reward pawn moves that open lines for
         * our rooks, bishops and queen, graded by the squares opened.
         * Maskable with --atom-off clearance. */
        if (atom_enabled[A_CLEARANCE] && c->ev.obs[A_CLEARANCE]) {
            long long clr = (long long)c->ev.clr_delta * 2000;
            if (clr > 10000) clr = 10000;
            c->key += clr;
        }
        /* Mutual support optimization: maximise friendly piece-to-piece
         * protection, minimise breaks of existing protection.  Every
         * candidate was measured in detect(); this is the ranking term
         * Score_support = alpha*dS - beta*B_existing (ordering-equivalent
         * to alpha*S_after - beta*B_existing).  Kept small enough that
         * material (net*1000), the AL urgency and the dynamic enemy-heavy
         * ranking keep precedence.  Maskable with --atom-off mutual; off via
         * CHESSY_MUTUAL=0; tuned with CHESSY_MUTUAL_A / CHESSY_MUTUAL_B. */
        if (ms_cur > 0 && atom_enabled[A_MUTUAL]) {
            long long sup = (long long)c->ev.ms_delta * ms_a - (long long)c->ev.ms_broken * ms_b;
            if (sup > 30000) sup = 30000;
            if (sup < -30000) sup = -30000;
            c->key += sup;
        }
        if (narrow_w_g) c->key += (nullmob - c->ev.oppmoves) * narrow_w_g;
    }
    return n;
}

/* ---------- brute force over a narrowed set ---------- */
/* One shared node counter for every thread of a search (--threads): the budget
 * stops the whole search, not each worker.  Voter ballots each get their own
 * SearchState so their budgets stay independent. */

static int static_eval(const Pos *p) { return material(p, p->side) - material(p, p->side ^ 1); }

/* Stable identities let the search distinguish moving the same knight twice
 * from moving two different knights once each.  Identity follows a piece
 * through captures' aftermath and promotion; a captured identity disappears. */
typedef struct {
    uint8_t id_at[64];
    uint8_t moves[65];
    unsigned short repeat_cost[2];
} PieceTrack;
static void piece_track_init(const Pos *p, PieceTrack *t) {
    memset(t, 0, sizeof(*t));
    for (int sq = 0; sq < 64; sq++) if (p->sq[sq]) t->id_at[sq] = (uint8_t)(sq + 1);
}
static void piece_track_move(const Pos *p, Move m, PieceTrack *t) {
    int from = MFROM(m), to = MTO(m), side = p->side;
    int capture_sq = to;
    if (PTYPE(p->sq[from]) == PAWN && to == p->ep && !p->sq[to] &&
        (from & 7) != (to & 7)) capture_sq = to + (side == WHITE ? -8 : 8);
    uint8_t id = t->id_at[from];
    if (capture_sq >= 0 && capture_sq < 64) t->id_at[capture_sq] = 0;
    t->id_at[from] = 0;
    t->id_at[to] = id;
    if (id) {
        unsigned n = ++t->moves[id];
        if (n > 1) {
            unsigned v = (unsigned)t->repeat_cost[side] + (unsigned)pe_repeat_cost;
            t->repeat_cost[side] = (unsigned short)(v > 60000U ? 60000U : v);
        }
    }
    /* Castling moves two pieces: follow the rook too, or its later moves would
     * be charged to the king's identity (and its repeats never charged). */
    if (PTYPE(p->sq[from]) == KING && (from & 7) == 4 && ((to & 7) == 6 || (to & 7) == 2)) {
        int rank = from >> 3, home = (to & 7) == 6 ? 7 : 0, dest = (to & 7) == 6 ? 5 : 3;
        uint8_t rid = t->id_at[rank * 8 + home];
        t->id_at[rank * 8 + home] = 0;
        t->id_at[rank * 8 + dest] = rid;
        if (rid) {
            unsigned n = ++t->moves[rid];
            if (n > 1) {
                unsigned v = (unsigned)t->repeat_cost[side] + (unsigned)pe_repeat_cost;
                t->repeat_cost[side] = (unsigned short)(v > 60000U ? 60000U : v);
            }
        }
    }
}
/* Position initiative: legal checking continuations are the strongest tempo
 * signal; mobility is a smaller tie-breaker.  The opponent's best replies are
 * still selected by negamax, so this is not a one-sided threat counter. */
static int piece_tempo_position(const Pos *p) {
    Move l[256];
    int n = gen_legal(p, l), checks = 0;
    for (int i = 0; i < n; i++) {
        Pos c = make_move(p, l[i]);
        if (in_check(&c, c.side)) checks++;
    }
    int mobility = n > 24 ? 24 : n;
    int score = checks * 34 + mobility * 2;
    int king = -1;
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] == (uint8_t)(KING | (p->side << 3))) { king = sq; break; }
    if (king >= 0) {
        int file = king & 7, rank = king >> 3, pressure = 0;
        for (int df = -1; df <= 1; df++) for (int dr = -1; dr <= 1; dr++) {
            if (!df && !dr) continue;
            int f = file + df, r = rank + dr;
            if (f >= 0 && f < 8 && r >= 0 && r < 8 && attacked(p, r * 8 + f, p->side ^ 1)) pressure++;
        }
        score -= pressure * 10; /* attacked king-ring squares reduce safe options */
    }
    if (in_check(p, p->side)) score -= 60; /* forced check response is a major tempo/safety cost */
    return score;
}
static int piece_economy_eval(const Pos *p, const PieceTrack *t) {
    int side = p->side;
    int repeat = (int)t->repeat_cost[side ^ 1] - (int)t->repeat_cost[side];
    return repeat + piece_tempo_position(p);
}
/* ---------- good positional pressure (gpp.md) ----------
 * PS = NAV / RR, RR = sum over choke points of DCP * AD.
 *   vector: a shortest move sequence of one piece (not the king) to the rival
 *           king's square on the frozen board, at most GPP_MAXLEN moves.  Rival
 *           pieces block and may be captured; own pieces can be passed through.
 *   NAV:    number of such vectors, summed over the pieces.
 *   CP:     a square a vector crosses or lands on.  DCP is 1 when the player's
 *           own piece stands there, else the number of rival pieces guarding it.
 *   AD:     mean king-move distance of the player's queens and rooks to the
 *           rival king (7 without any).
 * RR below 1 counts as 1. */
#define GPP_MAXLEN 4
#define GPP_SCALE 100      /* centipawns per 1.0 of PS difference */
#define GPP_CAP 150        /* pressure never outweighs two pawns */
typedef struct { int nav, ncp, dcp; double ad, ps; } Gpp;
/* One step of the piece: fills `to` with the reachable squares and, for each,
 * `via` with the squares crossed on the way. */
static int gpp_steps(const Pos *p, int type, int side, int from, int origin, int king,
                     int *to, uint64_t *via) {
    static const int kn[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
    static const int ray[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
    int f = from & 7, r = from >> 3, n = 0;
    if (type == PAWN) {
        int d = side == WHITE ? 1 : -1, y = r + d;
        if (y < 0 || y > 7) return 0;
        for (int df = -1; df <= 1; df += 2)                       /* only the last step captures */
            if (f + df >= 0 && f + df < 8 && y * 8 + f + df == king) { to[n] = king; via[n++] = 0; }
        int one = y * 8 + f, two = one + 8 * d;
        if (one != king && (!p->sq[one] || (p->sq[one] >> 3) == side)) {
            to[n] = one; via[n++] = 0;
            if (r == (side == WHITE ? 1 : 6) && two != king && (!p->sq[two] || (p->sq[two] >> 3) == side)) {
                to[n] = two; via[n++] = 1ULL << one;
            }
        }
        return n;
    }
    if (type == KNIGHT) {
        for (int i = 0; i < 8; i++) {
            int x = f + kn[i][0], y = r + kn[i][1];
            if (x >= 0 && x < 8 && y >= 0 && y < 8) { to[n] = y * 8 + x; via[n++] = 0; }
        }
        return n;
    }
    for (int i = type == BISHOP ? 4 : 0; i < (type == ROOK ? 4 : 8); i++) {
        uint64_t crossed = 0;
        for (int x = f + ray[i][0], y = r + ray[i][1]; x >= 0 && x < 8 && y >= 0 && y < 8;
             x += ray[i][0], y += ray[i][1]) {
            int sq = y * 8 + x;
            to[n] = sq; via[n++] = crossed;
            if (sq != origin && p->sq[sq] && (p->sq[sq] >> 3) != side) break;
            crossed |= 1ULL << sq;
        }
    }
    return n;
}
/* Does the piece on `from` guard `sq`? */
static int gpp_guards(const Pos *p, int from, int sq) {
    int type = PTYPE(p->sq[from]), df = (sq & 7) - (from & 7), dr = (sq >> 3) - (from >> 3);
    int af = abs(df), ar = abs(dr);
    if (type == PAWN) return af == 1 && dr == ((p->sq[from] >> 3) == WHITE ? 1 : -1);
    if (type == KNIGHT) return af * ar == 2;
    if (type == KING) return af <= 1 && ar <= 1;
    int diag = af == ar, line = !af || !ar;
    if (!(type == BISHOP ? diag : type == ROOK ? line : diag || line)) return 0;
    int step = ((dr > 0) - (dr < 0)) * 8 + (df > 0) - (df < 0);
    for (int x = from + step; x != sq; x += step) if (p->sq[x]) return 0;
    return 1;
}
/* Q = (SM_us + 1) / (SM_them + 1), SM = legal moves that do not lose material in
 * one exchange on the target (pins of the recapturing pieces are ignored). */
static int qm_safe_moves(const Pos *p, int side) {
    static const int val[7] = {0, 100, 300, 300, 500, 900, 10000};   /* by piece type */
    Pos t = *p;
    if (t.side != side) { t.side = (uint8_t)side; t.ep = -1; }
    Move l[256]; int n = gen_legal(&t, l), count = 0;
    for (int i = 0; i < n; i++) {
        int to = MTO(l[i]);
        if (PTYPE(t.sq[to]) == KING) continue;
        int got = t.sq[to] ? val[PTYPE(t.sq[to])] : 0;
        Pos a = make_move(&t, l[i]);
        int mine = val[PTYPE(a.sq[to])], cheapest = 0, defended = 0;
        for (int f = 0; f < 64; f++) {
            if (f == to || !a.sq[f] || !gpp_guards(&a, f, to)) continue;
            if ((a.sq[f] >> 3) == side) defended = 1;
            else if (!cheapest || val[PTYPE(a.sq[f])] < cheapest) cheapest = val[PTYPE(a.sq[f])];
        }
        int loss = !cheapest ? 0 : !defended ? mine : mine > cheapest ? mine - cheapest : 0;
        count += got >= loss;
    }
    return count;
}
static int qm_eval(const Pos *p) {
    int a = qm_safe_moves(p, p->side), b = qm_safe_moves(p, p->side ^ 1);
    int v = 200 * (a - b) / (a + b + 2);                 /* about 100 * ln Q */
    return v > 150 ? 150 : v < -150 ? -150 : v;
}
static Gpp gpp_measure(const Pos *p, int side) {
    Gpp g = {0, 0, 0, 7.0, 0.0};
    int king = -1, heavy = 0, dist_sum = 0;
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] == (uint8_t)(KING | ((side ^ 1) << 3))) king = sq;
    if (king < 0) return g;
    uint64_t cps = 0;
    for (int origin = 0; origin < 64; origin++) {
        if (!p->sq[origin] || (p->sq[origin] >> 3) != side) continue;
        int type = PTYPE(p->sq[origin]);
        if (type == KING) continue;
        if (type == ROOK || type == QUEEN) {
            int df = abs((origin & 7) - (king & 7)), dr = abs((origin >> 3) - (king >> 3));
            dist_sum += df > dr ? df : dr; heavy++;
        }
        /* breadth first, counting shortest paths */
        int dist[64], paths[64] = {0}, queue[64], head = 0, tail = 0, to[64];
        uint64_t via[64];
        for (int i = 0; i < 64; i++) dist[i] = -1;
        dist[origin] = 0; paths[origin] = 1; queue[tail++] = origin;
        while (head < tail) {
            int u = queue[head++];
            if (dist[king] >= 0 && dist[u] >= dist[king]) break;
            if (dist[u] >= GPP_MAXLEN || u == king) continue;
            int n = gpp_steps(p, type, side, u, origin, king, to, via);
            for (int i = 0; i < n; i++) {
                int v = to[i];
                if (dist[v] < 0) { dist[v] = dist[u] + 1; queue[tail++] = v; }
                if (dist[v] == dist[u] + 1) paths[v] += paths[u];
            }
        }
        if (dist[king] < 0) continue;
        g.nav += paths[king];
        /* walk the shortest paths back from the king, collecting their squares */
        uint64_t on = 1ULL << king;
        for (int k = tail - 1; k >= 0; k--) {
            int u = queue[k];
            if (dist[u] >= dist[king]) continue;
            int n = gpp_steps(p, type, side, u, origin, king, to, via);
            for (int i = 0; i < n; i++)
                if (dist[to[i]] == dist[u] + 1 && (on >> to[i] & 1)) {
                    on |= 1ULL << u;
                    cps |= via[i] | 1ULL << to[i];
                }
        }
        cps &= ~(1ULL << king);
    }
    for (int sq = 0; sq < 64; sq++) {
        if (!(cps >> sq & 1)) continue;
        int dcp = 0;
        if (p->sq[sq] && (p->sq[sq] >> 3) == side) dcp = 1;
        else {
            for (int a = 0; a < 64; a++)
                if (a != sq && p->sq[a] && (p->sq[a] >> 3) != side && gpp_guards(p, a, sq)) dcp++;
        }
        if (dcp) { g.ncp++; g.dcp += dcp; }
    }
    if (heavy) g.ad = (double)dist_sum / heavy;
    double rr = g.dcp * g.ad;
    g.ps = g.nav / (rr < 1.0 ? 1.0 : rr);
    return g;
}
static int gpp_eval(const Pos *p) {
    double v = GPP_SCALE * (gpp_measure(p, p->side).ps - gpp_measure(p, p->side ^ 1).ps);
    return v > GPP_CAP ? GPP_CAP : v < -GPP_CAP ? -GPP_CAP : (int)v;
}
static int is_capture(const Pos *p, Move m) {
    return p->sq[MTO(m)] || (PTYPE(p->sq[MFROM(m)]) == PAWN && (MFROM(m) & 7) != (MTO(m) & 7));
}
static int move_order_key(const Pos *p, Move m) {
    int v = PTYPE(p->sq[MTO(m)]);
    return (is_capture(p, m) ? 1000 + 10 * VAL[v ? v : PAWN] - VAL[PTYPE(p->sq[MFROM(m)])] / 10 : 0) + (MPROMO(m) ? 800 : 0);
}
static void order_moves(const Pos *p, Move *l, int n) {
    int key[256];
    for (int i = 0; i < n; i++) key[i] = move_order_key(p, l[i]);
    for (int i = 0; i < n; i++) {                                    /* selection sort, n is small */
        int b = i; for (int j = i + 1; j < n; j++) if (key[j] > key[b]) b = j;
        int tk = key[i]; key[i] = key[b]; key[b] = tk; Move tm = l[i]; l[i] = l[b]; l[b] = tm;
    }
}
#define MLM_CP 2              /* centipawns per legal move at the search horizon */
/* Legal moves `side` would have if it were its turn in p. */
static int mlm_mobility(const Pos *p, int side) {
    Pos q = *p;
    if (q.side != side) { q.side = (uint8_t)side; q.ep = -1; }
    Move l[256]; int n = gen_legal(&q, l), count = 0;
    for (int i = 0; i < n; i++)
        if (PTYPE(q.sq[MTO(l[i])]) != KING) count++;       /* after a check: no king capture */
    return count;
}
/* Quiet-move ordering: two killers per ply and a from/to history, shared by the
 * search threads.  They change only the order, so scores stay the same. */
#define ORDER_PLIES 128
static _Atomic(Move) killers[ORDER_PLIES][2];
static atomic_int history[2][64][64];
static void order_reset(void) {
    for (int i = 0; i < ORDER_PLIES; i++) { atomic_store(&killers[i][0], 0); atomic_store(&killers[i][1], 0); }
    for (int c = 0; c < 2; c++)
        for (int f = 0; f < 64; f++)
            for (int t = 0; t < 64; t++) atomic_store(&history[c][f][t], 0);
}
static void order_search_moves(const Pos *p, Move *l, int n, int ply) {
    int key[256];
    Move k0 = 0, k1 = 0;
    if (ply < ORDER_PLIES) {
        k0 = atomic_load_explicit(&killers[ply][0], memory_order_relaxed);
        k1 = atomic_load_explicit(&killers[ply][1], memory_order_relaxed);
    }
    for (int i = 0; i < n; i++) {
        int tactical = move_order_key(p, l[i]);
        key[i] = tactical ? 2000000 + tactical : l[i] == k0 ? 1900000 : l[i] == k1 ? 1800000
               : atomic_load_explicit(&history[p->side][MFROM(l[i])][MTO(l[i])], memory_order_relaxed);
    }
    for (int i = 0; i < n; i++) {
        int b = i; for (int j = i + 1; j < n; j++) if (key[j] > key[b]) b = j;
        int tk = key[i]; key[i] = key[b]; key[b] = tk; Move tm = l[i]; l[i] = l[b]; l[b] = tm;
    }
}
static void order_cutoff(const Pos *p, Move m, int depth, int ply) {
    if (is_capture(p, m) || MPROMO(m)) return;
    if (ply < ORDER_PLIES) {
        Move k0 = atomic_load_explicit(&killers[ply][0], memory_order_relaxed);
        if (k0 != m) {
            atomic_store_explicit(&killers[ply][1], k0, memory_order_relaxed);
            atomic_store_explicit(&killers[ply][0], m, memory_order_relaxed);
        }
    }
    atomic_int *h = &history[p->side][MFROM(m)][MTO(m)];
    if (atomic_load_explicit(h, memory_order_relaxed) < 1000000)
        atomic_fetch_add_explicit(h, depth * depth, memory_order_relaxed);
}
static int qsearch(const Pos *p, int alpha, int beta, int qd) {
    int stand = static_eval(p);
    if (stand >= beta) return stand;
    if (stand > alpha) alpha = stand;
    if (qd <= 0 || nodes > node_limit || atomic_load_explicit(&nodes, memory_order_relaxed) > node_limit) return alpha;
    Move l[256]; int n = gen_legal(p, l);
    order_moves(p, l, n);
    for (int i = 0; i < n; i++) {
        if (!is_capture(p, l[i]) && !MPROMO(l[i])) continue;
        Pos c = make_move(p, l[i]); atomic_fetch_add_explicit(&nodes, 1, memory_order_relaxed);
        int v = -qsearch(&c, -beta, -alpha, qd - 1);
        if (v >= beta) return v;
        if (v > alpha) alpha = v;
    }
    return alpha;
}
static int negamax(const Pos *p, int depth, int alpha, int beta, int ply, const PieceTrack *track) {
    atomic_fetch_add_explicit(&nodes, 1, memory_order_relaxed);
    Move l[256]; int n = gen_legal(p, l);
    if (!n) return in_check(p, p->side) ? -30000 + ply : 0;
    if (p->half >= 100) return 0;
    if (depth <= 0 && fa_leaf)          /* a checking move that mates is not a capture */
        for (int i = 0; i < n; i++) {
            Pos c = make_move(p, l[i]);
            Move out[256];
            if (in_check(&c, c.side) && !gen_legal(&c, out)) return 30000 - ply - 1;
        }
    if (depth <= 0) {
        /* The mode's horizon term does not depend on the captures searched, so
         * the window is shifted by it: scores stay exact and qsearch can prune. */
        int term = 0;
        if (piece_economy_enabled && track) term += piece_economy_eval(p, track);
        if (gpp_enabled) term += gpp_eval(p);
        if (qm_enabled) term += qm_eval(p);
        if (mlm_enabled) term += (p->side == mlm_side ? MLM_CP : -MLM_CP) * mlm_mobility(p, mlm_side);
        return qsearch(p, alpha - term, beta - term, 4) + term;
    }
    order_search_moves(p, l, n, ply);
    int best = -32000;
    for (int i = 0; i < n; i++) {
        Pos c = make_move(p, l[i]);
        PieceTrack child_track;
        const PieceTrack *next_track = track;
        if (piece_economy_enabled && track) {
            child_track = *track;
            piece_track_move(p, l[i], &child_track);
            next_track = &child_track;
        }
        int v;
        /* A quiet move that touches no listed path is looked at one ply less
         * deeply first, and in full only if it then looks better than alpha. */
        if (fa_reduce && i && depth >= 3 && !((fa_mask >> MFROM(l[i]) | fa_mask >> MTO(l[i])) & 1)
            && !is_capture(p, l[i]) && !MPROMO(l[i]) && !in_check(&c, c.side) && !in_check(p, p->side)) {
            v = -negamax(&c, depth - 2, -alpha - 1, -alpha, ply + 1, next_track);
            if (v > alpha) v = -negamax(&c, depth - 1, -beta, -alpha, ply + 1, next_track);
        } else
            v = -negamax(&c, depth - 1, -beta, -alpha, ply + 1, next_track);
        if (v > best) best = v;
        if (best > alpha) alpha = best;
        if (alpha >= beta) order_cutoff(p, l[i], depth, ply);
        if (alpha >= beta || nodes > node_limit || atomic_load_explicit(&nodes, memory_order_relaxed) > node_limit) break;
    }
    return best;
}
/* ---------- multithreading: young brothers wait ----------
 * The first root move of a depth is searched alone to get a bound; the others
 * are handed out one at a time and share the best score found so far.  Each is
 * searched against (best - 1), so an equal score still comes back exact and the
 * earlier move in `order` wins the tie, as in the sequential search. */
typedef struct {
    int nc, d;
    const Pos *p;
    const Move *order;
    const PieceTrack *root_track;
    atomic_int next;
    pthread_mutex_t lock;
    int alpha, bi;                       /* guarded by lock */
    int score[256];
    char bound[256];                     /* score is only an upper bound */
    SearchState *st;                     /* the ballot's own search state */
} RootShare;

static void root_search(RootShare *s, int i) {
    pthread_mutex_lock(&s->lock);
    int lo = s->alpha > -32000 ? s->alpha - 1 : -32000;
    pthread_mutex_unlock(&s->lock);
    Pos c = make_move(s->p, s->order[i]);
    PieceTrack child_track = *s->root_track;
    if (piece_economy_enabled) piece_track_move(s->p, s->order[i], &child_track);
    int v = -negamax(&c, s->d - 1, -32000, -lo, 1, piece_economy_enabled ? &child_track : NULL);
    if (atomic_load_explicit(&nodes, memory_order_relaxed) > node_limit) return;   /* cut short: not a score */
    pthread_mutex_lock(&s->lock);
    s->score[i] = v;
    s->bound[i] = lo > -32000 && v <= lo;
    if (!s->bound[i] && (v > s->alpha || (v == s->alpha && i < s->bi))) { s->alpha = v; s->bi = i; }
    pthread_mutex_unlock(&s->lock);
}

static void *root_worker(void *arg) {
    RootShare *s = arg;
    ss = s->st;
    int i;
    while (atomic_load_explicit(&nodes, memory_order_relaxed) <= node_limit &&
           (i = atomic_fetch_add(&s->next, 1)) < s->nc)
        root_search(s, i);
    return NULL;
}

static long brute_force_par(const Pos *p, int nc, const PieceTrack *root_track,
                            Move *order, Move *best) {
    pthread_t tid[64];
    int nt = threads < 64 ? threads : 64;
    RootShare s = { .nc = nc, .p = p, .order = order, .root_track = root_track,
                    .st = ss, .lock = PTHREAD_MUTEX_INITIALIZER };
    for (int d = 1; d <= max_depth; d++) {
        s.d = d; s.alpha = -32000; s.bi = nc;
        atomic_store(&s.next, 1);
        root_search(&s, 0);
        int started = 0;
        for (int t = 0; t < nt && t < nc - 1; t++)
            if (pthread_create(&tid[started], NULL, root_worker, &s) == 0) started++;
        if (!started) root_worker(&s);                               /* degrade to sequential */
        for (int t = 0; t < started; t++) pthread_join(tid[t], NULL);
        int ok = atomic_load(&nodes) <= node_limit;
        if (trace) {
            char line[640]; line[0] = 0;
            for (int i = 0; i < nc && ok; i++) {
                char ms[8]; move_to_str(order[i], ms); size_t L = strlen(line);
                if (L < 560) snprintf(line + L, sizeof line - L, " %s:%s%d", ms, s.bound[i] ? "<=" : "", s.score[i]);
            }
            if (!ok) tprintf("    depth %d: node budget (%ld) exhausted, keeping the result of depth %d\n", d, node_limit, d - 1);
            else tprintf("    depth %d:%s   [%ld nodes, %d threads]\n", d, line, atomic_load(&nodes), nt);
        }
        if (!ok || s.bi >= nc) break;
        Move t = order[s.bi]; for (int i = s.bi; i > 0; i--) order[i] = order[i - 1]; order[0] = t;   /* best first */
        *best = t;
        if (s.alpha > 29000) break;                                  /* mate found */
    }
    return atomic_load(&nodes);
}

/* iterative deepening over the given root moves (the narrowed set); replies are full width.
 * Only completed depths count; ties keep the CoEn order of `cand`. */
static Move brute_force(const Pos *p, const Move *cand, int nc) {
    Move best = cand[0], order[256]; memcpy(order, cand, sizeof(Move) * (size_t)nc);
    PieceTrack root_track; piece_track_init(p, &root_track);
    atomic_store(&nodes, 0); bf_calls++;
    order_reset();
    mlm_side = p->side;
    if (trace && mlm_enabled)
        tprintf("    max-legal-moves: on (%d cp per own legal move at the horizon)\n", MLM_CP);
    if (trace && piece_economy_enabled)
        tprintf("    piece-economy: on (repeat cost %d cp; checking tempo + mobility)\n", pe_repeat_cost);
    if (trace && gpp_enabled)
        for (int c = 0; c < 2; c++) {
            Gpp g = gpp_measure(p, c ? p->side ^ 1 : p->side);
            tprintf("    good-positional-pressure: %s PS=%.3f (NAV=%d NCP=%d sum DCP=%d AD=%.2f)\n",
                   (c ? p->side ^ 1 : p->side) == WHITE ? "white" : "black", g.ps, g.nav, g.ncp, g.dcp, g.ad);
        }
    if (threads > 1) {
        atomic_store(&nodes, 0);
        brute_force_par(p, nc, &root_track, order, &best);
        bf_nodes += atomic_load(&nodes);
        if (trace) { char b[8]; move_to_str(best, b); tprintf("  path: brute force picked %s\n", b); }
        return best;
    }
    atomic_store(&nodes, 0);
    for (int d = 1; d <= max_depth; d++) {
        int alpha = -32000, bi = -1, ok = 1; char line[640]; line[0] = 0;
        for (int i = 0; i < nc; i++) {
            Pos c = make_move(p, order[i]);
            PieceTrack child_track = root_track;
            if (piece_economy_enabled) piece_track_move(p, order[i], &child_track);
            int v = -negamax(&c, d - 1, -32000, -alpha, 1,
                             piece_economy_enabled ? &child_track : NULL);
            if (atomic_load(&nodes) > node_limit) { ok = 0; break; }
            if (trace) { char ms[8]; move_to_str(order[i], ms); size_t L = strlen(line); if (L < 560) snprintf(line + L, sizeof line - L, " %s:%s%d", ms, v > alpha ? "" : "<=", v); }
            if (v > alpha) { alpha = v; bi = i; }
        }
        if (trace) {
            if (!ok) tprintf("    depth %d: node budget (%ld) exhausted, keeping the result of depth %d\n", d, node_limit, d - 1);
            else tprintf("    depth %d:%s   [%ld nodes]\n", d, line, atomic_load(&nodes));
        }
        if (!ok || bi < 0) break;
        best = order[bi];
        Move t = order[bi]; for (int i = bi; i > 0; i--) order[i] = order[i - 1]; order[0] = t;   /* best first */
        if (alpha > 29000) break;                                    /* mate found */
    }
    bf_nodes += atomic_load(&nodes);
    if (trace) { char b[8]; move_to_str(best, b); tprintf("  path: brute force picked %s\n", b); }
    return best;
}

/* ---------- piece-economy opening guidance: forest/perhaps prefixes ----------
 * New --piece-economy logic, applied from the start of the game:
 *   1.  follow the forest/perhaps prefix with the fewest moves per piece;
 *   1.1 prefer prefixes recorded for the won side;
 *   1.2 fall back to draw prefixes;
 *   1.3 when no prefix matches the position, the original piece-economy
 *       behavior (the repeat-cost horizon evaluator above) applies unchanged.
 * Each perhaps line is stored at the length of the whole game it came from,
 * so guidance can span an entire game; absurdly longer lines are truncated
 * at PE_PFX_MOVES, never fatal.
 * Length rule of the forest/perhaps guidance: the length of the new prefix
 * (the line it follows) reaches the length of the new game plus the 2nd
 * moment - two plies beyond the ply the game has reached.  While the prefix
 * is that long, it is weighed against the bare piece-economy behavior at
 * every ply (the opponent's replies may differ from the recorded game: the
 * positions are matched by hash, so the line is re-consulted wherever the
 * game actually lands).  Once the prefix is exhausted - shorter than the
 * length of the new game + the 2nd moment - the original piece-economy
 * behavior takes over for the rest of the game.
 * If a given prefix provides an illegal move - the line is dropped at load
 * and the suggested move is re-checked for legality at every consultation -
 * the engine switches to the original behavior of --piece-economy.
 * "Moves per piece" is measured on the recorded side's own moves of the line
 * with the same stable piece identities the BF evaluator uses: first the
 * smallest maximum moves by a single piece, then the fewest repeated moves.
 * Positions are matched by Chessy's full position hash (side to move,
 * castling, en passant), so a branch is consulted again after transpositions.
 * Acceptable length: --prefix-len m (default 100) is a minimum length in plies
 * for a recorded line to be an acceptable prefix - lines with fewer than m
 * plies are cut off from exact prefix, sub-prefix and fusion alike.
 * The prefix is a preference, not an obligation: an explicit EXACT_PREFIX
 * continuation and a mate in hand still take precedence.  Two looser steps
 * sit between the exact prefix and the fallback: the sub-prefix switch (a
 * same-side line at a moment its own pieces stood as ours do now; --no-sub-prefix)
 * and fusion (a move that tries to get back into a line; --no-fusion), subject
 * to the same gates. */
#define PE_PFX_MAX 200000
#define PE_PFX_MOVES 768              /* whole-game lines; longest recording is 721 plies */
typedef struct {                        /* a line being replayed */
    Move mv[PE_PFX_MOVES];              /* the stored line, from the initial position */
    uint64_t h[PE_PFX_MOVES / 2];       /* positions where the recorded side is to move */
    uint64_t form[PE_PFX_MOVES / 2];    /* the recorded side's own pieces there (sub-prefix key) */
    Move next[PE_PFX_MOVES / 2];         /* the recorded side's move there */
    long observations;
    int nm, nh, side, won;              /* won: 1 = result "win", 0 = "draw" */
    int max_moves, repeat_moves;         /* piece-economy concentration of the line */
} PeWide;
typedef struct {                        /* a loaded line: the same, at its real length */
    const Move *mv;
    const uint64_t *h, *form;
    const Move *next;
    long observations;
    int nm, nh, side, won;
    int max_moves, repeat_moves;
} PePfx;
static PePfx pe_pfx[PE_PFX_MAX];
static int pe_pfx_count, pe_pfx_on;
static int pe_building;              /* building forest.bin: index every line fully */

/* Is prefix a a better guide than b?  The won side first (1.1), then the
 * fewest moves per piece (1), then observations, then the line itself so the
 * choice stays deterministic. */
static int pe_pfx_prefers(const PePfx *a, const PePfx *b) {
    if (a->won != b->won) return a->won;
    if (a->max_moves != b->max_moves) return a->max_moves < b->max_moves;
    if (a->repeat_moves != b->repeat_moves) return a->repeat_moves < b->repeat_moves;
    if (a->observations != b->observations) return a->observations > b->observations;
    int n = a->nm < b->nm ? a->nm : b->nm;
    for (int i = 0; i < n; i++) if (a->mv[i] != b->mv[i]) return a->mv[i] < b->mv[i];
    return a->nm < b->nm;
}

/* Moves by a single piece of `side`: the "moves per piece" pace, measured
 * either on the game so far (PeV) or on a prefix line (PreV). */
static int moves_per_piece_for(const Pos *p, const PieceTrack *t, int side) {
    int mx = 0;
    for (int sq = 0; sq < 64; sq++) {
        int pc = p->sq[sq];
        if (!pc || PCOL(pc) != side) continue;
        int id = t->id_at[sq];
        if (id && t->moves[id] > mx) mx = t->moves[id];
    }
    return mx;
}
/* Total moves in the track: the ply the game has reached. */
static int track_ply(const PieceTrack *t) {
    int n = 0;
    for (int id = 1; id <= 64; id++) n += t->moves[id];
    return n;
}

/* Where `side`'s pieces stand, and nothing else: no rival pieces, move number
 * or clocks, so the same formation matches however and whenever it arose. */
static uint64_t formation_key(const Pos *p, int side) {
    uint64_t key = 0;
    for (int sq = 0; sq < 64; sq++) {
        if (!p->sq[sq] || PCOL(p->sq[sq]) != side) continue;
        uint64_t z = (uint64_t)(sq * 16 + p->sq[sq] + 1) * 0x9e3779b97f4a7c15ULL;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        key ^= z ^ (z >> 31);
    }
    return key;
}

/* Single-move legality check equivalent to membership in gen_legal, but
 * without testing every other pseudo-legal move (~25x faster on bulk load).
 * Castling falls back to gen_legal since it happens at most twice per game. */
static int pe_move_legal(const Pos *p, Move m) {
    int from = MFROM(m), to = MTO(m), promo = MPROMO(m);
    int pc = p->sq[from], t = PTYPE(pc);
    if (!pc || PCOL(pc) != p->side || from == to) return 0;
    int cap = p->sq[to];
    if (cap && (PCOL(cap) == p->side || PTYPE(cap) == KING)) return 0;
    int r = from >> 3, f = from & 7, tr = to >> 3, tf = to & 7;
    int dr = tr - r, df = tf - f, adr = dr < 0 ? -dr : dr, adf = df < 0 ? -df : df;
    if (t == PAWN) {
        int dir = p->side == WHITE ? 1 : -1;
        int promr = p->side == WHITE ? 7 : 0, startr = p->side == WHITE ? 1 : 6;
        if (promo) {
            if (tr != promr || promo < KNIGHT || promo > QUEEN) return 0;
        } else if (tr == promr) return 0;
        if (df == 0) {
            if (adr != 1 && !(r == startr && adr == 2)) return 0;
            if (p->sq[from + 8 * dir] || (adr == 2 && p->sq[from + 16 * dir])) return 0;
        } else {
            if (adf != 1) return 0;
            if (!cap) {
                if (to != p->ep || p->sq[to - 8 * dir] != (PAWN | ((p->side ^ 1) << 3))) return 0;
            }
        }
    } else {
        if (promo) return 0;
        if (t == KNIGHT) { if (!((adr == 2 && adf == 1) || (adr == 1 && adf == 2))) return 0; }
        else if (t == KING) {
            if (adr <= 1 && adf <= 1) { /* normal king step */ }
            else if (adr == 0 && (df == 2 || df == -2)) {
                Move l[256]; int nl = gen_legal(p, l);
                for (int i = 0; i < nl; i++) if (l[i] == m) goto check_king;
                return 0;
            } else return 0;
        }
        else if (t == BISHOP) { if (adr != adf) return 0; }
        else if (t == ROOK) { if (adr != 0 && adf != 0) return 0; }
        else if (t == QUEEN) { if (!(adr == adf || adr == 0 || adf == 0)) return 0; }
        else return 0;
        if (t == BISHOP || t == ROOK || t == QUEEN) {
            int sr = dr ? (dr > 0 ? 1 : -1) : 0, sf = df ? (df > 0 ? 1 : -1) : 0;
            for (int cr = r + sr, cf = f + sf; cr != tr || cf != tf; cr += sr, cf += sf)
                if (p->sq[cr * 8 + cf]) return 0;
        }
    }
check_king:;
    Pos q = make_move(p, m);
    return !in_check(&q, p->side);
}

/* Replay the line from the initial position, index every own move and score
 * the line's move concentration.  An illegal line is simply not a usable
 * guide; it is dropped, never fatal - which means the original piece-economy
 * behavior keeps applying for the positions it would have covered. */
static int pe_pfx_build(const Move *mv, int nm, int side, int won, long obs, PeWide *e, int guide) {               /* kicks only read mv/nm/side/won */
    memset(e, 0, guide ? sizeof *e : offsetof(PeWide, h));
    Pos pos; pos_from_fen(&pos, START_FEN);
    PieceTrack own;
    if (guide) piece_track_init(&pos, &own);
    for (int i = 0; i < nm; i++) {
        if (!pe_move_legal(&pos, mv[i])) return 0;
        Move m = mv[i];
        if (guide && pos.side == side) {
            if (e->nh < PE_PFX_MOVES / 2) {
                e->h[e->nh] = pos_hash(&pos);
                e->form[e->nh] = formation_key(&pos, side);
                e->next[e->nh] = m;
                e->nh++;
            }
            piece_track_move(&pos, m, &own);
        }
        e->mv[i] = m;
        pos = make_move(&pos, m);
    }
    if (guide) for (int id = 1; id <= 64; id++) {
        if (own.moves[id] > e->max_moves) e->max_moves = own.moves[id];
        if (own.moves[id] > 1) e->repeat_moves += own.moves[id] - 1;
    }
    e->nm = nm > PE_PFX_MOVES ? PE_PFX_MOVES : nm;
    e->side = side; e->won = won; e->observations = obs;
    return 1;
}
/* Loaded lines are collected from the SQLite shards first (up to PE_PFX_MAX),
 * replayed straight into pe_pfx[] by workers (each line is an independent walk
 * from the initial position), then compacted in place in shard/row order. */
typedef struct { Move mv[PE_PFX_MOVES]; int nm, side, won; long obs; } PeRaw;
static PeRaw *pe_raw; static int pe_raw_n, pe_raw_cap;

typedef struct { PeRaw *raw; PePfx *out; int first, end, guide; } PePfxWorker;
/* One block per line: h, form (8-byte), then next and mv. */
static int pe_pfx_pack(const PeWide *w, PePfx *e) {
    size_t own = (size_t)w->nh, plies = (size_t)w->nm;
    char *blk = malloc(own * 2 * sizeof(uint64_t) + (own + plies) * sizeof(Move));
    if (!blk) return 0;
    uint64_t *h = (uint64_t *)blk, *form = h + own;
    Move *next = (Move *)(form + own), *mv = next + own;
    memcpy(h, w->h, own * sizeof *h); memcpy(form, w->form, own * sizeof *form);
    memcpy(next, w->next, own * sizeof *next); memcpy(mv, w->mv, plies * sizeof *mv);
    *e = (PePfx){mv, h, form, next, w->observations, w->nm, w->nh, w->side, w->won, w->max_moves, w->repeat_moves};
    return 1;
}
static void *pe_pfx_worker(void *arg) {
    PePfxWorker *w = arg;
    PeWide *tmp = malloc(sizeof *tmp);
    for (int i = w->first; i < w->end; i++) {      /* contiguous slice: no false sharing */
        PeRaw *r = &w->raw[i];
        w->out[i].nm = 0;
        if (tmp && pe_pfx_build(r->mv, r->nm, r->side, r->won, r->obs, tmp, w->guide) && !pe_pfx_pack(tmp, &w->out[i]))
            w->out[i].nm = 0;
    }
    free(tmp);
    return NULL;
}

/* Moves per piece of the recorded side at a given ply: replay the line from
 * the start up to that ply, the same walk pe_pfx_build does at load time. */
static int pe_pfx_pace_at(const PePfx *e, int ply) {
    Pos pos; pos_from_fen(&pos, START_FEN);
    PieceTrack own; piece_track_init(&pos, &own);
    int upto = e->nm < ply ? e->nm : ply;
    for (int i = 0; i < upto; i++) {
        Move m = e->mv[i];
        if (!m) break;                      /* an illegal line never reaches the table */
        if (pos.side == e->side) piece_track_move(&pos, m, &own);
        pos = make_move(&pos, m);
    }
    return moves_per_piece_for(&pos, &own, e->side);
}

/* SQLite reader for forest/perhaps shards: table `perhaps` rows carry packed
 * little-endian uint16 moves (from | to<<6 | promo<<12, matching chess.h MV). */
static void pe_raw_push(const Move *mv, int nm, int side, int won, long obs) {
    if (pe_raw_n >= PE_PFX_MAX) return;
    if (nm > PE_PFX_MOVES) nm = PE_PFX_MOVES;
    if (nm <= 0) return;
    if (pe_raw_n == pe_raw_cap) {
        int nc = pe_raw_cap ? pe_raw_cap * 2 : 4096;
        PeRaw *nr = realloc(pe_raw, sizeof(PeRaw) * (size_t)nc);
        if (!nr) return;
        pe_raw = nr; pe_raw_cap = nc;
    }
    memcpy(pe_raw[pe_raw_n].mv, mv, sizeof(Move) * (size_t)nm);
    pe_raw[pe_raw_n].nm = nm; pe_raw[pe_raw_n].side = side;
    pe_raw[pe_raw_n].won = won; pe_raw[pe_raw_n].obs = obs;
    pe_raw_n++;
}

static void pe_pfx_load_db(const char *file) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(file, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        fprintf(stderr, "chessy: cannot open perhaps database %s\n", file);
        if (db) sqlite3_close(db);
        return;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT side, result, observations, moves FROM perhaps",
                           -1, &st, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return;                     /* absent table or non-SQLite file: skip */
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *side_s = (const char *)sqlite3_column_text(st, 0);
        const char *res_s = (const char *)sqlite3_column_text(st, 1);
        long obs = (long)sqlite3_column_int64(st, 2);
        const unsigned char *blob = sqlite3_column_blob(st, 3);
        int nm = sqlite3_column_bytes(st, 3) / 2;
        int side = side_s && !strcmp(side_s, "white") ? WHITE :
                   side_s && !strcmp(side_s, "black") ? BLACK : -1;
        int won = res_s && !strcmp(res_s, "win") ? 1 :
                  res_s && !strcmp(res_s, "draw") ? 0 : -1;
        if (side < 0 || won < 0 || nm <= 0 || !blob) continue;
        if (nm > PE_PFX_MOVES) nm = PE_PFX_MOVES;
        Move mv[PE_PFX_MOVES];
        for (int i = 0; i < nm; i++)
            mv[i] = (Move)(blob[2 * i] | ((uint16_t)blob[2 * i + 1] << 8));
        pe_raw_push(mv, nm, side, won, obs);
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
}

/* Kick list, derived from the loaded forest/perhaps lines (CHESSY_KICK=none: off).
 * A "win" line is also a loss for the other side.  Blame the loser's move at the
 * latest point where another line did better or lasted longer. */
typedef struct { uint64_t h; Move m; double w, sum; int cnt, imm; } Kick;
static int from_prefix;                      /* last move came from the exact prefix */
static Kick *kick_tab;
static int kick_count;
static double kick_min = 1.0;                /* $CHESSY_KICK_MIN: refuse ranks below this */
#define KICK_NONE 1e9                        /* never ranked: best */
/* kick_tab is kept sorted by (h, m) for O(log K) lookup/insert. */
static int kick_find(uint64_t h, Move m, int *idx) {
    int lo = 0, hi = kick_count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (kick_tab[mid].h < h || (kick_tab[mid].h == h && kick_tab[mid].m < m)) lo = mid + 1;
        else hi = mid;
    }
    *idx = lo;
    return lo < kick_count && kick_tab[lo].h == h && kick_tab[lo].m == m;
}
static double kick_rank(uint64_t h, Move m) {
    int i;
    return kick_find(h, m, &i) ? kick_tab[i].w : KICK_NONE;
}
static int kicked(uint64_t h, Move m) { return kick_rank(h, m) < kick_min; }
/* --wall-kick: a move the kick list ranks below the threshold is refused.  A
 * move with no rank at all (KICK_NONE) is always kept. */
static int wall_refused(uint64_t h, Move m) { return kick_rank(h, m) < wall_kick; }
static int kick_cmp(const void *a, const void *b) {
    const PePfx *x = &pe_pfx[*(const int *)a], *y = &pe_pfx[*(const int *)b];
    for (int i = 0; i < x->nm && i < y->nm; i++)
        if (x->mv[i] != y->mv[i]) return x->mv[i] < y->mv[i] ? -1 : 1;
    return x->nm - y->nm;
}
static int kick_balance(const Pos *p, int side) {
    static const int val[8] = {0, 1, 3, 3, 5, 9, 0, 0};
    int v = 0;
    for (int i = 0; i < 64; i++)
        if (p->sq[i]) v += PCOL(p->sq[i]) == side ? val[PTYPE(p->sq[i])] : -val[PTYPE(p->sq[i])];
    return v;
}
/* The fatal blow: the move after which the loser stays a piece or more down,
 * else the last move of the game. */
static int kick_fatal(const PePfx *e, int loser) {
    Pos p; pos_from_fen(&p, START_FEN);
    int fatal = -1;
    for (int i = 0; i < e->nm; i++) {
        p = make_move(&p, e->mv[i]);
        if (kick_balance(&p, loser) > -3) fatal = -1;
        else if (fatal < 0) fatal = i;
    }
    return fatal < 0 ? e->nm - 1 : fatal;
}
/* a piece or more gone, or mate, right after the move at `ply` and our recapture */
static int kick_immediate(Pos p, const PePfx *e, int ply) {
    int side = p.side, start = kick_balance(&p, side);
    for (int i = ply; i < e->nm && i < ply + 3; i++) {
        Move l[256];
        p = make_move(&p, e->mv[i]);
        if (p.side == side && in_check(&p, side) && !gen_legal(&p, l)) return 1;
    }
    return start - kick_balance(&p, side) >= 3;
}
static void kick_build(void) {
    const char *env = getenv("CHESSY_KICK");
    kick_count = 0;
    const char *min = getenv("CHESSY_KICK_MIN");
    if (min && atof(min) >= 0) kick_min = atof(min);
    if ((env && !strcmp(env, "none")) || pe_pfx_count < 2) return;
    int n = pe_pfx_count, cap = 0;
    int *ord = malloc(n * sizeof *ord), *lcp = calloc(n, sizeof *lcp);
    if (!ord || !lcp) { free(ord); free(lcp); return; }
    for (int i = 0; i < n; i++) ord[i] = i;
    qsort(ord, n, sizeof *ord, kick_cmp);
    for (int i = 0; i + 1 < n; i++) {                /* moves shared with the next line */
        const PePfx *x = &pe_pfx[ord[i]], *y = &pe_pfx[ord[i + 1]];
        while (lcp[i] < x->nm && lcp[i] < y->nm && x->mv[lcp[i]] == y->mv[lcp[i]]) lcp[i]++;
    }
    for (int a = 0; a < n; a++) {
        const PePfx *e = &pe_pfx[ord[a]];
        if (!e->won) continue;
        int winner = e->side, loser = !winner, lo = a, hi = a;
        int fatal = kick_fatal(e, loser), lastply = -1;
        Pos phist[PE_PFX_MOVES];
        pos_from_fen(&phist[0], START_FEN);
        for (int j = 0; j < e->nm; j++) phist[j + 1] = make_move(&phist[j], e->mv[j]);
        for (int d = e->nm - 1; d >= 2; d--) {
            int ply = (d & 1) == loser ? d : d + 1, better = 0, longer = 0;
            for (;;) {                               /* lines that leave exactly at d or deeper */
                const PePfx *o;
                if (lo > 0 && lcp[lo - 1] >= d) o = &pe_pfx[ord[--lo]];
                else if (hi + 1 < n && lcp[hi] >= d) o = &pe_pfx[ord[++hi]];
                else break;
                if (o->nm <= d || o->mv[d] == e->mv[d]) continue;
                if (o->side == loser) better = 1;          /* it won or drew */
                else if (!o->won) continue;
                else if ((d & 1) == loser && o->nm > e->nm && o->nm > longer) longer = o->nm;
            }
            if (ply >= e->nm || (!better && !longer)) continue;
            int held = 0;                            /* this move has drawn or won: keep it */
            for (int k = lo; k <= hi && !held; k++) {
                const PePfx *o = &pe_pfx[ord[k]];
                if ((o->won && o->side == winner) || o->nm <= ply) continue;
                int i = 0;
                while (i <= ply && o->mv[i] == e->mv[i]) i++;
                held = i > ply;
            }
            if (held || ply == lastply) continue;     /* count a game once */
            lastply = ply;
            Pos p = phist[ply];
            int imm = kick_immediate(p, e, ply);
            if (!imm && ply > fatal) continue;
            uint64_t h = pos_hash(&p);
            int k;
            if (!kick_find(h, e->mv[ply], &k)) {
                if (kick_count == cap) {
                    cap = cap ? cap * 2 : 256;
                    Kick *t = realloc(kick_tab, cap * sizeof *t);
                    if (!t) break;
                    kick_tab = t;
                }
                memmove(&kick_tab[k + 1], &kick_tab[k], (size_t)(kick_count - k) * sizeof *kick_tab);
                kick_tab[k] = (Kick){h, e->mv[ply], 0, 0, 0, 0};
                kick_count++;
            }
            kick_tab[k].imm |= imm;
            kick_tab[k].sum += fatal - ply;
            kick_tab[k].cnt++;
        }
    }
    free(ord); free(lcp);
    for (int i = 0; i < kick_count; i++)         /* rank = mean plies to the fatal loss */
        kick_tab[i].w = kick_tab[i].imm ? 0 : kick_tab[i].sum / kick_tab[i].cnt;
    int top = 0, out = 0;
    for (int i = 0; i < kick_count; i++) { top += kick_tab[i].imm; out += kick_tab[i].w < kick_min; }
    fprintf(stderr, "chessy: forest/perhaps deviations ranked %d, immediate: %d, refused: %d\n", kick_count, top, out);
}

typedef struct { const uint64_t *key; const uint32_t *line; size_t n; } FzSet;
static FzSet fz_exact, fz_form;
static int fz_built;
static int fz_build(void);
/* ---------- forest.bin: the replayed forest, saved once and memory-mapped ----------
 * `chessy build-forest` writes it next to the shards (<dir>/forest.bin, or
 * <file>.bin).  It holds what loading computes: the lines at their real length,
 * the kick table and the fusion index.  With --forest-bin it is used while its signature
 * matches the shards (names, sizes, times) and the format; a stale one is
 * rebuilt after a normal load.  Without the flag it is never read or written. */
#define FB_VERSION 1            /* bump when the meaning of any stored field changes */
typedef struct {
    char magic[8];
    uint64_t sig, count, own, plies, kicks, exact, forms;
} FbHead;
typedef struct { uint64_t own, ply; long observations; int nm, nh, side, won, max_moves, repeat_moves; } FbLine;

static uint64_t fb_mix(uint64_t h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) { h ^= ((const unsigned char *)p)[i]; h *= 1099511628211ULL; }
    return h;
}
static uint64_t fb_signature(const char *path) {
    int fixed[6] = {FB_VERSION, PE_PFX_MAX, PE_PFX_MOVES, (int)sizeof(Move), (int)sizeof(Kick), (int)sizeof(FbLine)};
    uint64_t h = fb_mix(1469598103934665603ULL, fixed, sizeof fixed);
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    struct dirent **list = NULL;
    int n = S_ISDIR(st.st_mode) ? scandir(path, &list, NULL, alphasort) : 0;
    for (int i = -1; i < n; i++) {
        char full[2048];
        if (i < 0) { if (S_ISDIR(st.st_mode)) continue; snprintf(full, sizeof full, "%s", path); }
        else {
            size_t L = strlen(list[i]->d_name);
            int db = L > 3 && !strcmp(list[i]->d_name + L - 3, ".db");
            snprintf(full, sizeof full, "%s/%s", path, list[i]->d_name);
            h = db ? fb_mix(h, list[i]->d_name, L) : h;
            free(list[i]);
            if (!db) continue;
        }
        struct stat s;
        if (stat(full, &s) != 0) continue;
        uint64_t v[3] = {(uint64_t)s.st_size, (uint64_t)s.st_mtim.tv_sec, (uint64_t)s.st_mtim.tv_nsec};
        h = fb_mix(h, v, sizeof v);
    }
    if (n >= 0) free(list);
    return h;
}
static void fb_name(const char *path, char *out, size_t cap) {
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) snprintf(out, cap, "%s/forest.bin", path);
    else snprintf(out, cap, "%s.bin", path);
}
static int fb_put(FILE *f, const void *p, size_t bytes) {       /* sections start on 8 bytes */
    static const char zero[8];
    return fwrite(p, 1, bytes, f) == bytes && fwrite(zero, 1, -bytes & 7, f) == (-bytes & 7);
}
/* Writes the loaded forest.  Returns the file size, 0 on failure. */
static long fb_write(const char *bin, uint64_t sig) {
    if (!fz_build()) return 0;
    FbHead head = {"CHFOREST", sig, (uint64_t)pe_pfx_count, 0, 0, (uint64_t)kick_count, fz_exact.n, fz_form.n};
    FbLine *rec = malloc(((size_t)pe_pfx_count + 1) * sizeof *rec);
    if (!rec) return 0;
    for (int i = 0; i < pe_pfx_count; i++) {
        const PePfx *e = &pe_pfx[i];
        rec[i] = (FbLine){head.own, head.plies, e->observations, e->nm, e->nh, e->side, e->won, e->max_moves, e->repeat_moves};
        head.own += (uint64_t)e->nh; head.plies += (uint64_t)e->nm;
    }
    char tmp[2100];
    snprintf(tmp, sizeof tmp, "%s.%ld.tmp", bin, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    int ok = f && fb_put(f, &head, sizeof head) && fb_put(f, rec, (size_t)pe_pfx_count * sizeof *rec);
    free(rec);
    for (int part = 0; part < 4 && ok; part++) {       /* h, form, next, mv: each one pool */
        for (int i = 0; i < pe_pfx_count && ok; i++) {
            const PePfx *e = &pe_pfx[i];
            const void *p = part == 0 ? (const void *)e->h : part == 1 ? (const void *)e->form
                          : part == 2 ? (const void *)e->next : (const void *)e->mv;
            size_t bytes = part < 2 ? (size_t)e->nh * sizeof(uint64_t)
                         : (size_t)(part == 2 ? e->nh : e->nm) * sizeof(Move);
            ok = fwrite(p, 1, bytes, f) == bytes;
        }
        size_t all = part < 2 ? head.own * sizeof(uint64_t) : (part == 2 ? head.own : head.plies) * sizeof(Move);
        static const char zero[8];
        ok = ok && fwrite(zero, 1, -all & 7, f) == (-all & 7);
    }
    ok = ok && fb_put(f, kick_tab, (size_t)kick_count * sizeof *kick_tab)
            && fb_put(f, fz_exact.key, fz_exact.n * sizeof(uint64_t)) && fb_put(f, fz_exact.line, fz_exact.n * sizeof(uint32_t))
            && fb_put(f, fz_form.key, fz_form.n * sizeof(uint64_t)) && fb_put(f, fz_form.line, fz_form.n * sizeof(uint32_t));
    long size = ok ? ftell(f) : 0;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, bin) != 0) { remove(tmp); return 0; }
    return size;
}
/* 1 = loaded, 0 = no file, -1 = stale or damaged */
static int fb_read(const char *bin, uint64_t sig) {
    int fd = open(bin, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    FbHead head;
    if (fstat(fd, &st) != 0 || read(fd, &head, sizeof head) != (ssize_t)sizeof head ||
        memcmp(head.magic, "CHFOREST", 8) || head.sig != sig || head.count > PE_PFX_MAX ||
        head.own > (uint64_t)st.st_size || head.plies > (uint64_t)st.st_size || head.kicks > (uint64_t)st.st_size ||
        head.exact > head.own || head.forms > head.own) { close(fd); return -1; }
#define FB_PAD(b) (((size_t)(b) + 7) & ~(size_t)7)
    size_t len[11] = {sizeof head, head.count * sizeof(FbLine), head.own * 8, head.own * 8,
                      head.own * sizeof(Move), head.plies * sizeof(Move), head.kicks * sizeof(Kick),
                      head.exact * 8, head.exact * 4, head.forms * 8, head.forms * 4};
    size_t off[11], total = 0;
    for (int i = 0; i < 11; i++) { off[i] = total; total += FB_PAD(len[i]); }
    char *m = total == (size_t)st.st_size ? mmap(NULL, total, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (m == MAP_FAILED) return -1;
    const FbLine *rec = (const FbLine *)(m + off[1]);
    const uint64_t *h = (const uint64_t *)(m + off[2]), *form = (const uint64_t *)(m + off[3]);
    const Move *next = (const Move *)(m + off[4]), *mv = (const Move *)(m + off[5]);
    for (uint64_t i = 0; i < head.count; i++) {
        const FbLine *r = &rec[i];
        if (r->nm < 1 || r->nm > PE_PFX_MOVES || r->nh < 0 || r->own + (uint64_t)r->nh > head.own ||
            r->ply + (uint64_t)r->nm > head.plies) { munmap(m, total); return -1; }
        pe_pfx[i] = (PePfx){mv + r->ply, h + r->own, form + r->own, next + r->own,
                            r->observations, r->nm, r->nh, r->side, r->won, r->max_moves, r->repeat_moves};
    }
    pe_pfx_count = (int)head.count;
    pe_pfx_on = pe_pfx_count > 0;
    fz_exact = (FzSet){(const uint64_t *)(m + off[7]), (const uint32_t *)(m + off[8]), head.exact};
    fz_form = (FzSet){(const uint64_t *)(m + off[9]), (const uint32_t *)(m + off[10]), head.forms};
    fz_built = 1;
    const char *env = getenv("CHESSY_KICK"), *min = getenv("CHESSY_KICK_MIN");
    if (min && atof(min) >= 0) kick_min = atof(min);
    kick_count = 0;
    if ((env && !strcmp(env, "none")) || pe_pfx_count < 2) return 1;
    kick_tab = (Kick *)(m + off[6]);                     /* read only from here on */
    kick_count = (int)head.kicks;
    int top = 0, out = 0;
    for (int i = 0; i < kick_count; i++) { top += kick_tab[i].imm; out += kick_tab[i].w < kick_min; }
    fprintf(stderr, "chessy: forest/perhaps deviations ranked %d, immediate: %d, refused: %d\n", kick_count, top, out);
    return 1;
}

/* Loaded only when --piece-economy is on: the guidance is part of the
 * piece-economy logic.  An absent or malformed archive is never an error;
 * it only means the original piece-economy behavior applies (1.3). */
static void pe_pfx_load(void) {
    pe_pfx_count = pe_pfx_on = 0;
    if (!forest_enabled) return;           /* -no-forest: no archive, no kicks, no prefix steps */
    const char *kick = getenv("CHESSY_KICK");
    if (!guided() && kick && !strcmp(kick, "none")) return;   /* kicks apply in every mode */
    const char *path = getenv("CHESSY_PERHAPS");
    if (!path) path = "forest/perhaps";
    if (!*path || !strcmp(path, "none")) return;
    struct stat st;
    if (stat(path, &st) != 0) return;      /* an absent forest is a normal memoryless/fallback setup */
    char bin[2060];
    fb_name(path, bin, sizeof bin);
    uint64_t sig = fb_signature(path);
    int refresh = 0;
    if (!pe_building && pe_use_bin) {
        int got = fb_read(bin, sig);
        if (got == 1) return;
        if (got < 0) {
            fprintf(stderr, "chessy: %s is out of date: loading the shards and rebuilding it\n", bin);
            refresh = pe_building = 1;
            pe_pfx_count = 0;
        }
    }
    const char *keep_kick = getenv("CHESSY_KICK");
    int kicks_off = keep_kick && !strcmp(keep_kick, "none");
    pe_raw_n = 0;
    if (S_ISDIR(st.st_mode)) {
        struct dirent **list = NULL;
        int n = scandir(path, &list, NULL, alphasort);
        for (int i = 0; i < n; i++) {
            const char *nm = list[i]->d_name;
            size_t L = strlen(nm);
            if (L > 3 && !strcmp(nm + L - 3, ".db")) {
                char full[2048];
                snprintf(full, sizeof full, "%s/%s", path, nm);
                pe_pfx_load_db(full);
            }
            free(list[i]);
        }
        if (n >= 0) free(list);
    } else {
        pe_pfx_load_db(path);
    }
    if (pe_raw_n > 0) {
        int nt = threads > 1 ? threads : 8;
        if (nt > pe_raw_n) nt = pe_raw_n;
        if (nt > 64) nt = 64;
        pthread_t tid[64]; PePfxWorker w[64]; int started[64] = {0};
        for (int t = 0; t < nt; t++) {
            w[t] = (PePfxWorker){ pe_raw, pe_pfx, (int)((long long)pe_raw_n * t / nt),
                                  (int)((long long)pe_raw_n * (t + 1) / nt), guided() || pe_building };
            if (pthread_create(&tid[t], NULL, pe_pfx_worker, &w[t]) != 0) pe_pfx_worker(&w[t]);
            else started[t] = 1;
        }
        for (int t = 0; t < nt; t++) if (started[t]) pthread_join(tid[t], NULL);
        int out = 0;
        for (int i = 0; i < pe_raw_n; i++) if (pe_pfx[i].nm > 0) {
            if (out != i) pe_pfx[out] = pe_pfx[i];
            out++;
        }
        pe_pfx_count = out;
    }
    free(pe_raw); pe_raw = NULL; pe_raw_n = pe_raw_cap = 0;
    pe_pfx_on = pe_pfx_count > 0;
    if (pe_building && kicks_off) unsetenv("CHESSY_KICK");      /* the file holds the table */
    kick_build();
    if (refresh) {
        if (!fb_write(bin, sig)) fprintf(stderr, "chessy: could not write %s\n", bin);
        pe_building = 0;
    }
    if (pe_building && kicks_off) setenv("CHESSY_KICK", "none", 1);
    if (refresh && kicks_off) { setenv("CHESSY_KICK", "none", 1); kick_count = 0; }
}
/* The line's move at position h, or 0 when the line does not cover it. */
static Move pe_pfx_next(const PePfx *e, uint64_t h) {
    for (int k = 0; k < e->nh; k++)
        if (e->h[k] == h) return e->next[k];  /* the first revisit keeps the line's own order */
    return 0;
}
/* Initial prefix: drawn at random on the side's first move of a game among the
 * usable lines (long enough for gate 0) of the best result class whose moves
 * per piece stay within --tolerance-ratio of the least concentrated one.  The
 * drawn line is then followed for as long as it remains usable. */
static const PePfx *pe_pfx_picked;
static uint64_t pe_rnd_state;
static int pe_random_on = 1;          /* CHESSY_SEED=0 turns the draw off */
static void pe_pfx_pick(const Pos *p, const PieceTrack *gtrack) {
    if (!gtrack || track_ply(gtrack) >= 2) return;
    pe_pfx_picked = NULL;
    if (!pe_random_on) return;
    uint64_t h = pos_hash(p);
    static int pool[PE_PFX_MAX];
    int ply = track_ply(gtrack), n = 0, won = 0, low = INT_MAX;
    for (int i = 0; i < pe_pfx_count; i++) {
        const PePfx *e = &pe_pfx[i];
        if (e->nm < prefix_len || e->nm < ply + 2 || !pe_pfx_next(e, h)) continue;
        if (e->won > won) { won = e->won; low = INT_MAX; n = 0; }
        if (e->won < won) continue;
        if (e->max_moves < low) low = e->max_moves;
        pool[n++] = i;
    }
    int k = 0;
    for (int i = 0; i < n; i++)
        if ((double)low / (double)pe_pfx[pool[i]].max_moves >= tolerance_ratio) pool[k++] = pool[i];
    if (!k) return;
    uint64_t z = (pe_rnd_state += 0x9e3779b97f4a7c15ULL);      /* splitmix64 */
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    pe_pfx_picked = &pe_pfx[pool[(z ^ (z >> 31)) % (unsigned)k]];
}
/* ---------- strong openings: the chosen line, as a one-line PePfx ----------
 * The moves of the table lines are parsed and legality-checked once, then the
 * opening of the game is built into a PePfx for the engine's own colour - the
 * same position-hash consultation the perhaps prefix uses.  The draw happens on
 * the engine's first move of the game (track_ply < 2, the moment pe_pfx_pick
 * also uses), so a random opening is re-drawn every game and a named one is
 * simply rebuilt for the engine's colour. */
static Move SO_MOVE[N_OPENINGS][SO_MAX_PLIES];
static int SO_LEN[N_OPENINGS];
static int so_moves_loaded;
static void so_moves_init(void) {
    if (so_moves_loaded) return;
    so_moves_loaded = 1;
    for (int i = 0; i < N_OPENINGS; i++) {
        Pos pos; pos_from_fen(&pos, START_FEN);
        char buf[192]; snprintf(buf, sizeof buf, "%s", OPENINGS[i].moves);
        char *save = NULL;
        int nm = 0, bad = 0;
        for (char *tok = strtok_r(buf, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
            Move m = str_to_move(&pos, tok);
            if (!m || nm >= SO_MAX_PLIES) { bad = 1; break; }    /* dropped, never fatal */
            SO_MOVE[i][nm++] = m;
            pos = make_move(&pos, m);
        }
        if (!bad && nm) SO_LEN[i] = nm;
        else fprintf(stderr, "chessy: strong opening '%s' is not a legal line; ignoring it\n", OPENINGS[i].name);
    }
}
static PeWide so_wide;                /* the built line of the current game */
static PePfx so_line;
static int so_idx = -1;               /* the opening of the current game; -1 = none */
static int so_last_ply = -1;
static Move so_std_last;              /* 1.1: the last standard defense/attack move, for the info line */
static int so_std_kind;               /* 0 none, 1 attack, 2 defense, 3 development */
/* Is the game still on opening i, with a move of ours left in it? */
static int so_fits(const Pos *p, int i) {
    Pos w; pos_from_fen(&w, START_FEN);
    uint64_t h = pos_hash(p);
    for (int k = 0; k < SO_LEN[i]; k++) {
        if (pos_hash(&w) == h) return 1;
        w = make_move(&w, SO_MOVE[i][k]);
    }
    return 0;
}

static void strong_opening_pick(const Pos *p, const PieceTrack *gtrack) {
    if (!gtrack) return;
    int ply = track_ply(gtrack);
    if (so_idx >= 0 && (ply < 2 || ply < so_last_ply)) so_idx = -1;  /* a new game began */
    so_last_ply = ply;
    if (!strong_opening_on) return;
    so_moves_init();
    /* a drawn opening the game has left gives way to one it is still on */
    if (so_idx >= 0 && (strong_opening_named >= 0 || so_fits(p, so_idx))) return;
    int idx = strong_opening_named;
    if (idx < 0) {                    /* no name: draw among the openings that fit the moves played */
        int fit[N_OPENINGS], nf = 0;
        for (int i = 0; i < N_OPENINGS; i++) if (SO_LEN[i] && so_fits(p, i)) fit[nf++] = i;
        if (!nf) return;              /* none: an opening already chosen stays, for 1.1 */
        uint64_t z = (pe_rnd_state += 0x9e3779b97f4a7c15ULL);      /* splitmix64 */
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        idx = fit[(z ^ (z >> 31)) % (unsigned)nf];
    }
    if (idx < 0 || idx >= N_OPENINGS || !SO_LEN[idx]) return;
    if (!pe_pfx_build(SO_MOVE[idx], SO_LEN[idx], p->side, 1, 1, &so_wide, 1)) return;
    so_line = (PePfx){ so_wide.mv, so_wide.h, so_wide.form, so_wide.next, 1,
                       so_wide.nm, so_wide.nh, so_wide.side, 1, so_wide.max_moves, so_wide.repeat_moves };
    so_idx = idx;
}
/* The strong opening's move at this position, or 0 when the game is off the line. */
static Move strong_opening_move(const Pos *p) {
    return so_idx >= 0 ? pe_pfx_next(&so_line, pos_hash(p)) : 0;
}
/* The opponent's current threat: the best material it would win on its next
 * move if we passed.  The side is flipped for the one static question (en
 * passant cleared, as hold_area does); a position with our king in check
 * reports none - the reply is forced anyway, so the 1.1 defense never applies
 * there. */
static int so_opp_threat(const Pos *p) {
    if (in_check(p, p->side)) return 0;
    Pos q = *p;
    q.side ^= 1;
    q.ep = -1;
    return threat_of(&q, p->side);
}
/* The strong opening's own gates.  Curated theory lines - unlike the perhaps
 * prefix - are allowed to offer material: the Queen's Gambit c2c4 is a real
 * pawn offer that static exchange calls a loss, so gate 3 of pe_prefix_gate
 * (no more material loss than the mode's own move) and gate 4 (pace) do not
 * apply.  Legality, king safety, mate-in-one and the kick list still do. */
static const char *so_gate(const Pos *p, const Cand *cs, int n, Move pm) {
    int idx = -1;
    for (int i = 0; i < n; i++) if (cs[i].m == pm) { idx = i; break; }
    if (idx < 0) return "provides an illegal move";                     /* gate 1 */
    if (wall_refused(pos_hash(p), pm)) return "is on the kick list";
    Pos q = make_move(p, pm);
    if (in_check(&q, p->side)) return "leaves the king in check";       /* gate 2 */
    {
        Move lm[256];
        int cnt = gen_legal(&q, lm);
        Fatal fi;
        fatal_move_checker(&q, lm, cnt, p->side, &fi);
        if (fi.kind == 3) return "walks into mate in one";              /* gate 2 */
    }
    return NULL;
}

#define FA_DEPTH 3         /* safety: material search depth */
#define FA_MARGIN 50       /* and how far below its best score a move may be */
/* Shallow material search (the FA one) over all candidates: score[i] and the
 * best score.  The 1.1 defense and the development move must pass it. */
static int so_search(const Pos *p, const Cand *cs, int n, int *score) {
    long keep = node_limit;
    int best = -32000;
    node_limit = LONG_MAX;
    atomic_store(&nodes, 0);
    mlm_side = p->side;
    fa_leaf = 1;
    for (int i = 0; i < n; i++) {
        Pos c = make_move(p, cs[i].m);
        score[i] = -negamax(&c, FA_DEPTH - 1, -32000, 32000, 1, NULL);
        if (score[i] > best) best = score[i];
    }
    fa_leaf = 0;
    node_limit = keep;
    atomic_store(&nodes, 0);
    return best;
}
/* A normal opening move: castle, develop a knight or bishop, a c-f pawn. */
static int so_develops(const Pos *p, const Cand *c) {
    int from = MFROM(c->m), to = MTO(c->m), t = PTYPE(p->sq[from]);
    if (t == KING) return abs((to & 7) - (from & 7)) == 2;
    if (t == KNIGHT || t == BISHOP) return (from >> 3) == (p->side == WHITE ? 0 : 7);
    return t == PAWN && (to & 7) >= 2 && (to & 7) <= 5;
}
/* The guided move at this position: the drawn initial line while it is usable,
 * otherwise the best matching prefix's next own move.
 * Won-side prefixes outrank draw prefixes (1.1 over 1.2); no match -> 0, the
 * caller keeps the original piece-economy behavior (1.3). */
static Move pe_prefix_move(const Pos *p, int ply, int *won_out, const PePfx **line_out) {
    if (!guided() || !pe_pfx_on) return 0;
    uint64_t h = pos_hash(p);
    const PePfx *best = NULL;
    Move bm = 0;
    if (!pick_longest && pe_pfx_picked && pe_pfx_picked->nm >= prefix_len && pe_pfx_picked->nm >= ply + 2 && (bm = pe_pfx_next(pe_pfx_picked, h)))
        best = pe_pfx_picked;
    else
        for (int i = 0; i < pe_pfx_count; i++) {
            const PePfx *e = &pe_pfx[i];
            if (e->nm < prefix_len) continue;
            Move m = pe_pfx_next(e, h);
            if (m && (!best || (pick_longest && e->nm != best->nm ? e->nm > best->nm : pe_pfx_prefers(e, best)))) { best = e; bm = m; }
        }
    if (won_out) *won_out = best ? best->won : 0;
    if (line_out) *line_out = best;
    return best ? bm : 0;
}

/* notes/prefix attack.md (with bleedy.prefix.md): the prefix move is played
 * only while
 *   0. the prefix still reaches the 2nd moment - its length is at least the
 *      length of the new game + 2 plies; an exhausted prefix is dropped and
 *      the original piece-economy behavior applies,
 *   1. the next move is legal,
 *   2. the king stays safe - no check after it, no mate in one as a reply,
 *   3. its material loss is not worse than the move the original
 *      piece-economy behavior provides,
 *   4. its moves-per-piece at this ply stays within --tolerance-ratio of the
 *      pace the game itself has kept so far.
 * NULL means follow the line; otherwise the string says why it is refused. */
static const char *pe_prefix_gate(const Pos *p, const Cand *cs, int n, int best,
                                  Move pm, const PePfx *line, const PieceTrack *gtrack, int sub) {
    if (line && line->nm < prefix_len) return "prefix shorter than --prefix-len";
    if (line && gtrack && !sub) {      /* a sub-prefix has its own continuation */                                               /* gate 0: the 2nd-moment length rule */
        int ply = track_ply(gtrack);
        if (line->nm < ply + 2)
            return "prefix exhausted (shorter than the length of the new game + the 2nd moment)";
    }
    int idx = -1;
    for (int i = 0; i < n; i++) if (cs[i].m == pm) { idx = i; break; }
    if (idx < 0) return "provides an illegal move";                     /* gate 1 */
    if (wall_refused(pos_hash(p), pm)) return "is on the kick list";       /* the kick list tops the stack */
    Pos q = make_move(p, pm);
    if (in_check(&q, p->side)) return "leaves the king in check";       /* gate 2 (legality already forbids it) */
    {
        Move lm[256];
        int cnt = gen_legal(&q, lm);
        Fatal fi;
        fatal_move_checker(&q, lm, cnt, p->side, &fi);
        if (fi.kind == 3) return "walks into mate in one";              /* gate 2 */
    }
    if (best >= 0 && idx >= 0 && cs[idx].ev.threat > cs[best].ev.threat)   /* gate 3 */
        return mlm_enabled ? "loses more material than the max-legal-moves move"
             : gpp_enabled ? "loses more material than the good-positional-pressure move"
                           : "loses more material than the piece-economy move";
    if (line && gtrack && idx >= 0) {                                   /* gate 4 */
        int ply = track_ply(gtrack);
        int prev = pe_pfx_pace_at(line, ply), pev = moves_per_piece_for(p, gtrack, p->side);
        if (prev > 0 && pev > 0) {
            int lo = prev < pev ? prev : pev, hi = prev < pev ? pev : prev;
            if ((double)lo / (double)hi < tolerance_ratio)
                return "moves per piece outside --tolerance-ratio";
        }
    }
    return NULL;
}
/* Step 2, the sub-prefix switch: no line move is usable here, so take the next
 * move of any same-side line at the moment its own pieces stood as ours do now.
 * Won lines first, then draws, in the usual order; the first move that passes
 * the gates is taken. */
/* Formation durability (CHESSY_DURABLE=file, lines "key crack-rate"): the share
 * of sampled lines in which that exact formation of ours was later cracked (the
 * score fell by 100 cp or more within 20 moves).  Unknown formations count as
 * the average, so only measured ones move the order. */
typedef struct { uint64_t key; float crack; } DurRow;
static DurRow *dur_tab; static int dur_n = -1;
static int dur_cmp(const void *a, const void *b) {
    uint64_t x = ((const DurRow *)a)->key, y = ((const DurRow *)b)->key;
    return x < y ? -1 : x > y;
}
static double dur_crack(uint64_t key) {
    if (dur_n < 0) {
        dur_n = 0;
        const char *path = getenv("CHESSY_DURABLE");
        FILE *f = path ? fopen(path, "r") : NULL;
        if (f) {
            size_t cap = 1024; dur_tab = malloc(cap * sizeof *dur_tab);
            unsigned long long k; float c;
            while (dur_tab && fscanf(f, "%llu %f", &k, &c) == 2) {
                if ((size_t)dur_n == cap) { cap *= 2; dur_tab = realloc(dur_tab, cap * sizeof *dur_tab); if (!dur_tab) break; }
                dur_tab[dur_n++] = (DurRow){k, c};
            }
            fclose(f);
            if (dur_tab) qsort(dur_tab, (size_t)dur_n, sizeof *dur_tab, dur_cmp);
            else dur_n = 0;
        }
    }
    size_t lo = 0, hi = (size_t)dur_n;
    while (lo < hi) { size_t m = (lo + hi) / 2; if (dur_tab[m].key < key) lo = m + 1; else hi = m; }
    return lo < (size_t)dur_n && dur_tab[lo].key == key ? dur_tab[lo].crack : 0.117;
}
/* Crack rate of the formation of `side` in q: the measured one when the exact
 * formation is in the table, else the rate of its class (pawn centre on d/e
 * files and castling side), measured on 7,500 forest lines. */
static double dur_class(const Pos *q, int side) {
    int d = 0, e = 0;
    for (int sq = 0; sq < 64; sq++) {
        if (q->sq[sq] != (uint8_t)(PAWN | (side << 3))) continue;
        int f = sq & 7, r = side == WHITE ? sq >> 3 : 7 - (sq >> 3);
        if (r >= 3 && f == 3) d++;
        if (r >= 3 && f == 4) e++;
    }
    int k = -1;
    for (int sq = 0; sq < 64; sq++) if (q->sq[sq] == (uint8_t)(KING | (side << 3))) k = sq & 7;
    char cas = k >= 6 ? 'K' : k <= 2 && k >= 0 ? 'Q' : 'n';
    if (d > 1) return 0.20;
    if (!d && !e) return cas == 'Q' ? 0.10 : cas == 'K' ? 0.15 : 0.17;
    if (d && !e) return cas == 'Q' ? 0.19 : cas == 'K' ? 0.17 : 0.20;
    if (!d && e) return cas == 'Q' ? 0.45 : cas == 'K' ? 0.21 : 0.18;
    return cas == 'Q' ? 0.43 : cas == 'K' ? 0.24 : 0.22;
}
static double dur_any(const Pos *q, int side) {
    double c = dur_crack(formation_key(q, side));
    return c == 0.117 ? dur_class(q, side) : c;      /* 0.117: not in the table */
}
/* The dur voter: among the moves a shallow material search accepts, the one
 * that reaches the most durable formation; abstains when none differs. */
static Move dur_ballot(const Pos *p, const Cand *cs, int n) {
    int score[256], top = so_search(p, cs, n, score), b = -1, differs = 0;
    double first = -1, cr[256];
    for (int i = 0; i < n; i++) {
        cr[i] = -1;
        if (score[i] < top - FA_MARGIN) continue;
        Pos q = make_move(p, cs[i].m);
        cr[i] = dur_any(&q, p->side);
        if (first < 0) first = cr[i];
        else if (cr[i] != first) differs = 1;
        if (b < 0 || cr[i] < cr[b] || (cr[i] == cr[b] && candidate_better(&cs[i], &cs[b]))) b = i;
    }
    return differs && b >= 0 ? cs[b].m : 0;
}
static Move pe_subprefix_move(const Pos *p, const Cand *cs, int n, int best,
                              const PieceTrack *gtrack, int *won_out) {
    uint64_t key = formation_key(p, p->side);
    const PePfx *line[256];
    int cnt = n < 256 ? n : 256;
    for (int i = 0; i < cnt; i++) line[i] = NULL;
    for (int j = 0; j < pe_pfx_count; j++) {
        const PePfx *e = &pe_pfx[j];
        if (e->side != p->side || e->nm < prefix_len) continue;
        for (int k = 0; k < e->nh; k++) {
            if (e->form[k] != key) continue;
            for (int i = 0; i < cnt; i++)
                if (cs[i].m == e->next[k] && (!line[i] || pe_pfx_prefers(e, line[i]))) line[i] = e;
        }
    }
    double crack[256];
    dur_crack(0);
    for (int i = 0; i < cnt; i++) {
        crack[i] = 0.117;
        if (line[i] && dur_n > 0) { Pos q = make_move(p, cs[i].m); crack[i] = dur_crack(formation_key(&q, p->side)); }
    }
    for (;;) {
        int b = -1;
        for (int i = 0; i < cnt; i++)
            if (line[i] && (b < 0 || kick_rank(pos_hash(p), cs[i].m) > kick_rank(pos_hash(p), cs[b].m) ||
                            (kick_rank(pos_hash(p), cs[i].m) == kick_rank(pos_hash(p), cs[b].m) &&
                             (line[i]->won == line[b]->won && crack[i] != crack[b] ? crack[i] < crack[b] :
                              pick_longest && line[i]->nm != line[b]->nm ? line[i]->nm > line[b]->nm : pe_pfx_prefers(line[i], line[b]))))) b = i;
        if (b < 0) return 0;
        if (wall_refused(pos_hash(p), cs[b].m)) { line[b] = NULL; continue; }   /* --wall-kick */
        if (!pe_prefix_gate(p, cs, n, best, cs[b].m, line[b], gtrack, 1)) {
            if (won_out) *won_out = line[b]->won;
            return cs[b].m;
        }
        line[b] = NULL;
    }
}

/* ---------- fusion: steer the game back into a forest/perhaps line ----------
 * Step 3 of the guidance, when neither an exact prefix nor a sub-prefix applies.
 * Instead of copying a move from a similar position, look for a move that leads
 * back to a position where steps 1 or 2 will apply again:
 *   exact      our move m, then the rival's sensible replies (within FZ_MARGIN
 *              of their best) reach a same-side line position; a reply that does
 *              not may still be answered by a second move that does (half value);
 *   formation  m puts our own pieces where a line had them, which the rival can
 *              hardly prevent, so the sub-prefix applies next turn.
 * Only moves within FZ_MARGIN of a shallow material search are considered, the
 * prefix gates still apply, and positions or formations this game has already
 * had are no targets (no walking in circles).  --no-fusion turns it off. */
#define FZ_DEPTH 3
#define FZ_MARGIN 50
static Move fz_last;                     /* the last fusion decision, for the info line */
static int fz_last_won;
static char fz_note[64];

static int fz_get(const FzSet *t, uint64_t key) {
    size_t lo = 0, hi = t->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (t->key[mid] < key) lo = mid + 1; else hi = mid;
    }
    return lo < t->n && t->key[lo] == key ? (int)t->line[lo] : -1;
}
typedef struct { uint64_t key; uint32_t line; } FzPair;
/* Stable radix sort by key, 16 bits a pass: equal keys stay in line order. */
static int fz_sort(FzPair **v, size_t n) {
    FzPair *src = *v, *dst = malloc((n + 1) * sizeof *dst);
    size_t *at = malloc(65536 * sizeof *at);
    if (!dst || !at) { free(dst); free(at); return 0; }
    for (int shift = 0; shift < 64; shift += 16) {
        memset(at, 0, 65536 * sizeof *at);
        for (size_t i = 0; i < n; i++) at[src[i].key >> shift & 65535]++;
        for (size_t d = 0, sum = 0; d < 65536; d++) { size_t c = at[d]; at[d] = sum; sum += c; }
        for (size_t i = 0; i < n; i++) dst[at[src[i].key >> shift & 65535]++] = src[i];
        FzPair *t = src; src = dst; dst = t;
    }
    free(dst); free(at);
    *v = src;
    return 1;
}
/* One set: every own position (or formation) with the best line holding it. */
static int fz_set(int form, FzSet *out) {
    size_t total = 0, k = 0, u = 0;
    for (int j = 0; j < pe_pfx_count; j++) total += (size_t)pe_pfx[j].nh;
    FzPair *v = malloc((total + 1) * sizeof *v);
    if (!v) return 0;
    for (int j = 0; j < pe_pfx_count; j++)
        for (int i = 0; i < pe_pfx[j].nh; i++)
            v[k++] = (FzPair){form ? pe_pfx[j].form[i] : pe_pfx[j].h[i], (uint32_t)j};
    if (!fz_sort(&v, total)) { free(v); return 0; }
    for (size_t i = 0; i < total; i++)            /* in line order: ties go to the earlier line */
        if (!u || v[i].key != v[u - 1].key) v[u++] = v[i];
        else if (pe_pfx_prefers(&pe_pfx[v[i].line], &pe_pfx[v[u - 1].line])) v[u - 1] = v[i];
    uint64_t *key = malloc((u + 1) * sizeof *key);
    uint32_t *line = malloc((u + 1) * sizeof *line);
    if (!key || !line) { free(v); free(key); free(line); return 0; }
    for (size_t i = 0; i < u; i++) { key[i] = v[i].key; line[i] = v[i].line; }
    free(v);
    *out = (FzSet){key, line, u};
    return 1;
}
static int fz_build(void) {
    if (!fz_built) fz_built = fz_set(0, &fz_exact) && fz_set(1, &fz_form) ? 1 : -1;
    return fz_built == 1;
}

typedef struct {
    int side, nseen;
    uint64_t seen[1100], forms[1100];    /* what this game has already had */
} FzGame;
/* Whether line e holds formation key among its own positions. */
static int pe_pfx_has_form(const PePfx *e, uint64_t key) {
    for (int k = 0; k < e->nh; k++) if (e->form[k] == key) return 1;
    return 0;
}
/* Best acceptable line (at least --prefix-len plies) for side holding key, or
 * -1.  The fz sets index every loaded line (and forest.bin is mmapped whole),
 * so only when fz_get's best holder is too short do other holders get a look. */
static int fz_accept_line(int form, uint64_t key, int side) {
    int j = fz_get(form ? &fz_form : &fz_exact, key);
    if (j < 0 || pe_pfx[j].side != side) return -1;
    if (pe_pfx[j].nm >= prefix_len) return j;
    int b = -1;
    for (int i = 0; i < pe_pfx_count; i++) {
        const PePfx *e = &pe_pfx[i];
        if (e->side != side || e->nm < prefix_len) continue;
        if (!(form ? pe_pfx_has_form(e, key) : pe_pfx_next(e, key) != 0)) continue;
        if (b < 0 || pe_pfx_prefers(e, &pe_pfx[b])) b = i;
    }
    return b;
}
/* The line a position re-enters, or -1: same side only, long enough for
 * --prefix-len, and nothing seen before. */
static int fz_hit(const FzGame *g, const Pos *q) {
    uint64_t h = pos_hash(q);
    for (int i = 0; i < g->nseen; i++) if (g->seen[i] == h) return -1;
    return fz_accept_line(0, h, g->side);
}
static int fz_score(const Pos *p, int depth) {
    return negamax(p, depth, -32000, 32000, 1, NULL);
}
/* The rival's sensible replies in q: their positions; returns how many. */
static int fz_replies(const Pos *q, Pos *out) {
    Move l[256]; int n = gen_legal(q, l), sc[256], best = -32000, k = 0;
    for (int i = 0; i < n; i++) {
        Pos r = make_move(q, l[i]);
        sc[i] = -fz_score(&r, FZ_DEPTH - 2);
        if (sc[i] > best) best = sc[i];
    }
    for (int i = 0; i < n && k < 64; i++)
        if (sc[i] >= best - FZ_MARGIN) out[k++] = make_move(q, l[i]);
    return k;
}
/* Share of sensible replies to our move that land in a line; *line gets the best. */
static double fz_share(const FzGame *g, const Pos *reply, int n, int *line) {
    int hits = 0;
    for (int i = 0; i < n; i++) {
        int j = fz_hit(g, &reply[i]);
        if (j < 0) continue;
        hits++;
        if (*line < 0 || pe_pfx_prefers(&pe_pfx[j], &pe_pfx[*line])) *line = j;
    }
    return n ? (double)hits / n : 0.0;
}
/* A second move from r (our turn) that can re-enter: the best share it offers. */
static double fz_second(const FzGame *g, const Pos *r, int *line) {
    Move l[256]; int n = gen_legal(r, l), best = 0, searched = 0;
    double top = 0;
    for (int i = 0; i < n; i++) {
        Pos q = make_move(r, l[i]);
        Move lr[256]; int m = gen_legal(&q, lr), any = 0;
        for (int k = 0; k < m && !any; k++) { Pos x = make_move(&q, lr[k]); any = fz_hit(g, &x) >= 0; }
        if (!any) continue;                          /* cheap: this move cannot re-enter */
        if (!searched) { best = fz_score(r, FZ_DEPTH); searched = 1; }
        if (-fz_score(&q, FZ_DEPTH - 1) < best - FZ_MARGIN) continue;
        Pos reply[64];
        int j = -1;
        double v = fz_share(g, reply, fz_replies(&q, reply), &j);
        if (v > top) { top = v; *line = j; }
    }
    return top;
}

static Move pe_fusion_move(const Pos *p, const Cand *cs, int n, int best, const PieceTrack *gtrack,
                           const Pos *root, const Move *gmv, int gnm, int *won_out) {
    fz_last = 0;
    if (!fz_build() || !n) return 0;
    static FzGame g;
    g.side = p->side; g.nseen = 0;
    if (root) {
        Pos w = *root;
        for (int i = 0; i <= gnm && g.nseen < 1099; i++) {
            if (w.side == p->side) { g.seen[g.nseen] = pos_hash(&w); g.forms[g.nseen++] = formation_key(&w, p->side); }
            if (i < gnm) w = make_move(&w, gmv[i]);
        }
    }
    g.seen[g.nseen] = pos_hash(p); g.forms[g.nseen++] = formation_key(p, p->side);

    long keep = node_limit;
    node_limit = LONG_MAX;
    atomic_store(&nodes, 0);
    mlm_side = p->side;
    fa_leaf = 1;
    int cnt = n < 256 ? n : 256, sc[256], top = -32000;
    for (int i = 0; i < cnt; i++) {
        Pos q = make_move(p, cs[i].m);
        sc[i] = -fz_score(&q, FZ_DEPTH - 1);
        if (sc[i] > top) top = sc[i];
    }
    double value[256];
    int line[256];
    char two[256];
    for (int i = 0; i < cnt; i++) {
        value[i] = 0; line[i] = -1; two[i] = 0;
        if (sc[i] < top - FZ_MARGIN) continue;
        Pos q = make_move(p, cs[i].m), reply[64];
        int m = fz_replies(&q, reply);
        double sum = 0;
        for (int r = 0; r < m; r++) {
            int j = fz_hit(&g, &reply[r]);
            double v = j >= 0;
            if (j < 0) { v = 0.5 * fz_second(&g, &reply[r], &j); two[i] |= v > 0; }
            if (j >= 0) {
                sum += v;
                if (line[i] < 0 || pe_pfx_prefers(&pe_pfx[j], &pe_pfx[line[i]])) line[i] = j;
            }
        }
        if (m) value[i] = sum / m;
    }
    node_limit = keep;
    atomic_store(&nodes, 0);
    fa_leaf = 0;

    /* exact re-entry first; the formation only where no move offers it */
    int formation = 1;
    for (int i = 0; i < cnt; i++) if (value[i] > 0) formation = 0;
    if (formation)
        for (int i = 0; i < cnt; i++) {
            if (sc[i] < top - FZ_MARGIN) continue;
            Pos q = make_move(p, cs[i].m);
            uint64_t key = formation_key(&q, p->side);
            int seen = 0;
            for (int k = 0; k < g.nseen; k++) seen |= g.forms[k] == key;
            int j = seen ? -1 : fz_accept_line(1, key, p->side);
            if (j >= 0) { line[i] = j; value[i] = 1; }
        }
    for (;;) {
        int b = -1;
        for (int i = 0; i < cnt; i++) {
            if (value[i] <= 0 || line[i] < 0) continue;
            if (b < 0) { b = i; continue; }
            const PePfx *x = &pe_pfx[line[i]], *y = &pe_pfx[line[b]];
            double ri = kick_rank(pos_hash(p), cs[i].m), rb = kick_rank(pos_hash(p), cs[b].m);
            if (ri != rb ? ri > rb
                : pick_longest && x->nm != y->nm ? x->nm > y->nm
                : x->won != y->won ? x->won > y->won
                : value[i] != value[b] ? value[i] > value[b]
                : sc[i] != sc[b] ? sc[i] > sc[b] : pe_pfx_prefers(x, y)) b = i;
        }
        if (b < 0) return 0;
        if (wall_refused(pos_hash(p), cs[b].m)) { value[b] = 0; continue; }     /* --wall-kick */
        if (!pe_prefix_gate(p, cs, n, best, cs[b].m, &pe_pfx[line[b]], gtrack, 1)) {
            fz_last = cs[b].m;
            fz_last_won = pe_pfx[line[b]].won;
            if (won_out) *won_out = fz_last_won;
            if (formation) snprintf(fz_note, sizeof fz_note, "reaches a line's formation");
            else snprintf(fz_note, sizeof fz_note, "re-enters a line%s, %.0f%%",
                          two[b] ? " within two moves" : "", 100 * value[b]);
            return fz_last;
        }
        value[b] = 0;
    }
}

/* ---------- racy assaults (ra.md): who reaches the rival king first ----------
 * A fast attack (FA) is carried by a queen, a rook, or any two of bishop,
 * knight, rook, queen.  Each attacker takes its cheapest route to a square
 * from which it hits the king zone (king and neighbours): one tempo per move,
 * plus one per own piece or pawn to move out of the way.  Rival pieces in the
 * way or around those squares are
 * guardians (rank 2^-d, d = distance to their king), each needing one
 * operation: push (0) if it is worth more than the attacker, else kill (1).
 * Rival pawns guarding them are choke points, one tempo each.  Guardians and
 * pawns shared by two attackers are paid once.  The speed T of a side is the
 * cheapest allowed attacker set; smaller is faster. */
#define FA_NONE 99
#define FA_MAX 3           /* slower than this is not a fast attack */
#define FA_ESCAPE 150      /* how far below best a move may be to avoid a winning path */
typedef struct { int tempi; uint64_t guards, pawns; uint8_t kill[64]; } FaOne;
typedef struct { int t; char code[24]; char who[16]; } Fa;

static void fa_piece(const Pos *p, int from, int king, FaOne *out) {
    static const int worth[7] = {0, 1, 3, 3, 5, 9, 100};
    int side = PCOL(p->sq[from]), type = PTYPE(p->sq[from]);
    int dist[64], to[64], done[64] = {0};
    uint64_t via[64];
    out->tempi = FA_NONE; out->guards = out->pawns = 0; memset(out->kill, 0, sizeof out->kill);
    Pos empty = *p;                              /* "as if no choke points": only pawns cost */
    for (int i = 0; i < 64; i++) if (empty.sq[i] && PTYPE(empty.sq[i]) != PAWN) empty.sq[i] = 0;
    for (int i = 0; i < 64; i++) dist[i] = FA_NONE;
    dist[from] = 0;
    for (;;) {
        int u = -1;
        for (int i = 0; i < 64; i++) if (!done[i] && dist[i] <= FA_MAX && (u < 0 || dist[i] < dist[u])) u = i;
        if (u < 0) break;
        done[u] = 1;
        /* does the piece on u hit the king zone, and what stands around it? */
        for (int z = 0; z < 64; z++) {
            int df = abs((z & 7) - (king & 7)), dr = abs((z >> 3) - (king >> 3));
            if (df > 1 || dr > 1 || z == u) continue;
            int n = gpp_steps(&empty, type, side, u, from, king, to, via), hit = -1;
            for (int i = 0; i < n && hit < 0; i++) if (to[i] == z) hit = i;
            if (hit < 0) continue;
            FaOne a = {dist[u], 0, 0, {0}};
            for (int s = 0; s < 64; s++) {       /* clear the way */
                if (!(via[hit] >> s & 1) || !p->sq[s] || s == from) continue;
                if (PCOL(p->sq[s]) == side) a.tempi++;
                else if (PTYPE(p->sq[s]) == PAWN) a.pawns |= 1ULL << s;
                else if (PTYPE(p->sq[s]) != KING) {
                    a.guards |= 1ULL << s;
                    a.kill[s] = worth[PTYPE(p->sq[s])] <= worth[type];
                }
            }
            for (int g = 0; g < 64; g++) {
                if (!p->sq[g] || PCOL(p->sq[g]) == side || PTYPE(p->sq[g]) == KING) continue;
                if (!(g == u || gpp_guards(p, g, u) || gpp_guards(p, g, z))) continue;
                if (PTYPE(p->sq[g]) == PAWN) a.pawns |= 1ULL << g;
                else {
                    a.guards |= 1ULL << g;
                    a.kill[g] = worth[PTYPE(p->sq[g])] <= worth[type];
                }
            }
            int cost = a.tempi + __builtin_popcountll(a.guards) + __builtin_popcountll(a.pawns);
            int was = out->tempi >= FA_NONE ? FA_NONE
                    : out->tempi + __builtin_popcountll(out->guards) + __builtin_popcountll(out->pawns);
            if (cost < was) *out = a;
        }
        int n = gpp_steps(&empty, type, side, u, from, king, to, via);
        for (int i = 0; i < n; i++) {
            int v = to[i], cost = dist[u] + 1;
            if (v != from && p->sq[v] && PCOL(p->sq[v]) == side) continue;       /* own piece in the way */
            for (int s = 0; s < 64; s++) if ((via[i] >> s & 1) && p->sq[s] && s != from) cost++;
            if (p->sq[v] && v != from) cost++;
            if (cost < dist[v]) dist[v] = cost;
        }
    }
}

static Fa fa_measure(const Pos *p, int side) {
    Fa f = {FA_NONE, "", ""};
    int king = -1, id[16], n = 0;
    FaOne one[16];
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] == (uint8_t)(KING | ((side ^ 1) << 3))) king = sq;
    if (king < 0) return f;
    for (int sq = 0; sq < 64 && n < 16; sq++) {
        if (!p->sq[sq] || PCOL(p->sq[sq]) != side) continue;
        int type = PTYPE(p->sq[sq]);
        if (type == PAWN || type == KING) continue;
        fa_piece(p, sq, king, &one[n]);
        id[n++] = sq;
    }
    int bi = -1, bj = -1;
    for (int i = 0; i < n; i++)
        for (int j = i; j < n; j++) {
            if (one[i].tempi >= FA_NONE || one[j].tempi >= FA_NONE) continue;
            int type = PTYPE(p->sq[id[i]]);
            if (i == j && type != QUEEN && type != ROOK) continue;     /* a lone minor is not sustainable */
            int t = one[i].tempi + (i == j ? 0 : one[j].tempi)
                  + __builtin_popcountll(one[i].guards | one[j].guards)
                  + __builtin_popcountll(one[i].pawns | one[j].pawns);
            if (t < f.t) { f.t = t; bi = i; bj = j; }
        }
    if (bi < 0) return f;
    static const char letter[] = " PNBRQK";
    snprintf(f.who, sizeof f.who, bi == bj ? "%c" : "%c+%c", letter[PTYPE(p->sq[id[bi]])], letter[PTYPE(p->sq[id[bj]])]);
    uint64_t g = one[bi].guards | one[bj].guards;
    int len = 0;
    for (int d = 1; d <= 7; d++)                        /* highest rank (nearest their king) first */
        for (int sq = 0; sq < 64 && len < 23; sq++) {
            if (!(g >> sq & 1)) continue;
            int df = abs((sq & 7) - (king & 7)), dr = abs((sq >> 3) - (king >> 3));
            if ((df > dr ? df : dr) != d) continue;
            f.code[len++] = (one[bi].kill[sq] || one[bj].kill[sq]) ? '1' : '0';
        }
    f.code[len] = 0;
    return f;
}

/* ---------- the N fastest FA paths of each side (--fa-paths N) ---------- */
#define FA_PATHS_MAX 64
#define FA_PATH_T 5          /* slower paths are not listed */
typedef struct {
    int t, rank, pushes;                 /* tempi, guardians' rank sum (x128), pushes */
    uint64_t need, guards, pawns;        /* route squares and what stands around them */
    uint16_t a, b;                       /* indexes into the route table */
} FaPath;
typedef struct {                         /* the geometry of a route, and what it costs */
    uint8_t from, to, type, zone, moves;
    uint64_t trail, via;                 /* squares on the way, and on the final ray */
    uint8_t len, step[8];                /* the squares moved to, in order */
    int t; uint64_t need, guards, pawns, pushable; char text[24];
} FaRoute;
typedef struct { int n, nr, side; uint8_t sq[64]; FaPath p[FA_PATHS_MAX]; FaRoute r[7 * 64]; } FaList;

/* What a known route costs on this board: tempi, guardians and choke points. */
static void fa_tally(const Pos *p, FaRoute *a) {
    static const int worth[7] = {0, 1, 3, 3, 5, 9, 100};
    int side = PCOL(p->sq[a->from]), u = a->to, z = a->zone;
    a->t = a->moves;
    a->guards = a->pawns = a->pushable = 0;
    for (uint64_t m = a->trail; m; m &= m - 1) {          /* occupied squares on the way */
        int sq = __builtin_ctzll(m);
        if (p->sq[sq] && sq != a->from) a->t++;
    }
    for (uint64_t m = a->via; m; m &= m - 1) {            /* clear the final ray */
        int sq = __builtin_ctzll(m);
        if (!p->sq[sq] || sq == a->from) continue;
        if (PCOL(p->sq[sq]) == side) a->t++;
        else if (PTYPE(p->sq[sq]) == PAWN) a->pawns |= 1ULL << sq;
        else if (PTYPE(p->sq[sq]) != KING) a->guards |= 1ULL << sq;
    }
    for (int g = 0; g < 64; g++) {
        if (!p->sq[g] || PCOL(p->sq[g]) == side || PTYPE(p->sq[g]) == KING) continue;
        if (!(g == u || gpp_guards(p, g, u) || gpp_guards(p, g, z))) continue;
        if (PTYPE(p->sq[g]) == PAWN) a->pawns |= 1ULL << g;
        else a->guards |= 1ULL << g;
    }
    for (uint64_t m = a->guards; m; m &= m - 1) {
        int sq = __builtin_ctzll(m);
        if (worth[PTYPE(p->sq[sq])] > worth[a->type]) a->pushable |= 1ULL << sq;
    }
    a->need = a->trail | a->via | 1ULL << u;
}

/* Every launch square of the piece on `from`, each with its cheapest route. */
static void fa_routes(const Pos *p, int from, int king, FaList *f) {
    static const char letter[] = " PNBRQK";
    int side = PCOL(p->sq[from]), type = PTYPE(p->sq[from]);
    int dist[64], to[64], done[64] = {0}, parent[64], moves[64] = {0};
    uint64_t via[64], trail[64] = {0};
    Pos empty = *p;
    for (int i = 0; i < 64; i++) if (empty.sq[i] && PTYPE(empty.sq[i]) != PAWN) empty.sq[i] = 0;
    for (int i = 0; i < 64; i++) { dist[i] = FA_NONE; parent[i] = -1; }
    dist[from] = 0;
    for (;;) {
        int u = -1;
        for (int i = 0; i < 64; i++) if (!done[i] && dist[i] <= FA_PATH_T && (u < 0 || dist[i] < dist[u])) u = i;
        if (u < 0) break;
        done[u] = 1;
        int n = gpp_steps(&empty, type, side, u, from, king, to, via);
        FaRoute best = {0};
        int bcost = FA_NONE;
        for (int i = 0; i < n; i++) {
            int z = to[i];
            if (abs((z & 7) - (king & 7)) > 1 || abs((z >> 3) - (king >> 3)) > 1) continue;
            FaRoute a = { .from = (uint8_t)from, .to = (uint8_t)u, .type = (uint8_t)type, .zone = (uint8_t)z,
                          .moves = (uint8_t)moves[u], .trail = trail[u], .via = via[i] };
            fa_tally(p, &a);
            int cost = a.t + __builtin_popcountll(a.guards) + __builtin_popcountll(a.pawns);
            if (cost < bcost) { best = a; bcost = cost; }
        }
        /* kept even when too slow to list: a pawn move may make it fast enough */
        if (bcost < FA_NONE && f->nr < 7 * 64) {
            int chain[8], len = 0;                      /* printable: Qd8-h4 */
            for (int x = u; x >= 0 && len < 8; x = parent[x]) chain[len++] = x;
            int at = snprintf(best.text, sizeof best.text, "%c", letter[type]);
            best.len = 0;
            for (int k = len - 2; k >= 0; k--) best.step[best.len++] = (uint8_t)chain[k];
            while (len-- && at < (int)sizeof best.text - 4)
                at += snprintf(best.text + at, sizeof best.text - (size_t)at, "%c%d%s",
                               'a' + (chain[len] & 7), (chain[len] >> 3) + 1, len ? "-" : "");
            f->r[f->nr++] = best;
        }
        for (int i = 0; i < n; i++) {
            int v = to[i], cost = dist[u] + 1;
            if (v != from && p->sq[v] && PCOL(p->sq[v]) == side) continue;
            for (uint64_t m = via[i]; m; m &= m - 1) {
                int sq = __builtin_ctzll(m);
                if (p->sq[sq] && sq != from) cost++;
            }
            if (p->sq[v] && v != from) cost++;
            if (cost < dist[v]) { dist[v] = cost; parent[v] = u; moves[v] = moves[u] + 1; trail[v] = trail[u] | via[i] | 1ULL << v; }
        }
    }
}

static int fa_before(const FaPath *x, const FaPath *y) {
    if (x->t != y->t) return x->t < y->t;
    if (x->rank != y->rank) return x->rank < y->rank;
    if (x->pushes != y->pushes) return x->pushes > y->pushes;
    return x->a != y->a ? x->a < y->a : x->b < y->b;
}

/* Only pawns (of either colour) differ between the two boards. */
static int fa_pawns_only(const uint8_t *was, const uint8_t *now) {
    for (int sq = 0; sq < 64; sq++)
        if (was[sq] != now[sq] && ((was[sq] && PTYPE(was[sq]) != PAWN) || (now[sq] && PTYPE(now[sq]) != PAWN)))
            return 0;
    return 1;
}

/* With `base` from a position where only pawns have moved since, its routes are
 * re-costed (choke points, blockers, guardians) without searching for new ones.
 * Any change to a piece or king: everything is calculated again. */
static void fa_list(const Pos *p, int side, int want, FaList *f, const FaList *base) {
    int reuse = base && base->side == side && fa_pawns_only(base->sq, p->sq);
    f->n = f->nr = 0;
    f->side = side;
    memcpy(f->sq, p->sq, 64);
    int king = -1;
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] == (uint8_t)(KING | ((side ^ 1) << 3))) king = sq;
    if (king < 0) return;
    if (reuse) {
        f->nr = base->nr;
        for (int i = 0; i < f->nr; i++) { f->r[i] = base->r[i]; fa_tally(p, &f->r[i]); }
    } else
        for (int sq = 0; sq < 64; sq++)
            if (p->sq[sq] && PCOL(p->sq[sq]) == side && PTYPE(p->sq[sq]) != PAWN && PTYPE(p->sq[sq]) != KING)
                fa_routes(p, sq, king, f);
    int alone[64];                      /* a queen or rook that already does it by itself */
    for (int i = 0; i < 64; i++) alone[i] = FA_NONE;
    for (int i = 0; i < f->nr; i++) {
        const FaRoute *r = &f->r[i];
        int t = r->t + __builtin_popcountll(r->guards) + __builtin_popcountll(r->pawns);
        if ((r->type == QUEEN || r->type == ROOK) && t < alone[r->from]) alone[r->from] = t;
    }
    for (int i = 0; i < f->nr; i++)
        for (int j = i; j < f->nr; j++) {
            const FaRoute *x = &f->r[i], *y = &f->r[j];
            if (i == j) { if (x->type != QUEEN && x->type != ROOK) continue; }
            else if (x->from == y->from || x->to == y->to) continue;
            FaPath c = {(i == j ? x->t : x->t + y->t), 0, 0, x->need | y->need,
                        x->guards | y->guards, x->pawns | y->pawns, 0, 0};
            c.t += __builtin_popcountll(c.guards) + __builtin_popcountll(c.pawns);
            if (c.t > FA_PATH_T || (i != j && (alone[x->from] <= c.t || alone[y->from] <= c.t))) continue;
            for (uint64_t m = c.guards; m; m &= m - 1) {
                int sq = __builtin_ctzll(m);
                int df = abs((sq & 7) - (king & 7)), dr = abs((sq >> 3) - (king >> 3));
                c.rank += 128 >> (df > dr ? df : dr);
                c.pushes += ((x->pushable | y->pushable) >> sq) & 1;
            }
            c.a = (uint16_t)i; c.b = (uint16_t)j;
            if (f->n == want && !fa_before(&c, &f->p[want - 1])) continue;
            int k = f->n < want ? f->n++ : want - 1;
            while (k > 0 && fa_before(&c, &f->p[k - 1])) { f->p[k] = f->p[k - 1]; k--; }
            f->p[k] = c;
        }
}

/* ---------- playing a path out ----------
 * The attacker may only continue the path (or stop); the defender may reply
 * anything.  The result says whether the path is real: it wins (2), it holds
 * without losing material (1), or one reply kills it (0). */
#define FA_PLAY 8            /* paths verified per side */
#define FA_PLAY_MOVES 2      /* attacker moves followed */
static int fa_play(const Pos *p, const FaRoute *const r[2], int moves, int ply, int alpha, int beta) {
    Move l[256]; int n = gen_legal(p, l);          /* attacker to move */
    if (!n) return in_check(p, p->side) ? -30000 + ply : 0;
    int best = qsearch(p, -32000, 32000, 4);       /* it may also stop here */
    if (!moves || best >= beta) return best;
    for (int k = 0; k < 2 && r[k]; k++) {
        if (k && r[1] == r[0]) break;
        int at = -1;                               /* where this piece stands on its path */
        for (int j = r[k]->len - 1; j >= 0 && at < 0; j--)
            if (p->sq[r[k]->step[j]] && PCOL(p->sq[r[k]->step[j]]) == p->side &&
                PTYPE(p->sq[r[k]->step[j]]) == r[k]->type) at = j;
        int from = at < 0 ? r[k]->from : r[k]->step[at];
        for (int i = 0; i < n; i++) {
            if (MFROM(l[i]) != from) continue;
            int to = MTO(l[i]), next = at + 1 < r[k]->len && to == r[k]->step[at + 1];
            Pos c = make_move(p, l[i]);
            int strikes = at + 1 >= r[k]->len && in_check(&c, c.side);      /* at the end: check */
            if (!next && !strikes) continue;
            Move d[256]; int dn = gen_legal(&c, d);
            int worst = dn ? 32000 : in_check(&c, c.side) ? 30000 - ply : 0;
            for (int j = 0; j < dn && worst > alpha && worst > best; j++) {
                Pos after = make_move(&c, d[j]);
                int v = fa_play(&after, r, moves - 1, ply + 2, alpha, worst);
                if (v < worst) worst = v;
            }
            if (worst > best) best = worst;
            if (best >= beta) return best;
        }
    }
    return best;
}

/* Verify the first paths of a list by playing them out: winning ones come
 * first whatever their T, dead ones are dropped. */
static int fa_verify(const Pos *p, int side, FaList *f) {      /* returns the winning paths */
    Pos t = *p;
    if (t.side != side) {                          /* as if it were the attacker's turn */
        if (in_check(&t, t.side)) return 0;
        t.side = (uint8_t)side; t.ep = -1;
    }
    int quiet = qsearch(&t, -32000, 32000, 4);
    FaPath wins[FA_PATHS_MAX], holds[FA_PATHS_MAX];
    int nw = 0, nh = 0, check = f->n < FA_PLAY ? f->n : FA_PLAY;
    for (int k = 0; k < check; k++) {
        const FaRoute *r[2] = { &f->r[f->p[k].a], &f->r[f->p[k].b] };
        int v = fa_play(&t, r, FA_PLAY_MOVES, 0, -32000, 32000);
        int now = 0;                                   /* material as it stands */
        for (int sq = 0; sq < 64; sq++)
            if (t.sq[sq] && PTYPE(t.sq[sq]) != KING)
                now += (PCOL(t.sq[sq]) == side ? 1 : -1) * (PTYPE(t.sq[sq]) == PAWN ? 100 : PTYPE(t.sq[sq]) == QUEEN ? 900
                       : PTYPE(t.sq[sq]) == ROOK ? 500 : 300);
        if (v >= now + 100) { wins[nw++] = f->p[k]; continue; }
        /* it holds if a piece is already in place, or can take its first step
         * without losing material */
        int ok = !r[0]->len || !r[1]->len;
        Move l[256]; int n = gen_legal(&t, l);
        for (int i = 0; i < n && !ok; i++)
            for (int q = 0; q < 2 && !ok; q++)
                if (MFROM(l[i]) == r[q]->from && MTO(l[i]) == r[q]->step[0]) {
                    Pos c = make_move(&t, l[i]);
                    ok = -qsearch(&c, -32000, 32000, 4) >= quiet - 50;
                }
        if (ok) holds[nh++] = f->p[k];
    }
    int out = 0;
    for (int k = 0; k < nw; k++) f->p[out++] = wins[k];
    for (int k = 0; k < nh; k++) f->p[out++] = holds[k];
    for (int k = check; k < f->n; k++) f->p[out++] = f->p[k];
    f->n = out;
    return nw;
}

/* How much attack a list holds: faster and higher-placed paths weigh most. */
static double fa_weight(const FaList *f) {
    double v = 0;
    for (int k = 0; k < f->n; k++) v += (double)(FA_PATH_T + 1 - f->p[k].t) / (k + 1);
    return v;
}
static uint64_t fa_squares(const FaList *f) {
    uint64_t m = 0;
    for (int k = 0; k < f->n; k++) m |= f->p[k].need | f->p[k].guards | f->p[k].pawns;
    return m;
}

/* Step 3.  Among the moves a shallow material search accepts: outrun (make our
 * attack faster) when ours is not slower, otherwise delay or block theirs. */
static Move fa_move(const Pos *p, const Cand *cs, int n, int trace_on, int fallback) {
    int us = p->side;
    fa_last = 0;
    Fa mine = fa_measure(p, us), theirs = fa_measure(p, us ^ 1);
    if (trace_on)
        tprintf("    racy-assaults: ours T=%d %s code=%s, theirs T=%d %s code=%s\n",
               mine.t, mine.who, mine.code, theirs.t, theirs.who, theirs.code);
    int fast = mine.t <= FA_MAX || theirs.t <= FA_MAX;
    if (!fast && !fallback) return 0;
    int race = mine.t <= theirs.t;
    static _Thread_local FaList ours_l, theirs_l;
    if (fa_paths) {
        fa_list(p, us, fa_paths, &ours_l, NULL);
        fa_list(p, us ^ 1, fa_paths, &theirs_l, NULL);
        fa_mask = fa_squares(&ours_l) | fa_squares(&theirs_l);
        fast = ours_l.n || theirs_l.n;
        if (trace_on)
            for (int c = 0; c < 2; c++) {
                const FaList *f = c ? &theirs_l : &ours_l;
                tprintf("    %s paths: %d listed", c ? "their" : "our", f->n);
                for (int k = 0; k < f->n && k < 3; k++)
                    tprintf("; %s%s%s T=%d", f->r[f->p[k].a].text, f->p[k].a == f->p[k].b ? "" : " + ",
                           f->p[k].a == f->p[k].b ? "" : f->r[f->p[k].b].text, f->p[k].t);
                tprintf("\n");
            }
    }
    if (fa_paths) {
        fa_verify(p, us, &ours_l);
        fa_verify(p, us ^ 1, &theirs_l);
        if (trace_on && theirs_l.n)
            tprintf("    their first path after playing them out: %s\n", theirs_l.r[theirs_l.p[0].a].text);
    }
    if (fa_paths && fa_squeeze && trace_on)
        tprintf("    squeeze: their good paths=%d, ours=%d; every move must cut theirs\n", theirs_l.n, ours_l.n);
    int score[256], best = -32000;
    long keep = node_limit;
    node_limit = LONG_MAX;
    atomic_store(&nodes, 0);
    mlm_side = us;
    fa_leaf = 1;
    fa_reduce = fa_paths > 0;                 /* a ply deeper, paid for by the reductions */
    for (int i = 0; i < n; i++) {
        Pos c = make_move(p, cs[i].m);
        score[i] = -negamax(&c, FA_DEPTH - 1 + fa_reduce, -32000, 32000, 1, NULL);
        if (score[i] > best) best = score[i];
    }
    fa_reduce = 0;
    int bi = -1, bm = 0, bt = 0;
    double gain = 0, was_ours = 0, was_theirs = 0;
    int lost[256] = {0};               /* leaves the rival a winning path */
    int sqz[256] = {0};                /* --fa-squeeze: rank of the move by path attrition */
    int was_ours_n = 0, was_theirs_n = 0, sn_them = -1, sn_us = -1;
    if (fa_paths) {
        was_ours = fa_weight(&ours_l);
        was_theirs = fa_weight(&theirs_l);
        was_ours_n = ours_l.n;
        was_theirs_n = theirs_l.n;
        static _Thread_local FaList a, b;
        for (int i = 0; i < n; i++) {
            if (score[i] < best - FA_ESCAPE) { lost[i] = 1; continue; }
            Pos c = make_move(p, cs[i].m);
            fa_list(&c, us, fa_paths, &a, &ours_l);
            fa_list(&c, us ^ 1, fa_paths, &b, &theirs_l);
            fa_verify(&c, us, &a);
            lost[i] = fa_verify(&c, us ^ 1, &b) > 0;
            if (fa_squeeze) {
                /* Attrition: each move should cut the rival's good paths, with zero
                 * as the goal, while our own stay open.  4 points per path taken off
                 * their list; +8 when the list collapses to nothing; +1 while ours
                 * remains open (or had nothing to lose). */
                sqz[i] = (was_theirs_n - b.n) * 4;
                if (was_theirs_n > 0 && b.n == 0) sqz[i] += 8;
                if (a.n > 0 || was_ours_n == 0) sqz[i] += 1;
            }
            if (lost[i] || score[i] < best - FA_MARGIN) continue;
            double up = fa_weight(&a) - was_ours, down = was_theirs - fa_weight(&b);
            double g = race ? up + down / 2 : down + up / 2;       /* the slower side defends */
            int better;
            if (fa_squeeze)                    /* the squeeze decides, the weight breaks ties */
                better = bi < 0 || sqz[i] > sqz[bi] ||
                         (sqz[i] == sqz[bi] && (g > gain + 1e-9 ||
                          (g > gain - 1e-9 && score[i] > score[bi])));
            else
                better = g > gain + 1e-9 || (bi >= 0 && g > gain - 1e-9 && score[i] > score[bi]);
            if (better) {
                bi = i; gain = g;
                if (fa_squeeze) { sn_them = b.n; sn_us = a.n; }
            }
        }
    }
    if (fa_paths && bi >= 0) {
        /* the lists' choice must survive one ply more than the move the search likes best */
        int top = bi;
        for (int i = 0; i < n; i++) if (!lost[i] && score[i] > score[top]) top = i;
        if (top != bi) {
            Pos x = make_move(p, cs[top].m), y = make_move(p, cs[bi].m);
            int deeper = FA_DEPTH + 1;                    /* child depth: 5 plies in all */
            int sx = -negamax(&x, deeper, -32000, 32000, 1, NULL);
            int sy = -negamax(&y, deeper, -32000, 32000, 1, NULL);
            if (sy < sx - FA_MARGIN) {
                if (trace_on) tprintf("    the paths' choice fails one ply deeper: taking the search's move\n");
                bi = top; gain = 0;
            }
        }
    }
    fa_leaf = 0;
    node_limit = keep;
    atomic_store(&nodes, 0);
    for (int i = 0; i < n; i++) {
        if (fa_paths || !fast || score[i] < best - FA_MARGIN) continue;
        Pos c = make_move(p, cs[i].m);
        int m = fa_measure(&c, us).t, t = fa_measure(&c, us ^ 1).t;
        if (race ? m >= mine.t : t <= theirs.t) continue;        /* must gain time */
        int lead = race ? (bi < 0 || m < bm || (m == bm && t > bt))
                        : (bi < 0 || t > bt || (t == bt && m < bm));
        if (lead || (m == bm && t == bt && score[i] > score[bi])) { bi = i; bm = m; bt = t; }
    }
    if (bi >= 0 && fa_paths && fa_squeeze)
        snprintf(fa_note, sizeof fa_note, "squeeze %s theirs=%d->%d ours=%d->%d gain=%.2f",
                 race ? "race" : "defend", was_theirs_n, sn_them, was_ours_n, sn_us, gain);
    else if (bi >= 0 && fa_paths)
        snprintf(fa_note, sizeof fa_note, "%s paths gain=%.2f", race ? "race" : "defend", gain);
    else if (bi >= 0)
        snprintf(fa_note, sizeof fa_note, "%s ours=%d->%d theirs=%d->%d", race ? "race" : "defend",
                 mine.t, bm, theirs.t, bt);
    else {
        if (!fallback) return 0;
        for (int i = 0; i < n; i++) if (!lost[i] && (bi < 0 || score[i] > score[bi])) bi = i;
        if (bi < 0)                        /* every move leaves one: lose least */
            for (int i = 0; i < n; i++) if (bi < 0 || score[i] > score[bi]) bi = i;
        snprintf(fa_note, sizeof fa_note, "search score=%d", score[bi]);
    }
    fa_last = cs[bi].m;
    return fa_last;
}

/* ---------- policies: the workable set narrows with every move ---------- */
enum { P_BASE, P_RNG, P_BF, P_RNGBF, P_VIOLENT, P_KILL, N_POL };
static const char *POLNAME[N_POL] = {"base", "rng", "bf", "rngbf", "violent", "kill"};
static int cur_policy = P_BASE, small_set = 4;

static int policy_from_name(const char *n) { for (int i = 0; i < N_POL; i++) if (!strcmp(n, POLNAME[i])) return i; return -1; }

static unsigned rnd_state = 12345;
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 16) & 0x7fff; }
static long mem_moves, mem_active;                              /* arena diagnostics: moves where memory had an opinion */
static int explore;                                              /* CHESSY_SEED != 0: vary among near-equal moves */

/* Root rule for the positions the policy does not search: a mate first; never
 * walk into mate in one or stalemate if avoidable; then the best immediate
 * material (gain - loss); then the most own legal moves; then the usual order. */
typedef struct { int first, step, n; const Pos *p; int *safe, *mob; const Cand *cs; } MlmWorker;
static void *mlm_worker(void *arg) {
    MlmWorker *w = arg;
    for (int i = w->first; i < w->n; i += w->step) {
        Pos q = make_move(w->p, w->cs[i].m);
        Move lm[256]; int cnt = gen_legal(&q, lm);
        if (!cnt) w->safe[i] = in_check(&q, q.side) ? 2 : 0;
        else {
            Fatal fi;
            fatal_move_checker(&q, lm, cnt, w->p->side, &fi);
            w->safe[i] = fi.kind == 3 ? 0 : 1;
        }
        w->mob[i] = mlm_mobility(&q, w->p->side);
    }
    return NULL;
}
static int mlm_pick(const Pos *p, const Cand *cs, int n) {
    pthread_t tid[64]; MlmWorker w[64];
    int safe[256], mob[256], started[64], nt = threads < 64 ? threads : 64;
    for (int t = 0; t < nt; t++) {
        w[t] = (MlmWorker){ t, nt, n, p, safe, mob, cs };
        started[t] = nt > 1 && pthread_create(&tid[t], NULL, mlm_worker, &w[t]) == 0;
        if (!started[t]) mlm_worker(&w[t]);
    }
    for (int t = 0; t < nt; t++) if (started[t]) pthread_join(tid[t], NULL);
    int b = 0;
    for (int i = 1; i < n; i++) {
        int d = safe[i] - safe[b];
        if (!d) d = (cs[i].ev.gain - cs[i].ev.threat) - (cs[b].ev.gain - cs[b].ev.threat);
        if (!d) d = mob[i] - mob[b];
        if (d > 0 || (!d && candidate_better(&cs[i], &cs[b]))) b = i;
    }
    if (trace) { char ms[8]; move_to_str(cs[b].m, ms);
        tprintf("  path: max-legal-moves: %s (%d own legal moves next turn)\n", ms, mob[b]); }
    return b;
}

/* ---------- voters: the metrics vote, the majority decides ----------
 * notes/voters.md: --voters makes the metrics vote for the next move instead
 * of a single one deciding.  The seven voters are the piece-economy horizon
 * search, the max-legal-moves root rule, the racy-assaults pick, its
 * fa-search variant (the search's own move when the race gains nothing), its
 * fa-squeeze variant (the attrition pick over the fa-paths lists), the
 * q-mobility horizon search and the IC (tempo/hold-area) preference.
 * `--voters LIST` (comma-separated, e.g. --voters fa-search,fa,fa-squeeze,ic,mlm)
 * selects which voters are on the ballot; without a list every voter votes.
 * Each voter names one legal move for the side to move, or abstains; the move
 * with the largest weight is played.  The forest guidance (prefix,
 * sub-prefix, fusion) stays above the vote, and a mate in hand still comes
 * first.
 * --mirror-rule ranks the voters by how well they would have predicted the
 * opponent's actual moves so far in this game: every unscored turn of the
 * opponent is replayed, each voter names its move for the opponent there,
 * and every exact hit raises that voter's weight by one.  The vote shifts to
 * the most knowledgeable experts - a cheap answer to the horizon problem
 * against a strong opponent, because the voters that read the opponent
 * right are the ones whose own moves are informed by what is actually
 * coming.  Until the first hit every voter weighs one; the stats are kept
 * per side and reset whenever the game, its root or its line changes. */

/* The workable candidate set of the policy section: not NOGO, then also not
 * soft-bad, then every legal move. */
static int voter_workable(const Cand *cs, int n, Move *out) {
    int W0[256], n0 = 0, W[256], nw = 0;
    for (int i = 0; i < n; i++) if (cs[i].f[4] != 1) W0[n0++] = i;
    for (int i = 0; i < n0; i++) if (cs[W0[i]].tier >= 0) W[nw++] = W0[i];
    if (!nw) { memcpy(W, W0, sizeof(int) * (size_t)n0); nw = n0; }
    if (!nw) { for (int i = 0; i < n; i++) W[nw++] = i; }
    for (int i = 0; i < nw; i++) out[i] = cs[W[i]].m;
    return nw;
}

/* One voter's move for whoever is to move in p - the metrics evaluate the
 * side to move, so the same ballot serves our move and, one ply later, the
 * mirrored prediction of the opponent's reply.  0 = abstention.  The mode
 * flags are saved and restored on this thread's search state: a voter's search
 * must not change another voter's mode; callers keep trace off while ballots
 * run so no voter prints a path. */
static Move voter_ballot(int v, const Pos *p, const Cand *cs, int n) {
    Move m = 0;
    if (v == V_PE || v == V_QM) {
        int keep_pe = piece_economy_enabled, keep_gpp = gpp_enabled,
            keep_mlm = mlm_enabled, keep_qm = qm_enabled;
        piece_economy_enabled = v == V_PE; gpp_enabled = 0;
        mlm_enabled = 0; qm_enabled = v == V_QM;
        Move cand[256];
        int nc = voter_workable(cs, n, cand);
        m = nc ? brute_force(p, cand, nc) : 0;
        piece_economy_enabled = keep_pe; gpp_enabled = keep_gpp;
        mlm_enabled = keep_mlm; qm_enabled = keep_qm;
    } else if (v == V_MLM) {
        m = cs[mlm_pick(p, cs, n)].m;
    } else if (v == V_FA) {
        m = fa_move(p, cs, n, 0, 0);
    } else if (v == V_FAS) {          /* fa-search: the race, else the search's own move */
        m = fa_move(p, cs, n, 0, 1);
    } else if (v == V_FSQ) {          /* fa-squeeze: cut their good paths whatever the race */
        int keep_s = fa_squeeze, keep_p = fa_paths;
        fa_squeeze = 1;
        if (!fa_paths) fa_paths = 8;
        m = fa_move(p, cs, n, 0, 0);
        fa_squeeze = keep_s; fa_paths = keep_p;
    } else if (v == V_DUR) {
        m = dur_ballot(p, cs, n);
    } else {                                    /* V_IC: the most tempo-gaining move */
        int bi = 0;
        for (int i = 1; i < n; i++)
            if (cs[i].ev.ic_delta > cs[bi].ev.ic_delta ||
                (cs[i].ev.ic_delta == cs[bi].ev.ic_delta && candidate_better(&cs[i], &cs[bi]))) bi = i;
        m = cs[bi].m;
    }
    return m;
}

/* The five ballots on up to --threads workers: each worker gets its own copy
 * of the search state (mode flags, node budget), so the searching voters run
 * concurrently without overwriting one another's settings. */
typedef struct {
    const Pos *p;
    const Cand *cs;
    int n;
    atomic_int next;
    SearchState st[64];
    Move ballot[N_VOTERS];
} BallotShare;
typedef struct { BallotShare *b; int t; } BallotWorker;

static void *ballot_worker(void *arg) {
    BallotWorker *w = arg;
    BallotShare *b = w->b;
    ss = &b->st[w->t];
    int v;
    while ((v = atomic_fetch_add(&b->next, 1)) < N_VOTERS)
        if (voter_on(v)) b->ballot[v] = voter_ballot(v, b->p, b->cs, b->n);
    return NULL;
}

static void voters_ballots_par(const Pos *p, const Cand *cs, int n, Move *ballot) {
    int nt = threads < N_VOTERS ? threads : N_VOTERS;
    if (nt > 64) nt = 64;
    int keep_trace = trace; trace = 0;
    for (int v = 0; v < N_VOTERS; v++) ballot[v] = 0;
    if (nt <= 1) {
        for (int v = 0; v < N_VOTERS; v++)
            if (voter_on(v)) ballot[v] = voter_ballot(v, p, cs, n);
    } else {
        BallotShare b = { .p = p, .cs = cs, .n = n };
        pthread_t tid[64]; BallotWorker w[64]; int started[64];
        for (int t = 0; t < nt; t++) {
            b.st[t] = *ss;
            w[t] = (BallotWorker){ &b, t };
            started[t] = pthread_create(&tid[t], NULL, ballot_worker, &w[t]) == 0;
            if (!started[t]) ballot_worker(&w[t]);
        }
        for (int t = 0; t < nt; t++) if (started[t]) pthread_join(tid[t], NULL);
        for (int v = 0; v < N_VOTERS; v++) ballot[v] = b.ballot[v];
        for (int t = 0; t < nt; t++) { ss->calls += b.st[t].calls; ss->dia_nodes += b.st[t].dia_nodes; }
    }
    trace = keep_trace;
}

/* Mirror-rule bookkeeping: the plies of the running game each side has
 * already predicted, that game's root and line, and the hits. */
static int mv_scored[2];
static int mv_hits[2][N_VOTERS];
static uint64_t mv_root_hash, mv_line[2];
static int mv_seen_any;

static void voters_mirror_reset(void) {
    mv_seen_any = 0; mv_root_hash = 0;
    for (int s = 0; s < 2; s++) {
        mv_scored[s] = 0; mv_line[s] = 0;
        for (int v = 0; v < N_VOTERS; v++) mv_hits[s][v] = 0;
    }
}

/* Replay the opponent's unscored turns on up to --threads workers: the turns
 * are independent, each worker keeps its own Co copy and search state, and the
 * hits are merged in voter order after the join. */
typedef struct {
    const Pos *root;
    const Move *gmv;
    const uint64_t *hist;
    Co co;
    int gnm, our_side, from, first, step;
    SearchState st;
    int hits[N_VOTERS];
} MirrorWorker;

static void mirror_replay(MirrorWorker *w) {
    for (int i = w->from + w->first; i < w->gnm; i += w->step) {
        if ((w->root->side ^ (i & 1)) == w->our_side) continue;     /* our own move */
        Pos pos = *w->root;
        for (int k = 0; k < i; k++) pos = make_move(&pos, w->gmv[k]);
        Cand cs[256]; Ctx ctx;
        int n = evaluate_moves(&pos, w->hist, i, &w->co, cs, &ctx);
        if (!n) continue;
        for (int v = 0; v < N_VOTERS; v++)
            if (voter_on(v) && voter_ballot(v, &pos, cs, n) == w->gmv[i]) w->hits[v]++;
    }
}

static void *mirror_worker(void *arg) {
    MirrorWorker *w = arg;
    ss = &w->st;
    mirror_replay(w);
    return NULL;
}

/* Replay the opponent's unscored turns of this game: every voter names its
 * move for the opponent there, and a match with the move actually played is
 * a hit.  A different game, root, line or a rewind starts the bookkeeping
 * over; nothing is fatal - the vote just stays unweighted a little longer. */
static void voters_mirror_update(const Pos *root, const Move *gmv, int gnm,
                                 const uint64_t *hist, Co *co, int our_side) {
    if (!mirror_rule || !voters_enabled || !root || !gmv) return;
    uint64_t rh = pos_hash(root);
    int fresh = !mv_seen_any || mv_root_hash != rh;
    if (!fresh && (mv_scored[0] > gnm || mv_scored[1] > gnm)) fresh = 1;
    if (!fresh && mv_scored[our_side] > 0) {      /* the scored plies must still be this line */
        Pos chk = *root;
        for (int k = 0; k < mv_scored[our_side]; k++) chk = make_move(&chk, gmv[k]);
        if (pos_hash(&chk) != mv_line[our_side]) fresh = 1;
    }
    if (fresh) voters_mirror_reset();
    mv_seen_any = 1; mv_root_hash = rh;
    int from = mv_scored[our_side];
    if (from >= gnm) return;
    int nt = threads < gnm - from ? threads : gnm - from;
    if (nt > 64) nt = 64;
    int keep_trace = trace; trace = 0;
    if (nt <= 1) {
        MirrorWorker w = { .root = root, .gmv = gmv, .hist = hist, .co = *co,
                           .gnm = gnm, .our_side = our_side, .from = from, .step = 1 };
        mirror_replay(&w);
        for (int v = 0; v < N_VOTERS; v++) mv_hits[our_side][v] += w.hits[v];
    } else {
        pthread_t tid[64]; MirrorWorker w[64]; int started[64];
        for (int t = 0; t < nt; t++) {
            w[t] = (MirrorWorker){ .root = root, .gmv = gmv, .hist = hist, .co = *co,
                                   .gnm = gnm, .our_side = our_side, .from = from,
                                   .first = t, .step = nt };
            w[t].st = *ss;
            started[t] = pthread_create(&tid[t], NULL, mirror_worker, &w[t]) == 0;
            if (!started[t]) mirror_worker(&w[t]);
        }
        for (int t = 0; t < nt; t++) if (started[t]) pthread_join(tid[t], NULL);
        for (int t = 0; t < nt; t++) {
            for (int v = 0; v < N_VOTERS; v++) mv_hits[our_side][v] += w[t].hits[v];
            ss->calls += w[t].st.calls; ss->dia_nodes += w[t].st.dia_nodes;
        }
    }
    trace = keep_trace;
    mv_scored[our_side] = gnm;
    Pos cur = *root;
    for (int k = 0; k < gnm; k++) cur = make_move(&cur, gmv[k]);
    mv_line[our_side] = pos_hash(&cur);
}

static Move voters_last;                /* the last elected move, for the info line */
static char voters_note[160];

/* Tally the ballots with the given weights: the heaviest move wins, ties keep
 * the voter order and then the CoEn key.  Returns -1 when nothing weighs in. */
static int voters_tally(const Move *ballot, const int *weight, const Cand *cs, int n, long *tally_out) {
    long tally[256] = {0};
    int patron[256];
    for (int i = 0; i < n; i++) patron[i] = N_VOTERS;
    for (int v = 0; v < N_VOTERS; v++) {
        if (!ballot[v]) continue;
        for (int i = 0; i < n; i++)
            if (cs[i].m == ballot[v]) {
                tally[i] += weight[v];
                if (patron[i] == N_VOTERS) patron[i] = v;
                break;
            }
    }
    int win = -1;
    for (int i = 0; i < n; i++)
        if (tally[i] > 0 && (win < 0 || tally[i] > tally[win] ||
             (tally[i] == tally[win] && (patron[i] < patron[win] ||
              (patron[i] == patron[win] && candidate_better(&cs[i], &cs[win])))))) win = i;
    if (win >= 0 && tally_out) *tally_out = tally[win];
    return win;
}

/* The vote: every voter names a move, the weights are tallied per move, and
 * the heaviest move is elected.  Ties keep the voter order (piece-economy
 * before max-legal-moves before racy assaults, fa-search and fa-squeeze,
 * before q-mobility before IC),
 * then the CoEn key.  When the mirror rule has zeroed every ballot that names
 * a move this turn, the vote falls back to one ballot one vote.  Returns 0
 * only when every voter abstains. */
static Move voters_elect(const Pos *p, const Cand *cs, int n) {
    Move ballot[N_VOTERS];
    int weight[N_VOTERS], any_hit = 0;
    for (int v = 0; v < N_VOTERS; v++) if (mv_hits[p->side][v]) any_hit = 1;
    dur_crack(0);                               /* load the table before the workers start */
    voters_ballots_par(p, cs, n, ballot);
    for (int v = 0; v < N_VOTERS; v++)
        weight[v] = (!mirror_rule || !any_hit) ? 1 : mv_hits[p->side][v];
    long elected = 0;
    int win = voters_tally(ballot, weight, cs, n, &elected);
    if (win < 0) {                              /* no move carries any weight: one ballot, one vote */
        int any_ballot = 0;
        for (int v = 0; v < N_VOTERS; v++) if (ballot[v]) any_ballot = 1;
        if (any_ballot) {
            for (int v = 0; v < N_VOTERS; v++) weight[v] = ballot[v] ? 1 : 0;
            win = voters_tally(ballot, weight, cs, n, &elected);
        }
    }
    if (trace) {
        tprintf("  path: voters:");
        for (int v = 0; v < N_VOTERS; v++) {
            if (!voter_on(v)) continue;
            char b[8] = "-";
            if (ballot[v]) move_to_str(ballot[v], b);
            tprintf(" %s=%s(w%d)", VOTER_NAME[v], b, weight[v]);
        }
        if (win < 0) tprintf(" -> every voter abstained\n");
        else { char b[8]; move_to_str(cs[win].m, b); tprintf(" -> %s (weight %ld)\n", b, elected); }
    }
    if (win < 0) { voters_last = 0; voters_note[0] = 0; return 0; }
    voters_last = cs[win].m;
    size_t used = 0;
    for (int v = 0; v < N_VOTERS; v++)
        if (ballot[v] == cs[win].m)
            used += (size_t)snprintf(voters_note + used, sizeof voters_note - used, "%s%s(w%d)",
                                     used ? "+" : "", VOTER_NAME[v], weight[v]);
    if (!used) snprintf(voters_note, sizeof voters_note, "weight %ld", elected);
    return cs[win].m;
}

/* ---------- pawn-1st: a protected pawn runs as far as it can ----------
 * The lead pawn is our most advanced one.  Each turn, among the moves that
 * pass a shallow material search and lose nothing (gain >= threat) and leave
 * the pawn safe (what we lose on its square in one exchange is 0):
 *   breach  the pawn is attacked beyond its defence: the minimal patch, i.e.
 *           the cheapest piece that mends it (capture, defender, or a step);
 *   else    push it ahead, when the new square holds;
 *   else    prepare: the cheapest move after which a push would hold.
 * Nothing fits: the decision passes on.  --pawn-1st turns it on. */
static const int P1V[7] = {0, 100, 300, 300, 500, 900, 10000};
static Move pawn1_last;
static char pawn1_note[128];
static int p1_rank(int sq, int side) { return side == WHITE ? sq >> 3 : 7 - (sq >> 3); }
/* What `side` loses on the piece at sq in one exchange; 1 = a bare breach. */
static int p1_loss(const Pos *q, int sq, int side) {
    int a = 0, d = 0, cheapest = 0;
    for (int f = 0; f < 64; f++) {
        if (f == sq || !q->sq[f] || !gpp_guards(q, f, sq)) continue;
        if (PCOL(q->sq[f]) == side) d++;
        else { a++; int v = P1V[PTYPE(q->sq[f])]; if (!cheapest || v < cheapest) cheapest = v; }
    }
    if (!a) return 0;
    int v = P1V[PTYPE(q->sq[sq])];
    if (!d) return v;
    if (cheapest < v) return v - cheapest;
    return a > d ? 1 : 0;
}
/* Centre first: d/e pawns run to the 6th rank, then c/f to the 5th, b/g and
 * a/h only to the 4th.  A pawn is open while it is below its cap and not
 * blocked; the lead is the most advanced open pawn of the lowest tier.  With
 * few pieces left (an endgame) every pawn may run and the most advanced leads. */
static int p1_tier(int file) { int d = abs(2 * file - 7); return d <= 1 ? 0 : d <= 3 ? 1 : d <= 5 ? 2 : 3; }
static int p1_lead(const Pos *q, int side) {
    int pieces = 0;
    for (int sq = 0; sq < 64; sq++)
        if (q->sq[sq] && PTYPE(q->sq[sq]) != PAWN && PTYPE(q->sq[sq]) != KING) pieces++;
    static const int cap[4] = {5, 4, 3, 3};
    int endgame = pieces <= 4, dir = side == WHITE ? 8 : -8;
    int best = -1, bt = 9, br = -1, bl = 0;
    for (int sq = 0; sq < 64; sq++) {
        if (q->sq[sq] != (uint8_t)(PAWN | (side << 3))) continue;
        int r = p1_rank(sq, side), t = endgame ? 0 : p1_tier(sq & 7);
        if (!endgame && r >= cap[t]) continue;                 /* far enough for its file */
        if (sq + dir < 0 || sq + dir > 63 || q->sq[sq + dir]) continue;     /* blocked */
        int l = p1_loss(q, sq, side);
        if (t < bt || (t == bt && (r > br || (r == br && l < bl)))) { best = sq; bt = t; br = r; bl = l; }
    }
    return best;
}
/* The rear that keeps the pawn and the king alive: developed knights and
 * bishops, a castled king, the king's pawn shield, a piece defending the lead
 * pawn.  The further the pawn has run, the more of it must stand behind. */
static int p1_support(const Pos *q, int side, int lead) {
    int pts = 0, k = -1;
    for (int sq = 0; sq < 64; sq++) {
        int pc = q->sq[sq];
        if (!pc || PCOL(pc) != side) continue;
        int t = PTYPE(pc);
        if ((t == KNIGHT || t == BISHOP) && p1_rank(sq, side) > 0) pts++;
        if (t == KING) k = sq;
    }
    if (k >= 0) {
        int kf = k & 7, shield = 0;
        if (p1_rank(k, side) == 0 && (kf >= 6 || kf <= 2)) pts++;          /* castled */
        for (int sq = 0; sq < 64; sq++)
            if (q->sq[sq] == (uint8_t)(PAWN | (side << 3)) && abs((sq & 7) - kf) <= 1 &&
                p1_rank(sq, side) >= 1 && p1_rank(sq, side) <= 2) shield++;
        if (shield >= 2) pts++;
    }
    for (int f = 0; f < 64 && q->sq[lead] == (uint8_t)(PAWN | (side << 3)); f++)
        if (f != lead && q->sq[f] && PCOL(q->sq[f]) == side && PTYPE(q->sq[f]) != PAWN && gpp_guards(q, f, lead)) { pts++; break; }
    return pts;
}
static int p1_need(int rank) { return rank <= 2 ? 0 : rank - 2 > 4 ? 4 : rank - 2; }
/* Mobility of the rear material: how many squares our knights, bishops, rooks
 * and queen could reach right now.  Pure geometry, no legality filtering - it
 * is a tiebreaker between candidate rear moves, not an evaluator, so a
 * cornered knight (2 squares) loses to a centralized one (8) even though
 * p1_support counted both as one developed piece.  CHESSY_P1_MOB=0 switches
 * the mobility tiebreakers off (the first pawn-1st version, for comparison). */
static int p1_mob_on(void) {
    const char *s = getenv("CHESSY_P1_MOB");
    return !(s && *s == '0');
}
static int p1_mob(const Pos *q, int side) {
    static const int ndr[8] = {-2,-2,-1,-1,1,1,2,2}, ndf[8] = {-1,1,-2,2,-2,2,-1,1};
    static const int sdr[8] = {-1,-1,-1,0,0,1,1,1}, sdf[8] = {-1,0,1,-1,1,-1,0,1};
    int n = 0;
    for (int sq = 0; sq < 64; sq++) {
        int pc = q->sq[sq];
        if (!pc || PCOL(pc) != side) continue;
        int t = PTYPE(pc), r = sq >> 3, f = sq & 7;
        if (t == KNIGHT) {
            for (int k = 0; k < 8; k++) {
                int rr = r + ndr[k], ff = f + ndf[k];
                if (rr < 0 || rr > 7 || ff < 0 || ff > 7) continue;
                int oc = q->sq[rr * 8 + ff];
                if (!oc || PCOL(oc) != side) n++;
            }
        } else if (t == BISHOP || t == ROOK || t == QUEEN) {
            for (int k = 0; k < 8; k++) {
                if (t == BISHOP && (sdr[k] == 0 || sdf[k] == 0)) continue;   /* diagonals only */
                if (t == ROOK && sdr[k] != 0 && sdf[k] != 0) continue;       /* orthogonals only */
                int rr = r + sdr[k], ff = f + sdf[k];
                while (rr >= 0 && rr <= 7 && ff >= 0 && ff <= 7) {
                    int oc = q->sq[rr * 8 + ff];
                    if (!oc) n++;
                    else { if (PCOL(oc) != side) n++; break; }
                    rr += sdr[k]; ff += sdf[k];
                }
            }
        }
    }
    return n;
}
/* Does candidate i beat the current best j on the tiebreak after the primary
 * key (equal cost for patch/prepare, equal support for the rear)?  With
 * mobility on, the move that leaves the rear material more mobile wins; then
 * the search score, then the candidate order.  j < 0 (no best yet) always loses. */
/* Tiebreak after the kind's own primary key (cost for patch/prepare, support
 * for the rear): with the rules on, the centre piece goes first (rule 2), then
 * the rear mobility, then the least material left hanging (rule 5), then the
 * search score.  ci/cj: the candidate lands on the d/e files. */
static int p1_tb_better(const Cand *cs, const int *score, int i, int j, int m2, int mj, int mob,
                        int rules, int ci, int cj) {
    if (j < 0) return 1;
    if (rules && ci != cj) return ci > cj;                                   /* rule 2: occupy the centre */
    if (mob && m2 != mj) return m2 > mj;
    if (rules && cs[i].ev.threat != cs[j].ev.threat) return cs[i].ev.threat < cs[j].ev.threat;  /* rule 5 */
    if (score[i] != score[j]) return score[i] > score[j];
    return candidate_better(&cs[i], &cs[j]);
}
/* Rule 1: pieces stay behind pawns - their role is to support the backyard.
 * The front is the most advanced own pawn's rank; a piece whose destination
 * reaches or passes it has crossed the pawn wall.  With no pawns there is
 * nothing to stay behind.  CHESSY_P1_BACK=0 switches the rule off. */
static int p1_back_on(void) {
    const char *s = getenv("CHESSY_P1_BACK");
    return !(s && *s == '0');
}
static int p1_front(const Pos *q, int side) {
    int f = -1;
    for (int sq = 0; sq < 64; sq++)
        if (q->sq[sq] == (uint8_t)(PAWN | (side << 3))) { int r = p1_rank(sq, side); if (r > f) f = r; }
    return f;
}
/* Rule 2: don't move one pawn many times in a row - repeat only when there is
 * no other variant.  CHESSY_P1_REPEAT=0 switches the rule off. */
static int p1_repeat_on(void) {
    const char *s = getenv("CHESSY_P1_REPEAT");
    return !(s && *s == '0');
}
/* The five new rules (check prevention, centre occupation, flank blocking,
 * breach-cover, minimal-loss exchanges); CHESSY_P1_RULES=0 = the two-rule
 * version, for comparison. */
static int p1_rules_on(void) {
    const char *s = getenv("CHESSY_P1_RULES");
    return !(s && *s == '0');
}
/* New rule 1: does the side to move (the rival) have a materially safe check
 * against `us` in q - a checking move whose piece we cannot simply take (it
 * lands unattacked, or defended)?  Candidates that leave one are refused in
 * the strict pass; when nothing can prevent it, the pass relaxes. */
static int p1_leaves_safe_check(const Pos *q, int us) {
    Move lm[256]; int n = gen_legal(q, lm);
    for (int i = 0; i < n; i++) {
        Pos r = make_move(q, lm[i]);
        if (!in_check(&r, us)) continue;
        int t = MTO(lm[i]);
        if (!attacked(&r, t, us)) return 1;               /* we cannot even take it */
        if (!attacked(&r, t, us ^ 1)) return 1;           /* defended: taking it loses material */
    }
    return 0;
}
enum { P1_NONE, P1_PATCH, P1_COVER, P1_REAR, P1_FLANK, P1_PUSH2, P1_PUSH, P1_PREP };
/* One collection pass: the chosen candidate index, or -1 when this pass
 * yields nothing.  behind_only enforces the first rear rule (a piece move must
 * end strictly behind the pawn front - the second pass drops it, so a piece
 * crosses only when no behind variant exists); same enforces the second (the
 * lead pawn is the one our own previous move pushed: re-pushing it is the last
 * resort, another pawn's push comes first).  check_filter is new rule 1: a
 * candidate that leaves the rival a materially safe check is refused; rules
 * turns on the new-rule kinds and tiebreaks. */
static int p1_select(const Pos *p, const Cand *cs, int n, int *score, int top, int marg,
                     int lead, int same, int behind_only, int mob, int rules, int check_filter,
                     int opp_to, int *kind_out, int *cur_mob_out, int *rear_mob_out) {
    int us = p->side, breach = p1_loss(p, lead, us) > 0, dir = us == WHITE ? 1 : -1;
    int front = p1_front(p, us);                       /* -1 only when no pawns: rule 1 is void */
    int pieces = 0;
    for (int sq = 0; sq < 64; sq++)
        if (p->sq[sq] && PTYPE(p->sq[sq]) != PAWN && PTYPE(p->sq[sq]) != KING) pieces++;
    static const int cap[4] = {5, 4, 3, 3};
    int endgame = pieces <= 4;
    int ahead = lead + 8 * dir, push_unsafe = 0;         /* is the square in front unsafe right now? */
    if (!breach && ahead >= 0 && ahead < 64 && !p->sq[ahead]) {
        Pos h = *p;
        h.sq[ahead] = h.sq[lead]; h.sq[lead] = 0;
        push_unsafe = p1_loss(&h, ahead, us) > 0;
    }
    /* New rule 4 (FA flavour): the opponent's last move is the assault signal.
     * Every attack needs its plies, so the piece it just moved tells the route:
     * our material it now attacks beyond defence is where the breach is most
     * possible - that is where material concentrates. */
    int bs[8], bn = 0;                                  /* our material it breaches */
    if (rules && opp_to >= 0 && opp_to < 64 && p->sq[opp_to] && PCOL(p->sq[opp_to]) != us) {
        for (int sq = 0; sq < 64 && bn < 8; sq++) {
            int pc = p->sq[sq];
            if (!pc || PCOL(pc) != us || sq == lead || PTYPE(pc) == KING) continue;
            if (gpp_guards(p, opp_to, sq) && p1_loss(p, sq, us) > 0) bs[bn++] = sq;
        }
    }
    /* New rule 3: when the centre is occupied (both own centre pawns advanced
     * past home), the flank pawns act to block or prevent rival actions. */
    int center_occ = 0;
    if (rules) {
        int d = 0, e = 0;
        for (int sq = 0; sq < 64; sq++) {
            if (p->sq[sq] != (uint8_t)(PAWN | (us << 3))) continue;
            int f = sq & 7;
            if (f == 3 && p1_rank(sq, us) >= 2) d = 1;
            if (f == 4 && p1_rank(sq, us) >= 2) e = 1;
        }
        center_occ = d && e;
    }
    int push = -1, push2 = -1, patch = -1, prep = -1, cover = -1, flank = -1;
    int cost_patch = 1 << 30, cost_prep = 1 << 30, cover_val = -1, cover_cost = 1 << 30, flank_fs = -1;
    int patch_mob = -1, prep_mob = -1, cover_mob = -1, flank_mob = -1;
    int patch_ctr = 0, prep_ctr = 0, cover_ctr = 0, flank_ctr = 0;
    for (int i = 0; i < n; i++) {
        if (score[i] < top - marg || cs[i].ev.gain < cs[i].ev.threat) continue;
        if (wall_refused(pos_hash(p), cs[i].m)) continue;
        int from = MFROM(cs[i].m), to = MTO(cs[i].m), lsq = from == lead ? to : lead;
        Pos q = make_move(p, cs[i].m);
        if (p1_loss(&q, lsq, us) > 0) continue;          /* the pawn must end safe */
        if (check_filter && p1_leaves_safe_check(&q, us)) continue;   /* rule 1: prevent the check */
        int cost = P1V[PTYPE(p->sq[from])];
        int m2 = mob ? p1_mob(&q, us) : 0;               /* rear mobility after this move */
        int ctr = rules && PTYPE(p->sq[from]) != PAWN && ((to & 7) == 3 || (to & 7) == 4);  /* rule 2 */
        if (behind_only && front >= 0 && PTYPE(p->sq[from]) != PAWN && p1_rank(to, us) >= front)
            continue;          /* rear rule 1: pieces support the backyard, they do not cross the front */
        if (from == lead && p1_rank(to, us) > p1_rank(lead, us)) {
            if (push < 0 || p1_rank(to, us) > p1_rank(MTO(cs[push].m), us) ||
                (p1_rank(to, us) == p1_rank(MTO(cs[push].m), us) &&
                 (score[i] > score[push] || (score[i] == score[push] && candidate_better(&cs[i], &cs[push])))))
                push = i;
        }
        /* rear rule 2's other variant: another pawn runs instead of the repeat.
         * Centre first, as the lead itself is chosen: the lowest tier, then
         * the furthest push, then the search score. */
        if (same && from != lead && p->sq[from] == (uint8_t)(PAWN | (us << 3)) &&
                p1_rank(to, us) > p1_rank(from, us) && p1_loss(&q, to, us) == 0 &&
                (endgame || p1_rank(from, us) < cap[p1_tier(from & 7)])) {
            int t = endgame ? 0 : p1_tier(from & 7);
            int tb = push2 >= 0 ? (endgame ? 0 : p1_tier(MFROM(cs[push2].m) & 7)) : 9;
            if (push2 < 0 || t < tb ||
                (t == tb && (p1_rank(to, us) > p1_rank(MTO(cs[push2].m), us) ||
                 (p1_rank(to, us) == p1_rank(MTO(cs[push2].m), us) &&
                  (score[i] > score[push2] || (score[i] == score[push2] && candidate_better(&cs[i], &cs[push2])))))))
                push2 = i;
        }
        /* patch and prepare: the cheapest mend first, then the rules tiebreaks */
        if (breach && (cost < cost_patch || (cost == cost_patch && p1_tb_better(cs, score, i, patch, m2, patch_mob, mob, rules, ctr, patch_ctr))))
            { patch = i; cost_patch = cost; patch_mob = m2; patch_ctr = ctr; }
        if (push_unsafe && from != lead) {                /* would a push hold after this move? */
            int ns = lead + 8 * dir;
            if (ns < 0 || ns > 63 || q.sq[ns]) continue;
            Pos h = q;
            h.sq[ns] = h.sq[lead]; h.sq[lead] = 0;
            if (p1_loss(&h, ns, us) > 0) continue;
            if (cost < cost_prep || (cost == cost_prep && p1_tb_better(cs, score, i, prep, m2, prep_mob, mob, rules, ctr, prep_ctr)))
                { prep = i; cost_prep = cost; prep_mob = m2; prep_ctr = ctr; }
        }
        /* rule 4: cover the material the rival's last move set out to breach:
         * retreat it to a safe square, or defend it so the attack no longer
         * wins.  The most valuable saved material first, then the cheapest
         * mend, then the rules tiebreaks. */
        if (rules && bn) {
            int val = 0;
            for (int k = 0; k < bn; k++) {
                int s = bs[k], v2 = P1V[PTYPE(p->sq[s])];
                if (from == s && p1_loss(&q, to, us) == 0 && v2 > val) val = v2;                   /* retreat */
                else if (from != s && gpp_guards(&q, to, s) && p1_loss(&q, s, us) == 0 && v2 > val) val = v2;  /* defend */
            }
            if (val > 0 && (val > cover_val || (val == cover_val && (cost < cover_cost ||
                    (cost == cover_cost && p1_tb_better(cs, score, i, cover, m2, cover_mob, mob, rules, ctr, cover_ctr))))))
                { cover = i; cover_val = val; cover_cost = cost; cover_mob = m2; cover_ctr = ctr; }
        }
        /* rule 3: a flank pawn push that blocks a free enemy pawn's advance or
         * lands where it attacks enemy material.  Attacking the heavier
         * material counts more; blocking a centre pawn counts more than a wing
         * pawn. */
        if (center_occ && p->sq[from] == (uint8_t)(PAWN | (us << 3)) &&
                (from & 7) != 3 && (from & 7) != 4 && to == from + (us == WHITE ? 8 : -8)) {
            int fs = -1, bl = us == WHITE ? to + 8 : to - 8;
            if (bl >= 0 && bl < 64 && p->sq[bl] == (uint8_t)(PAWN | ((us ^ 1) << 3)) && !p->sq[to])
                fs = 100 + (((bl & 7) == 3 || (bl & 7) == 4) ? 50 : 0);
            int up = us == WHITE ? 8 : -8;
            for (int df = -1; df <= 1; df += 2) {
                int a = to + up + df;
                if (a >= 0 && a < 64 && p->sq[a] && PCOL(p->sq[a]) == (us ^ 1) && PTYPE(p->sq[a]) != KING) {
                    int v2 = P1V[PTYPE(p->sq[a])];
                    if (v2 > fs) fs = v2;
                }
            }
            if (fs >= 0 && (fs > flank_fs || (fs == flank_fs && p1_tb_better(cs, score, i, flank, m2, flank_mob, mob, rules, ctr, flank_ctr))))
                { flank = i; flank_fs = fs; flank_mob = m2; flank_ctr = ctr; }
        }
    }
    int sup = p1_support(p, us, lead), need = p1_need(p1_rank(lead, us)), rear = -1, rear_sup = sup;
    int rear_mob = -1, rear_ctr = 0, cur_mob = mob ? p1_mob(p, us) : 0;
    *cur_mob_out = cur_mob;
    const char *nosup = getenv("CHESSY_P1_SUPPORT");        /* "0": the first version, for comparison */
    int gate = !(nosup && *nosup == '0') && !breach;
    if (gate && sup < need) {
        push = -1;                                           /* too far ahead of its rear: build the rear */
        for (int i = 0; i < n; i++) {
            if (score[i] < top - marg || cs[i].ev.gain < cs[i].ev.threat || wall_refused(pos_hash(p), cs[i].m)) continue;
            int from = MFROM(cs[i].m);
            if (from == lead) continue;
            if (behind_only && front >= 0 && PTYPE(p->sq[from]) != PAWN && p1_rank(MTO(cs[i].m), us) >= front)
                continue;               /* rule 1 applies to the rear builder too */
            Pos q = make_move(p, cs[i].m);
            if (check_filter && p1_leaves_safe_check(&q, us)) continue;   /* rule 1 applies to the rear builder too */
            if (p1_loss(&q, lead, us) > 0) continue;
            int s2 = p1_support(&q, us, lead);
            if (!mob && !rules) {                             /* the first version's rule */
                if (s2 > rear_sup || (s2 == rear_sup && rear >= 0 && (score[i] > score[rear] ||
                        (score[i] == score[rear] && candidate_better(&cs[i], &cs[rear]))))) { if (s2 > sup) { rear = i; rear_sup = s2; } }
                continue;
            }
            /* the rear must grow: support first (strictly), then the rules
             * tiebreaks, then the search score */
            if (s2 <= sup) continue;
            int m2 = p1_mob(&q, us);
            int ctr = rules && PTYPE(p->sq[from]) != PAWN && ((MTO(cs[i].m) & 7) == 3 || (MTO(cs[i].m) & 7) == 4);
            if (rear < 0 || s2 > rear_sup || (s2 == rear_sup && p1_tb_better(cs, score, i, rear, m2, rear_mob, mob, rules, ctr, rear_ctr))) {
                rear = i; rear_sup = s2; rear_mob = m2; rear_ctr = ctr;
            }
        }
    }
    if (gate && sup < need && rear < 0 && cover < 0) return -1;   /* the rear gate fired and nothing builds it */
    *rear_mob_out = rear_mob;
    /* pick order: patch (breach) > cover (the rival's last move set out to
     * breach our material) > build-rear (gate) > flank (block the rival now
     * the centre is occupied) > another pawn's push > the lead push >
     * prepare; with the lead being the same pawn our previous move pushed,
     * its own push drops to the very last resort */
    int pick, kind;
    if (breach && patch >= 0)   { pick = patch; kind = P1_PATCH; }
    else if (cover >= 0)        { pick = cover; kind = P1_COVER; }
    else if (rear >= 0)         { pick = rear;  kind = P1_REAR; }
    else if (flank >= 0)        { pick = flank; kind = P1_FLANK; }
    else if (push2 >= 0)        { pick = push2; kind = P1_PUSH2; }        /* set only when same */
    else if (!same && push >= 0){ pick = push;  kind = P1_PUSH; }
    else if (prep >= 0)         { pick = prep;  kind = P1_PREP; }
    else if (push >= 0)         { pick = push;  kind = P1_PUSH; }          /* same pawn: no other variant at all */
    else return -1;
    *kind_out = kind;
    return pick;
}
static Move pawn1_move(const Pos *p, const Cand *cs, int n, int trace_on, int repeat_sq, int opp_to) {
    pawn1_last = 0;
    int us = p->side, lead = p1_lead(p, us);
    if (lead < 0) return 0;
    const char *mn = getenv("CHESSY_P1_MIN");               /* the lead pawn must already be this far */
    if (p1_rank(lead, us) < (mn ? atoi(mn) : 0)) return 0;
    const char *mg = getenv("CHESSY_P1_MARGIN");               /* how close to the search's best a move must be */
    int marg = mg ? atoi(mg) : FA_MARGIN;
    int score[256], top = so_search(p, cs, n, score);
    int same = p1_repeat_on() && repeat_sq >= 0 && lead == repeat_sq;   /* rear rule 2: this pawn moved last turn */
    int mob = p1_mob_on(), back = p1_back_on(), rules = p1_rules_on();
    int kind = P1_NONE, pick = -1, cur_mob = 0, rear_mob = -1;
    for (int pass = 0; pass < 2 && pick < 0; pass++)       /* strict pass first: pieces behind and no safe check left */
        pick = p1_select(p, cs, n, score, top, marg, lead, same, back && pass == 0, mob,
                         rules, rules && pass == 0, opp_to, &kind, &cur_mob, &rear_mob);
    if (pick < 0) return 0;
    int sup = p1_support(p, us, lead), need = p1_need(p1_rank(lead, us));
    char b[16];
    snprintf(b, sizeof b, "%c%d", 'a' + (lead & 7), (lead >> 3) + 1);
    const char *kind_s = kind == P1_PATCH ? "patch" : kind == P1_COVER ? "cover (guard the rival's target)"
                       : kind == P1_REAR ? "build-rear" : kind == P1_FLANK ? "flank (block the rival)"
                       : kind == P1_PUSH2 ? "push (another pawn)"
                       : kind == P1_PUSH ? (same ? "push (the same pawn again: no other variant)" : "push") : "prepare";
    if (kind == P1_REAR && mob)
        snprintf(pawn1_note, sizeof pawn1_note, "%s of the pawn on %s (support %d/%d, mob %d->%d)", kind_s, b, sup, need, cur_mob, rear_mob);
    else
        snprintf(pawn1_note, sizeof pawn1_note, "%s of the pawn on %s (support %d/%d)", kind_s, b, sup, need);
    if (trace_on) tprintf("    pawn-1st: lead pawn %s%s%s\n", b,
                          p1_loss(p, lead, us) > 0 ? " is breached" : "", same ? " was pushed last turn" : "");
    pawn1_last = cs[pick].m;
    return pawn1_last;
}

static Move choose_move(const Pos *p, const uint64_t *hist, int nh, Co *co, const PieceTrack *gtrack,
                        const Pos *root, const Move *gmv, int gnm) {
    coen_pick_kind = 0;
    Cand cs[256]; Ctx ctx;
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    if (!n) return 0;
    int best = 0;
    for (int i = 1; i < n; i++) if (candidate_better(&cs[i], &cs[best])) best = i;
    /* The kick list is the top of the decision stack: a move it ranks below
     * --wall-kick is refused by every step, the exact prefix and --pawn-1st
     * included, and the next step supplies another. */
    if (trace) {
        char list[160] = ""; int cnt = 0;
        for (int i = 0; i < n; i++)
            if (wall_refused(pos_hash(p), cs[i].m)) {
                char b[8]; move_to_str(cs[i].m, b);
                if (strlen(list) < 140) snprintf(list + strlen(list), sizeof list - strlen(list), " %s(%.1f)", b, kick_rank(pos_hash(p), cs[i].m));
                cnt++;
            }
        if (cnt) tprintf("  path: kick-list (top): %d of %d moves refused:%s\n", cnt, n, list);
    }
    if (cs[best].instinct_rank == R_EXACT_PREFIX && !wall_refused(pos_hash(p), cs[best].m)) {
        if (trace) { char b[8]; move_to_str(cs[best].m, b);
            tprintf("  path: EXACT_PREFIX instinct: %s\n", b); }
        return cs[best].m;
    }
    /* --pawn-1st is the top of the decision stack: the strong opening, the
     * perhaps prefix, the sub-prefix, fusion and the book PREFIX all fall
     * behind it.  Only the EXACT_PREFIX instinct (a remembered line against
     * this very opponent) and a mate in hand outrank the pawn run. */
    if (pawn1_enabled) {
        int repeat_sq = -1;              /* rear rule 2: our own previous move's destination, when a pawn stands on it */
        if (gnm >= 2) {                  /* gmv[gnm-1] was the rival's reply, gmv[gnm-2] our previous move */
            int lt = MTO(gmv[gnm - 2]);
            if (lt >= 0 && lt < 64 && p->sq[lt] == (uint8_t)(PAWN | (p->side << 3))) repeat_sq = lt;
        }
        int opp_to = -1;                  /* new rule 4: the square of the piece the rival's last move put there */
        if (gnm >= 1) {
            int t = MTO(gmv[gnm - 1]);
            if (t >= 0 && t < 64 && p->sq[t] && PCOL(p->sq[t]) != p->side) opp_to = t;
        }
        Move pm1 = pawn1_move(p, cs, n, trace, repeat_sq, opp_to);
        if (pm1) {
            if (trace) { char b[8]; move_to_str(pm1, b);
                tprintf("  path: pawn-1st: %s (%s)\n", b, pawn1_note); }
            return pm1;
        }
    }
    /* -strong-opening [NAME]: the built-in opening line runs FIRST, ahead of
     * every other guidance step.  On the engine's first move of the game the
     * line is fixed - the named one, or a random opening of the table - and
     * while the game stays on it the line's next move is played, subject to
     * the same safety gates as the perhaps prefix (a mate in hand and the
     * EXACT_PREFIX instinct still take precedence).  Once the line is
     * exhausted, or the game leaves it, the steps below apply in their usual
     * order: the perhaps prefix, the sub-prefix, fusion, and the mode's own
     * behavior. */
    if (strong_opening_on) {
        strong_opening_pick(p, gtrack);
        Move om = strong_opening_move(p);
        if (om) {
            int mate = 0;               /* a mate in hand still outranks the opening line */
            for (int i = 0; i < n; i++)
                if (atom_enabled[A_MATE] && cs[i].ev.obs[A_MATE]) mate = 1;
            const char *reject = so_gate(p, cs, n, om);
            if (!reject && !mate) {
                if (trace) { char b[8]; move_to_str(om, b);
                    tprintf("  path: strong-opening (%s): %s\n", OPENINGS[so_idx].name, b); }
                from_prefix = 1;
                return om;
            }
            if (trace) { char b[8]; move_to_str(om, b);
                tprintf("  path: strong-opening (%s) refuses %s: %s\n", OPENINGS[so_idx].name, b,
                        reject ? reject : "a mate in hand outranks the opening line"); }
        }
        /* 1.1: the standard defense/attack of the strong opening.  The line
         * gave no move this turn (the game left it, the line is exhausted, or
         * a gate refused it) but the game is still in the opening phase of a
         * strong-opening game, so the position is settled the way theory
         * settles a deviation - material first, BEFORE any recorded perhaps
         * line is consulted:
         *   attack  - a mate in hand, or the best capture that wins material
         *             outright (net > 0): the standard refutation of a loose
         *             deviation;
         *   defense - the opponent stands to win material on its next move
         *             (every candidate leaves it a win): the standard answer
         *             is the best move that removes the threat, not a
         *             recorded line that may walk into it.
         * Without a tactic the guidance falls through to the prefix (2). */
        if (so_idx >= 0 && ctx.phase == 0) {
            int mate = -1;             /* the best mating candidate */
            for (int i = 0; i < n; i++)
                if (atom_enabled[A_MATE] && cs[i].ev.obs[A_MATE] &&
                        (mate < 0 || candidate_better(&cs[i], &cs[mate]))) mate = i;
            int atk = -1;              /* the best capture that wins material outright */
            for (int i = 0; i < n; i++)
                if (cs[i].ev.gain > 0 && cs[i].ev.net > 0)
                    if (atk < 0 || cs[i].ev.net > cs[atk].ev.net ||
                            (cs[i].ev.net == cs[atk].ev.net && candidate_better(&cs[i], &cs[atk]))) atk = i;
            if (mate >= 0 || atk >= 0) {
                Move am = mate >= 0 ? cs[mate].m : cs[atk].m;
                if (!wall_refused(pos_hash(p), am)) {
                    if (trace) { char b[8]; move_to_str(am, b);
                        tprintf("  path: strong-opening standard attack (%s): %s, %s\n", OPENINGS[so_idx].name, b,
                                mate >= 0 ? "a mate in hand is the ultimate refutation" : "the deviation offers material"); }
                    so_std_last = am; so_std_kind = 1;
                    return am;
                }
            } else {
                /* Under a real threat: the opponent wins material on its next
                 * move if we pass, so the book is not consulted - the
                 * standard answer is the best move that removes the threat
                 * outright (the best candidate with no material left behind). */
                if (so_opp_threat(p) > 0) {
                    /* among the moves the search accepts, one that leaves no
                     * material behind; else the search's best */
                    int score[256], top = so_search(p, cs, n, score), def = -1, any = -1;
                    for (int i = 0; i < n; i++) {
                        if (wall_refused(pos_hash(p), cs[i].m)) continue;
                        if (any < 0 || score[i] > score[any]) any = i;
                        if (cs[i].ev.threat == 0 && score[i] >= top - FA_MARGIN &&
                                (def < 0 || candidate_better(&cs[i], &cs[def]))) def = i;
                    }
                    if (def < 0) def = any;
                    if (def >= 0) {
                        Move dm = cs[def].m;
                        if (trace) { char b[8]; move_to_str(dm, b);
                            tprintf("  path: strong-opening standard defense (%s): %s, answers the threat the deviation made\n",
                                    OPENINGS[so_idx].name, b); }
                        so_std_last = dm; so_std_kind = 2;
                        return dm;
                    }
                }
            }
        }
    }
    /* Piece-economy opening guidance, applied from the start of the game:
     * follow the forest/perhaps prefix with the fewest moves per piece, won
     * side first, draws as the fallback.  Without a matching prefix (or with
     * --no-piece-economy / CHESSY_PERHAPS=none) the original piece-economy
     * behavior below applies unchanged. */
    if (guided() && pe_pfx_on) {
        int won = 0;
        const PePfx *line = NULL;
        pe_pfx_pick(p, gtrack);
        Move pm = pe_prefix_move(p, gtrack ? track_ply(gtrack) : 0, &won, &line);
        int mate = 0;                   /* a mate in hand still outranks the book line */
        for (int i = 0; i < n; i++)
            if (atom_enabled[A_MATE] && cs[i].ev.obs[A_MATE]) mate = 1;
        if (pm) {
            const char *reject = pe_prefix_gate(p, cs, n, best, pm, line, gtrack, 0);
            if (!reject && !mate) {
                if (trace) { char b[8]; move_to_str(pm, b);
                    tprintf("  path: %s prefix (forest/perhaps, %s side, minimal moves per piece): %s\n",
                           mode_name(), won ? "won" : "draw", b); }
                from_prefix = 1;
                return pm;
            }
            if (trace && reject)
                tprintf("  path: %s prefix (forest/perhaps) %s\n", mode_name(), reject);
        }
        /* --wall-kick: a move the kick list ranks below the threshold is refused,
         * and the next variant takes over instead of it. */
        Move sm = mate || !sub_enabled ? 0 : pe_subprefix_move(p, cs, n, best, gtrack, &won);
        if (sm && !wall_refused(pos_hash(p), sm)) {
            if (trace) { char b[8]; move_to_str(sm, b);
                tprintf("  path: %s sub-prefix (forest/perhaps, %s side): %s, same formation as in a line\n",
                       mode_name(), won ? "won" : "draw", b); }
            return sm;
        }
        Move fm = mate || !fusion_enabled ? 0
                : pe_fusion_move(p, cs, n, best, gtrack, root, gmv, gnm, &won);
        if (fm && !wall_refused(pos_hash(p), fm)) {
            if (trace) { char b[8]; move_to_str(fm, b);
                tprintf("  path: %s fusion (forest/perhaps, %s side): %s %s\n",
                       mode_name(), won ? "won" : "draw", b, fz_note); }
            return fm;
        }
        if (trace && pm)
            tprintf("  path: no usable sub-prefix or fusion: switching to the original %s behavior\n", mode_name());
    }
    if (cs[best].instinct_rank == R_PREFIX) {
        BookE *e = book_slot(pos_hash(p), 0);
        if (trace && e) {
            char b[8]; move_to_str(e->m, b);
            tprintf("  path: PREFIX instinct (book): %s, n=%u, mover score %.0f%%\n",
                   b, e->n, 50.0 * e->pts2 / (e->n ? e->n : 1));
        }
        if (mem_on) { mem_moves++; mem_active++; }
        book_hits++;
        return cs[best].m;
    }
    /* notes/voters.md: the metrics vote.  The forest guidance above (prefix,
     * sub-prefix, fusion) still comes first; the vote replaces the single
     * metric's decision, and the mirror rule weights the ballots. */
    if (voters_enabled) {
        voters_mirror_update(root, gmv, gnm, hist, co, p->side);
        Move vm = voters_elect(p, cs, n);
        if (vm && !wall_refused(pos_hash(p), vm)) return vm;
    }
    if (fa_enabled && !voters_enabled) {
        /* explicit metric flags or CHESSY_POLICY keep their say */
        int fallback = fa_search && cur_policy == P_BASE &&
                       !(piece_economy_enabled || gpp_enabled || mlm_enabled || qm_enabled);
        Move am = fa_move(p, cs, n, trace, fallback);
        if (am && !wall_refused(pos_hash(p), am)) {
            if (trace) { char b[8]; move_to_str(am, b);
                tprintf("  path: racy assault: %s (%s)\n", b, fa_note); }
            return am;
        }
    }
    /* strong opening, last resort: nothing above gave a move, so play normal
     * opening chess rather than a bare instinct, if the search accepts it */
    if (strong_opening_on && so_idx >= 0 && ctx.phase == 0) {
        int score[256], top = so_search(p, cs, n, score), std = -1;
        for (int i = 0; i < n; i++)
            if (so_develops(p, &cs[i]) && score[i] >= top - FA_MARGIN && !wall_refused(pos_hash(p), cs[i].m) &&
                    (std < 0 || candidate_better(&cs[i], &cs[std]))) std = i;
        if (std >= 0) {
            if (trace) { char b[8]; move_to_str(cs[std].m, b);
                tprintf("  path: strong-opening standard development (%s): %s\n", OPENINGS[so_idx].name, b); }
            so_std_last = cs[std].m; so_std_kind = 3;
            return cs[std].m;
        }
    }
    /* --wall-kick: the fallback candidate is refused when the kick list ranks
     * it below the threshold; the best-ranked alternative takes its place. */
    {
        uint64_t h = pos_hash(p);
        if (best >= 0 && wall_refused(h, cs[best].m)) {
            int alt = -1;
            for (int i = 0; i < n; i++)
                if (i != best && !wall_refused(h, cs[i].m) &&
                    (alt < 0 || kick_rank(h, cs[i].m) > kick_rank(h, cs[alt].m) ||
                     (kick_rank(h, cs[i].m) == kick_rank(h, cs[alt].m) && candidate_better(&cs[i], &cs[alt])))) alt = i;
            if (alt >= 0) {
                if (trace) { char a[8], b[8]; move_to_str(cs[best].m, a); move_to_str(cs[alt].m, b);
                    tprintf("  path: %s wall-kick: %s (rank %.3f) refused, %s (rank %.3f) takes its place\n",
                            mode_name(), a, kick_rank(h, cs[best].m), b, kick_rank(h, cs[alt].m)); }
                best = alt;
            }
        }
    }
    if (trace && cs[best].tier == 3) tprintf("  path: a STRONG move exists (mate or free material): the best of them is played\n");
    else if (trace) {
        const char *rank_name = "neutral";
        if (cs[best].instinct_rank == R_PKT) rank_name = "PKT";
        else if (cs[best].instinct_rank == R_AP) rank_name = "AP";
        else if (cs[best].instinct_rank == R_IC) rank_name = "IC";
        else if (cs[best].instinct_rank >= R_ATOM_BASE && cs[best].instinct_rank < R_PREFIX) {
            int atom = N_INPUT - 1 - (cs[best].instinct_rank - R_ATOM_BASE);
            if (atom >= 0 && atom < N_INPUT) rank_name = NAMES[atom];
        }
        else if (cs[best].instinct_rank == R_PREFIX) rank_name = "PREFIX";
        else if (cs[best].instinct_rank == R_EXACT_PREFIX) rank_name = "EXACT_PREFIX";
        tprintf("  path: %s instinct selected\n", rank_name);
    }
    if (cur_policy != P_BASE && !voters_enabled) {                                  /* STRONG is an opinion, not proof: search it too */
        int W0[256], n0 = 0, W[256], nw = 0;
        for (int i = 0; i < n; i++) if (cs[i].f[4] != 1) W0[n0++] = i;                  /* not NOGO */
        for (int i = 0; i < n0; i++) if (cs[W0[i]].tier >= 0) W[nw++] = W0[i];         /* and not soft-bad */
        if (!nw) { memcpy(W, W0, sizeof(int) * (size_t)n0); nw = n0; }
        if (!nw) { for (int i = 0; i < n; i++) W[nw++] = i; }
        if (cs[best].tier == 3) {                                    /* CoEn's 1-ply gain-threat model calls poison "free":
                                                                        widen the search to the full legal set and let
                                                                        the node-budgeted search get a vote (main report fix list, item 7: STRONG gate) */
            nw = 0;
            for (int i = 0; i < n; i++) W[nw++] = i;
        }
        int pol = cur_policy, brute = (pol == P_BF || pol == P_RNGBF || pol == P_VIOLENT) && (nw <= small_set || cs[best].tier == 3);
        if (trace) tprintf("  workable set: %d legal moves, %d not NOGO, %d after dropping soft-bad ones; policy %s, small = %d -> %s\n", n, n0, nw, POLNAME[pol], small_set, brute ? "brute force over the workable moves" : "tier ranking");
        if (brute) {
            Move cand[256] = {0};                                                              /* CoEn order: best key first */
            for (int i = 0; i < nw; i++) cand[i] = cs[W[i]].m;
            for (int i = 1; i < nw; i++) for (int j = i; j > 0; j--) {                  /* insertion sort by key */
                int a = 0, b = 0;
                for (int k = 0; k < n; k++) {
                    if (cs[k].m == cand[j]) a = k;
                    if (cs[k].m == cand[j - 1]) b = k;
                }
                if (candidate_better(&cs[a], &cs[b])) { Move t = cand[j]; cand[j] = cand[j - 1]; cand[j - 1] = t; } else break;
            }
            return brute_force(p, cand, nw);
        }
        if (mlm_enabled) return cs[mlm_pick(p, cs, n)].m;
        if (pol == P_RNG || pol == P_RNGBF) {
            int pi = W[rnd() % (unsigned)nw];
            if (trace) { char b[8]; move_to_str(cs[pi].m, b);
                tprintf("  path: policy %s random pick from %d workable moves: %s\n", POLNAME[pol], nw, b); }
            return cs[pi].m;
        }
        if (pol == P_VIOLENT || pol == P_KILL) {                                         /* kill rate: capture, check, narrow */
            Pos q = *p; q.side ^= 1; q.ep = -1; Move tl[256]; int nullmob = gen_legal(&q, tl);
            int bi = W[0], bk = -1000000;
            for (int i = 0; i < nw; i++) {
                Cand *c = &cs[W[i]];
                int kill = c->ev.gain * 2 + (c->ev.obs[A_CHECK] ? 200 : 0) + (nullmob - c->ev.oppmoves) * 8 - c->ev.threat + (int)(rnd() % 7);
                if (kill > bk) { bk = kill; bi = W[i]; }
            }
            if (trace) { char b[8]; move_to_str(cs[bi].m, b);
                tprintf("  path: policy %s kill score %d: %s chosen among %d workable moves\n", POLNAME[pol], bk, b, nw); }
            return cs[bi].m;
        }

    }
    if (mlm_enabled && !voters_enabled) return cs[mlm_pick(p, cs, n)].m;
    if (mem_on) {
        int act = 0;
        for (int i = 0; i < n; i++) if (cs[i].ev.obs[A_MEMGOOD] || cs[i].ev.obs[A_MEMBAD]) act = 1;
        mem_moves++; mem_active += act;
    }
    if (explore) {
        int pool[256], k = 0;
        for (int i = 0; i < n; i++)
            if (cs[i].instinct_rank == cs[best].instinct_rank && cs[i].key >= cs[best].key - 2) pool[k++] = i;
        best = pool[rnd() % k];
        if (trace) {
            char b[8], plist[512] = ""; size_t u = 0; move_to_str(cs[best].m, b);
            for (int i = 0; i < k && u < sizeof(plist) - 10; i++) {
                char pm[8]; move_to_str(cs[pool[i]].m, pm);
                u += (size_t)snprintf(plist + u, sizeof(plist) - u, "%s%s", i ? " " : "", pm);
            }
            tprintf("  path: explore: random pick from %d near-top candidates [%s]: %s\n", k, plist, b);
        }
    }
    coen_pick_kind = 1;
    return cs[best].m;
}

static int allows_mate_in_one(const Pos *p, Move m) {
    Pos q = make_move(p, m);
    Move reply[256]; int n = gen_legal(&q, reply);
    for (int i = 0; i < n; i++) {
        Pos r = make_move(&q, reply[i]);
        Move out[256];
        if (in_check(&r, r.side) && !gen_legal(&r, out)) return 1;
    }
    return 0;
}

static Move choose(const Pos *p, const uint64_t *hist, int nh, Co *co, const PieceTrack *gtrack,
                   const Pos *root, const Move *gmv, int gnm);

/* Last guard, whichever stage picked the move: never walk into mate in one when
 * another move avoids it.  The replacement is the best-ranked safe move. */
static Move choose_inner(const Pos *p, const uint64_t *hist, int nh, Co *co, const PieceTrack *gtrack,
                         const Pos *root, const Move *gmv, int gnm) {
    from_prefix = 0;
    so_std_last = 0; so_std_kind = 0;
    Move m = choose_move(p, hist, nh, co, gtrack, root, gmv, gnm);
    uint64_t h = pos_hash(p);
    int banned = m && !from_prefix && kick_rank(h, m) < KICK_NONE;
    if (!m || (!banned && !allows_mate_in_one(p, m))) return m;
    Cand cs[256]; Ctx ctx;
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx), best = -1;
    for (int i = 0; i < n; i++)
        if (!allows_mate_in_one(p, cs[i].m) && (best < 0 || kick_rank(h, cs[i].m) > kick_rank(h, cs[best].m) ||
                (kick_rank(h, cs[i].m) == kick_rank(h, cs[best].m) && candidate_better(&cs[i], &cs[best])))) best = i;
    if (best < 0 || cs[best].m == m) {
        coen_pick_kind = 0;
        if (trace) { char a[8]; move_to_str(m, a);
            tprintf("  path: %s guard: keeps %s (kick_rank=%.3f; %s)\n", banned ? "kick-list" : "mate-in-one", a,
                    kick_rank(h, m), best < 0 ? "no move avoids mate in one" : "it is still the best-ranked safe move"); }
        return m;
    }
    if (trace) { char a[8], b[8]; move_to_str(m, a); move_to_str(cs[best].m, b);
        tprintf("  path: %s guard: %s replaces %s\n", banned ? "kick-list" : "mate-in-one", b, a); }
    coen_pick_kind = 2;
    return cs[best].m;
}

/* Emit a compact, UCI-safe diagnostic for the move Chessy actually chose.
 * gain is immediate captured/promotion material; loss is the best material
 * the opponent can win on its next move (the existing one-ply threat metric). */
static void report_chosen_move(const Pos *p, const uint64_t *hist, int nh, Co *co,
                               Move chosen, const PieceTrack *gtrack) {
    if (!chosen) return;
    Cand cs[256]; Ctx ctx;
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    for (int i = 0; i < n; i++) if (cs[i].m == chosen) {
        char atoms[1024] = "";
        size_t used = 0;
        char masked[512] = "";
        size_t masked_used = 0;
        for (int a = 0; a < N_INPUT; a++) if (cs[i].ev.obs[a]) {
            char *dst = atom_enabled[a] ? atoms : masked;
            size_t *dst_used = atom_enabled[a] ? &used : &masked_used;
            size_t cap = atom_enabled[a] ? sizeof atoms : sizeof masked;
            int wrote = snprintf(dst + *dst_used, cap - *dst_used, "%s%s",
                                 *dst_used ? "," : "", NAMES[a]);
            if (wrote < 0 || (size_t)wrote >= cap - *dst_used) continue;
            *dst_used += (size_t)wrote;
        }
        if (!used) snprintf(atoms, sizeof atoms, "none");
        if (!masked_used) snprintf(masked, sizeof masked, "none");
        printf("info string Chessy atoms=%s masked=%s gain=%d loss=%d net=%d", atoms, masked,
               cs[i].ev.gain, cs[i].ev.threat, cs[i].ev.net);
        if (mlm_enabled) {
            Pos q = make_move(p, chosen);
            printf(" own_next_moves=%d", mlm_mobility(&q, p->side));
        }
        int bi = 0;                                /* what the original behavior would play */
        for (int k = 1; k < n; k++) if (candidate_better(&cs[k], &cs[bi])) bi = k;
        if (so_idx >= 0 && strong_opening_move(p) == chosen && !so_gate(p, cs, n, chosen))
            printf(" strong-opening=%s", OPENINGS[so_idx].name);
        if (so_std_last == chosen && so_std_kind)
            printf(" strong-opening-std=%s", so_std_kind == 1 ? "attack" : so_std_kind == 2 ? "defense" : "development");
        if (guided() && pe_pfx_on) {
            int won = 0;
            const PePfx *line = NULL;
            Move pm = pe_prefix_move(p, gtrack ? track_ply(gtrack) : 0, &won, &line);
            if (pm == chosen && !pe_prefix_gate(p, cs, n, bi, pm, line, gtrack, 0))
                printf(" %s=prefix(perhaps-%s, minimal moves per piece)",
                       mode_name(), won ? "won" : "draw");
            else if (sub_enabled && pe_subprefix_move(p, cs, n, bi, gtrack, &won) == chosen)
                printf(" %s=sub-prefix(perhaps-%s)", mode_name(), won ? "won" : "draw");
            else if (fusion_enabled && fz_last == chosen)
                printf(" %s=fusion(perhaps-%s, %s)", mode_name(), fz_last_won ? "won" : "draw", fz_note);
        }
        if (fa_enabled && !voters_enabled && fa_last == chosen) printf(" fa=%s", fa_note);
        if (voters_enabled && voters_last == chosen) printf(" voters=%s", voters_note);
        if (pawn1_enabled && pawn1_last == chosen) printf(" pawn-1st=\"%s\"", pawn1_note);
        if (cs[i].ev.fatal_loss) printf(" fatal_loss=%d", cs[i].ev.fatal_loss);
        if (cs[i].ev.h2_mate) printf(" mate_threat=%d", cs[i].ev.h2_ply);
        printf("\n");
        return;
    }
}

static void print_derivation_to(FILE *out, Co *co, const Cand *c) {
    for (int a = 0; a < N_INPUT; a++) co->obs[a] = c->ev.obs[a];
    fprintf(out, "  rules that fired for it (antecedent -> derived output):\n");
    int any = 0;
    for (int i = 0; i < co->nrules; i++) {
        CoRule *r = &co->rules[i];
        if (!co->module_on[r->module]) continue;
        char cond[200] = ""; int ok = 1, cons = -1;
        for (int k = 0; k < r->n && ok; k++) {
            CoLit *l = &r->l[k];
            if (l->atom >= N_INPUT) { if (!l->neg) cons = l->atom; else ok = 0; continue; }
            int val = l->e ? (c->ev.obs[l->atom] == 0) : (c->ev.obs[l->atom] == 1);
            int eff_neg = l->neg ^ co->mask[l->atom].flip;
            if (eff_neg ? !val : val) { ok = 0; break; }               /* literal true: nothing is derived */
            char part[64]; const char *nm = NAMES[l->atom];
            if (l->e) snprintf(part, sizeof part, eff_neg ? "silent(%s)" : "%s triggered", nm);
            else      snprintf(part, sizeof part, eff_neg ? "%s" : "not %s", nm);
            if (co->mask[l->atom].flip) strncat(part, "[flipped]", sizeof part - strlen(part) - 1);
            if (*cond) strncat(cond, " and ", sizeof cond - strlen(cond) - 1);
            strncat(cond, part, sizeof cond - strlen(cond) - 1);
        }
        if (ok && cons >= 0) { fprintf(out, "    [%s] %s -> %s\n", MODNAMES[r->module], cond, NAMES[cons]); any = 1; }
    }
    if (!any) fprintf(out, "    (none: neutral move)\n");
}
static void print_derivation(Co *co, const Cand *c) { print_derivation_to(stdout, co, c); }

static void why(const Pos *p, const uint64_t *hist, int nh, Co *co, const PieceTrack *gtrack) {
    Cand cs[256]; Ctx ctx; char fen[100], ms[8];
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    pos_to_fen(p, fen);
    const char *ph[] = {"opening", "middlegame", "endgame"}, *bl[] = {"behind", "even", "ahead"};
    printf("position: %s\n", fen);
    printf("1. context (LCM): %s, material %s; modules on:", ph[ctx.phase], bl[ctx.bal + 1]);
    for (int i = 0; i < N_MOD; i++) if (co->module_on[i]) printf(" %s", MODNAMES[i]);
    printf("%s\n", ctx.bal < 0 ? "; TRADE polarity flipped" : "");
    printf("2. decision path (policy %s, brute force budget %ld nodes, depth <= %d):\n", POLNAME[cur_policy], node_limit, max_depth);
    trace = 1;
    Move m = choose(p, hist, nh, co, gtrack, NULL, NULL, 0);
    trace = 0;
    if (!m) { printf("   no legal move\n"); return; }
    move_to_str(m, ms);
    printf("3. engine plays: %s\n", ms);
    int ci = 0; for (int i = 0; i < n; i++) if (cs[i].m == m) ci = i;
    Cand *c = &cs[ci];
    printf("4. why it looks like this to CoEn:\n");
    printf("  active atoms:"); for (int a = 0; a < N_INPUT; a++) if (atom_enabled[a] && c->ev.obs[a]) printf(" %s", NAMES[a]);
    printf("\n  masked observations:"); for (int a = 0; a < N_INPUT; a++) if (!atom_enabled[a] && c->ev.obs[a]) printf(" %s", NAMES[a]);
    printf("\n  material: gain %d, loss %d (opponent's best immediate material threat), net %+d; Poc %.2f = %d free moves for us / %d for the opponent; AP %lld; IC area change %+d; support %d\n",
           c->ev.gain, c->ev.threat, c->ev.net, c->ev.poc / 1000.0, c->ev.ourmob, c->ev.oppmoves, c->ev.ap, c->ev.ic_delta, c->support);
    if (fatal_cur > 0) {
        printf("  fatal_move_checker: opponent has %d offensive replies (captures/checks), %d fatal", c->ev.offense, c->ev.nfatal);
        if (c->ev.nfatal) printf(" (worst: %s, loses %d)", FATALKIND[c->ev.fatal_kind], c->ev.fatal_loss);
        printf("\n");
    }
    if (threat_cur > 0) {
        if (c->ev.h2_mate)
            printf("  mate_threat_checker: the four highest-ranked enemy heavy pieces force mate in %d ply/plies (depth %d restricted search, %ld nodes)\n", c->ev.h2_ply, THREAT_DEPTH, atomic_load(&h2_nodes));
        else
            printf("  mate_threat_checker: no forced mate by the four highest-ranked enemy heavies within %d plies (%ld nodes)\n", THREAT_DEPTH, atomic_load(&h2_nodes));
    }
    printf("  forced outputs:"); for (int k = 0; k < 5; k++) if (c->f[k] == 1) printf(" %s", NAMES[O_STRONG + k]); printf("  -> tier %d\n", c->tier);
    print_derivation(co, c);
    qsort(cs, n, sizeof *cs, cmp_desc);
    printf("5. ranking (EXACT_PREFIX, tactical safeguards, prefix instinct, instincts, then CoEn key):\n");
    printf("   %-6s %4s %6s %8s %5s %8s %7s %4s %3s\n", "move", "tier", "net", "AP", "poc", "support", "pos", "NOGO", "IC");
    for (int i = 0; i < n && i < 8; i++) {
        move_to_str(cs[i].m, ms);
        printf("   %-6s %4d %6d %8lld %5.2f %8d %7d %4s %3d%s\n", ms, cs[i].tier, cs[i].ev.net, cs[i].ev.ap, cs[i].ev.poc / 1000.0, cs[i].support, cs[i].ev.pst,
               cs[i].f[4] == 1 ? "yes" : "no", cs[i].ev.ic_delta, cs[i].m == m ? "   <- played" : "");
    }
    if (n > 8) printf("   ... %d more moves\n", n - 8);
}

static void explain(const Pos *p, const uint64_t *hist, int nh, Co *co) {
    Cand cs[256]; Ctx ctx; char fen[100], ms[8];
    int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
    pos_to_fen(p, fen);
    const char *ph[] = {"opening", "middlegame", "endgame"}, *bl[] = {"behind", "even", "ahead"};
    printf("%s\ncontext: %s, %s  (modules on:", fen, ph[ctx.phase], bl[ctx.bal + 1]);
    const char *mn[] = {"CORE", "DRAW_AVOID", "DRAW_SEEK", "OPENING", "MIDDLE", "ENDGAME", "TRADES", "COHESION", "MEMORY", "STATS", "AP", "PKT", "POC", "GUARD", "THREAT"};
    for (int i = 0; i < N_MOD; i++) if (co->module_on[i]) printf(" %s", mn[i]);
    printf(")%s\n", ctx.bal < 0 ? "  [TRADE flipped]" : "");
    { BookE *be = book_slot(pos_hash(p), 0);
      if (be && be->stable) { char b[8]; move_to_str(be->m, b); printf("book: %s  (n=%u, mover score %.0f%%)\n", b, be->n, 50.0 * be->pts2 / (be->n ? be->n : 1)); } }
    qsort(cs, n, sizeof *cs, cmp_desc);
    for (int i = 0; i < n; i++) {
        move_to_str(cs[i].m, ms);
        printf("%-6s tier %2d  gain %4d loss %4d ALcost %4d  AP %8lld  IC %+3d  poc %.2f  mem %d/%d%%  forced:", ms, cs[i].tier, cs[i].ev.gain, cs[i].ev.threat, cs[i].ev.al_loss, cs[i].ev.ap, cs[i].ev.ic_delta, cs[i].ev.poc / 1000.0, cs[i].ev.memn, cs[i].ev.mempct);
        for (int k = 0; k < 5; k++) if (cs[i].f[k] == 1) printf(" %s", NAMES[O_STRONG + k]);
        printf("  atoms:");
        for (int a = 0; a < N_INPUT; a++) if (atom_enabled[a] && cs[i].ev.obs[a]) printf(" %s", NAMES[a]);
        printf("  masked:");
        for (int a = 0; a < N_INPUT; a++) if (!atom_enabled[a] && cs[i].ev.obs[a]) printf(" %s", NAMES[a]);
        printf("\n");
    }
}

/* ---------- game / memory / UCI ---------- */
typedef struct { Pos pos; Pos root; uint64_t hist[4096]; int nh; Move mv[1024]; int nm; int startpos; int branch;
                 PieceTrack track; } Game;   /* track: moves per piece of the game so far (prefix gate 4);
                                                 root: the game's starting position (voters mirror rule) */

static void game_set(Game *g, const char *fen) {
    pos_from_fen(&g->pos, fen);
    g->root = g->pos;
    g->nh = 0; g->nm = 0;
    g->startpos = !strcmp(fen, START_FEN); g->branch = -1;
    piece_track_init(&g->pos, &g->track);
    g->hist[g->nh++] = pos_hash(&g->pos);
}
static int game_move(Game *g, const char *s) {
    Move m = str_to_move(&g->pos, s); if (!m) return 0;
    piece_track_move(&g->pos, m, &g->track);
    g->pos = make_move(&g->pos, m);
    if (g->nh < 4095) g->hist[g->nh++] = pos_hash(&g->pos);
    if (g->nm < 1024) g->mv[g->nm++] = m;
    return 1;
}
/* result in white points x2 (2 win, 1 draw, 0 loss); -1 undecided */
static int game_result(const Game *g) {
    Move l[256]; int n = gen_legal(&g->pos, l);
    if (!n) return in_check(&g->pos, g->pos.side) ? (g->pos.side == WHITE ? 0 : 2) : 1;
    if (g->pos.half >= 100) return 1;
    return -1;
}
/* ---------- decision log (-log DIR): one maximally detailed file per decision ---------- */
static unsigned long decision_log_seq;
static int decision_log_busy;

static void sq_name_log(int sq, char *b) {
    b[0] = (char)('a' + (sq & 7)); b[1] = (char)('1' + (sq >> 3)); b[2] = 0;
}
static const char *sq_str_log(int sq, char *b) {
    if (sq < 0 || sq > 63) { strcpy(b, "-"); return b; }
    sq_name_log(sq, b); return b;
}
static void sq_list_log(const Pos *p, char *buf, size_t cap) {
    static const char piece_ch[7] = {0, 'p', 'n', 'b', 'r', 'q', 'k'};
    size_t used = 0;
    for (int sq = 0; sq < 64 && used + 8 < cap; sq++) {
        int pc = p->sq[sq];
        if (!pc) continue;
        char sqb[4]; sq_name_log(sq, sqb);
        int n = snprintf(buf + used, cap - used, " %c%c(%s)", PCOL(pc) == WHITE ? 'w' : 'b', (char)(piece_ch[PTYPE(pc)] - 'a' + 'A'), sqb);
        if (n > 0) used += (size_t)n;
    }
}
static void board_log(FILE *f, const Pos *p) {
    static const char glyph[7] = {'.', 'P', 'N', 'B', 'R', 'Q', 'K'};
    for (int r = 7; r >= 0; r--) {
        fprintf(f, "  %d  ", r + 1);
        for (int c = 0; c < 8; c++) {
            int pc = p->sq[r * 8 + c];
            char ch = glyph[PTYPE(pc)];
            if (PCOL(pc) == BLACK) ch = (char)(ch - 'A' + 'a');
            fprintf(f, "%c ", ch);
        }
        fprintf(f, " %d\n", r + 1);
    }
    fprintf(f, "     a b c d e f g h\n");
}
static const char *rank_name_log(int r, char *buf, size_t cap) {
    if (r == R_PKT) return "PKT";
    if (r == R_AP) return "AP";
    if (r == R_NEUTRAL) return "neutral";
    if (r == R_IC) return "IC";
    if (r == R_PREFIX) return "PREFIX";
    if (r == R_EXACT_PREFIX) return "EXACT_PREFIX";
    if (r >= R_ATOM_BASE && r < R_ATOM_BASE + N_INPUT) {
        int atom = N_INPUT - 1 - (r - R_ATOM_BASE);
        if (atom >= 0 && atom < N_INPUT) return NAMES[atom];
    }
    snprintf(buf, cap, "rank(%d)", r);
    return buf;
}
static const char *co_forced_str(int v) {
    return v == 1 ? "forced-true(1)" : v == 0 ? "false(0)" : v == 2 ? "open(2)" : "contradiction(-1)";
}
static const char *env_or_unset(const char *name) { const char *v = getenv(name); return v ? v : "(unset)"; }

static int count_hash_in_hist(const uint64_t *hist, int nh, uint64_t h) {
    int k = 0;
    for (int i = 0; i < nh; i++) if (hist[i] == h) k++;
    return k;
}

static void print_eval_detail(FILE *f, Co *co, const Pos *p, uint64_t h, const Cand *c, Move chosen) {
    char ms[8], rbuf[32], sqf[4], sqt[4];
    move_to_str(c->m, ms);
    const Eval *e = &c->ev;
    int fk = e->fatal_kind >= 0 && e->fatal_kind < 4 ? e->fatal_kind : 0;
    fprintf(f, "    move=%s  code=%u (from=%s to=%s promo=%d)  chosen=%s\n",
            ms, (unsigned)c->m, sq_str_log(MFROM(c->m), sqf), sq_str_log(MTO(c->m), sqt), MPROMO(c->m),
            c->m == chosen ? "YES" : "no");
    fprintf(f, "    tier=%d  instinct_rank=%s(%d)  key=%lld  support=%d\n",
            c->tier, rank_name_log(c->instinct_rank, rbuf, sizeof rbuf), c->instinct_rank, (long long)c->key, c->support);
    fprintf(f, "    CoEn forced outputs (DPLL): STRONG=%s GOOD=%s BAD=%s FORBID=%s NOGO=%s\n",
            co_forced_str(c->f[0]), co_forced_str(c->f[1]), co_forced_str(c->f[2]), co_forced_str(c->f[3]), co_forced_str(c->f[4]));
    fprintf(f, "    material (centipawns): gain=%d  threat(loss on reply)=%d  net=%d  al_loss=%d  al_heavy_ply=%d\n",
            e->gain, e->threat, e->net, e->al_loss, e->al_heavy_ply);
    fprintf(f, "    mobility / tempo / position: ourmob=%d  oppmoves=%d  poc(x1000)=%d  ic_delta=%+d  pst=%d  clr_delta=%d\n",
            e->ourmob, e->oppmoves, e->poc, e->ic_delta, e->pst, e->clr_delta);
    fprintf(f, "    Assault Potential: ap=%lld\n", (long long)e->ap);
    fprintf(f, "    memory: memn=%d  mempct=%d\n", e->memn, e->mempct);
    fprintf(f, "    fatal_move_checker: offense=%d  nfatal=%d  fatal_loss=%d  fatal_kind=%s(%d)\n",
            e->offense, e->nfatal, e->fatal_loss, FATALKIND[fk], e->fatal_kind);
    fprintf(f, "    mate_threat_checker: h2_mate=%d  h2_ply=%d\n", e->h2_mate, e->h2_ply);
    fprintf(f, "    mutual support: ms_after=%d  ms_delta=%d  ms_broken=%d  ms_fresh=%d\n",
            e->ms_after, e->ms_delta, e->ms_broken, e->ms_fresh);
    double kr = kick_rank(h, c->m);
    fprintf(f, "    kick_rank=%.3f (KICK_NONE=%.0f, kicked(<min %.3f)=%s)  allows_mate_in_one=%s\n",
            kr, (double)KICK_NONE, kick_min, kicked(h, c->m) ? "yes" : "no", allows_mate_in_one(p, c->m) ? "yes" : "no");
    fprintf(f, "    active atoms (enabled, obs!=0):");
    int any = 0;
    for (int a = 0; a < N_INPUT; a++) if (atom_enabled[a] && e->obs[a]) { fprintf(f, " %s", NAMES[a]); any = 1; }
    if (!any) fprintf(f, " (none)");
    fprintf(f, "\n    masked atoms (disabled, obs!=0):");
    any = 0;
    for (int a = 0; a < N_INPUT; a++) if (!atom_enabled[a] && e->obs[a]) { fprintf(f, " %s", NAMES[a]); any = 1; }
    if (!any) fprintf(f, " (none)");
    fprintf(f, "\n    raw observations (all N_INPUT=%d, only non-zero listed):\n     ", N_INPUT);
    any = 0;
    for (int a = 0; a < N_INPUT; a++) if (e->obs[a]) {
        fprintf(f, " %s=%d", NAMES[a], e->obs[a]); any = 1;
    }
    if (!any) fprintf(f, " (all 0 / silent)");
    fprintf(f, "\n");
    print_derivation_to(f, co, c);
}

static void log_safe_id(char *out, size_t cap) {
    int k = 0;
    const char *gid = getenv("CHESSY_GAME_ID");
    if (gid && cap >= 2) {
        for (const unsigned char *q = (const unsigned char *)gid; *q && k < 64; q++)
            if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_' || *q == '-')
                out[k++] = (char)*q;
        if (k && (size_t)k + 1 < cap) out[k++] = '-';
    }
    out[k] = 0;
}

/* ---------- compact game log (-compact-log DIR): one file per game, only what decided each move ---------- */
static FILE *compact_fp;
static Pos compact_last_pos;
static int compact_last_gnm, compact_atexit_done;
static unsigned long compact_game_seq;
static char compact_active[1024];

static void compact_log_end(const Game *g) {
    if (!compact_fp) return;
    const Pos *pos = g ? &g->pos : &compact_last_pos;
    Move lg[256]; int n = gen_legal(pos, lg), res = -1;
    const char *reason = "game not finished at log close";
    if (!n) { res = in_check(pos, pos->side) ? (pos->side == WHITE ? 0 : 2) : 1; reason = in_check(pos, pos->side) ? "checkmate" : "stalemate"; }
    else if (pos->half >= 100) { res = 1; reason = "50-move rule"; }
    fprintf(compact_fp, "\nend: result=%s (%s)\n", res_str(res), reason);
    if (g && g->nm > 0) {
        fprintf(compact_fp, "moves (%d plies):", g->nm);
        for (int i = 0; i < g->nm; i++) { char b[8]; move_to_str(g->mv[i], b); fprintf(compact_fp, " %s", b); }
        fprintf(compact_fp, "\n");
    }
    fclose(compact_fp);
    compact_fp = NULL;
}
static void compact_log_atexit(void) { compact_log_end(NULL); }

static void compact_active_line(char *buf, size_t cap) {
    size_t u = 0; buf[0] = 0; const char *s = "";
#define APP(...) do { if (u < cap) { int w_ = snprintf(buf + u, cap - u, __VA_ARGS__); if (w_ > 0) u += (size_t)w_; } } while (0)
    APP("policy=%s depth=%d nodes=%ld", POLNAME[cur_policy], max_depth, node_limit);
    if (threads > 1) APP(" threads=%d", threads);
    if (cur_policy != P_BASE) APP(" small=%d", small_set);
    if (piece_economy_enabled) APP(" pe(cost=%d)", pe_repeat_cost);
    if (gpp_enabled) APP(" gpp");
    if (mlm_enabled) APP(" mlm");
    if (qm_enabled) APP(" qm");
    if (!fa_enabled) APP(" no-fa");
    else if (fa_search || fa_paths || fa_squeeze) {
        APP(" fa(");
        if (fa_search) { APP("%ssearch", s); s = ","; }
        if (fa_paths) { APP("%spaths=%d", s, fa_paths); s = ","; }
        if (fa_squeeze) { APP("%ssqueeze", s); s = ","; }
        APP(")");
    }
    if (voters_enabled) APP(mirror_rule ? " voters+mirror" : " voters");
    if (!sub_enabled) APP(" no-sub");
    if (!fusion_enabled) APP(" no-fusion");
    if (!book_on) APP(" no-book");
    APP(mem_on ? " mem" : " no-mem");
    if (explore) APP(" explore");
    if (pe_pfx_on) APP(" pe-pfx=%d", pe_pfx_count);
    if (prefix_len != 100) APP(" prefix-len=%d", prefix_len);
    if (strong_opening_on) APP(" strong-opening=%s", strong_opening_named >= 0 ? OPENINGS[strong_opening_named].name : "(random)");
    if (!forest_enabled) APP(" forest=off");
    if (kick_count > 0) APP(" kicks=%d", kick_count);
    if (ap_cur) APP(" ap=%d", ap_cur);
    if (poc_cur) APP(" poc=%d", poc_cur);
    if (fatal_cur) APP(" fatal=%d", fatal_cur);
    if (ms_cur) APP(" ms=%d", ms_cur);
    if (threat_cur) APP(" threat=%d", threat_cur);
    if (narrow_w_g) APP(" narrow=%d", narrow_w_g);
    s = "";
    for (int a = 0; a < N_INPUT; a++) if (!atom_enabled[a]) {
        APP("%s%s", s[0] ? s : " atom-off=", NAMES[a]); s = ",";
    }
    if (opponent_prefix_ply >= 0 && opponent_prefix_count > 0) APP(" opp-prefix=%d", opponent_prefix_count);
#undef APP
}

/* First differing check in candidate_better between x (chosen) and y (runner-up): the exact reason x beat y. */
static void cand_decisive_diff(const Cand *x, const Cand *y, char *out, size_t cap) {
    char r1[32], r2[32];
    if ((x->instinct_rank == R_EXACT_PREFIX) != (y->instinct_rank == R_EXACT_PREFIX))
        snprintf(out, cap, "EXACT_PREFIX rank");
    else if ((atom_enabled[A_MATE] && x->ev.obs[A_MATE]) != (atom_enabled[A_MATE] && y->ev.obs[A_MATE]))
        snprintf(out, cap, "mate-in-hand MATE atom (%d vs %d)", !!x->ev.obs[A_MATE], !!y->ev.obs[A_MATE]);
    else if ((x->f[0] == 1) != (y->f[0] == 1))
        snprintf(out, cap, "STRONG forced (%d vs %d)", x->f[0] == 1, y->f[0] == 1);
    else if ((x->f[4] != 1) != (y->f[4] != 1))
        snprintf(out, cap, "not NOGO (nogo=%d vs %d)", x->f[4] == 1, y->f[4] == 1);
    else if ((x->tier >= 0) != (y->tier >= 0))
        snprintf(out, cap, "tier >= 0 (tier %d vs %d)", x->tier, y->tier);
    else if (x->tier < 0 && x->ev.net != y->ev.net)
        snprintf(out, cap, "smaller material loss net=%d vs %d", x->ev.net, y->ev.net);
    else if ((x->instinct_rank == R_PREFIX) != (y->instinct_rank == R_PREFIX))
        snprintf(out, cap, "book PREFIX rank");
    else if (x->instinct_rank != y->instinct_rank)
        snprintf(out, cap, "instinct rank %s vs %s", rank_name_log(x->instinct_rank, r1, sizeof r1),
                 rank_name_log(y->instinct_rank, r2, sizeof r2));
    else if (x->instinct_rank == R_IC && x->ev.ic_delta != y->ev.ic_delta)
        snprintf(out, cap, "IC reduction ic_delta=%d vs %d", x->ev.ic_delta, y->ev.ic_delta);
    else if (x->key != y->key)
        snprintf(out, cap, "CoEn key=%lld vs %lld", (long long)x->key, (long long)y->key);
    else
        snprintf(out, cap, "exact tie on ranking fields (chosen first in candidate order)");
}

static FILE *compact_open_game(const Pos *p, const Pos *root, const char *tstamp, const char *tstamp_compact) {
    if (compact_fp) return compact_fp;
    if (!ensure_dir(compact_log_dir)) {
        fprintf(stderr, "chessy: -compact-log cannot access directory '%s'; decision not logged\n", compact_log_dir);
        return NULL;
    }
    unsigned long gseq = ++compact_game_seq;
    char safe_id[80], final_path[4096];
    log_safe_id(safe_id, sizeof safe_id);
    snprintf(final_path, sizeof final_path, "%s/%s%s-%ld-g%04lu.log",
             compact_log_dir, safe_id, tstamp_compact, (long)getpid(), gseq);
    FILE *f = fopen(final_path, "w");
    if (!f) {
        fprintf(stderr, "chessy: -compact-log cannot write '%s'; decision not logged\n", final_path);
        return NULL;
    }
    compact_fp = f;
    compact_last_pos = root ? *root : *p;
    if (!compact_atexit_done) { atexit(compact_log_atexit); compact_atexit_done = 1; }
    fprintf(f, "Chessy.CoEn compact game log\nstarted: %s  pid=%ld  game_seq=%lu\n", tstamp, (long)getpid(), gseq);
    const char *gid = getenv("CHESSY_GAME_ID");
    if (gid && *gid) fprintf(f, "game id: %s\n", gid);
    char rfen[100]; pos_to_fen(root ? root : p, rfen);
    fprintf(f, "%s: %s\n", root ? "start FEN" : "position FEN", rfen);
    if (getenv("CHESSY_SEED")) fprintf(f, "CHESSY_SEED: %s\n", getenv("CHESSY_SEED"));
    compact_active[0] = 0;
    return f;
}

static Move choose(const Pos *p, const uint64_t *hist, int nh, Co *co, const PieceTrack *gtrack,
                   const Pos *root, const Move *gmv, int gnm) {
    if ((!log_dir[0] && !compact_log_dir[0]) || decision_log_busy)
        return choose_inner(p, hist, nh, co, gtrack, root, gmv, gnm);
    unsigned long seq = ++decision_log_seq;
    char tmp_path[4096] = "", final_path[4096];
    FILE *f = NULL;
    if (log_dir[0]) {
        if (!ensure_dir(log_dir)) fprintf(stderr, "chessy: -log cannot access directory '%s'; detailed decision not logged\n", log_dir);
        else {
            snprintf(tmp_path, sizeof tmp_path, "%s/.decision-%ld-%lu.tmp", log_dir, (long)getpid(), seq);
            f = fopen(tmp_path, "w");
            if (!f) fprintf(stderr, "chessy: -log cannot write '%s'; detailed decision not logged\n", tmp_path);
        }
        if (!f && !compact_log_dir[0]) return choose_inner(p, hist, nh, co, gtrack, root, gmv, gnm);
    }
    decision_log_busy = 1;

    char fen[100], root_fen[100], epb[4], castb[8];
    pos_to_fen(p, fen);
    if (root) pos_to_fen(root, root_fen); else snprintf(root_fen, sizeof root_fen, "%s", START_FEN);
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char tstamp[32], tstamp_compact[24];
    strftime(tstamp, sizeof tstamp, "%Y-%m-%d %H:%M:%S %z", &tmv);
    strftime(tstamp_compact, sizeof tstamp_compact, "%Y%m%d-%H%M%S", &tmv);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    long long nodes_before = atomic_load(&nodes), bf_calls_before = bf_calls, bf_nodes_before = bf_nodes;
    Move legal[256];
    int nlegal = gen_legal(p, legal);
    uint64_t h = pos_hash(p);

    if (f) {
        castb[0] = 0;
        if (p->castle & 1) strcat(castb, "K");
        if (p->castle & 2) strcat(castb, "Q");
        if (p->castle & 4) strcat(castb, "k");
        if (p->castle & 8) strcat(castb, "q");
        if (!castb[0]) strcpy(castb, "-");
        fprintf(f, "================================================================================\n");
        fprintf(f, "Chessy.CoEn decision log #%lu\n", seq);
        fprintf(f, "================================================================================\n");
        fprintf(f, "timestamp:          %s (epoch %ld)\n", tstamp, (long)now);
        fprintf(f, "caller:             %s\n", log_caller);
        fprintf(f, "command line:       %s\n", saved_cmdline);
        char cwd[2048];
        fprintf(f, "working directory:  %s\n", getcwd(cwd, sizeof cwd) ? cwd : "(unknown)");
        fprintf(f, "process id:         %ld\n", (long)getpid());
        fprintf(f, "sequence in pid:    %lu\n", seq);
        fprintf(f, "game id:            %s\n", env_or_unset("CHESSY_GAME_ID"));
        fprintf(f, "game color hint:    %s\n", env_or_unset("CHESSY_GAME_COLOR"));

        fprintf(f, "\n1. Position\n");
        fprintf(f, "  FEN before move:  %s\n", fen);
        fprintf(f, "  position hash:    0x%016llx\n", (unsigned long long)h);
        fprintf(f, "  fullmove number:  %d, side to move: %s\n", p->full, p->side == WHITE ? "white" : "black");
        fprintf(f, "  halfmove clock:   %d (plies since last capture/pawn move; 50-move draw at 100)\n", p->half);
        fprintf(f, "  castling rights:  %s\n", castb);
        fprintf(f, "  en passant sq:    %s\n", sq_str_log(p->ep, epb));
        fprintf(f, "  in check now:     %s\n", in_check(p, p->side) ? "yes" : "no");
        fprintf(f, "  repetition:       current position hash occurs %d time(s) in history including now\n", count_hash_in_hist(hist, nh, h));
        fprintf(f, "  legal move count: %d\n", nlegal);
        fprintf(f, "  root FEN:         %s\n", root_fen);
        fprintf(f, "  game ply (gnm):   %d\n", root ? gnm : -1);
        fprintf(f, "  moves from root:  ");
        if (root && gmv && gnm > 0) {
            for (int i = 0; i < gnm; i++) { char b[8]; move_to_str(gmv[i], b); fprintf(f, "%s%s", i ? " " : "", b); }
        } else fprintf(f, "%s", root && gmv ? "(0 moves, at game root)" : "(not supplied by caller)");
        fprintf(f, "\n  history hashes:   %d\n", nh);
        fprintf(f, "\n  board (uppercase = White, lowercase = Black):\n");
        board_log(f, p);
        fprintf(f, "\n  legal moves:");
        for (int i = 0; i < nlegal; i++) { char b[8]; move_to_str(legal[i], b); fprintf(f, " %s", b); }
        fprintf(f, "\n");

        fprintf(f, "\n2. Engine configuration at decision time\n");
        fprintf(f, "  policy: %s, small_set=%d, node_limit=%ld, max_depth=%d, threads=%d\n",
                POLNAME[cur_policy], small_set, node_limit, max_depth, threads);
        fprintf(f, "  guided()=%d, mode_name()=%s\n", guided(), mode_name());
        fprintf(f, "  piece_economy=%d (pe_repeat_cost=%d cp, tolerance_ratio=%.4f), gpp=%d, mlm=%d, qm=%d\n",
                piece_economy_enabled, pe_repeat_cost, tolerance_ratio, gpp_enabled, mlm_enabled, qm_enabled);
        fprintf(f, "  fa=%d (fa_search=%d, fa_squeeze=%d, fa_paths=%d), sub_prefix=%d, fusion=%d\n",
                fa_enabled, fa_search, fa_squeeze, fa_paths, sub_enabled, fusion_enabled);
        fprintf(f, "  voters=%d, mirror_rule=%d, voter_mask=0x%x (", voters_enabled, mirror_rule, voter_mask);
        for (int v = 0; v < N_VOTERS; v++) fprintf(f, "%s%s:%s", v ? " " : "", VOTER_NAME[v], voter_on(v) ? "on" : "off");
        fprintf(f, ")\n");
        fprintf(f, "  mem_on=%d (mem_games=%ld, mem_pos=%ld), book_on=%d (stable book entries=%ld)\n",
                mem_on, mem_games, mem_pos, book_on, book_count());
        BookE *be = book_on ? book_slot(h, 0) : NULL;
        if (be && be->stable) {
            char b[8]; move_to_str(be->m, b);
            fprintf(f, "  self-play book at this position: %s (n=%u, mover pts2=%u)\n", b, be->n, be->pts2);
        } else fprintf(f, "  self-play book at this position: (none)\n");
        fprintf(f, "  explore=%d, pe_random_on=%d, pick_longest=%d\n", explore, pe_random_on, pick_longest);
        fprintf(f, "  strong opening: %s%s, current=%s, std step=%s (guidance order: strong opening -> standard defense/attack -> prefix -> sub-prefix -> fusion -> mode)\n",
                strong_opening_on ? "on" : "off",
                strong_opening_on ? (strong_opening_named >= 0 ? " (named)" : " (random each game)") : "",
                so_idx >= 0 ? OPENINGS[so_idx].name : "(none)",
                so_std_kind == 1 ? "attack" : so_std_kind == 2 ? "defense" : "(not used)");
        fprintf(f, "  perhaps: pe_pfx_on=%d, forest_enabled=%d, lines loaded=%d (cap PE_PFX_MAX=%d, PE_PFX_MOVES=%d), prefix_len=%d, CHESSY_PERHAPS=%s, forest_flag=%s\n",
                pe_pfx_on, forest_enabled, pe_pfx_count, PE_PFX_MAX, PE_PFX_MOVES, prefix_len, env_or_unset("CHESSY_PERHAPS"), forest_path[0] ? forest_path : "(not set)");
        fprintf(f, "  kicks: kick_count=%d, kick_min=%.3f, wall_kick=%.3f, CHESSY_KICK=%s, CHESSY_KICK_MIN=%s\n",
                kick_count, kick_min, wall_kick, env_or_unset("CHESSY_KICK"), env_or_unset("CHESSY_KICK_MIN"));
        fprintf(f, "  opponent prefix: CHESSY_OPPONENT_PREFIX=%s, opponent_prefix_ply=%d\n",
                env_or_unset("CHESSY_OPPONENT_PREFIX"), opponent_prefix_ply);
        fprintf(f, "  env knobs: CHESSY_MEM=%s CHESSY_SEED=%s CHESSY_POLICY=%s CHESSY_DEPTH=%s CHESSY_THREADS=%s\n",
                env_or_unset("CHESSY_MEM"), env_or_unset("CHESSY_SEED"), env_or_unset("CHESSY_POLICY"),
                env_or_unset("CHESSY_DEPTH"), env_or_unset("CHESSY_THREADS"));
        fprintf(f, "  env knobs: CHESSY_AP=%s CHESSY_POC=%s CHESSY_FATAL=%s CHESSY_THREAT=%s CHESSY_MUTUAL=%s CHESSY_ACTIONMAP=%s CHESSY_NARROW=%s\n",
                env_or_unset("CHESSY_AP"), env_or_unset("CHESSY_POC"), env_or_unset("CHESSY_FATAL"), env_or_unset("CHESSY_THREAT"),
                env_or_unset("CHESSY_MUTUAL"), env_or_unset("CHESSY_ACTIONMAP"), env_or_unset("CHESSY_NARROW"));
        fprintf(f, "  disabled atoms:"); { int any = 0;
            for (int a = 0; a < N_INPUT; a++) if (!atom_enabled[a]) { fprintf(f, " %s", NAMES[a]); any = 1; }
            if (!any) fprintf(f, " (none)"); }
        fprintf(f, "\n  pieces on board (<side><PieceType>(<square>), side w/b, type P/N/B/R/Q/K):");
        sq_list_log(p, cwd, sizeof cwd);
        fprintf(f, "%s\n", cwd);

        fprintf(f, "\n3. Decision path (live trace of choose_inner)\n");
        fprintf(f, "--------------------------------------------------------------------------------\n");
    }

    char *tbuf = NULL; size_t tsz = 0;
    FILE *tm = open_memstream(&tbuf, &tsz);
    int keep_trace = trace;
    trace_fp = tm ? tm : (f ? f : NULL);
    trace = 1;
    Move m = choose_inner(p, hist, nh, co, gtrack, root, gmv, gnm);
    trace = keep_trace;
    trace_fp = NULL;
    if (tm) fclose(tm);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms_spent = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    if (f) {
        fprintf(f, "%s", tbuf ? tbuf : "");
        fprintf(f, "--------------------------------------------------------------------------------\n");
    }

    char ms[8];
    if (m) move_to_str(m, ms); else strcpy(ms, "none");
    Pos after;
    memset(&after, 0, sizeof after);
    if (m) after = make_move(p, m);
    char fen_after[100] = "-";
    const char *state_after = "no legal move";
    int nlegal_after = 0;
    if (m) {
        pos_to_fen(&after, fen_after);
        nlegal_after = gen_legal(&after, legal);
        state_after = nlegal_after ? (after.half >= 100 ? "50-move rule reached" : "ongoing")
                                   : (in_check(&after, after.side) ? "checkmate (side to move mated)" : "stalemate");
    }

    if (compact_log_dir[0]) {
        int gnm_eff = root ? gnm : (p->full * 2 - (p->side == WHITE ? 2 : 0));
        if (compact_fp && gnm_eff < compact_last_gnm) compact_log_end(NULL);   /* position went backwards: new game */
        FILE *cf = compact_open_game(p, root, tstamp, tstamp_compact);
        if (cf) {
            compact_last_gnm = gnm_eff;
            compact_last_pos = m ? after : *p;
            fprintf(cf, "\n-- ply %d (%s) --\n", gnm_eff, p->side == WHITE ? "white" : "black");
            fprintf(cf, "fen: %s\n", fen);
            if (root && gmv && gnm > 0) { char pb[8]; move_to_str(gmv[gnm - 1], pb); fprintf(cf, "after: %s\n", pb); }
            char act[1024]; compact_active_line(act, sizeof act);
            if (strcmp(act, compact_active)) {
                fprintf(cf, "active: %s\n", act);
                snprintf(compact_active, sizeof compact_active, "%s", act);
            }
            if (tbuf && tbuf[0]) fputs(tbuf, cf);
            if (m) fprintf(cf, "move: %s (%s)\n", ms, state_after);
            else fprintf(cf, "move: none (%s)\n", in_check(p, p->side) ? "checkmate, no legal moves" : "stalemate, no legal moves");
            {   /* how many of this ply's legal variants the kick rules refuse */
                Move legal_now[256];
                int nlegal_now = gen_legal(p, legal_now), n_min = 0, n_wall = 0, n_list = 0;
                for (int i = 0; i < nlegal_now; i++) {
                    double kr = kick_rank(h, legal_now[i]);
                    if (kr < kick_min) n_min++;
                    if (kr < wall_kick) n_wall++;
                    if (kr < KICK_NONE) n_list++;
                }
                fprintf(cf, "kicked variants: %d/%d (kick_rank < kick_min %.3f), %d/%d (kick_rank < wall_kick %.3f); kick-listed:",
                        n_min, nlegal_now, kick_min, n_wall, nlegal_now, wall_kick);
                if (!n_list) fprintf(cf, " none");
                for (int i = 0; i < nlegal_now; i++) {
                    double kr = kick_rank(h, legal_now[i]);
                    if (kr < KICK_NONE) { char kb[8]; move_to_str(legal_now[i], kb); fprintf(cf, " %s(%.3f)", kb, kr); }
                }
                fprintf(cf, "\n");
            }

            if ((coen_pick_kind == 1 && !explore) || coen_pick_kind == 2) {
                Cand cs[256]; Ctx ctx;
                int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
                const char *ph[] = {"opening", "middlegame", "endgame"}, *bl[] = {"behind", "even", "ahead"};
                if (coen_pick_kind == 1 && !explore) {
                    int ci = -1, ri = -1;
                    for (int i = 0; i < n; i++) if (cs[i].m == m) ci = i;
                    for (int i = 0; i < n; i++) if (i != ci && (ri < 0 || candidate_better(&cs[i], &cs[ri]))) ri = i;
                    if (ci >= 0 && ri >= 0) {
                        char why[192], rm[8]; move_to_str(cs[ri].m, rm);
                        cand_decisive_diff(&cs[ci], &cs[ri], why, sizeof why);
                        fprintf(cf, "why: %s over runner-up %s [LCM phase=%s bal=%s%s]\n",
                                why, rm, ph[ctx.phase], bl[ctx.bal + 1], ctx.bal < 0 ? ", TRADE flipped" : "");
                    }
                } else if (coen_pick_kind == 2) {
                    int ci = -1, ri = -1, nsafe = 0;
                    for (int i = 0; i < n; i++) {
                        if (cs[i].m == m) ci = i;
                        if (!allows_mate_in_one(p, cs[i].m)) {
                            nsafe++;
                            if (cs[i].m != m && (ri < 0 || kick_rank(h, cs[i].m) > kick_rank(h, cs[ri].m) ||
                                    (kick_rank(h, cs[i].m) == kick_rank(h, cs[ri].m) && candidate_better(&cs[i], &cs[ri])))) ri = i;
                        }
                    }
                    if (m && ri >= 0) {
                        char rm[8], why[192] = ""; move_to_str(cs[ri].m, rm);
                        double km = kick_rank(h, m), kr = kick_rank(h, cs[ri].m);
                        int tied = km == kr && ci >= 0;
                        if (tied) cand_decisive_diff(&cs[ci], &cs[ri], why, sizeof why);
                        fprintf(cf, "guard-pick: %d mate-safe moves; kick_rank %.3f vs rival %s %.3f%s%s\n",
                                nsafe, km, rm, kr, tied ? "; tie broken by " : "", tied ? why : "");
                    } else {
                        fprintf(cf, "guard-pick: %d mate-safe moves\n", nsafe);
                    }
                }
            }
            fflush(cf);
        }
    }
    free(tbuf);

    if (f) {
        fprintf(f, "\n4. Chosen move summary\n");
        fprintf(f, "  CHOSEN MOVE: %s\n", ms);
        if (m) {
            char sqf[4], sqt[4];
            fprintf(f, "  code=%u from=%s to=%s promo=%d  position hash after=0x%016llx\n",
                    (unsigned)m, sq_str_log(MFROM(m), sqf), sq_str_log(MTO(m), sqt), MPROMO(m), (unsigned long long)pos_hash(&after));
        }
        fprintf(f, "  FEN after move:     %s\n", fen_after);
        fprintf(f, "  side to move after: %s, opponent in check after: %s\n",
                m ? (after.side == WHITE ? "white" : "black") : "-", m && in_check(&after, after.side) ? "yes" : "no");
        fprintf(f, "  game state after:   %s (legal replies for opponent: %d)\n", state_after, nlegal_after);
        if (m) fprintf(f, "  post-move position hash occurrences in history + this move: %d\n", count_hash_in_hist(hist, nh, pos_hash(&after)) + 1);
        fprintf(f, "  from_prefix=%d  kick_rank=%.3f  allows_mate_in_one(chosen)=%s\n",
                from_prefix, m ? kick_rank(h, m) : KICK_NONE, m ? (allows_mate_in_one(p, m) ? "yes" : "no") : "no");
        char fl[8] = "-", vl[8] = "-";
        if (fa_last) move_to_str(fa_last, fl);
        if (voters_last) move_to_str(voters_last, vl);
        fprintf(f, "  fa_last=%s  fa_note=\"%s\"\n  voters_last=%s  voters_note=\"%s\"\n", fl, fa_note, vl, voters_note);
        fprintf(f, "  decision time: %.3f ms  (nodes delta this decision: %lld; search bf_calls +%lld, bf_nodes +%lld)\n",
                ms_spent, (long long)(atomic_load(&nodes) - nodes_before), (long long)(bf_calls - bf_calls_before), (long long)(bf_nodes - bf_nodes_before));

        Cand cs[256]; Ctx ctx;
        int n = evaluate_moves(p, hist, nh, co, cs, &ctx);
        int ci = -1;
        for (int i = 0; i < n; i++) if (m && cs[i].m == m) ci = i;

        fprintf(f, "\n5. LCM context and atom masks at root position\n");
        const char *ph[] = {"opening", "middlegame", "endgame"}, *bl[] = {"behind", "even", "ahead"};
        fprintf(f, "  phase=%s (%d), material balance=%s (%d), TRADE polarity flipped=%s\n",
                ph[ctx.phase], ctx.phase, bl[ctx.bal + 1], ctx.bal, ctx.bal < 0 ? "yes" : "no");
        fprintf(f, "  modules on: ");
        { int any = 0; for (int i = 0; i < N_MOD; i++) if (co->module_on[i]) { fprintf(f, " %s", MODNAMES[i]); any = 1; }
          if (!any) fprintf(f, " (none)"); }
        fprintf(f, "\n  modules off:");
        { int any = 0; for (int i = 0; i < N_MOD; i++) if (!co->module_on[i]) { fprintf(f, " %s", MODNAMES[i]); any = 1; }
          if (!any) fprintf(f, " (none)"); }
        fprintf(f, "\n  per-atom masks (index NAME: atom_enabled, L1 mask.on, L2 mask.flip, L3 mask.emp):\n");
        for (int a = 0; a < N_ATOMS; a++)
            fprintf(f, "    [%2d] %-16s enabled=%d on=%d flip=%d emp=%d\n",
                    a, NAMES[a], atom_enabled[a], co->mask[a].on, co->mask[a].flip, co->mask[a].emp);

        fprintf(f, "\n6. Chosen candidate in detail\n");
        if (ci >= 0) print_eval_detail(f, co, p, h, &cs[ci], m);
        else fprintf(f, "  (chosen move is not in the root candidate list: %s)\n", nlegal ? "m=0 / no legal move chosen" : "position has no legal moves");

        /* CoEn best-first ranking (independent of what guidance stages did above). */
        qsort(cs, n, sizeof *cs, cmp_desc);
        fprintf(f, "\n7. All %d root candidates in CoEn best-first order (full per-candidate breakdown)\n", n);
        fprintf(f, "  %-4s %-6s %4s %14s %12s %6s %6s %6s %8s %6s %7s %4s %4s %s\n",
                "rk", "move", "tier", "instinct", "key", "gain", "loss", "net", "AP", "ic", "poc", "nogo", "strong", "note");
        for (int i = 0; i < n; i++) {
            char b[8], rb[32]; move_to_str(cs[i].m, b);
            fprintf(f, "  %-4d %-6s %4d %14s %12lld %6d %6d %6d %8lld %6d %7.2f %4d %4d %s\n",
                    i + 1, b, cs[i].tier, rank_name_log(cs[i].instinct_rank, rb, sizeof rb), (long long)cs[i].key,
                    cs[i].ev.gain, cs[i].ev.threat, cs[i].ev.net, (long long)cs[i].ev.ap, cs[i].ev.ic_delta, cs[i].ev.poc / 1000.0,
                    cs[i].f[4], cs[i].f[0], cs[i].m == m ? "<-- CHOSEN" : "");
        }
        for (int i = 0; i < n; i++) {
            char b[8]; move_to_str(cs[i].m, b);
            fprintf(f, "\n  ---- candidate #%d of %d: %s%s ----\n", i + 1, n, b, cs[i].m == m ? " (CHOSEN)" : "");
            print_eval_detail(f, co, p, h, &cs[i], m);
        }

        fclose(f);
        char safe_id[80];
        log_safe_id(safe_id, sizeof safe_id);
        snprintf(final_path, sizeof final_path, "%s/%s%s-%ld-%06lu-ply%d-%s-%s.log",
                 log_dir, safe_id, tstamp_compact, (long)getpid(), seq,
                 root ? gnm : p->full * 2 - (p->side == WHITE ? 2 : 0), p->side == WHITE ? "w" : "b", ms);
        if (rename(tmp_path, final_path) != 0) {
            remove(tmp_path);
            fprintf(stderr, "chessy: -log could not finalize '%s'\n", final_path);
        } else {
            char idx_path[4096];
            snprintf(idx_path, sizeof idx_path, "%s/index.tsv", log_dir);
            FILE *ix = fopen(idx_path, "a");
            if (ix) {
                if (fseek(ix, 0, SEEK_END) == 0 && ftell(ix) == 0)
                    fprintf(ix, "epoch\tseq\tpid\tply\tmove\tms\tfen_before\tfen_after\n");
                fprintf(ix, "%ld\t%lu\t%ld\t%d\t%s\t%.3f\t%s\t%s\n",
                        (long)now, seq, (long)getpid(), root ? gnm : -1, ms, ms_spent, fen, fen_after);
                fclose(ix);
            }
        }
    }
    decision_log_busy = 0;
    return m;
}

/* memorize: store the game in the log and learn from it right away */
static void log_moves(const Move *mv, int nm, int res, int branch) {
    mem_save(mv, nm, res, branch); mem_games++; mem_learn(mv, nm, res, branch);
}
static int record_game(const Game *g) {
    if (!mem_path() && !getenv("CHESSY_RECORDING_DIR")) return -1;
    if (!g->startpos || !g->nm) return -1;
    int res = game_result(g);
    log_moves(g->mv, g->nm, res, g->branch);
    return res;
}

static void uci_loop(Co *co) {
    Game g; game_set(&g, START_FEN);
    char line[4096], ms[8];
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "uci\n", 4)) puts("id name Chessy.CoEn 1\nid author little.AI\nuciok");
        else if (!strncmp(line, "isready", 7)) puts("readyok");
        else if (!strncmp(line, "ucinewgame", 10)) { record_game(&g); game_set(&g, START_FEN); }
        else if (!strncmp(line, "position", 8)) {
            char *mv = strstr(line, " moves");
            if (mv) *mv = 0;
            if (strstr(line, "startpos")) game_set(&g, START_FEN);
            else { char *f = strstr(line, "fen "); if (f) { f += 4; f[strcspn(f, "\n")] = 0; game_set(&g, f); } }
            if (mv) for (char *t = strtok(mv + 7, " \n"); t; t = strtok(NULL, " \n"))
                if (!game_move(&g, t))
                    fprintf(stderr, "chessy: skipping illegal UCI move '%s' at ply %d\n", t, g.nm + 1);
        } else if (!strncmp(line, "go", 2)) {
            opponent_prefix_ply = g.nm;
            opponent_prefix_root_hash = pos_hash(&g.pos);
            char keep_caller[sizeof log_caller];
            snprintf(keep_caller, sizeof keep_caller, "%s", log_caller);
            snprintf(log_caller, sizeof log_caller, "uci:%.123s", line);
            log_caller[strcspn(log_caller, "\r\n")] = 0;
            Move m = choose(&g.pos, g.hist, g.nh, co, &g.track, &g.root, g.mv, g.nm);
            snprintf(log_caller, sizeof log_caller, "%s", keep_caller);
            opponent_prefix_ply = -1;
            if (m) { report_chosen_move(&g.pos, g.hist, g.nh, co, m, &g.track); move_to_str(m, ms); printf("bestmove %s\n", ms); } else puts("bestmove 0000");
        } else if (!strncmp(line, "quit", 4)) break;
        fflush(stdout);
    }
    record_game(&g);
}

/* ---------- games: Chessy vs random / Chessy vs itself ---------- */
static long br_win, br_draw, br_loss, losses_seen, decisions_found;   /* replay statistics */
static int replay_k, replay_dec = 4;        /* alternatives per decision point, decision points per loss */

static void play_on(Co *co, int random_side, Game *g) {              /* continue g to the end (300 plies max) */
    for (int ply = g->nm; ply < 300; ply++) {
        Move l[256]; int n = gen_legal(&g->pos, l);
        if (!n || g->pos.half >= 100) break;
        Move m = g->pos.side == random_side ? l[rnd() % n] : choose(&g->pos, g->hist, g->nh, co, &g->track, &g->root, g->mv, g->nm);
        char s[8]; move_to_str(m, s); game_move(g, s);
    }
}

typedef struct { Move mv[1024]; int nm, k, res; } Branch;

/* counterfactual replay of a lost game: at the last `replay_dec` own decision points before the collapse, play the
 * best alternatives to the end. The decision whose alternatives improve the result most is the one that mattered:
 * the original move and its alternatives get the lesson weight there. All games are logged. */
static void replay_losses(Co *co, Game *orig, int res) {
    int m = critical_ply(orig->mv, orig->nm, res);
    if (m < 0) { record_game(orig); return; }
    static Branch br[32]; int nb = 0, nk = 0, ks[16];
    double sum[16] = {0}; int cnt[16] = {0};
    for (int k = m; k >= 0 && nk < replay_dec; k -= 2, nk++) {
        Game q; game_set(&q, START_FEN);
        for (int i = 0; i < k; i++) { char s[8]; move_to_str(orig->mv[i], s); game_move(&q, s); }
        Cand cs[256]; Ctx ctx;
        int n = evaluate_moves(&q.pos, q.hist, q.nh, co, cs, &ctx);
        qsort(cs, n, sizeof *cs, cmp_desc);
        ks[nk] = k;
        for (int i = 0, done = 0; i < n && done < replay_k && nb < 32; i++) {
            if (cs[i].m == orig->mv[k]) continue;
            Game h = q; char s[8];
            move_to_str(cs[i].m, s); game_move(&h, s);
            play_on(co, -1, &h);
            Branch *b = &br[nb++];
            b->nm = h.nm; b->k = k; b->res = game_result(&h);
            memcpy(b->mv, h.mv, sizeof(Move) * (size_t)h.nm);
            int lr = b->res < 0 ? -1 : (res == 0 ? b->res : 2 - b->res);     /* x2 points of the original loser */
            if (lr >= 0) { sum[nk] += lr / 2.0; cnt[nk]++; }
            if (lr == 2) br_win++; else if (lr == 1) br_draw++; else if (lr == 0) br_loss++;
            done++;
        }
    }
    int chosen = -1; double best = 0;
    for (int j = 0; j < nk; j++) if (cnt[j] && sum[j] / cnt[j] > best) { best = sum[j] / cnt[j]; chosen = ks[j]; }
    losses_seen++; if (chosen >= 0) decisions_found++;
    orig->branch = chosen; record_game(orig);
    for (int i = 0; i < nb; i++) log_moves(br[i].mv, br[i].nm, br[i].res, br[i].k == chosen ? chosen : -1);
}

/* ---------- growing the prefix by replay ---------- */
static int pfx_alts = 3, pfx_rolls = 12, pfx_maxply = 16, pfx_eps = 25, pfx_dem_n = 48, pfx_dem_pct = 38;
static long pfx_iters, pfx_commits, pfx_demotions;

static int mover_pts2(int res2, int side) { return res2 < 0 ? 1 : (side == WHITE ? res2 : 2 - res2); }

/* One replay of a game's prefix: walk the book from the start (sometimes sampling another line), find the first
 * position without a stable move (the frontier), try the best candidates there with playouts, commit the best one
 * (the prefix grows by one ply), credit its playouts to every stable move above it, demote what stopped being good. */
static void prefix_iteration(Co *co) {
    Game g; game_set(&g, START_FEN);
    struct { uint64_t h; int side; Move m; } path[64]; int np = 0;
    pfx_iters++;
    for (;;) {
        Move l[256]; int n = gen_legal(&g.pos, l);
        if (!n || g.pos.half >= 100 || g.nm >= pfx_maxply) return;
        uint64_t h = pos_hash(&g.pos);
        BookE *e = book_slot(h, 0);
        if (!(e && e->stable)) break;                                           /* frontier */
        Move m = e->m; int deviate = (int)(rnd() % 100) < pfx_eps;
        if (deviate) {                                                           /* sample a different line */
            Cand cs[256]; Ctx ctx; int k = evaluate_moves(&g.pos, g.hist, g.nh, co, cs, &ctx);
            qsort(cs, k, sizeof *cs, cmp_desc);
            Move alt[4]; int na = 0;
            for (int i = 0; i < k && na < 3; i++) if (cs[i].m != m) alt[na++] = cs[i].m;
            if (na) { char sm[8]; move_to_str(alt[rnd() % na], sm); game_move(&g, sm); continue; }
        }
        path[np].h = h; path[np].side = g.pos.side; path[np].m = m; np++;
        char sm[8]; move_to_str(m, sm); game_move(&g, sm);
    }
    /* frontier: candidates */
    uint64_t fh = pos_hash(&g.pos); int fside = g.pos.side, fply = g.nm;
    Cand cs[256]; Ctx ctx; int k = evaluate_moves(&g.pos, g.hist, g.nh, co, cs, &ctx);
    qsort(cs, k, sizeof *cs, cmp_desc);
    Move cand[8]; int nc = 0;
    for (int i = 0; i < k && nc < pfx_alts; i++) if (!is_demoted(fh, cs[i].m)) cand[nc++] = cs[i].m;
    if (!nc) cand[nc++] = cs[0].m;
    int best = -1; uint32_t bpts = 0; int bres[64]; int bn = 0;
    for (int c = 0; c < nc; c++) {
        uint32_t pts = 0; int res[64];
        for (int r = 0; r < pfx_rolls && r < 64; r++) {
            Game h2 = g; char sm[8]; move_to_str(cand[c], sm); game_move(&h2, sm);
            play_on(co, -1, &h2);
            int rs = game_result(&h2);
            res[r] = rs;
            pts += (uint32_t)mover_pts2(rs, fside);
            if (mem_path()) log_moves(h2.mv, h2.nm, rs, fply);                  /* playouts are data too */
        }
        if (best < 0 || pts > bpts) { best = c; bpts = pts; bn = pfx_rolls < 64 ? pfx_rolls : 64; memcpy(bres, res, sizeof res); }
    }
    book_put(fh, cand[best], (uint32_t)bn, bpts, 1); pfx_commits++;
    for (int i = np - 1; i >= 0; i--) {                                          /* credit playouts to ancestors */
        BookE *e = book_slot(path[i].h, 0); if (!e || !e->stable) continue;
        for (int r = 0; r < bn; r++) { e->n++; e->pts2 += (uint32_t)mover_pts2(bres[r], path[i].side); }
        book_put(path[i].h, e->m, e->n, e->pts2, 1);
    }
    for (int i = 0; i < np; i++) {                                               /* demote the first that stopped being good */
        BookE *e = book_slot(path[i].h, 0);
        if (e && e->stable && (int)e->n >= pfx_dem_n && 100.0 * e->pts2 / (2.0 * e->n) < pfx_dem_pct) {
            book_demote(path[i].h, e->m); pfx_demotions++; break;
        }
    }
}

static void print_book_line(void) {
    Game g; game_set(&g, START_FEN);
    printf("main line:");
    for (int i = 0; i < 40; i++) {
        BookE *e = book_slot(pos_hash(&g.pos), 0);
        if (!e || !e->stable) break;
        char sm[8]; move_to_str(e->m, sm);
        printf(" %s(%.0f%%,n=%u)", sm, 50.0 * e->pts2 / (e->n ? e->n : 1), e->n);
        if (!game_move(&g, sm)) break;
    }
    printf("\n");
}

static int play(Co *co, int random_side, Game *g) {                  /* random_side -1: self-play */
    game_set(g, START_FEN);
    play_on(co, random_side, g);
    int res = game_result(g);
    if (replay_k && random_side < 0 && (res == 0 || res == 2)) {
        int keep_log = decision_log_busy; decision_log_busy = 1;   /* counterfactual branch playouts are not decisions */
        replay_losses(co, g, res);
        decision_log_busy = keep_log;
    } else record_game(g);
    return res;
}

/* arena: memory engine vs memoryless engine; frozen (nothing is recorded), colors alternate */
static int arena_pol = P_BF;
static void arena(Co *co, int games, double *score, int *w, int *d, int *l) {
    Game g; *w = *d = *l = 0; *score = 0; mem_moves = mem_active = 0;
    for (int i = 0; i < games; i++) {
        int mem_side = i & 1;                                        /* 0: memory plays white */
        game_set(&g, START_FEN);
        for (int ply = 0; ply < 300; ply++) {
            Move lg[256]; int n = gen_legal(&g.pos, lg);
            if (!n || g.pos.half >= 100) break;
            mem_on = g.pos.side == mem_side;
            cur_policy = mem_on ? arena_pol : P_BASE;                    /* the policy belongs to the learned side */
            ap_cur = mem_on ? ap_env : 0; poc_cur = mem_on ? poc_env : 0; fatal_cur = mem_on ? fatal_env : 0; ms_cur = mem_on ? ms_env : 0; threat_cur = mem_on ? threat_env : 0;
            Move m = choose(&g.pos, g.hist, g.nh, co, &g.track, &g.root, g.mv, g.nm);
            char s[8]; move_to_str(m, s); game_move(&g, s);
        }
        mem_on = 1; cur_policy = arena_pol; ap_cur = ap_env; poc_cur = poc_env; fatal_cur = fatal_env; ms_cur = ms_env; threat_cur = threat_env;
        int res = game_result(&g);
        int mine = res < 0 ? 1 : (mem_side == WHITE ? res : 2 - res);   /* x2 points */
        if (mine == 2) (*w)++; else if (mine == 0) (*l)++; else (*d)++;
        *score += mine / 2.0;
    }
}

int main(int argc, char **argv) {
    for (int i = 0; i < argc && strlen(saved_cmdline) < sizeof(saved_cmdline) - 2; i++) {
        if (i) strcat(saved_cmdline, " ");
        strncat(saved_cmdline, argv[i], sizeof(saved_cmdline) - strlen(saved_cmdline) - 1);
    }
    Co co;
    if (!seed(&co)) return 1;
    if (!instincts_load()) return 1;
    init_steps();
    if (!parse_atom_flags(&argc, argv)) return 2;
    if (argc == 3 && !strcmp(argv[1], "-recording")) {
        if (mkdir(argv[2], 0777) != 0) {
            /* EEXIST is fine; other filesystem errors are reported when the log is opened. */
            (void)0;
        }
        setenv("CHESSY_RECORDING_DIR", argv[2], 1);
        argc = 1;
    }
    if (getenv("CHESSY_MINN")) mem_minn = atoi(getenv("CHESSY_MINN"));
    lesson_w = getenv("CHESSY_LESSON") ? atoi(getenv("CHESSY_LESSON")) : mem_minn;
    if (getenv("CHESSY_PSN")) ps_n = atoi(getenv("CHESSY_PSN"));
    if (getenv("CHESSY_PSMARGIN")) ps_margin = atoi(getenv("CHESSY_PSMARGIN"));
    if (getenv("CHESSY_REPLAY")) replay_k = atoi(getenv("CHESSY_REPLAY"));
    if (getenv("CHESSY_REPLAYDEC")) replay_dec = atoi(getenv("CHESSY_REPLAYDEC"));
    const char *mode = argc > 1 ? argv[1] : "";
    snprintf(log_caller, sizeof log_caller, "cli:%s", mode[0] ? mode : "uci");
    const char *sd = getenv("CHESSY_SEED");
    int seedv = sd ? atoi(sd) : (!strcmp(mode, "selfplay") || !strcmp(mode, "duel") || !strcmp(mode, "arena") || !strcmp(mode, "train") || !strcmp(mode, "prefix") ? 1 : 0);
    if (seedv) { rnd_state = (unsigned)seedv; explore = 1; }
    pe_random_on = !sd || seedv;
    pe_rnd_state = seedv ? (uint64_t)seedv
                         : (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32) ^ (uint64_t)clock();
    mem_load();
    if (getenv("CHESSY_BOOK_OFF")) book_on = 0;
    book_load();
    if (!opponent_prefix_load()) return 1;
    if (!strcmp(mode, "build-forest")) {
        const char *path = argc > 2 ? argv[2] : getenv("CHESSY_PERHAPS");
        if (!path) path = "forest/perhaps";
        setenv("CHESSY_PERHAPS", path, 1);
        unsetenv("CHESSY_KICK");
        pe_building = 1;
        pe_pfx_load();
        char bin[2060];
        fb_name(path, bin, sizeof bin);
        long size = pe_pfx_count ? fb_write(bin, fb_signature(path)) : 0;
        if (!size) { fprintf(stderr, "chessy: no forest.bin written (no lines in %s, or no space)\n", path); return 1; }
        printf("%s: %d lines, %ld MB\n", bin, pe_pfx_count, size >> 20);
        return 0;
    }
    pe_pfx_load();                        /* forest/perhaps guidance for --piece-economy (never fatal) */
    if (getenv("CHESSY_POLICY")) { int pi = policy_from_name(getenv("CHESSY_POLICY")); if (pi >= 0) cur_policy = pi; }
    if (getenv("CHESSY_FATAL")) fatal_env = fatal_cur = atoi(getenv("CHESSY_FATAL"));
    if (getenv("CHESSY_THREAT")) threat_env = threat_cur = atoi(getenv("CHESSY_THREAT"));
    if (getenv("CHESSY_AP")) ap_env = ap_cur = atoi(getenv("CHESSY_AP"));
    if (getenv("CHESSY_POC")) poc_env = poc_cur = atoi(getenv("CHESSY_POC"));
    if (getenv("CHESSY_MUTUAL")) ms_env = ms_cur = atoi(getenv("CHESSY_MUTUAL"));
    if (getenv("CHESSY_ACTIONMAP")) am_env = am_cur = atoi(getenv("CHESSY_ACTIONMAP"));
    if (getenv("CHESSY_MUTUAL_A")) ms_a = atoi(getenv("CHESSY_MUTUAL_A"));
    if (getenv("CHESSY_MUTUAL_B")) ms_b = atoi(getenv("CHESSY_MUTUAL_B"));
    if (getenv("CHESSY_NARROW")) narrow_env = narrow_w_g = atoi(getenv("CHESSY_NARROW"));
    arena_pol = cur_policy;
    if (getenv("CHESSY_SMALL")) small_set = atoi(getenv("CHESSY_SMALL"));
    if (getenv("CHESSY_NODES")) node_limit = atol(getenv("CHESSY_NODES"));
    if (!getenv("CHESSY_THREADS") || parse_depth_value(getenv("CHESSY_THREADS"), &threads)) {
        /* --threads wins over the env default; parse_depth_value validated it (1..64) */
    } else {
        fprintf(stderr, "chessy: CHESSY_THREADS must be an integer from 1 to 64\n");
        return 2;
    }
    if (!depth_cli_set && getenv("CHESSY_DEPTH") && !parse_depth_value(getenv("CHESSY_DEPTH"), &max_depth)) {
        fprintf(stderr, "chessy: CHESSY_DEPTH must be an integer from 1 to 64\n");
        return 2;
    }
    if (getenv("CHESSY_PFX_EPS")) pfx_eps = atoi(getenv("CHESSY_PFX_EPS"));
    if (getenv("CHESSY_PFX_MAXPLY")) pfx_maxply = atoi(getenv("CHESSY_PFX_MAXPLY"));
    Game g;
    if (argc < 2) { uci_loop(&co); return 0; }
    if (!strcmp(mode, "explain")) {
        game_set(&g, argc > 2 ? argv[2] : START_FEN); explain(&g.pos, g.hist, g.nh, &co);
    } else if (!strcmp(mode, "why")) {
        game_set(&g, argc > 2 ? argv[2] : START_FEN); why(&g.pos, g.hist, g.nh, &co, &g.track);
    } else if (!strcmp(mode, "bestmove")) {
        game_set(&g, argc > 2 ? argv[2] : START_FEN);
        opponent_prefix_ply = 0;
        opponent_prefix_root_hash = pos_hash(&g.pos);
        Move m = choose(&g.pos, g.hist, g.nh, &co, &g.track, &g.root, g.mv, g.nm);
        opponent_prefix_ply = -1;
        char ms[8]; move_to_str(m, ms); puts(ms);
    } else if (!strcmp(mode, "vsrandom")) {
        int games = argc > 2 ? atoi(argv[2]) : 10, w = 0, d = 0, l = 0, wplies = 0;
        for (int i = 0; i < games; i++) {
            int cs = i & 1, res = play(&co, cs ^ 1, &g);               /* chessy plays side cs */
            int mine = res < 0 ? -1 : (cs == WHITE ? res : 2 - res);
            if (mine == 2) { w++; wplies += g.nm; } else if (mine == 0) l++; else d++;
        }
        printf("Chessy.CoEn vs random: +%d =%d -%d  (%d games", w, d, l, games);
        if (w) printf(", wins took %d plies on average", wplies / w);
        puts(")");
    } else if (!strcmp(mode, "selfplay")) {
        int games = argc > 2 ? atoi(argv[2]) : 10, cnt[4] = {0, 0, 0, 0};
        for (int i = 0; i < games; i++) {
            int res = play(&co, -1, &g);
            cnt[res < 0 ? 3 : res]++;
            printf("game %d: %s  (%d plies)\n", i + 1, res_str(res), g.nm);
        }
        printf("white wins %d, draws %d, black wins %d, unfinished %d\n", cnt[2], cnt[1], cnt[0], cnt[3]);
    } else if (!strcmp(mode, "arena")) {
        int games = argc > 2 ? atoi(argv[2]) : 100, w, d, l; double sc;
        arena(&co, games, &sc, &w, &d, &l);
        printf("memory vs memoryless: +%d =%d -%d  score %.1f/%d (%.1f%%)  memory had an opinion on %.1f%% of its moves\n",
               w, d, l, sc, games, 100 * sc / games, mem_moves ? 100.0 * mem_active / mem_moves : 0.0);
    } else if (!strcmp(mode, "train")) {
        int rounds = argc > 2 ? atoi(argv[2]) : 5, per = argc > 3 ? atoi(argv[3]) : 200, ag = argc > 4 ? atoi(argv[4]) : 200;
        if (argc > 5) replay_k = atoi(argv[5]);
        if (argc > 6) replay_dec = atoi(argv[6]);
        if (!mem_path()) { fprintf(stderr, "train needs CHESSY_MEM=<file>\n"); return 1; }
        printf("self-play %d games/round; replay: %d alternatives at the last %d decisions of each loss; lesson weight %d; trust n>=%d\n",
               per, replay_k, replay_dec, lesson_w, mem_minn);
        printf("round  logged games  positions  memory vs memoryless (arena %d)   memory active\n", ag);
        for (int r = 0; r <= rounds; r++) {
            if (r) for (int i = 0; i < per; i++) play(&co, -1, &g);
            int w, d, l; double sc; arena(&co, ag, &sc, &w, &d, &l);
            printf("%5d  %12ld  %9ld  +%d =%d -%d  %.1f%%   %.1f%% of moves\n", r, mem_games, mem_pos, w, d, l, 100 * sc / ag,
                   mem_moves ? 100.0 * mem_active / mem_moves : 0.0);
            fflush(stdout);
        }
        long tb = br_win + br_draw + br_loss;
        if (tb) printf("replay: a decision with a better alternative was found in %.1f%% of %ld losses; branches (loser's view): won %.1f%%, drew %.1f%%, lost again %.1f%%\n",
                       100.0 * decisions_found / losses_seen, losses_seen, 100.0 * br_win / tb, 100.0 * br_draw / tb, 100.0 * br_loss / tb);
    } else if (!strcmp(mode, "duel")) {
        int games = argc > 2 ? atoi(argv[2]) : 200;
        int pa = policy_from_name(argc > 3 ? argv[3] : "base"), pb = policy_from_name(argc > 4 ? argv[4] : "base");
        if (pa < 0 || pb < 0) { fprintf(stderr, "policies: base rng bf rngbf violent kill\n"); return 1; }
        int w = 0, d = 0, l = 0, plies = 0; double sc = 0;
        for (int i = 0; i < games; i++) {
            int a_side = i & 1;
            game_set(&g, START_FEN);
            for (int ply = 0; ply < 300; ply++) {
                Move lg[256]; int n = gen_legal(&g.pos, lg);
                if (!n || g.pos.half >= 100) break;
                cur_policy = g.pos.side == a_side ? pa : pb;
                narrow_w_g = g.pos.side == a_side ? narrow_env : 0;           /* the narrowing term belongs to side A only */
                ap_cur = (g.pos.side == a_side || getenv("CHESSY_B_AP")) ? ap_env : 0;
                poc_cur = (g.pos.side == a_side || getenv("CHESSY_B_POC")) ? poc_env : 0;     /* so does Poc (CHESSY_B_POC=1: side B has it too) */
                fatal_cur = g.pos.side == a_side ? fatal_env : 0;              /* and the fatal_move_checker */
                threat_cur = g.pos.side == a_side ? threat_env : 0;            /* and the mate_threat_checker */
                ms_cur = (g.pos.side == a_side || getenv("CHESSY_B_MUTUAL")) ? ms_env : 0;    /* so does mutual support */
                Move m = choose(&g.pos, g.hist, g.nh, &co, &g.track, &g.root, g.mv, g.nm);
                char sm[8]; move_to_str(m, sm); game_move(&g, sm);
            }
            cur_policy = P_BASE; narrow_w_g = narrow_env; ap_cur = ap_env; poc_cur = poc_env; fatal_cur = fatal_env; ms_cur = ms_env; threat_cur = threat_env;
            int res = game_result(&g), mine = res < 0 ? 1 : (a_side == WHITE ? res : 2 - res);
            if (mine == 2) w++; else if (mine == 0) l++; else d++;
            sc += mine / 2.0; plies += g.nm;
        }
        printf("%s vs %s: +%d =%d -%d  score %.1f/%d (%.1f%%), avg %d plies; brute force called %ld times (avg %ld nodes)\n",
               POLNAME[pa], POLNAME[pb], w, d, l, sc, games, 100 * sc / games, plies / games, bf_calls, bf_calls ? bf_nodes / bf_calls : 0L);
    } else if (!strcmp(mode, "prefix")) {
        int iters = argc > 2 ? atoi(argv[2]) : 50, ag = argc > 3 ? atoi(argv[3]) : 300, every = argc > 4 ? atoi(argv[4]) : 25;
        if (argc > 5) pfx_alts = atoi(argv[5]);
        if (argc > 6) pfx_rolls = atoi(argv[6]);
        printf("prefix growth: %d candidates x %d playouts per replay, deviate %d%%, max %d plies, demote below %d%% after n>=%d\n",
               pfx_alts, pfx_rolls, pfx_eps, pfx_maxply, pfx_dem_pct, pfx_dem_n);
        printf("replays  stable moves  commits  demoted  memory+book vs memoryless (arena %d)  book used\n", ag);
        for (int it = 0; it <= iters; it++) {
            if (it) { int keep_log = decision_log_busy; decision_log_busy = 1; prefix_iteration(&co); decision_log_busy = keep_log; }
            if (it % every == 0 || it == iters) {
                int w, d, l; double sc; book_hits = 0; arena(&co, ag, &sc, &w, &d, &l);
                printf("%7d  %12ld  %7ld  %7ld  +%d =%d -%d  %.1f%%   %.1f%% of moves\n", it, book_count(), pfx_commits, pfx_demotions,
                       w, d, l, 100 * sc / ag, mem_moves ? 100.0 * book_hits / mem_moves : 0.0);
                fflush(stdout);
            }
        }
        print_book_line();
    } else if (!strcmp(mode, "book")) {
        printf("stable moves: %ld, demoted: %d, file: %s\n", book_count(), ndem, book_path() ? book_path() : "(disabled)");
        print_book_line();
    } else if (!strcmp(mode, "stats")) {
        print_stats();
    } else if (!strcmp(mode, "memory")) {
        printf("games in memory: %ld (decided %ld), positions: %ld, file: %s\n",
               mem_games, mem_decided, mem_pos, mem_path() ? mem_path() : "(disabled)");
    } else {
        fprintf(stderr, "usage: chessy [-recording /path/to/dir | -log /path/to/log_dir | explain [fen] | why [fen] | bestmove [fen] | vsrandom N | selfplay N | arena N | train ROUNDS GAMES ARENA [ALTS [DECISIONS]] | duel N POL_A POL_B | prefix ITER [ARENA EVERY ALTS ROLLS] | book | stats | memory]   (no args: UCI)\n"
                        "flags: -log DIR (write one maximally detailed decision log file per chosen move plus index.tsv into DIR; works in UCI and CLI modes) | -strong-opening [NAME] (follow a built-in strong opening line from the start of the game, AHEAD of the prefix steps: with no NAME one of the openings is drawn at random on the first move of every game, otherwise the named opening runs; once the game leaves the line, the line is exhausted or a gate refuses it, the STANDARD DEFENSE/ATTACK step applies while the game is still in the opening phase - a mate in hand or the best outright-winning capture is the standard attack, and the best threat-removing move is the standard defense when the opponent stands to win material - and only then the guidance falls back to the perhaps prefix, sub-prefix, fusion, and the mode's own behavior; NAME is matched case-insensitively, in full or as a unique prefix, e.g. 'Sicilian'; also --strong-opening=NAME) | --depth N (1..64; default 6) | --piece-economy | --no-piece-economy | --good-positional-pressure (alternative to --piece-economy) | --no-good-positional-pressure | --max-legal-moves | --no-max-legal-moves | --q-mobility | --no-q-mobility | --voters [LIST] (the metrics vote; LIST picks the voters, comma-separated: pe, mlm, fa, fa-search, fa-squeeze, qm, ic; --no-voters) | --mirror-rule (weight the votes by opponent-prediction hits; --no-mirror-rule) | --no-fa | --no-sub-prefix | --no-fusion | --forest-bin | --fa-search | --fa-paths N | -forest /path/to/forest (SQLite forest/perhaps guidance; wins over $CHESSY_PERHAPS and the forest/perhaps default) | -no-forest (switch every forest/perhaps prefix step and the kick list off; the built-in strong openings are not forest data, so -strong-opening keeps working after it) | --fa-squeeze (with --fa-paths: every move must cut the rival's good paths, zero is the goal; --no-fa-squeeze) | --pe-repeat-cost N (1..64; default 32 cp) | --threads N (1..64; default 1; also $CHESSY_THREADS) | --tolerance-ratio X (0 < X <= 1; default 0.75; prefix moves-per-piece gate) | --prefix-len m (positive integer plies, default 100: minimum length of an acceptable prefix; lines shorter than m plies are cut off and do not contribute to prefix, sub-prefix or fusion) | --wall-kick N (a sub-prefix, fusion or fallback move must rank at least N; default 50) | --atom-on NAME | --atom-off NAME (repeatable; NAME is a CoEn atom)\n"
                        "env: CHESSY_MEM=<file|none>  CHESSY_SEED=<n>  CHESSY_MINN=<games needed to trust a remembered result, default 5>  CHESSY_LESSON=<lesson weight, default = MINN>  CHESSY_REPLAY=<alternatives replayed per loss>  CHESSY_FATAL=<1|0 fatal_move_checker> CHESSY_THREAT=<1|0 mate_threat_checker, depth 4 over the four highest-ranked enemy heavies> CHESSY_AP=<weight of Assault Potential, default 10, 0 = off>  CHESSY_POC=<weight of the Poc rule, default 0> CHESSY_ACTIONMAP=<1|0 per-mover kill/block priorities (pawn: block pawns, kill heavies asap; knight/bishop: kill non-pawns)> CHESSY_THREADS=<1..64> CHESSY_POLICY=<base|rng|bf|rngbf|violent|kill> CHESSY_SMALL=<n> CHESSY_NODES CHESSY_DEPTH  CHESSY_BOOK=<file|none>  CHESSY_BOOK_OFF=1  CHESSY_PFX_EPS  CHESSY_PFX_MAXPLY  CHESSY_PERHAPS=<dir|file|none> (SQLite forest/perhaps guidance used by --piece-economy from the start of the game; default forest/perhaps)\n");
        return 1;
    }
    return 0;
}
