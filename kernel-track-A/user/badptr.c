#include "lib.h"
int main(void) {
    puts("badptr: writing to kernel memory...\n");
    *(volatile unsigned *)0x00100000 = 1;
    puts("badptr: this line must never print\n");
    return 0;
}
