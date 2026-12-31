#include "acpi.h"
#ifndef HOSTED
#include "kernel.h"
#include "port.h"
#else
#include <string.h>
#endif

static acpi_info_t g_acpi;

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64le(const uint8_t *p) {
    return (uint64_t)rd32le(p) | ((uint64_t)rd32le(p + 4) << 32);
}

bool acpi_checksum_ok(const void *p, uint32_t len) {
    if (!p || !len) return false;
    const uint8_t *b = (const uint8_t *)p;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum = (uint8_t)(sum + b[i]);
    return sum == 0;
}

bool acpi_rsdp_valid(const void *rsdp, uint32_t max_len) {
    if (!rsdp || max_len < 20) return false;
    const uint8_t *b = (const uint8_t *)rsdp;
    if (memcmp(b, "RSD PTR ", 8) != 0) return false;
    if (!acpi_checksum_ok(b, 20)) return false;
    uint8_t rev = b[15];
    if (rev >= 2) {
        if (max_len < 36) return false;
        uint32_t len = rd32le(b + 20);
        if (len < 36 || len > max_len) return false;
        if (!acpi_checksum_ok(b, len)) return false;
    }
    return true;
}

bool acpi_sdt_valid(const void *sdt, uint32_t max_len) {
    if (!sdt || max_len < 36) return false;
    const uint8_t *b = (const uint8_t *)sdt;
    uint32_t len = rd32le(b + 4);
    if (len < 36 || len > max_len) return false;
    return acpi_checksum_ok(b, len);
}

static void parse_fadt(const uint8_t *b, uint32_t len, acpi_info_t *out) {
    if (len < 116) return;
    out->has_fadt = true;
    out->pm1a_cnt = rd32le(b + 64);
    out->pm1b_cnt = rd32le(b + 68);
    out->pm_tmr   = rd32le(b + 76);
    out->fadt_flags = rd32le(b + 112);
}

static void parse_madt(const uint8_t *b, uint32_t len, acpi_info_t *out) {
    if (len < 44) return;
    out->has_madt = true;
    out->lapic_addr = rd32le(b + 36);
    uint32_t off = 44;
    while (off + 2 <= len) {
        uint8_t rtype = b[off];
        uint8_t rlen  = b[off + 1];
        if (rlen < 2 || off + rlen > len) break;
        if (rtype == 0 && rlen >= 8) {
            if (rd32le(b + off + 4) & 1u) out->cpu_count++;
        } else if (rtype == 1 && rlen >= 12) {
            out->ioapic_count++;
        }
        off += rlen;
    }
}

static void inspect_table(const uint8_t *tbl, uint32_t max_len, acpi_info_t *out) {
    if (!acpi_sdt_valid(tbl, max_len)) return;
    uint32_t len = rd32le(tbl + 4);
    if (memcmp(tbl, "FACP", 4) == 0) parse_fadt(tbl, len, out);
    else if (memcmp(tbl, "APIC", 4) == 0) parse_madt(tbl, len, out);
}

bool acpi_parse_tables(const void *rsdp, uint32_t max_len, acpi_map_fn map_fn, void *ctx, acpi_info_t *out) {
    if (!out || !map_fn || !acpi_rsdp_valid(rsdp, max_len)) return false;
    memset(out, 0, sizeof *out);
    const uint8_t *rb = (const uint8_t *)rsdp;
    out->revision = rb[15];

    if (out->revision >= 2) {
        uint64_t xsdt_pa = rd64le(rb + 24);
        const uint8_t *xsdt = (const uint8_t *)map_fn(xsdt_pa, 4096, ctx);
        if (xsdt && memcmp(xsdt, "XSDT", 4) == 0 && acpi_sdt_valid(xsdt, 4096)) {
            uint32_t len = rd32le(xsdt + 4);
            uint32_t n = (len - 36) / 8u;
            for (uint32_t i = 0; i < n; i++) {
                uint64_t pa = rd64le(xsdt + 36 + i * 8u);
                const uint8_t *t = (const uint8_t *)map_fn(pa, 4096, ctx);
                if (t) inspect_table(t, 4096, out);
            }
            out->valid = true;
            return true;
        }
    }

    uint32_t rsdt_pa = rd32le(rb + 16);
    const uint8_t *rsdt = (const uint8_t *)map_fn(rsdt_pa, 4096, ctx);
    if (!rsdt || memcmp(rsdt, "RSDT", 4) != 0 || !acpi_sdt_valid(rsdt, 4096)) return false;
    uint32_t len = rd32le(rsdt + 4);
    uint32_t n = (len - 36) / 4u;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t pa = rd32le(rsdt + 36 + i * 4u);
        const uint8_t *t = (const uint8_t *)map_fn(pa, 4096, ctx);
        if (t) inspect_table(t, 4096, out);
    }
    out->valid = true;
    return true;
}

#ifndef HOSTED
static const void *acpi_id_map(uint64_t phys, uint32_t len, void *ctx) {
    (void)ctx;
    if (!phys || phys + len > 0x100000000ull) return 0; /* identity-mapped < 4 GiB */
    return (const void *)(uintptr_t)phys;
}

bool acpi_init(void) {
    memset(&g_acpi, 0, sizeof g_acpi);
    uint16_t ebda_seg = 0;
    memcpy(&ebda_seg, (const void *)(uintptr_t)0x40E, sizeof ebda_seg);
    uint32_t ebda = ((uint32_t)ebda_seg) << 4;
    if (ebda >= 0x80000u && ebda < 0xA0000u) {
        for (uint32_t a = ebda; a + 36 <= ebda + 1024u; a += 16) {
            const void *p = (const void *)(uintptr_t)a;
            if (acpi_rsdp_valid(p, 1024u) && acpi_parse_tables(p, 1024u, acpi_id_map, 0, &g_acpi)) {
                return true;
            }
        }
    }
    for (uint32_t a = 0xE0000u; a + 36 <= 0x100000u; a += 16) {
        const void *p = (const void *)(uintptr_t)a;
        if (acpi_rsdp_valid(p, 0x100000u - a) && acpi_parse_tables(p, 0x100000u - a, acpi_id_map, 0, &g_acpi)) {
            return true;
        }
    }
    return false;
}

void acpi_poweroff(void) {
    if (g_acpi.valid && g_acpi.has_fadt && g_acpi.pm1a_cnt && g_acpi.pm1a_cnt <= 0xFFFFu) {
        outw((uint16_t)g_acpi.pm1a_cnt, 1u << 13);
    }
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    for (;;) __asm__ volatile("cli; hlt");
}
#else
bool acpi_init(void) { memset(&g_acpi, 0, sizeof g_acpi); return false; }
void acpi_poweroff(void) {}
#endif

const acpi_info_t *acpi_get_info(void) { return &g_acpi; }
bool acpi_battery_present(void) { return false; }
int  acpi_battery_percent(void) { return -1; }
