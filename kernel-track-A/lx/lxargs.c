/* exec target: exit 3 only if argv/envp arrived intact */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv, char **envp) {
    (void)envp;
    printf("lxargs: argc=%d argv1=%s argv2=%s FOO=%s pid=%d\n", argc, argc > 1 ? argv[1] : "-", argc > 2 ? argv[2] : "-", getenv("FOO") ? getenv("FOO") : "-", getpid());
    if (argc == 3 && !strcmp(argv[1], "a") && !strcmp(argv[2], "bb") && getenv("FOO") && !strcmp(getenv("FOO"), "bar")) return 3;
    return 99;
}
