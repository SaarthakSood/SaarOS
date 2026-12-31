#include <stdlib.h>
#include <stdio.h>
int main(void) { printf("calling abort\n"); fflush(stdout); abort(); return 0; }
