#ifndef SAAROS_ELF_PARSER_H
#define SAAROS_ELF_PARSER_H
/* ELF64 validator/parser, implemented in Rust (linux-track-B/rust-backends/saar_elf; C symbol names saar_elf_*). linux.c's callback-based loader validates through elf_validate() before it maps anything. */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define ELF_MAX_SEGMENTS 8
#define ELF_FLAG_X 1U
#define ELF_FLAG_W 2U
#define ELF_FLAG_R 4U
#define ELF_KERNEL_HALF 0x0000800000000000ULL
#define ELF_MAX_MEMORY  (256ULL * 1024ULL * 1024ULL)

typedef struct { uint64_t vaddr, memsz, filesz, offset; uint32_t flags; } elf_seg_t;
typedef struct { uint64_t entry; int nseg; elf_seg_t seg[ELF_MAX_SEGMENTS]; } elf_info_t;

enum {
    ELF_OK = 0, ELF_E_MAGIC = -1, ELF_E_SHORT = -2, ELF_E_CLASS = -3, ELF_E_ENDIAN = -4, ELF_E_VERSION = -5, ELF_E_TYPE = -6,
    ELF_E_MACHINE = -7, ELF_E_PHENTSIZE = -8, ELF_E_PHDR = -9, ELF_E_SEGMENTS = -10, ELF_E_OVERFLOW = -11, ELF_E_FILESZ = -12,
    ELF_E_KERNEL = -13, ELF_E_OVERLAP = -14, ELF_E_ENTRY = -15, ELF_E_MEMORY = -16
};

int elf_parse(const uint8_t *img, size_t len, elf_info_t *out) __asm__("saar_elf_parse");
int elf_validate(const uint8_t *eh64, const uint8_t *phtab, uint64_t file_len, elf_info_t *out) __asm__("saar_elf_validate");   /* header + program-header bytes + true file size */
const char *elf_strerror(int error) __asm__("saar_elf_strerror");
#endif
