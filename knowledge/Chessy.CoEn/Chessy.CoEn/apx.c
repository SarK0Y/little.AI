#define main chessy_main
#include "chessy.c"
#undef main
int main(void) {
    const char *f = "r1bq1rk1/pp2ppbp/2np1np1/2p5/4P3/2PP1NP1/PP1N1PBP/R1BQ1RK1 w - - 0 9";
    Pos p; pos_from_fen(&p, f);
    Move l[256]; int n = gen_legal(&p, l);
    printf("us=WHITE. AP = own_choke - opp_choke\n");
    printf("all: white_choke=%d black_choke=%d\n", fast_choke_points(&p, WHITE), fast_choke_points(&p, BLACK));
    for (int k = 0; k < n && k < 6; k++) { char b[8]; move_to_str(l[k], b);
        Pos q = make_move(&p, l[k]); int pkt = 0;
        long long v = assault_potential(&q, WHITE, &pkt);
        printf("  %s -> AP=%lld (white_choke=%d black=%d) pkt=%d\n", b, v,
               fast_choke_points(&q, WHITE), fast_choke_points(&q, BLACK), pkt); }
    return 0;
}
