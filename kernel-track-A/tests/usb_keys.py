#!/usr/bin/env python3
"""USB keyboard test: QEMU q35 with the PS/2 controller disabled + qemu-xhci + usb-kbd. Types 'help', holds a key (software repeat), types Shift+A."""
import socket, json, time, subprocess, sys, os
kernel = sys.argv[1] if len(sys.argv) > 1 else "build/kernel.elf"
for f in ("/tmp/saaros_q.sock", "/tmp/saaros_usb.log"):
    if os.path.exists(f): os.remove(f)
p = subprocess.Popen(["qemu-system-x86_64", "-m", "256", "-cpu", "max", "-machine", "q35,i8042=off", "-kernel", kernel, "-display", "none",
    "-serial", "file:/tmp/saaros_usb.log", "-no-reboot", "-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-mouse",
    "-qmp", "unix:/tmp/saaros_q.sock,server,nowait"], stderr=subprocess.DEVNULL)
try:
    time.sleep(6)
    s = socket.socket(socket.AF_UNIX); s.connect("/tmp/saaros_q.sock"); f = s.makefile("rw"); f.readline()
    def c(x): f.write(json.dumps(x) + "\n"); f.flush(); return f.readline()
    c({"execute": "qmp_capabilities"})
    def key(q, down): c({"execute": "input-send-event", "arguments": {"events": [{"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": q}}}]}})
    for q in ["h", "e", "l", "p", "ret"]: key(q, True); time.sleep(0.15); key(q, False); time.sleep(0.15)
    key("x", True); time.sleep(1.5); key("x", False); time.sleep(0.4)
    key("shift", True); key("a", True); time.sleep(0.2); key("a", False); key("shift", False); time.sleep(0.5)
finally:
    p.kill()
log = open("/tmp/saaros_usb.log", "rb").read().decode(errors="replace")
ok = ("[xhci]" in log and "USB keyboard" in log and "reboot    - reset the machine" in log and log.count("xxx") >= 1 and log.rstrip().endswith("A"))
print("== USB TEST OK ==" if ok else "== USB TEST FAILED ==\n" + log[-600:])
sys.exit(0 if ok else 1)
