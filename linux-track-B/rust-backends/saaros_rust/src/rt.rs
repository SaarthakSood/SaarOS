//! Runtime glue for the freestanding kernel build. The C kernel must provide:
//!   void *saar_kmalloc(size_t size, size_t align);
//!   void  saar_kfree(void *p, size_t size, size_t align);
//!   void  saar_kpanic(const char *msg, size_t len);   // never returns
use core::alloc::{GlobalAlloc, Layout};

extern "C" {
    fn saar_kmalloc(size: usize, align: usize) -> *mut u8;
    fn saar_kfree(p: *mut u8, size: usize, align: usize);
    fn saar_kpanic(msg: *const u8, len: usize) -> !;
}

struct KernelAlloc;

unsafe impl GlobalAlloc for KernelAlloc {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 {
        saar_kmalloc(l.size(), l.align())
    }
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) {
        saar_kfree(p, l.size(), l.align())
    }
}

#[global_allocator]
static ALLOC: KernelAlloc = KernelAlloc;

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    const M: &[u8] = b"rust panic";
    unsafe { saar_kpanic(M.as_ptr(), M.len()) }
}
