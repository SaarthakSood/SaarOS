#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool     valid;
    uint8_t  revision;
    bool     has_fadt;
    uint32_t pm1a_cnt;
    uint32_t pm1b_cnt;
    uint32_t pm_tmr;
    uint32_t fadt_flags;
    bool     has_madt;
    uint32_t lapic_addr;
    uint16_t cpu_count;
    uint16_t ioapic_count;
} acpi_info_t;

typedef const void *(*acpi_map_fn)(uint64_t phys, uint32_t len, void *ctx);

bool acpi_checksum_ok(const void *p, uint32_t len);
bool acpi_rsdp_valid(const void *rsdp, uint32_t max_len);
bool acpi_sdt_valid(const void *sdt, uint32_t max_len);
bool acpi_parse_tables(const void *rsdp, uint32_t max_len, acpi_map_fn map_fn, void *ctx, acpi_info_t *out);

bool acpi_init(void);
const acpi_info_t *acpi_get_info(void);
void acpi_poweroff(void);
bool acpi_battery_present(void);
int  acpi_battery_percent(void); /* -1 when no hardware battery/EC driver is present */
