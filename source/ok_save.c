/*
 * OunceKnife - Feature 2: install an exploit savefile (Minecraft / Seedsow / Civilization VII).
 *
 * Self-contained asynchronous save writer.  The write/verify path is ported
 * from switch2-gamevault by flex36ty (console/source/saves.cpp):
 *   - only writes into a save container the game already has installed
 *   - backs the current save contents up first (read-only mount, SHA-256
 *     readback, manifest + seal + COMPLETE marker)
 *   - re-verifies the live save against that backup before clearing the root
 *   - checks free space, clears, writes the replacement tree, verifies the
 *     whole tree by SHA-256, commits, closes, reopens read-only and verifies
 *     again.
 *
 * No gamevault networking, MTP, SMB or UI code is used here.
 */

#include "ok_save.h"
#include "ok_titles.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------------- */
/* Limits / layout                                                           */
/* ------------------------------------------------------------------------- */

#define OK_SAVE_MAX_ENTRIES   10000
#define OK_SAVE_MAX_DEPTH     32
#define OK_SAVE_MAX_TOTAL     (512ULL * 1024ULL * 1024ULL)
#define OK_SAVE_MAX_TARGETS   32
#define OK_SAVE_CHUNK         (256u * 1024u)
#define OK_SAVE_LOG_SIZE      16384
#define OK_SAVE_STATUS_SIZE   192
#define OK_SAVE_MANIFEST_MAX  (16u * 1024u * 1024u)
#define OK_SAVE_SET_CAP       32768
#define OK_SAVE_STACK_SIZE    0x40000
#define OK_SAVE_THREAD_PRIO   0x2C

#define OK_SAVE_BUILTIN_COUNT 3

static const char *const kGameKeys[OK_SAVE_BUILTIN_COUNT] = {
    "Minecraft", "Seedsow", "Civilization7"
};
static const char *const kGameDisplays[OK_SAVE_BUILTIN_COUNT] = {
    "Minecraft (Bedrock Edition)", "Seedsow Lullaby", "Sid Meier's Civilization VII"
};
/*
 * Built-in title ids (see docs/dev/save.md for sources / confidence):
 *   Minecraft       0100D71004694000  Minecraft (Bedrock Edition, Switch 1/2
 *                                     backwards-compatible title)
 *   Seedsow         010042D022AEA000  Seedsow Lullaby
 *   Civilization7   0100C3601518C000  Sid Meier's Civilization VII
 * title_id.txt / savedata.txt / a title-ID folder overrides any of these.
 */
static const uint64_t kBuiltinTitleIds[OK_SAVE_BUILTIN_COUNT] = {
    0x0100D71004694000ULL,
    0x010042D022AEA000ULL,
    0x0100C3601518C000ULL
};

/* ------------------------------------------------------------------------- */
/* Thread-safe published state                                               */
/* ------------------------------------------------------------------------- */

static Mutex g_mutex;
static Mutex g_pm_mutex;
static bool g_api_ready = false;

static OkSavePhase g_phase = OK_SAVE_PHASE_IDLE;
static bool g_cancel = false;
static int g_step = 0;
static int g_total = 0;
static unsigned long long g_bytes_done = 0;
static unsigned long long g_bytes_total = 0;
static char g_status[OK_SAVE_STATUS_SIZE] = "";
static char g_log[OK_SAVE_LOG_SIZE] = "";
static char g_backup_path[FS_MAX_PATH + 32] = "";
static char g_verify_result[96] = "";

static void api_ensure(void) {
    if (!g_api_ready) {
        mutexInit(&g_mutex);
        mutexInit(&g_pm_mutex);
        g_api_ready = true;
    }
}

static void log_append_locked(const char *text) {
    size_t cur = strlen(g_log);
    size_t add = strlen(text);
    if (add == 0) return;
    if (cur + add >= sizeof(g_log)) {
        size_t room = sizeof(g_log) - 1;
        if (add >= room) {
            memcpy(g_log, text + add - room, room);
            g_log[room] = '\0';
            return;
        }
        size_t need_drop = cur + add - room;
        if (need_drop > cur) need_drop = cur;
        size_t drop = need_drop;
        /* Drop up to the next newline so lines stay whole. */
        const char *nl = (const char *)memchr(g_log + drop, '\n', cur - drop);
        if (nl) drop = (size_t)(nl - g_log) + 1;
        if (drop > cur) drop = cur;
        if (drop > 0) {
            memmove(g_log, g_log + drop, cur - drop + 1);
            cur -= drop;
        }
    }
    memcpy(g_log + cur, text, add);
    g_log[cur + add] = '\0';
}

static void log_line(const char *fmt, ...) {
    char line[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    mutexLock(&g_mutex);
    log_append_locked(line);
    mutexUnlock(&g_mutex);
}

static void set_status(const char *fmt, ...) {
    char text[OK_SAVE_STATUS_SIZE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    mutexLock(&g_mutex);
    snprintf(g_status, sizeof(g_status), "%s", text);
    mutexUnlock(&g_mutex);
}

static void set_phase(OkSavePhase phase) {
    mutexLock(&g_mutex);
    g_phase = phase;
    mutexUnlock(&g_mutex);
}

static void pub_progress(int step, int total,
                         unsigned long long done,
                         unsigned long long total_bytes) {
    mutexLock(&g_mutex);
    g_step = step;
    g_total = total;
    g_bytes_done = done;
    g_bytes_total = total_bytes;
    mutexUnlock(&g_mutex);
}

static void set_backup_path(const char *path) {
    mutexLock(&g_mutex);
    snprintf(g_backup_path, sizeof(g_backup_path), "%s", path ? path : "");
    mutexUnlock(&g_mutex);
}

static void set_verify_result(const char *text) {
    mutexLock(&g_mutex);
    snprintf(g_verify_result, sizeof(g_verify_result), "%s", text ? text : "");
    mutexUnlock(&g_mutex);
}

static bool cancel_requested(void) {
    mutexLock(&g_mutex);
    bool c = g_cancel;
    mutexUnlock(&g_mutex);
    return c;
}

static bool op_fail(const char *fmt, ...) {
    char msg[OK_SAVE_STATUS_SIZE];
    char line[OK_SAVE_STATUS_SIZE + 16];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(line, sizeof(line), "ERROR: %s\n", msg);
    mutexLock(&g_mutex);
    snprintf(g_status, sizeof(g_status), "Error: %s", msg);
    log_append_locked(line);
    mutexUnlock(&g_mutex);
    return false;
}

static bool check_cancel(void) {
    if (!cancel_requested()) return true;
    op_fail("Stopped by user.");
    return false;
}

static bool phase_is_busy(OkSavePhase p) {
    return p == OK_SAVE_PHASE_SCANNING || p == OK_SAVE_PHASE_BACKING_UP ||
           p == OK_SAVE_PHASE_WRITING || p == OK_SAVE_PHASE_VERIFYING;
}

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static char *dup_str(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static bool dir_exists(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    return S_ISDIR(st.st_mode);
}

static bool file_exists(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    return S_ISREG(st.st_mode);
}

/* Port of gamevault safeSaveName(). */
static bool safe_save_name(const char *name) {
    if (!name || !*name) return false;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return false;
    if (strpbrk(name, "/\\:")) return false;
    size_t n = strlen(name);
    if (n > 255) return false;
    if (name[n - 1] == '.' || name[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 32 || c >= 127) return false;
    }
    return true;
}

static bool folded_equal(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
        if (ca != cb) return false;
    }
    return *a == *b;
}

static uint32_t folded_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static uint32_t exact_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

/* Join a directory path ("/" or "/sub" or "" for the SD root) and a name. */
static bool join_save_path(const char *parent, const char *name,
                           char *out, size_t outsz) {
    int n;
    if (parent[0] == '\0' || (parent[0] == '/' && parent[1] == '\0')) {
        n = snprintf(out, outsz, "/%s", name);
    } else {
        n = snprintf(out, outsz, "%s/%s", parent, name);
    }
    return n > 0 && (size_t)n < outsz;
}

static bool join_sd_path(const char *folder, const char *rel,
                         char *out, size_t outsz) {
    int n;
    if (rel[0] == '\0') n = snprintf(out, outsz, "%s", folder);
    else n = snprintf(out, outsz, "%s%s", folder, rel);
    return n > 0 && (size_t)n < outsz;
}

static void hex_encode(const char *src, size_t len, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        out[i * 2] = digits[c >> 4];
        out[i * 2 + 1] = digits[c & 15];
    }
    out[len * 2] = '\0';
}

static void hex_encode_hash(const unsigned char *hash, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = digits[hash[i] >> 4];
        out[i * 2 + 1] = digits[hash[i] & 15];
    }
    out[64] = '\0';
}

static void format_size(unsigned long long bytes, char *out, size_t outsz) {
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        snprintf(out, outsz, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        snprintf(out, outsz, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        snprintf(out, outsz, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(out, outsz, "%llu B", bytes);
    }
}

static bool ascii_ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
        if (ca != cb) return false;
        if (ca == 0) return true;
    }
    return true;
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
        if (ca != cb) return false;
    }
    return *a == *b;
}

/* Root-level metadata files that are never part of the save tree. */
static bool ignored_root_entry(const char *name) {
    if (ascii_ieq(name, "title_id.txt")) return true;
    if (ascii_ieq(name, "save.txt")) return true;
    if (ascii_ieq(name, "savedata.txt")) return true;
    if (ascii_ieq(name, ".nx_save_meta.bin")) return true; /* JKSV metadata */
    size_t n = strlen(name);
    if (n >= 9 && ascii_ieq_n(name, "readme", 6)) {
        const char *suffix = name + n - 3;
        if (ascii_ieq(suffix, ".md")) return true;
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/* Entry lists / path sets                                                   */
/* ------------------------------------------------------------------------- */

typedef struct {
    char *path;
    uint64_t size;
    bool is_dir;
    int depth;
    unsigned char hash[32];
    bool has_hash;
} SaveEntry;

typedef struct {
    SaveEntry *items;
    int count;
    int cap;
    int file_count;
    int dir_count;
    uint64_t total_bytes;
} EntryList;

static void entrylist_init(EntryList *l) {
    memset(l, 0, sizeof(*l));
}

static void entrylist_free(EntryList *l) {
    if (!l) return;
    for (int i = 0; i < l->count; i++) free(l->items[i].path);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static bool entrylist_add(EntryList *l, const char *path, bool is_dir,
                          uint64_t size, int depth) {
    if (l->count >= OK_SAVE_MAX_ENTRIES) return false;
    if (l->count == l->cap) {
        int next = l->cap ? l->cap * 2 : 64;
        SaveEntry *p = (SaveEntry *)realloc(l->items, (size_t)next * sizeof(SaveEntry));
        if (!p) return false;
        l->items = p;
        l->cap = next;
    }
    char *copy = dup_str(path);
    if (!copy) return false;
    SaveEntry *e = &l->items[l->count++];
    memset(e, 0, sizeof(*e));
    e->path = copy;
    e->size = size;
    e->is_dir = is_dir;
    e->depth = depth;
    if (is_dir) l->dir_count++;
    else {
        l->file_count++;
        l->total_bytes += size;
    }
    return true;
}

typedef struct {
    char *path;
    int depth;
} QueueItem;

typedef struct {
    QueueItem *items;
    int count;
    int cap;
} PathQueue;

static void queue_init(PathQueue *q) {
    memset(q, 0, sizeof(*q));
}

static void queue_free(PathQueue *q) {
    if (!q) return;
    for (int i = 0; i < q->count; i++) free(q->items[i].path);
    free(q->items);
    memset(q, 0, sizeof(*q));
}

static bool queue_push(PathQueue *q, const char *path, int depth) {
    if (q->count == q->cap) {
        int next = q->cap ? q->cap * 2 : 32;
        QueueItem *p = (QueueItem *)realloc(q->items, (size_t)next * sizeof(QueueItem));
        if (!p) return false;
        q->items = p;
        q->cap = next;
    }
    char *copy = dup_str(path);
    if (!copy) return false;
    q->items[q->count].path = copy;
    q->items[q->count].depth = depth;
    q->count++;
    return true;
}

/* Case-folded path uniqueness set (slots store entry index + 1). */
static bool pathset_contains(const int *slots, const EntryList *list, const char *path) {
    uint32_t h = folded_hash(path);
    size_t at = (size_t)h & (OK_SAVE_SET_CAP - 1);
    while (slots[at]) {
        int idx = slots[at] - 1;
        if (idx >= 0 && idx < list->count && folded_equal(list->items[idx].path, path))
            return true;
        at = (at + 1) & (OK_SAVE_SET_CAP - 1);
    }
    return false;
}

static void pathset_insert(int *slots, const EntryList *list, int entry_index) {
    uint32_t h = folded_hash(list->items[entry_index].path);
    size_t at = (size_t)h & (OK_SAVE_SET_CAP - 1);
    while (slots[at]) at = (at + 1) & (OK_SAVE_SET_CAP - 1);
    slots[at] = entry_index + 1;
}

/* Exact-path map used by verify_live. */
static int exact_lookup(const int *slots, const EntryList *list, const char *path) {
    uint32_t h = exact_hash(path);
    size_t at = (size_t)h & (OK_SAVE_SET_CAP - 1);
    while (slots[at]) {
        int idx = slots[at] - 1;
        if (idx >= 0 && idx < list->count && strcmp(list->items[idx].path, path) == 0)
            return idx;
        at = (at + 1) & (OK_SAVE_SET_CAP - 1);
    }
    return -1;
}

static void exact_insert(int *slots, const EntryList *list, int entry_index) {
    uint32_t h = exact_hash(list->items[entry_index].path);
    size_t at = (size_t)h & (OK_SAVE_SET_CAP - 1);
    while (slots[at]) at = (at + 1) & (OK_SAVE_SET_CAP - 1);
    slots[at] = entry_index + 1;
}

/* ------------------------------------------------------------------------- */
/* Game / target state                                                       */
/* ------------------------------------------------------------------------- */

typedef struct {
    FsSaveDataInfo info;
    FsSaveDataAttribute attr;
    uint64_t bytes;
    int user_order;
    char user_name[64];
    char label[96];
} SaveTarget;

typedef struct {
    char name[128];           /* package folder basename ("" for flat game folder) */
    char rel_path[FS_MAX_PATH]; /* path relative to Save/, e.g. Game/TitleID/SaveName */
    char title_folder_id[20]; /* 16-hex grouping folder title ID, or "" */
    char folder[FS_MAX_PATH]; /* full SD path of the package metadata folder */
    char source_folder[FS_MAX_PATH]; /* actual save tree root (may be .../save-.../files) */
    char label[128];          /* savedata.txt/save.txt name, else inferred title/folder */
    char description[160];    /* optional savedata.txt description */
    char game_display[128];   /* inferred/title-DB display name for this package */
    char group_key[64];       /* stable key of the group this package belongs to */
    bool has_label_file;
    bool has_override_file;   /* explicit title_id.txt / savedata title_id was used */
    bool title_overridden;    /* explicit, folder-extracted or alias-inferred title id */
    bool title_valid;
    uint64_t title_id;
    bool has_savedata_title_id;
    bool savedata_title_valid;
    uint64_t savedata_title_id;
    bool scan_valid;
    int file_count;
    int dir_count;
    uint64_t byte_count;
    char scan_error[160];
} SavePackage;

typedef struct {
    char key[64];             /* stable group key */
    char display[128];        /* group/game display name */
    char folder_name[128];    /* actual folder basename used for the group */
    char folder[FS_MAX_PATH];
    bool folder_exists;
    char source_folder[FS_MAX_PATH]; /* selected package folder (or game folder) */
    bool scan_valid;
    int file_count;
    int dir_count;
    uint64_t byte_count;
    char scan_error[160];

    SavePackage packages[OK_SAVE_MAX_PACKAGES];
    int package_count;
    int package_sel;

    bool has_override_file;
    bool title_overridden;
    bool title_valid;
    uint64_t title_id;

    SaveTarget targets[OK_SAVE_MAX_TARGETS];
    int target_count;
    int target_sel;
    uint64_t selected_id;
    char enum_error[96];
} GameState;

static GameState g_games[OK_SAVE_MAX_GAMES];
static int g_game_count = 0;
static int g_selected_game = 0;

static const char *const kGameFolderAliases[OK_SAVE_BUILTIN_COUNT][5] = {
    {"Minecraft", "Minecraft (Bedrock Edition)", "Minecraft Bedrock Edition", NULL, NULL},
    {"Seedsow", "Seedsow Lullaby Demo", "Seedsow Lullaby", "Seedsow Demo", NULL},
    {"Civilization7", "Civ7", "Civilization VII", "Sid Meier's Civilization VII", NULL},
};

static bool dir_has_subdir(const char *path) {
    DIR *d = opendir(path);
    if (!d) return false;
    bool has = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char full[FS_MAX_PATH];
        if (snprintf(full, sizeof(full), "%s/%s", path, de->d_name) >= (int)sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            has = true;
            break;
        }
    }
    closedir(d);
    return has;
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool parse_title_id_buf(const char *buf, size_t n, uint64_t *out) {
    size_t pos = 0;
    if (n >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        pos = 3;
    }
    while (pos < n && isspace((unsigned char)buf[pos])) pos++;
    if (pos + 1 < n && buf[pos] == '0' && (buf[pos + 1] == 'x' || buf[pos + 1] == 'X'))
        pos += 2;
    uint64_t value = 0;
    int digits = 0;
    while (pos < n && isxdigit((unsigned char)buf[pos])) {
        int c = (unsigned char)buf[pos];
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else v = c - 'A' + 10;
        if (digits >= 16) break;
        value = (value << 4) | (uint64_t)v;
        digits++;
        pos++;
    }
    while (pos < n && isspace((unsigned char)buf[pos])) pos++;
    bool valid = digits > 0 && pos == n && value != 0 && (value & 0xFFFULL) == 0;
    if (valid && out) *out = value;
    return valid;
}

/* Extract a 16-hex title ID token from a folder name. The token may be the
 * whole name ("0100D71004694000"), prefixed ("0x0100...") or followed by
 * arbitrary text ("0100D71004694000-Minecraft"). The suffix after the ID is
 * returned trimmed when requested. */
static bool parse_title_id_from_name(const char *name, uint64_t *out,
                                     char *out_suffix, size_t suffix_sz) {
    if (out_suffix && suffix_sz) out_suffix[0] = '\0';
    if (!name) return false;
    const char *p = name;
    while (*p) {
        if (!isxdigit((unsigned char)*p)) {
            p++;
            continue;
        }
        const char *start = p;
        while (isxdigit((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (len != 16) continue;
        uint64_t value = 0;
        for (size_t i = 0; i < 16; i++) {
            int c = (unsigned char)start[i];
            int v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else v = c - 'A' + 10;
            value = (value << 4) | (uint64_t)v;
        }
        if (value == 0 || (value & 0xFFFULL) != 0) continue;
        if (out) *out = value;
        if (out_suffix && suffix_sz) {
            const char *q = p;
            while (*q && (*q == '-' || *q == '_' || *q == ' ' || *q == '.' || *q == ':'))
                q++;
            size_t end = strlen(q);
            while (end > 0 && isspace((unsigned char)q[end - 1])) end--;
            if (end >= suffix_sz) end = suffix_sz - 1;
            memcpy(out_suffix, q, end);
            out_suffix[end] = '\0';
        }
        return true;
    }
    return false;
}

static bool is_title_id_folder_name(const char *nm) {
    uint64_t id = 0;
    return parse_title_id_from_name(nm, &id, NULL, 0);
}

static int builtin_index_for_title_id(uint64_t id) {
    for (int i = 0; i < OK_SAVE_BUILTIN_COUNT; i++)
        if (kBuiltinTitleIds[i] == id) return i;
    return -1;
}

static int builtin_index_for_folder_name(const char *name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < OK_SAVE_BUILTIN_COUNT; i++) {
        for (int a = 0; a < 5; a++) {
            const char *alias = kGameFolderAliases[i][a];
            if (!alias) break;
            if (ascii_ieq(alias, name)) return i;
        }
    }
    return -1;
}

/* Stable key for a group without a title ID (folder-derived). */
static void make_safe_group_key(const char *src, char *out, size_t outsz) {
    size_t n = 0;
    if (outsz == 0) return;
    for (const char *p = src ? src : ""; *p && n + 1 < outsz; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')
            out[n++] = (char)c;
        else if (n > 0 && out[n - 1] != '_')
            out[n++] = '_';
    }
    while (n > 0 && out[n - 1] == '_') n--;
    if (n == 0) {
        const char *fallback = "Save";
        while (*fallback && n + 1 < outsz) out[n++] = *fallback++;
    }
    out[n] = '\0';
}

static void resolve_game_folder(int index) {
    GameState *g = &g_games[index];
    g->folder[0] = '\0';
    char first_existing[FS_MAX_PATH] = {0};
    for (int i = 0; i < 5; i++) {
        const char *alias = kGameFolderAliases[index][i];
        if (!alias) break;
        char cand[FS_MAX_PATH];
        if (snprintf(cand, sizeof(cand), "%s/%s", OK_SAVE_DIR, alias) >= (int)sizeof(cand)) continue;
        if (!dir_exists(cand)) continue;
        if (!first_existing[0]) snprintf(first_existing, sizeof(first_existing), "%s", cand);
        if (dir_has_subdir(cand)) {
            snprintf(g->folder, sizeof(g->folder), "%s", cand);
            break;
        }
    }
    if (!g->folder[0] && first_existing[0])
        snprintf(g->folder, sizeof(g->folder), "%s", first_existing);
    if (!g->folder[0])
        snprintf(g->folder, sizeof(g->folder), "%s/%s", OK_SAVE_DIR, kGameKeys[index]);
    g->folder_exists = dir_exists(g->folder);
    snprintf(g->folder_name, sizeof(g->folder_name), "%s", path_basename(g->folder));
}

static void init_game_groups(void) {
    memset(g_games, 0, sizeof(g_games));
    g_selected_game = 0;
    g_game_count = OK_SAVE_BUILTIN_COUNT;
    for (int i = 0; i < OK_SAVE_BUILTIN_COUNT; i++) {
        GameState *g = &g_games[i];
        snprintf(g->key, sizeof(g->key), "%s", kGameKeys[i]);
        snprintf(g->display, sizeof(g->display), "%s", kGameDisplays[i]);
        resolve_game_folder(i);
    }
}

static int find_group_by_key(const char *key) {
    if (!key || !key[0]) return -1;
    for (int i = 0; i < g_game_count; i++) {
        if (strcmp(g_games[i].key, key) == 0) return i;
    }
    return -1;
}

static int append_dynamic_group(const char *key, const char *display,
                                const char *folder_name, const char *folder) {
    if (g_game_count >= OK_SAVE_MAX_GAMES) return -1;
    int idx = g_game_count++;
    GameState *g = &g_games[idx];
    memset(g, 0, sizeof(*g));
    snprintf(g->key, sizeof(g->key), "%s", key ? key : "");
    snprintf(g->display, sizeof(g->display), "%s", display ? display : "");
    snprintf(g->folder_name, sizeof(g->folder_name), "%s", folder_name ? folder_name : "");
    if (folder) snprintf(g->folder, sizeof(g->folder), "%s", folder);
    g->folder_exists = folder && folder[0] ? dir_exists(folder) : false;
    g->package_sel = 0;
    g->target_sel = -1;
    return idx;
}

static bool read_title_id_file(const char *path, uint64_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char buf[128];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    bool too_long = fgetc(f) != EOF;
    bool read_err = ferror(f) != 0;
    fclose(f);
    if (read_err || too_long || n == 0) return false;
    buf[n] = '\0';
    return parse_title_id_buf(buf, n, out);
}

static void load_title_override(int index) {
    GameState *g = &g_games[index];
    const SavePackage *p = NULL;
    if (g->package_count > 0 && g->package_sel >= 0 && g->package_sel < g->package_count)
        p = &g->packages[g->package_sel];
    if (p) {
        g->has_override_file = p->has_override_file;
        g->title_overridden = p->title_overridden;
        g->title_valid = p->title_valid;
        g->title_id = p->title_id;
        return;
    }
    g->has_override_file = false;
    g->title_overridden = false;
    if (index >= 0 && index < OK_SAVE_BUILTIN_COUNT) {
        g->title_valid = true;
        g->title_id = kBuiltinTitleIds[index];
    } else {
        g->title_valid = false;
        g->title_id = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* pmdmnt game-closed check (ported from gamevault closed())                 */
/* ------------------------------------------------------------------------- */

/* Returns true when the title is proven closed. */
static bool title_is_closed(uint64_t title) {
    if (title == 0) return false;
    mutexLock(&g_pm_mutex);
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) {
        mutexUnlock(&g_pm_mutex);
        return false;
    }
    u64 pid = 0;
    Result query = pmdmntGetProcessId(&pid, title);
    pmdmntExit();
    mutexUnlock(&g_pm_mutex);
    return query == MAKERESULT(15, 1);
}

static bool title_is_running_unknown(uint64_t title) {
    return !title_is_closed(title);
}

/* ------------------------------------------------------------------------- */
/* Source folder scanning (SD card tree)                                     */
/* ------------------------------------------------------------------------- */

typedef struct {
    char *name;
    bool is_dir;
    uint64_t size;
} Child;

typedef struct {
    Child *items;
    int count;
    int cap;
} ChildList;

static void childlist_free(ChildList *cl) {
    if (!cl) return;
    for (int i = 0; i < cl->count; i++) free(cl->items[i].name);
    free(cl->items);
    memset(cl, 0, sizeof(*cl));
}

static bool childlist_add(ChildList *cl, const char *name) {
    if (cl->count == cl->cap) {
        int next = cl->cap ? cl->cap * 2 : 32;
        Child *p = (Child *)realloc(cl->items, (size_t)next * sizeof(Child));
        if (!p) return false;
        cl->items = p;
        cl->cap = next;
    }
    char *copy = dup_str(name);
    if (!copy) return false;
    cl->items[cl->count].name = copy;
    cl->items[cl->count].is_dir = false;
    cl->items[cl->count].size = 0;
    cl->count++;
    return true;
}

static int child_cmp(const void *a, const void *b) {
    const Child *ca = (const Child *)a;
    const Child *cb = (const Child *)b;
    return strcmp(ca->name, cb->name);
}

/*
 * Validate and enumerate a game source folder.  Paths are relative to the save
 * root and start with '/'.  Root-level title_id.txt and README*.md are ignored.
 */
static bool scan_source_tree(const char *folder, EntryList *out,
                             char *errbuf, size_t errsz) {
    entrylist_init(out);
    if (errbuf && errsz) errbuf[0] = '\0';
    int *slots = (int *)calloc(OK_SAVE_SET_CAP, sizeof(int));
    if (!slots) {
        snprintf(errbuf, errsz, "Out of memory");
        return false;
    }
    PathQueue q;
    queue_init(&q);
    bool ok = false;
    if (!queue_push(&q, "", 0)) {
        snprintf(errbuf, errsz, "Out of memory");
        goto out;
    }
    for (int qi = 0; qi < q.count; qi++) {
        const char *cur = q.items[qi].path;
        int cur_depth = q.items[qi].depth;
        char sddir[FS_MAX_PATH];
        if (!join_sd_path(folder, cur, sddir, sizeof(sddir))) {
            snprintf(errbuf, errsz, "Source path too long");
            goto out;
        }
        DIR *d = opendir(sddir);
        if (!d) {
            snprintf(errbuf, errsz, "Cannot open folder %.90s", cur[0] ? cur : "/");
            goto out;
        }
        ChildList cl;
        memset(&cl, 0, sizeof(cl));
        for (;;) {
            struct dirent *de = readdir(d);
            if (!de) break;
            const char *name = de->d_name;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            if (cur_depth == 0 && ignored_root_entry(name)) continue;
            if (!childlist_add(&cl, name)) {
                closedir(d);
                childlist_free(&cl);
                snprintf(errbuf, errsz, "Out of memory");
                goto out;
            }
        }
        closedir(d);
        qsort(cl.items, (size_t)cl.count, sizeof(Child), child_cmp);
        for (int ci = 0; ci < cl.count; ci++) {
            const char *name = cl.items[ci].name;
            if (!safe_save_name(name)) {
                snprintf(errbuf, errsz, "Invalid name: %.90s", name);
                childlist_free(&cl);
                goto out;
            }
            char rel[FS_MAX_PATH];
            if (!join_save_path(cur, name, rel, sizeof(rel)) ||
                strlen(rel) >= FS_MAX_PATH) {
                snprintf(errbuf, errsz, "Path too long: %.80s", name);
                childlist_free(&cl);
                goto out;
            }
            int depth = cur_depth + 1;
            if (depth > OK_SAVE_MAX_DEPTH) {
                snprintf(errbuf, errsz, "Folder nesting deeper than %d: %.80s",
                         OK_SAVE_MAX_DEPTH, name);
                childlist_free(&cl);
                goto out;
            }
            char full[FS_MAX_PATH];
            if (!join_sd_path(folder, rel, full, sizeof(full))) {
                snprintf(errbuf, errsz, "Path too long: %.80s", rel);
                childlist_free(&cl);
                goto out;
            }
            struct stat st;
            if (lstat(full, &st) != 0) {
                snprintf(errbuf, errsz, "Cannot inspect: %.90s", rel);
                childlist_free(&cl);
                goto out;
            }
            bool is_dir = S_ISDIR(st.st_mode) != 0;
            if (!is_dir && !S_ISREG(st.st_mode)) {
                snprintf(errbuf, errsz, "Unsupported entry type: %.80s", rel);
                childlist_free(&cl);
                goto out;
            }
            uint64_t fsize = 0;
            if (!is_dir) {
                if (st.st_size < 0) {
                    snprintf(errbuf, errsz, "Invalid file size: %.80s", rel);
                    childlist_free(&cl);
                    goto out;
                }
                fsize = (uint64_t)st.st_size;
                if (fsize > OK_SAVE_MAX_TOTAL - out->total_bytes) {
                    snprintf(errbuf, errsz, "Save tree exceeds 512 MiB limit");
                    childlist_free(&cl);
                    goto out;
                }
            }
            if (out->count >= OK_SAVE_MAX_ENTRIES) {
                snprintf(errbuf, errsz, "More than %d entries", OK_SAVE_MAX_ENTRIES);
                childlist_free(&cl);
                goto out;
            }
            if (pathset_contains(slots, out, rel)) {
                snprintf(errbuf, errsz, "Duplicate/case-colliding path: %.80s", rel);
                childlist_free(&cl);
                goto out;
            }
            int new_index = out->count;
            if (!entrylist_add(out, rel, is_dir, fsize, depth)) {
                snprintf(errbuf, errsz, "Out of memory or entry limit");
                childlist_free(&cl);
                goto out;
            }
            pathset_insert(slots, out, new_index);
            if (is_dir) {
                if (!queue_push(&q, rel, depth)) {
                    snprintf(errbuf, errsz, "Out of memory");
                    childlist_free(&cl);
                    goto out;
                }
            }
        }
        childlist_free(&cl);
    }
    ok = true;
out:
    queue_free(&q);
    free(slots);
    if (!ok) entrylist_free(out);
    return ok;
}

static bool hash_source_files(const char *folder, EntryList *list, unsigned char *buf) {
    pub_progress(0, list->count, 0, list->total_bytes);
    int done = 0;
    unsigned long long bytes = 0;
    for (int i = 0; i < list->count; i++) {
        SaveEntry *e = &list->items[i];
        if (!e->is_dir) {
            char path[FS_MAX_PATH];
            if (!join_sd_path(folder, e->path, path, sizeof(path))) {
                op_fail("Source path too long");
                return false;
            }
            FILE *f = fopen(path, "rb");
            if (!f) {
                op_fail("Cannot open source file %.90s", e->path);
                return false;
            }
            Sha256Context h;
            sha256ContextCreate(&h);
            uint64_t remaining = e->size;
            bool ok = true;
            while (remaining > 0) {
                if (!check_cancel()) { ok = false; break; }
                size_t amount = remaining > OK_SAVE_CHUNK ? OK_SAVE_CHUNK : (size_t)remaining;
                if (fread(buf, 1, amount, f) != amount) {
                    op_fail("Source file changed or short read: %.90s", e->path);
                    ok = false;
                    break;
                }
                sha256ContextUpdate(&h, buf, amount);
                remaining -= amount;
                bytes += amount;
                pub_progress(i, list->count, bytes, list->total_bytes);
            }
            if (ok && (fgetc(f) != EOF || ferror(f))) {
                op_fail("Source file changed size: %.90s", e->path);
                ok = false;
            }
            fclose(f);
            if (!ok) return false;
            sha256ContextGetHash(&h, e->hash);
            e->has_hash = true;
        }
        done = i + 1;
        pub_progress(done, list->count, bytes, list->total_bytes);
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* Existing save enumeration                                                 */
/* ------------------------------------------------------------------------- */

static void fill_attr_from_info(const FsSaveDataInfo *info, FsSaveDataAttribute *attr) {
    memset(attr, 0, sizeof(*attr));
    attr->application_id = info->application_id;
    attr->uid = info->uid;
    attr->system_save_data_id = info->system_save_data_id;
    attr->save_data_type = info->save_data_type;
    attr->save_data_rank = info->save_data_rank;
    attr->save_data_index = info->save_data_index;
}

/* Best-effort total used bytes of a mounted save (for target labels). */
static bool fs_tree_size(FsFileSystem *fs, uint64_t *out_bytes,
                         int *out_files, int *out_dirs) {
    PathQueue q;
    queue_init(&q);
    uint64_t total = 0;
    int files = 0, dirs = 0;
    bool ok = true;
    if (!queue_push(&q, "/", 0)) {
        queue_free(&q);
        return false;
    }
    for (int qi = 0; qi < q.count && ok; qi++) {
        if (q.items[qi].depth > 64 || q.count > 100000) { ok = false; break; }
        FsDir d;
        Result rc = fsFsOpenDirectory(fs, q.items[qi].path,
                                      FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d);
        if (R_FAILED(rc)) { ok = false; break; }
        for (;;) {
            FsDirectoryEntry rows[16];
            memset(rows, 0, sizeof(rows));
            s64 n = 0;
            rc = fsDirRead(&d, &n, 16, rows);
            if (R_FAILED(rc) || n < 0 || n > 16) { ok = false; break; }
            if (n == 0) break;
            for (s64 i = 0; i < n; i++) {
                const char *name = rows[i].name;
                if (!memchr(name, 0, sizeof(rows[i].name))) { ok = false; break; }
                if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
                char path[FS_MAX_PATH];
                if (!join_save_path(q.items[qi].path, name, path, sizeof(path))) { ok = false; break; }
                if (rows[i].type == FsDirEntryType_Dir) {
                    dirs++;
                    if (q.items[qi].depth >= 64 || !queue_push(&q, path, q.items[qi].depth + 1)) {
                        ok = false;
                        break;
                    }
                } else if (rows[i].type == FsDirEntryType_File) {
                    if (rows[i].file_size < 0) { ok = false; break; }
                    files++;
                    total += (uint64_t)rows[i].file_size;
                } else {
                    ok = false;
                    break;
                }
            }
            if (!ok) break;
        }
        fsDirClose(&d);
    }
    queue_free(&q);
    if (ok) {
        if (out_bytes) *out_bytes = total;
        if (out_files) *out_files = files;
        if (out_dirs) *out_dirs = dirs;
    }
    return ok;
}

typedef struct {
    AccountUid uid;
    char name[64];
    int order;
} SaveUser;

static SaveUser g_save_users[ACC_USER_LIST_SIZE];
static int g_save_user_count = 0;

static bool save_uid_equal(const AccountUid *a, const AccountUid *b) {
    return a && b && a->uid[0] == b->uid[0] && a->uid[1] == b->uid[1];
}

static void copy_profile_nickname(char *dst, size_t dstsz,
                                  const char *src, size_t srclen) {
    if (!dst || dstsz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t n = 0;
    for (size_t i = 0; i < srclen && src[i] && n + 1 < dstsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 32) c = ' ';
        dst[n++] = (char)c;
    }
    while (n > 0 && dst[n - 1] == ' ') n--;
    dst[n] = '\0';
}

/* Resolve console user IDs to profile nicknames for target labels. Failure is
 * non-fatal: targets still appear using their user ID / save identity. */
static void refresh_save_users(void) {
    memset(g_save_users, 0, sizeof(g_save_users));
    g_save_user_count = 0;
    Result rc = accountInitialize(AccountServiceType_Application);
    if (R_FAILED(rc)) rc = accountInitialize(AccountServiceType_System);
    if (R_FAILED(rc)) return;

    AccountUid uids[ACC_USER_LIST_SIZE];
    memset(uids, 0, sizeof(uids));
    s32 total = 0;
    rc = accountListAllUsers(uids, ACC_USER_LIST_SIZE, &total);
    if (R_SUCCEEDED(rc)) {
        int count = (int)total;
        if (count > ACC_USER_LIST_SIZE) count = ACC_USER_LIST_SIZE;
        if (count < 0) count = 0;
        for (int i = 0; i < count && g_save_user_count < ACC_USER_LIST_SIZE; i++) {
            if (!accountUidIsValid(&uids[i])) continue;
            SaveUser *u = &g_save_users[g_save_user_count];
            u->uid = uids[i];
            u->order = g_save_user_count;
            AccountProfile prof;
            memset(&prof, 0, sizeof(prof));
            if (R_SUCCEEDED(accountGetProfile(&prof, uids[i]))) {
                AccountProfileBase base;
                memset(&base, 0, sizeof(base));
                if (R_SUCCEEDED(accountProfileGet(&prof, NULL, &base))) {
                    copy_profile_nickname(u->name, sizeof(u->name),
                                          base.nickname, sizeof(base.nickname));
                }
                accountProfileClose(&prof);
            }
            if (!u->name[0])
                snprintf(u->name, sizeof(u->name), "User %d", g_save_user_count + 1);
            g_save_user_count++;
        }
    }
    accountExit();
}

static const SaveUser *find_save_user(const AccountUid *uid) {
    if (!uid || !accountUidIsValid(uid)) return NULL;
    for (int i = 0; i < g_save_user_count; i++) {
        if (save_uid_equal(&g_save_users[i].uid, uid)) return &g_save_users[i];
    }
    return NULL;
}

static int target_cmp(const void *a, const void *b) {
    const SaveTarget *ta = (const SaveTarget *)a;
    const SaveTarget *tb = (const SaveTarget *)b;
    if (ta->user_order < tb->user_order) return -1;
    if (ta->user_order > tb->user_order) return 1;
    if (ta->info.save_data_id < tb->info.save_data_id) return -1;
    if (ta->info.save_data_id > tb->info.save_data_id) return 1;
    return 0;
}

static void refresh_targets(void) {
    refresh_save_users();
    for (int i = 0; i < g_game_count; i++) {
        g_games[i].target_count = 0;
        g_games[i].enum_error[0] = '\0';
    }

    bool enum_failed = false;
    bool ended = false;
    FsSaveDataInfoReader reader;
    Result rc = fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User);
    if (R_FAILED(rc)) {
        enum_failed = true;
    } else {
        for (unsigned page = 0; page < 4096; page++) {
            FsSaveDataInfo rows[16];
            memset(rows, 0, sizeof(rows));
            s64 n = 0;
            rc = fsSaveDataInfoReaderRead(&reader, rows, 16, &n);
            if (R_FAILED(rc) || n < 0 || n > 16) {
                enum_failed = true;
                break;
            }
            for (s64 r = 0; r < n; r++) {
                const FsSaveDataInfo *row = &rows[r];
                if (row->save_data_space_id != FsSaveDataSpaceId_User) continue;
                if (row->save_data_rank != FsSaveDataRank_Primary) continue;
                if (row->save_data_type != FsSaveDataType_Account &&
                    row->save_data_type != FsSaveDataType_Device) continue;
                if (row->system_save_data_id != 0) continue;
                for (int gi = 0; gi < g_game_count; gi++) {
                    GameState *g = &g_games[gi];
                    if (!g->title_valid || row->application_id != g->title_id) continue;
                    if (g->target_count >= OK_SAVE_MAX_TARGETS) continue;
                    SaveTarget *t = &g->targets[g->target_count];
                    memset(t, 0, sizeof(*t));
                    t->info = *row;
                    fill_attr_from_info(row, &t->attr);
                    if (row->save_data_type == FsSaveDataType_Account) {
                        const SaveUser *u = find_save_user(&row->uid);
                        if (u) {
                            t->user_order = u->order;
                            snprintf(t->user_name, sizeof(t->user_name), "%s", u->name);
                        } else if (accountUidIsValid(&row->uid)) {
                            t->user_order = 900;
                            snprintf(t->user_name, sizeof(t->user_name),
                                     "User %016llX",
                                     (unsigned long long)row->uid.uid[0]);
                        } else {
                            t->user_order = 950;
                            snprintf(t->user_name, sizeof(t->user_name), "Account save");
                        }
                    } else {
                        t->user_order = 1000;
                        snprintf(t->user_name, sizeof(t->user_name), "Device save");
                    }
                    g->target_count++;
                }
            }
            if (n < 16) {
                ended = true;
                break;
            }
        }
        fsSaveDataInfoReaderClose(&reader);
    }
    if (!ended) enum_failed = true;
    if (enum_failed) {
        for (int gi = 0; gi < g_game_count; gi++) {
            g_games[gi].target_count = 0;
            snprintf(g_games[gi].enum_error, sizeof(g_games[gi].enum_error),
                     "Save list unavailable");
        }
    }

    for (int gi = 0; gi < g_game_count; gi++) {
        GameState *g = &g_games[gi];
        if (g->target_count > 1) {
            qsort(g->targets, (size_t)g->target_count, sizeof(SaveTarget), target_cmp);
        }
        int kept = 0;
        for (int i = 0; i < g->target_count; i++) {
            SaveTarget t = g->targets[i];
            FsFileSystem fs;
            memset(&fs, 0, sizeof(fs));
            Result mrc = fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &t.attr);
            if (R_FAILED(mrc)) {
                if (g->enum_error[0] == '\0')
                    snprintf(g->enum_error, sizeof(g->enum_error),
                             "Installed save could not be opened");
                continue;
            }
            uint64_t bytes = 0;
            int files = 0, dirs = 0;
            if (!fs_tree_size(&fs, &bytes, &files, &dirs)) bytes = 0;
            fsFsClose(&fs);
            t.bytes = bytes;
            char sizebuf[24];
            format_size(bytes, sizebuf, sizeof(sizebuf));
            if (t.info.save_data_type == FsSaveDataType_Account &&
                accountUidIsValid(&t.info.uid))
                snprintf(t.label, sizeof(t.label), "%s - %s", t.user_name, sizebuf);
            else
                snprintf(t.label, sizeof(t.label), "Device save - %s", sizebuf);
            g->targets[kept++] = t;
        }
        g->target_count = kept;
        g->target_sel = -1;
        if (kept > 0) {
            int pick = 0;
            if (g->selected_id != 0) {
                for (int i = 0; i < kept; i++) {
                    if (g->targets[i].info.save_data_id == g->selected_id) {
                        pick = i;
                        break;
                    }
                }
            }
            g->target_sel = pick;
            g->selected_id = g->targets[pick].info.save_data_id;
        }
    }
}

static void copy_trimmed_range(char *dst, size_t dstsz, const char *src, size_t len) {
    if (!dst || dstsz == 0) return;
    size_t end = len;
    while (end > 0 && isspace((unsigned char)src[end - 1])) end--;
    size_t start = 0;
    while (start < end && isspace((unsigned char)src[start])) start++;
    size_t n = end - start;
    if (n >= dstsz) n = dstsz - 1;
    memcpy(dst, src + start, n);
    dst[n] = '\0';
}

/* Optional <package>/savedata.txt:
 *   name = My Save            (aliases: title, label; plain first line also works)
 *   description = ...         (aliases: note, notes)
 *   title_id = 010042D022AEA000
 * '#' and ';' lines are comments. */
static bool read_package_savedata(SavePackage *p) {
    p->description[0] = '\0';
    p->has_savedata_title_id = false;
    p->savedata_title_valid = false;
    p->savedata_title_id = 0;
    if (!p || p->folder[0] == '\0') return false;
    char path[FS_MAX_PATH];
    if (!join_sd_path(p->folder, "/savedata.txt", path, sizeof(path))) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    bool has_label = false;
    size_t pos = 0;
    if (n >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) pos = 3;
    while (pos < n) {
        size_t start = pos;
        while (pos < n && buf[pos] != '\n' && buf[pos] != '\r') pos++;
        size_t end = pos;
        while (pos < n && (buf[pos] == '\n' || buf[pos] == '\r')) pos++;
        while (start < end && isspace((unsigned char)buf[start])) start++;
        while (end > start && isspace((unsigned char)buf[end - 1])) end--;
        if (end <= start) continue;
        if (buf[start] == '#' || buf[start] == ';') continue;

        size_t eq = start;
        while (eq < end && buf[eq] != '=') eq++;
        if (eq < end) {
            char key[40];
            size_t klen = eq - start;
            if (klen >= sizeof(key)) klen = sizeof(key) - 1;
            for (size_t i = 0; i < klen; i++)
                key[i] = (char)tolower((unsigned char)buf[start + i]);
            while (klen > 0 && isspace((unsigned char)key[klen - 1])) klen--;
            key[klen] = '\0';

            char val[256];
            copy_trimmed_range(val, sizeof(val), buf + eq + 1, end - (eq + 1));
            if (!strcmp(key, "name") || !strcmp(key, "title") || !strcmp(key, "label")) {
                if (!has_label && val[0]) {
                    snprintf(p->label, sizeof(p->label), "%.127s", val);
                    has_label = true;
                }
            } else if (!strcmp(key, "description") || !strcmp(key, "note") ||
                       !strcmp(key, "notes")) {
                snprintf(p->description, sizeof(p->description), "%.159s", val);
            } else if (!strcmp(key, "title_id") || !strcmp(key, "titleid") ||
                       !strcmp(key, "title-id") || !strcmp(key, "id")) {
                p->has_savedata_title_id = true;
                p->savedata_title_valid =
                    parse_title_id_buf(val, strlen(val), &p->savedata_title_id);
            }
        } else if (!has_label) {
            copy_trimmed_range(p->label, sizeof(p->label), buf + start, end - start);
            has_label = p->label[0] != '\0';
        }
    }
    return has_label;
}

/* First non-empty line of <folder>/save.txt (legacy) = display label. */
static bool read_package_label(const char *folder, char *out, size_t outsz) {
    if (!folder || !out || outsz < 2) return false;
    char path[FS_MAX_PATH];
    if (!join_sd_path(folder, "/save.txt", path, sizeof(path))) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    size_t pos = 0;
    if (n >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) pos = 3;
    while (pos < n) {
        size_t start = pos;
        while (pos < n && buf[pos] != '\n' && buf[pos] != '\r') pos++;
        size_t end = pos;
        while (pos < n && (buf[pos] == '\n' || buf[pos] == '\r')) pos++;
        while (start < end && isspace((unsigned char)buf[start])) start++;
        while (end > start && isspace((unsigned char)buf[end - 1])) end--;
        if (end > start) {
            size_t len = end - start;
            if (len >= outsz) len = outsz - 1;
            memcpy(out, buf + start, len);
            out[len] = 0;
            return true;
        }
    }
    return false;
}

/* Find the actual save tree inside a package:
 *   <pkg>/save-<id>/files/   (legacy gamevault export)
 *   <pkg>/files/             (gamevault export with a files/ folder next to manifest/seal)
 *   <pkg>/...                (direct raw save-container tree) */
static bool find_package_bundle_source(const char *folder, char *out, size_t outsz) {
    if (!folder || !folder[0]) return false;
    DIR *d = opendir(folder);
    if (d) {
        char best[260] = {0};
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            const char *nm = de->d_name;
            if (nm[0] == '.' || strncmp(nm, "save-", 5) != 0) continue;
            if (strlen(nm) >= sizeof(best)) continue;
            char files[FS_MAX_PATH];
            if (snprintf(files, sizeof(files), "%s/%s/files", folder, nm) >= (int)sizeof(files))
                continue;
            struct stat st;
            if (stat(files, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (strcmp(nm, best) > 0) snprintf(best, sizeof(best), "%s", nm);
        }
        closedir(d);
        if (best[0]) {
            if (out && outsz)
                snprintf(out, outsz, "%s/%s/files", folder, best);
            return true;
        }
    }

    char files[FS_MAX_PATH];
    if (snprintf(files, sizeof(files), "%s/files", folder) >= (int)sizeof(files)) return false;
    struct stat st;
    if (stat(files, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    static const char *const kBundleMeta[] = {
        "manifest.txt", "seal.bin", "save-info.bin", "save-attribute.bin", "COMPLETE.txt"
    };
    for (size_t i = 0; i < sizeof(kBundleMeta) / sizeof(kBundleMeta[0]); i++) {
        char mpath[FS_MAX_PATH];
        if (snprintf(mpath, sizeof(mpath), "%s/%s", folder, kBundleMeta[i]) >=
            (int)sizeof(mpath))
            continue;
        if (file_exists(mpath)) {
            if (out && outsz) snprintf(out, outsz, "%s", files);
            return true;
        }
    }
    return false;
}

static void resolve_package_source(SavePackage *p) {
    if (!find_package_bundle_source(p->folder, p->source_folder, sizeof(p->source_folder)))
        snprintf(p->source_folder, sizeof(p->source_folder), "%s", p->folder);
}

static bool package_dir_has_marker(const char *dir) {
    if (!dir || !dir[0]) return false;
    static const char *const kMarkers[] = {"savedata.txt", "save.txt", "title_id.txt"};
    char path[FS_MAX_PATH];
    for (size_t i = 0; i < sizeof(kMarkers) / sizeof(kMarkers[0]); i++) {
        if (snprintf(path, sizeof(path), "%s/%s", dir, kMarkers[i]) >= (int)sizeof(path))
            continue;
        if (file_exists(path)) return true;
    }
    return false;
}

/* True when a marker/bundle package exists in this directory tree within
 * `levels` child levels. Used so a title-ID folder that is only a grouping
 * folder is not mistaken for a raw save itself. */
static bool dir_has_nested_package(const char *dir, int levels) {
    if (!dir || !dir[0] || levels <= 0) return false;
    DIR *d = opendir(dir);
    if (!d) return false;
    bool found = false;
    struct dirent *de;
    while (!found && (de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        char child[FS_MAX_PATH];
        if (snprintf(child, sizeof(child), "%s/%s", dir, nm) >= (int)sizeof(child)) continue;
        struct stat st;
        if (stat(child, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (package_dir_has_marker(child) ||
            find_package_bundle_source(child, NULL, 0)) {
            found = true;
            break;
        }
        if (levels > 1 && dir_has_nested_package(child, levels - 1)) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

/* Extract a title ID from any path component (package name first, then
 * enclosing title-ID folders). */
static bool title_id_from_rel_path(const char *rel_path, uint64_t *out_id,
                                   char *out_suffix, size_t suffix_sz,
                                   bool *out_from_package_name) {
    if (out_id) *out_id = 0;
    if (out_suffix && suffix_sz) out_suffix[0] = '\0';
    if (out_from_package_name) *out_from_package_name = false;
    if (!rel_path || !rel_path[0]) return false;
    char tmp[FS_MAX_PATH];
    snprintf(tmp, sizeof(tmp), "%s", rel_path);
    char *parts[16];
    int count = 0;
    char *s = tmp;
    while (s && *s && count < (int)(sizeof(parts) / sizeof(parts[0]))) {
        parts[count++] = s;
        char *slash = strchr(s, '/');
        if (slash) {
            *slash = '\0';
            s = slash + 1;
        } else {
            s = NULL;
        }
    }
    for (int i = count - 1; i >= 0; i--) {
        uint64_t id = 0;
        char suffix[128];
        if (parse_title_id_from_name(parts[i], &id, suffix, sizeof(suffix))) {
            if (out_id) *out_id = id;
            if (out_suffix && suffix_sz)
                snprintf(out_suffix, suffix_sz, "%s", suffix);
            if (out_from_package_name) *out_from_package_name = (i == count - 1);
            return true;
        }
    }
    return false;
}

static void resolve_package_title(SavePackage *p) {
    p->has_override_file = false;
    p->title_overridden = false;
    p->title_valid = false;
    p->title_id = 0;
    char path[FS_MAX_PATH];

    /* 1. title_id.txt in the package folder. */
    if (join_sd_path(p->folder, "/title_id.txt", path, sizeof(path)) && file_exists(path)) {
        p->has_override_file = true;
        p->title_overridden = true;
        uint64_t id = 0;
        if (!read_title_id_file(path, &id)) return;
        p->title_id = id;
        p->title_valid = true;
        return;
    }

    /* 2. title_id = ... in savedata.txt. */
    if (p->has_savedata_title_id) {
        p->has_override_file = true;
        p->title_overridden = true;
        if (!p->savedata_title_valid) return;
        p->title_id = p->savedata_title_id;
        p->title_valid = true;
        return;
    }

    /* 3. title_id.txt in the source tree (when it differs from the package). */
    if (strcmp(p->source_folder, p->folder) != 0 &&
        join_sd_path(p->source_folder, "/title_id.txt", path, sizeof(path)) &&
        file_exists(path)) {
        p->has_override_file = true;
        p->title_overridden = true;
        uint64_t id = 0;
        if (!read_title_id_file(path, &id)) return;
        p->title_id = id;
        p->title_valid = true;
        return;
    }

    /* 4. Title-ID folder name anywhere in the package's path. */
    uint64_t id = 0;
    if (title_id_from_rel_path(p->rel_path, &id, NULL, 0, NULL)) {
        p->title_id = id;
        p->title_valid = true;
        p->title_overridden = true;
        return;
    }

    /* 5. Legacy/built-in game folder aliases. */
    char top[128] = {0};
    const char *slash = strchr(p->rel_path, '/');
    size_t top_len = slash ? (size_t)(slash - p->rel_path) : strlen(p->rel_path);
    if (top_len >= sizeof(top)) top_len = sizeof(top) - 1;
    memcpy(top, p->rel_path, top_len);
    top[top_len] = '\0';
    int bi = builtin_index_for_folder_name(top);
    if (bi >= 0) {
        p->title_id = kBuiltinTitleIds[bi];
        p->title_valid = true;
        p->title_overridden = false;
    }
}

static void fill_package_names(SavePackage *p, bool has_label) {
    const char *tn = (p->title_valid && p->title_id) ? ok_title_name(p->title_id) : NULL;
    if (tn && !tn[0]) tn = NULL;

    uint64_t path_id = 0;
    char suffix[128] = {0};
    bool pkg_name_has_tid = false;
    title_id_from_rel_path(p->rel_path, &path_id, suffix, sizeof(suffix), &pkg_name_has_tid);
    if (!pkg_name_has_tid) {
        /* If the package name is arbitrary but an ancestor has the ID, only
         * use the ancestor's suffix as a last-resort display fallback. */
    }

    char top[128] = {0};
    const char *slash = strchr(p->rel_path, '/');
    size_t top_len = slash ? (size_t)(slash - p->rel_path) : strlen(p->rel_path);
    if (top_len >= sizeof(top)) top_len = sizeof(top) - 1;
    memcpy(top, p->rel_path, top_len);
    top[top_len] = '\0';

    bool top_is_title_id = top[0] && parse_title_id_from_name(top, NULL, NULL, 0);
    if (tn) {
        snprintf(p->game_display, sizeof(p->game_display), "%s", tn);
    } else if (suffix[0]) {
        snprintf(p->game_display, sizeof(p->game_display), "%s", suffix);
    } else if (top[0] && !top_is_title_id) {
        snprintf(p->game_display, sizeof(p->game_display), "%s", top);
    } else if (p->title_valid && p->title_id) {
        snprintf(p->game_display, sizeof(p->game_display), "Title 0x%016llX",
                 (unsigned long long)p->title_id);
    } else if (top[0]) {
        snprintf(p->game_display, sizeof(p->game_display), "%s", top);
    } else {
        snprintf(p->game_display, sizeof(p->game_display), "%s", p->name);
    }

    if (!has_label) {
        int comps = 1;
        for (const char *q = p->rel_path; *q; q++)
            if (*q == '/') comps++;
        if (tn && (pkg_name_has_tid || comps == 1))
            snprintf(p->label, sizeof(p->label), "%.127s", tn);
        else if (pkg_name_has_tid && suffix[0])
            snprintf(p->label, sizeof(p->label), "%.127s", suffix);
        else if (pkg_name_has_tid && top[0] && !top_is_title_id)
            snprintf(p->label, sizeof(p->label), "%.127s", top);
        else if (p->name[0])
            snprintf(p->label, sizeof(p->label), "%.127s", p->name);
        else if (tn)
            snprintf(p->label, sizeof(p->label), "%.127s", tn);
        else
            snprintf(p->label, sizeof(p->label), "%.127s", p->game_display);
    }
    p->has_label_file = has_label;
}

static void scan_package_tree(SavePackage *p);

static void prepare_package(SavePackage *p) {
    resolve_package_source(p);
    bool has_label = read_package_savedata(p);
    if (!has_label && read_package_label(p->folder, p->label, sizeof(p->label)))
        has_label = true;
    p->has_label_file = has_label;
    resolve_package_title(p);
    fill_package_names(p, has_label);
    scan_package_tree(p);
}

static void scan_package_tree(SavePackage *p) {
    EntryList list;
    entrylist_init(&list);
    p->scan_valid = false;
    p->file_count = 0;
    p->dir_count = 0;
    p->byte_count = 0;
    p->scan_error[0] = '\0';
    const char *root = p->source_folder[0] ? p->source_folder : p->folder;
    if (scan_source_tree(root, &list, p->scan_error, sizeof(p->scan_error))) {
        p->scan_valid = true;
        p->file_count = list.file_count;
        p->dir_count = list.dir_count;
        p->byte_count = list.total_bytes;
    }
    entrylist_free(&list);
}

static void apply_selected_package(int gi) {
    GameState *g = &g_games[gi];
    if (g->package_count <= 0) {
        g->scan_valid = false;
        g->file_count = 0;
        g->dir_count = 0;
        g->byte_count = 0;
        g->source_folder[0] = '\0';
        load_title_override(gi);
        return;
    }
    if (g->package_sel < 0 || g->package_sel >= g->package_count) g->package_sel = 0;
    SavePackage *p = &g->packages[g->package_sel];
    snprintf(g->source_folder, sizeof(g->source_folder), "%s",
             p->source_folder[0] ? p->source_folder : p->folder);
    g->scan_valid = p->scan_valid;
    g->file_count = p->file_count;
    g->dir_count = p->dir_count;
    g->byte_count = p->byte_count;
    snprintf(g->scan_error, sizeof(g->scan_error), "%s", p->scan_error);
    load_title_override(gi);
}

static int package_cmp(const void *a, const void *b) {
    const SavePackage *pa = (const SavePackage *)a;
    const SavePackage *pb = (const SavePackage *)b;
    return strcmp(pa->rel_path, pb->rel_path);
}

/* Return the target group for a prepared package, creating a dynamic group
 * when its title ID is not one of the built-in three. */
static int ensure_group_for_package(SavePackage *p) {
    char top[128] = {0};
    const char *slash = strchr(p->rel_path, '/');
    size_t top_len = slash ? (size_t)(slash - p->rel_path) : strlen(p->rel_path);
    if (top_len >= sizeof(top)) top_len = sizeof(top) - 1;
    memcpy(top, p->rel_path, top_len);
    top[top_len] = '\0';
    char top_full[FS_MAX_PATH];
    if (snprintf(top_full, sizeof(top_full), "%s/%s", OK_SAVE_DIR, top) >= (int)sizeof(top_full))
        top_full[0] = '\0';

    char key[64];
    int gi = -1;
    if (p->title_valid && p->title_id) {
        int bi = builtin_index_for_title_id(p->title_id);
        if (bi >= 0) {
            gi = bi;
            GameState *g = &g_games[gi];
            if (g->package_count == 0) {
                snprintf(g->folder_name, sizeof(g->folder_name), "%s", top);
                if (top_full[0]) snprintf(g->folder, sizeof(g->folder), "%s", top_full);
                g->folder_exists = top_full[0] && dir_exists(top_full);
            }
        } else {
            snprintf(key, sizeof(key), "%016llX", (unsigned long long)p->title_id);
            gi = find_group_by_key(key);
            if (gi < 0)
                gi = append_dynamic_group(key, p->game_display, top, top_full);
        }
    } else {
        char safe[48];
        make_safe_group_key(top[0] ? top : p->name, safe, sizeof(safe));
        snprintf(key, sizeof(key), "Save_%s", safe);
        gi = find_group_by_key(key);
        if (gi < 0)
            gi = append_dynamic_group(key, p->game_display, top[0] ? top : p->name, top_full);
    }
    if (gi < 0) return -1;
    snprintf(p->group_key, sizeof(p->group_key), "%s", g_games[gi].key);
    return gi;
}

static void add_package_at(const char *folder, const char *rel_path, int depth) {
    (void)depth;
    SavePackage p;
    memset(&p, 0, sizeof(p));
    snprintf(p.folder, sizeof(p.folder), "%s", folder);
    snprintf(p.rel_path, sizeof(p.rel_path), "%s", rel_path);
    const char *base = path_basename(rel_path);
    snprintf(p.name, sizeof(p.name), "%s", base ? base : "");
    prepare_package(&p);
    int gi = ensure_group_for_package(&p);
    if (gi < 0) return;
    GameState *g = &g_games[gi];
    if (g->package_count >= OK_SAVE_MAX_PACKAGES) return;
    g->packages[g->package_count++] = p;
}

typedef struct {
    char **names;
    int count;
    int cap;
} NameList;

static void namelist_free(NameList *nl) {
    if (!nl) return;
    for (int i = 0; i < nl->count; i++) free(nl->names[i]);
    free(nl->names);
    memset(nl, 0, sizeof(*nl));
}

static bool namelist_add(NameList *nl, const char *name) {
    if (nl->count == nl->cap) {
        int next = nl->cap ? nl->cap * 2 : 32;
        char **p = (char **)realloc(nl->names, (size_t)next * sizeof(char *));
        if (!p) return false;
        nl->names = p;
        nl->cap = next;
    }
    char *copy = dup_str(name);
    if (!copy) return false;
    nl->names[nl->count++] = copy;
    return true;
}

static int name_cmp(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static void scan_save_tree(const char *dir, const char *rel, int depth) {
    if (depth > 3) return;

    if (depth >= 1) {
        if (package_dir_has_marker(dir)) {
            add_package_at(dir, rel, depth);
            return;
        }
        char bundle_tmp[FS_MAX_PATH];
        if (find_package_bundle_source(dir, bundle_tmp, sizeof(bundle_tmp))) {
            add_package_at(dir, rel, depth);
            return;
        }
        const char *base = path_basename(dir);
        if (is_title_id_folder_name(base) && (depth == 1 || depth == 2)) {
            int nested_levels = (depth == 1) ? 2 : 1;
            if (!dir_has_nested_package(dir, nested_levels)) {
                add_package_at(dir, rel, depth);
                return;
            }
        } else if (depth == 2) {
            /* Legacy layout: raw package directly under a built-in game
             * folder (e.g. Save/Minecraft/OldSave/). */
            char top[128] = {0};
            const char *slash = strchr(rel, '/');
            size_t top_len = slash ? (size_t)(slash - rel) : strlen(rel);
            if (top_len >= sizeof(top)) top_len = sizeof(top) - 1;
            memcpy(top, rel, top_len);
            top[top_len] = '\0';
            if (builtin_index_for_folder_name(top) >= 0 &&
                !dir_has_nested_package(dir, 1)) {
                add_package_at(dir, rel, depth);
                return;
            }
        }
    }

    if (depth >= 3) return;
    DIR *d = opendir(dir);
    if (!d) return;
    NameList names;
    memset(&names, 0, sizeof(names));
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        if (depth == 0 && strcmp(nm, "backup") == 0) continue;
        char full[FS_MAX_PATH];
        if (snprintf(full, sizeof(full), "%s/%s", dir, nm) >= (int)sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        namelist_add(&names, nm);
    }
    closedir(d);
    qsort(names.names, (size_t)names.count, sizeof(char *), name_cmp);
    for (int i = 0; i < names.count; i++) {
        char full[FS_MAX_PATH];
        if (snprintf(full, sizeof(full), "%s/%s", dir, names.names[i]) >= (int)sizeof(full))
            continue;
        char child_rel[FS_MAX_PATH];
        int rn = rel[0] ? snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, names.names[i])
                        : snprintf(child_rel, sizeof(child_rel), "%s", names.names[i]);
        if (rn <= 0 || (size_t)rn >= sizeof(child_rel)) continue;
        scan_save_tree(full, child_rel, depth + 1);
    }
    namelist_free(&names);
}

static void refresh_sources(void) {
    char prev_group[64] = {0};
    char prev_pkg_rel[FS_MAX_PATH] = {0};
    char prev_keys[OK_SAVE_MAX_GAMES][64];
    uint64_t prev_target_ids[OK_SAVE_MAX_GAMES];
    int prev_game_count = g_game_count;
    if (prev_game_count > OK_SAVE_MAX_GAMES) prev_game_count = OK_SAVE_MAX_GAMES;
    memset(prev_keys, 0, sizeof(prev_keys));
    memset(prev_target_ids, 0, sizeof(prev_target_ids));
    for (int i = 0; i < prev_game_count; i++) {
        snprintf(prev_keys[i], sizeof(prev_keys[i]), "%.63s", g_games[i].key);
        prev_target_ids[i] = g_games[i].selected_id;
    }
    if (g_game_count > 0 && g_selected_game >= 0 && g_selected_game < g_game_count) {
        GameState *pg = &g_games[g_selected_game];
        snprintf(prev_group, sizeof(prev_group), "%.63s", pg->key);
        if (pg->package_count > 0 && pg->package_sel >= 0 && pg->package_sel < pg->package_count)
            snprintf(prev_pkg_rel, sizeof(prev_pkg_rel), "%s",
                     pg->packages[pg->package_sel].rel_path);
    }

    init_game_groups();
    if (dir_exists(OK_SAVE_DIR))
        scan_save_tree(OK_SAVE_DIR, "", 0);

    for (int gi = 0; gi < g_game_count; gi++) {
        for (int pi = 0; pi < prev_game_count; pi++) {
            if (strcmp(g_games[gi].key, prev_keys[pi]) == 0) {
                g_games[gi].selected_id = prev_target_ids[pi];
                break;
            }
        }
    }

    for (int gi = 0; gi < g_game_count; gi++) {
        GameState *g = &g_games[gi];
        if (g->package_count > 0) {
            qsort(g->packages, (size_t)g->package_count, sizeof(SavePackage), package_cmp);
            g->package_sel = 0;
            if (prev_group[0] && strcmp(prev_group, g->key) == 0 && prev_pkg_rel[0]) {
                for (int i = 0; i < g->package_count; i++) {
                    if (strcmp(g->packages[i].rel_path, prev_pkg_rel) == 0) {
                        g->package_sel = i;
                        break;
                    }
                }
            }
        } else {
            g->package_sel = 0;
            if (!g->scan_error[0]) {
                if (!g->folder_exists)
                    snprintf(g->scan_error, sizeof(g->scan_error),
                             "Save/%s/ folder is missing", g->key);
                else
                    snprintf(g->scan_error, sizeof(g->scan_error),
                             "No save package found - add <TitleID>/ or savedata.txt");
            }
        }
        apply_selected_package(gi);
    }

    /* Restore selected group by its stable key; otherwise keep first group. */
    g_selected_game = 0;
    if (prev_group[0]) {
        int idx = find_group_by_key(prev_group);
        if (idx >= 0) g_selected_game = idx;
    }
    if (g_selected_game < 0 || g_selected_game >= g_game_count) g_selected_game = 0;
}

static void refresh_all(void) {
    ok_titles_refresh();
    refresh_sources();
    refresh_targets();
}

/* ------------------------------------------------------------------------- */
/* Worker job / thread                                                       */
/* ------------------------------------------------------------------------- */

typedef struct {
    int game_index;
    char key[64];
    char display[128];
    char folder[FS_MAX_PATH];
    uint64_t title;
    FsSaveDataInfo info;
    FsSaveDataAttribute attr;
    char backup_root[FS_MAX_PATH];
    char backup_stamp[32];
    EntryList source;
    EntryList backup;
    unsigned char *buf;
} WorkerCtx;

static WorkerCtx g_ctx;
typedef struct {
    int game_index;
    char key[64];
    char display[128];
    char folder[FS_MAX_PATH];
    uint64_t title;
    FsSaveDataInfo info;
    FsSaveDataAttribute attr;
} WorkerJob;

static WorkerJob g_job;
static Thread g_thread;
static bool g_thread_active = false;

static bool read_whole_file(const char *path, size_t max_size,
                            unsigned char **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long sz = ftell(f);
    if (sz < 0 || (unsigned long)sz > max_size) { fclose(f); return false; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }
    size_t n = (size_t)sz;
    unsigned char *buf = (unsigned char *)malloc(n ? n : 1);
    if (!buf) { fclose(f); return false; }
    size_t got = n ? fread(buf, 1, n, f) : 0;
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad || got != n) { free(buf); return false; }
    *out_buf = buf;
    *out_len = n;
    return true;
}

static bool write_bytes_file(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = true;
    if (size && fwrite(data, 1, size, f) != size) ok = false;
    if (ok && fflush(f) != 0) ok = false;
    if (ok && fsync(fileno(f)) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    return ok;
}

/* destinationNow() port: re-enumerate and require the exact same save. */
static bool destination_now(uint64_t title, uint64_t save_id,
                            const FsSaveDataAttribute *expected,
                            FsSaveDataAttribute *out_attr) {
    if (save_id == 0) return op_fail("No destination save selected");
    FsSaveDataInfoReader reader;
    memset(&reader, 0, sizeof(reader));
    Result rc = fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User);
    if (R_FAILED(rc)) return op_fail("Destination enumeration failed (rc=%08x)", rc);
    FsSaveDataAttribute found;
    memset(&found, 0, sizeof(found));
    unsigned matches = 0;
    bool ended = false;
    bool read_ok = true;
    for (unsigned page = 0; page < 4096; page++) {
        FsSaveDataInfo rows[16];
        memset(rows, 0, sizeof(rows));
        s64 n = 0;
        rc = fsSaveDataInfoReaderRead(&reader, rows, 16, &n);
        if (R_FAILED(rc) || n < 0 || n > 16) {
            op_fail("Destination save list read failed (rc=%08x)", rc);
            read_ok = false;
            break;
        }
        for (s64 i = 0; i < n; i++) {
            if (rows[i].save_data_id != save_id) continue;
            const FsSaveDataInfo *r = &rows[i];
            if (r->application_id != title ||
                r->save_data_space_id != FsSaveDataSpaceId_User) {
                op_fail("Destination save game/space changed");
                read_ok = false;
                break;
            }
            found.application_id = r->application_id;
            found.uid = r->uid;
            found.system_save_data_id = r->system_save_data_id;
            found.save_data_type = r->save_data_type;
            found.save_data_rank = r->save_data_rank;
            found.save_data_index = r->save_data_index;
            matches++;
        }
        if (!read_ok) break;
        if (n < 16) { ended = true; break; }
    }
    fsSaveDataInfoReaderClose(&reader);
    if (!read_ok) return false;
    if (!ended || matches != 1 || memcmp(&found, expected, sizeof(found)) != 0)
        return op_fail("Destination save identity changed; re-scan and try again");
    if (out_attr) *out_attr = found;
    return true;
}

/* ------------------------------------------------------------------------- */
/* Backup snapshot (gamevault backup() port)                                 */
/* ------------------------------------------------------------------------- */

/* Enumerate a mounted save tree into entries, optionally creating backup dirs. */
static bool enumerate_save_tree(FsFileSystem *fs, EntryList *out,
                                const char *backup_files_dir) {
    entrylist_init(out);
    int *slots = (int *)calloc(OK_SAVE_SET_CAP, sizeof(int));
    if (!slots) return op_fail("Out of memory");
    PathQueue q;
    queue_init(&q);
    bool ok = false;
    if (!queue_push(&q, "/", 0)) {
        op_fail("Out of memory");
        goto out;
    }
    for (int qi = 0; qi < q.count; qi++) {
        const char *cur = q.items[qi].path;
        int cur_depth = q.items[qi].depth;
        FsDir d;
        memset(&d, 0, sizeof(d));
        Result rc = fsFsOpenDirectory(fs, cur,
                                      FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d);
        if (R_FAILED(rc)) {
            op_fail("Cannot open save directory %.80s (rc=%08x)", cur, rc);
            goto out;
        }
        bool dir_ok = true;
        for (;;) {
            FsDirectoryEntry rows[16];
            memset(rows, 0, sizeof(rows));
            s64 n = 0;
            rc = fsDirRead(&d, &n, 16, rows);
            if (R_FAILED(rc) || n < 0 || n > 16) {
                op_fail("Cannot read save directory %.80s (rc=%08x)", cur, rc);
                dir_ok = false;
                break;
            }
            if (n == 0) break;
            for (s64 r = 0; r < n; r++) {
                const char *name = rows[r].name;
                if (!memchr(name, 0, sizeof(rows[r].name)) || !safe_save_name(name)) {
                    op_fail("Invalid save entry name");
                    dir_ok = false;
                    break;
                }
                bool is_dir = rows[r].type == FsDirEntryType_Dir;
                if (!is_dir && rows[r].type != FsDirEntryType_File) {
                    op_fail("Unsupported save entry type");
                    dir_ok = false;
                    break;
                }
                char path[FS_MAX_PATH];
                if (!join_save_path(cur, name, path, sizeof(path))) {
                    op_fail("Save path too long");
                    dir_ok = false;
                    break;
                }
                if (out->count >= OK_SAVE_MAX_ENTRIES) {
                    op_fail("Save has more than %d entries", OK_SAVE_MAX_ENTRIES);
                    dir_ok = false;
                    break;
                }
                if (pathset_contains(slots, out, path)) {
                    op_fail("Duplicate/case-colliding save path");
                    dir_ok = false;
                    break;
                }
                uint64_t size = 0;
                if (!is_dir) {
                    if (rows[r].file_size < 0) {
                        op_fail("Invalid save file size");
                        dir_ok = false;
                        break;
                    }
                    size = (uint64_t)rows[r].file_size;
                    if (size > OK_SAVE_MAX_TOTAL - out->total_bytes) {
                        op_fail("Current save exceeds 512 MiB limit");
                        dir_ok = false;
                        break;
                    }
                }
                int depth = cur_depth + 1;
                if (depth > OK_SAVE_MAX_DEPTH) {
                    op_fail("Save folder nesting deeper than %d", OK_SAVE_MAX_DEPTH);
                    dir_ok = false;
                    break;
                }
                int idx = out->count;
                if (!entrylist_add(out, path, is_dir, size, depth)) {
                    op_fail("Out of memory or save entry limit");
                    dir_ok = false;
                    break;
                }
                pathset_insert(slots, out, idx);
                if (is_dir) {
                    if (backup_files_dir) {
                        char bp[FS_MAX_PATH];
                        int plen = snprintf(bp, sizeof(bp), "%s%s", backup_files_dir, path);
                        if (plen <= 0 || (size_t)plen >= sizeof(bp)) {
                            op_fail("Backup path too long");
                            dir_ok = false;
                            break;
                        }
                        if (mkdir(bp, 0777) != 0) {
                            op_fail("Cannot create backup directory %.80s", path);
                            dir_ok = false;
                            break;
                        }
                    }
                    if (!queue_push(&q, path, depth)) {
                        op_fail("Out of memory");
                        dir_ok = false;
                        break;
                    }
                }
            }
            if (!dir_ok) break;
        }
        fsDirClose(&d);
        if (!dir_ok) goto out;
    }
    ok = true;
out:
    queue_free(&q);
    free(slots);
    if (!ok) entrylist_free(out);
    return ok;
}

static bool verify_backup_file(const char *path, uint64_t expected_size,
                               const unsigned char expected_hash[32],
                               unsigned char *buf) {
    FILE *f = fopen(path, "rb");
    if (!f) return op_fail("Cannot reopen backup file");
    Sha256Context h;
    sha256ContextCreate(&h);
    uint64_t total = 0;
    bool ok = true;
    for (;;) {
        size_t n = fread(buf, 1, OK_SAVE_CHUNK, f);
        if (n == 0) break;
        total += n;
        if (total > expected_size) { ok = false; break; }
        sha256ContextUpdate(&h, buf, n);
    }
    if (ok && (ferror(f) || total != expected_size)) ok = false;
    fclose(f);
    unsigned char digest[32];
    sha256ContextGetHash(&h, digest);
    if (!ok || memcmp(digest, expected_hash, 32) != 0)
        return op_fail("Backup readback checksum mismatch");
    return true;
}

static bool copy_backup_manifest(FsFileSystem *srcfs, EntryList *entries,
                                 const char *backup_files, FILE *manifest,
                                 unsigned char *buf) {
    pub_progress(0, entries->count, 0, entries->total_bytes);
    int done = 0;
    unsigned long long bytes = 0;
    char hexpath[FS_MAX_PATH * 2 + 2];
    for (int i = 0; i < entries->count; i++) {
        SaveEntry *e = &entries->items[i];
        if (!check_cancel()) return false;
        hex_encode(e->path, strlen(e->path), hexpath);
        if (e->is_dir) {
            if (fprintf(manifest, "DIR %s\n", hexpath) < 0)
                return op_fail("Backup manifest write failed");
            done = i + 1;
            pub_progress(done, entries->count, bytes, entries->total_bytes);
            continue;
        }
        char backup_file[FS_MAX_PATH];
        int blen = snprintf(backup_file, sizeof(backup_file), "%s%s", backup_files, e->path);
        if (blen <= 0 || (size_t)blen >= sizeof(backup_file))
            return op_fail("Backup path too long: %.80s", e->path);

        FsFile in;
        memset(&in, 0, sizeof(in));
        Result rc = fsFsOpenFile(srcfs, e->path, FsOpenMode_Read, &in);
        if (R_FAILED(rc))
            return op_fail("Cannot open current save file %.90s (rc=%08x)", e->path, rc);
        s64 length = 0;
        rc = fsFileGetSize(&in, &length);
        if (R_FAILED(rc) || length < 0 || (uint64_t)length != e->size) {
            fsFileClose(&in);
            return op_fail("Current save file size changed: %.90s", e->path);
        }
        FILE *out = fopen(backup_file, "wb");
        if (!out) {
            fsFileClose(&in);
            return op_fail("Cannot create backup file: %.90s", e->path);
        }
        Sha256Context h;
        sha256ContextCreate(&h);
        uint64_t off = 0;
        bool file_ok = true;
        while (off < e->size) {
            if (cancel_requested()) {
                op_fail("Stopped by user.");
                file_ok = false;
                break;
            }
            size_t amount = (e->size - off) > OK_SAVE_CHUNK
                                ? OK_SAVE_CHUNK : (size_t)(e->size - off);
            u64 got = 0;
            rc = fsFileRead(&in, (s64)off, buf, amount, FsReadOption_None, &got);
            if (R_FAILED(rc) || got != amount) {
                op_fail("Read current save failed: %.90s (rc=%08x)", e->path, rc);
                file_ok = false;
                break;
            }
            if (fwrite(buf, 1, amount, out) != amount) {
                op_fail("Backup file write failed: %.90s", e->path);
                file_ok = false;
                break;
            }
            sha256ContextUpdate(&h, buf, amount);
            off += amount;
            bytes += amount;
            pub_progress(done, entries->count, bytes, entries->total_bytes);
        }
        if (file_ok) {
            s64 final_len = 0;
            rc = fsFileGetSize(&in, &final_len);
            if (R_FAILED(rc) || final_len < 0 || (uint64_t)final_len != e->size) {
                op_fail("Current save file changed during backup: %.90s", e->path);
                file_ok = false;
            }
        }
        fsFileClose(&in);
        if (!file_ok) {
            fclose(out);
            return false;
        }
        unsigned char hash[32];
        sha256ContextGetHash(&h, hash);
        memcpy(e->hash, hash, 32);
        e->has_hash = true;
        bool flush_bad = fflush(out) != 0 || fsync(fileno(out)) != 0;
        if (fclose(out) != 0 || flush_bad)
            return op_fail("Backup file close failed: %.90s", e->path);
        if (!verify_backup_file(backup_file, e->size, hash, buf))
            return false;
        char hashhex[65];
        hex_encode_hash(hash, hashhex);
        if (fprintf(manifest, "FILE %s %llu %s\n", hashhex,
                    (unsigned long long)e->size, hexpath) < 0)
            return op_fail("Backup manifest write failed");
        done = i + 1;
        pub_progress(done, entries->count, bytes, entries->total_bytes);
    }
    return true;
}

static bool make_backup_root(const char *key, char *out, size_t outsz,
                             char *out_stamp, size_t out_stamp_sz) {
    const char *backup_parent = OK_SAVE_BACKUP_DIR;
    if (mkdir(backup_parent, 0777) != 0 && errno != EEXIST)
        return op_fail("Cannot create /backups folder");
    bool made = false;
    for (int attempt = 0; attempt < 5 && !made; attempt++) {
        time_t now = time(NULL);
        struct tm *tmp = localtime(&now);
        struct tm tmv;
        if (tmp) tmv = *tmp;
        else memset(&tmv, 0, sizeof(tmv));
        char stamp[32];
        strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
        int n = snprintf(out, outsz, "%s/%s-%s", backup_parent, key, stamp);
        if (n <= 0 || (size_t)n >= outsz)
            return op_fail("Backup path too long");
        if (mkdir(out, 0777) == 0) {
            if (out_stamp && out_stamp_sz)
                snprintf(out_stamp, out_stamp_sz, "%s", stamp);
            made = true;
            break;
        }
        if (errno != EEXIST)
            return op_fail("Cannot create backup folder");
        svcSleepThread(1000000000ULL);
    }
    if (!made) return op_fail("Cannot create unique backup folder");
    char files[FS_MAX_PATH];
    int n = snprintf(files, sizeof(files), "%s/files", out);
    if (n <= 0 || (size_t)n >= sizeof(files))
        return op_fail("Backup path too long");
    if (mkdir(files, 0777) != 0)
        return op_fail("Cannot create backup files folder");
    return true;
}

static bool do_backup(WorkerCtx *ctx) {
    FsFileSystem srcfs;
    memset(&srcfs, 0, sizeof(srcfs));
    bool src_open = false;
    FILE *manifest = NULL;
    bool ok = false;

    char files_dir[FS_MAX_PATH];
    char manifest_path[FS_MAX_PATH];
    char info_path[FS_MAX_PATH];
    char attr_path[FS_MAX_PATH];
    char seal_path[FS_MAX_PATH];
    char complete_path[FS_MAX_PATH];
    int n;
    n = snprintf(files_dir, sizeof(files_dir), "%s/files", ctx->backup_root);
    if (n <= 0 || (size_t)n >= sizeof(files_dir))
        return op_fail("Backup path too long");
    snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.txt", ctx->backup_root);
    snprintf(info_path, sizeof(info_path), "%s/save-info.bin", ctx->backup_root);
    snprintf(attr_path, sizeof(attr_path), "%s/save-attribute.bin", ctx->backup_root);
    snprintf(seal_path, sizeof(seal_path), "%s/seal.bin", ctx->backup_root);
    snprintf(complete_path, sizeof(complete_path), "%s/COMPLETE.txt", ctx->backup_root);
    if (strlen(manifest_path) >= FS_MAX_PATH || strlen(info_path) >= FS_MAX_PATH ||
        strlen(attr_path) >= FS_MAX_PATH || strlen(seal_path) >= FS_MAX_PATH ||
        strlen(complete_path) >= FS_MAX_PATH) {
        return op_fail("Backup path too long");
    }

    if (!write_bytes_file(info_path, &ctx->info, sizeof(ctx->info)))
        return op_fail("Cannot write save-info.bin");
    if (!write_bytes_file(attr_path, &ctx->attr, sizeof(ctx->attr)))
        return op_fail("Cannot write save-attribute.bin");

    Result rc = fsOpenReadOnlySaveDataFileSystem(&srcfs, FsSaveDataSpaceId_User, &ctx->attr);
    if (R_FAILED(rc))
        return op_fail("Cannot mount current save read-only (rc=%08x)", rc);
    src_open = true;

    if (!enumerate_save_tree(&srcfs, &ctx->backup, files_dir)) goto out;

    {
        FsFileSystem sdfs;
        memset(&sdfs, 0, sizeof(sdfs));
        Result src = fsOpenSdCardFileSystem(&sdfs);
        if (R_FAILED(src)) {
            op_fail("Cannot open SD card to check free space (rc=%08x)", src);
            goto out;
        }
        s64 sd_free = 0;
        src = fsFsGetFreeSpace(&sdfs, "/", &sd_free);
        fsFsClose(&sdfs);
        if (R_FAILED(src) || sd_free < 0 ||
            (uint64_t)sd_free < ctx->backup.total_bytes) {
            op_fail("Not enough SD card space for recovery backup; no save files changed");
            goto out;
        }
    }

    manifest = fopen(manifest_path, "wb");
    if (!manifest) {
        op_fail("Cannot create backup manifest");
        goto out;
    }
    if (!copy_backup_manifest(&srcfs, &ctx->backup, files_dir, manifest, ctx->buf))
        goto out;
    if (fflush(manifest) != 0 || fsync(fileno(manifest)) != 0) {
        op_fail("Cannot flush backup manifest");
        goto out;
    }
    if (fclose(manifest) != 0) {
        manifest = NULL;
        op_fail("Cannot close backup manifest");
        goto out;
    }
    manifest = NULL;

    unsigned char *mbuf = NULL;
    size_t mlen = 0;
    if (!read_whole_file(manifest_path, OK_SAVE_MANIFEST_MAX, &mbuf, &mlen)) {
        op_fail("Cannot read back backup manifest");
        goto out;
    }
    Sha256Context seal;
    sha256ContextCreate(&seal);
    sha256ContextUpdate(&seal, &ctx->attr, sizeof(ctx->attr));
    sha256ContextUpdate(&seal, mbuf, mlen);
    free(mbuf);
    unsigned char sealed[32];
    sha256ContextGetHash(&seal, sealed);
    if (!write_bytes_file(seal_path, sealed, 32)) {
        op_fail("Cannot write backup seal");
        goto out;
    }
    char savefile_path[FS_MAX_PATH];
    if (snprintf(savefile_path, sizeof(savefile_path), "%s/savefile.txt",
                 ctx->backup_root) >= (int)sizeof(savefile_path)) {
        op_fail("Backup path too long");
        goto out;
    }
    char savefile_text[384];
    snprintf(savefile_text, sizeof(savefile_text),
             "backup by OunceKnife - %s - %s\n",
             ctx->backup_stamp[0] ? ctx->backup_stamp : "unknown",
             ctx->display[0] ? ctx->display : ctx->key);
    if (!write_bytes_file(savefile_path, savefile_text, strlen(savefile_text))) {
        op_fail("Cannot write backup savefile.txt");
        goto out;
    }
    static const char complete[] =
        "OunceKnife recovery backup verified (SD readback). Not a restore test.\n";
    if (!write_bytes_file(complete_path, complete, sizeof(complete) - 1)) {
        op_fail("Cannot write backup completion marker");
        goto out;
    }
    log_line("Backup verified: %d files, %llu bytes -> %s\n",
             ctx->backup.file_count, (unsigned long long)ctx->backup.total_bytes,
             ctx->backup_root);
    ok = true;

out:
    if (manifest) fclose(manifest);
    if (src_open) fsFsClose(&srcfs);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Live tree verification (gamevault verifyLive() port)                      */
/* ------------------------------------------------------------------------- */

static bool verify_live(FsFileSystem *fs, const EntryList *exp,
                        unsigned char *buf, const char *label) {
    (void)label;
    int *slots = (int *)calloc(OK_SAVE_SET_CAP, sizeof(int));
    bool *seen = (bool *)calloc(exp->count ? (size_t)exp->count : 1, 1);
    PathQueue q;
    queue_init(&q);
    bool ok = false;
    if (!slots || !seen || !queue_push(&q, "/", 0)) {
        op_fail("Out of memory");
        goto out;
    }
    for (int i = 0; i < exp->count; i++) exact_insert(slots, exp, i);
    pub_progress(0, exp->count, 0, exp->total_bytes);
    int observed = 0;
    int step = 0;
    unsigned long long bytes = 0;

    for (int qi = 0; qi < q.count && ok; qi++) {
        FsDir d;
        memset(&d, 0, sizeof(d));
        Result rc = fsFsOpenDirectory(fs, q.items[qi].path,
                                      FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d);
        if (R_FAILED(rc)) {
            op_fail("Cannot open save directory %.80s (rc=%08x)", q.items[qi].path, rc);
            ok = false;
            break;
        }
        for (;;) {
            if (!check_cancel()) { ok = false; break; }
            FsDirectoryEntry rows[16];
            memset(rows, 0, sizeof(rows));
            s64 n = 0;
            rc = fsDirRead(&d, &n, 16, rows);
            if (R_FAILED(rc) || n < 0 || n > 16) {
                op_fail("Cannot read save directory %.80s (rc=%08x)", q.items[qi].path, rc);
                ok = false;
                break;
            }
            if (n == 0) break;
            for (s64 r = 0; r < n && ok; r++) {
                const char *name = rows[r].name;
                if (!memchr(name, 0, sizeof(rows[r].name)) || !safe_save_name(name)) {
                    op_fail("Invalid entry in save tree");
                    ok = false;
                    break;
                }
                char path[FS_MAX_PATH];
                if (!join_save_path(q.items[qi].path, name, path, sizeof(path))) {
                    op_fail("Save path too long");
                    ok = false;
                    break;
                }
                int idx = exact_lookup(slots, exp, path);
                if (idx < 0) {
                    op_fail("Unexpected entry in save: %.90s", path);
                    ok = false;
                    break;
                }
                if (seen[idx]) {
                    op_fail("Duplicate entry in save: %.90s", path);
                    ok = false;
                    break;
                }
                seen[idx] = true;
                observed++;
                const SaveEntry *e = &exp->items[idx];
                if (e->is_dir) {
                    if (rows[r].type != FsDirEntryType_Dir) {
                        op_fail("Entry type mismatch: %.90s", path);
                        ok = false;
                        break;
                    }
                    if (!queue_push(&q, path, e->depth)) {
                        op_fail("Out of memory");
                        ok = false;
                        break;
                    }
                    step++;
                    pub_progress(step, exp->count, bytes, exp->total_bytes);
                } else {
                    if (rows[r].type != FsDirEntryType_File) {
                        op_fail("Entry type mismatch: %.90s", path);
                        ok = false;
                        break;
                    }
                    if (rows[r].file_size < 0 ||
                        (uint64_t)rows[r].file_size != e->size) {
                        op_fail("File size mismatch: %.90s", path);
                        ok = false;
                        break;
                    }
                    if (!e->has_hash) {
                        op_fail("Missing expected hash: %.90s", path);
                        ok = false;
                        break;
                    }
                    FsFile f;
                    memset(&f, 0, sizeof(f));
                    rc = fsFsOpenFile(fs, path, FsOpenMode_Read, &f);
                    if (R_FAILED(rc)) {
                        op_fail("Cannot open save file for verify: %.90s (rc=%08x)", path, rc);
                        ok = false;
                        break;
                    }
                    Sha256Context h;
                    sha256ContextCreate(&h);
                    uint64_t off = 0;
                    bool file_ok = true;
                    while (off < e->size) {
                        if (!check_cancel()) { file_ok = false; break; }
                        size_t amount = (e->size - off) > OK_SAVE_CHUNK
                                            ? OK_SAVE_CHUNK : (size_t)(e->size - off);
                        u64 got = 0;
                        rc = fsFileRead(&f, (s64)off, buf, amount, FsReadOption_None, &got);
                        if (R_FAILED(rc) || got != amount) {
                            op_fail("Short read verifying save: %.90s (rc=%08x)", path, rc);
                            file_ok = false;
                            break;
                        }
                        sha256ContextUpdate(&h, buf, amount);
                        off += amount;
                        bytes += amount;
                        pub_progress(step, exp->count, bytes, exp->total_bytes);
                    }
                    fsFileClose(&f);
                    if (!file_ok) { ok = false; break; }
                    unsigned char digest[32];
                    sha256ContextGetHash(&h, digest);
                    if (memcmp(digest, e->hash, 32) != 0) {
                        op_fail("SHA-256 mismatch: %.90s", path);
                        ok = false;
                        break;
                    }
                    step++;
                    pub_progress(step, exp->count, bytes, exp->total_bytes);
                }
            }
            if (!ok) break;
        }
        fsDirClose(&d);
    }
    if (ok && observed != exp->count) {
        op_fail("Save tree missing entries (%d of %d found)", observed, exp->count);
        ok = false;
    }
out:
    queue_free(&q);
    free(slots);
    free(seen);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Write / verify / commit                                                   */
/* ------------------------------------------------------------------------- */

static bool write_source_files(FsFileSystem *fs, const WorkerCtx *ctx) {
    const EntryList *src = &ctx->source;
    pub_progress(0, src->count, 0, src->total_bytes);
    int done = 0;
    unsigned long long bytes = 0;
    for (int i = 0; i < src->count; i++) {
        const SaveEntry *e = &src->items[i];
        if (!check_cancel()) return false;
        if (e->is_dir) {
            Result rc = fsFsCreateDirectory(fs, e->path);
            if (R_FAILED(rc))
                return op_fail("Cannot create save directory %.90s (rc=%08x)", e->path, rc);
            done = i + 1;
            pub_progress(done, src->count, bytes, src->total_bytes);
            continue;
        }
        char src_path[FS_MAX_PATH];
        if (!join_sd_path(ctx->folder, e->path, src_path, sizeof(src_path)))
            return op_fail("Source path too long");
        FILE *in = fopen(src_path, "rb");
        if (!in) return op_fail("Cannot open source file %.90s", e->path);

        Result rc = fsFsCreateFile(fs, e->path, (s64)e->size, 0);
        if (R_FAILED(rc)) {
            fclose(in);
            return op_fail("Cannot create save file %.90s (rc=%08x)", e->path, rc);
        }
        FsFile dst;
        memset(&dst, 0, sizeof(dst));
        rc = fsFsOpenFile(fs, e->path, FsOpenMode_Write, &dst);
        if (R_FAILED(rc)) {
            fclose(in);
            return op_fail("Cannot open save file for write %.90s (rc=%08x)", e->path, rc);
        }
        Sha256Context h;
        sha256ContextCreate(&h);
        uint64_t off = 0;
        bool file_ok = true;
        while (off < e->size) {
            if (cancel_requested()) {
                op_fail("Stopped by user.");
                file_ok = false;
                break;
            }
            size_t amount = (e->size - off) > OK_SAVE_CHUNK
                                ? OK_SAVE_CHUNK : (size_t)(e->size - off);
            if (fread(ctx->buf, 1, amount, in) != amount) {
                op_fail("Source file changed before commit: %.90s", e->path);
                file_ok = false;
                break;
            }
            sha256ContextUpdate(&h, ctx->buf, amount);
            rc = fsFileWrite(&dst, (s64)off, ctx->buf, amount, FsWriteOption_None);
            if (R_FAILED(rc)) {
                op_fail("Save write failed: %.90s (rc=%08x)", e->path, rc);
                file_ok = false;
                break;
            }
            off += amount;
            bytes += amount;
            pub_progress(done, src->count, bytes, src->total_bytes);
        }
        unsigned char digest[32];
        if (file_ok) {
            if (fgetc(in) != EOF || ferror(in)) {
                op_fail("Source file changed size: %.90s", e->path);
                file_ok = false;
            } else if (!e->has_hash) {
                op_fail("Missing source hash: %.90s", e->path);
                file_ok = false;
            } else {
                sha256ContextGetHash(&h, digest);
                if (memcmp(digest, e->hash, 32) != 0) {
                    op_fail("Source file changed before commit: %.90s", e->path);
                    file_ok = false;
                }
            }
        }
        fclose(in);
        if (file_ok) {
            rc = fsFileFlush(&dst);
            if (R_FAILED(rc)) {
                op_fail("Save file flush failed: %.90s (rc=%08x)", e->path, rc);
                file_ok = false;
            }
        }
        fsFileClose(&dst);
        if (!file_ok) return false;
        done = i + 1;
        pub_progress(done, src->count, bytes, src->total_bytes);
    }
    return true;
}

static bool do_write_verify(WorkerCtx *ctx) {
    FsFileSystem target;
    memset(&target, 0, sizeof(target));
    bool target_open = false;
    FsFileSystem ro;
    memset(&ro, 0, sizeof(ro));
    bool ro_open = false;
    bool ok = false;

    set_phase(OK_SAVE_PHASE_WRITING);
    set_status("Preparing destination save");

    Result rc = fsOpenSaveDataFileSystem(&target, FsSaveDataSpaceId_User, &ctx->attr);
    if (R_FAILED(rc))
        return op_fail("Cannot mount destination save for writing (rc=%08x)", rc);
    target_open = true;

    /* Make sure the live save still matches the backup we just made. */
    set_status("Verifying current save before clearing");
    if (!verify_live(&target, &ctx->backup, ctx->buf, "pre-clear"))
        goto out;

    s64 free_bytes = 0;
    rc = fsFsGetFreeSpace(&target, "/", &free_bytes);
    if (R_FAILED(rc) || free_bytes < 0) {
        op_fail("Cannot query destination free space (rc=%08x)", rc);
        goto out;
    }
    uint64_t wanted = ctx->source.total_bytes;
    uint64_t current = ctx->backup.total_bytes;
    uint64_t free_u = (uint64_t)free_bytes;
    bool fits = (free_u > UINT64_MAX - current) || (current + free_u >= wanted);
    if (!fits) {
        op_fail("Destination save is too small; no files changed");
        goto out;
    }

    if (!check_cancel()) goto out;
    set_status("Clearing destination save");
    rc = fsFsCleanDirectoryRecursively(&target, "/");
    if (R_FAILED(rc)) {
        op_fail("Cannot clear destination save tree (rc=%08x)", rc);
        goto out;
    }

    set_phase(OK_SAVE_PHASE_WRITING);
    set_status("Writing save files");
    log_line("Cleared save root; writing %d entries\n", ctx->source.count);
    if (!write_source_files(&target, ctx)) goto out;

    set_phase(OK_SAVE_PHASE_VERIFYING);
    set_status("Verifying written save tree (SHA-256)");
    if (!verify_live(&target, &ctx->source, ctx->buf, "pre-commit"))
        goto out;

    if (!check_cancel()) goto out;
    set_status("Committing save");
    log_line("SHA-256 readback passed; committing save\n");
    rc = fsFsCommit(&target);
    if (R_FAILED(rc)) {
        op_fail("Save commit failed (rc=%08x)", rc);
        goto out;
    }
    fsFsClose(&target);
    target_open = false;

    rc = fsOpenReadOnlySaveDataFileSystem(&ro, FsSaveDataSpaceId_User, &ctx->attr);
    if (R_FAILED(rc)) {
        op_fail("Reopen committed save failed (rc=%08x)", rc);
        goto out;
    }
    ro_open = true;
    set_status("Re-verifying committed save (SHA-256)");
    log_line("Reopened committed save; verifying again\n");
    if (!verify_live(&ro, &ctx->source, ctx->buf, "post-commit"))
        goto out;

    char result[96];
    snprintf(result, sizeof(result), "SHA-256 OK - %d files", ctx->source.file_count);
    set_verify_result(result);
    ok = true;
out:
    if (ro_open) fsFsClose(&ro);
    if (target_open) fsFsClose(&target);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Worker entrypoint                                                         */
/* ------------------------------------------------------------------------- */

static void worker_main(void *arg) {
    (void)arg;
    bool ok = false;
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.game_index = g_job.game_index;
    snprintf(g_ctx.key, sizeof(g_ctx.key), "%s", g_job.key);
    snprintf(g_ctx.display, sizeof(g_ctx.display), "%s", g_job.display);
    snprintf(g_ctx.folder, sizeof(g_ctx.folder), "%s", g_job.folder);
    g_ctx.title = g_job.title;
    g_ctx.info = g_job.info;
    g_ctx.attr = g_job.attr;
    g_ctx.buf = (unsigned char *)malloc(OK_SAVE_CHUNK);
    if (!g_ctx.buf) {
        op_fail("Out of memory");
        goto done;
    }

    log_line("Write save started: %s, title %016llX, save %016llX\n",
             g_ctx.display, (unsigned long long)g_ctx.title,
             (unsigned long long)g_ctx.info.save_data_id);

    if (!title_is_closed(g_ctx.title)) {
        op_fail("Game is running; close %.40s completely and refresh", g_ctx.display);
        goto done;
    }

    set_phase(OK_SAVE_PHASE_SCANNING);
    set_status("Validating source save tree");
    {
        char err[160];
        if (!scan_source_tree(g_ctx.folder, &g_ctx.source, err, sizeof(err))) {
            op_fail("%s", err);
            goto done;
        }
        if (g_ctx.source.file_count <= 0) {
            op_fail("Save folder has no files to write");
            goto done;
        }
        log_line("Source tree valid: %d files, %d folders, %llu bytes\n",
                 g_ctx.source.file_count, g_ctx.source.dir_count,
                 (unsigned long long)g_ctx.source.total_bytes);
        set_status("Hashing source save files");
        if (!hash_source_files(g_ctx.folder, &g_ctx.source, g_ctx.buf)) goto done;
    }

    if (!check_cancel()) goto done;
    {
        FsSaveDataAttribute verified;
        memset(&verified, 0, sizeof(verified));
        if (!destination_now(g_ctx.title, g_ctx.info.save_data_id, &g_ctx.attr, &verified))
            goto done;
        g_ctx.attr = verified;
    }
    if (!check_cancel()) goto done;
    {
        FsFileSystem probe;
        memset(&probe, 0, sizeof(probe));
        Result prc = fsOpenReadOnlySaveDataFileSystem(&probe, FsSaveDataSpaceId_User, &g_ctx.attr);
        if (R_FAILED(prc)) {
            op_fail("Launch %.40s once so it creates a save, then return (rc=%08x)",
                    g_ctx.display, prc);
            goto done;
        }
        fsFsClose(&probe);
    }

    set_phase(OK_SAVE_PHASE_BACKING_UP);
    set_status("Creating recovery backup");
    if (!make_backup_root(g_ctx.key, g_ctx.backup_root, sizeof(g_ctx.backup_root),
                          g_ctx.backup_stamp, sizeof(g_ctx.backup_stamp)))
        goto done;
    set_backup_path(g_ctx.backup_root);
    log_line("Recovery backup folder: %s\n", g_ctx.backup_root);
    if (!check_cancel()) goto done;
    set_status("Backing up current save");
    if (!do_backup(&g_ctx)) goto done;
    if (!check_cancel()) goto done;

    if (!title_is_closed(g_ctx.title)) {
        op_fail("Game started during backup; close %.40s and retry", g_ctx.display);
        goto done;
    }
    {
        FsSaveDataAttribute verified;
        memset(&verified, 0, sizeof(verified));
        if (!destination_now(g_ctx.title, g_ctx.info.save_data_id, &g_ctx.attr, &verified))
            goto done;
        g_ctx.attr = verified;
    }

    if (!do_write_verify(&g_ctx)) goto done;

    log_line("Save written and verified: %d files, %llu bytes. Backup: %s\n",
             g_ctx.source.file_count,
             (unsigned long long)g_ctx.source.total_bytes,
             g_ctx.backup_root);
    set_status("Save written and verified");
    ok = true;

done:
    set_phase(ok ? OK_SAVE_PHASE_DONE : OK_SAVE_PHASE_ERROR);
    if (g_ctx.buf) free(g_ctx.buf);
    entrylist_free(&g_ctx.source);
    entrylist_free(&g_ctx.backup);
    g_ctx.buf = NULL;
}

static void reap_thread(void) {
    if (g_thread_active) {
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_thread_active = false;
        memset(&g_thread, 0, sizeof(g_thread));
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void ok_save_init(void) {
    api_ensure();
    if (g_thread_active && phase_is_busy(ok_save_phase())) {
        ok_save_stop();
        reap_thread();
    } else {
        reap_thread();
    }
    mkdir(OK_SAVE_DIR, 0777);
    mkdir(OK_SAVE_BACKUP_DIR, 0777);
    init_game_groups();
    mutexLock(&g_mutex);
    g_phase = OK_SAVE_PHASE_IDLE;
    g_cancel = false;
    g_step = g_total = 0;
    g_bytes_done = g_bytes_total = 0;
    g_status[0] = '\0';
    g_log[0] = '\0';
    g_backup_path[0] = '\0';
    g_verify_result[0] = '\0';
    mutexUnlock(&g_mutex);
    refresh_all();
    set_status("Ready");
}

void ok_save_shutdown(void) {
    api_ensure();
    mutexLock(&g_mutex);
    g_cancel = true;
    mutexUnlock(&g_mutex);
    reap_thread();
    mutexLock(&g_mutex);
    g_phase = OK_SAVE_PHASE_IDLE;
    g_cancel = false;
    mutexUnlock(&g_mutex);
}

void ok_save_refresh(void) {
    api_ensure();
    OkSavePhase p = ok_save_phase();
    if (phase_is_busy(p)) return;
    reap_thread();
    mutexLock(&g_mutex);
    g_phase = OK_SAVE_PHASE_IDLE;
    g_cancel = false;
    g_step = g_total = 0;
    g_bytes_done = g_bytes_total = 0;
    g_status[0] = '\0';
    g_log[0] = '\0';
    g_verify_result[0] = '\0';
    mutexUnlock(&g_mutex);
    refresh_all();
    set_status("Ready");
}

int ok_save_game_count(void) {
    return g_game_count;
}

const char *ok_save_game_key(int index) {
    if (index < 0 || index >= g_game_count) return "";
    return g_games[index].key;
}

const char *ok_save_game_display(int index) {
    if (index < 0 || index >= g_game_count) return "";
    return g_games[index].display;
}

const char *ok_save_game_folder(int index) {
    if (index < 0 || index >= g_game_count) return "";
    return g_games[index].folder;
}

const char *ok_save_game_folder_name(int index) {
    if (index < 0 || index >= g_game_count) return "";
    const char *name = g_games[index].folder_name;
    if (name[0]) return name;
    return path_basename(g_games[index].folder);
}

uint64_t ok_save_game_title_id(int index) {
    if (index < 0 || index >= g_game_count) return 0;
    return g_games[index].title_id;
}

bool ok_save_game_title_overridden(int index) {
    if (index < 0 || index >= g_game_count) return false;
    return g_games[index].title_overridden;
}

bool ok_save_game_has_content(int index) {
    if (index < 0 || index >= g_game_count) return false;
    GameState *g = &g_games[index];
    return g->scan_valid && g->file_count > 0;
}

int ok_save_game_file_count(int index) {
    if (index < 0 || index >= g_game_count) return 0;
    return g_games[index].file_count;
}

unsigned long long ok_save_game_byte_count(int index) {
    if (index < 0 || index >= g_game_count) return 0;
    return (unsigned long long)g_games[index].byte_count;
}

bool ok_save_game_has_override_file(int index) {
    if (index < 0 || index >= g_game_count) return false;
    return g_games[index].has_override_file;
}

int ok_save_game_selected(void) {
    return g_selected_game;
}

void ok_save_select_game(int index) {
    if (index < 0 || index >= g_game_count) return;
    g_selected_game = index;
}

int ok_save_package_count(int game_index) {
    if (game_index < 0 || game_index >= g_game_count) return 0;
    return g_games[game_index].package_count;
}

const char *ok_save_package_label(int game_index, int package_index) {
    if (game_index < 0 || game_index >= g_game_count) return "";
    GameState *g = &g_games[game_index];
    if (package_index < 0 || package_index >= g->package_count) return "";
    return g->packages[package_index].label;
}

const char *ok_save_package_folder_name(int game_index, int package_index) {
    if (game_index < 0 || game_index >= g_game_count) return "";
    GameState *g = &g_games[game_index];
    if (package_index < 0 || package_index >= g->package_count) return "";
    return g->packages[package_index].name;
}

const char *ok_save_package_rel_path(int game_index, int package_index) {
    if (game_index < 0 || game_index >= g_game_count) return "";
    GameState *g = &g_games[game_index];
    if (package_index < 0 || package_index >= g->package_count) return "";
    return g->packages[package_index].rel_path;
}

int ok_save_package_selected(void) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return -1;
    GameState *g = &g_games[g_selected_game];
    if (g->package_count <= 0) return -1;
    if (g->package_sel < 0 || g->package_sel >= g->package_count) return -1;
    return g->package_sel;
}

void ok_save_select_package(int index) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return;
    GameState *g = &g_games[g_selected_game];
    if (index < 0 || index >= g->package_count) return;
    g->package_sel = index;
    apply_selected_package(g_selected_game);
}

int ok_save_target_count(void) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return 0;
    return g_games[g_selected_game].target_count;
}

const char *ok_save_target_label(int index) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return "";
    GameState *g = &g_games[g_selected_game];
    if (index < 0 || index >= g->target_count) return "";
    return g->targets[index].label;
}

int ok_save_target_selected(void) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return -1;
    GameState *g = &g_games[g_selected_game];
    if (g->target_sel < 0 || g->target_sel >= g->target_count) return -1;
    return g->target_sel;
}

void ok_save_select_target(int index) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return;
    GameState *g = &g_games[g_selected_game];
    if (index < 0 || index >= g->target_count) return;
    g->target_sel = index;
    g->selected_id = g->targets[index].info.save_data_id;
}

bool ok_save_game_running(void) {
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return true;
    GameState *g = &g_games[g_selected_game];
    if (!g->title_valid || g->title_id == 0) return true;
    return title_is_running_unknown(g->title_id);
}

bool ok_save_preflight(OkSavePreflight *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (g_selected_game < 0 || g_selected_game >= g_game_count) {
        snprintf(out->message, sizeof(out->message), "No game selected");
        return false;
    }
    GameState *g = &g_games[g_selected_game];
    out->file_count = g->file_count;
    out->bytes = (unsigned long long)g->byte_count;
    out->target_count = g->target_count;
    out->folder_ok = g->scan_valid && g->file_count > 0;
    out->title_ok = g->title_valid && g->title_id != 0;
    out->save_exists = g->target_count > 0;
    out->target_selected = g->target_sel >= 0 && g->target_sel < g->target_count;
    out->game_closed = out->title_ok ? title_is_closed(g->title_id) : false;
    out->ready = out->folder_ok && out->title_ok && out->save_exists &&
                 out->game_closed && out->target_selected;

    if (!out->folder_ok) {
        if (g->scan_error[0])
            snprintf(out->message, sizeof(out->message), "%.150s", g->scan_error);
        else
            snprintf(out->message, sizeof(out->message),
                     "No valid save package found in Save/");
    } else if (!out->title_ok) {
        if (g->has_override_file)
            snprintf(out->message, sizeof(out->message),
                     "title_id.txt / savedata.txt title_id is not valid");
        else
            snprintf(out->message, sizeof(out->message),
                     "No title id for %.80s", g->display);
    } else if (!out->save_exists) {
        if (g->enum_error[0])
            snprintf(out->message, sizeof(out->message),
                     "Launch the game once so it creates a save, then return (%s)",
                     g->enum_error);
        else
            snprintf(out->message, sizeof(out->message),
                     "Launch the game once so it creates a save, then return");
    } else if (!out->game_closed) {
        snprintf(out->message, sizeof(out->message),
                 "Close %.80s completely, then return", g->display);
    } else if (!out->target_selected) {
        snprintf(out->message, sizeof(out->message),
                 "Choose an installed save container");
    } else {
        char sizebuf[24];
        format_size((unsigned long long)g->byte_count, sizebuf, sizeof(sizebuf));
        snprintf(out->message, sizeof(out->message),
                 "Ready: %d files (%s) -> %s", g->file_count, sizebuf,
                 g->targets[g->target_sel].label);
    }
    return out->ready;
}

void ok_save_summary(OkSaveSummary *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    api_ensure();
    out->group_count = g_game_count;
    for (int i = 0; i < g_game_count; i++) {
        const GameState *g = &g_games[i];
        bool has_package = g->scan_valid && g->file_count > 0;
        bool has_title = g->title_valid && g->title_id != 0;
        bool has_save = g->target_count > 0;
        bool has_target = g->target_sel >= 0 && g->target_sel < g->target_count;
        if (has_package) out->package_count++;
        if (has_save) {
            out->save_count++;
            out->any_save = true;
        }
        if (has_package && has_title && has_save && has_target &&
            title_is_closed(g->title_id)) {
            out->ready_count++;
            out->any_ready = true;
        }
    }
}

bool ok_save_start(void) {
    api_ensure();
    if (phase_is_busy(ok_save_phase())) return false;
    reap_thread();

    OkSavePreflight pf;
    if (!ok_save_preflight(&pf) || !pf.ready) {
        char line[256];
        snprintf(line, sizeof(line), "Start refused: %.180s\n", pf.message);
        mutexLock(&g_mutex);
        snprintf(g_status, sizeof(g_status), "Cannot start: %.150s", pf.message);
        log_append_locked(line);
        mutexUnlock(&g_mutex);
        return false;
    }
    if (g_selected_game < 0 || g_selected_game >= g_game_count) return false;
    GameState *g = &g_games[g_selected_game];
    int ti = g->target_sel;
    if (ti < 0 || ti >= g->target_count) return false;

    memset(&g_job, 0, sizeof(g_job));
    g_job.game_index = g_selected_game;
    snprintf(g_job.key, sizeof(g_job.key), "%s", g->key);
    snprintf(g_job.display, sizeof(g_job.display), "%s", g->display);
    snprintf(g_job.folder, sizeof(g_job.folder), "%s",
             g->source_folder[0] ? g->source_folder : g->folder);
    g_job.title = g->title_id;
    g_job.info = g->targets[ti].info;
    g_job.attr = g->targets[ti].attr;

    mutexLock(&g_mutex);
    g_phase = OK_SAVE_PHASE_SCANNING;
    g_cancel = false;
    g_step = g_total = 0;
    g_bytes_done = g_bytes_total = 0;
    g_status[0] = '\0';
    g_log[0] = '\0';
    g_backup_path[0] = '\0';
    g_verify_result[0] = '\0';
    mutexUnlock(&g_mutex);
    set_status("Starting save write");

    memset(&g_thread, 0, sizeof(g_thread));
    Result rc = threadCreate(&g_thread, worker_main, &g_job, NULL,
                             OK_SAVE_STACK_SIZE, OK_SAVE_THREAD_PRIO, -2);
    if (R_FAILED(rc)) {
        mutexLock(&g_mutex);
        g_phase = OK_SAVE_PHASE_IDLE;
        snprintf(g_status, sizeof(g_status), "Error: cannot create worker thread (rc=%08x)", rc);
        log_append_locked("ERROR: cannot create worker thread\n");
        mutexUnlock(&g_mutex);
        return false;
    }
    rc = threadStart(&g_thread);
    if (R_FAILED(rc)) {
        threadClose(&g_thread);
        memset(&g_thread, 0, sizeof(g_thread));
        mutexLock(&g_mutex);
        g_phase = OK_SAVE_PHASE_IDLE;
        snprintf(g_status, sizeof(g_status), "Error: cannot start worker thread (rc=%08x)", rc);
        log_append_locked("ERROR: cannot start worker thread\n");
        mutexUnlock(&g_mutex);
        return false;
    }
    g_thread_active = true;
    return true;
}

void ok_save_stop(void) {
    api_ensure();
    mutexLock(&g_mutex);
    g_cancel = true;
    if (phase_is_busy(g_phase))
        log_append_locked("Stop requested; waiting for worker...\n");
    mutexUnlock(&g_mutex);
}

OkSavePhase ok_save_phase(void) {
    api_ensure();
    mutexLock(&g_mutex);
    OkSavePhase p = g_phase;
    mutexUnlock(&g_mutex);
    return p;
}

bool ok_save_busy(void) {
    return phase_is_busy(ok_save_phase());
}

int ok_save_step(void) {
    api_ensure();
    mutexLock(&g_mutex);
    int v = g_step;
    mutexUnlock(&g_mutex);
    return v;
}

int ok_save_total(void) {
    api_ensure();
    mutexLock(&g_mutex);
    int v = g_total;
    mutexUnlock(&g_mutex);
    return v;
}

unsigned long long ok_save_bytes_done(void) {
    api_ensure();
    mutexLock(&g_mutex);
    unsigned long long v = g_bytes_done;
    mutexUnlock(&g_mutex);
    return v;
}

unsigned long long ok_save_bytes_total(void) {
    api_ensure();
    mutexLock(&g_mutex);
    unsigned long long v = g_bytes_total;
    mutexUnlock(&g_mutex);
    return v;
}

const char *ok_save_status(void) {
    static char out[OK_SAVE_STATUS_SIZE];
    api_ensure();
    mutexLock(&g_mutex);
    memcpy(out, g_status, sizeof(out));
    mutexUnlock(&g_mutex);
    return out;
}

const char *ok_save_log(void) {
    static char out[OK_SAVE_LOG_SIZE];
    api_ensure();
    mutexLock(&g_mutex);
    memcpy(out, g_log, sizeof(out));
    mutexUnlock(&g_mutex);
    return out;
}

const char *ok_save_backup_path(void) {
    static char out[FS_MAX_PATH + 32];
    api_ensure();
    mutexLock(&g_mutex);
    memcpy(out, g_backup_path, sizeof(out));
    mutexUnlock(&g_mutex);
    return out;
}

const char *ok_save_verify_result(void) {
    static char out[96];
    api_ensure();
    mutexLock(&g_mutex);
    memcpy(out, g_verify_result, sizeof(out));
    mutexUnlock(&g_mutex);
    return out;
}
