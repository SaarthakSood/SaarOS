#include "kernel.h"
#include "theme_engine.h"
#include "system.h"
#include "port.h"
#include "acpi.h"

/* SYS_HW backend: one entry point for the Settings app. Returns -1 for unsupported ops. */
static const uint16_t modes[][2] = { { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1366, 768 }, { 1600, 900 }, { 1920, 1080 } };
extern uint32_t io_disk_read_kib, io_net_tx_bytes, io_net_rx_bytes;
int hw_control(uint32_t op, uint32_t arg) {
    switch (op) {
    case HW_SHUTDOWN:
        acpi_poweroff();
        return 0;
    case HW_REBOOT:       system_reset();
    case HW_MEM_FREE_KIB:  return (int)(pmm_free_count() * 4);
    case HW_MEM_TOTAL_KIB: return (int)(pmm_total_count() * 4);
    case HW_UPTIME_MS:     return (int)((uint64_t)timer_ticks() * 1000 / timer_hz());   /* 64-bit: ticks * 1000 overflows 32 bits after ~12 h */
    case HW_MOUSE_SENS_GET: return mouse_get_sensitivity();
    case HW_MOUSE_SENS_SET: if (arg < 25 || arg > 300) return -1; mouse_set_sensitivity((int)arg); return 0;
    case HW_KBD_LAYOUT_GET: return kbd_get_layout();
    case HW_KBD_LAYOUT_SET: return kbd_set_layout((int)arg) ? 0 : -1;
    case HW_RODISK_COUNT:   return svc_rodisk_count();
    case HW_RODISK_MOUNTED: { svc_rodisk_t d; return svc_rodisk_info((int)arg, &d) ? d.mounted : -1; }
    case HW_RODISK_MOUNT:   return (arg & 0x10000u) ? svc_rodisk_mount((int)(arg & 0xFFFF), true) : -1;   /* only an explicit click passes the opt-in bit */
    case HW_RODISK_UNMOUNT: return svc_rodisk_unmount((int)(arg & 0xFFFF));
    case HW_DISPLAY_MODE_COUNT: { if (!gui_active()) return -1; int n = 0; for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) if (gfx_mode_possible(modes[i][0], modes[i][1])) n++; return n ? n : -1; }
    case HW_DISPLAY_MODE_AT: { int n = 0; for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) if (gfx_mode_possible(modes[i][0], modes[i][1]) && n++ == (int)arg) return (int)((uint32_t)modes[i][0] << 16 | modes[i][1]); return -1; }
    case HW_DISPLAY_MODE_SET: {
        for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++)    /* only sizes from the list, never an arbitrary number from user space */
            if (((uint32_t)modes[i][0] << 16 | modes[i][1]) == arg) return gui_set_mode(modes[i][0], modes[i][1]) ? 0 : -1;
        return -1;
    }
    case HW_DISK_READ_KIB: return (int)io_disk_read_kib;               /* Task Manager rates = delta between samples */
    case HW_NET_BYTES_KIB: return (int)((io_net_rx_bytes >> 10) + (io_net_tx_bytes >> 10));
    case HW_CPU_USAGE:     return cpu_usage_percent();
    case HW_CPU_SLEEP:     __asm__ volatile("sti; hlt"); return 0;     /* halt until the next interrupt */
    case HW_NPROCS:        return gui_active() ? 2 : 1;                /* shell/desktop + the running app (one app at a time) */
    case HW_DISPLAY_W:     return gui_active() ? (int)gfx_width() : -1;
    case HW_DISPLAY_H:     return gui_active() ? (int)gfx_height() : -1;
    case HW_THEME:         return theme_hw(arg);                       /* theme engine: mode / manual hue / wallpaper colours (theme_engine.h) */
    case HW_ACCENT:        return gui_accent((int)arg);                /* 0 = accent colour, 1 = text colour on accent, 2 = lighter accent */
    default:               return -1;                    /* volume, display mode switch, gamma: not implemented yet */
    }
}
