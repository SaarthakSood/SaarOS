#include "kernel.h"

/* The boot stub (boot.S) already enabled long mode with a 4-level identity map of the first 4 GiB (2 MiB pages).
 * Only the 2 MiB pages of the ring-3 window carry the U/S bit; everything else is supervisor-only.
 * The VMM (vmm.c) adds 4 KiB-page mappings under PML4 slot 1 (0x8000000000..0xFFFFFFFFFF). */
extern uint64_t boot_pml4[];

void paging_init(void) {
    uint64_t cr0, cr3, efer_lo, efer_hi;
    __asm__ volatile("mov %%cr0, %0\n\tmov %%cr3, %1\n\tmov $0xC0000080, %%ecx\n\trdmsr" : "=r"(cr0), "=r"(cr3), "=a"(efer_lo), "=d"(efer_hi) : : "ecx");
    (void)efer_hi;
    if (!(cr0 & 0x80000000u) || !(efer_lo & (1u << 10))) kpanic("paging: not running in long mode");   /* EFER.LMA */
    if (cr3 != (uint64_t)(uintptr_t)boot_pml4) kpanic("paging: unexpected CR3");
}

bool paging_is_enabled(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0\n\tmov %%cr4, %1" : "=r"(cr0), "=r"(cr4));
    return (cr0 & 0x80000000u) != 0 && (cr4 & 0x20u) != 0;       /* PG and PAE (long mode needs both) */
}

uint64_t paging_translate_identity(uint64_t address) {
    return paging_is_enabled() ? address : 0;
}

uint64_t *paging_pml4(void) { return boot_pml4; }

/* v8.12: the boot stack (32 KiB, in .bss) had nothing below it, so an overflow silently overwrote other kernel data.
 * Split the 2 MiB page that holds it into 4 KiB pages and leave the lowest stack page unmapped: an overflow now faults
 * (double fault on its own IST stack, reported as a kernel stack overflow) instead of corrupting memory. */
extern uint8_t boot_stack_bottom[];
static uint64_t guard_lo, guard_hi;
void paging_guard_stack(void) {
    uint64_t a = (uint64_t)(uintptr_t)boot_stack_bottom;
    if (a & 0xFFF) return;
    uint64_t *pdpt = (uint64_t *)(uintptr_t)(boot_pml4[(a >> 39) & 511] & ~0xFFFULL);
    uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[(a >> 30) & 511] & ~0xFFFULL);
    uint64_t e = pd[(a >> 21) & 511];
    if (!(e & 0x80)) return;                                  /* not a 2 MiB page: nothing to split */
    uint32_t f = pmm_alloc_frame();
    if (!f) return;
    uint64_t *pt = (uint64_t *)(uintptr_t)f, base = e & ~0x1FFFFFULL, fl = e & (0x7FULL | (1ULL << 63));
    for (int i = 0; i < 512; i++) pt[i] = (base + (uint64_t)i * 4096) | fl;
    pt[(a >> 12) & 511] = 0;                                  /* the guard page */
    pd[(a >> 21) & 511] = (uint64_t)f | (fl & 0x7FULL);
    uint64_t cr3; __asm__ volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3) : : "memory");   /* flush the TLB */
    guard_lo = a; guard_hi = a + 4096;
}
bool paging_in_stack_guard(uint64_t rsp) { return guard_hi && rsp + 512 >= guard_lo && rsp < guard_hi + 512; }

/* Device registers must not be cached. The identity map uses 2 MiB write-back pages; mark the ones covering [a, a+len) PWT|PCD.
 * Only the first 4 GiB are identity-mapped; a register block above that is not supported by the callers. */
void paging_mark_uncached(uint64_t a, uint64_t len) {
    for (uint64_t p = a & ~0x1FFFFFULL; p < a + len && p < (4ULL << 30); p += 0x200000) {
        uint64_t *pdpt = (uint64_t *)(uintptr_t)(boot_pml4[(p >> 39) & 511] & ~0xFFFULL);
        uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[(p >> 30) & 511] & ~0xFFFULL);
        uint64_t e = pd[(p >> 21) & 511];
        if (e & 0x80) pd[(p >> 21) & 511] = e | 0x18;          /* PS page: PWT (bit 3) + PCD (bit 4) */
    }
    uint64_t cr3; __asm__ volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3) : : "memory");
}

/* Map a device register block (e.g. a 64-bit PCI BAR, which UEFI firmware often places above 4 GiB, even above 512 GiB) and return the VIRTUAL
 * address to use. Below 4 GiB: the identity map (made uncached). Above: 2 MiB pages, uncached, supervisor-only, in a private window at PML4 slot 2
 * (1 TiB..), so it never collides with the VMM region in slot 1. Call at boot, before the first process address space is created (they copy the PML4). */
#define MMIO_VA_BASE (2ULL << 39)
static uint64_t mmio_next = MMIO_VA_BASE;
uint64_t paging_map_mmio(uint64_t a, uint64_t len) {
    if (!len || a + len < a) return 0;
    if (a + len <= (4ULL << 30)) { paging_mark_uncached(a, len); return a; }
    uint64_t p0 = a & ~0x1FFFFFULL, n = ((a + len - p0) + 0x1FFFFF) >> 21;
    if (mmio_next + (n << 21) > MMIO_VA_BASE + (512ULL << 30)) return 0;
    if (!(boot_pml4[2] & 1)) {
        uint32_t f = pmm_alloc_frame(); if (!f) return 0;
        uint64_t *z = (uint64_t *)(uintptr_t)f; for (int i = 0; i < 512; i++) z[i] = 0;
        boot_pml4[2] = (uint64_t)f | 3;
    }
    uint64_t va0 = mmio_next;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t va = va0 + (i << 21);
        uint64_t *pdpt = (uint64_t *)(uintptr_t)(boot_pml4[2] & ~0xFFFULL), *pe = &pdpt[(va >> 30) & 511];
        if (!(*pe & 1)) {
            uint32_t f = pmm_alloc_frame(); if (!f) return 0;
            uint64_t *z = (uint64_t *)(uintptr_t)f; for (int k = 0; k < 512; k++) z[k] = 0;
            *pe = (uint64_t)f | 3;
        }
        ((uint64_t *)(uintptr_t)(*pe & ~0xFFFULL))[(va >> 21) & 511] = (p0 + (i << 21)) | 0x83 | 0x18;   /* present, writable, 2 MiB, PWT|PCD */
    }
    mmio_next += n << 21;
    uint64_t cr3; __asm__ volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3) : : "memory");
    return va0 + (a - p0);
}
