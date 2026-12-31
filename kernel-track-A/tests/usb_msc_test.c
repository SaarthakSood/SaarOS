#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "usb_bot.h"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("[FAIL] %s\n", msg); fails++; } \
    else { printf("[PASS] %s\n", msg); } \
} while (0)

#define DISK_BLOCKS 16u
#define BLK_SZ      512u
static uint8_t disk[DISK_BLOCKS * BLK_SZ];

typedef struct {
    uint8_t  inq_type;
    uint32_t cap_last_lba;
    uint32_t cap_bsz;
    uint8_t  csw_status;
    uint32_t csw_residue;
    bool     bad_csw_sig;
    bool     bad_csw_tag;
    uint32_t last_tag;
    uint8_t  last_op;
    uint32_t last_lba;
    uint16_t last_cnt;
    uint8_t  stage; /* 0=expect CBW, 1=data-in, 2=csw */
    uint8_t  data_buf[4096];
    uint32_t data_len;
} sim_msc_t;

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool sim_xfer(void *ctx, bool dir_in, void *buf, uint32_t len, uint32_t *actual) {
    sim_msc_t *s = (sim_msc_t *)ctx;
    uint8_t *p = (uint8_t *)buf;
    if (!dir_in) {
        if (len != 31 || rd32le(p) != 0x43425355u) return false;
        s->last_tag = rd32le(p + 4);
        s->data_len = rd32le(p + 8);
        s->last_op  = p[15];
        memset(s->data_buf, 0, sizeof s->data_buf);
        if (s->last_op == 0x12) {
            s->data_buf[0] = s->inq_type;
        } else if (s->last_op == 0x25) {
            wr32be(s->data_buf + 0, s->cap_last_lba);
            wr32be(s->data_buf + 4, s->cap_bsz);
        } else if (s->last_op == 0x28) {
            s->last_lba = rd32be(p + 17);
            s->last_cnt = (uint16_t)(((uint16_t)p[22] << 8) | p[23]);
            if (s->last_lba + s->last_cnt <= DISK_BLOCKS && s->data_len <= sizeof s->data_buf) {
                memcpy(s->data_buf, disk + s->last_lba * BLK_SZ, s->data_len);
            }
        }
        s->stage = s->data_len ? 1 : 2;
        if (actual) *actual = len;
        return true;
    }
    if (s->stage == 1) {
        uint32_t n = (len < s->data_len) ? len : s->data_len;
        memcpy(p, s->data_buf, n);
        s->stage = 2;
        if (actual) *actual = n;
        return true;
    }
    if (s->stage == 2 && len == 13) {
        wr32le(p + 0, s->bad_csw_sig ? 0xDEADBEEFu : 0x53425355u);
        wr32le(p + 4, s->bad_csw_tag ? (s->last_tag ^ 1u) : s->last_tag);
        wr32le(p + 8, s->csw_residue);
        p[12] = s->csw_status;
        s->stage = 0;
        if (actual) *actual = 13;
        return true;
    }
    return false;
}

int main(void) {
    for (uint32_t i = 0; i < sizeof disk; i++) disk[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);

    sim_msc_t s;
    memset(&s, 0, sizeof s);
    s.inq_type = 0x00;
    s.cap_last_lba = DISK_BLOCKS - 1;
    s.cap_bsz = BLK_SZ;

    usb_msc_t m;
    CHECK(usb_bot_probe(&m, sim_xfer, &s), "USB BOT probe succeeds on SBC disk");
    CHECK(m.ready && m.block_size == 512 && m.block_count == DISK_BLOCKS,
          "READ CAPACITY(10) sets 16 blocks x 512 B");

    uint8_t buf[1024];
    CHECK(usb_bot_read_blocks(&m, 3, 2, buf) && memcmp(buf, disk + 3 * 512, 1024) == 0,
          "READ(10) reads 2 blocks at LBA 3 accurately");
    CHECK(!usb_bot_read_blocks(&m, DISK_BLOCKS, 1, buf), "out-of-range LBA refused");
    CHECK(!usb_bot_read_blocks(&m, DISK_BLOCKS - 1, 2, buf), "LBA+count overflow refused");

    /* Rejection cases */
    s.csw_status = 1;
    CHECK(!usb_bot_read_blocks(&m, 0, 1, buf), "CSW status != 0 fails");
    s.csw_status = 0; s.csw_residue = 4;
    CHECK(!usb_bot_read_blocks(&m, 0, 1, buf), "CSW non-zero residue fails");
    s.csw_residue = 0; s.bad_csw_tag = true;
    CHECK(!usb_bot_read_blocks(&m, 0, 1, buf), "CSW tag mismatch fails");
    s.bad_csw_tag = false; s.bad_csw_sig = true;
    CHECK(!usb_bot_read_blocks(&m, 0, 1, buf), "CSW bad signature fails");
    s.bad_csw_sig = false;

    /* Non-disk peripheral type rejected */
    s.inq_type = 0x05; /* CD-ROM */
    CHECK(!usb_bot_probe(&m, sim_xfer, &s), "non-SBC peripheral type rejected");
    s.inq_type = 0x00;
    s.cap_bsz = 1000; /* non-power-of-2 */
    CHECK(!usb_bot_probe(&m, sim_xfer, &s), "invalid block size rejected");

    printf("usb msc test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
