#include "kernel.h"

/* 64-bit TSS: rsp0 is filled by enter_user (isr.S); ist1 is a private stack for double faults */
struct tss64 { uint32_t res0; uint64_t rsp0, rsp1, rsp2, res1, ist[7], res2; uint16_t res3, iomap_base; } __attribute__((packed));
struct tss64 tss_entry;
struct gdt_ptr { uint16_t limit; uint64_t base; } __attribute__((packed));

static uint64_t gdt[7];                          /* null, kcode, kdata, ucode, udata, TSS (2 slots) */
static struct gdt_ptr gp;
static uint8_t df_stack[8192] __attribute__((aligned(16)));
extern void gdt_flush(struct gdt_ptr *);

static uint64_t seg(uint8_t access, uint8_t flags) { return ((uint64_t)flags << 52) | ((uint64_t)access << 40) | 0xFFFFull | (0xFull << 48); }

/* selectors: 0x08/0x10 kernel code/data, 0x1B/0x23 user code/data (ring 3, 64-bit code), 0x28 TSS */
void gdt_init(void) {
    gdt[0] = 0;
    gdt[1] = seg(0x9A, 0xA);                     /* L=1 code, DPL0 */
    gdt[2] = seg(0x92, 0xC);                     /* data, DPL0 */
    gdt[3] = seg(0xFA, 0xA);                     /* L=1 code, DPL3 */
    gdt[4] = seg(0xF2, 0xC);                     /* data, DPL3 */
    memset(&tss_entry, 0, sizeof(tss_entry));
    tss_entry.ist[0] = (uint64_t)(uintptr_t)(df_stack + sizeof(df_stack));
    tss_entry.iomap_base = sizeof(tss_entry);    /* no I/O bitmap: ring 3 may use no ports */
    uint64_t base = (uint64_t)(uintptr_t)&tss_entry, lim = sizeof(tss_entry) - 1;
    gdt[5] = (lim & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ull << 40) | (((lim >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;
    gp.limit = sizeof(gdt) - 1;
    gp.base = (uint64_t)(uintptr_t)gdt;
    gdt_flush(&gp);
    __asm__ volatile("ltr %%ax" : : "a"(0x28));
}
