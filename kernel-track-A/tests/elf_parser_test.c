/* Host test for src/elf_parser.c: tools/run_host_tests.sh (links the Rust saar_elf crate from libsaaros_rust.a) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "elf_parser.h"

#define SZ 2048U
#define PHO 64U
#define DATA 1024U
#define PHS 56U
static uint8_t image[SZ];
static void p16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void p64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void build(unsigned nseg) {
    memset(image, 0, sizeof image);
    memcpy(image, "\x7f" "ELF", 4); image[4] = 2; image[5] = 1; image[6] = 1;
    p16(image + 16, 2); p16(image + 18, 62); p32(image + 20, 1); p64(image + 24, 0x400000); p64(image + 32, PHO);
    p16(image + 52, 64); p16(image + 54, PHS); p16(image + 56, (uint16_t)nseg);
    for (unsigned i = 0; i < nseg; i++) {
        uint8_t *ph = image + PHO + i * PHS;
        p32(ph, 1); p32(ph + 4, 5); p64(ph + 8, DATA); p64(ph + 16, 0x400000 + (uint64_t)i * 0x1000); p64(ph + 24, 0x400000 + (uint64_t)i * 0x1000);
        p64(ph + 32, 4); p64(ph + 40, 16); p64(ph + 48, 0x1000);
    }
    memcpy(image + DATA, "CODE", 4);
}
static int fails;
static void t(const char *name, int want, size_t len) {
    elf_info_t info; int got = elf_parse(image, len, &info);
    if (got == want) printf("[PASS] %s\n", name);
    else { printf("[FAIL] %s: want %d (%s), got %d (%s)\n", name, want, elf_strerror(want), got, elf_strerror(got)); fails++; }
}
#define SEG(o) (PHO + (o))
int main(void) {
    build(1); t("Valid ELF64", ELF_OK, SZ);
    { elf_info_t in; elf_parse(image, SZ, &in); if (in.nseg == 1 && in.entry == 0x400000 && in.seg[0].flags == (ELF_FLAG_R | ELF_FLAG_X) && in.seg[0].filesz == 4 && in.seg[0].memsz == 16) puts("[PASS] parsed fields"); else { puts("[FAIL] parsed fields"); fails++; } }
    build(1); image[0] = 0; t("Bad magic", ELF_E_MAGIC, SZ);
    build(1); t("Short file", ELF_E_SHORT, 63);
    build(1); image[4] = 1; t("ELF32 rejected", ELF_E_CLASS, SZ);
    build(1); image[5] = 2; t("Big-endian rejected", ELF_E_ENDIAN, SZ);
    build(1); image[6] = 0; t("Bad ident version", ELF_E_VERSION, SZ);
    build(1); p16(image + 16, 1); t("ET_REL rejected", ELF_E_TYPE, SZ);
    build(1); p16(image + 18, 3); t("Wrong machine", ELF_E_MACHINE, SZ);
    build(1); p32(image + 20, 2); t("Bad ELF version", ELF_E_VERSION, SZ);
    build(1); p16(image + 54, 32); t("Bad phentsize", ELF_E_PHENTSIZE, SZ);
    build(1); p64(image + 32, UINT64_MAX); t("PHDR offset overflow", ELF_E_OVERFLOW, SZ);
    build(1); p64(image + 32, 2000); t("PHDR table beyond EOF", ELF_E_PHDR, SZ);
    build(1); p64(image + SEG(8), 2040); p64(image + SEG(32), 16); t("Segment beyond EOF", ELF_E_SEGMENTS, SZ);
    build(1); p64(image + SEG(8), UINT64_MAX - 2); p64(image + SEG(32), 4); t("Segment offset overflow", ELF_E_OVERFLOW, SZ);
    build(1); p64(image + SEG(32), 32); p64(image + SEG(40), 16); t("filesz > memsz", ELF_E_FILESZ, SZ);
    build(1); p64(image + SEG(16), UINT64_MAX - 7); p64(image + SEG(40), 16); t("vaddr overflow", ELF_E_OVERFLOW, SZ);
    build(1); p64(image + SEG(16), ELF_KERNEL_HALF); p64(image + 24, ELF_KERNEL_HALF); t("Kernel-half segment", ELF_E_KERNEL, SZ);
    build(1); p64(image + SEG(16), ELF_KERNEL_HALF - 8); p64(image + 24, ELF_KERNEL_HALF - 8); t("Segment straddles kernel half", ELF_E_KERNEL, SZ);
    build(2); p64(image + SEG(PHS + 16), 0x400008); t("Overlapping segments", ELF_E_OVERLAP, SZ);
    build(1); p64(image + 24, 0x500000); t("Entry outside segment", ELF_E_ENTRY, SZ);
    build(1); p32(image + SEG(4), 4); t("Non-executable entry", ELF_E_ENTRY, SZ);
    build(1); p64(image + SEG(40), ELF_MAX_MEMORY + 1); t("Memory limit exceeded", ELF_E_MEMORY, SZ);
    build(1); p32(image + SEG(0), 0); t("Zero PT_LOAD", ELF_E_SEGMENTS, SZ);
    build(9); t("More than 8 segments", ELF_E_SEGMENTS, SZ);
    build(1); p16(image + 16, 3); t("ET_DYN accepted", ELF_OK, SZ);
    { elf_info_t in; if (elf_parse(NULL, SZ, &in) == ELF_E_SHORT) puts("[PASS] Null image"); else { puts("[FAIL] Null image"); fails++; } }
    build(1); if (elf_parse(image, SZ, NULL) == ELF_E_SHORT) puts("[PASS] Null output"); else { puts("[FAIL] Null output"); fails++; }
    { elf_info_t in; memset(&in, 0xAA, sizeof in); build(1); elf_parse(image, SZ, &in); int clean = 1; for (int i = in.nseg; i < ELF_MAX_SEGMENTS; i++) if (in.seg[i].vaddr || in.seg[i].flags) clean = 0;
      if (clean) puts("[PASS] unused segment slots are zero"); else { puts("[FAIL] unused segment slots are zero"); fails++; } }
    /* elf_validate(): same rules with the program headers in a separate buffer and the true file length (what linux.c uses) */
    { elf_info_t in; build(2);
      int a = elf_validate(image, image + 64, SZ, &in), b = elf_validate(image, image + 64, 64, &in), c = elf_validate(image, image + 64, 1U << 30, &in);
      if (a == ELF_OK && b == ELF_E_PHDR && c == ELF_OK) puts("[PASS] elf_validate: file length decides whether the phdr table / segments fit"); else { printf("[FAIL] elf_validate file length (%d %d %d)\n", a, b, c); fails++; }
      build(1); p64(image + 64 + 16, 0xFFFFFFFFFFFFF000ULL); p64(image + 64 + 40, 0x2000);       /* vaddr + memsz wraps around 2^64 */
      if (elf_validate(image, image + 64, SZ, &in) == ELF_E_OVERFLOW) puts("[PASS] elf_validate: vaddr + memsz overflow rejected"); else { puts("[FAIL] elf_validate overflow"); fails++; }
      build(1); p64(image + 64 + 40, 0);                                                         /* empty PT_LOAD: skipped, so no segment is left */
      if (elf_validate(image, image + 64, SZ, &in) == ELF_E_SEGMENTS) puts("[PASS] elf_validate: empty segment skipped"); else { puts("[FAIL] elf_validate empty segment"); fails++; } }
    /* fuzz: random byte flips / truncations of a valid image must never crash (run with -fsanitize=address,undefined) */
    { unsigned seed = 12345; elf_info_t in; int ok = 0;
      for (int it = 0; it < 200000; it++) {
          build(1 + it % 8); int flips = 1 + it % 6;
          for (int f = 0; f < flips; f++) { seed = seed * 1664525u + 1013904223u; image[(seed >> 8) % 256] = (uint8_t)(seed >> 3); }
          seed = seed * 1664525u + 1013904223u; size_t len = (it % 7 == 0) ? (seed >> 8) % SZ : SZ;
          if (elf_parse(image, len, &in) == ELF_OK) { ok++; for (int s = 0; s < in.nseg; s++) if (in.seg[s].offset + in.seg[s].filesz > len || in.seg[s].vaddr + in.seg[s].memsz > ELF_KERNEL_HALF) { puts("[FAIL] fuzz: accepted bad segment"); fails++; } }
      }
      printf("[PASS] fuzz: 200000 mutated images, no crash (%d accepted)\n", ok); }
    FILE *f = fopen("/bin/true", "rb");
    if (!f) puts("[SKIP] /bin/true not available");
    else { fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *d = malloc((size_t)n);
        if (d && fread(d, 1, (size_t)n, f) == (size_t)n) { elf_info_t in; int rc = elf_parse(d, (size_t)n, &in); if (rc == ELF_OK) printf("[PASS] /bin/true smoke (%d segments)\n", in.nseg); else { printf("[FAIL] /bin/true smoke: %s\n", elf_strerror(rc)); fails++; } }
        free(d); fclose(f); }
    printf("elf parser test: %d failure(s)\n", fails); return fails ? 1 : 0;
}
