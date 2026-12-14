#include "chess.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    Pos p; int d = argc > 1 ? atoi(argv[1]) : 4;
    if (!pos_from_fen(&p, argc > 2 ? argv[2] : START_FEN)) { puts("bad fen"); return 1; }
    printf("%llu\n", (unsigned long long)perft(&p, d));
    return 0;
}
