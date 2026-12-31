#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "system.h"

/* Virtual device drivers for development & UI/integration testing:
 * Wi-Fi (net_ops_t), Bluetooth (bt_ops_t), Virtual Printers (spooler), and Virtual USB bus.
 * Disabled by default; enabled explicitly via vdrv_enable_all(true), boot cmdline "uitest-net", or shell "vdrv on".
 * Every virtual backend is marked is_test / virtual so it is never mistaken for physical hardware. */

#define VDRV_MAX_PRINTERS 4
#define VDRV_MAX_JOBS     8
#define VDRV_MAX_USB      6

typedef struct {
    char     name[32];
    char     transport[16]; /* "Virtual/IPP", "Virtual/USB", "Virtual/BT" */
    bool     online;
    bool     connected;
    uint32_t jobs_printed;
} vdrv_printer_t;

typedef struct {
    uint32_t id;
    uint8_t  printer_idx;
    char     title[32];
    uint32_t bytes;
    bool     printed;
} vdrv_print_job_t;

typedef struct {
    uint16_t vid, pid;
    uint8_t  dev_class, subclass, proto;
    char     name[32];
    bool     attached;
} vdrv_usb_dev_t;

void vdrv_enable_all(bool on);
bool vdrv_is_enabled(void);

const net_ops_t *vdrv_wifi_ops(void);
const bt_ops_t  *vdrv_bt_ops(void);

/* Virtual printers */
int  vdrv_printer_count(void);
bool vdrv_printer_info(int idx, vdrv_printer_t *out);
bool vdrv_printer_connect(int idx, bool on);
int  vdrv_print_submit(int printer_idx, const char *title, const void *data, uint32_t len);
int  vdrv_job_count(void);
bool vdrv_job_info(int idx, vdrv_print_job_t *out);

/* Virtual USB device bus */
int  vdrv_usb_count(void);
bool vdrv_usb_info(int idx, vdrv_usb_dev_t *out);
bool vdrv_usb_set_attached(int idx, bool attached);
