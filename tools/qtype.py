#!/usr/bin/env python3
"""Boot a kernel in QEMU, type shell commands through the monitor (sendkey) and print the serial log.  usage: qtype.py KERNEL DISK OUT CMD..."""
import sys,subprocess,time
K,img,out=sys.argv[1:4]; cmds=sys.argv[4:]
m={' ':'spc','.':'dot','/':'slash'}
p=subprocess.Popen(['qemu-system-x86_64','-m','256','-cpu','max','-kernel',K,'-drive',f'file={img},format=raw,if=ide,index=0','-display','none','-monitor','stdio','-serial',f'file:{out}','-no-reboot'],stdin=subprocess.PIPE,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,text=True)
def w(s): p.stdin.write(s+'\n'); p.stdin.flush(); time.sleep(0.12)
time.sleep(6)
for c in cmds:
    for ch in c: w('sendkey '+m.get(ch,ch))
    w('sendkey ret'); time.sleep(1.5)
time.sleep(1); w('quit'); p.wait(timeout=10)
