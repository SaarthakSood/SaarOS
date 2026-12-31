#include "kernel.h"
#include "port.h"

static volatile uint32_t ticks;
static uint32_t hz_;

static volatile int idle_now;                 /* 1 while the CPU is deliberately halted waiting for a tick */
static uint32_t win_total, win_idle;
static int cpu_pct;                           /* busy % over the last ~1 s window */

void cpu_usage_tick(void) {
    win_total++; if (idle_now) win_idle++;
    if (win_total >= 100) { cpu_pct = (int)(100 - win_idle * 100 / win_total); win_total = win_idle = 0; }
}
int cpu_usage_percent(void) { return cpu_pct; }

void usb_poll(void);
static void on_tick(regs_t *r) { (void)r; ticks++; cpu_usage_tick(); usb_poll(); }

void timer_init(uint32_t hz) {
    hz_ = hz;
    uint32_t div = 1193182 / hz;
    outb(0x43, 0x36);
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
    irq_install_handler(0, on_tick);
}
uint32_t timer_ticks(void) { return ticks; }
uint32_t timer_hz(void) { return hz_; }
void timer_sleep_ms(uint32_t ms) {
    uint32_t n = (uint32_t)((uint64_t)ms * hz_ / 1000); if (!n && ms) n = 1;   /* 64-bit: ms * hz overflows 32 bits after ~12 h */
    uint32_t target = ticks + n;
    while ((int32_t)(ticks - target) < 0) { idle_now = 1; __asm__ volatile("hlt"); }
    idle_now = 0;
}
