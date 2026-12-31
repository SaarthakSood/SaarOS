/* Drives the games' own input loop and logic with scripted events (drawing is stubbed). */
#include "lib.h"
#define main game_main
#include "../user/games.c"
#undef main
static int fail;
#define OK(c, n) do { printf("%s %s\n", (c) ? "PASS" : "FAIL", n); if (!(c)) fail = 1; } while (0)
static void reset(void) { qn = qi = 0; }
static void key(int k) { Q[qn++] = (event_t){ EV_KEY, k, 0 }; }
static void click(int x, int y) { Q[qn++] = (event_t){ EV_MOUSE_DOWN, x, y }; }
static void sq(int i) { click(OX + i % 8 * 50 + 5, OY + i / 8 * 50 + 5); }
static void tile(int i) { click(OX + i % 10 * 40 + 5, OY + i / 10 * 40 + 5); }
int main(void) {
    /* menu */
    reset(); click(100, 100); game_main(); OK(mode == SNAKE, "menu click opens Snake");
    reset(); key('2'); game_main(); OK(mode == CHESS, "key 2 opens Chess");
    reset(); key('3'); key(27); game_main(); OK(mode == MENU, "Esc returns to menu");
    /* snake */
    start(SNAKE); food = 0; snake_step(); OK(body[0] == 211, "snake moves right");
    start(SNAKE); food = 211; snake_step(); OK(len == 4 && score == 1 && !over, "eating grows and scores");
    start(SNAKE); food = 0; for (int i = 0; i < 20 && !over; i++) snake_step(); OK(over, "wall ends game");
    reset(); mode = SNAKE; snake_new(); key(0x80); game_main(); OK(turn == 1, "reverse direction ignored");
    reset(); key('1'); key(0x82); game_main(); OK(turn == 0, "up arrow turns");
    start(SNAKE); len = 5; body[0] = 42; body[1] = 43; body[2] = 63; body[3] = 62; body[4] = 61; dir = turn = 2; food = 0; snake_step(); OK(over, "biting itself ends game");
    reset(); key('2'); sq(52); sq(36); key('r'); game_main(); OK(pos.b[52] == 1 && !pos.b[36], "R restarts");
    /* chess */
    reset(); key('2'); sq(52); sq(36); game_main(); OK(pos.b[36] == 1 && !pos.b[52] && pos.side == 1, "pawn e4, computer replies");
    reset(); key('2'); sq(52); sq(28); game_main(); OK(pos.b[52] == 1 && pos.side == 1, "illegal move ignored");
    start(CHESS); for (int i = 0; i < 64; i++) pos.b[i] = 0; pos.castle = 0; pos.b[0] = -6; pos.b[17] = 6; pos.b[15] = 5;
    chess_click(15); chess_click(9); OK(over == 3, "checkmate detected (you win)");
    start(CHESS); for (int i = 0; i < 64; i++) pos.b[i] = 0; pos.castle = 0; pos.b[0] = -6; pos.b[17] = 5; pos.b[63] = 6; pos.side = -1; chess_status(); OK(over == 1, "stalemate detected");
    start(CHESS); pos.b[61] = pos.b[62] = 0; chess_click(60); chess_click(62); OK(pos.b[61] == 4, "castling moves the rook");
    /* mines */
    int safe = 1, count = 1;
    for (int s = 1; s <= 2000; s++) { seed = s; start(MINES); mines_click(s % 100); int n = 0; for (int i = 0; i < 100; i++) n += mine[i]; if (over == 2) safe = 0; if (n != 12) count = 0; }
    OK(safe, "first click safe (2000 seeds)"); OK(count, "always 12 mines");
    reset(); key('3'); key('f'); tile(5); game_main(); OK(flag[5] && !placed, "F + click flags");
    reset(); key('3'); Q[qn++] = (event_t){ EV_MOUSE_RIGHT, OX + 205, OY + 5 }; game_main(); OK(flag[5] && !placed, "right click flags");
    start(MINES); mines_click(0); for (int i = 0; i < 100; i++) if (!mine[i]) reveal(i); OK(over == 3, "opening all safe tiles wins");
    start(MINES); mines_click(0); for (int i = 0; i < 100; i++) if (mine[i]) { mines_click(i); break; } OK(over == 2, "mine loses");
    return fail;
}
