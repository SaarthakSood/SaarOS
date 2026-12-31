#include "kernel.h"

#define MAGIC 0xA110C8EDu
typedef struct blk { uint32_t magic, size, free; struct blk *next; } __attribute__((aligned(16))) blk_t;   /* 32 bytes: payload stays 16-byte aligned */

static blk_t *head;
static uint32_t heap_bytes;

void heap_init(void) {
    uint32_t n, base = 0;
    for (n = 1024; n >= 16; n /= 2) { base = pmm_alloc_contiguous(n); if (base) break; }   /* try 4 MiB, halve on failure */
    if (!base) kpanic("heap: out of memory");
    heap_bytes = n * 4096;
    head = (blk_t *)(uintptr_t)base;
    head->magic = MAGIC; head->size = heap_bytes - sizeof(blk_t); head->free = 1; head->next = NULL;
}

void *kmalloc(size_t sz) {
    if (!sz || sz > heap_bytes) return NULL;                         /* also rejects sizes that would wrap in the rounding below */
    sz = (sz + 15) & ~(size_t)15;
    for (blk_t *b = head; b; b = b->next) {
        if (!b->free || b->size < sz) continue;
        if (b->size >= sz + sizeof(blk_t) + 16) {                    /* split */
            blk_t *n = (blk_t *)((uint8_t *)(b + 1) + sz);
            n->magic = MAGIC; n->size = b->size - sz - sizeof(blk_t); n->free = 1; n->next = b->next;
            b->next = n; b->size = sz;
        }
        b->free = 0;
        return b + 1;
    }
    return NULL;
}

void kfree(void *p) {
    if (!p) return;
    blk_t *b = (blk_t *)p - 1;
    if (b->magic != MAGIC || b->free) kpanic("kfree: invalid or double free");
    b->free = 1;
    for (blk_t *c = head; c && c->next; ) {                           /* coalesce neighbours */
        if (c->free && c->next->free) {
            c->next->magic = 0;
            c->size += sizeof(blk_t) + c->next->size;
            c->next = c->next->next;
        } else c = c->next;
    }
}

uint32_t heap_size(void) { return heap_bytes; }
uint32_t heap_free_bytes(void) { uint32_t s = 0; for (blk_t *b = head; b; b = b->next) if (b->free) s += b->size; return s; }
