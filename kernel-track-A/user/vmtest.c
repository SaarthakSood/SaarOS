#include "lib.h"
/* Demand paging + mprotect from ring 3. Returns 1..4 if a pre-check fails; the final write to a PROT_READ page must page-fault (kernel kills us: 0xDEAD000E). */
int main(void) {
    volatile unsigned char *p = mmap(3 * 4096, PROT_READ | PROT_WRITE);
    if (p == (volatile unsigned char *)-1 || (unsigned long)p < 0x8000000000ul) return 1;   /* VMM region starts at 512 GiB */
    p[0] = 0x11; p[4096] = 0x22; p[2 * 4096 + 4095] = 0x33;          /* three first-touch faults, handled by the kernel */
    if (p[0] != 0x11 || p[4096] != 0x22 || p[2 * 4096 + 4095] != 0x33 || p[5] != 0) return 2;   /* fresh pages are zeroed */
    if (mprotect((void *)p, 4096, PROT_READ) != 0) return 3;
    if (p[0] != 0x11) return 4;                                        /* still readable */
    if (munmap((void *)(p + 4096), 4096) != 0) return 5;               /* punch a hole in the middle */
    if (munmap((void *)p, 4096) != 0 || munmap((void *)(p + 8192), 4096) != 0) return 6;
    volatile unsigned char *q = mmap(4096, PROT_READ);
    if (q == (volatile unsigned char *)-1) return 7;
    q[0] = 1;                                                          /* write to read-only page -> #PF -> process killed */
    return 99;                                                         /* never reached */
}
