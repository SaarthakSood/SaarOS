/* SaarOS x86_64 boot: GRUB/QEMU (multiboot 1) enters in 32-bit protected mode. This stub checks for long mode,
 * builds a 4-level identity map of the first 4 GiB (2 MiB pages), switches to 64-bit mode and calls kmain(magic, mbi). */
.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0x00000007          /* page-align modules + memory info + video mode request (GRUB sets GOP/VBE linear fb) */
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

.section .multiboot, "a"
.align 4
.long MB_MAGIC
.long MB_FLAGS
.long MB_CHECKSUM
.long 0, 0, 0, 0, 0                /* address fields (unused: ELF) */
.long 0, 0, 0, 32                /* mode_type 0 = linear, width/height 0 = no preference, depth 32 */

.section .bss
.align 4096
.global boot_pml4, boot_pdpt, boot_pd
boot_pml4: .skip 4096
boot_pdpt: .skip 4096
boot_pd:   .skip 4096 * 4            /* 4 page directories = 2048 x 2 MiB = 4 GiB */
.align 16
mb_magic: .skip 4
mb_info:  .skip 4
.align 4096                          /* page aligned: the lowest page becomes a guard page (paging_guard_stack) */
.global boot_stack_bottom
boot_stack_bottom: .skip 32768
.global boot_stack_top
boot_stack_top:

.section .rodata
.align 8
boot_gdt:
    .quad 0
    .quad 0x00AF9A000000FFFF         /* 0x08: 64-bit kernel code (L=1) */
    .quad 0x00CF92000000FFFF         /* 0x10: kernel data */
boot_gdt_end:
boot_gdt_ptr:
    .word boot_gdt_end - boot_gdt - 1
    .long boot_gdt
    .long 0
msg_nolm: .asciz "SaarOS: this CPU has no 64-bit mode (long mode). Boot halted."

.code32
.section .text
.global _start
_start:
    cli
    cld
    mov %eax, mb_magic
    mov %ebx, mb_info
    mov $boot_stack_top, %esp

    /* long mode available? CPUID 0x80000001, EDX bit 29 */
    mov $0x80000000, %eax
    cpuid
    cmp $0x80000001, %eax
    jb  .Lno_lm
    mov $0x80000001, %eax
    cpuid
    test $(1 << 29), %edx
    jz  .Lno_lm

    /* clear the six table pages */
    mov $boot_pml4, %edi
    xor %eax, %eax
    mov $(6 * 4096 / 4), %ecx
    rep stosl

    /* PML4[0] -> PDPT, PDPT[0..3] -> PD0..PD3. Present|Write; User only on the first two levels' entry 0 so the
     * user window (set per-2MiB-page below) can be reached from ring 3 while everything else stays supervisor-only. */
    mov $boot_pdpt, %eax
    or  $0x07, %eax
    mov %eax, boot_pml4
    mov $0, %ecx
1:  mov %ecx, %eax
    shl $12, %eax
    add $boot_pd, %eax
    or  $0x07, %eax                  /* P|W|U (leaf pages decide who may really touch memory) */
    mov %eax, boot_pdpt(,%ecx,8)
    inc %ecx
    cmp $4, %ecx
    jne 1b

    /* 2048 identity-mapped 2 MiB pages: P|W|PS */
    mov $0, %ecx
2:  mov %ecx, %eax
    shl $21, %eax
    or  $0x83, %eax
    mov %eax, boot_pd(,%ecx,8)
    inc %ecx
    cmp $2048, %ecx
    jne 2b
    orl $0x04, boot_pd + 4 * 8       /* 0x00800000..0x00BFFFFF = the ring-3 window: add U/S */
    orl $0x04, boot_pd + 5 * 8

    mov $boot_pml4, %eax
    mov %eax, %cr3
    mov %cr4, %eax
    or  $0x20, %eax                  /* CR4.PAE */
    mov %eax, %cr4
    mov $0xC0000080, %ecx            /* EFER */
    rdmsr
    or  $0x100, %eax                 /* LME */
    wrmsr
    mov %cr0, %eax
    or  $0x80000001, %eax            /* PG | PE */
    mov %eax, %cr0
    lgdt boot_gdt_ptr
    ljmp $0x08, $long_entry

.Lno_lm:                             /* print the message on the VGA text screen and stop */
    mov $msg_nolm, %esi
    mov $0xB8000, %edi
3:  movzbl (%esi), %eax
    test %al, %al
    jz  4f
    or  $0x4F00, %eax
    mov %ax, (%edi)
    add $2, %edi
    inc %esi
    jmp 3b
4:  cli
    hlt
    jmp 4b

.code64
long_entry:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    mov $boot_stack_top, %rsp
    xor %ebp, %ebp
    mov mb_magic, %edi               /* zero-extends */
    mov mb_info, %esi
    call kmain
5:  cli
    hlt
    jmp 5b

.section .note.GNU-stack,"",@progbits
