/* Host-side regression tests for the directory/VFS layer. ATA is a memory-backed 512-byte-sector disk. */
#include "kernel.h"
#include "system.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#define TEST_SECTORS 256u
static uint8_t disk_image[TEST_SECTORS][512];
static int checks, failed;

bool ata_init(void) { return true; }
uint32_t ata_sectors(void) { return TEST_SECTORS; }
bool ata_read(uint32_t lba, uint32_t count, void *buf) {
    if (lba > TEST_SECTORS || count > TEST_SECTORS - lba || (count && !buf)) return false;
    memcpy(buf, disk_image[lba], (size_t)count * 512);
    return true;
}
bool ata_write(uint32_t lba, uint32_t count, const void *buf) {
    if (lba > TEST_SECTORS || count > TEST_SECTORS - lba || (count && !buf)) return false;
    memcpy(disk_image[lba], buf, (size_t)count * 512);
    return true;
}
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
uint32_t heap_free_bytes(void) { return 3u << 20; }
bool keyboard_haschar(void) { return false; }
char keyboard_getchar(void) { return 0; }
void kputc(char c) { (void)c; }
int ksnprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int r = vsnprintf(buf, n, fmt, ap); va_end(ap); return r;
}

#define CHECK(name, expr) do { checks++; if (expr) printf("[PASS] %s\n", name); else { printf("[FAIL] %s\n", name); failed++; } } while (0)

int main(void) {
    CHECK("format memory-backed SaarFS", fs_format());
    CHECK("mount freshly formatted SaarFS", fs_mount());
    CHECK("create nested disk folders", fs_mkdir("Documents") == 0 && fs_mkdir("Documents/Work") == 0);
    CHECK("reject traversal and duplicate folders", fs_mkdir("Documents/..") < 0 && fs_mkdir("Documents") < 0);

    const char blob[] = { 'X', 0, 'L', 'S', 0xFF };
    CHECK("write opaque binary content under .xlsx", fs_write("Documents/Work/report.xlsx", blob, sizeof blob) == 0);
    char readback[16] = { 0 };
    CHECK("read opaque content exactly", fs_read("Documents/Work/report.xlsx", readback, sizeof readback) == (int)sizeof blob && !memcmp(blob, readback, sizeof blob));

    char child[32]; uint32_t size = 0; bool is_dir = false;
    CHECK("list direct child folder", fs_readdir("Documents", 0, child, &size, &is_dir) == 0 && !strcmp(child, "Work") && is_dir);
    CHECK("list direct child file", fs_readdir("Documents/Work", 0, child, &size, &is_dir) == 0 && !strcmp(child, "report.xlsx") && !is_dir && size == sizeof blob);
    CHECK("refuse non-empty directory removal", fs_rmdir("Documents") < 0 && fs_rmdir("Documents/Work") < 0);
    CHECK("refuse renaming a folder into itself", fs_rename("Documents", "Documents/loop") < 0);

    CHECK("mount recognises directory metadata after a remount", fs_mount() && fs_stat("Documents/Work", &size, &is_dir) == 0 && is_dir);
    CHECK("remove child before parent", fs_delete("Documents/Work/report.xlsx") == 0 && fs_rmdir("Documents/Work") == 0 && fs_rmdir("Documents") == 0);

    CHECK("create RAM folders", vfs_mkdir("ram/Notes") == 0 && vfs_mkdir("ram/Notes/Drafts") == 0);
    int fd = vfs_open("ram/Notes/Drafts/hello.docx", VFS_O_RDWR | VFS_O_CREAT);
    CHECK("create and write a nested RAM file", fd >= 3 && vfs_write(fd, "draft", 5) == 5 && vfs_close(fd) == 0);
    vfs_dirent_t de;
    CHECK("RAM directory listing reports the directory bit", vfs_readdir_path("ram/", 0, &de) == 0 && !strcmp(de.name, "Notes") && (de.flags & 1u));
    CHECK("RAM nested listing reports the file size", vfs_readdir_path("ram/Notes/Drafts", 0, &de) == 0 && !strcmp(de.name, "hello.docx") && de.size == 5);
    CHECK("RAM refuses non-empty folder deletion", vfs_rmdir("ram/Notes/Drafts") < 0 && vfs_rmdir("ram/Notes") < 0);

    fd = vfs_open("ram/Notes/Drafts/hello.docx", VFS_O_RDWR | VFS_O_TRUNC);
    CHECK("open existing VFS file with O_TRUNC", fd >= 3 && vfs_write(fd, "new", 3) == 3 && vfs_close(fd) == 0);
    memset(readback, 0, sizeof readback);
    fd = vfs_open("ram/Notes/Drafts/hello.docx", VFS_O_RDONLY);
    CHECK("read back the replacement bytes", fd >= 3 && vfs_read(fd, readback, sizeof readback) == 3 && !memcmp(readback, "new", 3));
    if (fd >= 3) vfs_close(fd);
    CHECK("remove RAM file and empty folders", vfs_remove("ram/Notes/Drafts/hello.docx") == 0 && vfs_rmdir("ram/Notes/Drafts") == 0 && vfs_rmdir("ram/Notes") == 0);

    CHECK("generic .exe extension stores bytes without executing them", fs_write("payload.exe", "MZ\0DATA", 7) == 0 && fs_read("payload.exe", readback, sizeof readback) == 7 && !memcmp(readback, "MZ\0DATA", 7));
    CHECK("delete generic extension file", fs_delete("payload.exe") == 0);
    vfs_reset();

    printf("Host filesystem tests: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
