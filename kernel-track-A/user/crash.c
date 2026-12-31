#include "lib.h"
int main(void) {
    puts("crash: running a privileged instruction (cli) in ring 3...\n");
    __asm__ volatile("cli");
    puts("crash: this line must never print\n");
    return 0;
}
