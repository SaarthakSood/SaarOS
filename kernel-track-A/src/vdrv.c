#include "vdrv.h"
#ifndef HOSTED
#include "kernel.h"
#else
#include <stdio.h>
#include <string.h>
#define ksnprintf snprintf
#endif

static bool g_vdrv_on = false;

/* ---- Virtual Wi-Fi ---- */
static bool w_on = true;
static int  w_conn = -1;
static bool w_enabled(void) { return g_vdrv_on && w_on; }
static int  w_set(bool on) { if (!g_vdrv_on) return -1; w_on = on; if (!on) w_conn = -1; return 0; }
static int  w_scan(net_ap_t *out, int max) {
    static const struct { const char *ssid; int sig; bool sec; } aps[] = {
        { "SaarOS-Lab",   88, true  },
        { "TestNet-A",    80, true  },
        { "TestNet-Open", 58, false },
        { "Office-5G",    42, true  },
    };
    if (!g_vdrv_on || !w_on || !out || max <= 0) return 0;
    int n = 0;
    for (int i = 0; i < 4 && n < max; i++) {
        memset(&out[n], 0, sizeof out[n]);
        ksnprintf(out[n].ssid, 33, "%s", aps[i].ssid);
        out[n].signal = aps[i].sig;
        out[n].secured = aps[i].sec;
        out[n].connected = (w_conn == i);
        n++;
    }
    return n;
}
static int w_connect(const char *ssid, const char *pw) {
    if (!g_vdrv_on || !w_on || !ssid) return -1;
    if (!strcmp(ssid, "TestNet-Open")) { w_conn = 2; return 0; }
    if (!strcmp(ssid, "SaarOS-Lab") && pw && !strcmp(pw, "saaros1234")) { w_conn = 0; return 0; }
    if (!strcmp(ssid, "TestNet-A")  && pw && !strcmp(pw, "test1234"))   { w_conn = 1; return 0; }
    if (!strcmp(ssid, "Office-5G")  && pw && !strcmp(pw, "office5g"))   { w_conn = 3; return 0; }
    return -1;
}
static int w_disc(void) { w_conn = -1; return 0; }
static const net_ops_t g_wifi_ops = { w_enabled, w_set, w_scan, w_connect, w_disc, true };

/* ---- Virtual Bluetooth ---- */
static bool b_on = true;
static int  b_conn = -1;
static bool b_enabled(void) { return g_vdrv_on && b_on; }
static int  b_set(bool on) { if (!g_vdrv_on) return -1; b_on = on; if (!on) b_conn = -1; return 0; }
static int  b_scan(net_ap_t *out, int max) {
    static const struct { const char *name; int rssi; bool paired; } devs[] = {
        { "SaarBuds Pro (Virtual)",    90, true  },
        { "Virtual BT Keyboard",       74, true  },
        { "BT-Receipt-Mini (Virtual)", 62, false },
    };
    if (!g_vdrv_on || !b_on || !out || max <= 0) return 0;
    int n = 0;
    for (int i = 0; i < 3 && n < max; i++) {
        memset(&out[n], 0, sizeof out[n]);
        ksnprintf(out[n].ssid, 33, "%s", devs[i].name);
        out[n].signal = devs[i].rssi;
        out[n].secured = devs[i].paired;
        out[n].connected = (b_conn == i);
        n++;
    }
    return n;
}
static int b_connect(const char *name, const char *pin) {
    if (!g_vdrv_on || !b_on || !name) return -1;
    if (!strcmp(name, "SaarBuds Pro (Virtual)")) { b_conn = 0; return 0; }
    if (!strcmp(name, "Virtual BT Keyboard"))    { b_conn = 1; return 0; }
    if (!strcmp(name, "BT-Receipt-Mini (Virtual)") && (!pin || !*pin || !strcmp(pin, "0000"))) { b_conn = 2; return 0; }
    return -1;
}
static int b_disc(void) { b_conn = -1; return 0; }
static const bt_ops_t g_bt_ops = { b_enabled, b_set, b_scan, b_connect, b_disc, true };

/* ---- Virtual Printers ---- */
static vdrv_printer_t g_printers[VDRV_MAX_PRINTERS] = {
    { "SaarPDF Virtual Printer", "Virtual/IPP", true,  true,  0 },
    { "Virtual Thermal-80",      "Virtual/USB", true,  false, 0 },
    { "BT-Receipt-Mini",         "Virtual/BT",  true,  false, 0 },
    { "",                        "",            false, false, 0 },
};
static int g_n_printers = 3;
static vdrv_print_job_t g_jobs[VDRV_MAX_JOBS];
static int g_n_jobs = 0;
static uint32_t g_next_job_id = 1;

int vdrv_printer_count(void) { return g_vdrv_on ? g_n_printers : 0; }
bool vdrv_printer_info(int idx, vdrv_printer_t *out) {
    if (!g_vdrv_on || idx < 0 || idx >= g_n_printers || !out) return false;
    *out = g_printers[idx];
    return true;
}
bool vdrv_printer_connect(int idx, bool on) {
    if (!g_vdrv_on || idx < 0 || idx >= g_n_printers) return false;
    g_printers[idx].connected = on;
    return true;
}
int vdrv_print_submit(int printer_idx, const char *title, const void *data, uint32_t len) {
    if (!g_vdrv_on || printer_idx < 0 || printer_idx >= g_n_printers) return -1;
    if (!g_printers[printer_idx].online || !g_printers[printer_idx].connected) return -1;
    if (len && !data) return -1;
    int slot = (g_n_jobs < VDRV_MAX_JOBS) ? g_n_jobs++ : (VDRV_MAX_JOBS - 1);
    if (g_n_jobs == VDRV_MAX_JOBS && slot == VDRV_MAX_JOBS - 1) {
        for (int i = 0; i < VDRV_MAX_JOBS - 1; i++) g_jobs[i] = g_jobs[i + 1];
    }
    vdrv_print_job_t *j = &g_jobs[slot];
    memset(j, 0, sizeof *j);
    j->id = g_next_job_id++;
    j->printer_idx = (uint8_t)printer_idx;
    ksnprintf(j->title, sizeof j->title, "%s", (title && *title) ? title : "untitled");
    j->bytes = len;
    j->printed = true;
    g_printers[printer_idx].jobs_printed++;
    return (int)j->id;
}
int vdrv_job_count(void) { return g_vdrv_on ? g_n_jobs : 0; }
bool vdrv_job_info(int idx, vdrv_print_job_t *out) {
    if (!g_vdrv_on || idx < 0 || idx >= g_n_jobs || !out) return false;
    *out = g_jobs[idx];
    return true;
}

/* ---- Virtual USB Bus ---- */
static vdrv_usb_dev_t g_usb[VDRV_MAX_USB] = {
    { 0x1D6B, 0x0104, 0x08, 0x06, 0x50, "Virtual USB Flash 64MB",  true },
    { 0x0627, 0x0001, 0x03, 0x01, 0x01, "Virtual USB Keyboard",    true },
    { 0x04B8, 0x0202, 0x07, 0x01, 0x02, "Virtual USB Printer",     true },
    { 0x0D8C, 0x0014, 0x01, 0x01, 0x00, "Virtual USB Audio DAC",   false },
};
static int g_n_usb = 4;

int vdrv_usb_count(void) { return g_vdrv_on ? g_n_usb : 0; }
bool vdrv_usb_info(int idx, vdrv_usb_dev_t *out) {
    if (!g_vdrv_on || idx < 0 || idx >= g_n_usb || !out) return false;
    *out = g_usb[idx];
    return true;
}
bool vdrv_usb_set_attached(int idx, bool attached) {
    if (!g_vdrv_on || idx < 0 || idx >= g_n_usb) return false;
    g_usb[idx].attached = attached;
    return true;
}

void vdrv_enable_all(bool on) {
    g_vdrv_on = on;
    if (on) {
        w_on = true; b_on = true;
#ifndef HOSTED
        net_register(&g_wifi_ops);
        bt_register(&g_bt_ops);
#endif
    } else {
        w_conn = -1; b_conn = -1;
#ifndef HOSTED
        net_register(0);
        bt_register(0);
#endif
    }
}
bool vdrv_is_enabled(void) { return g_vdrv_on; }
const net_ops_t *vdrv_wifi_ops(void) { return g_vdrv_on ? &g_wifi_ops : 0; }
const bt_ops_t  *vdrv_bt_ops(void)   { return g_vdrv_on ? &g_bt_ops : 0; }
