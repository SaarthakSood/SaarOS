#include "ui.h"
/* Files 2.0 (v8.12): multi-select, recursive folder copy/cut/paste/move/delete, multi-item ZIP create + extract, free-space checks
 * before big operations, precise error messages. The heavy lifting is in the kernel (vfs_copy/vfs_move/zip_*), which checks first and rolls back.
 * Files: SaarOS File Manager. Places = Disk (SaarFS), RAM disk, Trash. Backed by the VFS + kernel Trash service; it never touches
 * hardware itself. Disk and RAM support nested folders; Trash is recoverable (see src/trash.c). Folder copy/move and recursive
 * archives are not implemented yet. Generic file extensions are stored as bytes, not executed or opened without a viewer. */
#define W 760
#define H 420
#define SB_W 156
#define MAXE 96
#define MX (SB_W + 12)
#define MW (W - SB_W - 24)
#define LIST_Y 112
#define ROW_H 28
#define LIST_BOT (H - 30)
#define TILE_W 110
#define TILE_H 88

typedef struct { char full[32], show[32]; unsigned size, when, id, flags; int mark; } ent_t;
static ent_t ent[MAXE];
static int ne, loc, sel = -1, scroll, grid, hidden, sort_key, sort_desc, hover = -1, hover_kind;
static char search[24]; static int searching;
static char current_path[32];
static struct { char full[24][32]; int n, cut; } clip;
static char mk[24][32]; static int nmk, selmode;       /* marked items (by path) */
static char tg[24][32]; static unsigned tgf[24]; static int ntg;   /* targets of the current action */
static fs_info_u finfo;
static int dlg;                                   /* 0 none, 1 new file, 2 rename, 3 delete RAM file, 4 purge, 5 empty trash, 6 properties, 7 message */
static char dlgtext[32], dlg_t[32], dlg_a[72], dlg_b[72];
static ui_item_t menu[12]; static int nmenu, menu_on, menu_sel; static ui_rect_t menu_r;
static char status[72]; static unsigned status_until, last_click_t; static int last_click_i = -2;
static ui_storage_t disk, ramd; static int trash_n; static unsigned trash_bytes;
static int dirty = 1, want_exit;

enum { K_NONE, K_SB, K_SEARCH, K_NEW, K_SEL, K_PASTE, K_SORT, K_VIEW, K_HID, K_RESTORE_ALL, K_EMPTY, K_ITEM, K_UP };

static ui_rect_t R(int x, int y, int w, int h) { ui_rect_t r = { x, y, w, h }; return r; }
static void refresh(void);
static ui_rect_t sb_rect(int i) { return R(8, 36 + i * 36, SB_W - 16, 32); }
static ui_rect_t search_rect(void) { return R(W - 12 - 170, 8, 170, 32); }
static ui_rect_t btn_rect(int k) {
    switch (k) {
    case K_UP: return R(MX, 8, 28, 32);
    case K_NEW: return R(MX, 48, 92, 32);
    case K_PASTE: return R(MX + 100, 48, 74, 32);
    case K_SEL: return R(MX + 182, 48, 76, 32);
    case K_RESTORE_ALL: return R(MX, 48, 112, 32);
    case K_EMPTY: return R(MX + 120, 48, 112, 32);
    case K_SORT: return R(W - 12 - 98 - 8 - 68 - 8 - 76, 48, 98, 32);
    case K_VIEW: return R(W - 12 - 68 - 8 - 76, 48, 68, 32);
    default: return R(W - 12 - 76, 48, 76, 32);                         /* K_HID */
    }
}
static int cols(void) { return MW / TILE_W; }
static int vis_rows(void) { return grid && loc != 2 ? (LIST_BOT - 92) / TILE_H : (LIST_BOT - LIST_Y) / ROW_H; }
static int per_row(void) { return grid && loc != 2 ? cols() : 1; }
static ui_rect_t item_rect(int i) {
    int r = i / per_row() - scroll, c = i % per_row();
    if (grid && loc != 2) return R(MX + c * TILE_W, 92 + r * TILE_H, TILE_W - 6, TILE_H - 6);
    return R(MX, LIST_Y + r * ROW_H, MW - 10, ROW_H - 2);
}
static int item_visible(int i) { int r = i / per_row() - scroll; return r >= 0 && r < vis_rows(); }

/* ---------- helpers ---------- */
static const char *ext_of(const char *n) { const char *d = 0; for (; *n; n++) if (*n == '.') d = n; return d ? d : ""; }
static const char *type_of(const char *n) {
    const char *e = ext_of(n);
    if (!strcmp(e, ".txt") || !strcmp(e, ".md") || !strcmp(e, ".log")) return "Text";
    if (!strcmp(e, ".c") || !strcmp(e, ".h") || !strcmp(e, ".cpp") || !strcmp(e, ".py")) return "Source";
    if (!strcmp(e, ".cfg") || !strcmp(e, ".json") || !strcmp(e, ".csv")) return "Data";
    if (!strcmp(e, ".xls") || !strcmp(e, ".xlsx") || !strcmp(e, ".ods")) return "Spreadsheet";
    if (!strcmp(e, ".xsl") || !strcmp(e, ".xml") || !strcmp(e, ".html") || !strcmp(e, ".css") || !strcmp(e, ".js")) return "Data";
    if (!strcmp(e, ".doc") || !strcmp(e, ".docs") || !strcmp(e, ".docx") || !strcmp(e, ".odt")) return "Document";
    if (!strcmp(e, ".ppt") || !strcmp(e, ".pptx")) return "Presentation";
    if (!strcmp(e, ".pdf")) return "PDF";
    if (!strcmp(e, ".png") || !strcmp(e, ".jpg") || !strcmp(e, ".jpeg")) return "Image";
    if (!strcmp(e, ".zip")) return "Archive";
    if (!strcmp(e, ".exe") || !strcmp(e, ".msi") || !strcmp(e, ".elf") || !strcmp(e, ".dll") || !strcmp(e, ".sys") || !strcmp(e, ".bin")) return "Executable";
    if (!strcmp(e, ".sapp")) return "Package";
    return "File";
}
static int is_text(const char *n) { const char *t = type_of(n); return !strcmp(t, "Text") || !strcmp(t, "Source") || !strcmp(t, "Data"); }
static unsigned type_col(const char *n) { const char *t = type_of(n); return !strcmp(t, "Text") ? UI_ACC : !strcmp(t, "Source") ? T_SUCCESS : !strcmp(t, "Data") || !strcmp(t, "Spreadsheet") ? T_INFO : !strcmp(t, "Package") || !strcmp(t, "Executable") ? T_WARNING : !strcmp(t, "Archive") ? UI_COMP : T_MUTED; }
static int ci_contains(const char *h, const char *n) {
    if (!*n) return 1;
    for (; *h; h++) { int i = 0; while (n[i] && h[i] && (h[i] | 32) == (n[i] | 32)) i++; if (!n[i]) return 1; }
    return 0;
}
static int is_marked(const char *f) { for (int i = 0; i < nmk; i++) if (!strcmp(mk[i], f)) return 1; return 0; }
static void toggle_mark(const char *f) {
    for (int i = 0; i < nmk; i++) if (!strcmp(mk[i], f)) { for (int j = i; j + 1 < nmk; j++) memcpy(mk[j], mk[j + 1], 32); nmk--; return; }
    if (nmk < 24) { memcpy(mk[nmk], f, 32); nmk++; }
}
static void collect(void) {                                              /* marked items, or else the single selected one */
    ntg = 0;
    for (int i = 0; i < ne && ntg < 24; i++) if (ent[i].mark) { memcpy(tg[ntg], ent[i].full, 32); tgf[ntg] = ent[i].flags; ntg++; }
    if (!ntg && sel >= 0 && sel < ne) { memcpy(tg[0], ent[sel].full, 32); tgf[0] = ent[sel].flags; ntg = 1; }
}
static void say(const char *m) { snprintf(status, sizeof status, "%s", m); status_until = ticks() + 400; dirty = 1; }
static void message(const char *title, const char *a, const char *b) { snprintf(dlg_t, sizeof dlg_t, "%s", title); snprintf(dlg_a, sizeof dlg_a, "%s", a); snprintf(dlg_b, sizeof dlg_b, "%s", b ? b : ""); dlg = 7; dirty = 1; }
static void fail_dlg(const char *title) {                                 /* the kernel knows exactly why it failed */
    int c = fs_lasterr(); char t[64]; fs_errtxt(c, t);
    const char *hint = c == FSE_NOSPC ? "Delete something or empty the Trash, then try again." : c == FSE_TABLE_FULL ? "The disk keeps at most 64 files and folders." :
                       c == FSE_NAMELEN ? "Shorten the names; paths are limited to 31 characters." : c == FSE_BADARCHIVE ? "Nothing was extracted." : c == FSE_RO ? "Run fsck in the shell." : 0;
    message(title, t, hint);
}
static int exists_full(const char *full) { fs_dirent_t d; return fs_dir(3, full, 0, &d) == 0; }
static int make_full(char *out, const char *name) {
    size_t a = strlen(current_path), b = strlen(name);
    int slash = a && current_path[a - 1] != '/';
    if (a + (size_t)slash + b > 31) return -1;
    memcpy(out, current_path, a);
    if (slash) out[a++] = '/';
    memcpy(out + a, name, b + 1);
    return 0;
}
static void go_up(void) {
    if (loc == 2 || !current_path[0]) return;
    size_t n = strlen(current_path), cut = n;
    while (cut && current_path[cut - 1] != '/') cut--;
    if (loc == 1 && cut == 4) current_path[4] = 0;
    else if (cut) current_path[cut - 1] = 0;
    else current_path[0] = 0;
    sel = -1; scroll = 0; search[0] = 0; searching = 0; refresh();
}

/* recursive search through the Rust file-manager engine (SVC 15); results in sub-folders are appended after the direct matches */
static void deep_search(void) {
    static struct { char root[64]; char query[32]; char out[1536]; } q;
    snprintf(q.root, sizeof q.root, "%s", current_path); snprintf(q.query, sizeof q.query, "%s", search);
    if (sys_svc(15, 0, &q) <= 0) return;
    for (char *p = q.out; *p && ne < MAXE; ) {
        char *e = p; while (*e && *e != '\n') e++;
        char full[32]; int n = (int)(e - p); if (*p == '/') { p++; n--; }
        if (n > 0 && n < 32) { memcpy(full, p, (size_t)n); full[n] = 0;
            char *sl = 0; for (char *c = full; *c; c++) if (*c == '/') sl = c; int dup = 0;
            for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) dup = 1;
            if (sl && !dup) {                                           /* top-level hits were already listed above */
                char par[32]; int pn = (int)(sl - full); memcpy(par, full, (size_t)pn); par[pn] = 0;
                fs_dirent_t d;
                for (int i = 0; fs_dir(2, par, i, &d) >= 0; i++) if (!strcmp(d.name, sl + 1)) {
                    memcpy(ent[ne].full, full, (size_t)n + 1); snprintf(ent[ne].show, 32, "%s", full);
                    ent[ne].size = d.size; ent[ne].flags = d.flags; ent[ne].when = 0; ent[ne].id = 0; ent[ne].mark = is_marked(full); ne++; break; }
            }
        }
        p = *e ? e + 1 : e;
    }
}

static void refresh(void) {
    sys_svc(11, 0, &disk); sys_svc(11, 1, &ramd); fs_infoq(&finfo);
    trash_n = sys_trash(0, 0, 0); long tb = sys_trash(7, 0, 0); trash_bytes = tb > 0 ? (unsigned)tb : 0;
    ne = 0;
    if (loc == 2) {
        for (int i = 0; i < trash_n && ne < MAXE; i++) {
            ui_trash_t t;
            if (sys_trash(1, i, &t) < 0 || !ci_contains(t.name, search)) continue;
            snprintf(ent[ne].full, 32, "%s", t.name); snprintf(ent[ne].show, 32, "%s", t.name);
            ent[ne].size = t.size; ent[ne].when = t.when; ent[ne].id = (unsigned)i; ent[ne].flags = 0; ent[ne].mark = 0; ne++;
        }
    } else {
        fs_dirent_t d;
        for (int i = 0; ne < MAXE; i++) {
            if (fs_dir(2, current_path, i, &d) < 0) break;
            if (!strncmp(d.name, ".trash.", 7)) continue;
            if (d.name[0] == '.' && !hidden) continue;
            if (!ci_contains(d.name, search)) continue;
            if (make_full(ent[ne].full, d.name) < 0) continue;
            snprintf(ent[ne].show, 32, "%s", d.name);
            ent[ne].size = d.size; ent[ne].flags = d.flags; ent[ne].when = 0; ent[ne].id = 0; ent[ne].mark = is_marked(ent[ne].full); ne++;
        }
        if (search[0] && loc == 0) deep_search();                        /* Rust saar_fm: matches inside sub-folders too (substring or * ? glob) */
    }
    for (int i = 1; i < ne; i++) {                                         /* insertion sort */
        ent_t t = ent[i]; int j = i - 1;
        for (; j >= 0; j--) {
            int c = sort_key == 1 ? (ent[j].size > t.size) - (ent[j].size < t.size) : strcmp(ent[j].show, t.show);
            if (sort_desc) c = -c;
            if (c <= 0) break;
            ent[j + 1] = ent[j];
        }
        ent[j + 1] = t;
    }
    if (sel >= ne) sel = ne - 1;
    int pr = per_row(), total_rows = (ne + pr - 1) / pr, vr = vis_rows();
    if (scroll > total_rows - vr) scroll = total_rows - vr;
    if (scroll < 0) scroll = 0;
    dirty = 1;
}
static void select(int i) {
    sel = i;
    if (i < 0) return;
    int r = i / per_row();
    if (r < scroll) scroll = r; else if (r >= scroll + vis_rows()) scroll = r - vis_rows() + 1;
}
static void go_loc(int l) {
    loc = l; sel = -1; scroll = 0; search[0] = 0; searching = 0; menu_on = 0; nmk = 0;
    if (l == 1) snprintf(current_path, sizeof current_path, "ram/"); else current_path[0] = 0;
    refresh();
}
static void post(const char *t, const char *b) { sys_notify_post(t, b); }

/* ---------- file operations ---------- */
static int dest_name(char *full, const char *stem, const char *suffix) {   /* stem[_N]suffix, first free name in this folder */
    char nm[40];
    for (int n = 0; n < 60; n++) {
        char num[8]; if (n) snprintf(num, sizeof num, "_%d", n + 1); else num[0] = 0;
        int room = 31 - (int)strlen(suffix) - (int)strlen(num) - (current_path[0] ? (int)strlen(current_path) + (current_path[strlen(current_path) - 1] != '/') : 0);
        if (room < 1) return -1;
        int sl = (int)strlen(stem); if (sl > room) sl = room;
        memcpy(nm, stem, (size_t)sl); nm[sl] = 0; strcpy(nm + sl, num); strcpy(nm + sl + strlen(num), suffix);
        if (make_full(full, nm) < 0) return -1;
        if (!exists_full(full)) return 0;
    }
    return -1;
}
static void strip_ext(char *n) { char *d = 0; for (char *q = n; *q; q++) if (*q == '.') d = q; if (d && d != n) *d = 0; }
static void do_zip(void) {
    collect();
    if (!ntg || loc == 2) return;
    if (loc == 0 && (!disk.mounted || finfo.readonly)) { message("Disk not writable", "The archive cannot be saved on this disk.", 0); return; }
    char stem[32], full[32];
    if (ntg == 1) { const char *b = tg[0]; for (const char *c = tg[0]; *c; c++) if (*c == '/') b = c + 1; snprintf(stem, sizeof stem, "%s", b); if (!(tgf[0] & 1u)) strip_ext(stem); }
    else snprintf(stem, sizeof stem, "archive");
    if (dest_name(full, stem, ".zip") < 0) { message("ZIP failed", "No free archive name here, or the path is too long.", 0); return; }
    int n = fs_zip((const char (*)[32])tg, ntg, full);
    if (n < 0) { fail_dlg("ZIP failed"); refresh(); return; }
    refresh();
    for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) select(i);
    char b[64]; snprintf(b, sizeof b, "ZIP created: %d entr%s (Store, no compression)", n, n == 1 ? "y" : "ies"); say(b);
}
static int is_zip_name(const char *n) { return !strcmp(ext_of(n), ".zip"); }
static void do_unzip(void) {
    if (sel < 0 || loc == 2 || (ent[sel].flags & 1u) || !is_zip_name(ent[sel].show)) return;
    if (loc == 0 && (!disk.mounted || finfo.readonly)) { message("Disk not writable", "Nothing can be extracted to this disk.", 0); return; }
    char stem[32], full[32]; snprintf(stem, sizeof stem, "%s", ent[sel].show); strip_ext(stem);
    if (dest_name(full, stem, "") < 0) { message("Extract failed", "No free folder name here, or the path is too long.", 0); return; }
    unsigned out[2] = { 0, 0 };
    if (fs_unzip(ent[sel].full, full, out) < 0) { fail_dlg("Extract failed"); refresh(); return; }
    refresh();
    for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) select(i);
    char b[64]; snprintf(b, sizeof b, "Extracted %u file%s, %u folder%s", out[0], out[0] == 1 ? "" : "s", out[1], out[1] == 1 ? "" : "s"); say(b);
}
static int valid_name(const char *n) {
    int l = (int)strlen(n), p = (int)strlen(current_path);
    if (l < 1 || (l == 1 && n[0] == '.') || (l == 2 && n[0] == '.' && n[1] == '.') || p + (p && current_path[p - 1] != '/') + l > 31) return 0;
    for (int i = 0; i < l; i++) if (n[i] < 33 || n[i] > 126 || n[i] == '/') return 0;
    return 1;
}

static void do_new(void) {
    char full[40];
    if (!valid_name(dlgtext)) { message("Invalid name", "Use 1-31 characters, no spaces or /.", 0); return; }
    if (make_full(full, dlgtext) < 0) { message("Name too long", "This folder leaves too few characters for that name.", 0); return; }
    if (exists_full(full)) { message("Name already used", "A file with that name exists here.", 0); return; }
    if (loc == 0 && disk.mounted == 0) { message("No disk", "Format the disk first to save files.", 0); return; }
    int fd = lc_open(full, 2 | 0x40);
    if (fd < 0 || lc_close(fd) != 0) { message("Could not create file", "The disk may be full.", 0); return; }
    dlg = 0; refresh();
    for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) select(i);
    say("File created");
}
static void do_new_folder(void) {
    char full[32];
    if (!valid_name(dlgtext)) { message("Invalid folder name", "Use a short name without slashes or spaces.", 0); return; }
    if (make_full(full, dlgtext) < 0) { message("Name too long", "This folder leaves too few characters for that name.", 0); return; }
    if (exists_full(full)) { message("Name already used", "A file or folder with that name exists here.", 0); return; }
    if (loc == 0 && !disk.mounted) { message("No disk", "Format the disk first to save folders.", 0); return; }
    if (fs_dir(0, full, 0, 0) < 0) { message("Could not create folder", "The folder table may be full or the path is invalid.", 0); return; }
    dlg = 0; refresh();
    for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) select(i);
    say("Folder created");
}
static void do_rename(void) {
    char full[40];
    if (sel < 0) return;
    if (!valid_name(dlgtext)) { message("Invalid name", "Use 1-31 characters, no spaces or /.", 0); return; }
    if (make_full(full, dlgtext) < 0) { message("Name too long", "This folder leaves too few characters for that name.", 0); return; }
    int rc = strcmp(full, ent[sel].full) ? fs_move2(ent[sel].full, full) : 0;
    if (rc < 0) { fail_dlg("Rename failed"); return; }
    dlg = 0; refresh();
    for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, full)) select(i);
    say("Renamed");
}
static void do_trash(void) {
    collect();
    if (!ntg || loc == 2) return;
    int dirs = 0; for (int i = 0; i < ntg; i++) if (tgf[i] & 1u) dirs++;
    if (loc == 0 && !dirs) {                                              /* disk files go to the Trash (recoverable) */
        int ok = 0, rc = 0;
        for (int i = 0; i < ntg; i++) { rc = sys_trash(2, (long)tg[i], 0); if (rc < 0) break; ok++; }
        if (rc == -2) message("Trash is full", "Empty the Trash or restore items first.", 0);
        else if (rc < 0) message("Could not move to Trash", "The remaining items were not changed.", 0);
        if (ok) { char b[64]; snprintf(b, sizeof b, "%d item%s can be restored from Trash.", ok, ok == 1 ? "" : "s"); post("Moved to Trash", b); say("Moved to Trash"); }
        nmk = 0; refresh(); return;
    }
    snprintf(dlg_t, sizeof dlg_t, "Delete permanently?");
    if (ntg == 1 && (tgf[0] & 1u)) {
        fs_tree_t t; unsigned n = 0; if (fs_tstat(tg[0], &t) == 0) n = t.files + t.dirs - 1;
        snprintf(dlg_a, sizeof dlg_a, "Folder \"%s\" and %u item%s inside.", ent[sel >= 0 ? sel : 0].show, n, n == 1 ? "" : "s");
    } else if (ntg == 1) snprintf(dlg_a, sizeof dlg_a, "\"%s\" cannot be recovered.", ent[sel >= 0 ? sel : 0].show);
    else snprintf(dlg_a, sizeof dlg_a, "%d items, including everything inside folders.", ntg);
    snprintf(dlg_b, sizeof dlg_b, "%s", loc == 1 ? "The RAM disk has no Trash." : "Folders cannot go to the Trash.");
    dlg = 3;
}
static void do_copy(int cut) {
    collect();
    if (!ntg || loc == 2) return;
    for (int i = 0; i < ntg; i++) memcpy(clip.full[i], tg[i], 32);
    clip.n = ntg; clip.cut = cut;
    char b[64]; snprintf(b, sizeof b, "%s %d item%s: choose a place and Paste", cut ? "Cut" : "Copied", ntg, ntg == 1 ? "" : "s"); say(b);
}
static void do_paste(void) {
    if (!clip.n || loc == 2) return;
    if (loc == 0 && (!disk.mounted || finfo.readonly)) { message("Disk not writable", "Format the disk first, or run fsck if it is read-only.", 0); return; }
    unsigned need = 0, items = 0; int src_ram = !strncmp(clip.full[0], "ram/", 4);
    for (int i = 0; i < clip.n; i++) {
        fs_tree_t t;
        if (fs_tstat(clip.full[i], &t) < 0) { message("Source not found", "A copied item no longer exists.", 0); clip.n = 0; refresh(); return; }
        need += t.sectors; items += t.files + t.dirs;
    }
    if (loc == 0 && (!clip.cut || src_ram)) {                             /* a move inside the disk is a rename: it needs no space */
        fs_infoq(&finfo);
        if (items > finfo.max_entries - finfo.used_entries) { char b[72]; snprintf(b, sizeof b, "Needs %u slots, only %u free (64 max).", items, finfo.max_entries - finfo.used_entries); message("Too many items for the disk", b, 0); return; }
        if (need > finfo.free_sectors) { char a[24], c[24], b[72]; ui_size(a, (unsigned long)need * 512); ui_size(c, (unsigned long)finfo.free_sectors * 512); snprintf(b, sizeof b, "Needs %s, only %s free.", a, c); message("Not enough space", b, 0); return; }
    }
    int ok = 0, bad = 0, same = 0;
    for (int i = 0; i < clip.n; i++) {
        const char *base = clip.full[i];
        for (const char *p = clip.full[i]; *p; p++) if (*p == '/') base = p + 1;
        char full[48]; int n = 0;
        if (make_full(full, base) < 0) { bad++; continue; }
        if (clip.cut && !strcmp(full, clip.full[i])) { same++; continue; }
        while (exists_full(full)) {                                       /* never overwrite: name_copy, name_copy2 ... */
            char b2[40]; n++;
            char suf[12]; if (n == 1) snprintf(suf, sizeof suf, "_copy"); else snprintf(suf, sizeof suf, "_copy%d", n);
            int room = (loc == 1 ? 27 : 31) - (int)strlen(suf); if (room < 1) room = 1;
            int bl = (int)strlen(base); if (bl > room) bl = room;
            memcpy(b2, base, (size_t)bl); b2[bl] = 0; strcpy(b2 + bl, suf);
            if (make_full(full, b2) < 0 || n > 50) break;
        }
        int rc = clip.cut ? fs_move2(clip.full[i], full) : fs_copy2(clip.full[i], full, 0);
        if (rc < 0) bad++; else ok++;
    }
    if (clip.cut && !bad) clip.n = 0;
    refresh();
    if (bad) {
        char b[64]; snprintf(b, sizeof b, "%d of %d item%s %s; the rest failed.", ok, clip.n ? clip.n : ok + bad, (ok + bad) == 1 ? "" : "s", clip.cut ? "moved" : "copied");
        char c[64]; fs_errtxt(fs_lasterr(), c);
        message(bad == ok + bad ? "Paste failed" : "Paste partly done", c, ok ? b : 0);
    } else if (same && !ok) say("Already in this folder");
    else { char b[48]; snprintf(b, sizeof b, "%s %d item%s", clip.cut ? "Moved" : "Pasted", ok, ok == 1 ? "" : "s"); say(b); }
}
static void do_open(void) {
    if (sel < 0 || loc == 2) return;
    if (ent[sel].flags & 1u) {
        if (strlen(ent[sel].full) >= sizeof current_path) { message("Path too long", "This folder cannot be opened because its path is too long.", 0); return; }
        snprintf(current_path, sizeof current_path, "%s", ent[sel].full);
        sel = -1; scroll = 0; search[0] = 0; searching = 0; refresh(); return;
    }
    if (is_text(ent[sel].show)) { sys_launch("notepad", ent[sel].full); want_exit = 1; return; }
    message("No app for this file", "This file is stored, but no viewer/runtime is installed for it yet.", "Use Properties to inspect its extension and size.");
}
static void do_props(void) {
    if (sel < 0) return;
    char sz[24], a[72];
    ui_size(sz, ent[sel].size);
    snprintf(dlg_t, sizeof dlg_t, "%s", ent[sel].show);
    if (ent[sel].flags & 1u) {
        fs_tree_t t; if (fs_tstat(ent[sel].full, &t) == 0) { ui_size(sz, t.bytes); snprintf(a, sizeof a, "Folder: %u file%s, %u folder%s, %s", t.files, t.files == 1 ? "" : "s", t.dirs - 1, t.dirs == 2 ? "" : "s", sz); }
        else snprintf(a, sizeof a, "Folder");
    } else snprintf(a, sizeof a, "%s file, %s", type_of(ent[sel].show), sz);
    snprintf(dlg_a, sizeof dlg_a, "%s", a);
    if (loc == 2) { char w[24]; ui_when(w, ent[sel].when); snprintf(dlg_b, sizeof dlg_b, "In Trash. Deleted %s.", w); }
    else snprintf(dlg_b, sizeof dlg_b, "%s. Modified time is not recorded.", loc == 1 ? "RAM disk" : "Disk (SaarFS)");
    dlg = 6;
}
static void do_restore(int all) {
    if (all) {
        int n = sys_trash(4, 0, 0), left = sys_trash(0, 0, 0);
        char b[64]; snprintf(b, sizeof b, "%d restored%s.", n, left ? ", others share a name with an existing file" : "");
        if (n > 0) post("Trash restored", b);
        say(left ? "Some files could not be restored (name in use)" : "All files restored");
    } else if (sel >= 0) {
        char nm[32]; snprintf(nm, 32, "%s", ent[sel].full);
        int rc = sys_trash(3, (long)ent[sel].id, 0);
        if (rc == -2) { message("Can't restore", "A file with that name already exists.", "Rename or move it, then try again."); return; }
        if (rc < 0) { message("Restore failed", "The file stays in Trash.", 0); return; }
        char b[64]; snprintf(b, sizeof b, "\"%s\" is back on the Disk.", nm); post("File restored", b); say("Restored");
    }
    refresh();
}
static void do_confirm(void) {                                            /* the OK button of a destructive dialog */
    if (dlg == 3 && ntg > 0) {
        int bad = 0; for (int i = 0; i < ntg; i++) if (fs_rmtree(tg[i]) < 0) bad++;
        nmk = 0; dlg = 0; refresh();
        if (bad) fail_dlg("Delete failed"); else say("Deleted");
        return;
    }
    else if (dlg == 4 && sel >= 0) { sys_trash(5, (long)ent[sel].id, 0); say("Deleted permanently"); }
    else if (dlg == 5) { int n = sys_trash(6, 0, 0); char b[48]; snprintf(b, sizeof b, "%d item%s deleted permanently.", n, n == 1 ? "" : "s"); post("Trash emptied", b); say("Trash emptied"); }
    dlg = 0; refresh();
}

/* ---------- menus ---------- */
static void build_menu(int item) {
    nmenu = 0;
    #define ADD(l, i, e) do { menu[nmenu].label = l; menu[nmenu].id = i; menu[nmenu].enabled = e; nmenu++; } while (0)
    if (loc == 2) {
        if (item >= 0) { ADD("Restore", 20, 1); ADD("Delete permanently", 21, 1); ADD("Properties", 22, 1); }
        else { ADD("Restore all", 23, trash_n > 0); ADD("Empty Trash", 24, trash_n > 0); }
    } else if (item >= 0) {
        int dir = (ent[item].flags & 1u) != 0;
        ADD("Open", 1, dir || is_text(ent[item].show));
        ADD("Rename", 2, 1); ADD("Copy", 3, 1); ADD("Cut", 4, 1);
        ADD(loc == 1 || dir ? "Delete permanently" : "Move to Trash", 5, 1);
        ADD(nmk > 1 ? "Compress marked to ZIP" : "Compress to ZIP", 7, 1);
        if (!dir && is_zip_name(ent[item].show)) ADD("Extract here", 8, 1);
        ADD(is_marked(ent[item].full) ? "Unmark" : "Mark", 9, 1);
        ADD("Properties", 6, 1);
    } else { ADD("New file", 10, 1); ADD("New folder", 14, 1); ADD("Paste", 11, clip.n > 0); ADD("Mark all", 15, ne > 0); ADD(hidden ? "Hide hidden files" : "Show hidden files", 12, 1); ADD("Refresh", 13, 1); }
    #undef ADD
}
static void run_menu(int id) {
    switch (id) {
    case 1: do_open(); break;
    case 2: if (sel >= 0) { snprintf(dlgtext, sizeof dlgtext, "%s", ent[sel].show); dlg = 2; } break;
    case 3: do_copy(0); break;
    case 4: do_copy(1); break;
    case 5: do_trash(); break;
    case 6: case 22: do_props(); break;
    case 7: do_zip(); break;
    case 8: do_unzip(); break;
    case 9: if (sel >= 0) { toggle_mark(ent[sel].full); refresh(); } break;
    case 15: nmk = 0; for (int i = 0; i < ne && nmk < 24; i++) { memcpy(mk[nmk], ent[i].full, 32); nmk++; } refresh(); break;
    case 10: dlgtext[0] = 0; dlg = 1; break;
    case 14: dlgtext[0] = 0; dlg = 8; break;
    case 11: do_paste(); break;
    case 12: hidden = !hidden; refresh(); break;
    case 13: refresh(); break;
    case 20: do_restore(0); break;
    case 21: if (sel >= 0) { snprintf(dlg_t, sizeof dlg_t, "Delete permanently?"); snprintf(dlg_a, sizeof dlg_a, "\"%s\" will be erased for good.", ent[sel].show); dlg_b[0] = 0; dlg = 4; } break;
    case 23: do_restore(1); break;
    case 24: if (trash_n) { snprintf(dlg_t, sizeof dlg_t, "Empty Trash?"); snprintf(dlg_a, sizeof dlg_a, "%d item%s will be erased for good.", trash_n, trash_n == 1 ? "" : "s"); dlg_b[0] = 0; dlg = 5; } break;
    }
    dirty = 1;
}

/* ---------- drawing ---------- */
static void draw_icon(int x, int y, int s, const char *name, int trashed, int is_dir) {
    unsigned c = trashed ? T_FAINT : is_dir ? UI_ACC2 : type_col(name);
    if (is_dir) {
        fill_round(x + 1, y + s / 5, s - 2, s * 3 / 4, s / 7, ui_mix(T_SURFACE2, c, 100));
        fill_round(x + 2, y + s / 8, s / 2, s / 4, s / 8, c);
        fill_round(x + 1, y + s / 3, s - 2, s / 2, s / 8, c);
        return;
    }
    fill_round(x, y, s, s + s / 4, s / 6, ui_mix(T_SURFACE2, c, 90));
    fill_round(x + s / 5, y + s / 4, s - 2 * (s / 5), 3, 1, c);
    fill_round(x + s / 5, y + s / 4 + 8, s - 2 * (s / 5), 3, 1, ui_mix(c, T_SURFACE2, 120));
    fill_round(x + s / 5, y + s / 4 + 16, (s - 2 * (s / 5)) * 2 / 3, 3, 1, ui_mix(c, T_SURFACE2, 120));
}
static void draw_sidebar(void) {
    fill_rect(0, 0, SB_W, H, T_SURFACE);
    fill_rect(SB_W, 0, 1, H, T_BORDER);
    draw_text(16, 12, "PLACES", T_FAINT, FACE_BODY);
    static const char *const nm[3] = { "Disk", "RAM disk", "Trash" };
    for (int i = 0; i < 3; i++) ui_sidebar_item(sb_rect(i), nm[i], loc == i, hover_kind == K_SB && hover == i, i == 2 ? trash_n : 0);
    draw_text(16, 156, "STORAGE", T_FAINT, FACE_BODY);
    ui_card(R(8, 178, SB_W - 16, 84));
    draw_text(20, 186, "Disk", T_TEXT, FACE_BOLD);
    char b[48], a[24], c[24];
    if (!disk.present) draw_text(20, 212, "No disk found", T_WARNING, FACE_BODY);
    else if (!disk.mounted) draw_text(20, 212, "Not formatted", T_WARNING, FACE_BODY);
    else {
        ui_gauge(20, 214, SB_W - 40, disk.total_kib ? (int)((unsigned long)disk.used_kib * 100 / disk.total_kib) : 0, UI_ACC);
        ui_kib(a, disk.used_kib); ui_kib(c, disk.total_kib); snprintf(b, sizeof b, "%s of %s", a, c);
        draw_text(20, 228, b, T_MUTED, FACE_BODY);
        if (finfo.readonly) draw_text(20, 244, "READ-ONLY: run fsck", T_WARNING, FACE_BODY);
        else { snprintf(b, sizeof b, "%u of %u items", finfo.used_entries, finfo.max_entries); draw_text(20, 244, b, finfo.used_entries * 10 > finfo.max_entries * 9 ? T_WARNING : T_FAINT, FACE_BODY); }
    }
    ui_size(a, trash_bytes); snprintf(b, sizeof b, "Trash: %s", a);
    draw_text(16, H - 54, b, T_FAINT, FACE_BODY);
}
static void draw_toolbar(void) {
    char t[64];
    if (loc == 2) snprintf(t, sizeof t, "This PC  >  Trash");
    else if (!current_path[0] || !strcmp(current_path, "ram/")) snprintf(t, sizeof t, "This PC  >  %s", loc == 0 ? "Disk" : "RAM disk");
    else snprintf(t, sizeof t, "%s  >  %s", loc == 0 ? "Disk" : "RAM", current_path + (loc == 1 ? 4 : 0));
    if (loc != 2 && current_path[0] && !(loc == 1 && !strcmp(current_path, "ram/"))) {
        ui_button(btn_rect(K_UP), "<", UI_BTN, hover_kind == K_UP, 1);
    }
    draw_text(MX + 36, 14, t, T_TEXT, FACE_BOLD);
    ui_rect_t s = search_rect();
    fill_round(s.x, s.y, s.w, s.h, T_R_CTRL, T_PAPER);
    if (searching) fill_round(s.x - 1, s.y - 1, s.w + 2, 1, 1, UI_ACC);
    if (search[0] || searching) { draw_text(s.x + 12, s.y + 7, search, T_TEXT, FACE_BODY); if (searching && (ticks() / 50) & 1) fill_rect(s.x + 13 + text_width(search, FACE_BODY), s.y + 7, 2, 18, UI_ACC2); }
    else draw_text(s.x + 12, s.y + 7, "Search  ( / )", T_FAINT, FACE_BODY);
    if (loc == 2) {
        ui_button(btn_rect(K_RESTORE_ALL), "Restore all", UI_BTN, hover_kind == K_RESTORE_ALL, trash_n > 0);
        ui_button(btn_rect(K_EMPTY), "Empty Trash", UI_BTN_DANGER, hover_kind == K_EMPTY, trash_n > 0);
    } else {
        ui_button(btn_rect(K_NEW), "New", UI_BTN_PRIMARY, hover_kind == K_NEW, loc == 1 || (disk.mounted && !finfo.readonly));
        ui_button(btn_rect(K_PASTE), "Paste", UI_BTN, hover_kind == K_PASTE, clip.n > 0);
        ui_button(btn_rect(K_SEL), selmode ? "Marking" : "Select", selmode ? UI_BTN_PRIMARY : UI_BTN, hover_kind == K_SEL, 1);
        ui_button(btn_rect(K_VIEW), grid ? "List" : "Grid", UI_BTN, hover_kind == K_VIEW, 1);
        ui_button(btn_rect(K_HID), hidden ? "Hidden: on" : "Hidden", UI_BTN, hover_kind == K_HID, 1);
    }
    snprintf(t, sizeof t, "Sort: %s %s", sort_key ? "Size" : "Name", sort_desc ? "v" : "^");
    if (loc == 2) { ui_rect_t r = btn_rect(K_SORT); r.x = W - 12 - r.w; ui_button(r, t, UI_BTN, hover_kind == K_SORT, 1); }
    else ui_button(btn_rect(K_SORT), t, UI_BTN, hover_kind == K_SORT, 1);
}
static void draw_main(void) {
    ui_rect_t area = R(MX, 92, MW, LIST_BOT - 92);
    if (loc != 2 && !(loc == 1) && !disk.present) { ui_state(area, "No disk found", "Start the machine with a disk to keep files.", T_WARNING); return; }
    if (loc == 0 && disk.present && !disk.mounted) { ui_state(area, "Disk is not formatted", "Run 'format yes' in the shell to create SaarFS.", T_WARNING); return; }
    if (ne == 0) {
        if (search[0]) ui_state(area, "No matches", "Nothing here matches your search.", T_MUTED);
        else if (loc == 2) ui_state(area, "Trash is empty", "Deleted files appear here and can be restored.", T_MUTED);
        else ui_state(area, "No files here", "Use New or right-click to create a file or folder.", T_MUTED);
        return;
    }
    char t[64], z[24];
    if (loc == 2) { draw_text(MX + 34, 92, "Name", T_FAINT, FACE_BODY); draw_text(MX + 190, 92, "From", T_FAINT, FACE_BODY); draw_text(MX + 250, 92, "Deleted", T_FAINT, FACE_BODY); draw_text(MX + 350, 92, "Type", T_FAINT, FACE_BODY); draw_text(MX + MW - 64, 92, "Size", T_FAINT, FACE_BODY); }
    else if (!grid) { draw_text(MX + 34, 92, "Name", T_FAINT, FACE_BODY); draw_text(MX + 280, 92, "Type", T_FAINT, FACE_BODY); draw_text(MX + MW - 64, 92, "Size", T_FAINT, FACE_BODY); }
    for (int i = 0; i < ne; i++) {
        if (!item_visible(i)) continue;
        ui_rect_t r = item_rect(i);
        int hv = hover_kind == K_ITEM && hover == i;
        if (grid && loc != 2) {
            if (i == sel) fill_round(r.x, r.y, r.w, r.h, 12, ui_mix(T_SURFACE, UI_ACC, 80)); else if (hv) fill_round(r.x, r.y, r.w, r.h, 12, T_SURFACE2);
            if (ent[i].mark) fill_round(r.x + 4, r.y + 4, 10, 10, 3, UI_ACC);
            draw_icon(r.x + (r.w - 36) / 2, r.y + 8, 36, ent[i].show, 0, (ent[i].flags & 1u) != 0);
            ui_ellipsize(t, sizeof t, ent[i].show, r.w - 10, FACE_BODY);
            draw_text(r.x + (r.w - text_width(t, FACE_BODY)) / 2, r.y + 58, t, i == sel ? T_TEXT : T_MUTED, FACE_BODY);
        } else {
            if (i == sel) fill_round(r.x, r.y, r.w, r.h, 9, ui_mix(T_SURFACE, UI_ACC, 80)); else if (hv) fill_round(r.x, r.y, r.w, r.h, 9, T_SURFACE2);
            if (ent[i].mark) { fill_round(r.x, r.y, r.w, r.h, 9, ui_mix(T_SURFACE, UI_ACC, 50)); fill_round(r.x + 2, r.y + 6, 4, r.h - 12, 2, UI_ACC); }
            draw_icon(r.x + 8, r.y + 4, 14, ent[i].show, loc == 2, (ent[i].flags & 1u) != 0);
            ui_ellipsize(t, sizeof t, ent[i].show, loc == 2 ? 150 : 230, FACE_BODY);
            draw_text(r.x + 34, r.y + 4, t, i == sel ? T_TEXT : T_MUTED, i == sel ? FACE_BOLD : FACE_BODY);
            ui_size(z, ent[i].size);
            if (loc == 2) { draw_text(r.x + 190, r.y + 4, "Disk", T_FAINT, FACE_BODY); char w[24]; ui_when(w, ent[i].when); draw_text(r.x + 250, r.y + 4, w, T_FAINT, FACE_BODY); draw_text(r.x + 350, r.y + 4, type_of(ent[i].show), T_FAINT, FACE_BODY); }
            else draw_text(r.x + 280, r.y + 4, (ent[i].flags & 1u) ? "Folder" : type_of(ent[i].show), T_FAINT, FACE_BODY);
            if (!(ent[i].flags & 1u)) draw_text(r.x + r.w - 6 - text_width(z, FACE_BODY), r.y + 4, z, T_FAINT, FACE_BODY);
        }
    }
    int pr = per_row(), rows = (ne + pr - 1) / pr;
    ui_scrollbar(W - 14, loc == 2 || !grid ? LIST_Y : 92, (LIST_BOT - (loc == 2 || !grid ? LIST_Y : 92)), rows, vis_rows(), scroll);
}
static void draw(void) {
    fill_rect(0, 0, W, H, T_SURFACE);
    draw_sidebar(); draw_toolbar(); draw_main();
    char l[72], r[48];
    if (ticks() < status_until) { snprintf(l, sizeof l, "%s", status); }
    else if (nmk > 0) { unsigned long tot = 0; for (int i = 0; i < ne; i++) if (ent[i].mark && !(ent[i].flags & 1u)) tot += ent[i].size; char z[24]; ui_size(z, tot); snprintf(l, sizeof l, "%d marked  -  %s in files", nmk, z); }
    else if (sel >= 0 && sel < ne) { char z[24]; ui_size(z, ent[sel].size); snprintf(l, sizeof l, "%s  -  %s", ent[sel].show, (ent[sel].flags & 1u) ? "Folder" : z); }
    else snprintf(l, sizeof l, "%d item%s", ne, ne == 1 ? "" : "s");
    if (loc == 2) { char z[24]; ui_size(z, trash_bytes); snprintf(r, sizeof r, "Trash holds %s", z); }
    else if (loc == 0 && disk.mounted && finfo.readonly) snprintf(r, sizeof r, "Read-only (damaged)");
    else if (loc == 0 && disk.mounted) { char z[24]; ui_size(z, (unsigned long)finfo.free_sectors * 512); snprintf(r, sizeof r, "%s free", z); }
    else if (loc == 1) snprintf(r, sizeof r, "Cleared on restart");
    else r[0] = 0;
    ui_status_bar(SB_W + 1, H - 30, W - SB_W - 1, l, r, loc == 1 ? T_WARNING : T_MUTED);
    if (menu_on) ui_menu_draw(menu_r, menu, nmenu, menu_sel);
    if (dlg) {
        ui_dialog_t d;
        if (dlg == 1) d = ui_dialog(W, H, "New file", "Name for the new file:", 0, dlgtext, "Create", "Cancel", 0);
        else if (dlg == 8) d = ui_dialog(W, H, "New folder", "Name for the new folder:", 0, dlgtext, "Create", "Cancel", 0);
        else if (dlg == 2) d = ui_dialog(W, H, "Rename", "New name:", 0, dlgtext, "Rename", "Cancel", 0);
        else if (dlg == 3 || dlg == 4 || dlg == 5) d = ui_dialog(W, H, dlg_t, dlg_a, dlg_b[0] ? dlg_b : 0, 0, "Delete", "Cancel", 1);
        else d = ui_dialog(W, H, dlg_t, dlg_a, dlg_b[0] ? dlg_b : 0, 0, "OK", 0, 0);
        (void)d;
    }
}

/* ---------- input ---------- */
static int target(int x, int y, int *idx) {
    *idx = -1;
    for (int i = 0; i < 3; i++) if (ui_in(sb_rect(i), x, y)) { *idx = i; return K_SB; }
    if (ui_in(search_rect(), x, y)) return K_SEARCH;
    if (loc != 2 && current_path[0] && !(loc == 1 && !strcmp(current_path, "ram/")) && ui_in(btn_rect(K_UP), x, y)) return K_UP;
    if (loc == 2) { if (ui_in(btn_rect(K_RESTORE_ALL), x, y)) return K_RESTORE_ALL; if (ui_in(btn_rect(K_EMPTY), x, y)) return K_EMPTY; }
    else { if (ui_in(btn_rect(K_NEW), x, y)) return K_NEW; if (ui_in(btn_rect(K_PASTE), x, y)) return K_PASTE; if (ui_in(btn_rect(K_SEL), x, y)) return K_SEL; if (ui_in(btn_rect(K_VIEW), x, y)) return K_VIEW; if (ui_in(btn_rect(K_HID), x, y)) return K_HID; }
    { ui_rect_t sr = btn_rect(K_SORT); if (loc == 2) sr.x = W - 12 - sr.w; if (ui_in(sr, x, y)) return K_SORT; }
    for (int i = 0; i < ne; i++) if (item_visible(i) && ui_in(item_rect(i), x, y)) { *idx = i; return K_ITEM; }
    return K_NONE;
}
static void open_menu(int x, int y, int item) {
    build_menu(item); menu_r = ui_menu_rect(x, y, nmenu, W, H); menu_on = 1; menu_sel = 0; dirty = 1;
}
static int dialog_rects(ui_rect_t *ok, ui_rect_t *cancel) {          /* recompute the same geometry the draw used */
    int has_field = dlg == 1 || dlg == 2 || dlg == 8, bw = 340, bh = has_field ? 190 : 156;
    int bx = (W - bw) / 2, by = (H - bh) / 2 - 10, ky = by + bh - 52;
    *ok = R(bx + bw - 20 - 110, ky, 110, 36);
    *cancel = R(bx + bw - 20 - 110 - 8 - 90, ky, 90, 36);
    return dlg != 6 && dlg != 7;                                      /* has a cancel button */
}
static void click(int x, int y) {
    if (dlg) {
        ui_rect_t ok, cn; int hc = dialog_rects(&ok, &cn);
        if (ui_in(ok, x, y)) { if (dlg == 1) do_new(); else if (dlg == 8) do_new_folder(); else if (dlg == 2) do_rename(); else if (dlg >= 3 && dlg <= 5) do_confirm(); else dlg = 0; }
        else if (hc && ui_in(cn, x, y)) dlg = 0;
        dirty = 1; return;
    }
    if (menu_on) {
        int i = ui_menu_hit(menu_r, nmenu, x, y);
        menu_on = 0; dirty = 1;
        if (i >= 0 && menu[i].enabled) run_menu(menu[i].id);
        return;
    }
    int idx; int k = target(x, y, &idx);
    searching = k == K_SEARCH;
    switch (k) {
    case K_SB: go_loc(idx); break;
    case K_UP: go_up(); break;
    case K_NEW: open_menu(x, y, -1); break;
    case K_PASTE: do_paste(); break;
    case K_SEL: selmode = !selmode; if (!selmode) { nmk = 0; refresh(); } break;
    case K_SORT: if (sort_key == 0 && !sort_desc) sort_desc = 1; else if (sort_key == 0) { sort_key = 1; sort_desc = 0; } else if (!sort_desc) sort_desc = 1; else { sort_key = 0; sort_desc = 0; } refresh(); break;
    case K_VIEW: grid = !grid; scroll = 0; refresh(); break;
    case K_HID: hidden = !hidden; refresh(); break;
    case K_RESTORE_ALL: if (trash_n) do_restore(1); break;
    case K_EMPTY: run_menu(24); break;
    case K_ITEM: {
        unsigned now = ticks();
        select(idx);
        if (selmode) { toggle_mark(ent[idx].full); refresh(); last_click_i = -2; break; }
        if (last_click_i == idx && now - last_click_t < 40) { if (loc != 2) do_open(); else do_restore(0); last_click_i = -2; }
        else { last_click_i = idx; last_click_t = now; }
        break;
    }
    case K_NONE: sel = -1; break;
    }
    dirty = 1;
}
static void key(int c) {
    if (dlg) {
        if (c == 27) { dlg = 0; dirty = 1; return; }
        if (c == '\n') { ui_rect_t o, cn; dialog_rects(&o, &cn); click(o.x + 2, o.y + 2); return; }
        if (dlg == 1 || dlg == 2 || dlg == 8) {
            int n = (int)strlen(dlgtext);
            if (c == '\b') { if (n) dlgtext[n - 1] = 0; }
            else if (c >= 33 && c < 127 && n < 30) { dlgtext[n] = (char)c; dlgtext[n + 1] = 0; }
            dirty = 1;
        }
        return;
    }
    if (menu_on) {
        if (c == 27) menu_on = 0;
        else if (c == KEY_DOWN) { do menu_sel = (menu_sel + 1) % nmenu; while (!menu[menu_sel].enabled); }
        else if (c == KEY_UP) { do menu_sel = (menu_sel + nmenu - 1) % nmenu; while (!menu[menu_sel].enabled); }
        else if (c == '\n') { menu_on = 0; if (menu[menu_sel].enabled) run_menu(menu[menu_sel].id); }
        dirty = 1; return;
    }
    if (searching) {
        int n = (int)strlen(search);
        if (c == 27 || c == '\n') searching = 0;
        else if (c == '\b') { if (n) search[n - 1] = 0; }
        else if (c >= 32 && c < 127 && n < 22) { search[n] = (char)c; search[n + 1] = 0; }
        refresh(); return;
    }
    int pr = per_row();
    if (c == KEY_DOWN) select(sel < 0 ? 0 : sel + pr < ne ? sel + pr : sel);
    else if (c == KEY_UP) select(sel <= 0 ? 0 : sel - pr >= 0 ? sel - pr : sel);
    else if (c == KEY_RIGHT && pr > 1) select(sel + 1 < ne ? sel + 1 : sel);
    else if (c == KEY_LEFT && pr > 1) select(sel > 0 ? sel - 1 : 0);
    else if (c == '\n') { if (loc == 2) do_restore(0); else do_open(); }
    else if (c == '\b') { if (loc == 2) run_menu(21); else if (current_path[0]) go_up(); else do_trash(); }
    else if (c == ' ' && sel >= 0 && loc != 2) { toggle_mark(ent[sel].full); refresh(); }
    else if (c == 'a' && loc != 2) { run_menu(15); }
    else if (c == 'z' && loc != 2) { do_zip(); }
    else if (c == 'u' && loc != 2) { do_unzip(); }
    else if (c == 27 && nmk) { nmk = 0; selmode = 0; refresh(); }
    else if (c == '/') searching = 1;
    else if (c == 'g') { grid = !grid; scroll = 0; refresh(); }
    else if (c == 'h') { hidden = !hidden; refresh(); }
    else if (c == 'n' && loc != 2) { dlgtext[0] = 0; dlg = 1; }
    else if (c == 'f' && loc != 2) { dlgtext[0] = 0; dlg = 8; }
    else if (c == 'r' && sel >= 0 && loc != 2) { snprintf(dlgtext, sizeof dlgtext, "%s", ent[sel].show); dlg = 2; }
    else if (c == 'c') do_copy(0);
    else if (c == 'x') do_copy(1);
    else if (c == 'v') do_paste();
    else if (c == 'p') do_props();
    else if (c == '1') go_loc(0); else if (c == '2') go_loc(1); else if (c == '3') go_loc(2);
    dirty = 1;
}

int main(void) {
    if (win_create(W, H, "Files") < 0) { puts("files: needs the desktop (run 'gui')\n"); return 1; }
    char arg[32]; sys_arg(arg);
    if (!strcmp(arg, "@trash")) loc = 2;
    else if (!strncmp(arg, "ro", 2) && (arg[2] == 0 || arg[2] == '/')) { loc = 0; snprintf(current_path, sizeof current_path, "%s", arg); }   /* read-only disk opened from Settings */
    else if (!strncmp(arg, "ram/", 4)) { loc = 1; snprintf(current_path, sizeof current_path, "ram/"); }
    refresh();
    if (arg[0] && arg[0] != '@') for (int i = 0; i < ne; i++) if (!strcmp(ent[i].full, arg)) select(i);
    unsigned last = ticks();
    for (;;) {
        event_t e;
        int t = get_event(&e, 0);
        if (t == EV_CLOSE) return 0;
        if (t == EV_MOUSE_MOVE) { int i; int k = e.a < 0 ? K_NONE : target(e.a, e.b, &i); if (k != hover_kind || (k == K_ITEM || k == K_SB ? i : 0) != hover) { hover_kind = k; hover = (k == K_ITEM || k == K_SB) ? i : 0; dirty = 1; }
            if (menu_on) { int m = ui_menu_hit(menu_r, nmenu, e.a, e.b); if (m >= 0 && m != menu_sel && menu[m].enabled) { menu_sel = m; dirty = 1; } } }
        else if (t == EV_MOUSE_DOWN) click(e.a, e.b);
        else if (t == EV_MOUSE_RIGHT) {
            if (dlg) continue;
            menu_on = 0; int i; int k = target(e.a, e.b, &i);
            if (k == K_ITEM) { select(i); open_menu(e.a, e.b, i); }
            else if (e.a >= MX && e.b >= 88 && e.b < LIST_BOT) { sel = -1; open_menu(e.a, e.b, -1); }
            dirty = 1;
        } else if (t == EV_KEY) key(e.a);
        if (want_exit) return 0;                     /* Notepad starts once this window is closed */
        if (dirty || ticks() - last >= 50) { draw(); dirty = 0; last = ticks(); }
    }
}
