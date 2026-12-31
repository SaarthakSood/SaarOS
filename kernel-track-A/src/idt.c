#include "kernel.h"
#include "port.h"
#include "proc.h"

struct idt_entry { uint16_t base_lo, sel; uint8_t ist, flags; uint16_t base_mid; uint32_t base_hi, zero; } __attribute__((packed));
struct idt_ptr   { uint16_t limit; uint64_t base; } __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr ip;
static irq_handler_t irq_handlers[16];
extern uint64_t isr_stub_table[48];
extern void isr128(void);
extern void idt_load(struct idt_ptr *);

static const char *exc_names[32] = {
    "Divide by zero", "Debug", "NMI", "Breakpoint", "Overflow", "Bound range", "Invalid opcode",
    "Device not available", "Double fault", "Coprocessor overrun", "Invalid TSS", "Segment not present",
    "Stack fault", "General protection fault", "Page fault", "Reserved", "x87 FPU error",
    "Alignment check", "Machine check", "SIMD FPU error", "Virtualization", "Control protection",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Hypervisor injection",
    "VMM communication", "Security", "Reserved"
};

static void set_gate(int n, uint64_t h, uint8_t flags, uint8_t ist) {
    idt[n].base_lo = h & 0xFFFF; idt[n].base_mid = (h >> 16) & 0xFFFF; idt[n].base_hi = (uint32_t)(h >> 32);
    idt[n].sel = 0x08; idt[n].ist = ist; idt[n].flags = flags; idt[n].zero = 0;   /* 0x8E: ring-0 interrupt gate, 0xEE: callable from ring 3 */
}

static void pic_remap(void) {
    outb(0x20, 0x11); io_wait(); outb(0xA0, 0x11); io_wait();
    outb(0x21, 0x20); io_wait(); outb(0xA1, 0x28); io_wait();   /* IRQ0-7 -> 32-39, IRQ8-15 -> 40-47 */
    outb(0x21, 0x04); io_wait(); outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait(); outb(0xA1, 0x01); io_wait();
    outb(0x21, 0xFF); outb(0xA1, 0xFF);                         /* mask everything until a handler is installed */
}
static void pic_unmask(int irq) {
    uint16_t port = irq < 8 ? 0x21 : 0xA1;
    if (irq >= 8) { outb(0x21, inb(0x21) & ~(1 << 2)); irq -= 8; }   /* cascade line */
    outb(port, inb(port) & ~(1 << irq));
}
static uint8_t pic_isr(uint16_t cmd_port) { outb(cmd_port, 0x0B); return inb(cmd_port); }

void idt_init(void) {
    for (int i = 0; i < 48; i++) set_gate(i, isr_stub_table[i], 0x8E, i == 8 ? 1 : 0);   /* #DF runs on its own IST stack */
    set_gate(128, (uint64_t)(uintptr_t)isr128, 0xEE, 0);                                  /* int 0x80 = system call */
    ip.limit = sizeof(idt) - 1; ip.base = (uint64_t)(uintptr_t)&idt;
    idt_load(&ip);
    pic_remap();
}

void irq_install_handler(int irq, irq_handler_t h) {
    if (irq < 0 || irq > 15 || !h) kpanic("irq_install_handler: bad irq or null handler");
    irq_handlers[irq] = h;
    pic_unmask(irq);
}

static uint64_t read_cr2(void) { uint64_t v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); return v; }

void isr_handler(regs_t *r) {
    if (r->int_no == 128) { syscall_handler(r); return; }
    if (r->int_no == 129) { linux_syscall(r); return; }                       /* Linux SYSCALL instruction (isr.S syscall_entry) */
    if (r->int_no == 14 && vmm_handle_fault(read_cr2(), r->err_code)) return;   /* demand paging: first touch of an mmap()ed page is not an error */
    if (r->int_no < 32) {
        if ((r->cs & 3) == 3) {                                  /* fault in ring 3: kill the process, kernel survives */
            if (proc_cur()) {                                    /* Linux process: a user signal handler may take the fault; otherwise terminate it with the matching signal */
                int sig = r->int_no == 6 ? 4 : (r->int_no == 0 || r->int_no == 16 || r->int_no == 19) ? 8 : r->int_no == 17 ? 7 : 11;
                if (linux_fault_signal(r, sig, r->int_no == 14 ? read_cr2() : r->rip, r->int_no == 14 ? 1 : 2)) return;   /* a user handler took it */
                kprintf("[kernel] user process killed: %s (int %u, err %x) at rip=%p\n", exc_names[r->int_no], (unsigned)r->int_no, (unsigned)r->err_code, (void *)r->rip);
                if (r->int_no == 14) kprintf("         faulting address %p\n", (void *)read_cr2());
                proc_exit(sig, 0xDEAD0000u | (uint32_t)r->int_no);
            }
            kprintf("[kernel] user process killed: %s (int %u, err %x) at rip=%p\n", exc_names[r->int_no], (unsigned)r->int_no, (unsigned)r->err_code, (void *)r->rip);
            if (r->int_no == 14) kprintf("         faulting address %p\n", (void *)read_cr2());
            usermode_exit(0xDEAD0000u | (uint32_t)r->int_no);
        }
        if (r->int_no == 3) { kprintf("[bp] breakpoint hit at rip=%p\n", (void *)r->rip); return; }
        vga_set_color(0x4F);
        if (r->int_no == 8 && paging_in_stack_guard(r->rsp)) kprintf("\n*** KERNEL STACK OVERFLOW (guard page hit) ***");
        kprintf("\n*** CPU EXCEPTION: %s (int %u, err %x) rip=%p ***\n", exc_names[r->int_no], (unsigned)r->int_no, (unsigned)r->err_code, (void *)r->rip);
        if (r->int_no == 14) kprintf("    faulting address (cr2) = %p\n", (void *)read_cr2());
        kprintf("    rax=%p rbx=%p rcx=%p rdx=%p\n    rsi=%p rdi=%p rbp=%p rsp=%p\nSystem halted.\n",
                (void *)r->rax, (void *)r->rbx, (void *)r->rcx, (void *)r->rdx, (void *)r->rsi, (void *)r->rdi, (void *)r->rbp, (void *)r->rsp);
        for (;;) __asm__ volatile("cli; hlt");
    }
    int irq = (int)r->int_no - 32;
    if (irq == 7  && !(pic_isr(0x20) & 0x80)) return;                       /* spurious master */
    if (irq == 15 && !(pic_isr(0xA0) & 0x80)) { outb(0x20, 0x20); return; } /* spurious slave */
    if (irq_handlers[irq]) irq_handlers[irq](r);
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
    if (irq == 0 && proc_cur()) { bool user = (r->cs & 3) == 3; proc_tick(user); if (user) linux_signal_check(r); }   /* time slice over for a Linux process running in ring 3 */
}
