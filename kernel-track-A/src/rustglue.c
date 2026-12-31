/* Runtime glue for the freestanding Rust staticlib (saar_fm + saar_calc). Rust is built panic=abort, so unwinding hooks are stubs. */
#include "kernel.h"
void *saar_kmalloc(size_t size, size_t align) { return align > 16 ? 0 : kmalloc(size); }   /* heap payload is 16-byte aligned */
void  saar_kfree(void *p, size_t size, size_t align) { (void)size; (void)align; kfree(p); }
void  saar_kpanic(const char *msg, size_t len) { (void)len; kpanic(msg); }
int   bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
void  _Unwind_Resume(void *e) { (void)e; kpanic("rust unwind"); }
void  rust_eh_personality(void) {}
