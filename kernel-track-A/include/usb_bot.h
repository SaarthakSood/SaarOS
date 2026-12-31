#pragma once
#include <stdint.h>
#include <stdbool.h>

/* USB Mass Storage Bulk-Only Transport (BOT) + read-only SCSI block commands.
 * No write command exists in this module. */

typedef bool (*usb_bulk_fn)(void *ctx, bool dir_in, void *buf, uint32_t len, uint32_t *actual);

typedef struct {
    usb_bulk_fn xfer;
    void       *ctx;
    uint32_t    next_tag;
    uint32_t    block_size;
    uint32_t    block_count;
    bool        ready;
} usb_msc_t;

bool usb_bot_cmd(usb_msc_t *m, const uint8_t *cdb, uint8_t cdb_len, void *data_in, uint32_t data_len);
bool usb_bot_probe(usb_msc_t *m, usb_bulk_fn xfer, void *ctx);
bool usb_bot_read_blocks(usb_msc_t *m, uint32_t lba, uint16_t count, void *buf);
