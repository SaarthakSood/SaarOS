#include "usb_bot.h"
#ifndef HOSTED
#include "kernel.h"
#else
#include <string.h>
#endif

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool usb_bot_cmd(usb_msc_t *m, const uint8_t *cdb, uint8_t cdb_len, void *data_in, uint32_t data_len) {
    if (!m || !m->xfer || !cdb || cdb_len == 0 || cdb_len > 16) return false;
    if (data_len && !data_in) return false;

    uint32_t tag = ++m->next_tag;
    if (!tag) tag = ++m->next_tag;

    uint8_t cbw[31];
    memset(cbw, 0, sizeof cbw);
    wr32le(cbw + 0, 0x43425355u); /* "USBC" */
    wr32le(cbw + 4, tag);
    wr32le(cbw + 8, data_len);
    cbw[12] = data_len ? 0x80u : 0x00u; /* Data-In only */
    cbw[13] = 0;                        /* LUN 0 */
    cbw[14] = cdb_len;
    memcpy(cbw + 15, cdb, cdb_len);

    uint32_t got = 0;
    if (!m->xfer(m->ctx, false, cbw, 31, &got) || got != 31) return false;

    if (data_len) {
        got = 0;
        if (!m->xfer(m->ctx, true, data_in, data_len, &got) || got < data_len) return false;
    }

    uint8_t csw[13];
    memset(csw, 0, sizeof csw);
    got = 0;
    if (!m->xfer(m->ctx, true, csw, 13, &got) || got != 13) return false;
    if (rd32le(csw + 0) != 0x53425355u) return false; /* "USBS" */
    if (rd32le(csw + 4) != tag) return false;
    if (csw[12] != 0) return false;                   /* bCSWStatus != 0 */
    if (rd32le(csw + 8) != 0) return false;           /* non-zero residue */
    return true;
}

bool usb_bot_probe(usb_msc_t *m, usb_bulk_fn xfer, void *ctx) {
    if (!m || !xfer) return false;
    memset(m, 0, sizeof *m);
    m->xfer = xfer;
    m->ctx = ctx;

    uint8_t inq[36];
    uint8_t cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 };
    if (!usb_bot_cmd(m, cdb_inq, 6, inq, sizeof inq)) return false;
    if ((inq[0] & 0x1Fu) != 0) return false; /* only SBC direct-access disk */

    uint8_t cdb_tur[6] = { 0x00, 0, 0, 0, 0, 0 };
    bool tur_ok = false;
    for (int i = 0; i < 3; i++) {
        if (usb_bot_cmd(m, cdb_tur, 6, 0, 0)) { tur_ok = true; break; }
    }
    if (!tur_ok) return false;

    uint8_t cap[8];
    uint8_t cdb_cap[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (!usb_bot_cmd(m, cdb_cap, 10, cap, sizeof cap)) return false;
    uint32_t last_lba = rd32be(cap + 0);
    uint32_t bsz      = rd32be(cap + 4);
    if (bsz < 512 || bsz > 4096 || (bsz & (bsz - 1)) != 0) return false;
    if (last_lba == 0xFFFFFFFFu) return false;

    m->block_size = bsz;
    m->block_count = last_lba + 1u;
    m->ready = true;
    return true;
}

bool usb_bot_read_blocks(usb_msc_t *m, uint32_t lba, uint16_t count, void *buf) {
    if (!m || !m->ready || !count || !buf) return false;
    if (lba >= m->block_count || count > m->block_count - lba) return false;
    uint32_t bytes = (uint32_t)count * m->block_size;
    uint8_t cdb[10] = {
        0x28, 0,
        (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8), (uint8_t)lba,
        0,
        (uint8_t)(count >> 8), (uint8_t)count,
        0
    };
    return usb_bot_cmd(m, cdb, 10, buf, bytes);
}
