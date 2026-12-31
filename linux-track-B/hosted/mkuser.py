# Copy SaarOS user apps into build/user and route their int 0x80 syscalls to host_sys() (hosted build only).
import sys,shutil,glob,os
src,dst=sys.argv[1],sys.argv[2]
os.makedirs(dst,exist_ok=True)
for f in glob.glob(src+'/*.c')+glob.glob(src+'/*.h'): shutil.copy(f,dst)
p=dst+'/lib.h'; s=open(p).read()
a='    long r;\n    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");\n    return r;'
b=s[s.index('static inline long syscall5'):]
assert a in s
s=s.replace(a,'    extern long host_sys(long, long, long, long, long, long);\n    return host_sys(n, a, b, c, 0, 0);',1)
i=s.index('    long r;\n    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e)')
j=s.index('return r;',i)+len('return r;')
s=s[:i]+'    extern long host_sys(long, long, long, long, long, long);\n    return host_sys(n, a, b, c, d, e);'+s[j:]
open(p,'w').write(s)
