#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* SaarOS package/compatibility contract v1. This is metadata and validation only;
 * packages are not executable until the native ELF loader/process model lands. */
#define SAAR_PACKAGE_MAGIC "SAARAPP1"
#define SAAR_PACKAGE_VERSION 1u
#define SAAR_PACKAGE_ARCH_X86_64 1u
#define SAAR_PACKAGE_ABI_NATIVE 1u
#define SAAR_PACKAGE_MAX_BYTES 65536u
#define SAAR_PACKAGE_NAME_MAX 22u   /* storage name "app-<name>.sapp" must fit SaarFS' 31-char limit */

typedef struct __attribute__((packed)) {
    char magic[8];
    uint16_t header_size;
    uint16_t version;
    uint16_t arch;
    uint16_t abi;
    uint32_t payload_size;
    uint32_t payload_checksum;
    char name[24];
} saar_package_header_t;

typedef enum {
    APP_COMPAT_NATIVE_SAPP = 0,
    APP_COMPAT_NATIVE_ELF,
    APP_COMPAT_LINUX_ELF,
    APP_COMPAT_WINDOWS_PE,
    APP_COMPAT_ANDROID_APK,
    APP_COMPAT_WEB_APP,
    APP_COMPAT_UNKNOWN
} app_compat_kind_t;

typedef enum {
    APP_CHECK_READY = 0,
    APP_CHECK_VALIDATED_NOT_RUNNABLE,
    APP_CHECK_RUNTIME_MISSING,
    APP_CHECK_NETWORK_STACK_MISSING,
    APP_CHECK_UNSUPPORTED_FORMAT,
    APP_CHECK_INVALID_PACKAGE
} app_check_status_t;

typedef struct {
    app_compat_kind_t kind;
    app_check_status_t status;
    const char *format_name;
    const char *reason;
} app_compat_result_t;

/* FNV-1a detects accidental corruption; it is not a cryptographic signature. */
uint32_t appmgr_checksum(const void *data, size_t len);
int appmgr_validate_package(const void *data, size_t len, saar_package_header_t *out);
app_compat_result_t appmgr_classify_filename(const char *filename);
int appmgr_store_package(const char *filename, const void *data, size_t len);
int appmgr_remove_package(const char *name);                          /* package name, not a file name */
int appmgr_install_file(const char *src, saar_package_header_t *out);  /* read src (VFS path), validate, store; 0 = ok */
int appmgr_list(int idx, char name[SAAR_PACKAGE_NAME_MAX + 1], uint32_t *file_size); /* 0 = ok, -1 = no more */
