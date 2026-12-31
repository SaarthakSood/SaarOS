.section .text.start, "ax"
.global _start
_start:
    call main
    mov %eax, %ebx          /* exit(main()) */
    xor %eax, %eax
    int $0x80
1:  jmp 1b
.section .note.GNU-stack,"",@progbits
