/* Linux (musl, static) test programs built from lx/*.c, embedded like user/*.bin. Later: loaded from disk. */
.section .initrd, "a"
.macro LXPROG name
.global lx_\name\()_start
.global lx_\name\()_end
lx_\name\()_start:
    .incbin "build/lx/\name\().elf"
lx_\name\()_end:
.endm
LXPROG lxhello
LXPROG lxsegv
LXPROG lxabort
LXPROG lxargs
LXPROG lxfork
LXPROG lxexec
LXPROG lxpipe
LXPROG lxmulti
LXPROG lxcow
LXPROG lxthread
LXPROG lxsig
LXPROG lxabi
LXPROG lxnice
.macro LXBLOB sym, file
.global lx_\sym\()_start
.global lx_\sym\()_end
lx_\sym\()_start:
    .incbin "\file"
lx_\sym\()_end:
.endm
LXPROG lxdyn
LXBLOB ld_so, "lx/prebuilt/ld-linux-x86-64.so.2"
LXBLOB libc_so, "lx/prebuilt/libc.so.6"
LXBLOB libplug_so, "lx/prebuilt/libplug.so"
.section .note.GNU-stack,"",@progbits
