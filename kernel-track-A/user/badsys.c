#include "lib.h"
int main(void) {
    int r = write((const char *)0x00100000, 16);    /* kernel pointer passed to a syscall: must be refused */
    puts(r == -1 ? "badsys: kernel refused the bad pointer\n" : "badsys: BUG, kernel accepted it\n");
    return r == -1 ? 42 : 1;
}
