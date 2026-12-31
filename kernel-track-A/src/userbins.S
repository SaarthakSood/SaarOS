/* user programs (built from user/*.c) embedded in the kernel image; later replaced by loading from disk */
.section .rodata
.macro PROG name
.global user_\name\()_start
.global user_\name\()_end
user_\name\()_start:
    .incbin "build/user/\name\().bin"
user_\name\()_end:
.endm
PROG hello
PROG crash
PROG badptr
PROG badsys
PROG wintest
PROG calc
PROG notepad
PROG libctest
PROG settings
PROG vmtest
PROG files
PROG taskmgr
.section .note.GNU-stack,"",@progbits
