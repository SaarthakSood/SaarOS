#include "lib.h"
/* Calculator: integer arithmetic, mouse + keyboard, "Ember" dark theme. */
#define W 300
#define H 424
/* theme accent follows the wallpaper: 0 accent, 1 text on accent, 2 lighter accent (cached; the |1<<24 flag marks "fetched") */
static unsigned tcol(int which) { return (unsigned)hw_control(HW_ACCENT, which) & 0xFFFFFFu; }   /* uncached: follows wallpaper / theme changes */
#define SURFACE tcol(5)      /* every neutral follows the theme engine (wallpaper-tinted dark surfaces) */
#define DISP    tcol(10)
#define NUMBTN  tcol(7)
#define FUNCBTN tcol(8)
#define OPBTN   tcol(0)
#define EQBTN   tcol(2)
#define CLRBTN  RGB(0xFF, 0x5D, 0x73)
#define TXT     tcol(11)
#define MUTED   tcol(12)
#define DARK    tcol(1)

typedef struct { int x, y, w, h; const char *label; char key; unsigned color, fg; } btn_t;
static btn_t btns[18];
static int nb, pressed = -1, hover = -1;
static int cur, acc, fresh = 1, err;
static char op;
/* Expression mode (Tab, '(' or a letter): full scientific engine (Rust saar_calc via SVC 14): + - * / ^ % ! sqrt sin cos ncr 0xFF & | ... Enter evaluates. */
static int sys_svc(int kind, long arg, void *buf) { return (int)syscall3(27, kind, arg, (long)buf); }   /* SYS_SVC (same as ui.h) */
static char ex[100], exres[96]; static int exlen, exmode, exdone, exrc;
static void ex_eval(void) {
    struct { char expr[128]; char res[96]; } q; for (unsigned i = 0; i < sizeof q; i++) ((char *)&q)[i] = 0;
    for (int i = 0; i < exlen && i < 120; i++) q.expr[i] = ex[i];
    exrc = sys_svc(14, 0, &q);
    if (exrc == -1) put_str(exres, 0, "Engine not in this build"); else for (int i = 0; i < 95; i++) { exres[i] = q.res[i]; if (!q.res[i]) break; }
    exres[95] = 0; exdone = 1;
}
static int ex_isop(char k) { return k == '+' || k == '-' || k == '*' || k == '/' || k == '^' || k == '%'; }
static void ex_key(char k) {
    if (k == '=' || k == '\n') { if (exlen) ex_eval(); return; }
    if (k == 'C' || k == 27) { exlen = 0; exdone = 0; exres[0] = 0; exrc = 0; if (k == 27) exmode = 0; return; }
    if (k == '<' || k == '\b') { if (exdone) { exdone = 0; exres[0] = 0; } else if (exlen) exlen--; return; }
    if (k == 'N') return;
    if (k < 32 || k > 126) return;
    if (exdone) { exdone = 0; int n = 0; if (ex_isop(k) && !exrc) { while (exres[n] && n < 60) { ex[n] = exres[n]; n++; } } exlen = n; exres[0] = 0; exrc = 0; }
    if (exlen < (int)sizeof ex - 1) ex[exlen++] = k;
}

static unsigned lighten(unsigned c, int amt) {
    unsigned r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    r += (255 - r) * (unsigned)amt / 256; g += (255 - g) * (unsigned)amt / 256; b += (255 - b) * (unsigned)amt / 256;
    return (r << 16) | (g << 8) | b;
}
static void add(int col, int row, int span, const char *label, char key, unsigned color, unsigned fg) {
    btns[nb++] = (btn_t){ 16 + col * 69, 136 + row * 56, span * 61 + (span - 1) * 8, 48, label, key, color, fg };
}
static void build(void) {
    add(0, 0, 1, "C", 'C', CLRBTN, DARK);   add(1, 0, 1, "<", '<', FUNCBTN, TXT);   add(2, 0, 1, "\xB1", 'N', FUNCBTN, TXT);  add(3, 0, 1, "\xF7", '/', OPBTN, DARK);
    add(0, 1, 1, "7", '7', NUMBTN, TXT);    add(1, 1, 1, "8", '8', NUMBTN, TXT);    add(2, 1, 1, "9", '9', NUMBTN, TXT);     add(3, 1, 1, "\xD7", '*', OPBTN, DARK);
    add(0, 2, 1, "4", '4', NUMBTN, TXT);    add(1, 2, 1, "5", '5', NUMBTN, TXT);    add(2, 2, 1, "6", '6', NUMBTN, TXT);     add(3, 2, 1, "-", '-', OPBTN, DARK);
    add(0, 3, 1, "1", '1', NUMBTN, TXT);    add(1, 3, 1, "2", '2', NUMBTN, TXT);    add(2, 3, 1, "3", '3', NUMBTN, TXT);     add(3, 3, 1, "+", '+', OPBTN, DARK);
    add(0, 4, 2, "0", '0', NUMBTN, TXT);    add(2, 4, 2, "=", '=', EQBTN, DARK);
}

static void apply(void) {
    switch (op) {
    case '+': acc += cur; break;
    case '-': acc -= cur; break;
    case '*': acc *= cur; break;
    case '/': if (cur == 0 || (acc == (int)0x80000000 && cur == -1)) err = 1; else acc /= cur; break;
    }
    cur = acc;
}
static void press(char k) {
    if (exmode) { ex_key(k); return; }
    if (err && k != 'C') return;
    if (k >= '0' && k <= '9') {
        if (fresh) { cur = 0; fresh = 0; }
        if (cur > -100000000 && cur < 100000000) cur = cur < 0 ? cur * 10 - (k - '0') : cur * 10 + (k - '0');
    } else if (k == '+' || k == '-' || k == '*' || k == '/') {
        if (op && !fresh) apply(); else if (!op) acc = cur;
        op = k; fresh = 1;
    } else if (k == '=') {
        if (op) { apply(); op = 0; }
        fresh = 1;
    } else if (k == 'C') { cur = acc = 0; op = 0; fresh = 1; err = 0; }
    else if (k == '<') { if (!fresh) cur /= 10; }
    else if (k == 'N') { cur = -cur; if (fresh && !op) acc = cur; }
}

static void draw(void) {
    char s[24];
    nb = 0; build();                                    /* button colours are theme tokens: rebuild so a wallpaper/mode change shows on the next repaint */
    fill_rect(0, 0, W, H, SURFACE);
    fill_round(16, 16, 268, 104, 16, DISP);
    if (exmode) {                                       /* expression mode: expression on the small line, result on the big one */
        int st = 0; while (ex[st] && st < exlen && text_width(ex + st, FACE_BODY) > 240) st++;
        char t[104]; int n = 0; for (int i = st; i < exlen; i++) t[n++] = ex[i]; t[n] = 0;
        draw_text(266 - text_width(t, FACE_BODY), 28, t, MUTED, FACE_BODY);
        const char *r = exdone ? exres : (exlen ? "" : "0");
        draw_text(266 - text_width(r, exdone && exrc ? FACE_BODY : FACE_DISPLAY), exdone && exrc ? 72 : 60, r, exrc ? CLRBTN : TXT, exdone && exrc ? FACE_BODY : FACE_DISPLAY);
        draw_text(24, 102, "EXPR", MUTED, FACE_BODY);
    } else
    if (op) {                                           /* small line: pending operation */
        int i = put_num(s, 0, acc); s[i++] = ' ';
        s[i++] = op == '/' ? (char)0xF7 : op == '*' ? (char)0xD7 : op; s[i] = 0;
        draw_text(266 - text_width(s, FACE_BODY), 28, s, MUTED, FACE_BODY);
    }
    if (!exmode) {
    if (err) put_str(s, 0, "Error"); else put_num(s, 0, cur);
    draw_text(266 - text_width(s, FACE_DISPLAY), 60, s, err ? CLRBTN : TXT, FACE_DISPLAY);
    }
    for (int i = 0; i < nb; i++) {
        btn_t *b = &btns[i];
        unsigned c = i == pressed ? lighten(b->color, 120) : i == hover ? lighten(b->color, 38) : b->color;
        fill_round(b->x, b->y, b->w, b->h, 14, c);
        draw_text(b->x + (b->w - text_width(b->label, FACE_LARGE)) / 2, b->y + (b->h - FACE_H[FACE_LARGE]) / 2, b->label, b->fg, FACE_LARGE);
    }
}

static int hit(int x, int y) {
    for (int i = 0; i < nb; i++)
        if (x >= btns[i].x && x < btns[i].x + btns[i].w && y >= btns[i].y && y < btns[i].y + btns[i].h) return i;
    return -1;
}

int main(void) {
    if (win_create(W, H, "Calculator") < 0) { puts("calc: needs the desktop (run 'gui')\n"); return 1; }
    build();
    draw();
    for (;;) {
        event_t e;
        get_event(&e, 1);
        if (e.type == EV_CLOSE) return 0;
        if (e.type == EV_KEY) {
            char k = (char)e.a;
            if (k == '\n') k = '=';
            if (k == '\t') { exmode = !exmode; exdone = 0; }
            else {
                if (!exmode && (k == '(' || k == '^' || k == '.' || k == '%' || k == '!' || (k >= 'a' && k <= 'z' && k != 'c') || (k >= 'A' && k <= 'Z' && k != 'C'))) { exmode = 1; exlen = 0; exdone = 0; }
                if (!exmode && (k == 'c' || k == 27)) k = 'C';
                if (!exmode && k == '\b') k = '<';
                press(k);
            }
        } else if (e.type == EV_MOUSE_DOWN) {
            pressed = hit(e.a, e.b);
            if (pressed >= 0) press(btns[pressed].key);
        } else if (e.type == EV_MOUSE_UP) pressed = -1;
        else if (e.type == EV_MOUSE_MOVE) hover = hit(e.a, e.b);
        draw();
    }
}
