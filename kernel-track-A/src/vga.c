#include "kernel.h"
#include "port.h"

#define W 80
#define H 25
static volatile uint16_t *const vram = (volatile uint16_t *)0xB8000;
static int cx, cy;
static uint8_t attr = 0x07;

static inline uint16_t cell(char c) { return (uint16_t)(uint8_t)c | ((uint16_t)attr << 8); }

static void cursor(void) {
    uint16_t pos = (uint16_t)(cy * W + cx);
    outb(0x3D4, 14); outb(0x3D5, (uint8_t)(pos >> 8));
    outb(0x3D4, 15); outb(0x3D5, (uint8_t)(pos & 0xFF));
}
static void scroll(void) {
    for (int i = 0; i < W * (H - 1); i++) vram[i] = vram[i + W];
    for (int i = W * (H - 1); i < W * H; i++) vram[i] = cell(' ');
    cy = H - 1;
}
void vga_set_color(uint8_t a) { attr = a; }
void vga_clear(void) { for (int i = 0; i < W * H; i++) vram[i] = cell(' '); cx = cy = 0; cursor(); }
void vga_init(void) { attr = 0x07; vga_clear(); }

void vga_putc(char c) {
    switch (c) {
    case '\n': cx = 0; cy++; break;
    case '\r': cx = 0; break;
    case '\t': cx = (cx + 8) & ~7; break;
    case '\b':
        if (cx > 0) cx--;
        else if (cy > 0) { cy--; cx = W - 1; }
        vram[cy * W + cx] = cell(' ');
        break;
    default: vram[cy * W + cx] = cell(c); cx++;
    }
    if (cx >= W) { cx = 0; cy++; }
    if (cy >= H) scroll();
    cursor();
}
