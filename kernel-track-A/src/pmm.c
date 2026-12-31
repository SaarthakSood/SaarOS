#include "kernel.h"

#define FRAME      4096u
#define MAX_FRAMES (1024u * 1024u)           /* manages up to 4 GiB */

static uint32_t bitmap[MAX_FRAMES / 32];     /* 1 = used, 0 = free */
static uint32_t owned[MAX_FRAMES / 32];      /* 1 = handed out by pmm_alloc_*, the only frames that may be freed */
static uint16_t refs[MAX_FRAMES];             /* v8.13: share count of an allocated frame (copy-on-write fork); 1 = private */
static uint32_t free_frames, total_usable, hint;

static inline bool is_used(uint32_t f) { return bitmap[f / 32] & (1u << (f % 32)); }
static void mark_used(uint32_t f) { if (f < MAX_FRAMES && !is_used(f)) { bitmap[f / 32] |= 1u << (f % 32); free_frames--; } }
static void mark_free(uint32_t f) { if (f < MAX_FRAMES &&  is_used(f)) { bitmap[f / 32] &= ~(1u << (f % 32)); free_frames++; } }
static void reserve(uint64_t from_addr, uint64_t to_addr) {
    for (uint64_t f = from_addr / FRAME; f < (to_addr + FRAME - 1) / FRAME && f < MAX_FRAMES; f++) mark_used((uint32_t)f);
}

void pmm_init(multiboot_info_t *mbi) {
    memset(bitmap, 0xFF, sizeof(bitmap));
    memset(owned, 0, sizeof(owned));
    memset(refs, 0, sizeof(refs));
    free_frames = 0;

    if (mbi->flags & (1u << 6)) {
        for (uint32_t p = mbi->mmap_addr; p < mbi->mmap_addr + mbi->mmap_length; ) {
            multiboot_mmap_t *e = (multiboot_mmap_t *)(uintptr_t)p;
            if (e->type == 1 && e->addr < 0x100000000ull) {
                uint64_t end = e->addr + e->len;
                if (end > 0x100000000ull) end = 0x100000000ull;
                for (uint64_t f = (e->addr + FRAME - 1) >> 12; f < (end >> 12); f++) mark_free((uint32_t)f);
            }
            p += e->size + 4;
        }
    } else if (mbi->flags & 1u) {
        for (uint32_t f = 0x100000 / FRAME; f < (0x100000 + mbi->mem_upper * 1024) / FRAME; f++) mark_free(f);
    } else kpanic("pmm: bootloader gave no memory info");

    total_usable = free_frames;

    reserve(0, 0x100000);                                      /* BIOS / VGA / low 1 MiB */
    reserve((uintptr_t)kernel_start, (uintptr_t)kernel_end);   /* kernel image + bss (incl. bitmap, boot page tables, stack) */
    reserve((uintptr_t)mbi, (uintptr_t)mbi + sizeof(*mbi));
    if (mbi->flags & (1u << 6)) reserve(mbi->mmap_addr, mbi->mmap_addr + mbi->mmap_length);
    if (mbi->flags & (1u << 2)) reserve(mbi->cmdline, mbi->cmdline + 256);
    { extern char initrd_start[], initrd_end[]; reserve((uintptr_t)initrd_start, (uintptr_t)initrd_end); }   /* embedded Linux test programs + glibc files */
    reserve(USER_BASE, USER_BASE + USER_SIZE);                 /* user-mode window */
    hint = 0x100000 / FRAME;
}

uint32_t pmm_alloc_frame(void) {
    for (uint32_t i = 0; i < MAX_FRAMES; i++) {
        uint32_t f = (hint + i) % MAX_FRAMES;
        if (!is_used(f)) { mark_used(f); owned[f / 32] |= 1u << (f % 32); refs[f] = 1; hint = f + 1; return f * FRAME; }
    }
    return 0;
}

uint32_t pmm_alloc_contiguous(uint32_t n) {
    uint32_t run = 0, start = 0;
    for (uint32_t f = 0; f < MAX_FRAMES; f++) {
        if (is_used(f)) { run = 0; continue; }
        if (!run) start = f;
        if (++run == n) { for (uint32_t k = start; k < start + n; k++) { mark_used(k); owned[k / 32] |= 1u << (k % 32); refs[k] = 1; } return start * FRAME; }
    }
    return 0;
}

void pmm_free_frame(uint32_t addr) {
    uint32_t f = addr / FRAME;
    if ((addr % FRAME) || f >= MAX_FRAMES || !(owned[f / 32] & (1u << (f % 32)))) {
        kprintf("[pmm] refused free of %p (not an allocated frame)\n", (void *)(uintptr_t)addr);   /* reserved, unaligned, hole or double free */
        return;
    }
    if (refs[f] > 1) { refs[f]--; return; }                   /* still mapped by another address space */
    refs[f] = 0;
    owned[f / 32] &= ~(1u << (f % 32));
    mark_free(f);
}
void pmm_ref_inc(uint32_t addr) { uint32_t f = addr / FRAME; if (f < MAX_FRAMES && refs[f] && refs[f] < 0xFFFF) refs[f]++; }
uint32_t pmm_ref_get(uint32_t addr) { uint32_t f = addr / FRAME; return f < MAX_FRAMES ? refs[f] : 0; }
uint32_t pmm_free_count(void)  { return free_frames; }
uint32_t pmm_total_count(void) { return total_usable; }
