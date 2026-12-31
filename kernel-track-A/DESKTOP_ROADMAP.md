# SaarOS Desktop Environment Roadmap

The current kernel is a text-mode, ring-0 kernel. A modern desktop cannot be safely bolted onto the VGA text console. It needs a graphics stack and user-mode process isolation first.

## Visual direction: SaarOS Aurora

- Dark graphite surfaces with restrained indigo/cyan accent lighting.
- A clean top panel: SaarOS menu, workspace indicator, clock, network/audio/power status.
- Bottom dock with pinned apps and running-app indicators.
- Rounded, lightly translucent windows; subtle shadows; consistent spacing and typography.
- File manager, settings, terminal, system monitor and app launcher as the first-party apps.
- Keyboard-first navigation, scalable UI, high-contrast mode and reduced-motion option.

## Required engineering sequence

1. **Framebuffer boot protocol**: read Multiboot framebuffer metadata, validate pitch/width/height/bpp and map the framebuffer safely.
2. **Graphics primitives**: pixel, rectangle, blit, bitmap font, clipping, double buffering and damage regions.
3. **Input**: PS/2 mouse driver, cursor, keyboard focus and keymap abstraction.
4. **Window compositor**: surfaces, z-order, focus, dragging, resizing, decorations and event dispatch.
5. **User mode**: TSS/ring 3, syscalls, ELF loader and process isolation. GUI applications must not run in kernel mode.
6. **Desktop shell**: panel, dock, launcher, wallpaper, notifications and settings.
7. **Applications**: terminal, file manager, settings and system monitor.
8. **Storage/network/audio**: filesystem, ATA/AHCI, network stack and audio drivers before claiming a daily-use desktop.

## Current boundary

The new paging code is a bootstrap identity map using 4 MiB pages. It establishes CR0.PG and CR4.PSE but is **not** a finished virtual-memory manager: there are no per-process address spaces, page faults, 4 KiB mapping APIs, protection boundaries or demand paging yet. Those are prerequisites for a safe GUI/userspace.

Do not claim a desktop environment exists until framebuffer rendering, pointer input, window management and user-mode applications are implemented and tested in an emulator.
