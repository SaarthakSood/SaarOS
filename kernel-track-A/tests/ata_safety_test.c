/* Host test of the ATA write lock (src/ata.c) against a mocked IDE disk. Build twice: default and -DSAAROS_TEST_DISK_WRITES.
 * Expected: the default build NEVER issues a write command; the test build writes only for a hypervisor + emulated-model disk. */
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
uint16_t mock_id[256]; int mock_write_cmds, mock_write_words, mock_flush_cmds; uint8_t mock_status;
#include "../src/ata.c"
bool ahci_init(void) { return false; } uint32_t ahci_sectors(void) { return 0; } bool ahci_read(uint32_t a, uint32_t b, void *c) { (void)a; (void)b; (void)c; return false; }
bool nvme_init(void) { return false; } uint32_t nvme_sectors(void) { return 0; } bool nvme_read(uint32_t a, uint32_t b, void *c) { (void)a; (void)b; (void)c; return false; }
static int fails;
#define CHECK(c, m) do { if (c) printf("PASS %s\n", m); else { printf("FAIL %s\n", m); fails++; } } while (0)
static void set_model(const char *name) {
    char m[40]; memset(m, ' ', 40); memcpy(m, name, strlen(name));
    memset(mock_id, 0, sizeof mock_id);
    for (int i = 0; i < 20; i++) mock_id[27 + i] = (uint16_t)(((uint8_t)m[2 * i] << 8) | (uint8_t)m[2 * i + 1]);
    mock_id[60] = 0x4000; mock_id[61] = 0;
}
static bool try_write(int hv, const char *model) {
    uint8_t sec[512] = {0}; ata_test_hv = hv; set_model(model); mock_write_cmds = mock_write_words = mock_flush_cmds = 0; mock_status = 0;
    if (!ata_init()) return false;
    return ata_write(100, 1, sec);
}
int main(void) {
#ifdef SAAROS_TEST_DISK_WRITES
    puts("build: TEST (SAAROS_TEST_DISK_WRITES)");
    CHECK(try_write(1, "QEMU HARDDISK") && mock_write_cmds == 1 && mock_write_words == 256 && ata_writes_allowed(), "hypervisor + QEMU disk: write allowed");
    CHECK(try_write(1, "VBOX HARDDISK") && mock_write_cmds == 1, "hypervisor + VirtualBox disk: write allowed");
    CHECK(!try_write(0, "QEMU HARDDISK") && mock_write_cmds == 0 && !ata_writes_allowed(), "no hypervisor: refused, no command issued");
    CHECK(!try_write(1, "Samsung SSD 860 EVO") && mock_write_cmds == 0 && mock_write_words == 0 && !ata_writes_allowed(), "hypervisor + real-disk model: refused, no command issued");
#else
    puts("build: DEFAULT (release)");
    CHECK(!try_write(1, "QEMU HARDDISK") && mock_write_cmds == 0 && mock_write_words == 0 && mock_flush_cmds == 0, "hypervisor + QEMU disk: still refused, no command issued");
    CHECK(!try_write(0, "Samsung SSD 860 EVO") && mock_write_cmds == 0, "bare metal: refused");
    CHECK(!ata_writes_allowed(), "ata_writes_allowed() is false");
#endif
    { uint8_t b[512]; ata_test_hv = 1; set_model("Samsung SSD 860 EVO"); ata_init(); CHECK(ata_read(0, 1, b), "read still works"); }
    printf("ata safety test: %d failure(s)\n", fails); return fails != 0;
}
