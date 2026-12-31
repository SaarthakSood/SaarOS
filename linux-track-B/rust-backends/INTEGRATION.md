# SaarOS Rust backends: file manager + calculator

Crates: `saar_fm` (file manager), `saar_calc` (calculator), `saaros_rust` (bundles both into one `libsaaros_rust.a`).
Headers: `include/saar_fm.h`, `include/saar_calc.h`. Both crates are `no_std + alloc` capable.

## Build
Hosted (apps, web-OS server, tests):
    cargo build --release -p saaros_rust            # target/release/libsaaros_rust.a  (+ rlib)

Kernel (freestanding x86-64):
    rustup target add x86_64-unknown-none
    cargo build --release -p saaros_rust --no-default-features --features kernel_rt --target x86_64-unknown-none
Link `target/x86_64-unknown-none/release/libsaaros_rust.a` into the kernel. The C side must provide:
    void *saar_kmalloc(size_t size, size_t align);
    void  saar_kfree(void *p, size_t size, size_t align);
    void  saar_kpanic(const char *msg, size_t len);   /* never returns */
(Kernel code model: if the kernel is linked high-half, add `-C code-model=kernel` via RUSTFLAGS.)

## File manager
1. Kernel VFS: fill a `SaarVfsOps` table (stat / read_dir_at / read / write / mkdir / remove_file / remove_dir / rename)
   and call `saar_fm_new_c(&ops)`. Paths are absolute, `/`-separated. Callbacks return 0 or `-code`.
2. Everything else goes through the `saar_fm_*` calls: list/sort/filter, chdir/back/forward/up, mkdir, create,
   rename, copy, move (auto "name (1).ext" on clash), recursive delete, trash (persisted in /.trash), restore,
   clipboard copy/cut/paste, search (substring or glob), dir size, read/write.
3. Lists come back as JSON, free every returned `char*` with `saar_fm_free_string`.
4. For tests/UI dev use `saar_fm_new_mem()` or `saar_fm_new_host("/some/dir")` (sandboxed, symlinks refused).

## Calculator
`saar_calc_new()` then `saar_calc_eval(h, "2+3*4", out, sizeof out)`.
Supports + - * / ^ ** mod, % (percent), !, implicit multiplication (2pi, 3(4+1)), constants pi e tau phi ans mr,
variables (`x = 5`), sin/cos/tan/asin/acos/atan/atan2 (deg/rad/grad), sinh.., sqrt cbrt root ln log log2 exp abs floor
ceil round trunc fact ncr npr gcd lcm min max sum avg, bitwise & | xor ~ << >>, 0x/0b/0o literals,
memory (M+ M- MR MC), history JSON, base conversion (`saar_calc_format_base`).

## Notes
- Existing C calculator source was not provided: keep your UI, replace its eval call with `saar_calc_eval`.
- Tests are not included yet (build-first, as you prefer).
