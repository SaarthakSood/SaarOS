.section .text
.macro ISR_NOERR n
.global isr\n
isr\n:
    push $0
    push $\n
    jmp isr_common
.endm
.macro ISR_ERR n
.global isr\n
isr\n:
    push $\n
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR 8
ISR_NOERR 9
ISR_ERR 10
ISR_ERR 11
ISR_ERR 12
ISR_ERR 13
ISR_ERR 14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR 17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR 21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR 29
ISR_ERR 30
ISR_NOERR 31
ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47

isr_common:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15
    cld
    mov %rsp, %rdi                     /* regs_t* (15 regs + int_no/err + 5-qword CPU frame = 176 bytes: keeps rsp 16-aligned) */
    call isr_handler
.global isr_return
isr_return:
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    add $16, %rsp                      /* int_no + error code */
    iretq

/* void gdt_flush(struct gdt_ptr *rdi): load the final GDT and reload CS with a far return */
.global gdt_flush
gdt_flush:
    lgdt (%rdi)
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    pushq $0x08
    lea 1f(%rip), %rax
    push %rax
    lretq
1:  ret

.global idt_load
idt_load:
    lidt (%rdi)
    ret

.section .data
.balign 8
.global isr_stub_table
isr_stub_table:
    .quad isr0
    .quad isr1
    .quad isr2
    .quad isr3
    .quad isr4
    .quad isr5
    .quad isr6
    .quad isr7
    .quad isr8
    .quad isr9
    .quad isr10
    .quad isr11
    .quad isr12
    .quad isr13
    .quad isr14
    .quad isr15
    .quad isr16
    .quad isr17
    .quad isr18
    .quad isr19
    .quad isr20
    .quad isr21
    .quad isr22
    .quad isr23
    .quad isr24
    .quad isr25
    .quad isr26
    .quad isr27
    .quad isr28
    .quad isr29
    .quad isr30
    .quad isr31
    .quad isr32
    .quad isr33
    .quad isr34
    .quad isr35
    .quad isr36
    .quad isr37
    .quad isr38
    .quad isr39
    .quad isr40
    .quad isr41
    .quad isr42
    .quad isr43
    .quad isr44
    .quad isr45
    .quad isr46
    .quad isr47

/* ---- user mode ---- */
.section .text
ISR_NOERR 128                          /* int 0x80 */

/* Linux SYSCALL entry (LSTAR). rcx = user rip, r11 = user rflags, interrupts already masked by SFMASK. Builds the same trap frame int 0x80 would
 * (int_no 129) on the kernel stack and shares isr_common, so the return path is the normal iretq. */
.global syscall_entry
syscall_entry:
    mov %rsp, lx_user_rsp(%rip)
    mov tss_entry+4(%rip), %rsp
    pushq $0x23                        /* ss */
    pushq lx_user_rsp(%rip)            /* rsp */
    push %r11                          /* rflags */
    pushq $0x1B                        /* cs */
    push %rcx                          /* rip */
    pushq $0                           /* err */
    pushq $129                         /* int_no */
    jmp isr_common

/* void switch_to(uint64_t *old_ksp [rdi], uint64_t new_ksp [rsi]): cooperative kernel-stack switch (callee-saved registers only) */
.global switch_to
switch_to:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, (%rdi)
    mov %rsi, %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    ret

/* uint32_t enter_user(uint64_t entry [rdi], uint64_t user_rsp [rsi]): runs ring-3 code until it exits; returns its exit code */
.global enter_user
enter_user:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, saved_krsp(%rip)
    mov %rsp, tss_entry+4(%rip)        /* TSS.rsp0: ring-3 traps land just below the saved registers */
    mov $0x23, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    pushq $0x23                        /* ss */
    push %rsi                          /* rsp */
    pushfq
    pop %rax
    or $0x200, %rax                    /* IF = 1 */
    push %rax
    pushq $0x1B                        /* cs (64-bit user code) */
    push %rdi                          /* rip */
    xor %eax, %eax                     /* do not leak kernel register values to user code */
    xor %ebx, %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    xor %esi, %esi
    xor %edi, %edi
    xor %ebp, %ebp
    xor %r8d, %r8d
    xor %r9d, %r9d
    xor %r10d, %r10d
    xor %r11d, %r11d
    xor %r12d, %r12d
    xor %r13d, %r13d
    xor %r14d, %r14d
    xor %r15d, %r15d
    iretq

/* void leave_user(uint32_t code [edi]): abandon the trap frame and return from enter_user */
.global leave_user
leave_user:
    mov saved_krsp(%rip), %rsp
    mov $0x10, %cx
    mov %cx, %ds
    mov %cx, %es
    mov %cx, %fs
    mov %cx, %gs
    mov %cx, %ss
    mov %edi, %eax
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    ret

.section .bss
.align 8
saved_krsp: .skip 8
lx_user_rsp: .skip 8

.section .note.GNU-stack,"",@progbits
