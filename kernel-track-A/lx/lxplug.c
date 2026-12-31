/* shared object loaded by lxdyn through dlopen() */
int plug_add(int a, int b) { return a + b; }
int plug_counter;
int plug_bump(void) { return ++plug_counter; }
