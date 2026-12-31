/* Types/prototypes for loop_check.c. Mock build (loop_check_test.c): own typedefs. Real build (-DLOOP_CHECK_REAL): the kernel headers. */
#ifndef SAAROS_LOOP_CHECK_SHIM_H
#define SAAROS_LOOP_CHECK_SHIM_H
#ifdef LOOP_CHECK_REAL
#include "kernel.h"
#include "system.h"
#else
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef struct { char dev[16]; char label[32]; char fstype[16]; uint32_t size_mib; bool mounted; } svc_rodisk_t;
typedef struct { char name[32]; uint32_t flags; uint32_t size; } vfs_dirent_t;
int host_rodisk_count(void);
bool host_rodisk_info(int i, svc_rodisk_t *o);
int host_rodisk_mount(int i, bool opt_in);
int host_rodisk_unmount(int i);
int host_ro_readdir(const char *path, int idx, vfs_dirent_t *out);
int host_ro_read(const char *path, uint32_t off, void *buf, uint32_t max);
#endif
#endif
