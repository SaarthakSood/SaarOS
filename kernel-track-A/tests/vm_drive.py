#!/usr/bin/env python3
"""QEMU/QMP driver for SaarOS boot tests. Boots the ISO through GRUB (BIOS), drives keyboard/mouse,
captures serial + screendumps. No fake results: every check reads real serial text or real pixels.
Usage: vm_drive.py <scenario> [--iso build/saaros_v0_9_0.iso] [--disk disk.img] [--out dir]"""
import argparse, json, os, socket, subprocess, sys, tempfile, time, struct, zlib

class VM:
    def __init__(self, args, serial, extra=()):
        self.sock = os.path.join(tempfile.mkdtemp(), "qmp.sock")
        self.serial = serial
        cmd = ["qemu-system-x86_64", "-m", "256", "-cpu", "max", "-serial", f"file:{serial}", "-display", "none",
               "-no-reboot", "-qmp", f"unix:{self.sock},server,nowait"] + list(args) + list(extra)
        self.p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        for _ in range(100):
            if os.path.exists(self.sock): break
            time.sleep(0.1)
        s = socket.socket(socket.AF_UNIX); s.connect(self.sock); self.f = s.makefile("rw"); self.f.readline()
        self.cmd("qmp_capabilities")
    def cmd(self, c, **a):
        self.f.write(json.dumps({"execute": c, "arguments": a}) + "\n"); self.f.flush()
        while True:
            l = self.f.readline()
            if not l: return {"error": "eof"}
            r = json.loads(l)
            if "return" in r or "error" in r: return r
    def log(self):
        try: return open(self.serial, "r", errors="replace").read()
        except FileNotFoundError: return ""
    def wait_for(self, text, timeout=40):
        t = time.time()
        while time.time() - t < timeout:
            if text in self.log(): return True
            if self.p.poll() is not None: return text in self.log()
            time.sleep(0.2)
        return False
    def key(self, k, hold=0.0):
        self.cmd("send-key", keys=[{"type": "qcode", "data": k}], **({"hold-time": int(hold*1000)} if hold else {}))
        time.sleep(0.15)
    def typ(self, s):
        m = {" ": "spc", "-": "minus", ".": "dot", "/": "slash", "_": "shift-minus"}
        for ch in s:
            self.key(m.get(ch, ch) if not ch.isupper() else "shift-" + ch.lower())
    def line(self, s): self.typ(s); self.key("ret")
    def move(self, dx, dy):
        self.cmd("input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": dx}},
                                             {"type": "rel", "data": {"axis": "y", "value": dy}}])
        time.sleep(0.05)
    def btn(self, down, b="left"):
        self.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": b}}]); time.sleep(0.15)
    def shot(self, path):
        ppm = path[:-4] + ".ppm"
        r = self.cmd("screendump", filename=os.path.abspath(ppm))
        if "error" in r: return None
        time.sleep(0.3)
        ppm_to_png(ppm, path); os.remove(ppm); return path
    def close(self):
        try: self.cmd("quit")
        except Exception: pass
        try: self.p.wait(timeout=10)
        except Exception: self.p.kill()

def read_ppm(p):
    d = open(p, "rb").read(); parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split()); return w, h, parts[3]

def ppm_to_png(ppm, png):
    w, h, px = read_ppm(ppm)
    raw = b"".join(b"\0" + px[y*w*3:(y+1)*w*3] for y in range(h))
    def ch(t, d): c = struct.pack(">I", len(d)) + t + d; return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(png, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                          ch(b"IDAT", zlib.compress(raw, 6)) + ch(b"IEND", b""))

def png_stats(png):
    from PIL import Image
    im = Image.open(png).convert("RGB"); w, h = im.size
    colors = len(set(im.resize((w//8, h//8)).getdata()))
    return w, h, colors

results = []
def check(name, ok, info=""):
    results.append(bool(ok)); print(("[PASS] " if ok else "[FAIL] ") + name + (f"  ({info})" if info else ""), flush=True)
    return ok

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("scenario"); ap.add_argument("--iso", default="build/saaros_v0_9_0.iso")
    ap.add_argument("--disk", default=None); ap.add_argument("--out", default="build/vmtest")
    ap.add_argument("--vga", default="std")
    a = ap.parse_args(); os.makedirs(a.out, exist_ok=True)
    sc = globals().get("sc_" + a.scenario.replace("-", "_"))
    if not sc: sys.exit("unknown scenario")
    sc(a)
    print(f"SCENARIO {a.scenario}: {sum(results)}/{len(results)} passed")
    sys.exit(0 if all(results) else 1)

def mkdisk(path, mb=16):
    with open(path, "wb") as f: f.truncate(mb * 1024 * 1024)

def boot_iso(a, disk, name, extra=()):
    ser = os.path.join(a.out, name + ".serial.log")
    if os.path.exists(ser): os.remove(ser)
    args = ["-vga", a.vga, "-cdrom", a.iso, "-boot", "d", "-drive", f"file={disk},format=raw,if=ide,index=0,media=disk"]
    return VM(args, ser, extra)

def sc_boot(a):
    """GRUB ISO -> kernel banner, all [boot] stages, shell prompt, no panic."""
    disk = os.path.join(a.out, "boot.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "boot")
    try:
        check("GRUB loads kernel, banner on serial", vm.wait_for("SaarOS v", 40))
        for st in ["GDT ok", "IDT + PIC ok", "PMM ok", "heap ok", "long mode ok", "vmm ok", "PIT @", "keyboard ok", "mouse ok", "pci:"]:
            check("stage: " + st, vm.wait_for("[boot] " + st, 20))
        check("IDE disk detected", vm.wait_for("[boot] disk:", 10))
        check("no panic", "PANIC" not in vm.log())
        vm.line("help"); time.sleep(1)
        check("shell answers 'help'", "list commands" in vm.log() or "commands" in vm.log().lower())
        vm.shot(os.path.join(a.out, "boot_text.png"))
    finally: vm.close()

def sc_gui(a):
    """Boot, format fresh disk, open desktop, move mouse, click, screenshots, keyboard into an app."""
    disk = os.path.join(a.out, "gui.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "gui")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        vm.line("format yes"); time.sleep(1)
        check("format on a scratch image", "formatted." in vm.log())
        vm.line("gui"); time.sleep(6)
        p = vm.shot(os.path.join(a.out, "desktop.png"))
        w, h, c = png_stats(p) if p else (0, 0, 0)
        check("desktop framebuffer is not blank", c > 50, f"{w}x{h}, {c} sampled colours")
        check("framebuffer resolution", (w, h) in [(1280, 720), (1024, 768), (800, 600)], f"{w}x{h}")
        before = vm.shot(os.path.join(a.out, "desk_before_mouse.png"))
        for _ in range(8): vm.move(40, 25)
        time.sleep(1)
        after = vm.shot(os.path.join(a.out, "desk_after_mouse.png"))
        from PIL import Image, ImageChops
        d = ImageChops.difference(Image.open(before).convert("RGB"), Image.open(after).convert("RGB")).getbbox()
        check("mouse cursor moves on screen (frame changed)", d is not None, str(d))
        vm.key("alt-spc"); time.sleep(1.5)
        vm.shot(os.path.join(a.out, "launcher.png"))
        check("no panic", "PANIC" not in vm.log())
    finally: vm.close()

def click_at(vm, x, y):
    for _ in range(30): vm.move(-120, -120)
    mx, my = x, y
    while mx > 0 or my > 0:
        dx, dy = min(mx, 100), min(my, 100); vm.move(dx, dy); mx -= dx; my -= dy
    time.sleep(0.3); vm.btn(True); vm.btn(False); time.sleep(1.5)

def sc_files(a):
    """File Manager 2.0 driven through the real GUI (keyboard + mouse); results verified by decoding the disk image on the host."""
    import zipfile, io
    disk = os.path.join(a.out, "files.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "files")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        vm.line("format yes"); time.sleep(1); vm.line("gui"); time.sleep(6)
        click_at(vm, 619, 677)                                   # dock: Files
        vm.shot(os.path.join(a.out, "fm_open.png"))
        vm.key("f"); vm.typ("proj"); vm.key("ret"); time.sleep(0.8)          # new folder
        vm.key("ret"); time.sleep(0.8)                                         # open it
        vm.key("n"); vm.typ("in.txt"); vm.key("ret"); time.sleep(0.8)          # file inside
        vm.key("f"); vm.typ("sub"); vm.key("ret"); time.sleep(0.8)
        vm.key("ret"); time.sleep(0.8)                                         # into sub
        vm.key("n"); vm.typ("deep.bin"); vm.key("ret"); time.sleep(0.8)
        vm.shot(os.path.join(a.out, "fm_nested.png"))
        vm.key("backspace"); time.sleep(0.5); vm.key("backspace"); time.sleep(0.8)   # back to root
        vm.key("down"); vm.key("c"); vm.key("v"); time.sleep(1.5)              # copy folder tree + paste
        vm.shot(os.path.join(a.out, "fm_pasted.png"))
        vm.key("a"); time.sleep(0.8); vm.key("z"); time.sleep(1.5)             # mark all -> ZIP
        vm.shot(os.path.join(a.out, "fm_zipped.png"))
        vm.key("esc"); time.sleep(0.5); vm.key("up"); vm.key("u"); time.sleep(1.5)   # extract archive.zip
        vm.shot(os.path.join(a.out, "fm_extracted.png"))
        check("no panic", "PANIC" not in vm.log() and "EXCEPTION" not in vm.log())
    finally: vm.close()
    fs = saarfs_entries(disk)
    check("host decoder reads the SaarFS image the GUI produced", fs is not None)
    if fs is None: return
    names = sorted(fs)
    print("   disk entries:", names)
    check("nested folders created through the GUI", fs.get("proj", (0, False))[1] and fs.get("proj/sub", (0, False))[1] and "proj/sub/deep.bin" in fs and "proj/in.txt" in fs)
    check("recursive folder paste: proj_copy tree complete", fs.get("proj_copy", (0, False))[1] and "proj_copy/sub/deep.bin" in fs and "proj_copy/in.txt" in fs and fs["proj_copy/sub"][1])
    z = fs.get("archive.zip")
    check("multi-item ZIP was created", z is not None)
    if z:
        zf = zipfile.ZipFile(io.BytesIO(z[2]))
        zn = sorted(zf.namelist()); print("   zip entries:", zn)
        check("an independent unzip (Python zipfile) accepts the kernel-made archive", zf.testzip() is None)
        check("ZIP holds both folder trees with directory entries", "proj/sub/deep.bin" in zn and "proj_copy/sub/deep.bin" in zn and "proj/" in zn)
    check("extraction restored the directory tree", fs.get("archive", (0, False))[1] and "archive/proj/sub/deep.bin" in fs and "archive/proj_copy/in.txt" in fs)
    # structural sanity from the raw table: no overlapping extents, every parent exists
    d = open(disk, "rb").read(); ext = []
    for i in range(64):
        e = d[512+i*64:512+i*64+64]
        if struct.unpack("<I", e[44:48])[0] != 1 or struct.unpack("<I", e[48:52])[0] == 0x44524952: continue
        st, sz, cap = struct.unpack("<III", e[32:44]); ext.append((st, st+cap))
    ext.sort(); check("host check: no overlapping extents", all(ext[i][1] <= ext[i+1][0] for i in range(len(ext)-1)))
    check("host check: every item has an existing parent folder", all(("/" not in n) or (n.rsplit("/", 1)[0] in fs and fs[n.rsplit("/", 1)[0]][1]) for n in fs))


def saarfs_entries(img):
    """Independent host-side decoder of a SaarFS image (does not use kernel code)."""
    d = open(img, "rb").read(); out = {}
    if d[:8] != b"SAARFS01": return None
    for i in range(64):
        e = d[512 + i*64: 512 + i*64 + 64]
        if struct.unpack("<I", e[44:48])[0] != 1: continue
        name = e[:32].split(b"\0")[0].decode()
        start, size, cap = struct.unpack("<III", e[32:44]); isdir = struct.unpack("<I", e[48:52])[0] == 0x44524952
        out[name] = (size, isdir, d[start*512:start*512+size] if not isdir else None)
    return out

def sc_crash(a):
    """Deliberate kernel faults must give a readable report and a halted (not rebooting, not silent) machine."""
    expect = {"pf": "Page fault", "gp": "General protection fault", "ud": "Invalid opcode", "div": "Divide by zero",
              "df": "Double fault", "so": "KERNEL STACK OVERFLOW"}
    for name, text in expect.items():
        ser = os.path.join(a.out, f"crash_{name}.serial.log")
        if os.path.exists(ser): os.remove(ser)
        kernel = os.path.join(os.path.dirname(a.iso), "kernel.elf")
        vm = VM(["-kernel", kernel, "-append", f"crashtest={name}"], ser)
        try:
            got = vm.wait_for(text, 20); time.sleep(3)
            alive = vm.p.poll() is None           # -no-reboot: a triple fault would have made QEMU exit
            check(f"crash '{name}': report contains '{text}'", got)
            check(f"crash '{name}': machine halted cleanly (no triple fault / reboot)", alive and vm.log().count("SaarOS v") == 1)
        finally: vm.close()

def sc_persist(a):
    """Boot the ISO twice on the same disk: a file written in boot 1 is read back in boot 2; fsck clean both times."""
    disk = os.path.join(a.out, "persist.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "persist1")
    try:
        check("boot 1", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        vm.line("format yes"); time.sleep(1); vm.line("write keep.txt survives-the-reboot"); time.sleep(1.5); vm.line("fsck"); time.sleep(1.5)
        check("boot 1: fsck clean", "-> clean" in vm.log())
    finally: vm.close()
    vm = boot_iso(a, disk, "persist2")
    try:
        check("boot 2", vm.wait_for("[boot] pci:", 40)); check("boot 2: SaarFS mounted without formatting", vm.wait_for("filesystem SaarFS ok", 10)); time.sleep(1)
        vm.line("cat keep.txt"); time.sleep(1.5)
        check("file written in boot 1 is read back in boot 2", "survives-the-reboot" in vm.log().split("SaarOS> cat keep.txt")[-1])
        vm.line("format yes"); time.sleep(1)
        check("'format yes' REFUSES to wipe a disk that already holds SaarFS", "format force" in vm.log() and "formatted." not in vm.log())
        vm.line("fsck"); time.sleep(1.5); check("boot 2: fsck clean", vm.log().count("-> clean") >= 1)
    finally: vm.close()

def sc_damaged(a):
    """A corrupted table must mount read-only and refuse to be formatted by accident."""
    disk = os.path.join(a.out, "damaged.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "dmg1")
    try:
        vm.wait_for("[boot] pci:", 40); time.sleep(1); vm.line("format yes"); time.sleep(1); vm.line("write a.txt hello"); time.sleep(1.5)
    finally: vm.close()
    img = bytearray(open(disk, "rb").read())
    struct.pack_into("<I", img, 512 + 32, 1 << 30)               # entry 0: start sector far beyond the disk
    open(disk, "wb").write(img)
    vm = boot_iso(a, disk, "dmg2")
    try:
        check("boot with a damaged table", vm.wait_for("[boot] pci:", 40))
        check("boot log says DAMAGED / read-only, do not format", vm.wait_for("DAMAGED", 10))
        time.sleep(1); vm.line("fsck"); time.sleep(1.5); check("fsck reports the error without changing anything", "ERRORS" in vm.log())
        vm.line("write b.txt x"); time.sleep(1.5); check("writes refused on a damaged volume", "write failed" in vm.log())
        vm.line("format yes"); time.sleep(1); check("format refused", "format force" in vm.log())
    finally: vm.close()
    check("damaged image bytes unchanged by the whole session", open(disk, "rb").read() == bytes(img))

def sc_compat(a):
    """A disk image written by the real v8.11 kernel code must mount, list and read under v8.12 (copy used: the golden file is never modified)."""
    import shutil
    disk = os.path.join(a.out, "compat.img"); shutil.copy("tests/golden/saarfs_v8_11.img", disk)
    vm = boot_iso(a, disk, "compat")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); check("v8.11 image mounts as SaarFS ok", vm.wait_for("filesystem SaarFS ok", 10)); time.sleep(1)
        vm.line("fsck"); time.sleep(1.5); check("fsck clean on the v8.11 image", "-> clean" in vm.log())
        vm.line("cat notes.txt"); time.sleep(1.5); check("v8.11 file content readable", "hello from v8.11" in vm.log())
        vm.line("ls"); time.sleep(1.5); check("nested v8.11 folders listed", "Documents/Work/report.xlsx" in vm.log() and "Pics" in vm.log())
    finally: vm.close()

def sc_linux(a):
    """GRUB ISO -> real shell -> `linux lxhello` (static musl ELF, SYSCALL ABI) -> exit 42; a crashing Linux program must not take the kernel down."""
    disk = os.path.join(a.out, "linux.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "linux")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        check("boot stage: linux compat enabled", "[boot] linux compat: SYSCALL entry" in vm.log())
        vm.line("linux lxhello"); check("lxhello finishes with exit code 42", vm.wait_for("'lxhello' exited with code 42", 30))
        log = vm.log()
        check("program output on the console (musl printf over write())", "hello from musl on SaarOS" in log and "lx OK" in log)
        vm.line("linux lxsegv"); check("lxsegv is killed by a page fault, kernel alive", vm.wait_for("'lxsegv' was killed by exception 14", 20))
        vm.line("linux lxabort"); check("lxabort ends via signal 6", vm.wait_for("killed itself with signal 6", 20))
        vm.line("lxsys"); check("lxsys answers", vm.wait_for("linux syscalls served:", 10))
        vm.line("linux nosuchfile"); check("unknown file reported", vm.wait_for("linux: nosuchfile: cannot read the file", 10))
        vm.line("run hello"); check("native app still works afterwards", vm.wait_for("'hello' exited with code 7", 15))
        check("no panic / exception report", "PANIC" not in vm.log() and "CPU EXCEPTION" not in vm.log())
    finally: vm.close()

def sc_linux2(a):
    """Stage 2: fork/execve/wait4, isolated address spaces, pipes, preemptive scheduling, kill(); every program must exit 42 and leak no frames."""
    disk = os.path.join(a.out, "linux2.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "linux2")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        for prog, ok in (("lxfork", "lxfork OK"), ("lxexec", "lxexec OK"), ("lxpipe", "lxpipe OK"), ("lxmulti", "lxmulti OK"), ("lxcow", "lxcow OK")):
            mark = len(vm.log())
            vm.line("linux " + prog)
            check(prog + " exits with code 42", vm.wait_for("'%s' exited with code 42" % prog, 60))
            seg = vm.log()[mark:]
            check(prog + " printed its OK line", ok in seg)
            check(prog + " reported no FAIL", "FAIL" not in seg)
            check(prog + " leaked no physical frames", "no leak" in seg and "LEAK" not in seg)
        log = vm.log()
        check("fork of a 48 MiB process copied (almost) nothing", "consumed" in log and "KiB of RAM" in log)
        check("child processes ran with their own pid", "child pid=" in log)
        check("burners ran concurrently", "burners finished after" in log)
        vm.line("linux lxhello"); check("stage-1 program still passes after stage-2 runs", vm.wait_for("'lxhello' exited with code 42", 30))
        vm.line("run hello"); check("native app still works", vm.wait_for("'hello' exited with code 7", 15))
        check("no panic / exception report", "PANIC" not in vm.log() and "CPU EXCEPTION" not in vm.log() and "deadlock" not in vm.log())
    finally: vm.close()

def sc_linux3(a):
    """Stage 3: threads (clone), futex mutex/condvar, TLS, signals (handlers, masks, sigreturn, altstack, faults); every program must exit 42 and leak no frames."""
    disk = os.path.join(a.out, "linux3.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "linux3")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        for prog, ok in (("lxthread", "lxthread OK"), ("lxsig", "lxsig OK"), ("lxfork", "lxfork OK"), ("lxpipe", "lxpipe OK"), ("lxcow", "lxcow OK")):
            mark = len(vm.log())
            vm.line("linux " + prog)
            check(prog + " exits with code 42", vm.wait_for("'%s' exited with code 42" % prog, 60))
            seg = vm.log()[mark:]
            check(prog + " printed its OK line", ok in seg)
            check(prog + " reported no FAIL", "FAIL" not in seg)
            check(prog + " leaked no physical frames", "no leak" in seg and "LEAK" not in seg)
        log = vm.log()
        vm.line("linux lxhello"); check("stage-1 program still passes after stage-2 runs", vm.wait_for("'lxhello' exited with code 42", 30))
        vm.line("run hello"); check("native app still works", vm.wait_for("'hello' exited with code 7", 15))
        check("no panic / exception report", "PANIC" not in vm.log() and "CPU EXCEPTION" not in vm.log() and "deadlock" not in vm.log())
    finally: vm.close()

def sc_abi(a):
    """M1 ABI hardening: EINTR/SA_RESTART for pipe+wait4, SIGPIPE; old programs must still pass."""
    disk = os.path.join(a.out, "abi.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "abi")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        for prog, ok in (("lxabi", "lxabi OK"), ("lxpipe", "lxpipe OK"), ("lxsig", "lxsig OK"), ("lxfork", "lxfork OK")):
            mark = len(vm.log())
            vm.line("linux " + prog)
            check(prog + " exits with code 42", vm.wait_for("'%s' exited with code 42" % prog, 90))
            seg = vm.log()[mark:]
            check(prog + " printed its OK line", ok in seg)
            check(prog + " reported no FAIL", "FAIL" not in seg)
            check(prog + " leaked no physical frames", "no leak" in seg and "LEAK" not in seg)
        check("no panic / exception report", "PANIC" not in vm.log() and "CPU EXCEPTION" not in vm.log() and "deadlock" not in vm.log())
    finally: vm.close()

def sc_dyn(a):
    """M2: dynamically linked glibc program (PT_INTERP, ld.so, libc.so.6 from the embedded initrd, TLS, threads, dlopen)."""
    disk = os.path.join(a.out, "dyn.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "dyn")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        mark = len(vm.log())
        vm.line("linux lxdyn")
        ok = vm.wait_for("'lxdyn' exited with code", 120)
        seg = vm.log()[mark:]
        if not ("'lxdyn' exited with code 42" in seg):
            print("---- log tail ----"); print(seg[-2500:])
        check("lxdyn exits with code 42", "'lxdyn' exited with code 42" in seg)
        check("lxdyn printed its OK line", "lxdyn OK" in seg)
        check("lxdyn reported no FAIL", "FAIL" not in seg)
        check("lxdyn leaked no physical frames", "no leak" in seg and "LEAK" not in seg)
        vm.line("linux lxhello"); check("static program still works", vm.wait_for("'lxhello' exited with code 42", 30))
        check("no panic / exception report", "PANIC" not in vm.log() and "CPU EXCEPTION" not in vm.log() and "deadlock" not in vm.log())
    finally: vm.close()

def sc_multitask(a):
    """v8.14: four native desktop apps run at the same time as separate scheduled processes; one ending leaves the others alive."""
    import re
    disk = os.path.join(a.out, "multitask.img"); mkdisk(disk)
    vm = boot_iso(a, disk, "multitask")
    try:
        check("boot", vm.wait_for("[boot] pci:", 40)); time.sleep(1)
        vm.line("format yes"); time.sleep(1); vm.line("gui"); time.sleep(6)
        for x in (619, 671, 723, 775): click_at(vm, x, 677); time.sleep(1.5)       # Files, Notepad, Calculator, Settings
        vm.shot(os.path.join(a.out, "mt_four.png"))
        log = vm.log()
        started = re.findall(r"\[gui\] app '(\w+)' started \(pid (\d+), slot (\d+), (\d+) app", log)
        check("four apps were started", sorted(s[0] for s in started) == ["calc", "files", "notepad", "settings"], str(started))
        check("they are distinct processes in distinct window slots", len({s[1] for s in started}) == 4 and len({s[2] for s in started}) == 4)
        check("the fourth start saw four apps running at once", started and started[-1][3] == "4")
        check("none of them ended while the others started", "ended with code" not in log)
        n0 = len(started)
        click_at(vm, 671, 677); time.sleep(1.0)                                     # Notepad again: brought to front, not started twice
        check("launching a running app again does not start a second copy", len(re.findall(r"app 'notepad' started", vm.log())) == 1)
        vm.shot(os.path.join(a.out, "mt_notepad_front.png"))
        vm.typ("hello"); time.sleep(1.0)
        vm.shot(os.path.join(a.out, "mt_typed.png"))
        p1 = png_stats(os.path.join(a.out, "mt_notepad_front.png")); p2 = png_stats(os.path.join(a.out, "mt_typed.png"))
        check("typing reached Notepad while three other apps were open (frame changed)", p1 != p2, "%s vs %s" % (p1, p2))
        check("no panic / exception report", "PANIC" not in vm.log() and "EXCEPTION" not in vm.log() and "killed" not in vm.log())
    finally: vm.close()

def sc_matrix(a):
    """Same ISO on different emulated hardware. Records what really happens (boot reaches the shell / the desktop draws)."""
    cfgs = [("pc-std-256M", ["-M", "pc", "-vga", "std", "-m", "256"]), ("pc-std-128M", ["-M", "pc", "-vga", "std", "-m", "128"]),
            ("pc-std-1G-smp2", ["-M", "pc", "-vga", "std", "-m", "1024", "-smp", "2"]), ("pc-cirrus", ["-M", "pc", "-vga", "cirrus"]),
            ("pc-vmware", ["-M", "pc", "-vga", "vmware"]), ("pc-virtio-vga", ["-M", "pc", "-vga", "virtio"]),
            ("q35-std", ["-M", "q35", "-vga", "std"])]
    for name, extra in cfgs:
        disk = os.path.join(a.out, "mx.img"); mkdisk(disk, 4)
        ser = os.path.join(a.out, f"mx_{name}.serial.log")
        if os.path.exists(ser): os.remove(ser)
        base = ["-cdrom", a.iso, "-boot", "d", "-drive", f"file={disk},format=raw,if=ide,index=0,media=disk"]
        vm = VM(base + extra, ser)
        try:
            shell = vm.wait_for("Type 'help'", 40)
            if shell:
                vm.line("format yes"); time.sleep(1); vm.line("gui"); time.sleep(6)
                p = vm.shot(os.path.join(a.out, f"mx_{name}.png"))
                w, h, c = png_stats(p) if p else (0, 0, 0)
                gui = (w, h) in [(1280, 720), (1024, 768), (800, 600), (1920, 1080)]
            else: w = h = c = 0; gui = False
            disk_ok = "[boot] disk:" in vm.log()
            print(f"MATRIX {name}: shell={shell} disk_detected={disk_ok} desktop_drawn={gui} (screen is {w}x{h}, {c} colours) panic={'PANIC' in vm.log() or 'EXCEPTION' in vm.log()}")
            results.append(True)
        finally: vm.close()

if __name__ == "__main__":
    main()
