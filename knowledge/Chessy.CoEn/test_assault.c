#include "chess.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    Pos p;
    assert(pos_from_fen(&p, START_FEN));
    assert(fast_choke_points(&p, WHITE) > 0);
    assert(fast_choke_points(&p, BLACK) > 0);
    assert(!is_king_pawn_endgame(&p));

    /* Per-piece mobility metric: a pawn in front of the rook blocks the
       six squares behind it on the a-file. */
    assert(pos_from_fen(&p, "7k/8/8/8/8/8/P7/R6K w - - 0 1"));
    assert(piece_choke_points(&p, 0) == 6);
    Pos opened = make_move(&p, str_to_move(&p, "a2a4"));
    assert(piece_choke_points(&opened, 0) == 4);
    assert(slow_choke_points(&p, WHITE) == 0);

    assert(pos_from_fen(&p, "4k3/8/8/8/8/4p3/4P3/4K3 w - - 0 1"));
    assert(is_king_pawn_endgame(&p));
    assert(fast_choke_points(&p, WHITE) == 0);
    assert(fast_choke_points(&p, BLACK) == 0);
    assert(slow_choke_points(&p, WHITE) > 0);
    assert(slow_choke_points(&p, BLACK) > 0);

    assert(pos_from_fen(&p, "4k3/8/8/8/8/4p3/4P3/3NK3 w - - 0 1"));
    assert(!is_king_pawn_endgame(&p));
    assert(slow_choke_points(&p, WHITE) == 0);
    puts("Assault Potential geometric choke-point tests passed");
    return 0;
}
