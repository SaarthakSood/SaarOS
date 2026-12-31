#include "audio.h"
#ifndef HOSTED
#include "kernel.h"
#include "port.h"

/* Intel AC'97 PCI audio driver (class 04/01/00, e.g. QEMU -device AC97 / 8086:2415).
 * Uses NAM (BAR0) mixer I/O + NABM (BAR1) bus-master PCM-Out BDL with bounded polling. */

typedef struct {
    uint32_t addr;
    uint16_t samples; /* number of 16-bit samples (not frames) */
    uint16_t flags;   /* bit 14 = BUP, bit 15 = IOC */
} __attribute__((packed)) ac97_bdl_t;

static uint16_t nam, nabm;
static ac97_bdl_t *bdl;
static int16_t *pcm_buf;
static bool g_ready;
static int  g_vol = 80;

bool audio_init(void) {
    if (g_ready) return true;
    uint8_t b, s, f;
    if (!pci_find_class(0x04, 0x01, 0x00, &b, &s, &f) &&
        !pci_find(0x8086, 0x2415, &b, &s, &f) &&
        !pci_find(0x8086, 0x24C5, &b, &s, &f)) {
        return false;
    }
    uint32_t bar0 = pci_read32(b, s, f, 0x10);
    uint32_t bar1 = pci_read32(b, s, f, 0x14);
    if (!(bar0 & 1) || !(bar1 & 1)) return false;
    nam  = (uint16_t)(bar0 & ~3u);
    nabm = (uint16_t)(bar1 & ~3u);
    if (!nam || !nabm) return false;

    pci_write32(b, s, f, 4, (pci_read32(b, s, f, 4) & 0xFFFFu) | 5u); /* I/O + Bus Master */

    /* Global reset */
    outl(nabm + 0x2C, 0x02u);
    for (uint32_t i = 0; i < 100000; i++) io_wait();
    outw(nam + 0x00, 0xFFFFu); /* codec reset */
    for (uint32_t i = 0; i < 50000; i++) io_wait();

    uint32_t bdl_f = pmm_alloc_frame();
    uint32_t pcm_f = pmm_alloc_frame();
    if (!bdl_f || !pcm_f) return false;
    bdl = (ac97_bdl_t *)(uintptr_t)bdl_f;
    pcm_buf = (int16_t *)(uintptr_t)pcm_f;
    memset(bdl, 0, 4096);
    memset(pcm_buf, 0, 4096);

    g_ready = true;
    audio_set_volume((uint8_t)g_vol);
    return true;
}

bool audio_ready(void) { return g_ready; }

bool audio_set_volume(uint8_t percent) {
    if (!g_ready) return false;
    if (percent > 100) percent = 100;
    g_vol = percent;
    uint8_t atten = (uint8_t)(((100 - percent) * 31) / 100);
    uint16_t v = (uint16_t)(((uint16_t)atten << 8) | atten);
    if (percent == 0) v |= 0x8000u; /* mute */
    outw(nam + 0x02, v);            /* Master Volume */
    outw(nam + 0x18, v);            /* PCM Out Volume */
    return true;
}

int audio_get_volume(void) { return g_ready ? g_vol : -1; }

bool audio_play_pcm(const int16_t *stereo_samples, uint32_t frame_count, uint32_t sample_rate) {
    if (!g_ready || !stereo_samples || !frame_count) return false;
    (void)sample_rate; /* AC'97 fixed 48 kHz unless VRA enabled */

    /* Reset PCM Out channel */
    outb(nabm + 0x1B, 0x02);
    for (uint32_t i = 0; i < 10000 && (inb(nabm + 0x1B) & 0x02); i++) io_wait();

    uint32_t max_frames = 4096u / 4u; /* 1024 stereo 16-bit frames per 4 KiB page */
    uint32_t off = 0;
    while (off < frame_count) {
        uint32_t chunk = frame_count - off;
        if (chunk > max_frames) chunk = max_frames;
        memcpy(pcm_buf, stereo_samples + off * 2u, chunk * 4u);

        bdl[0].addr = (uint32_t)(uintptr_t)pcm_buf;
        bdl[0].samples = (uint16_t)(chunk * 2u);
        bdl[0].flags = 0x4000u; /* BUP */

        outl(nabm + 0x10, (uint32_t)(uintptr_t)bdl); /* PO_BDBAR */
        outb(nabm + 0x15, 0);                        /* PO_LVI = 0 */
        outb(nabm + 0x1B, 0x01);                     /* RUN */

        for (uint32_t t = 0; t < 2000000; t++) {
            if (inw(nabm + 0x16) & 0x01u) break;     /* DCH: DMA Controller Halted */
            io_wait();
        }
        outb(nabm + 0x1B, 0x00);
        outw(nabm + 0x16, 0x1Cu);                    /* clear status bits */
        off += chunk;
    }
    return true;
}

bool audio_beep(uint32_t freq_hz, uint32_t ms) {
    if (!g_ready && !audio_init()) return false;
    if (!freq_hz || !ms) return false;
    if (ms > 1000) ms = 1000;
    uint32_t frames = (48000u * ms) / 1000u;
    if (frames > 1024u) frames = 1024u;
    static int16_t tone[1024 * 2];
    uint32_t half = 48000u / (freq_hz * 2u);
    if (!half) half = 1;
    for (uint32_t i = 0; i < frames; i++) {
        int16_t s = ((i / half) & 1u) ? 6000 : -6000;
        tone[i * 2] = s;
        tone[i * 2 + 1] = s;
    }
    return audio_play_pcm(tone, frames, 48000u);
}
#else
bool audio_init(void) { return false; }
bool audio_ready(void) { return false; }
bool audio_set_volume(uint8_t p) { (void)p; return false; }
int  audio_get_volume(void) { return -1; }
bool audio_play_pcm(const int16_t *s, uint32_t n, uint32_t r) { (void)s; (void)n; (void)r; return false; }
bool audio_beep(uint32_t f, uint32_t ms) { (void)f; (void)ms; return false; }
#endif
