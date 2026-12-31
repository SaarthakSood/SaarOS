#include "kernel.h"
#include "port.h"

static volatile int mx = 400, my = 300, bw = 800, bh = 600;
static volatile uint8_t btn;
static uint8_t pkt[3];
static int idx;
static int sens = 100;                       /* pointer speed in percent */
void mouse_set_sensitivity(int p) { sens = p < 25 ? 25 : p > 300 ? 300 : p; }
int  mouse_get_sensitivity(void) { return sens; }

static void wait_write(void) { for (int t = 0; t < 100000 && (inb(0x64) & 2); t++) ; }
static void wait_read(void)  { for (int t = 0; t < 100000 && !(inb(0x64) & 1); t++) ; }
static void mouse_cmd(uint8_t c) {
    wait_write(); outb(0x64, 0xD4);          /* next byte goes to the mouse */
    wait_write(); outb(0x60, c);
    wait_read();  (void)inb(0x60);           /* 0xFA acknowledge */
}

static void clamp(void) {
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx > bw - 1) mx = bw - 1;
    if (my > bh - 1) my = bh - 1;
}

void mouse_feed(uint8_t b) {
    if (idx == 0 && (!(b & 0x08) || b == 0xFA)) return;   /* first byte has bit 3 set; 0xFA is a late command ACK, not data */
    pkt[idx++] = b;
    if (idx < 3) return;
    idx = 0;
    if (pkt[0] & 0xC0) return;               /* overflow: drop packet */
    int dx = (int)pkt[1] - (((int)pkt[0] << 4) & 0x100);
    int dy = (int)pkt[2] - (((int)pkt[0] << 3) & 0x100);
    dx = dx * sens / 100; dy = dy * sens / 100;
    mx += dx; my -= dy;                      /* PS/2: up is positive, screen: up is negative */
    clamp();
    btn = pkt[0] & 7;
}

void mouse_inject(int dx, int dy, uint8_t buttons) {
    mx += dx * sens / 100; my += dy * sens / 100; clamp(); btn = buttons & 7;
}

static void on_mouse(regs_t *r) { (void)r; mouse_feed(inb(0x60)); }

void mouse_init(void) {
    if (inb(0x64) == 0xFF) { kprintf("[boot] no PS/2 controller (status 0xFF): PS/2 mouse skipped\n"); return; }   /* floating bus: modern PCs may have no i8042 at all */
    wait_write(); outb(0x64, 0xA8);                          /* enable auxiliary device */
    wait_write(); outb(0x64, 0x20); wait_read();
    uint8_t cfg = (uint8_t)((inb(0x60) | 0x02) & ~0x20);     /* enable IRQ12, enable mouse clock */
    wait_write(); outb(0x64, 0x60); wait_write(); outb(0x60, cfg);
    mouse_cmd(0xF6);                                         /* defaults */
    mouse_cmd(0xF4);                                         /* start streaming */
    for (int n = 0; n < 64 && (inb(0x64) & 1); n++) (void)inb(0x60);                   /* drop any stray acknowledge bytes */
    idx = 0;
    irq_install_handler(12, on_mouse);
}

void mouse_get(int *x, int *y, uint8_t *buttons) { *x = mx; *y = my; *buttons = btn; }
void mouse_set_bounds(int w, int h) { bw = w; bh = h; clamp(); }
void mouse_set_pos(int x, int y) { mx = x; my = y; clamp(); }
