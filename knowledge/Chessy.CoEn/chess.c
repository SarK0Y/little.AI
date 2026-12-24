#include "chess.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static const int NDR[8] = {2, 2, -2, -2, 1, 1, -1, -1}, NDF[8] = {1, -1, 1, -1, 2, -2, 2, -2};
static const int KDR[8] = {1, 1, 1, 0, 0, -1, -1, -1}, KDF[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
/* first 4 = diagonal, last 4 = orthogonal */
static const int DDR[8] = {1, 1, -1, -1, 1, -1, 0, 0}, DDF[8] = {1, -1, 1, -1, 0, 0, 1, -1};

int attacked(const Pos *p, int sq, int by) {
    int r = sq >> 3, f = sq & 7;
    int pr = (by == WHITE) ? r - 1 : r + 1;
    if (pr >= 0 && pr < 8)
        for (int df = -1; df <= 1; df += 2) {
            int pf = f + df;
            if (pf >= 0 && pf < 8 && p->sq[pr * 8 + pf] == (PAWN | (by << 3))) return 1;
        }
    for (int i = 0; i < 8; i++) {
        int nr = r + NDR[i], nf = f + NDF[i];
        if (nr >= 0 && nr < 8 && nf >= 0 && nf < 8 && p->sq[nr * 8 + nf] == (KNIGHT | (by << 3))) return 1;
        nr = r + KDR[i]; nf = f + KDF[i];
        if (nr >= 0 && nr < 8 && nf >= 0 && nf < 8 && p->sq[nr * 8 + nf] == (KING | (by << 3))) return 1;
    }
    for (int d = 0; d < 8; d++) {
        int nr = r + DDR[d], nf = f + DDF[d];
        while (nr >= 0 && nr < 8 && nf >= 0 && nf < 8) {
            int pc = p->sq[nr * 8 + nf];
            if (pc) {
                if (PCOL(pc) == by) {
                    int t = PTYPE(pc);
                    if (t == QUEEN || (d < 4 && t == BISHOP) || (d >= 4 && t == ROOK)) return 1;
                }
                break;
            }
            nr += DDR[d]; nf += DDF[d];
        }
    }
    return 0;
}


/* Geometric choke-point accounting.  A fast piece's geometric mask ignores
 * occupancy; its actual mask stops at the first occupied square.  The missing
 * squares are routes suppressed by blockers.  Counts are per-piece (not a union),
 * so two independent blocked lines remain two choke points. */
static uint64_t sqbit(int sq) { return UINT64_C(1) << sq; }
static int pop64(uint64_t x) { return __builtin_popcountll(x); }

static void fast_masks(const Pos *p, int from, uint64_t *geometric, uint64_t *actual) {
    int pc = p->sq[from], t = PTYPE(pc), r = from >> 3, f = from & 7;
    uint64_t g = 0, a = 0;
    if (t == KNIGHT) {
        static const int dr[8]={2,2,-2,-2,1,1,-1,-1}, df[8]={1,-1,1,-1,2,-2,2,-2};
        for (int i=0;i<8;i++) { int rr=r+dr[i], ff=f+df[i]; if(rr>=0&&rr<8&&ff>=0&&ff<8) g|=sqbit(rr*8+ff); }
        a = g;
    } else if (t == BISHOP || t == ROOK || t == QUEEN) {
        static const int dr[8]={1,1,-1,-1,1,-1,0,0}, df[8]={1,-1,1,-1,0,0,1,-1};
        for (int d=0;d<8;d++) {
            if ((d<4 && t==ROOK) || (d>=4 && t==BISHOP)) continue;
            int rr=r+dr[d], ff=f+df[d], blocked=0;
            while(rr>=0&&rr<8&&ff>=0&&ff<8) {
                int sq=rr*8+ff; g|=sqbit(sq);
                if (!blocked) { a|=sqbit(sq); if(p->sq[sq]) blocked=1; }
                rr+=dr[d]; ff+=df[d];
            }
        }
    }
    *geometric=g; *actual=a;
}

int piece_choke_points(const Pos *p, int sq) {
    if (!p || sq < 0 || sq >= 64) return 0;
    int pc = p->sq[sq], t = PTYPE(pc);
    if (!pc || t < KNIGHT || t > QUEEN) return 0;
    uint64_t g, a;
    fast_masks(p, sq, &g, &a);
    return pop64(g & ~a);
}

int fast_choke_points(const Pos *p, int color) {
    int total=0;
    for(int sq=0;sq<64;sq++) {
        int pc=p->sq[sq], t=PTYPE(pc);
        if(!pc || PCOL(pc)!=color || t<KNIGHT || t>QUEEN) continue;
        uint64_t g,a; fast_masks(p,sq,&g,&a);
        total += pop64(g & ~a);
    }
    return total;
}

int is_king_pawn_endgame(const Pos *p) {
    int kings=0;
    for(int sq=0;sq<64;sq++) if(p->sq[sq]) {
        int t=PTYPE(p->sq[sq]);
        if(t==KING) kings++;
        else if(t!=PAWN) return 0;
    }
    return kings==2;
}

/* Slow geometry is deliberately dormant until only kings and pawns remain.
 * Pawn forward routes and king-neighbour routes blocked by occupied squares
 * are counted; pawn diagonals are attack vectors, not movement choke points. */
int slow_choke_points(const Pos *p, int color) {
    if(!is_king_pawn_endgame(p)) return 0;
    int total=0, dir=color==WHITE?1:-1;
    for(int sq=0;sq<64;sq++) {
        int pc=p->sq[sq]; if(!pc || PCOL(pc)!=color) continue;
        int t=PTYPE(pc), r=sq>>3, f=sq&7;
        if(t==PAWN) {
            int rr=r+dir;
            if(rr>=0&&rr<8) {
                int one=rr*8+f;
                if(p->sq[one]) total++;
                else if((color==WHITE?r==1:r==6) && p->sq[(r+2*dir)*8+f]) total++;
            }
        } else if(t==KING) {
            for(int dr=-1;dr<=1;dr++) for(int df=-1;df<=1;df++) if(dr||df) {
                int rr=r+dr, ff=f+df;
                if(rr>=0&&rr<8&&ff>=0&&ff<8 && p->sq[rr*8+ff] && PCOL(p->sq[rr*8+ff])==color) total++;
            }
        }
    }
    return total;
}

int in_check(const Pos *p, int color) {
    for (int s = 0; s < 64; s++)
        if (p->sq[s] == (KING | (color << 3))) return attacked(p, s, color ^ 1);
    return 0;
}

static int add_pawn_move(Move *o, int n, int from, int to, int promo_rank) {
    if (promo_rank) {
        for (int pr = QUEEN; pr >= KNIGHT; pr--) o[n++] = MV(from, to, pr);
    } else o[n++] = MV(from, to, 0);
    return n;
}

static int gen_pseudo(const Pos *p, Move *o) {
    int n = 0, s = p->side, dir = s == WHITE ? 1 : -1;
    int startr = s == WHITE ? 1 : 6, promr = s == WHITE ? 6 : 1;
    for (int sq = 0; sq < 64; sq++) {
        int pc = p->sq[sq];
        if (!pc || PCOL(pc) != s) continue;
        int t = PTYPE(pc), r = sq >> 3, f = sq & 7;
        if (t == PAWN) {
            int to = sq + 8 * dir;
            if (!p->sq[to]) {
                n = add_pawn_move(o, n, sq, to, r == promr);
                if (r == startr && !p->sq[sq + 16 * dir]) o[n++] = MV(sq, sq + 16 * dir, 0);
            }
            for (int df = -1; df <= 1; df += 2) {
                int tf = f + df;
                if (tf < 0 || tf > 7) continue;
                to = (r + dir) * 8 + tf;
                if (p->sq[to] && PCOL(p->sq[to]) != s) n = add_pawn_move(o, n, sq, to, r == promr);
                else if (!p->sq[to] && to == p->ep) o[n++] = MV(sq, to, 0);
            }
        } else if (t == KNIGHT || t == KING) {
            const int *dr = t == KNIGHT ? NDR : KDR, *df = t == KNIGHT ? NDF : KDF;
            for (int i = 0; i < 8; i++) {
                int nr = r + dr[i], nf = f + df[i];
                if (nr < 0 || nr > 7 || nf < 0 || nf > 7) continue;
                int tp = p->sq[nr * 8 + nf];
                if (!tp || PCOL(tp) != s) o[n++] = MV(sq, nr * 8 + nf, 0);
            }
        } else {
            int d0 = t == ROOK ? 4 : 0, d1 = t == BISHOP ? 4 : 8;
            for (int d = d0; d < d1; d++) {
                int nr = r + DDR[d], nf = f + DDF[d];
                while (nr >= 0 && nr < 8 && nf >= 0 && nf < 8) {
                    int tp = p->sq[nr * 8 + nf];
                    if (!tp) o[n++] = MV(sq, nr * 8 + nf, 0);
                    else { if (PCOL(tp) != s) o[n++] = MV(sq, nr * 8 + nf, 0); break; }
                    nr += DDR[d]; nf += DDF[d];
                }
            }
        }
    }
    /* castling */
    int b = s == WHITE ? 0 : 56, K = KING | (s << 3), R = ROOK | (s << 3), op = s ^ 1;
    if (p->sq[b + 4] == K && !attacked(p, b + 4, op)) {
        if ((p->castle & (s == WHITE ? 1 : 4)) && p->sq[b + 7] == R && !p->sq[b + 5] && !p->sq[b + 6] &&
            !attacked(p, b + 5, op) && !attacked(p, b + 6, op)) o[n++] = MV(b + 4, b + 6, 0);
        if ((p->castle & (s == WHITE ? 2 : 8)) && p->sq[b] == R && !p->sq[b + 1] && !p->sq[b + 2] &&
            !p->sq[b + 3] && !attacked(p, b + 3, op) && !attacked(p, b + 2, op)) o[n++] = MV(b + 4, b + 2, 0);
    }
    return n;
}

Pos make_move(const Pos *p, Move m) {
    Pos n = *p;
    int from = MFROM(m), to = MTO(m), promo = MPROMO(m), s = p->side;
    int pc = n.sq[from], t = PTYPE(pc), cap = n.sq[to];
    n.ep = -1;
    if (t == PAWN) {
        if (!cap && (from & 7) != (to & 7)) { n.sq[to + (s == WHITE ? -8 : 8)] = 0; cap = 1; }
        if (abs(to - from) == 16) n.ep = (from + to) / 2;
    }
    n.sq[to] = promo ? (uint8_t)(promo | (s << 3)) : (uint8_t)pc;
    n.sq[from] = 0;
    if (t == KING && abs(to - from) == 2) {
        if (to > from) { n.sq[to - 1] = n.sq[to + 1]; n.sq[to + 1] = 0; }
        else           { n.sq[to + 1] = n.sq[to - 2]; n.sq[to - 2] = 0; }
    }
    int sqs[2] = {from, to};
    for (int i = 0; i < 2; i++) switch (sqs[i]) {
        case 4: n.castle &= ~3; break;   case 0: n.castle &= ~2; break;  case 7: n.castle &= ~1; break;
        case 60: n.castle &= ~12; break; case 56: n.castle &= ~8; break; case 63: n.castle &= ~4; break;
    }
    n.half = (t == PAWN || cap) ? 0 : n.half + 1;
    if (s == BLACK) n.full++;
    n.side = s ^ 1;
    return n;
}

int gen_legal(const Pos *p, Move *out) {
    Move tmp[256];
    int n = gen_pseudo(p, tmp), k = 0;
    for (int i = 0; i < n; i++) {
        Pos q = make_move(p, tmp[i]);
        if (!in_check(&q, p->side)) out[k++] = tmp[i];
    }
    return k;
}

int pos_from_fen(Pos *p, const char *fen) {
    memset(p, 0, sizeof *p);
    p->ep = -1; p->full = 1;
    int r = 7, f = 0;
    const char *c = fen;
    for (; *c && *c != ' '; c++) {
        if (*c == '/') { r--; f = 0; }
        else if (isdigit((unsigned char)*c)) f += *c - '0';
        else {
            const char *pcs = "pnbrqk"; const char *x = strchr(pcs, tolower((unsigned char)*c));
            if (!x || r < 0 || f > 7) return 0;
            p->sq[r * 8 + f++] = (uint8_t)((x - pcs + 1) | (isupper((unsigned char)*c) ? 0 : 8));
        }
    }
    if (*c != ' ') return 0;
    c++;
    p->side = (*c == 'b') ? BLACK : WHITE;
    c++; if (*c == ' ') c++;
    for (; *c && *c != ' '; c++) switch (*c) { case 'K': p->castle |= 1; break; case 'Q': p->castle |= 2; break;
                                                case 'k': p->castle |= 4; break; case 'q': p->castle |= 8; break; }
    if (*c == ' ') c++;
    if (*c && *c != '-') { p->ep = (c[1] - '1') * 8 + (c[0] - 'a'); c += 2; } else if (*c) c++;
    int h = 0, fm = 1;
    if (sscanf(c, " %d %d", &h, &fm) >= 1) { p->half = h; p->full = fm > 0 ? fm : 1; }
    return 1;
}

void pos_to_fen(const Pos *p, char *o) {
    const char *sym = " PNBRQK";
    for (int r = 7; r >= 0; r--) {
        int e = 0;
        for (int f = 0; f < 8; f++) {
            int pc = p->sq[r * 8 + f];
            if (!pc) { e++; continue; }
            if (e) { *o++ = '0' + e; e = 0; }
            char ch = sym[PTYPE(pc)]; *o++ = PCOL(pc) ? tolower(ch) : ch;
        }
        if (e) *o++ = '0' + e;
        if (r) *o++ = '/';
    }
    o += sprintf(o, " %c ", p->side ? 'b' : 'w');
    if (!p->castle) *o++ = '-';
    else { if (p->castle & 1) *o++ = 'K'; if (p->castle & 2) *o++ = 'Q'; if (p->castle & 4) *o++ = 'k'; if (p->castle & 8) *o++ = 'q'; }
    if (p->ep >= 0) sprintf(o, " %c%c %d %d", 'a' + (p->ep & 7), '1' + (p->ep >> 3), p->half, p->full);
    else sprintf(o, " - %d %d", p->half, p->full);
}

void move_to_str(Move m, char *b) {
    b[0] = 'a' + (MFROM(m) & 7); b[1] = '1' + (MFROM(m) >> 3);
    b[2] = 'a' + (MTO(m) & 7);   b[3] = '1' + (MTO(m) >> 3);
    int pr = MPROMO(m);
    if (pr) { b[4] = "  nbrq"[pr]; b[5] = 0; } else b[4] = 0;
}

Move str_to_move(const Pos *p, const char *s) {
    if (s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8' ||
        s[2] < 'a' || s[2] > 'h' || s[3] < '1' || s[3] > '8') return 0;
    int pr = 0;
    if (s[4]) {
        switch (s[4] | 32) {
            case 'n': pr = 2; break; case 'b': pr = 3; break;
            case 'r': pr = 4; break; case 'q': pr = 5; break;
            default: return 0;
        }
        if (s[5]) return 0;
    }
    Move m = MV((s[1] - '1') * 8 + (s[0] - 'a'), (s[3] - '1') * 8 + (s[2] - 'a'), pr);
    Move l[256]; int n = gen_pseudo(p, l);
    for (int i = 0; i < n; i++) if (l[i] == m) {
        Pos q = make_move(p, m);
        return in_check(&q, p->side) ? 0 : m;
    }
    return 0;
}

uint64_t pos_hash(const Pos *p) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < 64; i++) { h ^= p->sq[i]; h *= 1099511628211ULL; }
    h ^= (uint64_t)(p->side + 2 * p->castle + 32 * (p->ep + 1)); h *= 1099511628211ULL;
    return h;
}

uint64_t perft(const Pos *p, int depth) {
    Move l[256]; int n = gen_legal(p, l);
    if (depth <= 1) return depth == 1 ? (uint64_t)n : 1;
    uint64_t t = 0;
    for (int i = 0; i < n; i++) { Pos q = make_move(p, l[i]); t += perft(&q, depth - 1); }
    return t;
}
