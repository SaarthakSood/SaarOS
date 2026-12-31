#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "vdrv.h"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("[FAIL] %s\n", msg); fails++; } \
    else { printf("[PASS] %s\n", msg); } \
} while (0)

int main(void) {
    /* 1. Disabled by default */
    CHECK(!vdrv_is_enabled() && !vdrv_wifi_ops() && !vdrv_bt_ops() &&
          vdrv_printer_count() == 0 && vdrv_usb_count() == 0,
          "virtual drivers are disabled by default");

    /* 2. Enable all virtual backends */
    vdrv_enable_all(true);
    CHECK(vdrv_is_enabled(), "vdrv_enable_all(true) enables virtual drivers");

    /* 3. Virtual Wi-Fi */
    const net_ops_t *w = vdrv_wifi_ops();
    CHECK(w && w->is_test && w->enabled(), "virtual Wi-Fi ops marked is_test and enabled");
    net_ap_t aps[8];
    int n_ap = w->scan(aps, 8);
    CHECK(n_ap == 4, "virtual Wi-Fi scan returns 4 APs");
    CHECK(w->connect("SaarOS-Lab", "wrong") != 0, "virtual Wi-Fi rejects wrong password");
    CHECK(w->connect("SaarOS-Lab", "saaros1234") == 0, "virtual Wi-Fi connects with valid password");
    n_ap = w->scan(aps, 8);
    CHECK(n_ap == 4 && aps[0].connected, "virtual Wi-Fi marks connected AP");
    w->disconnect();

    /* 4. Virtual Bluetooth */
    const bt_ops_t *b = vdrv_bt_ops();
    CHECK(b && b->is_test && b->enabled(), "virtual Bluetooth ops marked is_test and enabled");
    net_ap_t bts[8];
    int n_bt = b->scan(bts, 8);
    CHECK(n_bt == 3, "virtual Bluetooth scan returns 3 devices");
    CHECK(b->connect("SaarBuds Pro (Virtual)", "") == 0, "virtual Bluetooth connects SaarBuds Pro");
    n_bt = b->scan(bts, 8);
    CHECK(bts[0].connected, "virtual Bluetooth marks connected device");
    b->disconnect();

    /* 5. Virtual Printers + Print Jobs */
    CHECK(vdrv_printer_count() == 3, "3 virtual printers enumerated");
    vdrv_printer_t pr;
    CHECK(vdrv_printer_info(1, &pr) && !pr.connected, "Virtual Thermal-80 initially disconnected");
    CHECK(vdrv_print_submit(1, "doc.txt", "abc", 3) < 0, "printing to disconnected printer refused");
    CHECK(vdrv_printer_connect(1, true), "connect Virtual Thermal-80");
    int jid = vdrv_print_submit(1, "receipt.txt", "Total: $10", 10);
    CHECK(jid > 0 && vdrv_job_count() == 1, "print job submitted and recorded");
    vdrv_print_job_t jb;
    CHECK(vdrv_job_info(0, &jb) && jb.printed && jb.bytes == 10, "print job marked printed with byte count");

    /* 6. Virtual USB Bus */
    CHECK(vdrv_usb_count() == 4, "4 virtual USB devices enumerated");
    vdrv_usb_dev_t ud;
    CHECK(vdrv_usb_info(3, &ud) && !ud.attached, "Virtual USB Audio DAC initially detached");
    CHECK(vdrv_usb_set_attached(3, true) && vdrv_usb_info(3, &ud) && ud.attached, "attach virtual USB device");

    /* 7. Disable cleanly */
    vdrv_enable_all(false);
    CHECK(!vdrv_is_enabled() && vdrv_printer_count() == 0 && vdrv_usb_count() == 0,
          "vdrv_enable_all(false) cleanly disables all virtual backends");

    printf("vdrv test: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
