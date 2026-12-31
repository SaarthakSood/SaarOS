#include "kernel.h"

/* Virtual memory manager: 4 KiB pages in 0x8000000000..0xFFFFFFFFFF (PML4 slot 1), reached by a real 4-level walk.
 * Everything below 4 GiB stays the boot identity map (2 MiB pages), so page-table frames from the PMM are directly usable.
 * mmap() only reserves address space (a VMA); frames are allocated on first touch by the page-fault handler (demand paging).
 * There is one address space (one user process at a time), so mapped pages are ring-3 accessible and are dropped when the program ends. */
#define PTE_P    0x001ull
#define PTE_W    0x002ull
#define PTE_U    0x004ull
#define PTE_COW  0x400ull               /* software bit: frame is shared with another address space; write fault = copy (or reclaim when we are the last owner) */
#define PTE_SHR  0x800ull               /* software bit: MAP_SHARED page - fork keeps ONE writable frame in both spaces (no COW) */
#define PTE_HAS  0x200ull               /* software bit: this PTE owns a physical frame (even when P is cleared by PROT_NONE) */
#define ADDR_MASK 0x000FFFFFFFFFF000ull
#define PAGE     4096ull
#define MAX_VMA  256
#define VMM_SLOT ((VMM_BASE >> 39) & 511)

typedef struct { uint64_t start, end; int prot; bool used; } vma_t;   /* [start, end) */
/* v8.13 stage 2: one vm_space_t per Linux process (own PML4, own PDPT/PD for the first GiB, own frames for the 4 MiB window, own VMAs).
 * The boot space (boot_pml4) keeps the old behaviour: window = identity-mapped 2 MiB pages, used by native apps and the kernel. */
struct vm_space {
    uint64_t *pml4, *pdpt0, *pd0, *win_pt[2];
    vma_t vmas[MAX_VMA];
    uint64_t mapped_pages;
    bool own;                      /* true: private window + page tables owned by this space */
};
static struct vm_space boot_space, *cur = &boot_space;

static inline void invlpg(uint64_t va) { __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory"); }
static inline uint64_t *tbl(uint64_t e) { return (uint64_t *)(uintptr_t)(e & ADDR_MASK); }

void vmm_init(void) {
    cur = &boot_space; boot_space.own = false;
    cur->pml4 = paging_pml4();
    cur->pml4[VMM_SLOT] = 0;                                                    /* nothing mapped yet */
    memset(cur->vmas, 0, sizeof(cur->vmas));
    cur->mapped_pages = 0;
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" : : : "rax", "memory");
}

/* next level of the walk: returns the table behind entry 'idx' of 'parent', allocating a zeroed one when create is set */
static uint64_t *next_level(uint64_t *parent, int idx, bool create) {
    if (!(parent[idx] & PTE_P)) {
        if (!create) return NULL;
        uint32_t f = pmm_alloc_frame();
        if (!f) return NULL;
        memset((void *)(uintptr_t)f, 0, PAGE);
        parent[idx] = (uint64_t)f | PTE_P | PTE_W | PTE_U;
    }
    return tbl(parent[idx]);
}
/* the level-1 table (512 PTEs) that covers va */
static uint64_t *get_pt(uint64_t va, bool create) {
    uint64_t *pdpt = next_level(cur->pml4, (int)((va >> 39) & 511), create);   if (!pdpt) return NULL;
    uint64_t *pd   = next_level(pdpt, (int)((va >> 30) & 511), create);   if (!pd) return NULL;
    return next_level(pd, (int)((va >> 21) & 511), create);
}

static bool in_region(uint64_t a, uint64_t len) { return a >= VMM_BASE && a + len > a && a + len <= VMM_END; }

static vma_t *find_vma(uint64_t addr) {
    for (int i = 0; i < MAX_VMA; i++) if (cur->vmas[i].used && addr >= cur->vmas[i].start && addr < cur->vmas[i].end) return &cur->vmas[i];
    return NULL;
}
static vma_t *new_vma(void) {
    for (int i = 0; i < MAX_VMA; i++) if (!cur->vmas[i].used) return &cur->vmas[i];
    return NULL;
}
static uint64_t pte_flags(int prot) { return PTE_U | ((prot & VMM_PROT_WRITE) ? PTE_W : 0); }

/* drop one page: free its frame, clear the PTE */
static void drop_page(uint64_t va) {
    uint64_t *pt = get_pt(va, false);
    if (!pt) return;
    uint64_t *e = &pt[(va >> 12) & 511];
    if (*e & PTE_HAS) { pmm_free_frame((uint32_t)(*e & ADDR_MASK)); cur->mapped_pages--; }
    *e = 0;
    invlpg(va);
}

/* split a VMA in two at 'at' (page aligned, strictly inside it). false if no free slot. */
static bool split_vma(vma_t *v, uint64_t at) {
    if (at <= v->start || at >= v->end) return true;
    vma_t *n = new_vma();
    if (!n) return false;
    *n = (vma_t){ at, v->end, v->prot, true };
    v->end = at;
    return true;
}

uint64_t vmm_mmap(uint64_t len, int prot) {
    if (!len || len > (VMM_END - VMM_BASE) || (prot & ~(VMM_PROT_READ | VMM_PROT_WRITE))) return 0;
    len = (len + PAGE - 1) & ~(PAGE - 1);
    vma_t *slot = new_vma();
    if (!slot) return 0;
    uint64_t cand = VMM_BASE;
    for (bool moved = true; moved; ) {                                         /* first fit: bump past any VMA we would overlap */
        moved = false;
        for (int i = 0; i < MAX_VMA; i++)
            if (cur->vmas[i].used && cand < cur->vmas[i].end && cand + len > cur->vmas[i].start) { cand = cur->vmas[i].end; moved = true; }
        if (cand + len > VMM_END || cand + len < cand) return 0;
    }
    *slot = (vma_t){ cand, cand + len, prot, true };
    return cand;
}

uint64_t vmm_mmap_at(uint64_t addr, uint64_t len, int prot, bool replace) {
    if (!len || (addr & (PAGE - 1)) || (prot & ~(VMM_PROT_READ | VMM_PROT_WRITE))) return 0;
    len = (len + PAGE - 1) & ~(PAGE - 1);
    if (!in_region(addr, len)) return 0;
    if (replace) { if (!new_vma() || vmm_munmap(addr, len) < 0) return 0; }
    else for (int i = 0; i < MAX_VMA; i++) if (cur->vmas[i].used && addr < cur->vmas[i].end && addr + len > cur->vmas[i].start) return 0;
    vma_t *slot = new_vma(); if (!slot) return 0;
    *slot = (vma_t){ addr, addr + len, prot, true };
    return addr;
}

/* mremap: shrink in place, grow in place when the next pages are free, otherwise (maymove) move the page-table entries to a new range, no copying */
uint64_t vmm_mremap(uint64_t old, uint64_t oldsz, uint64_t newsz, bool maymove) {
    if (!oldsz || !newsz || (old & (PAGE - 1))) return 0;
    oldsz = (oldsz + PAGE - 1) & ~(PAGE - 1); newsz = (newsz + PAGE - 1) & ~(PAGE - 1);
    if (!in_region(old, oldsz)) return 0;
    vma_t *v = find_vma(old); if (!v || v->end < old + oldsz) return 0;
    int prot = v->prot;
    if (newsz == oldsz) return old;
    if (newsz < oldsz) return vmm_munmap(old + newsz, oldsz - newsz) == 0 ? old : 0;
    if (vmm_mmap_at(old + oldsz, newsz - oldsz, prot, false)) return old;
    if (!maymove) return 0;
    uint64_t nw = vmm_mmap(newsz, prot); if (!nw) return 0;
    for (uint64_t off = 0; off < oldsz; off += PAGE) {
        uint64_t *spt = get_pt(old + off, false); if (!spt) continue;
        uint64_t e = spt[((old + off) >> 12) & 511]; if (!(e & PTE_HAS)) continue;
        uint64_t *dpt = get_pt(nw + off, true); if (!dpt) continue;
        dpt[((nw + off) >> 12) & 511] = e; spt[((old + off) >> 12) & 511] = 0; invlpg(old + off);
    }
    vmm_munmap(old, oldsz);                                                    /* frames already moved: nothing is freed twice */
    return nw;
}

int vmm_munmap(uint64_t addr, uint64_t len) {
    if ((addr & (PAGE - 1)) || !len || !in_region(addr, len)) return -1;
    len = (len + PAGE - 1) & ~(PAGE - 1);
    uint64_t end = addr + len;
    for (int i = 0; i < MAX_VMA; i++) {                                        /* make sure a middle-cut has a slot BEFORE touching anything */
        vma_t *v = &cur->vmas[i];
        if (v->used && v->start < addr && v->end > end && !new_vma()) return -1;
    }
    for (uint64_t p = addr; p < end; p += PAGE) drop_page(p);
    for (int i = 0; i < MAX_VMA; i++) {
        vma_t *v = &cur->vmas[i];
        if (!v->used || v->end <= addr || v->start >= end) continue;
        if (v->start >= addr && v->end <= end) v->used = false;                /* fully covered */
        else if (v->start >= addr) v->start = end;                             /* cut the front */
        else if (v->end <= end) v->end = addr;                                 /* cut the back */
        else { split_vma(v, end); v->end = addr; }                             /* cut the middle */
    }
    return 0;
}

int vmm_mprotect(uint64_t addr, uint64_t len, int prot) {
    if ((addr & (PAGE - 1)) || !len || !in_region(addr, len) || (prot & ~(VMM_PROT_READ | VMM_PROT_WRITE))) return -1;
    len = (len + PAGE - 1) & ~(PAGE - 1);
    uint64_t end = addr + len;
    for (uint64_t p = addr; p < end; ) {                                       /* the whole range must already be mapped by VMAs */
        vma_t *v = find_vma(p);
        if (!v) return -1;
        p = v->end;
    }
    for (int i = 0; i < MAX_VMA; i++) {                                        /* isolate [addr,end) into its own VMAs */
        vma_t *v = &cur->vmas[i];
        if (!v->used || v->end <= addr || v->start >= end) continue;
        if (v->start < addr && !split_vma(v, addr)) return -1;
    }
    for (int i = 0; i < MAX_VMA; i++) {
        vma_t *v = &cur->vmas[i];
        if (!v->used || v->end <= addr || v->start >= end) continue;
        if (v->end > end && !split_vma(v, end)) return -1;
    }
    for (int i = 0; i < MAX_VMA; i++) {
        vma_t *v = &cur->vmas[i];
        if (!v->used || v->start < addr || v->end > end) continue;
        v->prot = prot;
        for (uint64_t p = v->start; p < v->end; p += PAGE) {                   /* update pages that already have a frame */
            uint64_t *pt = get_pt(p, false);
            if (!pt) continue;
            uint64_t *e = &pt[(p >> 12) & 511];
            if (!(*e & PTE_HAS)) continue;
            uint64_t frame = *e & ADDR_MASK;
            *e = frame | PTE_HAS | (*e & (PTE_COW | PTE_SHR)) | (prot ? (PTE_P | pte_flags(prot)) : 0);     /* PROT_NONE: not present, frame kept */
            if (*e & PTE_COW) *e &= ~PTE_W;                                    /* shared page stays read-only until the first write copies it */
            invlpg(p);
        }
    }
    return 0;
}

/* #PF resolver. true = the fault was a first touch (or re-touch) of a valid mapping and is fixed; the instruction can be retried. */
static bool cow_resolve(uint64_t *pte, uint64_t va) {            /* write to a shared page: private copy, or just re-enable write when nobody else maps it */
    uint64_t e = *pte; uint32_t frame = (uint32_t)(e & ADDR_MASK);
    if (pmm_ref_get(frame) <= 1) { *pte = (e & ~PTE_COW) | PTE_W; invlpg(va); return true; }
    uint32_t nf = pmm_alloc_frame(); if (!nf) return false;
    memcpy((void *)(uintptr_t)nf, (void *)(uintptr_t)frame, PAGE);
    *pte = (uint64_t)nf | (e & 0xFFF & ~PTE_COW) | PTE_W;
    pmm_free_frame(frame);                                          /* drop our reference to the shared frame */
    invlpg(va); return true;
}
bool vmm_handle_fault(uint64_t addr, uint64_t err) {
    if ((err & 3) == 3) {                                            /* write to a present page: copy-on-write? */
        uint64_t *pte = NULL;
        if (cur->own && addr >= USER_BASE && addr < USER_BASE + USER_SIZE) pte = &cur->win_pt[(addr - USER_BASE) >> 21][(addr >> 12) & 511];
        else if (cur->pml4 && in_region(addr, 1)) {
            vma_t *v = find_vma(addr);
            uint64_t *pt = v && (v->prot & VMM_PROT_WRITE) ? get_pt(addr, false) : NULL;
            if (pt) pte = &pt[(addr >> 12) & 511];
        }
        if (pte && (*pte & PTE_P) && (*pte & PTE_COW)) return cow_resolve(pte, addr & ~(PAGE - 1));
        return false;
    }
    if (cur->own && addr >= USER_BASE && addr < USER_BASE + USER_SIZE) {        /* private window: demand-zero 4 KiB page */
        if (err & 1) return false;
        uint64_t *pte = &cur->win_pt[(addr - USER_BASE) >> 21][(addr >> 12) & 511];
        uint32_t f = pmm_alloc_frame(); if (!f) return false;
        memset((void *)(uintptr_t)f, 0, PAGE);
        *pte = (uint64_t)f | PTE_P | PTE_W | PTE_U | PTE_HAS;
        invlpg(addr & ~(PAGE - 1)); cur->mapped_pages++;
        return true;
    }
    if (!cur->pml4 || !in_region(addr, 1) || (err & 1)) return false;               /* protection violation: genuine fault */
    vma_t *v = find_vma(addr);
    if (!v || !v->prot) return false;
    uint64_t page = addr & ~(PAGE - 1);
    uint64_t *pt = get_pt(page, true);
    if (!pt) return false;
    uint32_t f = pmm_alloc_frame();
    if (!f) return false;
    memset((void *)(uintptr_t)f, 0, PAGE);
    pt[(page >> 12) & 511] = (uint64_t)f | PTE_P | PTE_HAS | pte_flags(v->prot);
    invlpg(page);
    cur->mapped_pages++;
    return true;
}

bool vmm_user_ok(uint64_t addr, uint64_t len, bool write) {
    if (!in_region(addr, len ? len : 1)) return false;
    for (uint64_t p = addr; p < addr + len; ) {
        vma_t *v = find_vma(p);
        if (!v || !v->prot || (write && !(v->prot & VMM_PROT_WRITE))) return false;
        p = v->end;
    }
    return true;
}

uint64_t vmm_translate(uint64_t va) {                                          /* physical address, 0 = not mapped right now */
    if (!cur->pml4 || !in_region(va, 1)) return 0;
    uint64_t *pt = get_pt(va, false);
    if (!pt) return 0;
    uint64_t e = pt[(va >> 12) & 511];
    return (e & PTE_P) ? ((e & ADDR_MASK) | (va & 0xFFF)) : 0;
}

int vmm_mark_shared(uint64_t addr, uint64_t len) {                            /* every page must already own a frame (caller touched it) */
    if ((addr & (PAGE - 1)) || !in_region(addr, len)) return -1;
    for (uint64_t p = addr; p < addr + len; p += PAGE) {
        uint64_t *pt = get_pt(p, false); if (!pt || !(pt[(p >> 12) & 511] & PTE_HAS)) return -1;
        pt[(p >> 12) & 511] |= PTE_SHR;
    }
    return 0;
}
bool vmm_is_shared(uint64_t va) {
    if (!cur->pml4 || !in_region(va, 1)) return false;
    uint64_t *pt = get_pt(va, false); if (!pt) return false;
    return (pt[(va >> 12) & 511] & PTE_SHR) != 0;
}
uint32_t vmm_mapped_pages(void) { return (uint32_t)cur->mapped_pages; }

/* free every frame + table below PML4 slot 1 of a space */
static void free_vmm_tree(struct vm_space *s) {
    if (!(s->pml4[VMM_SLOT] & PTE_P)) return;
    uint64_t *pdpt = tbl(s->pml4[VMM_SLOT]);
    for (int a = 0; a < 512; a++) {
        if (!(pdpt[a] & PTE_P)) continue;
        uint64_t *pd = tbl(pdpt[a]);
        for (int b = 0; b < 512; b++) {
            if (!(pd[b] & PTE_P)) continue;
            uint64_t *pt = tbl(pd[b]);
            for (int c = 0; c < 512; c++) if (pt[c] & PTE_HAS) pmm_free_frame((uint32_t)(pt[c] & ADDR_MASK));
            pmm_free_frame((uint32_t)(pd[b] & ADDR_MASK));
        }
        pmm_free_frame((uint32_t)(pdpt[a] & ADDR_MASK));
    }
    pmm_free_frame((uint32_t)(s->pml4[VMM_SLOT] & ADDR_MASK));
    s->pml4[VMM_SLOT] = 0;
}

void vmm_reset_user(void) {                                                    /* program ended: give everything back */
    if (!cur->pml4) return;
    free_vmm_tree(cur);
    for (int i = 0; i < MAX_VMA; i++) cur->vmas[i].used = false;
    cur->mapped_pages = 0;
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" : : : "rax", "memory");
}

/* ---- address spaces (Linux processes) ---- */
static uint64_t *new_zero_frame(void) {
    uint32_t f = pmm_alloc_frame(); if (!f) return NULL;
    memset((void *)(uintptr_t)f, 0, PAGE); return (uint64_t *)(uintptr_t)f;
}
vm_space_t *vmm_space_new(void) {
    struct vm_space *s = kmalloc(sizeof *s); if (!s) return NULL;
    memset(s, 0, sizeof *s); s->own = true;
    uint64_t *bp = paging_pml4();
    s->pml4 = new_zero_frame(); s->pdpt0 = new_zero_frame(); s->pd0 = new_zero_frame();
    s->win_pt[0] = new_zero_frame(); s->win_pt[1] = new_zero_frame();
    if (!s->pml4 || !s->pdpt0 || !s->pd0 || !s->win_pt[0] || !s->win_pt[1]) { vmm_space_destroy(s); return NULL; }
    memcpy(s->pml4, bp, PAGE);
    s->pml4[VMM_SLOT] = 0;
    uint64_t *bpdpt = tbl(bp[0]);
    memcpy(s->pdpt0, bpdpt, PAGE);
    memcpy(s->pd0, tbl(bpdpt[0]), PAGE);
    s->pml4[0] = (uint64_t)(uintptr_t)s->pdpt0 | PTE_P | PTE_W | PTE_U;
    s->pdpt0[0] = (uint64_t)(uintptr_t)s->pd0 | PTE_P | PTE_W | PTE_U;
    s->pd0[USER_BASE >> 21] = (uint64_t)(uintptr_t)s->win_pt[0] | PTE_P | PTE_W | PTE_U;
    s->pd0[(USER_BASE >> 21) + 1] = (uint64_t)(uintptr_t)s->win_pt[1] | PTE_P | PTE_W | PTE_U;
    return s;
}
void vmm_space_destroy(vm_space_t *s) {
    if (!s || s == &boot_space || s == cur) return;                            /* never free the live space */
    for (int w = 0; w < 2; w++) if (s->win_pt[w]) {
        for (int i = 0; i < 512; i++) if (s->win_pt[w][i] & PTE_HAS) pmm_free_frame((uint32_t)(s->win_pt[w][i] & ADDR_MASK));
        pmm_free_frame((uint32_t)(uintptr_t)s->win_pt[w]);
    }
    if (s->pml4) free_vmm_tree(s);
    if (s->pd0) pmm_free_frame((uint32_t)(uintptr_t)s->pd0);
    if (s->pdpt0) pmm_free_frame((uint32_t)(uintptr_t)s->pdpt0);
    if (s->pml4) pmm_free_frame((uint32_t)(uintptr_t)s->pml4);
    kfree(s);
}
/* share one PTE with the child copy-on-write: both entries lose W and gain COW, the frame gets another reference */
static void share_pte(uint64_t *src, uint64_t *dst) {
    uint64_t e = *src;
    pmm_ref_inc((uint32_t)(e & ADDR_MASK));
    if (e & PTE_SHR) { *dst = e; return; }                                     /* shared mapping: both sides keep writing the same frame */
    e = (e & ~PTE_W) | PTE_COW;
    *src = e; *dst = e;
}
vm_space_t *vmm_space_clone(vm_space_t *src) {                                 /* copy-on-write: no page is copied until one side writes to it */
    vm_space_t *d = vmm_space_new(); if (!d) return NULL;
    for (int w = 0; w < 2; w++)
        for (int i = 0; i < 512; i++) {
            if (!(src->win_pt[w][i] & PTE_P)) continue;
            share_pte(&src->win_pt[w][i], &d->win_pt[w][i]); d->mapped_pages++;
        }
    memcpy(d->vmas, src->vmas, sizeof d->vmas);
    struct vm_space *save = cur; bool ok = true;
    for (int v = 0; v < MAX_VMA && ok; v++) {
        if (!src->vmas[v].used) continue;
        for (uint64_t p = src->vmas[v].start; p < src->vmas[v].end; p += PAGE) {
            cur = src; uint64_t *spt = get_pt(p, false); cur = d;
            if (!spt || !(spt[(p >> 12) & 511] & PTE_HAS)) continue;
            uint64_t *dpt = get_pt(p, true);
            if (!dpt) { ok = false; break; }
            share_pte(&spt[(p >> 12) & 511], &dpt[(p >> 12) & 511]); d->mapped_pages++;
        }
    }
    cur = save;
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" : : : "rax", "memory");   /* parent's pages just became read-only: flush */
    if (!ok) { vmm_space_destroy(d); return NULL; }
    return d;
}
void vmm_switch(vm_space_t *s) {
    cur = s ? s : &boot_space;
    uint64_t cr3 = (uint64_t)(uintptr_t)cur->pml4;
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}
vm_space_t *vmm_current(void) { return cur; }
vm_space_t *vmm_boot_space(void) { return &boot_space; }
