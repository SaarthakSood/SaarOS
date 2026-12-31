#include <stdio.h>
#include "chess.h"
static long perft(const pos_t *p, int d) { move_t m[220]; int n = ch_moves(p, m); if (d == 1) return n; long t = 0; for (int i = 0; i < n; i++) { pos_t q = *p; ch_make(&q, m[i]); t += perft(&q, d - 1); } return t; }
int main(void) { pos_t p; ch_init(&p); long a = perft(&p, 3), b = perft(&p, 4); printf("perft3=%ld perft4=%ld\n", a, b); return !(a == 8902 && b == 197281); }
