#pragma once
/* host mock of the legacy IDE controller for tests/ata_safety_test.c (shadows include/port.h) */
#include <stdint.h>
#include <string.h>
extern uint16_t mock_id[256];
extern int mock_write_cmds, mock_write_words, mock_flush_cmds;
extern uint8_t mock_status;
static inline void outb(uint16_t p, uint8_t v) {
    if (p == 0x1F7) { mock_status = 0x58; if (v == 0x30) mock_write_cmds++; if (v == 0xE7) mock_flush_cmds++; }
}
static inline uint8_t inb(uint16_t p) { return p == 0x1F7 ? mock_status : 0; }
static inline void io_wait(void) {}
static inline void outw(uint16_t p, uint16_t v) { (void)p; (void)v; }
static inline uint16_t inw(uint16_t p) { (void)p; return 0; }
static inline void outl(uint16_t p, uint32_t v) { (void)p; (void)v; }
static inline uint32_t inl(uint16_t p) { (void)p; return 0; }
static inline void insw(uint16_t p, void *buf, uint32_t n) { (void)p; memset(buf, 0, n * 2); if (n == 256) memcpy(buf, mock_id, 512); }
static inline void outsw(uint16_t p, const void *buf, uint32_t n) { (void)p; (void)buf; mock_write_words += (int)n; }
