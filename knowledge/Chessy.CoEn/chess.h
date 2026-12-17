/* chess.h - minimal chess core: board, legal move generation, perft. */
#ifndef CHESS_H
#define CHESS_H
#include <stdint.h>

enum { WHITE = 0, BLACK = 1 };
enum { EMPTY = 0, PAWN = 1, KNIGHT = 2, BISHOP = 3, ROOK = 4, QUEEN = 5, KING = 6 };

typedef uint16_t Move;                       /* from | to<<6 | promo<<12 (0 or 2..5) */
#define MV(f, t, pr) ((Move)((f) | ((t) << 6) | ((pr) << 12)))
#define MFROM(m)  ((m) & 63)
#define MTO(m)    (((m) >> 6) & 63)
#define MPROMO(m) (((m) >> 12) & 7)
#define PTYPE(pc) ((pc) & 7)
#define PCOL(pc)  ((pc) >> 3)                /* piece = type | color<<3 */

typedef struct {
    uint8_t sq[64];                          /* a1=0 .. h1=7 .. a8=56 .. h8=63 */
    int side;                                /* side to move */
    int castle;                              /* 1 WK, 2 WQ, 4 BK, 8 BQ */
    int ep;                                  /* square a pawn can capture onto, or -1 */
    int half, full;
} Pos;

#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

int      pos_from_fen(Pos *p, const char *fen);
void     pos_to_fen(const Pos *p, char *out);
int      attacked(const Pos *p, int sq, int by);
int      piece_choke_points(const Pos *p, int sq); /* blocked geometric destinations for one fast piece */
int      fast_choke_points(const Pos *p, int color);
int      slow_choke_points(const Pos *p, int color);
int      is_king_pawn_endgame(const Pos *p);
int      in_check(const Pos *p, int color);
int      gen_legal(const Pos *p, Move *out);       /* returns count */
Pos      make_move(const Pos *p, Move m);
void     move_to_str(Move m, char *buf);
Move     str_to_move(const Pos *p, const char *s); /* 0 if not legal */
uint64_t pos_hash(const Pos *p);
uint64_t perft(const Pos *p, int depth);
#endif
