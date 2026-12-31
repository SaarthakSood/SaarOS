#!/bin/sh
# Rebuild the dynamic-linking test programs (needs host gcc + glibc matching lx/prebuilt/libc.so.6, i.e. Ubuntu 24.04 / glibc 2.39).
set -e; cd "$(dirname "$0")/.."
gcc -O1 -fPIE -pie -o lx/prebuilt/lxdyn.elf lx/lxdyn.c -ldl -lpthread
gcc -O1 -shared -fPIC -nostdlib -o lx/prebuilt/libplug.so lx/lxplug.c
