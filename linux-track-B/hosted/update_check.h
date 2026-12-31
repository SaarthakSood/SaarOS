/* "Check for updates": version comparison, shared by host.c and update_check_test.c */
#pragma once
#include <stdio.h>
/* 1 = latest is newer than current, 0 = not newer, -1 = latest is not a version */
static inline int upd_compare(const char *latest, const char *current) {
    int a[3] = { 0, 0, 0 }, b[3] = { 0, 0, 0 };
    if (*latest == 'v') latest++;
    if (sscanf(latest, "%d.%d.%d", &a[0], &a[1], &a[2]) < 2) return -1;
    sscanf(current, "%d.%d.%d", &b[0], &b[1], &b[2]);
    for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] > b[i];
    return 0;
}
