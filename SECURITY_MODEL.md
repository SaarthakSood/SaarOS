# SaarOS security model: what happens if malware (Trojan, worm, ransomware, spyware) runs
Status: Implemented + unit tested where marked. **Nothing here was booted or attacked for real.** HexoShield includes an on-demand ClamAV scanner; it is not real-time endpoint protection.

## Threat story (Track B live USB)
A Trojan arrives as a downloaded file, a USB-stick file, a LibreOffice macro/document, or a malicious Wayland app. What can it do?

| Layer | Behaviour | Status |
|---|---|---|
| Runs as `saaros`, not root | Malware inherits a normal user: cannot write /usr, /etc, load kernel modules, read other users' memory, mount disks. | Implemented, **runtime Not tested** |
| Live system is read-only (squashfs + RAM overlay) | Anything written lives in RAM; **reboot removes it**. Nothing persists unless you copy it to a USB/disk yourself. | Inherited from casper, not re-tested |
| Other disks mounted noexec/nosuid/nodev, read-only, through the root helper | Malware on an NTFS/USB disk cannot be executed from there, and cannot encrypt/delete files on it (ransomware can not reach internal disks). | Unit tested (helper) |
| Helper accepts only `M/U <partition>` | A compromised desktop cannot ask the root helper for arbitrary paths, filesystems or flags. | Unit tested (21 checks) |
| sysctl hardening (`/etc/sysctl.d/90-saaros-hardening.conf`) | No ptrace between processes (stops an app reading another app's memory/passwords), kernel addresses and dmesg hidden, no eBPF/perf for users, no kexec, protected links/fifos. | Implemented, Not tested at runtime |
| Firewall (`/etc/nftables.conf`) | Ubuntu ufw-style: deny incoming and forward, allow outgoing; loopback anti-spoof; incoming drops logged. | `nft -c` and `tools/fw_test.sh` (TCP). Not tested on a booted SaarOS |
| Kernel boot options | `init_on_alloc/free`, `slab_nomerge`, `randomize_kstack_offset`, `vsyscall=none`: make memory-corruption exploits harder. | Implemented, Not tested |
| Integrity check (`saaros-integrity`) | At boot compares SaarOS programs/units with build-time hashes; reports changed or **unexpected extra files** (a dropped Trojan binary in /usr/local). Does not block boot, does not repair. | Unit tested: clean, swapped binary, edited unit (User=root), dropper file |
| Secure Boot chain (Ubuntu shim/grub/kernel) | Unsigned boot code/kernel is refused by firmware. | Pre-existing, not re-tested |

## What it does NOT protect (be honest)
- **Outbound traffic is open**: a Trojan can still send your data out. Fix = outbound firewall / per-app network namespaces (NEXT_STEPS).
- Malware inside the user session can read **everything the `saaros` user can read**, including files you saved in the session and read-only-mounted disks (data theft works even though encryption/deletion does not).
- No app sandbox yet: LibreOffice, Wayland apps and the desktop share one user. A malicious document opened in LibreOffice acts as `saaros`.
- Integrity manifest sits in the same filesystem: root-level malware could rewrite it. It catches accidents, user-level tampering and sloppy malware, not a determined root attacker. Real protection is: no root path + read-only squashfs + Secure Boot.
- Recovery shells (tty2/ttyS0) are root without password: **physical access = root**. That is a malware non-issue (needs a person at the keyboard) but matters for a lost laptop.
- HexoShield provides an on-demand ClamAV scan, but automatic real-time protection, macro blocking and download quarantine are not implemented.
- Track A (own kernel): apps run in ring 3 with a syscall boundary, crash isolation tests exist (selftest), but there is no permission/user model yet, so it has no real malware story.

## Brave browser (added)
- Installed from the official Brave apt repository (key fetched over HTTPS at build time, apt verifies packages). Dock icon = the official Brave logo (`linux-track-B/assets/brave/`, source and trademark note in SOURCE.txt).
- Runs as `saaros`, Wayland window of the desktop (`saaros-brave-embedded`), software rendering, data in RAM (forgets everything at reboot). Brave's own sandbox stays ON: no `--no-sandbox`.
- Sandbox needs unprivileged user namespaces, so `kernel.apparmor_restrict_unprivileged_userns = 0` is set. **Trade-off:** user namespaces are a bit more kernel attack surface for every process; the alternative would be no browser sandbox, which is worse. Revisit when an AppArmor profile for Brave is added.
- The browser is the most likely malware entry point (downloads, web exploits). Protection = sandbox + non-root + RAM-only profile + read-only/noexec disks + no inbound traffic. Outbound is open (it must be for a browser).
- Wired/USB-tether network only (systemd-networkd DHCP + resolved). **Wi-Fi is not supported yet.**
- Status: Implemented, dock icon + click launch path unit tested headless (fake client). **Not tested:** Brave actually running inside the SaarOS compositor (it has no subsurfaces/GPU buffers: Chromium may or may not accept that; fallback = full-screen `cage` kiosk), the apt install, networking, sandbox start.

## Drivers added (Ethernet, Wi-Fi, Bluetooth, storage, graphics, audio, microcode)
- `01_bootstrap.sh`: `linux-modules-extra` for the HWE kernel, `linux-firmware`, `iwd` + `wireless-regdb` (Wi-Fi), `bluez` (Bluetooth), `alsa-utils`/`alsa-ucm-conf`/`firmware-sof-signed` (audio), `intel-microcode`/`amd64-microcode` (CPU security fixes), `usb-modeswitch`, `libgl1-mesa-dri`; initramfs built with `MODULES=most` plus NVMe/VMD, SATA, USB3/UAS, SD, squashfs/overlay by name so USB boot works on many laptops.
- `tools/check_drivers.sh` runs in `02` and FAILS the ISO build if a key NIC/Wi-Fi/BT/storage/graphics/audio module, firmware directory, microcode, iwd/bluetoothd, or a boot-critical driver in the initrd is missing. Unit tested on a fake rootfs (pass, missing module, missing firmware, initrd without nvme/uas). **It has never run on a real rootfs.**
- Wi-Fi: `iwd` (+ `/etc/iwd/main.conf`) and a command-line helper `saaros-wifi` (run as root on tty2). **No Wi-Fi dialog in the desktop yet.** Bluetooth daemon is installed; no desktop pairing UI is wired to it.
- Security cost: `iwd` and `bluetoothd` are root daemons that parse radio input = more attack surface. Firmware blobs and microcode are proprietary binaries from Ubuntu. Not covered: Broadcom `wl`, NVIDIA proprietary, some Realtek out-of-tree chips (need DKMS; not included).
- Not tested: any of the actual hardware support (needs real laptops).

## App store (added)
- How it works: Alt+Space, type `store` (all apps) or an app name -> "Install X" / "Open X" entries. Install goes dock -> `saaros-pkg client` -> socket -> root helper `saaros-pkg` -> `flatpak --system install flathub <id>`. Installed apps open as windows of the desktop through `saaros-flatpak-run`. Text version: `saaros-store list|install|remove|open` (tty2).
- Safety: the helper accepts ONLY ids listed in `/usr/local/share/saaros/store.tsv` (21 curated apps), validates the id format, and uses a fixed command line (no shell, no options, no custom remotes, no URLs/.flatpakref). Malware running as `saaros` therefore cannot make the root helper install something arbitrary. Unit tested (14 checks).
- Flatpak apps run in Flatpak's own sandbox (bubblewrap), but **each app's permissions are whatever its Flathub manifest asks** (some, e.g. VS Code, Steam, Discord, ask for wide file access). Trust = Flathub + the catalog you ship. The catalog file is covered by the integrity check (it is under /usr/local).
- Live-system limits: installs go to RAM (`/var/lib/flatpak`) and vanish at reboot; large apps (Blender, Steam, OBS) can exhaust RAM. Needs wired/USB-tether network or `saaros-wifi`. Needs unprivileged user namespaces (already enabled for Brave).
- Not tested: real Flatpak install/run (no Flathub access here), flatpak under `NoNewPrivileges`, apps inside the SaarOS compositor (same Chromium/GTK caveats as Brave), catalog ids against Flathub (`tools/check_store_catalog.sh` exists, needs internet).

## Decisions (owner)
Decision update (2026-12-31): default release boot disables tty2/ttyS0 recovery shells with `saaros.noshell`; explicit Diagnostics entry retains tty1 root access for bring-up. Integrity warning, Office network block and per-app sandbox remain later work.

1. Recovery root shells on tty2/ttyS0 in the default boot entry: keep (easy bring-up) or off by default (`saaros.noshell` default).
2. Integrity failure: warn only (current) or refuse to start the desktop (fail closed).
3. Outbound network: open (current), or block by default and allow per app.
4. Per-app sandbox (separate user / no network for Office): worth the extra complexity?

### App Store catalogue source (added 2026-12-12)
The catalogue is data from SaarOS App Store Studio (Base44). It is fetched at build time over https by `tools/sync_store_catalog.py`, re-validated, and shipped inside the image; the running desktop never contacts Base44. A wrong or malicious row can at most offer a different Flatpak id from the `flathub` remote: `saaros-pkg` still uses a fixed argv and accepts only ids from the shipped file. Permission lines in the detail page are catalogue claims, not read from the Flatpak manifest, and the UI says so.

## HexoShield (built-in antivirus) - added v0.9.5
- Name stays **HexoShield**. Dock tile + launcher entry ("HexoShield Antivirus"). Native window in the desktop; pages Overview, Scan center, Quarantine (not built), Scan history, Settings.
- What it is: an on-demand scanner front-end. It runs ClamAV `clamscan --recursive --infected --no-summary <path>` as an **unprivileged child** of the desktop (nice 10, stdin /dev/null, path passed as one argv entry, no shell; only absolute existing paths without control characters are accepted).
- What it is NOT: no real-time protection, no quarantine, no deletion. It never changes a scanned file. Overview says so ("Real-time protection: Not available").
- Signatures: bundled at image build (`freshclam` in 01_bootstrap.sh); `clamav-freshclam` (root daemon, network) keeps them updated while online. Trade-off: that daemon is extra network-facing root code; disable `clamav-freshclam` if you want zero root network daemons, then signatures go stale (Overview warns after 14 days).
- Track A (own kernel) has no ClamAV port; HexoShield is Track B only.
- Honesty rule for "Protection layers": statuses come from file/uid checks ("Configured", "Installed"), not from proving a service is running.

## HexoShield background guard (2026-12-27)
- `hexoshield-guard.service` (root) runs whether or not the HexoShield window is open. Every 3 s it scans new/changed files in /tmp, /var/tmp, /dev/shm, /home with ClamAV.
- Detected file: locked (chmod 000, as its owner). If running: that user's non-loopback output is rejected (`table inet hexoshield_lock`), then the process is killed. This also cuts the browser and other apps of that user. Cleared by reboot or `hexoshield-guard unlock` (root).
- Limits: polling, not on-access blocking (short-lived malware can finish first); root malware is not contained; only scripts and binaries in the watched folders; does not use the window's exclusions or quarantine; clamd needs a lot of RAM (about 1 GB or more).
- Tested: `tools/hexo_guard_test.sh` (network namespace, custom test signature). Not tested: booted SaarOS, clamd, official signatures, the desktop notification.


## Update authenticity limitation (2026-12-31)
The HexoShield updater currently downloads database-manifest.json and checks asset size + SHA-256 against hashes in that same GitHub release over HTTPS. This detects corruption/mismatched assets, but the manifest has no independently verified signature; a compromised release account could replace both manifest and assets. Do not describe this as signed-manifest verification. A release signing key and detached-signature verification (with the public key pinned in the client) are still required.
