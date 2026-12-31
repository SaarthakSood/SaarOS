#include "kernel.h"
#include "proc.h"

extern uint32_t enter_user(uint64_t entry, uint64_t user_rsp);
extern void leave_user(uint32_t code) __attribute__((noreturn));
extern uint8_t user_hello_start[], user_hello_end[], user_crash_start[], user_crash_end[],
               user_badptr_start[], user_badptr_end[], user_badsys_start[], user_badsys_end[],
               user_wintest_start[], user_wintest_end[], user_calc_start[], user_calc_end[], user_taskmgr_start[], user_taskmgr_end[], user_notepad_start[], user_notepad_end[],
               user_libctest_start[], user_libctest_end[], user_settings_start[], user_settings_end[], user_vmtest_start[], user_vmtest_end[], user_files_start[], user_files_end[];

uint64_t user_heap_base, user_heap_limit, user_brk;

typedef struct { const char *name; const uint8_t *start, *end; } prog_t;
static const prog_t progs[] = {
    { "hello",  user_hello_start,  user_hello_end  },
    { "crash",  user_crash_start,  user_crash_end  },
    { "badptr", user_badptr_start, user_badptr_end },
    { "badsys", user_badsys_start, user_badsys_end },
    { "wintest", user_wintest_start, user_wintest_end },
    { "calc",    user_calc_start,    user_calc_end    },
    { "taskmgr", user_taskmgr_start, user_taskmgr_end },
    { "notepad", user_notepad_start, user_notepad_end },
    { "libctest", user_libctest_start, user_libctest_end },
    { "settings", user_settings_start, user_settings_end },
    { "vmtest", user_vmtest_start, user_vmtest_end },
    { "files", user_files_start, user_files_end },
};
#define NPROGS (sizeof(progs) / sizeof(progs[0]))

const char *usermode_prog_name(int i) { return (i >= 0 && (size_t)i < NPROGS) ? progs[i].name : NULL; }

void usermode_exit(uint32_t code) { leave_user(code); }

int usermode_run(const char *name, uint32_t *code) {
    for (size_t i = 0; i < NPROGS; i++) {
        if (strcmp(name, progs[i].name)) continue;
        size_t len = (size_t)(progs[i].end - progs[i].start);
        if (len > 0x40000) return -1;
        user_heap_base = USER_BASE + 0x40000; user_heap_limit = USER_BASE + USER_SIZE - 0x10000; user_brk = user_heap_base;
        vfs_reset(); vmm_reset_user();
        memset((void *)(uintptr_t)USER_BASE, 0, USER_SIZE);            /* whole window: bss, heap and stack start zeroed, nothing leaks from the previous program */
        memcpy((void *)(uintptr_t)USER_BASE, progs[i].start, len);
        *code = enter_user(USER_BASE, USER_BASE + USER_SIZE - 16);     /* returns when the program exits or is killed */
        vfs_reset(); vmm_reset_user();                                 /* flush + close anything the program left open */
        __asm__ volatile("sti");                                       /* syscall/fault paths leave interrupts off */
        return 0;
    }
    return -1;
}

/* v8.14: a native app as a real process: own address space (private 4 MiB window at USER_BASE), own kernel stack, own heap break. */
int usermode_spawn(const char *name, int slot) {
    for (size_t i = 0; i < NPROGS; i++) {
        if (strcmp(name, progs[i].name)) continue;
        size_t len = (size_t)(progs[i].end - progs[i].start);
        if (len > 0x40000) return -1;
        proc_t *p = proc_create(NULL); if (!p) return -1;
        p->as = vmm_space_new(); if (!p->as) { proc_discard(p); return -1; }
        vmm_switch(p->as);
        memcpy((void *)(uintptr_t)USER_BASE, progs[i].start, len);        /* the rest of the window is demand-zero: bss, heap and stack start clean */
        vmm_switch(NULL);
        p->native = 1; p->slot = slot;
        p->grp->brk_base = p->grp->brk = USER_BASE + 0x40000; p->grp->brk_limit = USER_BASE + USER_SIZE - 0x10000;
        size_t nl = strlen(name); if (nl > 31) nl = 31; memcpy(p->name, name, nl); p->name[nl] = 0;
        regs_t f; memset(&f, 0, sizeof f); f.rip = USER_BASE; f.rsp = USER_BASE + USER_SIZE - 16; f.cs = 0x1B; f.ss = 0x23; f.rflags = 0x202;
        int pid = p->pid;
        proc_start(p, &f);
        return pid;
    }
    return -1;
}
