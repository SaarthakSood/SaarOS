#pragma once
/* Small chess rules + alpha-beta opponent. Pieces: 1 P, 2 N, 3 B, 4 R, 5 Q, 6 K; white > 0. Promotion is always a queen.
 * No repetition or 50-move rule. */
typedef struct { signed char b[64]; unsigned char castle; signed char ep, side; } pos_t;
typedef struct { unsigned char from, to; } move_t;
static const int KN[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
static const int DR[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
static void ch_init(pos_t *p) {
    static const signed char back[8] = {4,2,3,5,6,3,2,4};
    for (int i = 0; i < 64; i++) p->b[i] = 0;
    for (int f = 0; f < 8; f++) { p->b[f] = -back[f]; p->b[8 + f] = -1; p->b[48 + f] = 1; p->b[56 + f] = back[f]; }
    p->castle = 15; p->ep = -1; p->side = 1;
}
static int ch_at(const pos_t *p, int r, int f) { return (r < 0 || r > 7 || f < 0 || f > 7) ? 99 : p->b[r * 8 + f]; }
static int ch_attacked(const pos_t *p, int sq, int by) {
    int r = sq / 8, f = sq % 8;
    if (ch_at(p, r + by, f - 1) == by || ch_at(p, r + by, f + 1) == by) return 1;
    for (int i = 0; i < 8; i++) {
        if (ch_at(p, r + KN[i][0], f + KN[i][1]) == 2 * by || ch_at(p, r + DR[i][0], f + DR[i][1]) == 6 * by) return 1;
        for (int k = 1; k < 8; k++) {
            int v = ch_at(p, r + DR[i][0] * k, f + DR[i][1] * k);
            if (!v) continue;
            if (v == 5 * by || v == (i < 4 ? 4 : 3) * by) return 1;
            break;
        }
    }
    return 0;
}
static void ch_make(pos_t *p, move_t m) {
    int v = p->b[m.from], s = p->side, t = v * s;
    if (t == 1 && m.to == p->ep) p->b[m.to + 8 * s] = 0;
    p->b[m.to] = (signed char)(t == 1 && (m.to < 8 || m.to >= 56) ? 5 * s : v); p->b[m.from] = 0;
    if (t == 6 && m.to - m.from == 2) { p->b[m.from + 1] = p->b[m.from + 3]; p->b[m.from + 3] = 0; }
    if (t == 6 && m.from - m.to == 2) { p->b[m.from - 1] = p->b[m.from - 4]; p->b[m.from - 4] = 0; }
    p->ep = (signed char)(t == 1 && (m.from - m.to == 16 || m.to - m.from == 16) ? (m.from + m.to) / 2 : -1);
    if (t == 6) p->castle &= s > 0 ? ~3 : ~12;
    static const int rook[4] = {63, 56, 7, 0};
    for (int i = 0; i < 4; i++) if (m.from == rook[i] || m.to == rook[i]) p->castle &= ~(1 << i);
    p->side = (signed char)-s;
}
static void ch_add(const pos_t *p, move_t *out, int *n, int from, int to) {   /* keep only moves that leave our king safe */
    pos_t q = *p; move_t m = { (unsigned char)from, (unsigned char)to };
    ch_make(&q, m);
    for (int i = 0; i < 64; i++) if (q.b[i] == 6 * p->side) { if (!ch_attacked(&q, i, -p->side)) out[(*n)++] = m; return; }
}
static int ch_moves(const pos_t *p, move_t *out) {
    int n = 0, s = p->side;
    for (int sq = 0; sq < 64; sq++) {
        int t = p->b[sq] * s, r = sq / 8, f = sq % 8;
        if (t <= 0) continue;
        if (t == 1) {
            int nr = r - s;
            if (ch_at(p, nr, f) == 0) {
                ch_add(p, out, &n, sq, nr * 8 + f);
                if (r == (s > 0 ? 6 : 1) && ch_at(p, nr - s, f) == 0) ch_add(p, out, &n, sq, (nr - s) * 8 + f);
            }
            for (int d = -1; d <= 1; d += 2) {
                int v = ch_at(p, nr, f + d), to = nr * 8 + f + d;
                if (v != 99 && (v * s < 0 || to == p->ep)) ch_add(p, out, &n, sq, to);
            }
            continue;
        }
        for (int i = 0; i < 8; i++) {
            if (t == 3 && i < 4) continue;
            if (t == 4 && i >= 4) break;
            for (int k = 1; k < 8; k++) {
                int rr = r + (t == 2 ? KN[i][0] : DR[i][0] * k), ff = f + (t == 2 ? KN[i][1] : DR[i][1] * k), v = ch_at(p, rr, ff);
                if (v == 99 || v * s > 0) break;
                ch_add(p, out, &n, sq, rr * 8 + ff);
                if (v || t == 2 || t == 6) break;
            }
        }
        if (t == 6 && sq == (s > 0 ? 60 : 4) && !ch_attacked(p, sq, -s)) {
            int bit = s > 0 ? 0 : 2;
            if (p->castle >> bit & 1 && !p->b[sq + 1] && !p->b[sq + 2] && !ch_attacked(p, sq + 1, -s)) ch_add(p, out, &n, sq, sq + 2);
            if (p->castle >> bit & 2 && !p->b[sq - 1] && !p->b[sq - 2] && !p->b[sq - 3] && !ch_attacked(p, sq - 1, -s)) ch_add(p, out, &n, sq, sq - 2);
        }
    }
    return n;
}
static int ch_eval(const pos_t *p) {
    static const int val[7] = {0,100,320,330,500,900,0};
    int e = 0;
    for (int i = 0; i < 64; i++) {
        int v = p->b[i]; if (!v) continue;
        int t = v > 0 ? v : -v, c = t < 4 && i / 8 > 1 && i / 8 < 6 && i % 8 > 1 && i % 8 < 6 ? 15 : 0;
        e += (v > 0 ? 1 : -1) * (val[t] + c);
    }
    return e * p->side;
}
static int ch_search(const pos_t *p, int depth, int a, int b) {
    if (!depth) return ch_eval(p);
    move_t m[220]; int n = ch_moves(p, m);
    if (!n) { for (int i = 0; i < 64; i++) if (p->b[i] == 6 * p->side) return ch_attacked(p, i, -p->side) ? -100000 - depth : 0; }
    for (int i = 0; i < n; i++) {
        pos_t q = *p; ch_make(&q, m[i]);
        int s = -ch_search(&q, depth - 1, -b, -a);
        if (s >= b) return b;
        if (s > a) a = s;
    }
    return a;
}
static move_t ch_best(const pos_t *p) {   /* call only when a legal move exists */
    move_t m[220], best; int n = ch_moves(p, m), top = -1000000; best = m[0];
    for (int i = 0; i < n; i++) {
        pos_t q = *p; ch_make(&q, m[i]);
        int s = -ch_search(&q, 2, -1000000, -top);
        if (s > top) { top = s; best = m[i]; }
    }
    return best;
}
