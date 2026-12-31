#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "acpi.h"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("[FAIL] %s\n", msg); fails++; } \
    else { printf("[PASS] %s\n", msg); } \
} while (0)

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void wr64le(uint8_t *p, uint64_t v) { wr32le(p, (uint32_t)v); wr32le(p + 4, (uint32_t)(v >> 32)); }

static void fix_checksum(uint8_t *p, uint32_t len, uint32_t csum_off) {
    p[csum_off] = 0;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    p[csum_off] = (uint8_t)(0u - sum);
}

typedef struct {
    uint8_t rsdt[64];
    uint8_t xsdt[64];
    uint8_t fadt[128];
    uint8_t madt[96];
} sim_acpi_t;

static const void *sim_map(uint64_t phys, uint32_t len, void *ctx) {
    (void)len;
    const sim_acpi_t *s = (const sim_acpi_t *)ctx;
    if (phys == 0x1000) return s->rsdt;
    if (phys == 0x2000) return s->xsdt;
    if (phys == 0x3000) return s->fadt;
    if (phys == 0x4000) return s->madt;
    return 0;
}

int main(void) {
    sim_acpi_t s;
    memset(&s, 0, sizeof s);

    /* Build FADT (116 bytes) */
    memcpy(s.fadt, "FACP", 4);
    wr32le(s.fadt + 4, 116);
    wr32le(s.fadt + 64, 0x0604); /* PM1a_CNT */
    wr32le(s.fadt + 76, 0x0608); /* PM_TMR */
    fix_checksum(s.fadt, 116, 9);

    /* Build MADT (2 enabled CPUs, 1 disabled CPU, 1 IOAPIC) */
    memcpy(s.madt, "APIC", 4);
    wr32le(s.madt + 36, 0xFEE00000u);
    uint32_t off = 44;
    s.madt[off] = 0; s.madt[off + 1] = 8; wr32le(s.madt + off + 4, 1); off += 8; /* CPU 0 enabled */
    s.madt[off] = 0; s.madt[off + 1] = 8; wr32le(s.madt + off + 4, 1); off += 8; /* CPU 1 enabled */
    s.madt[off] = 0; s.madt[off + 1] = 8; wr32le(s.madt + off + 4, 0); off += 8; /* CPU 2 disabled */
    s.madt[off] = 1; s.madt[off + 1] = 12; off += 12;                            /* IOAPIC */
    wr32le(s.madt + 4, off);
    fix_checksum(s.madt, off, 9);

    /* Build RSDT (2 entries: FADT, MADT) */
    memcpy(s.rsdt, "RSDT", 4);
    wr32le(s.rsdt + 4, 36 + 8);
    wr32le(s.rsdt + 36, 0x3000);
    wr32le(s.rsdt + 40, 0x4000);
    fix_checksum(s.rsdt, 44, 9);

    /* Build XSDT (2 entries: FADT, MADT) */
    memcpy(s.xsdt, "XSDT", 4);
    wr32le(s.xsdt + 4, 36 + 16);
    wr64le(s.xsdt + 36, 0x3000);
    wr64le(s.xsdt + 44, 0x4000);
    fix_checksum(s.xsdt, 52, 9);

    /* 1. ACPI 1.0 RSDP -> RSDT */
    uint8_t rsdp1[36];
    memset(rsdp1, 0, sizeof rsdp1);
    memcpy(rsdp1, "RSD PTR ", 8);
    rsdp1[15] = 0;
    wr32le(rsdp1 + 16, 0x1000);
    fix_checksum(rsdp1, 20, 8);

    acpi_info_t info;
    CHECK(acpi_parse_tables(rsdp1, sizeof rsdp1, sim_map, &s, &info), "ACPI 1.0 RSDT parse succeeds");
    CHECK(info.valid && info.has_fadt && info.pm1a_cnt == 0x0604 && info.has_madt &&
          info.lapic_addr == 0xFEE00000u && info.cpu_count == 2 && info.ioapic_count == 1,
          "ACPI 1.0 extracts FADT pm1a_cnt and MADT CPU/IOAPIC counts");

    /* 2. ACPI 2.0 RSDP -> XSDT */
    uint8_t rsdp2[36];
    memset(rsdp2, 0, sizeof rsdp2);
    memcpy(rsdp2, "RSD PTR ", 8);
    rsdp2[15] = 2;
    wr32le(rsdp2 + 16, 0x1000);
    wr32le(rsdp2 + 20, 36);
    wr64le(rsdp2 + 24, 0x2000);
    fix_checksum(rsdp2, 20, 8);
    fix_checksum(rsdp2, 36, 32);

    CHECK(acpi_parse_tables(rsdp2, sizeof rsdp2, sim_map, &s, &info), "ACPI 2.0 XSDT parse succeeds");
    CHECK(info.valid && info.revision == 2 && info.cpu_count == 2, "ACPI 2.0 XSDT extracts MADT CPUs");

    /* 3. Bad checksums rejected */
    rsdp2[35] ^= 1;
    CHECK(!acpi_parse_tables(rsdp2, sizeof rsdp2, sim_map, &s, &info), "corrupt RSDP 2.0 extended checksum rejected");
    s.fadt[64] ^= 1;
    CHECK(acpi_parse_tables(rsdp1, sizeof rsdp1, sim_map, &s, &info) && !info.has_fadt,
          "corrupt FADT checksum is skipped without crashing");

    /* 4. Honest battery reporting */
    CHECK(!acpi_battery_present() && acpi_battery_percent() == -1,
          "battery reports absent/-1 when no EC/AML battery driver is present");

    printf("acpi test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
