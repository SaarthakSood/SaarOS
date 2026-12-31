#pragma once
/* Build-time switches. Each one has a rollback: set it to 0. */
#define CONFIG_PERF          1     /* TSC counters + serial report (perf.c) */
#define CONFIG_GFX_FAST_BLIT 1     /* gfx_flip: 8-byte rep movsq instead of 4-byte rep movsl */
#define CONFIG_GFX_DELTA_FLIP 1    /* gfx_flip: only copy the pixels that changed since the last flip (shadow copy of the screen) */
#define GFX_DEF_W            1280  /* default desktop mode; override at boot with cmdline res=WxH */
#define GFX_DEF_H            720
