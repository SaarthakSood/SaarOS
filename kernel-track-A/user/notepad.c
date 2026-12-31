#include "lib.h"
/* Notepad: proportional text with word wrap, New / Save / Open ("notes.txt" on the SaarFS disk). */
#define W 520
#define H 364
#define MAXT 4000
#define MAXL (MAXT + 2)
#define EDX 12                 /* editor box */
#define EDY 54
#define EDW (W - 24)
#define EDH (H - 54 - 44)
#define PAD 16
#define LINE_H 20
#define VIS ((EDH - 20) / LINE_H)
#define MAXW8 ((EDW - 2 * PAD) * 8)
/* theme accent follows the wallpaper: 0 accent, 1 text on accent, 2 lighter accent (cached; the |1<<24 flag marks "fetched") */
static unsigned tcol(int which) { return (unsigned)hw_control(HW_ACCENT, which) & 0xFFFFFFu; }   /* uncached: follows wallpaper / theme changes */
#define SURFACE RGB(0x15, 0x16, 0x1C)
#define PAPER   RGB(0x0E, 0x0F, 0x14)
#define TXT     RGB(0xF0, 0xF0, 0xF5)
#define MUTED   RGB(0x98, 0x9A, 0xAB)
#define ACCENT  tcol(0)
#define TEAL    RGB(0x5E, 0xEA, 0xD4)
#define BTN     RGB(0x2A, 0x2B, 0x35)
#define BTN_HOV RGB(0x3B, 0x3C, 0x4A)

static char text[MAXT + 1];
static char fname[32] = "notes.txt";            /* set by Files (SYS_ARG) when a file is opened from there */
static int readonly;                            /* file larger than the buffer: saving would truncate it */
static int arg_ready;
static int sameName(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int len;
static int adv8[128];
static int ls[MAXL], ll[MAXL], nl;
static char msg[64];
static unsigned msg_until;
static int hover = -1;

static const struct { int x, w; const char *label; } tb[3] = { { 16, 72, "New" }, { 96, 72, "Save" }, { 176, 72, "Open" } };

static void layout(void) {
    int start = 0, x8 = 0, lastsp = -1;
    nl = 0;
    for (int i = 0; i < len; i++) {
        char c = text[i];
        if (c == '\n') { ls[nl] = start; ll[nl] = i - start; nl++; start = i + 1; x8 = 0; lastsp = -1; continue; }
        int a = adv8[(unsigned char)c];
        if (x8 + a > MAXW8 && i > start) {                       /* word wrap */
            int brk = lastsp >= start ? lastsp + 1 : i;
            ls[nl] = start; ll[nl] = brk - start; nl++;
            start = brk; x8 = 0; lastsp = -1;
            for (int k = start; k < i; k++) { x8 += adv8[(unsigned char)text[k]]; if (text[k] == ' ') lastsp = k; }
        }
        x8 += a;
        if (c == ' ') lastsp = i;
    }
    ls[nl] = start; ll[nl] = len - start; nl++;
}

static void draw(int blink) {
    layout();
    fill_rect(0, 0, W, H, SURFACE);
    for (int i = 0; i < 3; i++) {
        unsigned c = i == 1 ? ACCENT : (hover == i ? BTN_HOV : BTN);
        if (i == 1 && hover == 1) c = tcol(2);
        fill_round(tb[i].x, 10, tb[i].w, 34, 10, c);
        draw_text(tb[i].x + (tb[i].w - text_width(tb[i].label, FACE_BOLD)) / 2, 10 + (34 - FACE_H[FACE_BOLD]) / 2, tb[i].label,
                  i == 1 ? tcol(1) : TXT, FACE_BOLD);
    }
    draw_text(W - 16 - text_width(fname, FACE_BODY), 19, fname, MUTED, FACE_BODY);
    fill_round(EDX, EDY, EDW, EDH, 14, PAPER);

    int first = nl > VIS ? nl - VIS : 0;
    char buf[160];
    for (int r = first; r < nl && r < first + VIS; r++) {
        int n = ll[r] < 159 ? ll[r] : 159;
        for (int k = 0; k < n; k++) buf[k] = text[ls[r] + k];
        buf[n] = 0;
        draw_text(EDX + PAD, EDY + 12 + (r - first) * LINE_H, buf, TXT, FACE_BODY);
    }
    int lr = nl - 1, cx = 0;
    for (int k = 0; k < ll[lr]; k++) cx += adv8[(unsigned char)text[ls[lr] + k]];
    if (blink) fill_rect(EDX + PAD + (cx + 4) / 8, EDY + 14 + (lr - first) * LINE_H, 2, 16, ACCENT);

    char s[80]; int i = 0;
    i = put_str(s, i, "Ln "); i = put_num(s, i, lr + 1); i = put_str(s, i, "   ");
    i = put_num(s, i, len); i = put_str(s, i, " characters");
    draw_text(EDX + 4, H - 32, s, MUTED, FACE_BODY);
    if (ticks() < msg_until) draw_text(W - 16 - text_width(msg, FACE_BOLD), H - 32, msg, TEAL, FACE_BOLD);
}

static void say(const char *m) { put_str(msg, 0, m); msg_until = ticks() + 300; }
static int tb_hit(int x, int y) {
    for (int i = 0; i < 3; i++) if (x >= tb[i].x && x < tb[i].x + tb[i].w && y >= 10 && y < 44) return i;
    return -1;
}

int main(void) {
    if (win_create(W, H, "Notepad") < 0) { puts("notepad: needs the desktop (run 'gui')\n"); return 1; }
    for (int c = 32; c < 127; c++) { char s[2] = { (char)c, 0 }; adv8[c] = text_width8(s, FACE_BODY); }
    int dirty = 1, last_blink = -1;
    {   char a[32]; syscall3(30, (long)a, 0, 0);          /* SYS_ARG */
        if (a[0]) {
            int i = 0; for (; a[i] && i < 31; i++) fname[i] = a[i]; fname[i] = 0;
            char nm[32]; int sz;
            for (int k = 0; (sz = readdir_idx(k, nm)) >= 0; k++) if (sameName(nm, fname)) { readonly = sz > MAXT; break; }
            int r = file_read(fname, text, MAXT);
            if (r >= 0) { len = r; say(readonly ? "Opened (read-only: file is larger than 4000 bytes)" : "Opened"); }
        }
        arg_ready = 1; }
    for (;;) {
        event_t e;
        int got = get_event(&e, 0);
        if (got == EV_CLOSE) return 0;
        if (got == EV_KEY) {
            char c = (char)e.a;
            if (c == '\b') { if (len > 0) len--; }
            else if ((c == '\n' || (c >= 32 && c < 127)) && len < MAXT) text[len++] = c;
            dirty = 1;
        } else if (got == EV_MOUSE_MOVE) {
            int h = tb_hit(e.a, e.b);
            if (h != hover) { hover = h; dirty = 1; }
        } else if (got == EV_MOUSE_DOWN) {
            int h = tb_hit(e.a, e.b);
            if (h == 0) { len = 0; say("New file"); }
            else if (h == 1) { if (readonly) say("Too large to save here (read-only)"); else say(file_write(fname, text, (unsigned)len) == 0 ? "Saved" : "Save failed (no disk?)"); }
            else if (h == 2) {
                int r = file_read(fname, text, MAXT);
                if (r >= 0) { len = r; say("Opened"); } else say("File not found");
            }
            dirty = 1;
        }
        int blink = (int)((ticks() / 50) % 2);
        if (dirty || blink != last_blink) { draw(blink); dirty = 0; last_blink = blink; }
    }
}
