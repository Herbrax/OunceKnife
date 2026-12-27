/*
 * OunceKnife - Feature 3: Blacklist Tool (view, back up and erase blacklist.json).
 *
 * Self-contained async C backend ported from s8n/blacklist-tool (Switch 2
 * build).  The module owns one worker thread and exposes a thread-safe log
 * ring buffer + status snapshot to the UI.
 *
 * Sources handled:
 *   - system data 0x0400000000000828 (FunctionBlackList) via romfs mount,
 *   - BCAT delivery cache 0x040000000000102E via bcat:s (bcat:a/m/u fallback),
 *   - BCAT delivery cache save 0x8000000000010005 via direct fs access.
 *
 * SD layout:
 *   sdmc:/switch/OunceKnife/Blacklist/
 *     payload.json                       optional replacement blacklist
 *     titles.txt                         optional title ID -> game name overrides
 *     last-written-blacklist.json        copy of the last file OunceKnife wrote
 *                                        (provenance marker; removed on restore)
 *     backup/<YYYYMMDD-HHMMSS>/
 *       bcat-save/                       full copy of the BCAT save tree
 *       sysdata-blacklist.json           dump (when read)
 *       bcat-blacklist.json              dump (when read)
 *       bcat-save-blacklist.json         dump (when read)
 *       report.txt                       diagnostic readout
 *       bcat-created.txt                 marker if save had no blacklist.json
 */

#include <dirent.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>

#include "ok_blacklist.h"
#include "ok_titles.h"

#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#endif

/* ------------------------------------------------------------------------- */
/* IDs and paths                                                             */
/* ------------------------------------------------------------------------- */

#define BL_SYSDATA_ID   0x0400000000000828ULL /* FunctionBlackList */
#define BL_BCAT_ID      0x040000000000102EULL /* delivery ID sdb opens */
#define BL_BCAT_SAVE_ID 0x8000000000010005ULL /* BCAT delivery cache save */

#define BL_SD_PAYLOAD   OK_BLACKLIST_DIR "/payload.json"
#define BL_SD_EDITED    OK_BLACKLIST_DIR "/last-written-blacklist.json"

#define BL_SAVE_BLACKLIST "/directories/blacklist/files/blacklist.json"
#define BL_SAVE_FILES_META "/directories/blacklist/files.meta"
#define BL_SAVE_DIRS_META "/directories.meta"
#define BL_SAVE_BL_DIR "/directories/blacklist"

#define BL_META_ENTRY     0x80 /* files.meta */
#define BL_DIR_META_ENTRY 0x40 /* directories.meta */
#define BL_META_MAX       100
#define BL_META_SIZE_OFF  0x28

#define BL_PATH_MAX 1024
#define BL_LOG_LINES 96
#define BL_LOG_LINE_LEN 200

#define BL_OUT_BUF (SfBufferAttr_HipcMapAlias | SfBufferAttr_Out)

#define BL_WORKER_STACK 0x20000
#define BL_WORKER_PRIO  0x2C

/* ------------------------------------------------------------------------- */
/* Small JSON reader (ported from upstream json.c)                           */
/* ------------------------------------------------------------------------- */

typedef enum {
    BL_J_NULL,
    BL_J_BOOL,
    BL_J_NUM,
    BL_J_STR,
    BL_J_ARR,
    BL_J_OBJ
} BlJType;

typedef struct BlJVal {
    BlJType type;
    bool b;
    double num;
    char *str;
    struct BlJVal *items;
    char **keys;
    int n;
} BlJVal;

typedef struct {
    const char *s;
    size_t len, pos;
    int depth;
} BlJParser;

static void bl_json_ws(BlJParser *p) {
    while (p->pos < p->len && strchr(" \t\r\n", p->s[p->pos])) p->pos++;
}

static bool bl_json_lit(BlJParser *p, const char *w) {
    size_t n = strlen(w);
    if (p->len - p->pos < n || memcmp(p->s + p->pos, w, n)) return false;
    p->pos += n;
    return true;
}

static bool bl_json_value(BlJParser *p, BlJVal *out);
static void bl_json_free_inner(BlJVal *v);

static char *bl_json_string(BlJParser *p) {
    if (p->pos >= p->len || p->s[p->pos] != '"') return NULL;
    p->pos++;
    char *out = malloc(p->len - p->pos + 1);
    if (!out) return NULL;
    size_t o = 0;
    while (p->pos < p->len) {
        char c = p->s[p->pos++];
        if (c == '"') {
            out[o] = 0;
            return out;
        }
        if (c != '\\') {
            out[o++] = c;
            continue;
        }
        if (p->pos >= p->len) break;
        c = p->s[p->pos++];
        switch (c) {
        case 'n': out[o++] = '\n'; break;
        case 't': out[o++] = '\t'; break;
        case 'r': out[o++] = '\r'; break;
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case 'u': {
            if (p->len - p->pos < 4) goto fail;
            char hex[5] = {0};
            memcpy(hex, p->s + p->pos, 4);
            p->pos += 4;
            long cp = strtol(hex, NULL, 16);
            out[o++] = cp > 0 && cp < 0x80 ? (char)cp : '?';
            break;
        }
        default: out[o++] = c; break;
        }
    }
fail:
    free(out);
    return NULL;
}

static bool bl_json_push(BlJVal *v, BlJVal *item, char *key) {
    BlJVal *items = realloc(v->items, sizeof(BlJVal) * (v->n + 1));
    if (!items) return false;
    v->items = items;
    if (v->type == BL_J_OBJ) {
        char **keys = realloc(v->keys, sizeof(char *) * (v->n + 1));
        if (!keys) return false;
        v->keys = keys;
        v->keys[v->n] = key;
    }
    v->items[v->n++] = *item;
    return true;
}

static bool bl_json_container(BlJParser *p, BlJVal *out, bool obj) {
    if (++p->depth > 32) return false;
    out->type = obj ? BL_J_OBJ : BL_J_ARR;
    p->pos++;
    bl_json_ws(p);
    if (p->pos < p->len && p->s[p->pos] == (obj ? '}' : ']')) {
        p->pos++;
        p->depth--;
        return true;
    }
    for (;;) {
        char *key = NULL;
        BlJVal item = {0};
        bl_json_ws(p);
        if (obj) {
            if (!(key = bl_json_string(p))) return false;
            bl_json_ws(p);
            if (p->pos >= p->len || p->s[p->pos] != ':') {
                free(key);
                return false;
            }
            p->pos++;
        }
        if (!bl_json_value(p, &item) || !bl_json_push(out, &item, key)) {
            free(key);
            bl_json_free_inner(&item);
            return false;
        }
        bl_json_ws(p);
        if (p->pos >= p->len) return false;
        char c = p->s[p->pos++];
        if (c == ',') continue;
        if (c == (obj ? '}' : ']')) {
            p->depth--;
            return true;
        }
        return false;
    }
}

static bool bl_json_value(BlJParser *p, BlJVal *out) {
    bl_json_ws(p);
    if (p->pos >= p->len) return false;
    char c = p->s[p->pos];
    memset(out, 0, sizeof *out);
    if (c == '{') return bl_json_container(p, out, true);
    if (c == '[') return bl_json_container(p, out, false);
    if (c == '"') {
        out->type = BL_J_STR;
        return (out->str = bl_json_string(p)) != NULL;
    }
    if (bl_json_lit(p, "true")) {
        out->type = BL_J_BOOL;
        out->b = true;
        return true;
    }
    if (bl_json_lit(p, "false")) {
        out->type = BL_J_BOOL;
        return true;
    }
    if (bl_json_lit(p, "null")) {
        out->type = BL_J_NULL;
        return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        size_t n = 0;
        while (p->pos < p->len && n < sizeof buf - 1 && strchr("+-0123456789.eE", p->s[p->pos]))
            buf[n++] = p->s[p->pos++];
        buf[n] = 0;
        out->type = BL_J_NUM;
        out->num = strtod(buf, NULL);
        return true;
    }
    return false;
}

static void bl_json_free_inner(BlJVal *v) {
    if (v->type == BL_J_STR) free(v->str);
    if (v->type == BL_J_ARR || v->type == BL_J_OBJ) {
        for (int i = 0; i < v->n; i++) {
            bl_json_free_inner(&v->items[i]);
            if (v->keys) free(v->keys[i]);
        }
        free(v->items);
        free(v->keys);
    }
}

static void bl_json_free(BlJVal *v) {
    if (!v) return;
    bl_json_free_inner(v);
    free(v);
}

static BlJVal *bl_json_parse(const char *text, size_t len, size_t *err_pos) {
    BlJParser p = {text, len, 0, 0};
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) p.pos = 3;
    BlJVal *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    if (!bl_json_value(&p, v)) {
        if (err_pos) *err_pos = p.pos;
        bl_json_free(v);
        return NULL;
    }
    return v;
}

static const BlJVal *bl_json_get(const BlJVal *obj, const char *key) {
    if (!obj || obj->type != BL_J_OBJ) return NULL;
    for (int i = 0; i < obj->n; i++)
        if (obj->keys[i] && !strcmp(obj->keys[i], key)) return &obj->items[i];
    return NULL;
}

static bool bl_json_u64(const BlJVal *v, unsigned long long *out) {
    if (!v) return false;
    if (v->type == BL_J_NUM) {
        *out = (unsigned long long)v->num;
        return true;
    }
    if (v->type == BL_J_STR && v->str[0]) {
        char *end;
        *out = strtoull(v->str, &end, 0);
        return *end == 0;
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/* Minimal BCAT delivery cache client (ported from upstream bcat.c)          */
/* ------------------------------------------------------------------------- */

typedef struct {
    char name[0x20];
    u64 size;
    u8 digest[0x10];
} BlBcatDirEntry;

_Static_assert(sizeof(BlBcatDirEntry) == 0x38, "");

typedef struct {
    Service creator;
    Service storage;
    char service_name[8];
} BlBcatStorage;

static Result bl_bcat_open_storage(BlBcatStorage *s, u64 id) {
    static const char *names[] = {"bcat:s", "bcat:a", "bcat:m", "bcat:u"};
    Result rc = 0;
    memset(s, 0, sizeof *s);
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        rc = smGetService(&s->creator, names[i]);
        if (R_FAILED(rc)) continue;
        rc = serviceDispatchIn(&s->creator, 2, id,
            .out_num_objects = 1,
            .out_objects = &s->storage,
        );
        if (R_SUCCEEDED(rc)) {
            strcpy(s->service_name, names[i]);
            return 0;
        }
        serviceClose(&s->creator);
    }
    return rc;
}

static void bl_bcat_close_storage(BlBcatStorage *s) {
    serviceClose(&s->storage);
    serviceClose(&s->creator);
}

static void bl_bcat_set_name(char out[0x20], const char *in) {
    memset(out, 0, 0x20);
    strncpy(out, in, 0x1f);
}

static Result bl_bcat_list_directories(BlBcatStorage *s, char (*names)[0x20], s32 max, s32 *count) {
    return serviceDispatchOut(&s->storage, 10, *count,
        .buffer_attrs = {BL_OUT_BUF},
        .buffers = {{names, (size_t)max * 0x20}},
    );
}

static Result bl_bcat_list_files(BlBcatStorage *s, const char *dir, BlBcatDirEntry *entries, s32 max, s32 *count) {
    Service d;
    Result rc = serviceDispatch(&s->storage, 1, .out_num_objects = 1, .out_objects = &d);
    if (R_FAILED(rc)) return rc;
    char name[0x20];
    bl_bcat_set_name(name, dir);
    rc = serviceDispatchIn(&d, 0, name);
    if (R_SUCCEEDED(rc))
        rc = serviceDispatchOut(&d, 1, *count,
            .buffer_attrs = {BL_OUT_BUF},
            .buffers = {{entries, (size_t)max * sizeof *entries}},
        );
    serviceClose(&d);
    return rc;
}

static Result bl_bcat_read_file(BlBcatStorage *s, const char *dir, const char *file, u8 **out, u64 *size) {
    Service f;
    *out = NULL;
    *size = 0;
    Result rc = serviceDispatch(&s->storage, 0, .out_num_objects = 1, .out_objects = &f);
    if (R_FAILED(rc)) return rc;

    struct {
        char dir[0x20];
        char file[0x20];
    } in;
    bl_bcat_set_name(in.dir, dir);
    bl_bcat_set_name(in.file, file);
    rc = serviceDispatchIn(&f, 0, in);
    u64 total = 0;
    if (R_SUCCEEDED(rc)) rc = serviceDispatchOut(&f, 2, total);
    if (R_SUCCEEDED(rc) && total > 16 * 1024 * 1024)
        rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    u8 *buf = NULL;
    if (R_SUCCEEDED(rc) && !(buf = malloc(total + 1)))
        rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);

    u64 done = 0;
    while (R_SUCCEEDED(rc) && done < total) {
        u64 got = 0;
        rc = serviceDispatchInOut(&f, 1, done, got,
            .buffer_attrs = {BL_OUT_BUF},
            .buffers = {{buf + done, total - done}},
        );
        if (R_SUCCEEDED(rc) && got == 0) break;
        done += got;
    }
    serviceClose(&f);
    if (R_FAILED(rc)) {
        free(buf);
        return rc;
    }
    buf[done] = 0;
    *out = buf;
    *size = done;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Module state                                                              */
/* ------------------------------------------------------------------------- */

typedef struct {
    bool have;
    u8 *data;
    u64 len;
    bool valid_json;
    bool has_version;
    unsigned long long version;
} BlCopy;

typedef struct {
    const char *path;
    u32 esize;
    u8 *buf;
    u64 len;
    bool changed;
} BlMeta;

enum {
    BL_ACT_NONE = 0,
    BL_ACT_ERASE,
    BL_ACT_BACKUP,
    BL_ACT_RESTORE
};

enum {
    BL_RES_ERROR = 0,
    BL_RES_DONE,
    BL_RES_STOPPED,
    BL_RES_SKIP
};

static Mutex g_lock;
static bool g_initialized;

static u8 g_fw_major, g_fw_minor, g_fw_micro;

static OkBlacklistStatus g_status;
static OkBlacklistRecord g_records[OK_BLACKLIST_MAX_RECORDS];
static int g_record_count;
static int g_active_source;
static unsigned long long g_active_version;
static bool g_active_has_version;
static bool g_save_writable_status;
static bool g_can_restore;
static bool g_backup_skipped;
static u8 *g_edited_data;
static u64 g_edited_len;
static bool g_edited_have;
static char g_last_backup[BL_PATH_MAX];
static char g_status_text[160];

static OkBlacklistPhase g_phase = OK_BLACKLIST_PHASE_IDLE;
static bool g_active;
static bool g_stop_requested;
static int g_action;
static Thread g_thread;
static bool g_thread_started;

static BlCopy g_sysdata;
static BlCopy g_bcat_ipc;
static BlCopy g_bcat_save;
static FsSaveDataInfo g_bcat_save_info;
static bool g_have_bcat_save_info;
static bool g_bcat_save_writable;
static char g_bcat_service[8];

static char g_log_lines[BL_LOG_LINES][BL_LOG_LINE_LEN];
static int g_log_head;
static int g_log_count;
static char g_log_flat[BL_LOG_LINES * BL_LOG_LINE_LEN];

/* ------------------------------------------------------------------------- */
/* Logging and status helpers                                                */
/* ------------------------------------------------------------------------- */

static void bl_log_clear(void) {
    mutexLock(&g_lock);
    g_log_head = 0;
    g_log_count = 0;
    g_log_flat[0] = 0;
    memset(g_log_lines, 0, sizeof g_log_lines);
    mutexUnlock(&g_lock);
}

static void bl_log_append(const char *text) {
    char line[BL_LOG_LINE_LEN];
    strncpy(line, text, sizeof line - 1);
    line[sizeof line - 1] = 0;
    size_t l = strlen(line);
    while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;

    mutexLock(&g_lock);
    int idx;
    if (g_log_count < BL_LOG_LINES) {
        idx = (g_log_head + g_log_count) % BL_LOG_LINES;
        g_log_count++;
    } else {
        idx = g_log_head;
        g_log_head = (g_log_head + 1) % BL_LOG_LINES;
    }
    strncpy(g_log_lines[idx], line, BL_LOG_LINE_LEN - 1);
    g_log_lines[idx][BL_LOG_LINE_LEN - 1] = 0;

    size_t pos = 0;
    for (int i = 0; i < g_log_count; i++) {
        const char *s = g_log_lines[(g_log_head + i) % BL_LOG_LINES];
        size_t sl = strlen(s);
        if (pos + sl + 2 >= sizeof g_log_flat) break;
        memcpy(g_log_flat + pos, s, sl);
        pos += sl;
        g_log_flat[pos++] = '\n';
    }
    g_log_flat[pos] = 0;
    mutexUnlock(&g_lock);
}

static void bl_log(const char *fmt, ...) {
    char buf[BL_LOG_LINE_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    bl_log_append(buf);
}

static bool bl_stop_requested(void) {
    mutexLock(&g_lock);
    bool s = g_stop_requested;
    mutexUnlock(&g_lock);
    return s;
}

static void bl_set_phase(OkBlacklistPhase phase, const char *text) {
    mutexLock(&g_lock);
    g_phase = phase;
    if (text) {
        strncpy(g_status_text, text, sizeof g_status_text - 1);
        g_status_text[sizeof g_status_text - 1] = 0;
    }
    mutexUnlock(&g_lock);
}

static void bl_set_last_backup(const char *path) {
    mutexLock(&g_lock);
    if (path) {
        strncpy(g_last_backup, path, sizeof g_last_backup - 1);
        g_last_backup[sizeof g_last_backup - 1] = 0;
    } else {
        g_last_backup[0] = 0;
    }
    mutexUnlock(&g_lock);
}

static void bl_get_last_backup(char *out, size_t out_sz) {
    mutexLock(&g_lock);
    if (out_sz) {
        strncpy(out, g_last_backup, out_sz - 1);
        out[out_sz - 1] = 0;
    }
    mutexUnlock(&g_lock);
}

static void bl_set_backup_skipped(bool skipped) {
    mutexLock(&g_lock);
    g_backup_skipped = skipped;
    mutexUnlock(&g_lock);
}

static void bl_finish_worker(OkBlacklistPhase phase, const char *text) {
    mutexLock(&g_lock);
    g_phase = phase;
    if (text) {
        strncpy(g_status_text, text, sizeof g_status_text - 1);
        g_status_text[sizeof g_status_text - 1] = 0;
    }
    g_active = false;
    g_stop_requested = false;
    mutexUnlock(&g_lock);
}

static void bl_update_idle_status_text(void) {
    mutexLock(&g_lock);
    const char *t;
    if (!g_status.bcat_save_found)
        t = "BCAT save not found";
    else if (!g_save_writable_status)
        t = "BCAT save is locked";
    else if (!g_status.sysdata_has_version)
        t = "System data version unavailable";
    else if (g_status.payload_present)
        t = "Ready - payload.json will be written";
    else if (g_status.bcat_save_edited)
        t = "Ready - current BCAT copy is edited";
    else if (g_status.blacklist_erased)
        t = "Ready - BCAT has no blacklist";
    else
        t = "Ready to erase";
    strncpy(g_status_text, t, sizeof g_status_text - 1);
    g_status_text[sizeof g_status_text - 1] = 0;
    mutexUnlock(&g_lock);
}

/* ------------------------------------------------------------------------- */
/* Filesystem helpers                                                        */
/* ------------------------------------------------------------------------- */

static bool bl_path_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static bool bl_path_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool bl_ensure_dir(const char *path) {
    if (bl_path_is_dir(path)) return true;
    mkdir(path, 0777);
    return bl_path_is_dir(path);
}

static bool bl_ensure_base_dirs(void) {
    return bl_ensure_dir("sdmc:/switch") &&
           bl_ensure_dir(OK_BLACKLIST_DIR) &&
           bl_ensure_dir(OK_BLACKLIST_BACKUP_DIR);
}

static bool bl_write_sd_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    return (fclose(f) == 0) && ok;
}

static bool bl_read_sd_file(const char *path, u8 **out, u64 *len, u64 max_len) {
    *out = NULL;
    *len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long n = ftell(f);
    if (n < 0 || (u64)n > max_len) {
        fclose(f);
        return false;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    u8 *buf = malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return false;
    }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    buf[n] = 0;
    *out = buf;
    *len = (u64)n;
    return true;
}

/* Copy of the last blacklist OunceKnife wrote into the BCAT save. Comparing
 * the current source bytes against this marker tells us whether a BCAT copy is
 * an OunceKnife edit (not a Nintendo-delivered list). */
static void bl_edited_reset(void) {
    free(g_edited_data);
    g_edited_data = NULL;
    g_edited_len = 0;
    g_edited_have = false;
}

static void bl_read_edited_marker(void) {
    bl_edited_reset();
    u8 *data = NULL;
    u64 len = 0;
    if (!bl_read_sd_file(BL_SD_EDITED, &data, &len, 2ULL * 1024ULL * 1024ULL)) return;
    if (len == 0) {
        free(data);
        return;
    }
    g_edited_data = data;
    g_edited_len = len;
    g_edited_have = true;
}

static bool bl_bytes_are_ours(const u8 *data, u64 len) {
    return data && len > 0 && g_edited_have && g_edited_len == len &&
           memcmp(data, g_edited_data, (size_t)len) == 0;
}

static bool bl_save_edited_marker(const u8 *data, u64 len) {
    if (!data || len == 0) return false;
    if (!bl_write_sd_file(BL_SD_EDITED, data, (size_t)len)) return false;
    u8 *copy = (u8 *)malloc((size_t)len);
    if (copy) {
        memcpy(copy, data, (size_t)len);
        free(g_edited_data);
        g_edited_data = copy;
        g_edited_len = len;
        g_edited_have = true;
    }
    return true;
}

static void bl_clear_edited_marker(void) {
    remove(BL_SD_EDITED);
    bl_edited_reset();
}

static void bl_sd_remove_tree(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        remove(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[BL_PATH_MAX];
            int n = snprintf(child, sizeof child, "%s/%s", path, de->d_name);
            if (n > 0 && (size_t)n < sizeof child) bl_sd_remove_tree(child);
        }
        closedir(d);
    }
    rmdir(path);
}

static void bl_make_stamp(char *stamp, size_t stamp_sz) {
    time_t t = time(NULL);
    struct tm tm;
    if (localtime_r(&t, &tm) && strftime(stamp, stamp_sz, "%Y%m%d-%H%M%S", &tm) > 0) return;
    snprintf(stamp, stamp_sz, "00000000-000000");
}

static bool bl_make_backup_dir(char *out_dir, size_t out_sz, char *stamp, size_t stamp_sz) {
    if (!bl_ensure_base_dirs()) return false;
    bl_make_stamp(stamp, stamp_sz);
    int n = snprintf(out_dir, out_sz, "%s/%s", OK_BLACKLIST_BACKUP_DIR, stamp);
    if (n <= 0 || (size_t)n >= out_sz) return false;
    struct stat st;
    for (int suffix = 2; stat(out_dir, &st) == 0 && suffix < 10000; suffix++) {
        n = snprintf(out_dir, out_sz, "%s/%s-%04d", OK_BLACKLIST_BACKUP_DIR, stamp, suffix);
        if (n <= 0 || (size_t)n >= out_sz) return false;
    }
    if (mkdir(out_dir, 0777) != 0 && !bl_path_is_dir(out_dir)) return false;
    return true;
}

static bool bl_backup_is_valid(const char *dir) {
    char p[BL_PATH_MAX];
    int n;
    n = snprintf(p, sizeof p, "%s/bcat-created.txt", dir);
    if (n > 0 && (size_t)n < sizeof p && bl_path_exists(p)) return true;
    n = snprintf(p, sizeof p, "%s/bcat-save", dir);
    if (n > 0 && (size_t)n < sizeof p && bl_path_is_dir(p)) return true;
    n = snprintf(p, sizeof p, "%s/bcat-save-blacklist.json", dir);
    if (n > 0 && (size_t)n < sizeof p && bl_path_exists(p)) return true;
    return false;
}

static void bl_scan_backups(int *count, char *latest, size_t latest_sz, bool *can_restore) {
    *count = 0;
    if (latest && latest_sz) latest[0] = 0;
    *can_restore = false;
    DIR *d = opendir(OK_BLACKLIST_BACKUP_DIR);
    if (!d) return;
    char best[256] = {0};
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[BL_PATH_MAX];
        int n = snprintf(full, sizeof full, "%s/%s", OK_BLACKLIST_BACKUP_DIR, de->d_name);
        if (n <= 0 || (size_t)n >= sizeof full) continue;
        if (!bl_path_is_dir(full)) continue;
        (*count)++;
        if (strlen(de->d_name) < sizeof best && bl_backup_is_valid(full) &&
            strcmp(de->d_name, best) > 0) {
            strncpy(best, de->d_name, sizeof best - 1);
            best[sizeof best - 1] = 0;
            if (latest && latest_sz) {
                strncpy(latest, full, latest_sz - 1);
                latest[latest_sz - 1] = 0;
            }
            *can_restore = true;
        }
    }
    closedir(d);
}

static bool bl_find_latest_backup(char *out, size_t out_sz) {
    int count = 0;
    bool can = false;
    char latest[BL_PATH_MAX];
    bl_scan_backups(&count, latest, sizeof latest, &can);
    if (!can) return false;
    if (out_sz) {
        strncpy(out, latest, out_sz - 1);
        out[out_sz - 1] = 0;
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* Save filesystem helpers (ported from upstream bcatsave.c)                 */
/* ------------------------------------------------------------------------- */

static bool bl_fs_not_found(Result rc) {
    return R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 1;
}

static bool bl_fs_exists(Result rc) {
    return R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 2;
}

static Result bl_read_save_file(FsFileSystem *fs, const char *p, u8 **data, u64 *len) {
    char path[FS_MAX_PATH] = {0};
    strncpy(path, p, sizeof path - 1);
    FsFile f;
    Result rc = fsFsOpenFile(fs, path, FsOpenMode_Read, &f);
    if (R_FAILED(rc)) return rc;
    s64 size = 0;
    rc = fsFileGetSize(&f, &size);
    u8 *buf = NULL;
    if (R_SUCCEEDED(rc) && (size < 0 || size > 16 * 1024 * 1024 || !(buf = malloc((size_t)size + 1))))
        rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    u64 got = 0;
    if (R_SUCCEEDED(rc)) rc = fsFileRead(&f, 0, buf, size, FsReadOption_None, &got);
    fsFileClose(&f);
    if (R_FAILED(rc)) {
        free(buf);
        return rc;
    }
    buf[got] = 0;
    *data = buf;
    *len = got;
    return 0;
}

static Result bl_make_dir(FsFileSystem *fs, const char *p) {
    char path[FS_MAX_PATH] = {0};
    strncpy(path, p, sizeof path - 1);
    Result rc = fsFsCreateDirectory(fs, path);
    return bl_fs_exists(rc) ? 0 : rc;
}

static Result bl_write_whole_file(FsFileSystem *fs, const char *p, const void *data, u64 len) {
    FsFile f;
    char path[FS_MAX_PATH] = {0};
    strncpy(path, p, sizeof path - 1);
    Result rc = fsFsOpenFile(fs, path, FsOpenMode_Write | FsOpenMode_Read, &f);
    if (bl_fs_not_found(rc)) {
        rc = fsFsCreateFile(fs, path, 0, 0);
        if (R_SUCCEEDED(rc)) rc = fsFsOpenFile(fs, path, FsOpenMode_Write | FsOpenMode_Read, &f);
    }
    if (R_FAILED(rc)) return rc;
    s64 size = 0;
    rc = fsFileGetSize(&f, &size);
    if (R_SUCCEEDED(rc) && size != (s64)len) rc = fsFileSetSize(&f, len);
    if (R_SUCCEEDED(rc) && len) rc = fsFileWrite(&f, 0, data, len, FsWriteOption_Flush);
    fsFileClose(&f);
    return rc;
}

static bool bl_file_equals(FsFileSystem *fs, const char *p, const void *data, u64 len) {
    u8 *back = NULL;
    u64 back_len = 0;
    if (R_FAILED(bl_read_save_file(fs, p, &back, &back_len))) return false;
    bool same = back_len == len && !memcmp(back, data, (size_t)len);
    free(back);
    return same;
}

static Result bl_open_bcat_save_rw(FsFileSystem *fs, const FsSaveDataInfo *info) {
    FsSaveDataAttribute attr = {0};
    attr.application_id = info->application_id;
    attr.system_save_data_id = info->system_save_data_id;
    attr.save_data_type = info->save_data_type;
    attr.save_data_index = info->save_data_index;
    attr.uid = info->uid;
    if (info->save_data_type == FsSaveDataType_System ||
        info->save_data_type == FsSaveDataType_SystemBcat)
        return fsOpenSaveDataFileSystemBySystemSaveDataId(fs, info->save_data_space_id, &attr);
    return fsOpenSaveDataFileSystem(fs, info->save_data_space_id, &attr);
}

/* Copies every file in the save under src to dst on SD. Returns file count, -1 on failure/stop. */
static int bl_backup_tree(FsFileSystem *fs, const char *src, const char *dst, bool *stopped) {
    if (!bl_ensure_dir(dst)) {
        bl_log("  Can't create backup directory %s", dst);
        return -1;
    }
    char path[FS_MAX_PATH] = {0};
    strncpy(path, src[0] ? src : "/", sizeof path - 1);
    FsDir d;
    Result rc = fsFsOpenDirectory(fs, path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d);
    if (R_FAILED(rc)) {
        bl_log("  Can't list %s (0x%08X)", path, (unsigned)rc);
        return -1;
    }

    FsDirectoryEntry *list = NULL;
    size_t count = 0, cap = 0;
    bool read_err = false;
    for (;;) {
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 16;
            FsDirectoryEntry *nl = realloc(list, ncap * sizeof *nl);
            if (!nl) {
                free(list);
                fsDirClose(&d);
                bl_log("  Out of memory listing %s", path);
                return -1;
            }
            list = nl;
            cap = ncap;
        }
        s64 n = 0;
        rc = fsDirRead(&d, &n, 1, &list[count]);
        if (n != 1) {
            if (R_FAILED(rc)) read_err = true;
            break;
        }
        count++;
    }
    fsDirClose(&d);
    if (read_err) {
        free(list);
        bl_log("  Can't finish listing %s", path);
        return -1;
    }

    int total = 0;
    for (size_t i = 0; i < count && total >= 0; i++) {
        if (bl_stop_requested()) {
            if (stopped) *stopped = true;
            total = -1;
            break;
        }
        const char *name = list[i].name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char s[FS_MAX_PATH];
        char t[FS_MAX_PATH + 64];
        int sn = snprintf(s, sizeof s, "%s/%s", src, name);
        int tn = snprintf(t, sizeof t, "%s/%s", dst, name);
        if (sn <= 0 || (size_t)sn >= sizeof s || tn <= 0 || (size_t)tn >= sizeof t) {
            bl_log("  Backup path too long");
            total = -1;
            break;
        }
        if (list[i].type == FsDirEntryType_Dir) {
            int sub = bl_backup_tree(fs, s, t, stopped);
            if (sub < 0) {
                total = -1;
                break;
            }
            total += sub;
            continue;
        }
        u8 *data = NULL;
        u64 len = 0;
        rc = bl_read_save_file(fs, s, &data, &len);
        if (R_FAILED(rc)) {
            bl_log("  Can't read %s (0x%08X)", s, (unsigned)rc);
            total = -1;
            break;
        }
        bool ok = bl_write_sd_file(t, data, (size_t)len);
        free(data);
        if (!ok) {
            bl_log("  Can't write %s", t);
            total = -1;
            break;
        }
        bl_log("    %s, %llu bytes", s, (unsigned long long)len);
        total++;
    }
    free(list);
    return total;
}

/* Restores an SD backup tree into the save filesystem. Returns file count or -1. */
static int bl_restore_tree_from_sd(FsFileSystem *fs, const char *src_dir, const char *fs_dir) {
    DIR *d = opendir(src_dir);
    if (!d) {
        bl_log("  Can't open backup folder %s", src_dir);
        return -1;
    }
    int total = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char s[BL_PATH_MAX];
        char t[FS_MAX_PATH];
        int sn = snprintf(s, sizeof s, "%s/%s", src_dir, de->d_name);
        int tn;
        if (fs_dir[0])
            tn = snprintf(t, sizeof t, "%s/%s", fs_dir, de->d_name);
        else
            tn = snprintf(t, sizeof t, "/%s", de->d_name);
        if (sn <= 0 || (size_t)sn >= sizeof s || tn <= 0 || (size_t)tn >= sizeof t) {
            bl_log("  Restore path too long");
            closedir(d);
            return -1;
        }
        struct stat st;
        if (stat(s, &st) != 0) {
            bl_log("  Can't stat %s", s);
            closedir(d);
            return -1;
        }
        if (S_ISDIR(st.st_mode)) {
            Result rc = bl_make_dir(fs, t);
            if (R_FAILED(rc)) {
                bl_log("  Can't create save directory %s (0x%08X)", t, (unsigned)rc);
                closedir(d);
                return -1;
            }
            int sub = bl_restore_tree_from_sd(fs, s, t);
            if (sub < 0) {
                closedir(d);
                return -1;
            }
            total += sub;
        } else {
            u8 *data = NULL;
            u64 len = 0;
            if (!bl_read_sd_file(s, &data, &len, 16ULL * 1024 * 1024)) {
                bl_log("  Can't read %s", s);
                closedir(d);
                return -1;
            }
            Result rc = bl_write_whole_file(fs, t, data, (u64)len);
            free(data);
            if (R_FAILED(rc)) {
                bl_log("  Can't write %s to the save (0x%08X)", t, (unsigned)rc);
                closedir(d);
                return -1;
            }
            total++;
        }
    }
    closedir(d);
    return total;
}

/* ---- bcat meta files ---- */

static Result bl_meta_load(FsFileSystem *fs, BlMeta *m) {
    Result rc = bl_read_save_file(fs, m->path, &m->buf, &m->len);
    if (bl_fs_not_found(rc)) {
        m->buf = calloc(1, 4);
        if (!m->buf) return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        m->buf[0] = 1;
        m->len = 4;
        m->changed = true;
        return 0;
    }
    if (R_FAILED(rc)) {
        bl_log("  Can't read %s (0x%08X)", m->path, (unsigned)rc);
        return rc;
    }
    u32 ver = 0;
    if (m->len >= 4) memcpy(&ver, m->buf, 4);
    if (m->len < 4 || ver != 1 || (m->len - 4) % m->esize || (m->len - 4) / m->esize > BL_META_MAX) {
        bl_log("  %s is %llu bytes, version %u: not the expected format.",
               m->path, (unsigned long long)m->len, (unsigned)ver);
        free(m->buf);
        m->buf = NULL;
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }
    return 0;
}

static int bl_meta_count(const BlMeta *m) {
    return (int)((m->len - 4) / m->esize);
}

static u8 *bl_meta_find(BlMeta *m, const char *name) {
    for (u64 off = 4; off < m->len; off += m->esize)
        if (!strncasecmp((const char *)m->buf + off, name, 0x20)) return m->buf + off;
    return NULL;
}

static u8 *bl_meta_add(BlMeta *m, const char *name) {
    if (bl_meta_count(m) >= BL_META_MAX) return NULL;
    u8 *b = realloc(m->buf, (size_t)m->len + m->esize);
    if (!b) return NULL;
    m->buf = b;
    u8 *e = b + m->len;
    memset(e, 0, m->esize);
    strncpy((char *)e, name, 0x1f);
    m->len += m->esize;
    m->changed = true;
    return e;
}

static void bl_meta_remove(BlMeta *m, const char *name) {
    u8 *e = bl_meta_find(m, name);
    if (!e) return;
    memmove(e, e + m->esize, (size_t)(m->buf + m->len - (e + m->esize)));
    m->len -= m->esize;
    m->changed = true;
}

static Result bl_commit_and_check(FsFileSystem *fs, BlMeta *dirs, BlMeta *files,
                                  const u8 *data, u64 len) {
    Result rc = fsFsCommit(fs);
    if (R_FAILED(rc)) return rc;
    bool ok = (!dirs->changed || bl_file_equals(fs, dirs->path, dirs->buf, dirs->len)) &&
              (!files->changed || bl_file_equals(fs, files->path, files->buf, files->len)) &&
              (!data || bl_file_equals(fs, BL_SAVE_BLACKLIST, data, len));
    return ok ? 0 : MAKERESULT(Module_Libnx, LibnxError_IoError);
}

static Result bl_write_save_blacklist(FsFileSystem *fs, const u8 *data, u64 len) {
    BlMeta dirs = {BL_SAVE_DIRS_META, BL_DIR_META_ENTRY, NULL, 0, false};
    BlMeta files = {BL_SAVE_FILES_META, BL_META_ENTRY, NULL, 0, false};
    Result rc = bl_meta_load(fs, &dirs);
    if (R_SUCCEEDED(rc)) rc = bl_meta_load(fs, &files);
    if (R_SUCCEEDED(rc) && !bl_meta_find(&dirs, "blacklist")) {
        bl_log("  Adding \"blacklist\" to directories.meta");
        if (!bl_meta_add(&dirs, "blacklist"))
            rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    u8 *e = NULL;
    if (R_SUCCEEDED(rc) && !(e = bl_meta_find(&files, "blacklist.json"))) {
        bl_log("  Adding blacklist.json to files.meta");
        if (!(e = bl_meta_add(&files, "blacklist.json")))
            rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    if (R_SUCCEEDED(rc)) {
        u64 old_size = 0, data_id = 0;
        memcpy(&old_size, e + BL_META_SIZE_OFF, 8);
        memcpy(&data_id, e + 0x20, 8);
        bl_log("  files.meta entry: data_id %016llX, size %llu -> %llu",
               (unsigned long long)data_id, (unsigned long long)old_size,
               (unsigned long long)len);
        if (old_size != len) {
            memcpy(e + BL_META_SIZE_OFF, &len, 8);
            files.changed = true;
        }
    }
    if (R_SUCCEEDED(rc)) rc = bl_make_dir(fs, "/directories");
    if (R_SUCCEEDED(rc)) rc = bl_make_dir(fs, BL_SAVE_BL_DIR);
    if (R_SUCCEEDED(rc)) rc = bl_make_dir(fs, BL_SAVE_BL_DIR "/files");
    if (R_SUCCEEDED(rc)) rc = bl_write_whole_file(fs, BL_SAVE_BLACKLIST, data, len);
    if (R_SUCCEEDED(rc) && files.changed)
        rc = bl_write_whole_file(fs, files.path, files.buf, files.len);
    if (R_SUCCEEDED(rc) && dirs.changed)
        rc = bl_write_whole_file(fs, dirs.path, dirs.buf, dirs.len);
    if (R_SUCCEEDED(rc)) rc = bl_commit_and_check(fs, &dirs, &files, data, len);
    free(dirs.buf);
    free(files.buf);
    return rc;
}

static Result bl_remove_save_blacklist(FsFileSystem *fs) {
    BlMeta dirs = {BL_SAVE_DIRS_META, BL_DIR_META_ENTRY, NULL, 0, false};
    BlMeta files = {BL_SAVE_FILES_META, BL_META_ENTRY, NULL, 0, false};
    Result rc = bl_meta_load(fs, &dirs);
    if (R_SUCCEEDED(rc)) rc = bl_meta_load(fs, &files);
    if (R_SUCCEEDED(rc)) {
        files.changed = false;
        dirs.changed = false;
        bl_meta_remove(&files, "blacklist.json");
        char path[FS_MAX_PATH] = BL_SAVE_BLACKLIST;
        rc = fsFsDeleteFile(fs, path);
        if (bl_fs_not_found(rc)) rc = 0;
    }
    if (R_SUCCEEDED(rc) && bl_meta_count(&files) == 0) {
        bl_log("  Removing the now empty blacklist directory");
        char path[FS_MAX_PATH] = BL_SAVE_BL_DIR;
        rc = fsFsDeleteDirectoryRecursively(fs, path);
        if (bl_fs_not_found(rc)) rc = 0;
        files.changed = false;
        bl_meta_remove(&dirs, "blacklist");
    } else if (R_SUCCEEDED(rc) && files.changed) {
        rc = bl_write_whole_file(fs, files.path, files.buf, files.len);
    }
    if (R_SUCCEEDED(rc) && dirs.changed)
        rc = bl_write_whole_file(fs, dirs.path, dirs.buf, dirs.len);
    if (R_SUCCEEDED(rc)) rc = bl_commit_and_check(fs, &dirs, &files, NULL, 0);
    free(dirs.buf);
    free(files.buf);
    return rc;
}

/* ------------------------------------------------------------------------- */
/* Source readers (ported from upstream sources.c)                           */
/* ------------------------------------------------------------------------- */

static void bl_copy_reset(BlCopy *c) {
    free(c->data);
    memset(c, 0, sizeof *c);
}

static void bl_copy_set(BlCopy *c, u8 *data, u64 len, const char *label, bool verbose) {
    c->have = true;
    c->data = data;
    c->len = len;
    size_t pos = 0;
    BlJVal *json = bl_json_parse((const char *)data, (size_t)len, &pos);
    if (!json) {
        if (verbose) bl_log("  %s: Not valid JSON (error near byte %zu)", label, pos);
        return;
    }
    c->valid_json = true;
    c->has_version = bl_json_u64(bl_json_get(json, "version"), &c->version);
    bl_json_free(json);
}

static void bl_get_fw(void) {
    u32 v = hosversionGet();
    g_fw_major = HOSVER_MAJOR(v);
    g_fw_minor = HOSVER_MINOR(v);
    g_fw_micro = HOSVER_MICRO(v);
}

static void bl_read_sysdata(bool verbose) {
    bl_copy_reset(&g_sysdata);
    if (verbose) bl_log("System data %016llX", (unsigned long long)BL_SYSDATA_ID);
    Result rc = romfsMountFromDataArchive(BL_SYSDATA_ID, NcmStorageId_BuiltInSystem, "bl828");
    if (R_FAILED(rc)) {
        if (verbose) bl_log("  Can't mount it (0x%08X)", (unsigned)rc);
        return;
    }
    FILE *f = fopen("bl828:/blacklist.json", "rb");
    if (!f) {
        if (verbose) bl_log("  No blacklist.json in it");
    } else {
        if (fseek(f, 0, SEEK_END) == 0) {
            long n = ftell(f);
            if (fseek(f, 0, SEEK_SET) == 0 && n >= 0 && n < 16 * 1024 * 1024) {
                u8 *buf = malloc((size_t)n + 1);
                if (buf && (n == 0 || fread(buf, 1, (size_t)n, f) == (size_t)n)) {
                    buf[n] = 0;
                    if (verbose) bl_log("  blacklist.json, %ld bytes", n);
                    bl_copy_set(&g_sysdata, buf, (u64)n, "system data", verbose);
                } else {
                    free(buf);
                    if (verbose) bl_log("  Can't read blacklist.json");
                }
            } else if (verbose) {
                bl_log("  Can't read blacklist.json");
            }
        }
        fclose(f);
    }
    romfsUnmount("bl828");
}

static void bl_read_bcat_ipc(bool verbose) {
    bl_copy_reset(&g_bcat_ipc);
    g_bcat_service[0] = 0;
    if (verbose) bl_log("BCAT %016llX through bcat:s", (unsigned long long)BL_BCAT_ID);

    BlBcatStorage st;
    Result rc = bl_bcat_open_storage(&st, BL_BCAT_ID);
    if (R_FAILED(rc)) {
        if (verbose) bl_log("  Can't open the delivery cache (0x%08X)", (unsigned)rc);
        return;
    }
    strncpy(g_bcat_service, st.service_name, sizeof g_bcat_service - 1);
    g_bcat_service[sizeof g_bcat_service - 1] = 0;
    if (verbose) bl_log("  Opened via %s", st.service_name);

    static char dirs[64][0x20];
    s32 ndirs = 0;
    rc = bl_bcat_list_directories(&st, dirs, 64, &ndirs);
    if (R_FAILED(rc)) {
        if (verbose) bl_log("  Can't list directories (0x%08X)", (unsigned)rc);
    } else if (verbose) {
        bl_log("  Directories (%d)%s", (int)ndirs, ndirs ? ":" : ": none, so nothing delivered");
        for (s32 i = 0; i < ndirs && i < 64; i++) bl_log("    %.32s", dirs[i]);
    }

    static BlBcatDirEntry files[64];
    s32 nfiles = 0;
    rc = bl_bcat_list_files(&st, "blacklist", files, 64, &nfiles);
    if (R_FAILED(rc)) {
        if (verbose) bl_log("  No \"blacklist\" directory (0x%08X)", (unsigned)rc);
    } else {
        if (verbose) {
            for (s32 i = 0; i < nfiles && i < 64; i++)
                bl_log("  blacklist/%.32s, %llu bytes", files[i].name,
                       (unsigned long long)files[i].size);
        }
        u8 *data = NULL;
        u64 len = 0;
        rc = bl_bcat_read_file(&st, "blacklist", "blacklist.json", &data, &len);
        if (R_FAILED(rc)) {
            if (verbose) bl_log("  Can't read blacklist/blacklist.json (0x%08X)", (unsigned)rc);
        } else {
            bl_copy_set(&g_bcat_ipc, data, len, "BCAT (bcat:s)", verbose);
        }
    }
    bl_bcat_close_storage(&st);
}

static const char *bl_space_name(u8 s) {
    switch (s) {
    case FsSaveDataSpaceId_System: return "System";
    case FsSaveDataSpaceId_User: return "User";
    case FsSaveDataSpaceId_SdSystem: return "SdSystem";
    case FsSaveDataSpaceId_SdUser: return "SdUser";
    case FsSaveDataSpaceId_ProperSystem: return "ProperSystem";
    case FsSaveDataSpaceId_SafeMode: return "SafeMode";
    default: return "?";
    }
}

static const char *bl_type_name(u8 t) {
    static const char *n[] = {"System", "Account", "Bcat", "Device", "Temporary", "Cache", "SystemBcat"};
    return t < 7 ? n[t] : "?";
}

static void bl_read_bcat_save(bool verbose) {
    bl_copy_reset(&g_bcat_save);
    g_have_bcat_save_info = false;
    g_bcat_save_writable = false;
    memset(&g_bcat_save_info, 0, sizeof g_bcat_save_info);
    if (verbose) {
        bl_log("BCAT %016llX save %016llX, read directly",
               (unsigned long long)BL_BCAT_ID, (unsigned long long)BL_BCAT_SAVE_ID);
    }

    static const FsSaveDataSpaceId spaces[] = {
        FsSaveDataSpaceId_User, FsSaveDataSpaceId_System, FsSaveDataSpaceId_SdUser
    };
    FsSaveDataInfo found[8];
    int nfound = 0;

    for (size_t s = 0; s < sizeof spaces / sizeof *spaces; s++) {
        FsSaveDataInfoReader r;
        Result rc = fsOpenSaveDataInfoReader(&r, spaces[s]);
        if (R_FAILED(rc)) continue;
        FsSaveDataInfo info;
        s64 n = 0;
        while (R_SUCCEEDED(fsSaveDataInfoReaderRead(&r, &info, 1, &n)) && n == 1) {
            if (info.system_save_data_id != BL_BCAT_SAVE_ID &&
                info.save_data_id != BL_BCAT_SAVE_ID &&
                info.application_id != BL_BCAT_ID) continue;
            if (verbose) {
                bl_log("  Found: space %s, type %s (%u), save %016llX, %llu bytes",
                       bl_space_name(info.save_data_space_id),
                       bl_type_name(info.save_data_type), (unsigned)info.save_data_type,
                       (unsigned long long)info.save_data_id,
                       (unsigned long long)info.size);
            }
            if (nfound < 8) found[nfound++] = info;
        }
        fsSaveDataInfoReaderClose(&r);
    }
    if (!nfound) {
        if (verbose) {
            bl_log("  No save %016llX in User, System or SdUser.",
                   (unsigned long long)BL_BCAT_SAVE_ID);
            bl_log("  bcat hasn't created the delivery cache on this console.");
        }
        return;
    }
    g_bcat_save_info = found[0];
    g_have_bcat_save_info = true;

    for (int i = 0; i < nfound; i++) {
        FsSaveDataAttribute attr = {0};
        attr.application_id = found[i].application_id;
        attr.system_save_data_id = found[i].system_save_data_id;
        attr.save_data_type = found[i].save_data_type;
        attr.save_data_index = found[i].save_data_index;
        attr.uid = found[i].uid;
        FsFileSystem fs;
        Result rc = fsOpenReadOnlySaveDataFileSystem(&fs, found[i].save_data_space_id, &attr);
        bool sys = found[i].save_data_type == FsSaveDataType_System ||
                   found[i].save_data_type == FsSaveDataType_SystemBcat;
        if (R_FAILED(rc) && sys && !(R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 7))
            rc = fsOpenSaveDataFileSystemBySystemSaveDataId(&fs, found[i].save_data_space_id, &attr);
        if (R_FAILED(rc)) {
            if (verbose) {
                bl_log("  Can't open it (0x%08X)", (unsigned)rc);
                if (R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 7)
                    bl_log("  Something has it open. Reboot and retry.");
            }
            continue;
        }
        FsDir d;
        char root[FS_MAX_PATH] = "/directories";
        if (R_SUCCEEDED(fsFsOpenDirectory(&fs, root, FsDirOpenMode_ReadDirs, &d))) {
            if (verbose) {
                FsDirectoryEntry e;
                s64 en = 0;
                bl_log("  /directories:");
                while (R_SUCCEEDED(fsDirRead(&d, &en, 1, &e)) && en == 1)
                    bl_log("    %s", e.name);
            }
            fsDirClose(&d);
        }
        u8 *data = NULL;
        u64 len = 0;
        rc = bl_read_save_file(&fs, BL_SAVE_BLACKLIST, &data, &len);
        if (R_FAILED(rc)) {
            if (verbose) bl_log("  No %s (0x%08X)", BL_SAVE_BLACKLIST, (unsigned)rc);
        } else {
            if (verbose) bl_log("  blacklist.json, %llu bytes", (unsigned long long)len);
            bl_copy_set(&g_bcat_save, data, len, "BCAT (save)", verbose);
            g_bcat_save_info = found[i];
        }
        fsFsClose(&fs);
        if (g_bcat_save.have) break;
    }

    /* Probe read/write access for the readiness check. */
    FsFileSystem wfs;
    Result wrc = bl_open_bcat_save_rw(&wfs, &g_bcat_save_info);
    if (R_SUCCEEDED(wrc)) {
        g_bcat_save_writable = true;
        fsFsClose(&wfs);
    } else if (verbose) {
        bl_log("  Save isn't writable (0x%08X)", (unsigned)wrc);
    }
}

static void bl_copy_str(const BlJVal *v, char *out, size_t outsz, const char *fallback) {
    if (outsz == 0) return;
    if (v && v->type == BL_J_STR && v->str && v->str[0]) {
        snprintf(out, outsz, "%.*s", (int)(outsz - 1), v->str);
        return;
    }
    snprintf(out, outsz, "%s", fallback);
}

static void bl_app_id_str(const BlJVal *v, char *out, size_t outsz) {
    if (outsz == 0) return;
    if (v && v->type == BL_J_STR && v->str && v->str[0]) {
        snprintf(out, outsz, "%.*s", (int)(outsz - 1), v->str);
        return;
    }
    unsigned long long u = 0;
    if (bl_json_u64(v, &u)) {
        snprintf(out, outsz, "0x%016llx", u);
        return;
    }
    snprintf(out, outsz, "-");
}

static void bl_function_name(unsigned long long raw, char *out, size_t outsz) {
    const char *n = NULL;
    switch (raw) {
    case 1: n = "LocalNetworkMode"; break;
    case 2: n = "SecureLdnLocalCommunication"; break;
    case 3: n = "SecureLp2pLocalCommunication"; break;
    case 4: n = "InsecureLp2pLocalCommunication"; break;
    case 5: n = "Launch"; break;
    default: break;
    }
    if (n) snprintf(out, outsz, "%s", n);
    else snprintf(out, outsz, "raw %llu", raw);
}

static void bl_type_name_from_raw(unsigned long long raw, char *out, size_t outsz) {
    const char *n = NULL;
    switch (raw) {
    case 1: n = "ApplicationUpdateRequired"; break;
    case 2: n = "Prohibited"; break;
    case 3: n = "SystemUpdateRequired"; break;
    default: break;
    }
    if (n) snprintf(out, outsz, "%s", n);
    else snprintf(out, outsz, "raw %llu", raw);
}

/* Parse the active blacklist copy (same choice as sdb: BCAT only when higher). */
static void bl_compute_records(OkBlacklistRecord *recs, int *count, int *source,
                               unsigned long long *version, bool *has_version) {
    *count = 0;
    *source = 0;
    *version = 0;
    *has_version = false;
    bool sjson = g_sysdata.have && g_sysdata.valid_json;
    bool bijson = g_bcat_ipc.have && g_bcat_ipc.valid_json;
    bool bsjson = g_bcat_save.have && g_bcat_save.valid_json;
    const BlCopy *bcat = bijson ? &g_bcat_ipc : (bsjson ? &g_bcat_save : NULL);
    int bcat_src = bijson ? 2 : 3;
    const BlCopy *active = NULL;
    int src = 0;
    if (bcat && bcat->has_version &&
        (!sjson || !g_sysdata.has_version || bcat->version > g_sysdata.version)) {
        active = bcat;
        src = bcat_src;
    } else if (sjson) {
        active = &g_sysdata;
        src = 1;
    } else if (bcat) {
        active = bcat;
        src = bcat_src;
    }
    if (!active) return;
    *source = src;
    *has_version = active->has_version;
    *version = active->has_version ? active->version : 0;
    size_t pos = 0;
    BlJVal *root = bl_json_parse((const char *)active->data, (size_t)active->len, &pos);
    if (!root) return;
    const BlJVal *arr = bl_json_get(root, "records");
    if (arr && arr->type == BL_J_ARR) {
        for (int i = 0; i < arr->n && *count < OK_BLACKLIST_MAX_RECORDS; i++) {
            const BlJVal *item = &arr->items[i];
            if (item->type != BL_J_OBJ) continue;
            OkBlacklistRecord *r = &recs[(*count)++];
            memset(r, 0, sizeof *r);
            const BlJVal *idv = bl_json_get(item, "application_id");
            if (!idv) idv = bl_json_get(item, "program_id");
            unsigned long long idval = 0;
            bool have_idval = idv && bl_json_u64(idv, &idval);
            if (have_idval) snprintf(r->application_id, sizeof r->application_id, "0x%016llx", idval);
            else bl_app_id_str(idv, r->application_id, sizeof r->application_id);
            if (have_idval) {
                const char *tn = ok_title_name(idval);
                if (tn) snprintf(r->title_name, sizeof r->title_name, "%.95s", tn);
            }
            const BlJVal *fv = bl_json_get(item, "function_id");
            if (fv && fv->type == BL_J_STR && fv->str && fv->str[0]) {
                bl_copy_str(fv, r->function_id, sizeof r->function_id, "-");
            } else {
                unsigned long long fraw = 0;
                if (bl_json_u64(bl_json_get(item, "function_id_raw"), &fraw))
                    bl_function_name(fraw, r->function_id, sizeof r->function_id);
                else snprintf(r->function_id, sizeof r->function_id, "-");
            }
            const BlJVal *tv = bl_json_get(item, "type");
            if (tv && tv->type == BL_J_STR && tv->str && tv->str[0]) {
                bl_copy_str(tv, r->type, sizeof r->type, "-");
            } else {
                unsigned long long traw = 0;
                if (bl_json_u64(bl_json_get(item, "type_raw"), &traw))
                    bl_type_name_from_raw(traw, r->type, sizeof r->type);
                else snprintf(r->type, sizeof r->type, "-");
            }
        }
    }
    bl_json_free(root);
}

static void bl_scan_sources(bool verbose) {
    bl_copy_reset(&g_sysdata);
    bl_copy_reset(&g_bcat_ipc);
    bl_copy_reset(&g_bcat_save);
    g_have_bcat_save_info = false;
    g_bcat_save_writable = false;
    memset(&g_bcat_save_info, 0, sizeof g_bcat_save_info);
    g_bcat_service[0] = 0;

    ok_titles_refresh();
    bl_read_edited_marker();
    bl_read_sysdata(verbose);
    bl_read_bcat_ipc(verbose);
    bl_read_bcat_save(verbose);

    bool ipc_edited = bl_bytes_are_ours(g_bcat_ipc.data, g_bcat_ipc.len);
    bool save_edited = bl_bytes_are_ours(g_bcat_save.data, g_bcat_save.len);

    struct stat st;
    bool payload = stat(BL_SD_PAYLOAD, &st) == 0;
    unsigned long long payload_len = 0;
    if (payload && st.st_size > 0) payload_len = (unsigned long long)st.st_size;

    int backups = 0;
    char latest[BL_PATH_MAX];
    latest[0] = 0;
    bool can_restore = false;
    bl_scan_backups(&backups, latest, sizeof latest, &can_restore);

    OkBlacklistStatus ns;
    memset(&ns, 0, sizeof ns);
    ns.sysdata_ok = g_sysdata.have;
    ns.sysdata_has_version = g_sysdata.has_version;
    ns.sysdata_version = g_sysdata.has_version ? g_sysdata.version : 0;
    ns.bcat_ok = g_bcat_ipc.have;
    ns.bcat_has_version = g_bcat_ipc.has_version;
    ns.bcat_version = g_bcat_ipc.has_version ? g_bcat_ipc.version : 0;
    ns.bcat_save_found = g_have_bcat_save_info;
    ns.bcat_save_has_blacklist = g_bcat_save.have;
    ns.bcat_save_has_version = g_bcat_save.has_version;
    ns.bcat_save_version = g_bcat_save.has_version ? g_bcat_save.version : 0;
    ns.payload_present = payload;
    ns.payload_len = payload_len;
    ns.backups = backups;
    ns.blacklist_erased = g_have_bcat_save_info && !g_bcat_save.have;
    ns.bcat_edited = ipc_edited;
    ns.bcat_save_edited = save_edited;

    char sy[48], bc[48], bs[64];
    if (g_sysdata.has_version)
        snprintf(sy, sizeof sy, "v%llu", g_sysdata.version);
    else
        snprintf(sy, sizeof sy, "%s", g_sysdata.have ? "no version" : "unreadable");
    if (g_bcat_ipc.has_version)
        snprintf(bc, sizeof bc, "v%llu", g_bcat_ipc.version);
    else
        snprintf(bc, sizeof bc, "%s", g_bcat_ipc.have ? "no version" : "unreadable");
    if (!g_have_bcat_save_info)
        snprintf(bs, sizeof bs, "not found");
    else if (!g_bcat_save_writable)
        snprintf(bs, sizeof bs, "not writable");
    else if (!g_bcat_save.have)
        snprintf(bs, sizeof bs, "no blacklist");
    else if (g_bcat_save.has_version)
        snprintf(bs, sizeof bs, "v%llu%s", g_bcat_save.version,
                 save_edited ? " (edited)" : "");
    else
        snprintf(bs, sizeof bs, "no version%s", save_edited ? " (edited)" : "");
    if (ipc_edited && bc[0]) {
        size_t bl = strlen(bc);
        if (bl + 11 < sizeof bc) snprintf(bc + bl, sizeof bc - bl, " (edited)");
    }
    snprintf(ns.detail, sizeof ns.detail,
             "sysdata %s; bcat:s %s; BCAT save %s; %d backup(s)%s",
             sy, bc, bs, backups, payload ? "; payload.json present" : "");

    OkBlacklistRecord recs[OK_BLACKLIST_MAX_RECORDS];
    int rec_count = 0;
    int active_src = 0;
    unsigned long long active_ver = 0;
    bool active_has_ver = false;
    bl_compute_records(recs, &rec_count, &active_src, &active_ver, &active_has_ver);
    bool active_edited = (active_src == 2 && ipc_edited) ||
                         (active_src == 3 && save_edited);
    ns.active_edited = active_edited;

    mutexLock(&g_lock);
    g_status = ns;
    g_record_count = rec_count;
    g_active_source = active_src;
    g_active_has_version = active_has_ver;
    g_active_version = active_ver;
    if (rec_count > 0) memcpy(g_records, recs, (size_t)rec_count * sizeof(recs[0]));
    g_save_writable_status = g_have_bcat_save_info && g_bcat_save_writable;
    g_can_restore = can_restore;
    if (latest[0]) {
        strncpy(g_last_backup, latest, sizeof g_last_backup - 1);
        g_last_backup[sizeof g_last_backup - 1] = 0;
    } else {
        g_last_backup[0] = 0;
    }
    mutexUnlock(&g_lock);
}

/* ------------------------------------------------------------------------- */
/* Backup and report (ported from upstream actions.c)                        */
/* ------------------------------------------------------------------------- */

static bool bl_write_report(const char *backup_dir, const char *stamp, const char *action,
                            bool existed, u64 cur_len, bool cur_has_v, u64 cur_v) {
    char path[BL_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/report.txt", backup_dir);
    if (n <= 0 || (size_t)n >= sizeof path) return false;
    FILE *f = fopen(path, "w");
    if (!f) {
        bl_log("  Can't write %s", path);
        return false;
    }
    fprintf(f, "OunceKnife blacklist backup report\n");
    fprintf(f, "Generated: %s\n", stamp);
    fprintf(f, "Action: %s\n", action);
    fprintf(f, "Backup: %s\n", backup_dir);
    fprintf(f, "Firmware: %u.%u.%u\n", (unsigned)g_fw_major, (unsigned)g_fw_minor, (unsigned)g_fw_micro);
    fprintf(f, "\nSystem data %016llX\n", (unsigned long long)BL_SYSDATA_ID);
    if (g_sysdata.have) {
        fprintf(f, "  read: yes, %llu bytes, valid JSON: %s\n",
                (unsigned long long)g_sysdata.len, g_sysdata.valid_json ? "yes" : "no");
        if (g_sysdata.has_version)
            fprintf(f, "  version: %llu\n", (unsigned long long)g_sysdata.version);
    } else {
        fprintf(f, "  read: no\n");
    }
    fprintf(f, "\nBCAT %016llX through bcat:s", (unsigned long long)BL_BCAT_ID);
    if (g_bcat_service[0]) fprintf(f, " (%s)", g_bcat_service);
    fprintf(f, "\n");
    if (g_bcat_ipc.have) {
        fprintf(f, "  read: yes, %llu bytes, valid JSON: %s\n",
                (unsigned long long)g_bcat_ipc.len, g_bcat_ipc.valid_json ? "yes" : "no");
        if (g_bcat_ipc.has_version)
            fprintf(f, "  version: %llu\n", (unsigned long long)g_bcat_ipc.version);
    } else {
        fprintf(f, "  read: no\n");
    }
    fprintf(f, "\nBCAT save %016llX (delivery %016llX)\n",
            (unsigned long long)BL_BCAT_SAVE_ID, (unsigned long long)BL_BCAT_ID);
    if (g_have_bcat_save_info) {
        fprintf(f, "  found: yes, space %s, type %s (%u), save %016llX, size %llu bytes, writable: %s\n",
                bl_space_name(g_bcat_save_info.save_data_space_id),
                bl_type_name(g_bcat_save_info.save_data_type),
                (unsigned)g_bcat_save_info.save_data_type,
                (unsigned long long)g_bcat_save_info.save_data_id,
                (unsigned long long)g_bcat_save_info.size,
                g_bcat_save_writable ? "yes" : "no");
    } else {
        fprintf(f, "  found: no\n");
    }
    fprintf(f, "  blacklist.json before backup: %s", existed ? "present" : "absent");
    if (existed) {
        fprintf(f, ", %llu bytes", (unsigned long long)cur_len);
        if (cur_has_v) fprintf(f, ", version %llu", (unsigned long long)cur_v);
        bool cur_is_edit =
            (g_bcat_save.have && bl_bytes_are_ours(g_bcat_save.data, g_bcat_save.len)) ||
            (g_bcat_ipc.have && bl_bytes_are_ours(g_bcat_ipc.data, g_bcat_ipc.len));
        fprintf(f, ", edited copy: %s", cur_is_edit ? "yes" : "no");
    }
    fprintf(f, "\n");
    fprintf(f, "Provenance: system data is never modified; BCAT copies matching\n");
    fprintf(f, "  Blacklist/last-written-blacklist.json are tagged as edited copies.\n");
    if (!existed)
        fprintf(f, "  bcat-created.txt marker written (restore removes blacklist.json)\n");

    struct stat st;
    if (stat(BL_SD_PAYLOAD, &st) == 0)
        fprintf(f, "\npayload.json: present, %lld bytes\n", (long long)st.st_size);
    else
        fprintf(f, "\npayload.json: absent\n");

    char logcopy[8192];
    mutexLock(&g_lock);
    strncpy(logcopy, g_log_flat, sizeof logcopy - 1);
    logcopy[sizeof logcopy - 1] = 0;
    mutexUnlock(&g_lock);
    fprintf(f, "\nLog:\n%s", logcopy);

    bool ok = ferror(f) == 0;
    if (fclose(f) != 0) ok = false;
    if (!ok) bl_log("  Can't write %s", path);
    return ok;
}

static bool bl_dump_json(const char *backup_dir, const char *name, const u8 *data, u64 len) {
    char path[BL_PATH_MAX];
    int n = snprintf(path, sizeof path, "%s/%s", backup_dir, name);
    if (n <= 0 || (size_t)n >= sizeof path) return false;
    if (!bl_write_sd_file(path, data, (size_t)len)) {
        bl_log("  Can't write %s", path);
        return false;
    }
    return true;
}

static bool bl_do_backup(FsFileSystem *fs, const char *action, bool existed,
                         const u8 *cur, u64 cur_len, char *out_dir, size_t out_sz) {
    char prev[BL_PATH_MAX];
    bl_get_last_backup(prev, sizeof prev);

    char stamp[32];
    if (!bl_make_backup_dir(out_dir, out_sz, stamp, sizeof stamp)) {
        bl_log("  Can't create backup folder under %s", OK_BLACKLIST_BACKUP_DIR);
        return false;
    }
    bl_set_last_backup(out_dir);
    bl_log("  Backing up the save to %s:", out_dir);

    char save_dir[BL_PATH_MAX];
    int n = snprintf(save_dir, sizeof save_dir, "%s/bcat-save", out_dir);
    if (n <= 0 || (size_t)n >= sizeof save_dir) {
        bl_sd_remove_tree(out_dir);
        bl_set_last_backup(prev);
        return false;
    }

    bool stopped = false;
    bool ok = true;
    int files = bl_backup_tree(fs, "", save_dir, &stopped);
    if (files < 0) {
        ok = false;
    } else {
        bl_log("  %d file(s) backed up.", files);
    }

    if (ok && bl_stop_requested()) stopped = true;
    if (ok && !stopped) {
        if (g_sysdata.have && !bl_dump_json(out_dir, "sysdata-blacklist.json",
                                            g_sysdata.data, g_sysdata.len))
            ok = false;
        if (ok && g_bcat_ipc.have && !bl_dump_json(out_dir, "bcat-blacklist.json",
                                                   g_bcat_ipc.data, g_bcat_ipc.len))
            ok = false;
        if (ok && existed && cur && !bl_dump_json(out_dir, "bcat-save-blacklist.json",
                                                  cur, cur_len))
            ok = false;
        if (ok && !existed && g_bcat_save.have &&
            !bl_dump_json(out_dir, "bcat-save-blacklist.json", g_bcat_save.data, g_bcat_save.len))
            ok = false;
    }

    if (ok && bl_stop_requested()) stopped = true;
    if (ok && !stopped && !existed) {
        static const char note[] =
            "The BCAT save had no blacklist.json when this backup was made.\n"
            "Restore latest backup removes blacklist.json again.\n";
        char marker[BL_PATH_MAX];
        n = snprintf(marker, sizeof marker, "%s/bcat-created.txt", out_dir);
        if (n <= 0 || (size_t)n >= sizeof marker ||
            !bl_write_sd_file(marker, note, sizeof note - 1)) {
            bl_log("  Can't write bcat-created.txt marker");
            ok = false;
        }
    }

    if (ok && bl_stop_requested()) stopped = true;
    if (ok && !stopped) {
        bool cur_has_v = false;
        unsigned long long cur_v = 0;
        if (existed && cur) {
            size_t pos = 0;
            BlJVal *j = bl_json_parse((const char *)cur, (size_t)cur_len, &pos);
            if (j) {
                cur_has_v = bl_json_u64(bl_json_get(j, "version"), &cur_v);
                bl_json_free(j);
            }
        }
        if (!bl_write_report(out_dir, stamp, action, existed, cur_len, cur_has_v, cur_v)) ok = false;
    }

    if (!ok || stopped) {
        if (stopped)
            bl_log("  Backup stopped; partial backup removed.");
        else
            bl_log("  Backup failed; partial backup removed.");
        bl_sd_remove_tree(out_dir);
        bl_set_last_backup(prev);
        return false;
    }

    bl_log("  Backup complete: %s", out_dir);
    return true;
}

/* ------------------------------------------------------------------------- */
/* Worker actions                                                            */
/* ------------------------------------------------------------------------- */

static int bl_action_erase(void) {
    bl_set_backup_skipped(false);
    bl_set_phase(OK_BLACKLIST_PHASE_SCANNING, "Scanning blacklist sources...");
    bl_log("Erase requested.");
    bl_scan_sources(true);
    if (bl_stop_requested()) {
        bl_log("Stopped.");
        return BL_RES_STOPPED;
    }
    if (!g_have_bcat_save_info) {
        bl_log("  Save %016llX (delivery cache for %016llX) wasn't found, nothing to write to.",
               (unsigned long long)BL_BCAT_SAVE_ID, (unsigned long long)BL_BCAT_ID);
        return BL_RES_ERROR;
    }
    if (!g_sysdata.has_version) {
        bl_log("  System data version unknown, can't pick a version above it.");
        return BL_RES_ERROR;
    }

    FsFileSystem fs;
    Result rc = bl_open_bcat_save_rw(&fs, &g_bcat_save_info);
    if (R_FAILED(rc)) {
        bl_log("  Can't open the save for writing (0x%08X). Reboot and try again.", (unsigned)rc);
        return BL_RES_ERROR;
    }

    u8 *cur = NULL;
    u64 cur_len = 0;
    rc = bl_read_save_file(&fs, BL_SAVE_BLACKLIST, &cur, &cur_len);
    bool existed = R_SUCCEEDED(rc);
    if (!existed && !bl_fs_not_found(rc)) {
        bl_log("  Can't read %s (0x%08X)", BL_SAVE_BLACKLIST, (unsigned)rc);
        fsFsClose(&fs);
        return BL_RES_ERROR;
    }

    bool current_edited = existed && bl_bytes_are_ours(cur, cur_len);

    size_t pos = 0;
    BlJVal *cur_json = existed ? bl_json_parse((const char *)cur, (size_t)cur_len, &pos) : NULL;
    unsigned long long cur_v = 0;
    bool have_cur_v = cur_json && bl_json_u64(bl_json_get(cur_json, "version"), &cur_v);
    bl_json_free(cur_json);

    unsigned long long top = g_sysdata.version;
    if (have_cur_v && cur_v > top) top = cur_v;
    if (g_bcat_ipc.has_version && g_bcat_ipc.version > top) top = g_bcat_ipc.version;
    unsigned long long v = top + 1, cv = 1;
    int nrecs = 0;

    u8 *body = NULL;
    u64 body_len = 0;
    struct stat pst;
    bool use_payload = stat(BL_SD_PAYLOAD, &pst) == 0;

    if (use_payload) {
        if (!bl_read_sd_file(BL_SD_PAYLOAD, &body, &body_len, 1024ULL * 1024ULL) ||
            body_len == 0 || body_len >= 1024ULL * 1024ULL) {
            bl_log("  Can't read %s (missing, empty or larger than 1 MB)", BL_SD_PAYLOAD);
            goto fail_fs;
        }
        size_t ppos = 0;
        BlJVal *payload = bl_json_parse((const char *)body, (size_t)body_len, &ppos);
        if (!payload) {
            bl_log("  %s isn't valid JSON (error near byte %zu).", BL_SD_PAYLOAD, ppos);
            goto fail_fs;
        }
        const BlJVal *recs = bl_json_get(payload, "records");
        bool have_v = bl_json_u64(bl_json_get(payload, "version"), &v);
        bool have_cv = bl_json_u64(bl_json_get(payload, "compatibility_version"), &cv);
        if (!recs || recs->type != BL_J_ARR || !have_v || !have_cv) {
            bl_log("  %s needs compatibility_version, version and a records array.", BL_SD_PAYLOAD);
            bl_json_free(payload);
            goto fail_fs;
        }
        if (cv > 1) {
            bl_log("  compatibility_version is %llu; sdb rejects anything above 1.", cv);
            bl_json_free(payload);
            goto fail_fs;
        }
        if (v <= top) {
            bl_log("  payload.json has version %llu, but sdb would only use it above %llu.",
                   v, top);
            bl_log("  Set \"version\" to %llu or more.", top + 1);
            bl_json_free(payload);
            goto fail_fs;
        }
        nrecs = recs->n;
        bl_json_free(payload);
    } else {
        if (top == ULLONG_MAX) {
            bl_log("  Current blacklist version is already the maximum.");
            goto fail_fs;
        }
        body = malloc(256);
        if (!body) {
            bl_log("  Out of memory.");
            goto fail_fs;
        }
        int bn = snprintf((char *)body, 256,
                          "{\n    \"compatibility_version\": %llu,\n"
                          "    \"version\": %llu,\n    \"records\": []\n}\n",
                          cv, v);
        if (bn < 0 || bn >= 256) {
            bl_log("  Can't format empty blacklist.");
            goto fail_fs;
        }
        body_len = (u64)bn;
    }

    bl_set_phase(OK_BLACKLIST_PHASE_BACKING_UP, "Backing up BCAT save...");
    if (bl_stop_requested()) {
        bl_log("Stopped before backup.");
        goto stop_fs;
    }
    bl_log("  New BCAT blacklist: %s, version %llu, compatibility_version %llu, %d record(s), %llu bytes.",
           use_payload ? BL_SD_PAYLOAD : "empty list", v, cv, nrecs,
           (unsigned long long)body_len);

    char backup[BL_PATH_MAX];
    backup[0] = 0;
    if (current_edited) {
        bl_set_backup_skipped(true);
        bl_log("  Current BCAT blacklist is already an edited copy; not backing it up again.");
        char prev[BL_PATH_MAX];
        bl_get_last_backup(prev, sizeof prev);
        if (prev[0]) bl_log("  Keeping existing original backup: %s", prev);
    } else {
        if (!bl_do_backup(&fs, use_payload ? "erase (payload.json)" : "erase (empty list)",
                          existed, cur, cur_len, backup, sizeof backup)) {
            if (bl_stop_requested()) goto stop_fs;
            bl_log("  Backup failed, not writing anything.");
            goto fail_fs;
        }
        if (bl_stop_requested()) {
            bl_log("Stopped after backup; BCAT save not modified.");
            goto stop_fs;
        }
    }

    bl_set_phase(OK_BLACKLIST_PHASE_ERASING, "Writing BCAT blacklist...");
    rc = bl_write_save_blacklist(&fs, body, body_len);
    if (R_FAILED(rc)) {
        if (backup[0])
            bl_log("  Write failed (0x%08X). Backup kept at %s", (unsigned)rc, backup);
        else
            bl_log("  Write failed (0x%08X). Existing backup was kept.", (unsigned)rc);
        goto fail_fs;
    }
    if (bl_save_edited_marker(body, body_len)) {
        bl_log("  Recorded edited copy marker (%s).", BL_SD_EDITED);
    } else {
        bl_log("  Warning: wrote the BCAT blacklist but can't save %s", BL_SD_EDITED);
    }
    bl_log("  Wrote version %llu and read it back.", v);
    bl_log("  Marked as edited - not a Nintendo-delivered copy.");
    if (current_edited) bl_log("  Original backup kept. Reboot to apply the new version.");
    else bl_log("  Reboot, then run this again to read the new version.");

    free(body);
    free(cur);
    fsFsClose(&fs);
    bl_scan_sources(false);
    return BL_RES_DONE;

fail_fs:
    free(body);
    free(cur);
    fsFsClose(&fs);
    return BL_RES_ERROR;

stop_fs:
    free(body);
    free(cur);
    fsFsClose(&fs);
    return BL_RES_STOPPED;
}

static int bl_action_backup_only(void) {
    bl_set_backup_skipped(false);
    bl_set_phase(OK_BLACKLIST_PHASE_SCANNING, "Scanning blacklist sources...");
    bl_log("Backup requested.");
    bl_scan_sources(true);
    if (bl_stop_requested()) {
        bl_log("Stopped.");
        return BL_RES_STOPPED;
    }
    if (!g_have_bcat_save_info) {
        bl_log("  Save %016llX (delivery cache for %016llX) wasn't found, nothing to back up.",
               (unsigned long long)BL_BCAT_SAVE_ID, (unsigned long long)BL_BCAT_ID);
        return BL_RES_ERROR;
    }

    FsFileSystem fs;
    Result rc = bl_open_bcat_save_rw(&fs, &g_bcat_save_info);
    if (R_FAILED(rc)) {
        bl_log("  Can't open the save (0x%08X). Reboot and try again.", (unsigned)rc);
        return BL_RES_ERROR;
    }
    u8 *cur = NULL;
    u64 cur_len = 0;
    rc = bl_read_save_file(&fs, BL_SAVE_BLACKLIST, &cur, &cur_len);
    bool existed = R_SUCCEEDED(rc);
    if (!existed && !bl_fs_not_found(rc)) {
        bl_log("  Can't read %s (0x%08X)", BL_SAVE_BLACKLIST, (unsigned)rc);
        fsFsClose(&fs);
        return BL_RES_ERROR;
    }

    if (existed && bl_bytes_are_ours(cur, cur_len)) {
        bl_set_backup_skipped(true);
        bl_log("  Current BCAT blacklist is already an edited copy; not creating another backup.");
        char prev[BL_PATH_MAX];
        bl_get_last_backup(prev, sizeof prev);
        if (prev[0]) bl_log("  Original backup kept: %s", prev);
        else bl_log("  No earlier original backup was found.");
        free(cur);
        fsFsClose(&fs);
        bl_scan_sources(false);
        if (bl_stop_requested()) {
            bl_log("Stopped.");
            return BL_RES_STOPPED;
        }
        return BL_RES_SKIP;
    }

    bl_set_phase(OK_BLACKLIST_PHASE_BACKING_UP, "Backing up BCAT save...");
    char backup[BL_PATH_MAX];
    bool ok = bl_do_backup(&fs, "backup only", existed, cur, cur_len, backup, sizeof backup);
    free(cur);
    fsFsClose(&fs);
    if (!ok) return bl_stop_requested() ? BL_RES_STOPPED : BL_RES_ERROR;

    bl_scan_sources(false);
    return BL_RES_DONE;
}

static int bl_action_restore(void) {
    bl_set_backup_skipped(false);
    bl_set_phase(OK_BLACKLIST_PHASE_RESTORING, "Restoring latest backup...");
    bl_log("Restore requested.");
    bl_scan_sources(true);
    if (bl_stop_requested()) {
        bl_log("Stopped.");
        return BL_RES_STOPPED;
    }
    if (!g_have_bcat_save_info) {
        bl_log("  Save %016llX (delivery cache for %016llX) wasn't found.",
               (unsigned long long)BL_BCAT_SAVE_ID, (unsigned long long)BL_BCAT_ID);
        return BL_RES_ERROR;
    }
    char backup[BL_PATH_MAX];
    if (!bl_find_latest_backup(backup, sizeof backup)) {
        bl_log("  No backup found under %s", OK_BLACKLIST_BACKUP_DIR);
        return BL_RES_ERROR;
    }
    bl_set_last_backup(backup);
    if (bl_stop_requested()) {
        bl_log("Stopped.");
        return BL_RES_STOPPED;
    }

    char marker[BL_PATH_MAX];
    int mn = snprintf(marker, sizeof marker, "%s/bcat-created.txt", backup);
    bool created = mn > 0 && (size_t)mn < sizeof marker && bl_path_exists(marker);
    bl_log("  Restoring from %s (%s)", backup,
           created ? "remove created blacklist.json" : "restore saved save tree");

    FsFileSystem fs;
    Result rc = bl_open_bcat_save_rw(&fs, &g_bcat_save_info);
    if (R_FAILED(rc)) {
        bl_log("  Can't open the save for writing (0x%08X). Reboot and try again.", (unsigned)rc);
        return BL_RES_ERROR;
    }

    bool done = false;
    if (created) {
        rc = bl_remove_save_blacklist(&fs);
        fsFsClose(&fs);
        if (R_FAILED(rc)) {
            bl_log("  Restore failed (0x%08X)", (unsigned)rc);
        } else {
            bl_log("  Removed blacklist.json created by erase.");
            done = true;
        }
    } else {
        char tree[BL_PATH_MAX];
        int tn = snprintf(tree, sizeof tree, "%s/bcat-save", backup);
        if (tn <= 0 || (size_t)tn >= sizeof tree || !bl_path_is_dir(tree)) {
            bl_log("  Backup save tree missing: %s", tree);
        } else {
            int n = bl_restore_tree_from_sd(&fs, tree, "");
            if (n < 0) {
                bl_log("  Restore failed while copying files.");
            } else {
                rc = fsFsCommit(&fs);
                if (R_FAILED(rc)) {
                    bl_log("  Restore commit failed (0x%08X)", (unsigned)rc);
                } else {
                    bl_log("  Restored %d file(s) from %s.", n, backup);
                    done = true;
                }
            }
        }
        fsFsClose(&fs);
    }

    if (!done) return BL_RES_ERROR;
    bl_clear_edited_marker();
    bl_log("  Edited-copy marker cleared; active copy is no longer marked as edited.");
    bl_scan_sources(false);
    return BL_RES_DONE;
}

static void bl_worker_entry(void *arg) {
    (void)arg;
    int action;
    mutexLock(&g_lock);
    action = g_action;
    mutexUnlock(&g_lock);

    int res = BL_RES_ERROR;
    if (action == BL_ACT_ERASE)
        res = bl_action_erase();
    else if (action == BL_ACT_BACKUP)
        res = bl_action_backup_only();
    else if (action == BL_ACT_RESTORE)
        res = bl_action_restore();

    if (res == BL_RES_DONE || res == BL_RES_SKIP) {
        const char *msg = res == BL_RES_SKIP
                              ? "Already edited - original backup kept."
                              : action == BL_ACT_ERASE ? "Erased. Reboot to apply." :
                                action == BL_ACT_BACKUP ? "Backup complete." :
                                "Restored. Reboot to apply.";
        bl_log("%s", msg);
        bl_finish_worker(OK_BLACKLIST_PHASE_DONE, msg);
    } else if (res == BL_RES_STOPPED) {
        bl_log("Stopped.");
        bl_finish_worker(OK_BLACKLIST_PHASE_IDLE, "Stopped.");
    } else {
        const char *msg = action == BL_ACT_ERASE ? "Erase failed - see log." :
                          action == BL_ACT_BACKUP ? "Backup failed - see log." :
                          "Restore failed - see log.";
        bl_log("%s", msg);
        bl_finish_worker(OK_BLACKLIST_PHASE_ERROR, msg);
    }
}

static bool bl_start_worker(int action) {
    bool need_reap = false;
    mutexLock(&g_lock);
    if (!g_initialized || g_active) {
        mutexUnlock(&g_lock);
        return false;
    }
    need_reap = g_thread_started;
    mutexUnlock(&g_lock);

    if (need_reap) {
        (void)threadWaitForExit(&g_thread);
        (void)threadClose(&g_thread);
        mutexLock(&g_lock);
        g_thread_started = false;
        mutexUnlock(&g_lock);
    }

    mutexLock(&g_lock);
    if (!g_initialized || g_active) {
        mutexUnlock(&g_lock);
        return false;
    }
    g_active = true;
    g_stop_requested = false;
    g_action = action;
    g_phase = action == BL_ACT_RESTORE ? OK_BLACKLIST_PHASE_RESTORING
                                       : OK_BLACKLIST_PHASE_SCANNING;
    const char *start_text = action == BL_ACT_RESTORE ? "Restoring latest backup..."
                                                      : "Scanning blacklist sources...";
    strncpy(g_status_text, start_text, sizeof g_status_text - 1);
    g_status_text[sizeof g_status_text - 1] = 0;
    mutexUnlock(&g_lock);

    Result rc = threadCreate(&g_thread, bl_worker_entry, NULL, NULL, BL_WORKER_STACK, BL_WORKER_PRIO, -2);
    if (R_FAILED(rc)) {
        bl_log("Can't create worker thread (0x%08X).", (unsigned)rc);
        bl_finish_worker(OK_BLACKLIST_PHASE_ERROR, "Can't start worker thread");
        return false;
    }
    rc = threadStart(&g_thread);
    if (R_FAILED(rc)) {
        (void)threadClose(&g_thread);
        bl_log("Can't start worker thread (0x%08X).", (unsigned)rc);
        bl_finish_worker(OK_BLACKLIST_PHASE_ERROR, "Can't start worker thread");
        return false;
    }
    mutexLock(&g_lock);
    g_thread_started = true;
    mutexUnlock(&g_lock);
    return true;
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void ok_blacklist_init(void) {
    if (g_initialized) return;

    mutexInit(&g_lock);
    g_active = false;
    g_stop_requested = false;
    g_action = BL_ACT_NONE;
    g_thread_started = false;
    g_phase = OK_BLACKLIST_PHASE_IDLE;
    g_can_restore = false;
    g_save_writable_status = false;
    g_backup_skipped = false;
    g_edited_data = NULL;
    g_edited_len = 0;
    g_edited_have = false;
    g_last_backup[0] = 0;
    g_status_text[0] = 0;
    memset(&g_status, 0, sizeof g_status);
    memset(&g_bcat_save_info, 0, sizeof g_bcat_save_info);
    g_have_bcat_save_info = false;
    g_bcat_save_writable = false;
    g_bcat_service[0] = 0;
    memset(&g_sysdata, 0, sizeof g_sysdata);
    memset(&g_bcat_ipc, 0, sizeof g_bcat_ipc);
    memset(&g_bcat_save, 0, sizeof g_bcat_save);
    bl_log_clear();

    bl_get_fw();
    g_initialized = true;

    if (!bl_ensure_base_dirs())
        bl_log("Can't create %s", OK_BLACKLIST_DIR);
    bl_log("OunceKnife blacklist backend (firmware %u.%u.%u)",
           (unsigned)g_fw_major, (unsigned)g_fw_minor, (unsigned)g_fw_micro);
    bl_scan_sources(true);
    bl_update_idle_status_text();
}

void ok_blacklist_shutdown(void) {
    if (!g_initialized) return;

    bool started = false;
    mutexLock(&g_lock);
    if (g_active) g_stop_requested = true;
    started = g_thread_started;
    mutexUnlock(&g_lock);

    if (started) {
        (void)threadWaitForExit(&g_thread);
        (void)threadClose(&g_thread);
        mutexLock(&g_lock);
        g_thread_started = false;
        mutexUnlock(&g_lock);
    }

    bl_copy_reset(&g_sysdata);
    bl_copy_reset(&g_bcat_ipc);
    bl_copy_reset(&g_bcat_save);
    bl_edited_reset();

    mutexLock(&g_lock);
    g_initialized = false;
    g_active = false;
    g_stop_requested = false;
    g_phase = OK_BLACKLIST_PHASE_IDLE;
    g_can_restore = false;
    g_save_writable_status = false;
    g_backup_skipped = false;
    g_status_text[0] = 0;
    g_last_backup[0] = 0;
    memset(&g_status, 0, sizeof g_status);
    mutexUnlock(&g_lock);
}

void ok_blacklist_refresh(void) {
    if (!g_initialized) return;
    mutexLock(&g_lock);
    bool active = g_active;
    if (!active) g_phase = OK_BLACKLIST_PHASE_IDLE;
    mutexUnlock(&g_lock);
    if (active) return;
    bl_log("Refreshing blacklist sources.");
    bl_scan_sources(true);
    mutexLock(&g_lock);
    g_phase = OK_BLACKLIST_PHASE_IDLE;
    mutexUnlock(&g_lock);
    bl_update_idle_status_text();
}

bool ok_blacklist_status(OkBlacklistStatus *out) {
    if (!out || !g_initialized) return false;
    mutexLock(&g_lock);
    *out = g_status;
    mutexUnlock(&g_lock);
    return true;
}

int ok_blacklist_active_source(void) {
    if (!g_initialized) return 0;
    mutexLock(&g_lock);
    int v = g_active_source;
    mutexUnlock(&g_lock);
    return v;
}

bool ok_blacklist_active_has_version(void) {
    if (!g_initialized) return false;
    mutexLock(&g_lock);
    bool v = g_active_has_version;
    mutexUnlock(&g_lock);
    return v;
}

unsigned long long ok_blacklist_active_version(void) {
    if (!g_initialized) return 0;
    mutexLock(&g_lock);
    unsigned long long v = g_active_version;
    mutexUnlock(&g_lock);
    return v;
}

int ok_blacklist_record_count(void) {
    if (!g_initialized) return 0;
    mutexLock(&g_lock);
    int v = g_record_count;
    mutexUnlock(&g_lock);
    return v;
}

bool ok_blacklist_record(int index, OkBlacklistRecord *out) {
    if (!out || !g_initialized) return false;
    mutexLock(&g_lock);
    bool ok = index >= 0 && index < g_record_count;
    if (ok) *out = g_records[index];
    mutexUnlock(&g_lock);
    return ok;
}

bool ok_blacklist_ready_to_erase(void) {
    if (!g_initialized) return false;
    mutexLock(&g_lock);
    bool ready = g_status.bcat_save_found && g_save_writable_status;
    mutexUnlock(&g_lock);
    return ready;
}

bool ok_blacklist_can_restore(void) {
    if (!g_initialized) return false;
    mutexLock(&g_lock);
    bool can = g_can_restore;
    mutexUnlock(&g_lock);
    return can;
}

bool ok_blacklist_start_erase(void) {
    if (!g_initialized) return false;
    OkBlacklistStatus st;
    bool writable = false;
    bool active = false;
    mutexLock(&g_lock);
    st = g_status;
    writable = g_save_writable_status;
    active = g_active;
    mutexUnlock(&g_lock);
    if (active) return false;
    if (!st.bcat_save_found) {
        bl_log("Erase: BCAT delivery cache save not found.");
        return false;
    }
    if (!writable) {
        bl_log("Erase: BCAT save can't be opened for writing. Reboot and retry.");
        return false;
    }
    if (!st.sysdata_has_version) {
        bl_log("Erase: system data version unknown, can't pick a version above it.");
        return false;
    }
    return bl_start_worker(BL_ACT_ERASE);
}

bool ok_blacklist_start_backup_only(void) {
    if (!g_initialized) return false;
    OkBlacklistStatus st;
    bool active = false;
    mutexLock(&g_lock);
    st = g_status;
    active = g_active;
    mutexUnlock(&g_lock);
    if (active) return false;
    if (!st.bcat_save_found) {
        bl_log("Backup: BCAT delivery cache save not found.");
        return false;
    }
    return bl_start_worker(BL_ACT_BACKUP);
}

bool ok_blacklist_start_restore_latest(void) {
    if (!g_initialized) return false;
    bool can = false;
    bool active = false;
    mutexLock(&g_lock);
    can = g_can_restore;
    active = g_active;
    mutexUnlock(&g_lock);
    if (active) return false;
    if (!can) {
        bl_log("Restore: no backup available.");
        return false;
    }
    return bl_start_worker(BL_ACT_RESTORE);
}

void ok_blacklist_stop(void) {
    if (!g_initialized) return;
    bool was_active = false;
    mutexLock(&g_lock);
    if (g_active) {
        g_stop_requested = true;
        was_active = true;
    }
    mutexUnlock(&g_lock);
    if (was_active) bl_log("Stop requested.");
}

OkBlacklistPhase ok_blacklist_phase(void) {
    if (!g_initialized) return OK_BLACKLIST_PHASE_IDLE;
    mutexLock(&g_lock);
    OkBlacklistPhase p = g_phase;
    mutexUnlock(&g_lock);
    return p;
}

bool ok_blacklist_busy(void) {
    if (!g_initialized) return false;
    mutexLock(&g_lock);
    bool b = g_active;
    mutexUnlock(&g_lock);
    return b;
}

const char *ok_blacklist_status_text(void) {
    return g_status_text;
}

const char *ok_blacklist_log(void) {
    return g_log_flat;
}

const char *ok_blacklist_last_backup(void) {
    return g_last_backup;
}

bool ok_blacklist_last_backup_skipped(void) {
    if (!g_initialized) return false;
    mutexLock(&g_lock);
    bool v = g_backup_skipped;
    mutexUnlock(&g_lock);
    return v;
}
