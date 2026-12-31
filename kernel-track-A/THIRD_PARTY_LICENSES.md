# Third-party components (keep this file up to date before any release)
Not legal advice: have a software-licensing lawyer review before launch.

| Component | License | How it is used | Obligation |
|---|---|---|---|
| SaarOS kernel/desktop (own code) | your choice | kernel | none |
| musl libc | MIT | test programs, static userland | keep copyright notice |
| lwIP (planned, M5) | BSD-3 | linked into kernel | keep notice |
| glibc (libc6) | LGPL-2.1+ | separate .so files, dynamically loaded | ship license text, offer source, allow relinking |
| busybox | GPL-2.0 | separate binary, not linked into kernel | ship license text, offer source |
| DejaVu fonts | Bitstream Vera/Free license | font files | keep license file |
| NetSurf/links (planned) | GPL-2.0 | separate binaries | offer source |
| Chromium/Brave/Firefox (planned) | BSD/MPL/GPL mix + trademarks | separate | do not use their names/logos without permission |

Rule: never link GPL code into the kernel binary; ship GPL programs as separate files with their license and source offer.
