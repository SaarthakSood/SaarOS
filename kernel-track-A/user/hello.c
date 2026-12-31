#include "lib.h"
int main(void) {
    puts("Hello from user mode (ring 3)!\n");
    for (unsigned i = 1; i <= 3; i++) { puts("  tick "); putnum(i); puts("\n"); sleep_ms(300); }
    return 7;
}
