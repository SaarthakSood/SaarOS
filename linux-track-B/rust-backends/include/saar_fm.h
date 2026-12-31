#ifndef SAAR_FM_H
#define SAAR_FM_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct FmHandle FmHandle;

/* Error codes (functions return -code): 1 not found, 2 exists, 3 not dir, 4 is dir,
   5 not empty, 6 invalid, 7 denied, 8 io, 9 buffer too small */

/* ---- kernel VFS bridge: fill this table, pass to saar_fm_new_c ---- */
typedef struct { int32_t kind; /* 0 file, 1 dir */ uint64_t size; uint64_t modified; } SaarMeta;
typedef struct {
    void *ctx;
    int32_t (*stat)(void *ctx, const char *path, SaarMeta *out);
    /* entry #index of dir; name into buf. return 0 ok, 1 end, <0 -err */
    int32_t (*read_dir_at)(void *ctx, const char *path, uint32_t index, char *name, size_t cap, SaarMeta *out);
    /* read up to len bytes at offset, *got = bytes read (0 = EOF) */
    int32_t (*read)(void *ctx, const char *path, uint64_t offset, uint8_t *buf, size_t len, size_t *got);
    int32_t (*write)(void *ctx, const char *path, const uint8_t *data, size_t len); /* create/overwrite */
    int32_t (*mkdir)(void *ctx, const char *path);
    int32_t (*remove_file)(void *ctx, const char *path);
    int32_t (*remove_dir)(void *ctx, const char *path);
    int32_t (*rename)(void *ctx, const char *from, const char *to);
} SaarVfsOps;

/* lifecycle */
FmHandle *saar_fm_new_mem(void);                       /* RAM filesystem */
FmHandle *saar_fm_new_host(const char *root);          /* hosted builds only (std) */
FmHandle *saar_fm_new_c(const SaarVfsOps *ops);        /* kernel VFS */
void      saar_fm_free(FmHandle *h);
void      saar_fm_free_string(char *s);                /* free any char* returned below */
int32_t   saar_fm_last_error(FmHandle *h);
const char *saar_fm_error_message(int32_t code);       /* static, do not free */

/* navigation */
char   *saar_fm_cwd(FmHandle *h);
int32_t saar_fm_chdir(FmHandle *h, const char *path);
int32_t saar_fm_back(FmHandle *h);
int32_t saar_fm_forward(FmHandle *h);
int32_t saar_fm_up(FmHandle *h);

/* listing: JSON [{"name","kind":"file|dir","size","modified"}]. sort 0 name,1 size,2 modified,3 type.
   filter may be NULL: substring or glob (*, ?). Returns NULL on error. */
char   *saar_fm_list(FmHandle *h, const char *path, int32_t sort, int32_t descending,
                     int32_t show_hidden, const char *filter);
char   *saar_fm_stat(FmHandle *h, const char *path);   /* JSON */
int32_t saar_fm_dir_size(FmHandle *h, const char *path, uint64_t *out);
char   *saar_fm_search(FmHandle *h, const char *root, const char *query, uint32_t max); /* JSON paths */

/* create / modify (char* results = new absolute path, NULL on error) */
char   *saar_fm_mkdir(FmHandle *h, const char *path, int32_t parents);
char   *saar_fm_create_file(FmHandle *h, const char *path);
char   *saar_fm_rename(FmHandle *h, const char *path, const char *new_name);
char   *saar_fm_copy(FmHandle *h, const char *src, const char *dst_dir);
char   *saar_fm_move(FmHandle *h, const char *src, const char *dst_dir);
int32_t saar_fm_delete(FmHandle *h, const char *path);   /* permanent, recursive */

/* trash */
int64_t saar_fm_trash(FmHandle *h, const char *path);    /* id > 0 or -err */
char   *saar_fm_trash_list(FmHandle *h);                 /* JSON [{"id","name","original_dir"}] */
char   *saar_fm_restore(FmHandle *h, uint64_t id);
int32_t saar_fm_purge(FmHandle *h, uint64_t id);
int32_t saar_fm_empty_trash(FmHandle *h);

/* clipboard: paths newline-separated */
int32_t saar_fm_clip_set(FmHandle *h, const char *paths, int32_t cut);
int32_t saar_fm_clip_len(FmHandle *h);
char   *saar_fm_paste(FmHandle *h, const char *dst_dir); /* JSON array of new paths */

/* file contents (*len always gets the size; -9 if cap too small) */
int32_t saar_fm_read(FmHandle *h, const char *path, uint8_t *buf, size_t cap, size_t *len);
int32_t saar_fm_write(FmHandle *h, const char *path, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
#endif
