#!/usr/bin/env python3
"""Boot an ISO in QEMU, take a screenshot after N seconds, print the number of distinct colours (a blank/black screen has 1-2).
usage: shot.py ISO SECONDS OUT.png [bios|uefi] [DISK]"""
import sys,subprocess,time,os
iso,secs,out=sys.argv[1],float(sys.argv[2]),sys.argv[3]; mode=sys.argv[4] if len(sys.argv)>4 else 'bios'; disk=sys.argv[5] if len(sys.argv)>5 else None
a=['qemu-system-x86_64','-m','2048','-cdrom',iso,'-vga','std','-display','none','-monitor','stdio','-serial','null','-no-reboot']
if mode=='uefi':
    a+=['-machine','q35','-drive','if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd']
if disk: a+=['-drive',f'file={disk},format=raw,if=ide,index=0']
p=subprocess.Popen(a,stdin=subprocess.PIPE,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,text=True)
time.sleep(secs); ppm=out+'.ppm'
p.stdin.write(f'screendump {ppm}\n'); p.stdin.flush(); time.sleep(2); p.stdin.write('quit\n'); p.stdin.flush()
try: p.wait(timeout=10)
except Exception: p.kill()
from PIL import Image
im=Image.open(ppm).convert('RGB'); im.save(out); os.remove(ppm)
print(len(set(im.getdata())))
