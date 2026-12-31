OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)
SECTIONS
{
    . = 1M;
    kernel_start = .;
    .text   ALIGN(4K) : { *(.multiboot) *(.text*) }
    .rodata ALIGN(4K) : { *(.rodata*) }
    .data   ALIGN(4K) : { *(.data*) }
    .bss    ALIGN(4K) : { *(COMMON) *(.bss*) }
    kernel_end = .;
    /* initrd: embedded test programs + glibc files live ABOVE the 8-12 MiB user window (a bigger kernel image would be shadowed by it) */
    . = 0x1000000;
    initrd_start = .;
    .initrd : { *(.initrd) }
    initrd_end = .;
    /DISCARD/ : { *(.note.gnu.property) *(.eh_frame*) *(.comment) }
}
