/* SaarOS Games: Snake, Chess (you are white) and Mines. Original code. */
#include "lib.h"
#include "chess.h"
#include "game_assets.h"
#define W 440
#define H 504
#define OX 20
#define OY 60
enum { MENU, SNAKE, CHESS, MINES };
static int mode, over, score;
static unsigned seed = 1;
static int rnd(int n) { seed = seed * 1103515245u + 12345u; return (int)((seed >> 16) % (unsigned)n); }
static void label(int x, int y, const char *s, int num) { char b[64]; int i = put_str(b, 0, s); if (num >= 0) put_num(b, i, num); draw_text(x, y, b, RGB(240, 240, 245), 0); }

/* snake: 20x20 cells */
static short body[400]; static int len, dir, turn, food;
static void place_food(void) { for (;;) { food = rnd(400); int i = 0; while (i < len && body[i] != food) i++; if (i == len) return; } }
static void snake_new(void) { len = 3; body[0] = 210; body[1] = 209; body[2] = 208; dir = turn = 1; score = over = 0; place_food(); }
static void snake_step(void) {
    static const int dx[4] = {0,1,0,-1}, dy[4] = {-1,0,1,0};
    dir = turn;
    int x = body[0] % 20 + dx[dir], y = body[0] / 20 + dy[dir], c = y * 20 + x, eat = c == food;
    if (x < 0 || x > 19 || y < 0 || y > 19) { over = 1; return; }
    for (int i = 0; i < len - !eat; i++) if (body[i] == c) { over = 1; return; }
    if (eat) { len++; score++; }
    for (int i = len - 1; i > 0; i--) body[i] = body[i - 1];
    body[0] = (short)c;
    if (eat && len < 400) place_food();
}

/* chess */
static pos_t pos; static int sel = -1;
static void chess_status(void) {
    move_t m[220];
    if (ch_moves(&pos, m)) return;
    for (int i = 0; i < 64; i++) if (pos.b[i] == 6 * pos.side) over = ch_attacked(&pos, i, -pos.side) ? (pos.side > 0 ? 2 : 3) : 1;
}
static void draw(void);
static const unsigned *const pc[2][6] = { { img_wP, img_wN, img_wB, img_wR, img_wQ, img_wK }, { img_bP, img_bN, img_bB, img_bR, img_bQ, img_bK } };
static int last_from, last_to;
static void chess_click(int sq) {
    move_t m[220]; int n = ch_moves(&pos, m);
    for (int i = 0; i < n; i++) if (m[i].from == sel && m[i].to == sq) {
        ch_make(&pos, m[i]); last_from = sel; last_to = sq; sel = -1; chess_status(); draw();
        if (!over) { move_t b = ch_best(&pos); ch_make(&pos, b); last_from = b.from; last_to = b.to; chess_status(); }
        return;
    }
    sel = pos.b[sq] > 0 ? sq : -1;
}

/* mines: 10x10, 12 mines */
static unsigned char mine[100], open_[100], flag[100]; static int placed, flagging, left;
static void mines_new(void) { for (int i = 0; i < 100; i++) mine[i] = open_[i] = flag[i] = 0; placed = flagging = over = 0; left = 88; }
static int near(int c) { int n = 0; for (int i = 0; i < 8; i++) { int r = c / 10 + DR[i][0], f = c % 10 + DR[i][1]; if (r >= 0 && r < 10 && f >= 0 && f < 10) n += mine[r * 10 + f]; } return n; }
static void reveal(int c) {
    if (open_[c] || flag[c]) return;
    open_[c] = 1;
    if (mine[c]) { over = 2; return; }
    if (!--left) over = 3;
    if (!near(c)) for (int i = 0; i < 8; i++) { int r = c / 10 + DR[i][0], f = c % 10 + DR[i][1]; if (r >= 0 && r < 10 && f >= 0 && f < 10) reveal(r * 10 + f); }
}
static void mines_click(int c) {
    if (flagging) { if (!open_[c]) flag[c] ^= 1; return; }
    if (!placed) { for (int k = 0; k < 12;) { int m = rnd(100); if (m != c && !mine[m]) { mine[m] = 1; k++; } } placed = 1; }
    reveal(c);
}

static void text(int x, int y, const char *s, int num, unsigned col) { char b[64]; int i = put_str(b, 0, s); if (num >= 0) put_num(b, i, num); draw_text(x, y, b, col, 0); }

static void draw_menu(void) {
    static const char *g[3] = { "1  Snake", "2  Chess", "3  Mines" };
    static const unsigned col[3] = { RGB(46, 125, 68), RGB(122, 82, 50), RGB(32, 116, 150) };
    const unsigned *const ic[3] = { img_snake, img_wN, img_crab }; const int sz[3] = { 48, 44, 40 };
    fill_rect(0, 0, W, H, RGB(20, 20, 28));
    label(OX, 20, "SaarOS Games", -1);
    for (int i = 0; i < 3; i++) {
        int y = 80 + i * 70;
        fill_round(OX, y, 400, 58, 14, col[i]);
        blit_argb(OX + 14, y + (58 - sz[i]) / 2, sz[i], sz[i], ic[i]);
        label(OX + 80, y + 20, g[i], -1);
    }
}

/* meadow: checkered grass, flowers, snake with a head that faces where it goes */
static void draw_snake(void) {
    fill_rect(0, 0, W, H, RGB(28, 74, 42));
    text(OX, 8, "Esc menu   R restart", -1, RGB(190, 230, 190));
    text(OX, 32, over ? "Game over. Score " : "Arrows move. Score ", score, RGB(255, 255, 255));
    fill_round(OX - 6, OY - 6, 412, 412, 8, RGB(130, 90, 50));
    for (int i = 0; i < 400; i++) fill_rect(OX + i % 20 * 20, OY + i / 20 * 20, 20, 20, (i / 20 + i % 20) & 1 ? RGB(150, 205, 90) : RGB(166, 218, 102));
    for (int i = 0; i < 7; i++) { static const short at[7] = { 23, 57, 131, 188, 262, 309, 374 }; blit_argb(OX + at[i] % 20 * 20 + 2, OY + at[i] / 20 * 20 + 2, 16, 16, img_flower); }
    blit_argb(OX + food % 20 * 20 + 1, OY + food / 20 * 20 + 1, 18, 18, img_apple);
    for (int i = len - 1; i >= 0; i--)
        fill_round(OX + body[i] % 20 * 20 + 1, OY + body[i] / 20 * 20 + 1, 18, 18, 9, i == 0 ? RGB(30, 90, 160) : i & 1 ? RGB(52, 130, 210) : RGB(80, 160, 235));
    int hx = OX + body[0] % 20 * 20, hy = OY + body[0] / 20 * 20;
    for (int k = 0; k < 2; k++) {
        int ex = dir == 1 ? 12 : dir == 3 ? 4 : 4 + k * 8, ey = dir == 2 ? 12 : dir == 0 ? 4 : 4 + k * 8;
        fill_round(hx + ex - 1, hy + ey - 1, 6, 6, 3, RGB(255, 255, 255));
        fill_round(hx + ex + 1, hy + ey + 1, 3, 3, 1, RGB(0, 0, 0));
    }
}

/* wooden board: coordinates, last move, legal-move dots */
static void draw_chess(void) {
    fill_rect(0, 0, W, H, RGB(58, 38, 26));
    text(OX, 8, "Esc menu   R restart", -1, RGB(215, 185, 150));
    text(OX, 32, over == 1 ? "Stalemate" : over == 2 ? "Checkmate: computer wins" : over == 3 ? "Checkmate: you win" : pos.side > 0 ? "Your move (white)" : "Computer thinking...", -1, RGB(255, 240, 215));
    fill_round(OX - 6, OY - 6, 412, 412, 6, RGB(105, 66, 38));
    move_t m[220]; int n = sel >= 0 ? ch_moves(&pos, m) : 0;
    for (int i = 0; i < 64; i++) {
        int x = OX + i % 8 * 50, y = OY + i / 8 * 50, v = pos.b[i], dark = (i / 8 + i % 8) & 1;
        fill_rect(x, y, 50, 50, i == sel ? RGB(235, 195, 80) : i == last_from || i == last_to ? (dark ? RGB(190, 150, 70) : RGB(240, 215, 130)) : dark ? RGB(166, 112, 70) : RGB(238, 214, 175));
        if (v) blit_argb(x + 3, y + 3, 44, 44, pc[v < 0][(v > 0 ? v : -v) - 1]);
        for (int k = 0; k < n; k++) if (m[k].from == sel && m[k].to == i) fill_round(x + 19, y + 19, 12, 12, 6, RGB(60, 120, 60));
    }
    for (int i = 0; i < 8; i++) { char f[2] = { (char)('a' + i), 0 }; draw_text(OX + i * 50 + 22, OY + 410, f, RGB(215, 185, 150), 0); text(3, OY + i * 50 + 18, "", 8 - i, RGB(215, 185, 150)); }
}

/* beach: hidden tiles are water, opened tiles are sand, numbers coloured by danger */
static void draw_mines(void) {
    static const unsigned num[9] = { 0, RGB(30, 90, 200), RGB(30, 130, 50), RGB(200, 40, 40), RGB(110, 40, 160), RGB(150, 60, 20), RGB(0, 120, 120), RGB(40, 40, 40), RGB(90, 90, 90) };
    fill_rect(0, 0, W, H, RGB(14, 62, 90));
    text(OX, 8, "Esc menu   R restart", -1, RGB(170, 220, 235));
    text(OX, 32, over == 2 ? "Boom. R to retry" : over == 3 ? "Cleared, you win" : flagging ? "FLAG mode (F to open)" : "Open mode (F to flag)", -1, RGB(255, 255, 255));
    for (int i = 0; i < 100; i++) {
        int x = OX + i % 10 * 40, y = OY + i / 10 * 40, show = open_[i] || (over == 2 && mine[i]);
        fill_round(x + 1, y + 1, 38, 38, 9, !show ? RGB(40, 160, 200) : mine[i] ? RGB(230, 100, 80) : RGB(238, 214, 160));
        if (!show) fill_round(x + 7, y + 8, 18, 4, 2, RGB(130, 210, 235));
        if (show && mine[i]) blit_argb(x + 6, y + 6, 28, 28, img_bomb);
        else if (show && near(i)) text(x + 15, y + 11, "", near(i), num[near(i)]);
        else if (show && i % 17 == 4) blit_argb(x + 6, y + 6, 28, 28, img_shell);
        if (!show && flag[i]) blit_argb(x + 6, y + 6, 28, 28, img_flag);
    }
}
static void draw(void) { if (mode == MENU) draw_menu(); else if (mode == SNAKE) draw_snake(); else if (mode == CHESS) draw_chess(); else draw_mines(); }
static void start(int g) { mode = g; sel = -1; over = 0; if (g == SNAKE) snake_new(); if (g == CHESS) { ch_init(&pos); last_from = last_to = -1; } if (g == MINES) mines_new(); }

int main(void) {
    if (win_create(W, H, "Games") < 0) return 1;
    mode = MENU; seed = ticks() | 1; draw();
    unsigned last = ticks();
    for (;;) {
        event_t e; e.type = 0;
        get_event(&e, mode != SNAKE || over);
        int dirty = 0;
        if (e.type == EV_CLOSE) return 0;
        if (e.type == EV_KEY) {
            int k = e.a & 255; dirty = 1;
            if (k == 27) mode = MENU;
            else if (mode == MENU && k >= '1' && k <= '3') start(k - '0');
            else if (k == 'r' && mode != MENU) start(mode);
            else if (k == 'f' && mode == MINES) flagging ^= 1;
            else if (mode == SNAKE) {
                int d = k == 0x82 ? 0 : k == 0x81 ? 1 : k == 0x83 ? 2 : k == 0x80 ? 3 : -1;
                if (d >= 0 && (d ^ dir) != 2) turn = d;
            }
        } else if (e.type == EV_MOUSE_DOWN) {
            int x = e.a - OX, y = e.b - OY; dirty = 1;
            if (mode == MENU) { int i = (e.b - 80) / 70; if (e.b >= 80 && i < 3) start(i + 1); }
            else if (mode == CHESS && !over && x >= 0 && x < 400 && y >= 0 && y < 400) chess_click(y / 50 * 8 + x / 50);
            else if (mode == MINES && !over && x >= 0 && x < 400 && y >= 0 && y < 400) mines_click(y / 40 * 10 + x / 40);
        }
        if (e.type == EV_MOUSE_RIGHT && mode == MINES && !over) {   /* right click: flag */
            int x = e.a - OX, y = e.b - OY;
            if (x >= 0 && x < 400 && y >= 0 && y < 400 && !open_[y / 40 * 10 + x / 40]) { flag[y / 40 * 10 + x / 40] ^= 1; dirty = 1; }
        }
        if (mode == SNAKE && !over) {
            if (ticks() - last >= 14) { snake_step(); last = ticks(); dirty = 1; }
            sleep_ms(10);
        }
        if (dirty) draw();
    }
}
