/* evdev input for the hosted SaarOS desktop. Kept separate: linux/input.h KEY_* macros clash with kernel.h. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include "tpad.h"
#define MAXDEV 24
static int fd[MAXDEV], n, absx[MAXDEV], absy[MAXDEV], isabs[MAXDEV], istp[MAXDEV];
static tpad_t tp[MAXDEV]; static int tpminx[MAXDEV], tpminy[MAXDEV], tpbtn[MAXDEV];   /* touchpads: tpad.h engine (motion, taps, right click, 2-finger scroll) */
static int sens = 100;
void hin_set_sens(int v) { sens = v; } int hin_get_sens(void) { return sens; }
extern unsigned wl_test_up_ms;   /* set by wlhost.c when the first Wayland window is mapped */
static int mx, my, mb, mlatch, bw = 1280, bh = 720;
static int q[64], qh, qt; static int alt, shift, ctrl, super_;
static void push(int c) { int nx = (qt + 1) % 64; if (nx != qh) { q[qt] = c; qt = nx; } }
extern char kbd_map(uint8_t scancode, _Bool shift);   /* kbd_layouts.c: evdev codes 1..57 equal the PS/2 set-1 scancodes */
static int tochar(int code) { if (code > 0 && code < 58) return (unsigned char)kbd_map((uint8_t)code, shift != 0); return code == KEY_KPENTER ? '\n' : 0; }
static void key(int code, int val) {
    switch (code) { case KEY_LEFTALT: case KEY_RIGHTALT: alt = val; return; case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: shift = val; return;
                    case KEY_LEFTCTRL: case KEY_RIGHTCTRL: ctrl = val; return; case KEY_LEFTMETA: case KEY_RIGHTMETA: super_ = val; return; }
    if (val == 0) return;                                   /* press and autorepeat only */
    int mod = alt || super_;
    if (mod && code == KEY_SPACE) { push(0x94); return; }
    if (alt && code == KEY_Q) { push(0x97); return; }
    if (alt && code == KEY_N) { push(0x98); return; }
    if (alt && code == KEY_F) { push(0x99); return; }
    int dir = code == KEY_LEFT ? 0 : code == KEY_RIGHT ? 1 : code == KEY_UP ? 2 : code == KEY_DOWN ? 3 : -1;
    if (dir >= 0) {
        if (mod && ctrl && dir < 2) { push(0x95 + dir); return; }
        if (mod) { push(0x90 + dir); return; }
        push(0x80 + dir); return;
    }
    { static const struct { int code, out; } xk[] = { {KEY_DELETE,0x84},{KEY_HOME,0x85},{KEY_END,0x86},{KEY_PAGEUP,0x87},{KEY_PAGEDOWN,0x88},
        {KEY_F1,0xA0},{KEY_F2,0xA1},{KEY_F3,0xA2},{KEY_F4,0xA3},{KEY_F5,0xA4},{KEY_F6,0xA5},{KEY_F7,0xA6},{KEY_F8,0xA7},{KEY_F9,0xA8},{KEY_F10,0xA9},{KEY_F11,0xAA},{KEY_F12,0xAB} };
      for (unsigned i = 0; i < sizeof xk / sizeof *xk; i++) if (xk[i].code == code) { push(xk[i].out); return; } }
    int c = tochar(code);
    if (c) push(ctrl && c >= 'a' && c <= 'z' ? c - 'a' + 1 : c);
}
void hin_set_bounds(int w, int h) { for (int i = 0; i < n; i++) if (istp[i]) tpad_set_screen(&tp[i], w); bw = w; bh = h; if (mx >= w) mx = w - 1; if (my >= h) my = h - 1; }
void hin_set_pos(int x, int y) { mx = x; my = y; }
void hin_init(int w, int h) {
    bw = w; bh = h; mx = w / 2; my = h / 2;
    DIR *d = opendir("/dev/input"); if (!d) return; struct dirent *e;
    while ((e = readdir(d)) && n < MAXDEV) {
        if (strncmp(e->d_name, "event", 5)) continue;
        char p[64]; snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
        int f = open(p, O_RDONLY | O_NONBLOCK); if (f < 0) continue;
        struct input_absinfo ai;
        absx[n] = absy[n] = 0; isabs[n] = 0;
        if (ioctl(f, EVIOCGABS(ABS_X), &ai) == 0 && ai.maximum > 0) { absx[n] = ai.maximum; if (ioctl(f, EVIOCGABS(ABS_Y), &ai) == 0) absy[n] = ai.maximum; isabs[n] = absx[n] && absy[n]; }
        { unsigned long kb[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))]; memset(kb, 0, sizeof kb);
          istp[n] = (ioctl(f, EVIOCGBIT(EV_KEY, sizeof kb), kb) >= 0 && (kb[BTN_TOOL_FINGER / (8 * sizeof(long))] >> (BTN_TOOL_FINGER % (8 * sizeof(long)))) & 1) ? 1 : 0;
          if (istp[n]) {
              isabs[n] = 0;                           /* touchpads are NOT absolute pointers */
              struct input_absinfo ax, ay; int mt = 0, rx = 0, ry = 0;
              if (ioctl(f, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ioctl(f, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ax.maximum > ax.minimum) mt = 1;
              else if (ioctl(f, EVIOCGABS(ABS_X), &ax) == 0 && ioctl(f, EVIOCGABS(ABS_Y), &ay) == 0) ;
              rx = ax.maximum - ax.minimum; ry = ay.maximum - ay.minimum; tpminx[n] = ax.minimum; tpminy[n] = ay.minimum;
              tpad_init(&tp[n], rx, ry, mt, bw);
              fprintf(stderr, "[host] touchpad %s: %dx%d units, %s\n", e->d_name, rx, ry, mt ? "multi-touch" : "single-touch");
          }
          { int rep[2] = { 400, 35 }; ioctl(f, EVIOCSREP, rep); }   /* key repeat: 400 ms delay, ~28/s (ignored by non-keyboards) */
        }
        fd[n++] = f;
    }
    closedir(d);
    fprintf(stderr, "[host] input: %d evdev device(s) opened\n", n);
}
void hin_poll(void) {
    struct input_event ev;
    for (int i = 0; i < n; i++) while (read(fd[i], &ev, sizeof ev) == (ssize_t)sizeof ev) {
        long long tms = (long long)ev.time.tv_sec * 1000 + ev.time.tv_usec / 1000;
        if (ev.type == EV_KEY) {
            if (istp[i] && (ev.code == BTN_TOOL_FINGER || ev.code == BTN_TOOL_DOUBLETAP || ev.code == BTN_TOOL_TRIPLETAP)) tpad_tool(&tp[i], ev.code == BTN_TOOL_FINGER ? 1 : ev.code == BTN_TOOL_DOUBLETAP ? 2 : 3, ev.value);
            else if (ev.code == BTN_LEFT && istp[i]) {                      /* clickpad: bottom-right corner or two fingers = right button */
                if (ev.value) { tpbtn[i] = tpad_press_button(&tp[i]); mb |= tpbtn[i]; mlatch |= tpbtn[i]; } else { mb &= ~tpbtn[i]; tpbtn[i] = 0; }
            }
            else if (ev.code == BTN_LEFT) { if (ev.value) { mb |= 1; mlatch |= 1; } else mb &= ~1; }
            else if (ev.code == BTN_RIGHT) { if (ev.value) { mb |= 2; mlatch |= 2; } else mb &= ~2; }
            else if (ev.code == BTN_MIDDLE) { if (ev.value) { mb |= 4; mlatch |= 4; } else mb &= ~4; }
            else if (ev.code == BTN_TOUCH) { if (!istp[i]) { if (ev.value) { mb |= 1; mlatch |= 1; } else mb &= ~1; } }   /* touchscreen / tablet: touch = press; touchpads use finger counts */
            else if (ev.code < BTN_MISC) key(ev.code, ev.value);
        } else if (ev.type == EV_REL) {
            if (ev.code == REL_X) mx += ev.value * sens / 100; else if (ev.code == REL_Y) my += ev.value * sens / 100;
            else if (ev.code == REL_WHEEL && ev.value) { for (int k = 0; k < (ev.value < 0 ? -ev.value : ev.value); k++) push(0x80 + (ev.value > 0 ? 2 : 3)); }   /* wheel -> Up/Down (the desktop has no wheel event) */
        } else if (ev.type == EV_ABS) {
            if (istp[i]) {
                if (ev.code == ABS_MT_SLOT) tpad_mt_slot(&tp[i], ev.value);
                else if (ev.code == ABS_MT_TRACKING_ID) tpad_mt_id(&tp[i], ev.value);
                else if (ev.code == ABS_MT_POSITION_X) tpad_mt_xy(&tp[i], 0, ev.value - tpminx[i]);
                else if (ev.code == ABS_MT_POSITION_Y) tpad_mt_xy(&tp[i], 1, ev.value - tpminy[i]);
                else if (ev.code == ABS_X) tpad_abs_xy(&tp[i], 0, ev.value - tpminx[i]);
                else if (ev.code == ABS_Y) tpad_abs_xy(&tp[i], 1, ev.value - tpminy[i]);
            } else if (isabs[i]) {
                if (ev.code == ABS_X) mx = (int)((long)ev.value * (bw - 1) / absx[i]); else if (ev.code == ABS_Y) my = (int)((long)ev.value * (bh - 1) / absy[i]);
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT && istp[i]) {
            long long dx, dy; int sc, ck;
            tpad_sync(&tp[i], tms); tpad_take(&tp[i], &dx, &dy, &sc, &ck);
            mx += (int)(dx * sens / 100); my += (int)(dy * sens / 100);
            if (ck & 1) mlatch |= 1;                                      /* tap = left click */
            if (ck & 2) mlatch |= 2;                                      /* two-finger tap = right click */
            for (; sc > 0; sc--) push(0x80 + 2);                          /* two-finger drag down = natural scroll -> Up */
            for (; sc < 0; sc++) push(0x80 + 3);
        }
    }
    if (mx < 0) mx = 0; if (my < 0) my = 0; if (mx >= bw) mx = bw - 1; if (my >= bh) my = bh - 1;
}
int hin_getkey(void) { if (qh == qt) return -1; int c = q[qh]; qh = (qh + 1) % 64; return c; }
/* test aid: SAAROS_CLICKS="frame:x:y,frame:x:y,..." injects a move+click (held 5 frames) at the given mouse-read count */
static int fc, nclk, clk[32][3]; static int clk_init;
static void clicks_init(void) { clk_init = 1; const char *e = getenv("SAAROS_CLICKS"); if (!e) return;
    while (*e && nclk < 32) { int f, x, y, k = 0; if (sscanf(e, "%d:%d:%d%n", &f, &x, &y, &k) < 3) break; clk[nclk][0] = f; clk[nclk][1] = x; clk[nclk][2] = y; nclk++; e += k; if (*e == ',') e++; } }
void hin_mouse(int *x, int *y, uint8_t *b) {
    if (!clk_init) clicks_init();
    fc++;
    if (getenv("SAAROS_WL_DEBUG") && fc % 50 == 0) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); fprintf(stderr, "[host] mouse reads fc=%d t=%ld ms\n", fc, ts.tv_sec * 1000 + ts.tv_nsec / 1000000); }
    { static int init; static double at; static const char *tx; static int done;   /* test aid: SAAROS_TYPE="seconds:text" types text that many seconds after the first Wayland window appeared (\n = Enter) */
      if (!init) { init = 1; const char *e = getenv("SAAROS_TYPE"); if (e && strchr(e, ':')) { at = atof(e); tx = strchr(e, ':') + 1; } }
      if (tx && !done) { struct timespec ts; static double t0; clock_gettime(CLOCK_MONOTONIC, &ts); double t = ts.tv_sec + ts.tv_nsec / 1e9; if (wl_test_up_ms && !t0) t0 = t; if (t0 && t - t0 >= at) { done = 1; if (getenv("SAAROS_WL_DEBUG")) fprintf(stderr, "[host] typing now\n"); for (const char *c = tx; *c; c++) push((unsigned char)*c); } } }
    for (int i = 0; i < nclk; i++) {
        if (fc == clk[i][0]) { mx = clk[i][1]; my = clk[i][2]; }
        if (fc == clk[i][0] + 2) { mb |= 1; mlatch |= 1; }
        if (fc == clk[i][0] + 7) mb &= ~1;
    }
    *x = mx; *y = my; *b = (uint8_t)(mb | mlatch); mlatch = 0;
}   /* a press that ended before the frame was read still counts as one frame down */
