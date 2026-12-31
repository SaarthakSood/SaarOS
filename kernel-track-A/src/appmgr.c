#include "kernel.h"
#include "appmgr.h"

_Static_assert(sizeof(saar_package_header_t) == 48, "SaarOS package header layout changed");

static bool safe_package_name(const char *s) {
    size_t n = 0;
    if (!s || !*s) return false;
    while (s[n]) {
        unsigned char c = (unsigned char)s[n];
        if (n >= SAAR_PACKAGE_NAME_MAX || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
        n++;
    }
    return true;
}

uint32_t appmgr_checksum(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

int appmgr_validate_package(const void *data, size_t len, saar_package_header_t *out) {
    if (!data || len < sizeof(saar_package_header_t) || len > SAAR_PACKAGE_MAX_BYTES) return -1;
    saar_package_header_t h;
    memcpy(&h, data, sizeof(h));
    if (memcmp(h.magic, SAAR_PACKAGE_MAGIC, 8) || h.header_size != sizeof(h) ||
        h.version != SAAR_PACKAGE_VERSION || h.arch != SAAR_PACKAGE_ARCH_X86_64 ||
        h.abi != SAAR_PACKAGE_ABI_NATIVE || !safe_package_name(h.name)) return -1;
    if (h.payload_size == 0 || h.payload_size != len - sizeof(h)) return -1;
    const uint8_t *payload = (const uint8_t *)data + sizeof(h);
    if (appmgr_checksum(payload, h.payload_size) != h.payload_checksum) return -1;
    if (out) memcpy(out, &h, sizeof(h));
    return 0;
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool has_suffix(const char *s, const char *suffix) {      /* case-insensitive: FOO.EXE == foo.exe */
    size_t a = strlen(s), b = strlen(suffix);
    if (a < b) return false;
    for (size_t i = 0; i < b; i++) if (lower(s[a - b + i]) != lower(suffix[i])) return false;
    return true;
}

app_compat_result_t appmgr_classify_filename(const char *name) {
    app_compat_result_t r = { APP_COMPAT_UNKNOWN, APP_CHECK_UNSUPPORTED_FORMAT,
                              "Unknown", "File extension is not recognised by the current application system." };
    if (!name) return r;
    if (has_suffix(name, ".sapp")) {
        r.kind = APP_COMPAT_NATIVE_SAPP; r.status = APP_CHECK_VALIDATED_NOT_RUNNABLE;
        r.format_name = "SaarOS package";
        r.reason = "Package metadata can be validated and stored; native ELF loading and process isolation are not implemented yet.";
    } else if (has_suffix(name, ".elf")) {
        r.kind = APP_COMPAT_NATIVE_ELF; r.status = APP_CHECK_RUNTIME_MISSING;
        r.format_name = "ELF executable";
        r.reason = "Static x86-64 Linux ELF files can run with the shell command `linux <file>` (stage 1). Dynamic linking, threads and per-process address spaces are not available yet.";
    } else if (has_suffix(name, ".deb") || has_suffix(name, ".rpm") || has_suffix(name, ".AppImage")) {
        r.kind = APP_COMPAT_LINUX_ELF; r.status = APP_CHECK_RUNTIME_MISSING;
        r.format_name = "Linux application";
        r.reason = "Packages need the dynamic loader, a real filesystem layout, threads, signals and a network stack; only static ELF files run today (see LINUX_COMPAT.md).";
    } else if (has_suffix(name, ".exe") || has_suffix(name, ".msi")) {
        r.kind = APP_COMPAT_WINDOWS_PE; r.status = APP_CHECK_RUNTIME_MISSING;
        r.format_name = "Windows application";
        r.reason = "PE/Win32 loader and Wine/Proton compatibility runtime are not present.";
    } else if (has_suffix(name, ".apk")) {
        r.kind = APP_COMPAT_ANDROID_APK; r.status = APP_CHECK_RUNTIME_MISSING;
        r.format_name = "Android package";
        r.reason = "ART/Dalvik, Android framework services and APK package manager are not present.";
    } else if (has_suffix(name, ".html") || has_suffix(name, ".url") || has_suffix(name, ".webapp")) {
        r.kind = APP_COMPAT_WEB_APP; r.status = APP_CHECK_NETWORK_STACK_MISSING;
        r.format_name = "Web application";
        r.reason = "A browser engine can be integrated later; SaarOS currently lacks a production network/TLS stack and browser runtime.";
    }
    return r;
}

static int package_storage_name(const char *name, char out[32]) {
    if (!safe_package_name(name)) return -1;
    size_t n = strlen(name);
    if (n + 9 > 31) return -1;                      /* unreachable while SAAR_PACKAGE_NAME_MAX <= 22; keeps the limit explicit */
    memcpy(out, "app-", 4);
    memcpy(out + 4, name, n);
    memcpy(out + 4 + n, ".sapp", 6);
    return 0;
}

int appmgr_store_package(const char *filename, const void *data, size_t len) {
    saar_package_header_t h;
    char path[32];
    if (!filename || !has_suffix(filename, ".sapp") ||
        appmgr_validate_package(data, len, &h) || package_storage_name(h.name, path)) return -1;
    if (!fs_ready() || len > SAAR_PACKAGE_MAX_BYTES) return -1;
    return fs_write(path, data, (uint32_t)len);
}

int appmgr_remove_package(const char *name) {
    char path[32];
    if (package_storage_name(name, path) || !fs_ready()) return -1;
    return fs_delete(path);
}

int appmgr_install_file(const char *src, saar_package_header_t *out) {
    uint32_t size = 0;
    if (!src || !has_suffix(src, ".sapp") || vfs_finddir(src, &size) < 0 ||
        size < sizeof(saar_package_header_t) || size > SAAR_PACKAGE_MAX_BYTES) return -1;
    uint8_t *buf = kmalloc(size);
    if (!buf) return -1;
    int rc = -1;
    int fd = vfs_open(src, VFS_O_RDONLY);
    if (fd >= 3) {
        int n = vfs_read(fd, buf, size);
        vfs_close(fd);
        saar_package_header_t h;
        if (n >= 0 && (uint32_t)n == size && appmgr_validate_package(buf, size, &h) == 0 &&
            appmgr_store_package(src, buf, size) == 0) { if (out) *out = h; rc = 0; }
    }
    kfree(buf);
    return rc;
}

int appmgr_list(int idx, char name[SAAR_PACKAGE_NAME_MAX + 1], uint32_t *file_size) {
    char fn[32]; uint32_t sz; int seen = 0;
    for (int i = 0; fs_list(i, fn, &sz) == 0; i++) {
        size_t n = strlen(fn);
        if (n < 10 || strncmp(fn, "app-", 4) || strcmp(fn + n - 5, ".sapp")) continue;
        if (seen++ != idx) continue;
        size_t len = n - 9;
        if (len > SAAR_PACKAGE_NAME_MAX) return -1;
        memcpy(name, fn + 4, len); name[len] = 0;
        if (file_size) *file_size = sz;
        return 0;
    }
    return -1;
}
