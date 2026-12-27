/*
 * OunceKnife — Feature 1: install the Switch 2 exFAT driver from SD (offline).
 * Ported from nx2-exfat-installer by JmpCallPoo (main.c InstallFromSd path,
 * log + UI-less flow adapted to an async worker thread with status/log rings).
 */

#include "ok_exfat.h"
#include "ok_exfat_internal.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#define OK_EXFAT_BIP_FAT32_ID       0x0400000000000819ULL
#define OK_EXFAT_BIP_EXFAT_ID       0x040000000000081bULL
#define OK_EXFAT_SYSUPDATE_PORT     55556
#define OK_EXFAT_FW_NAME_MAX        96
#define OK_EXFAT_PATH_MAX           512

#define OK_EXFAT_LOG_LINES          160
#define OK_EXFAT_LOG_LINE_LEN       200
#define OK_EXFAT_LOG_SNAPSHOT_SIZE  16384
#define OK_EXFAT_STATUS_LEN         256

_Static_assert(sizeof(((NsSystemDeliveryInfo *)0)->data) == 0xE0,
               "NsSystemDeliveryInfo::data must be 0xE0 bytes");
_Static_assert(sizeof(NsSystemDeliveryInfo) == 0x100,
               "NsSystemDeliveryInfo must be 0x100 bytes");

typedef struct {
    char name[OK_EXFAT_FW_NAME_MAX];
    char path[OK_EXFAT_PATH_MAX];
} OkExfatFwEntry;

typedef struct {
    OkExfatFwEntry *items;
    int count;
    int cap;
} OkExfatFwTemp;

typedef struct {
    bool has_local_info;
    NsSystemDeliveryInfo local_info;
} OkExfatHostInfo;

typedef struct {
    bool ok;
    bool cancelled;
    Result rc;
    char message[200];
} OkExfatApplyResult;

/* ------------------------------------------------------------------ */
/* State / globals (all prefixed; mutexes are statically initialized) */
/* ------------------------------------------------------------------ */

static bool g_ok_exfat_initialized = false;

static pthread_mutex_t g_ok_exfat_state_mutex = PTHREAD_MUTEX_INITIALIZER;
static OkExfatFwEntry *g_ok_exfat_fw_entries = NULL;
static int g_ok_exfat_fw_count = 0;
static int g_ok_exfat_fw_selected = -1;
static bool g_ok_exfat_nssu_ok = false;
static bool g_ok_exfat_already_exfat = false;
static bool g_ok_exfat_status_known = false;
static bool g_ok_exfat_installed_this_boot = false;
static OkExfatPreflight g_ok_exfat_cached_preflight;

static char g_ok_exfat_run_fw_dir[OK_EXFAT_PATH_MAX];
static char g_ok_exfat_run_fw_name[OK_EXFAT_FW_NAME_MAX];

static pthread_t g_ok_exfat_thread;
static bool g_ok_exfat_thread_created = false;
static atomic_bool g_ok_exfat_thread_running;
static atomic_bool g_ok_exfat_stop_requested;
static atomic_int g_ok_exfat_phase;

static atomic_uint g_ok_exfat_verify_done;
static atomic_uint g_ok_exfat_verify_total;
static atomic_ullong g_ok_exfat_verify_bytes;
static atomic_ullong g_ok_exfat_verify_total_bytes;

static pthread_mutex_t g_ok_exfat_status_mutex = PTHREAD_MUTEX_INITIALIZER;
static char g_ok_exfat_status_buf[OK_EXFAT_STATUS_LEN] = "Idle";
static char g_ok_exfat_status_snapshot[OK_EXFAT_STATUS_LEN];

static pthread_mutex_t g_ok_exfat_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static char g_ok_exfat_log_lines[OK_EXFAT_LOG_LINES][OK_EXFAT_LOG_LINE_LEN];
static size_t g_ok_exfat_log_head = 0;
static size_t g_ok_exfat_log_count = 0;
static char g_ok_exfat_log_snapshot[OK_EXFAT_LOG_SNAPSHOT_SIZE];

/* ------------------------------------------------------------------ */
/* Status + log ring                                                  */
/* ------------------------------------------------------------------ */

static void OkExfatSetStatus(const char *fmt, ...) {
    char buf[OK_EXFAT_STATUS_LEN];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    pthread_mutex_lock(&g_ok_exfat_status_mutex);
    snprintf(g_ok_exfat_status_buf, sizeof(g_ok_exfat_status_buf), "%s", buf);
    pthread_mutex_unlock(&g_ok_exfat_status_mutex);
}

static void OkExfatLogPushLocked(const char *line, size_t len) {
    size_t idx;
    if (g_ok_exfat_log_count < OK_EXFAT_LOG_LINES) {
        idx = (g_ok_exfat_log_head + g_ok_exfat_log_count) % OK_EXFAT_LOG_LINES;
        g_ok_exfat_log_count++;
    } else {
        idx = g_ok_exfat_log_head;
        g_ok_exfat_log_head = (g_ok_exfat_log_head + 1) % OK_EXFAT_LOG_LINES;
    }
    if (len >= OK_EXFAT_LOG_LINE_LEN) len = OK_EXFAT_LOG_LINE_LEN - 1;
    memcpy(g_ok_exfat_log_lines[idx], line, len);
    g_ok_exfat_log_lines[idx][len] = '\0';
}

static void OkExfatLogClear(void) {
    pthread_mutex_lock(&g_ok_exfat_log_mutex);
    g_ok_exfat_log_head = 0;
    g_ok_exfat_log_count = 0;
    pthread_mutex_unlock(&g_ok_exfat_log_mutex);
}

void ok_exfat_log_printf(const char *fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    buf[sizeof(buf) - 1] = '\0';

    pthread_mutex_lock(&g_ok_exfat_log_mutex);
    const char *s = buf;
    while (*s) {
        const char *nl = strchr(s, '\n');
        size_t len = nl ? (size_t)(nl - s) : strlen(s);
        if (len > 0 && s[len - 1] == '\r') len--;
        if (len > 0) {
            OkExfatLogPushLocked(s, len);
        }
        if (!nl) break;
        s = nl + 1;
    }
    pthread_mutex_unlock(&g_ok_exfat_log_mutex);
}

const char *ok_exfat_log(void) {
    pthread_mutex_lock(&g_ok_exfat_log_mutex);
    size_t cap = OK_EXFAT_LOG_SNAPSHOT_SIZE - 1;
    size_t include = 0;
    size_t need = 0;
    for (size_t n = g_ok_exfat_log_count; n > 0; n--) {
        const char *ln = g_ok_exfat_log_lines[(g_ok_exfat_log_head + n - 1) % OK_EXFAT_LOG_LINES];
        size_t l = strlen(ln);
        size_t add = l + (include ? 1 : 0);
        if (need + add > cap) break;
        need += add;
        include++;
    }
    size_t start = g_ok_exfat_log_count - include;
    size_t pos = 0;
    for (size_t i = start; i < g_ok_exfat_log_count; i++) {
        const char *ln = g_ok_exfat_log_lines[(g_ok_exfat_log_head + i) % OK_EXFAT_LOG_LINES];
        size_t l = strlen(ln);
        if (i > start) g_ok_exfat_log_snapshot[pos++] = '\n';
        memcpy(g_ok_exfat_log_snapshot + pos, ln, l);
        pos += l;
    }
    g_ok_exfat_log_snapshot[pos] = '\0';
    pthread_mutex_unlock(&g_ok_exfat_log_mutex);
    return g_ok_exfat_log_snapshot;
}

const char *ok_exfat_status(void) {
    pthread_mutex_lock(&g_ok_exfat_status_mutex);
    snprintf(g_ok_exfat_status_snapshot, sizeof(g_ok_exfat_status_snapshot), "%s", g_ok_exfat_status_buf);
    pthread_mutex_unlock(&g_ok_exfat_status_mutex);
    return g_ok_exfat_status_snapshot;
}

/* ------------------------------------------------------------------ */
/* Stop flag + verification progress                                  */
/* ------------------------------------------------------------------ */

bool ok_exfat_stop_requested(void) {
    return atomic_load(&g_ok_exfat_stop_requested);
}

static void OkExfatResetVerifyProgress(void) {
    atomic_store(&g_ok_exfat_verify_done, 0);
    atomic_store(&g_ok_exfat_verify_total, 0);
    atomic_store(&g_ok_exfat_verify_bytes, 0);
    atomic_store(&g_ok_exfat_verify_total_bytes, 0);
}

void ok_exfat_verify_begin(unsigned int total_count, unsigned long long total_bytes) {
    atomic_store(&g_ok_exfat_verify_total, total_count);
    atomic_store(&g_ok_exfat_verify_total_bytes, total_bytes);
    atomic_store(&g_ok_exfat_verify_done, 0);
    atomic_store(&g_ok_exfat_verify_bytes, 0);
}

void ok_exfat_verify_update(unsigned int done_count, unsigned long long done_bytes) {
    if (done_count <= atomic_load(&g_ok_exfat_verify_total)) {
        atomic_store(&g_ok_exfat_verify_done, done_count);
    }
    if (done_bytes <= atomic_load(&g_ok_exfat_verify_total_bytes)) {
        atomic_store(&g_ok_exfat_verify_bytes, done_bytes);
    }
}

void ok_exfat_verify_progress(unsigned int *done, unsigned int *total,
                              unsigned long long *bytes, unsigned long long *total_bytes) {
    if (done) *done = atomic_load(&g_ok_exfat_verify_done);
    if (total) *total = atomic_load(&g_ok_exfat_verify_total);
    if (bytes) *bytes = atomic_load(&g_ok_exfat_verify_bytes);
    if (total_bytes) *total_bytes = atomic_load(&g_ok_exfat_verify_total_bytes);
}

/* ------------------------------------------------------------------ */
/* Filesystem helpers                                                 */
/* ------------------------------------------------------------------ */

static char *OkExfatTrimStr(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static bool OkExfatEndsWith(const char *s, const char *suffix) {
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    return slen >= suflen && strcmp(s + slen - suflen, suffix) == 0;
}

static void OkExfatBasename(const char *path, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!path) return;
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    const char *last = slash;
    if (bslash && (!last || bslash > last)) last = bslash;
    const char *base = last ? last + 1 : path;
    snprintf(out, out_sz, "%.*s", (int)(out_sz - 1), base);
}

static bool OkExfatDirContainsCnmt(const char *path) {
    DIR *d = opendir(path);
    if (!d) return false;
    bool has = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *n = ent->d_name;
        if (n[0] == '.') continue;
        if (OkExfatEndsWith(n, ".cnmt")) {
            has = true;
            break;
        }
    }
    closedir(d);
    return has;
}

static bool OkExfatDirHasNca(const char *path) {
    DIR *d = opendir(path);
    if (!d) return false;
    bool has = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *n = ent->d_name;
        if (n[0] == '.') continue;
        if (OkExfatEndsWith(n, ".nca")) {
            char full[OK_EXFAT_CATALOG_MAX_PATH];
            if (snprintf(full, sizeof(full), "%s/%s", path, n) >= (int)sizeof(full)) continue;
            struct stat st;
            if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
                has = true;
                break;
            }
        }
    }
    closedir(d);
    return has;
}

/* ------------------------------------------------------------------ */
/* Firmware folder discovery                                          */
/* ------------------------------------------------------------------ */

static bool OkExfatFwTempAdd(OkExfatFwTemp *list, const char *name, const char *path) {
    if (!name || !path || name[0] == '\0' || path[0] == '\0') return false;
    if (strlen(name) >= OK_EXFAT_FW_NAME_MAX || strlen(path) >= OK_EXFAT_PATH_MAX) return false;
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].path, path) == 0) return true;
    }
    if (list->count == list->cap) {
        int ncap = list->cap ? list->cap * 2 : 8;
        OkExfatFwEntry *ni = realloc(list->items, (size_t)ncap * sizeof(*ni));
        if (!ni) return false;
        list->items = ni;
        list->cap = ncap;
    }
    OkExfatFwEntry *e = &list->items[list->count++];
    snprintf(e->name, sizeof(e->name), "%s", name);
    snprintf(e->path, sizeof(e->path), "%s", path);
    return true;
}

static int OkExfatFwCmp(const void *a, const void *b) {
    const OkExfatFwEntry *ea = (const OkExfatFwEntry *)a;
    const OkExfatFwEntry *eb = (const OkExfatFwEntry *)b;
    return strcmp(ea->name, eb->name);
}

static void OkExfatScanSw2Tree(const char *root, const char *rel, int depth,
                               OkExfatFwTemp *list) {
    if (depth > 8) return;
    char path[OK_EXFAT_PATH_MAX];
    int pn = rel[0] ? snprintf(path, sizeof(path), "%s/%s", root, rel)
                    : snprintf(path, sizeof(path), "%s", root);
    if (pn <= 0 || (size_t)pn >= sizeof(path)) return;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return;

    if (OkExfatDirContainsCnmt(path)) {
        char name[OK_EXFAT_FW_NAME_MAX];
        if (rel[0]) snprintf(name, sizeof(name), "%.95s", rel);
        else snprintf(name, sizeof(name), "SW2FW");
        OkExfatFwTempAdd(list, name, path);
        return;
    }

    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *n = ent->d_name;
        if (n[0] == '.') continue;
        char full[OK_EXFAT_PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", path, n) >= (int)sizeof(full)) continue;
        struct stat cst;
        if (stat(full, &cst) != 0 || !S_ISDIR(cst.st_mode)) continue;
        char child[256];
        int cn = rel[0] ? snprintf(child, sizeof(child), "%s/%s", rel, n)
                        : snprintf(child, sizeof(child), "%s", n);
        if (cn <= 0 || (size_t)cn >= sizeof(child)) continue;
        OkExfatScanSw2Tree(root, child, depth + 1, list);
    }
    closedir(d);
}

static void OkExfatScanFirmwares(OkExfatFwTemp *list) {
    memset(list, 0, sizeof(*list));

    /* New layout: exfat/SW2FW/<anything>/ (recursive; folder containing .cnmt). */
    char sw2_root[OK_EXFAT_PATH_MAX];
    snprintf(sw2_root, sizeof(sw2_root), "%s/SW2FW", OK_EXFAT_DIR);
    OkExfatScanSw2Tree(sw2_root, "", 0, list);

    /* Legacy layout: exfat/firmwares/<NAME>/. */
    char fw_root[OK_EXFAT_PATH_MAX];
    snprintf(fw_root, sizeof(fw_root), "%s/firmwares", OK_EXFAT_DIR);
    DIR *d = opendir(fw_root);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            const char *n = ent->d_name;
            if (n[0] == '.' || strlen(n) >= OK_EXFAT_FW_NAME_MAX) continue;
            char cand[OK_EXFAT_PATH_MAX];
            if (snprintf(cand, sizeof(cand), "%s/%s", fw_root, n) >= (int)sizeof(cand)) continue;
            struct stat st;
            if (stat(cand, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (!OkExfatDirContainsCnmt(cand)) continue;
            OkExfatFwTempAdd(list, n, cand);
        }
        closedir(d);
    }

    /* Optional explicit exfat/fw_dir: a firmware directory or a text file with a path. */
    char fwd[OK_EXFAT_PATH_MAX];
    snprintf(fwd, sizeof(fwd), "%s/fw_dir", OK_EXFAT_DIR);
    struct stat st;
    if (stat(fwd, &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            if (OkExfatDirContainsCnmt(fwd)) {
                OkExfatFwTempAdd(list, "fw_dir", fwd);
            }
        } else if (S_ISREG(st.st_mode)) {
            FILE *f = fopen(fwd, "rb");
            if (f) {
                char buf[OK_EXFAT_PATH_MAX];
                size_t n = fread(buf, 1, sizeof(buf) - 1, f);
                fclose(f);
                buf[n] = '\0';
                for (size_t i = 0; i < n; i++) {
                    if (buf[i] == '\n' || buf[i] == '\r') {
                        buf[i] = '\0';
                        break;
                    }
                }
                char *p = OkExfatTrimStr(buf);
                if (*p) {
                    char resolved[OK_EXFAT_PATH_MAX];
                    int rn;
                    if (strncmp(p, "sdmc:/", 6) == 0) {
                        rn = snprintf(resolved, sizeof(resolved), "%s", p);
                    } else if (p[0] == '/') {
                        rn = snprintf(resolved, sizeof(resolved), "sdmc:%s", p);
                    } else {
                        rn = snprintf(resolved, sizeof(resolved), "%s/%s", OK_EXFAT_DIR, p);
                    }
                    if (rn > 0 && (size_t)rn < sizeof(resolved)) {
                        struct stat dst;
                        if (stat(resolved, &dst) == 0 && S_ISDIR(dst.st_mode) &&
                            OkExfatDirContainsCnmt(resolved)) {
                            char base[OK_EXFAT_FW_NAME_MAX];
                            OkExfatBasename(resolved, base, sizeof(base));
                            OkExfatFwTempAdd(list, base[0] ? base : "fw_dir", resolved);
                        }
                    }
                }
            }
        }
    }

    if (list->count > 1) {
        qsort(list->items, (size_t)list->count, sizeof(OkExfatFwEntry), OkExfatFwCmp);
    }
}

/* ------------------------------------------------------------------ */
/* Preflight / environment probing                                    */
/* ------------------------------------------------------------------ */

static bool OkExfatVersionIs23_0_1(u32 ver) {
    if (ver == 0) return false;
    /* CNMT version encoding: bits 31-26 major, 25-20 minor, 19-16 micro,
     * 15-0 relstep/build (23.0.1 = 0x5c01753c in real firmware metadata). */
    u32 major = (ver >> 26) & 0x3fu;
    u32 minor = (ver >> 20) & 0x3fu;
    u32 micro = (ver >> 16) & 0xfu;
    return major == 23 && minor == 0 && micro == 1;
}

static bool OkExfatNameLooks23_0_1(const char *name) {
    if (!name) return false;
    char low[OK_EXFAT_FW_NAME_MAX];
    size_t len = strlen(name);
    if (len >= sizeof(low)) len = sizeof(low) - 1;
    for (size_t i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[len] = '\0';
    return strstr(low, "23.0.1") != NULL ||
           strstr(low, "23_0_1") != NULL ||
           strstr(low, "23-0-1") != NULL ||
           strstr(low, "2301") != NULL;
}

static bool OkExfatShortcutPresent(const char *fw_dir) {
    const char *dirs[2] = { OK_EXFAT_DIR, fw_dir };
    for (int i = 0; i < 2; i++) {
        const char *d = dirs[i];
        if (!d || d[0] == '\0') continue;
        char p[OK_EXFAT_PATH_MAX + 32];
        NsSystemDeliveryInfo di;
        snprintf(p, sizeof(p), "%s/delivery_info.bin", d);
        if (ok_exfat_read_delivery_info_file(p, &di, false)) return true;
        u8 key[32];
        snprintf(p, sizeof(p), "%s/hmac_key.bin", d);
        if (ok_exfat_read_hmac_key_file(p, key, false)) {
            memset(key, 0, sizeof(key));
            return true;
        }
        snprintf(p, sizeof(p), "%s/hmac_key.txt", d);
        if (ok_exfat_read_hmac_key_file(p, key, false)) {
            memset(key, 0, sizeof(key));
            return true;
        }
    }
    return false;
}

static void OkExfatProbeEnvironment(void) {
    bool nssu_ok = false;
    bool already = false;
    bool known = false;

    Result rc_nssu = nssuInitialize();
    if (R_SUCCEEDED(rc_nssu)) {
        nssu_ok = true;
        nssuExit();
    }

    /* Probe 1: ns SystemDeliveryInfo has_exfat flag. */
    Result rc_ns = nsInitialize();
    if (R_SUCCEEDED(rc_ns)) {
        NsSystemDeliveryInfo info;
        memset(&info, 0, sizeof(info));
        if (R_SUCCEEDED(nsGetSystemDeliveryInfo(&info))) {
            known = true;
            if (info.data.has_exfat & 1) already = true;
        }
        nsExit();
    }

    /* Probe 2: exFAT BootImagePackage installed in BuiltInSystem NCM. */
    Result rc_ncm = ncmInitialize();
    if (R_SUCCEEDED(rc_ncm)) {
        NcmContentMetaDatabase db = {0};
        if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db, NcmStorageId_BuiltInSystem))) {
            NcmContentMetaKey keys[16] = {0};
            s32 total = 0, written = 0;
            Result rc_list = ncmContentMetaDatabaseList(&db, &total, &written, keys, 16,
                                                        NcmContentMetaType_BootImagePackage,
                                                        0, 0, UINT64_MAX,
                                                        NcmContentInstallType_Full);
            if (R_SUCCEEDED(rc_list)) {
                known = true;
                for (s32 i = 0; i < written; i++) {
                    if (keys[i].id == OK_EXFAT_BIP_EXFAT_ID) already = true;
                }
            }
            ncmContentMetaDatabaseClose(&db);
        }
        ncmExit();
    }

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    g_ok_exfat_nssu_ok = nssu_ok;
    g_ok_exfat_already_exfat = already;
    g_ok_exfat_status_known = known;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
}

static void OkExfatComputePreflight(OkExfatPreflight *out) {
    memset(out, 0, sizeof(*out));

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    out->nssu_ok = g_ok_exfat_nssu_ok;
    out->already_exfat = g_ok_exfat_already_exfat || g_ok_exfat_installed_this_boot;
    out->exfat_status_known = g_ok_exfat_status_known || g_ok_exfat_installed_this_boot;
    int count = g_ok_exfat_fw_count;
    int sel = (g_ok_exfat_fw_count > 0 && g_ok_exfat_fw_selected >= 0 &&
               g_ok_exfat_fw_selected < g_ok_exfat_fw_count) ? g_ok_exfat_fw_selected : -1;
    char path[OK_EXFAT_PATH_MAX] = {0};
    char name[OK_EXFAT_FW_NAME_MAX] = {0};
    if (sel >= 0 && g_ok_exfat_fw_entries) {
        snprintf(path, sizeof(path), "%s", g_ok_exfat_fw_entries[sel].path);
        snprintf(name, sizeof(name), "%s", g_ok_exfat_fw_entries[sel].name);
    }
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);

    out->fw_count = count;
    out->fw_folder_ok = (sel >= 0);
    if (sel >= 0) {
        snprintf(out->firmware_name, sizeof(out->firmware_name), "%s", name);
        u64 tid = 0;
        u32 ver = 0;
        bool has_exfat = false;
        bool peek_ok = ok_exfat_catalog_peek_sysupdate(path, &tid, &ver, &has_exfat);
        bool has_nca = OkExfatDirHasNca(path);
        out->firmware_ok = peek_ok && has_nca;
        out->firmware_has_exfat = peek_ok && has_exfat;
        out->firmware_is_23_0_1 = (peek_ok && OkExfatVersionIs23_0_1(ver)) ||
                                  OkExfatNameLooks23_0_1(name);
    }

    bool shortcut = OkExfatShortcutPresent(sel >= 0 ? path : NULL);
    bool prod_ok = ok_exfat_keys_prod_keys_usable(OK_EXFAT_DIR);
    out->keys_ok = prod_ok || shortcut;
    bool nx1 = ok_exfat_keys_sw1_fw_present(OK_EXFAT_DIR);
    out->sw1_fw_ok = shortcut || nx1;
}

static void OkExfatUpdateCachedPreflight(void) {
    OkExfatPreflight p;
    OkExfatComputePreflight(&p);
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    g_ok_exfat_cached_preflight = p;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
}

/* ------------------------------------------------------------------ */
/* DeliveryInfo validation / signing                                  */
/* ------------------------------------------------------------------ */

static void OkExfatFormatHostIp(u32 host_ip, char *buf, size_t sz) {
    snprintf(buf, sz, "%u.%u.%u.%u",
             (host_ip >> 24) & 0xffu,
             (host_ip >> 16) & 0xffu,
             (host_ip >> 8) & 0xffu,
             host_ip & 0xffu);
}

static bool OkExfatValidatePeerInfo(const OkExfatHostInfo *d, const NsSystemDeliveryInfo *peer) {
    ok_exfat_log_printf("DeliveryInfo:\n");
    ok_exfat_log_printf("  version=0x%08x sysup_id=0x%016llx var=%u plat=%u has_exfat=%u\n",
                        peer->data.system_update_version,
                        (unsigned long long)peer->data.system_update_id,
                        peer->data.firmware_variation_id,
                        peer->data.system_delivery_info_platform,
                        peer->data.has_exfat);

    if (!(peer->data.has_exfat & 1)) {
        ok_exfat_log_printf("ERROR: DeliveryInfo advertises has_exfat=0\n");
        return false;
    }
    if (peer->data.system_delivery_info_platform != 1) {
        ok_exfat_log_printf("ERROR: platform=%u (!= 1 Ounce)\n",
                            peer->data.system_delivery_info_platform);
        return false;
    }
    if (d->has_local_info && peer->data.system_update_version < d->local_info.data.system_update_version) {
        ok_exfat_log_printf("ERROR: server/package version (0x%08x) < local (0x%08x)\n",
                            peer->data.system_update_version,
                            d->local_info.data.system_update_version);
        return false;
    }
    return true;
}

static bool OkExfatSignDeliveryInfoWithHmacKey(const OkExfatHostInfo *d,
                                               const OkExfatFirmwareCatalog *cat,
                                               const u8 hmac_key[32],
                                               NsSystemDeliveryInfo *out) {
    memset(out, 0, sizeof(*out));
    out->data.system_delivery_protocol_version = 1;
    out->data.application_delivery_protocol_version = 1;
    out->data.has_exfat = 1;
    out->data.system_update_version = cat->sysupdate_version;
    out->data.old_system_update_id = 0x0100000000000816ULL;
    out->data.firmware_variation_id = d->has_local_info ? d->local_info.data.firmware_variation_id : 12;
    out->data.updatable_firmware_group_id = d->has_local_info ? d->local_info.data.updatable_firmware_group_id : 8;
    out->data.platform_region = d->has_local_info ? d->local_info.data.platform_region : 0;
    out->data.system_delivery_info_platform = 1; /* Ounce / Switch 2 */
    out->data.system_update_id_flag = 1;
    out->data.system_update_id = cat->sysupdate_id;

    hmacSha256CalculateMac(out->hmac, hmac_key, 32, &out->data, sizeof(out->data));
    return OkExfatValidatePeerInfo(d, out);
}

static bool OkExfatLoadOrBuildDeliveryInfo(const OkExfatHostInfo *d,
                                           const char *data_dir,
                                           const char *fw_dir,
                                           const OkExfatFirmwareCatalog *cat,
                                           NsSystemDeliveryInfo *out) {
    memset(out, 0, sizeof(*out));

    char di_paths[2][OK_EXFAT_CATALOG_MAX_PATH + 32];
    snprintf(di_paths[0], sizeof(di_paths[0]), "%s/delivery_info.bin", fw_dir);
    snprintf(di_paths[1], sizeof(di_paths[1]), "%s/delivery_info.bin", data_dir);

    for (size_t i = 0; i < 2; i++) {
        NsSystemDeliveryInfo cand = {0};
        if (ok_exfat_read_delivery_info_file(di_paths[i], &cand, true)) {
            ok_exfat_log_printf("Loaded DeliveryInfo from %s\n", di_paths[i]);
            if (!OkExfatValidatePeerInfo(d, &cand)) return false;
            if (cand.data.system_update_version != cat->sysupdate_version ||
                cand.data.system_update_id != cat->sysupdate_id) {
                ok_exfat_log_printf("ERROR: delivery_info.bin (ver=0x%08x id=0x%016llx) does not match SD firmware (ver=0x%08x id=0x%016llx)\n",
                                    cand.data.system_update_version,
                                    (unsigned long long)cand.data.system_update_id,
                                    cat->sysupdate_version,
                                    (unsigned long long)cat->sysupdate_id);
                return false;
            }
            *out = cand;
            return true;
        }
    }

    char hk_paths[4][OK_EXFAT_CATALOG_MAX_PATH + 32];
    snprintf(hk_paths[0], sizeof(hk_paths[0]), "%s/hmac_key.bin", data_dir);
    snprintf(hk_paths[1], sizeof(hk_paths[1]), "%s/hmac_key.txt", data_dir);
    snprintf(hk_paths[2], sizeof(hk_paths[2]), "%s/hmac_key.bin", fw_dir);
    snprintf(hk_paths[3], sizeof(hk_paths[3]), "%s/hmac_key.txt", fw_dir);

    for (size_t i = 0; i < 4; i++) {
        u8 hmac_key[32];
        if (!ok_exfat_read_hmac_key_file(hk_paths[i], hmac_key, true)) continue;

        if (d->has_local_info) {
            u8 check_mac[32];
            hmacSha256CalculateMac(check_mac, hmac_key, sizeof(hmac_key),
                                   &d->local_info.data, sizeof(d->local_info.data));
            bool match = (memcmp(check_mac, d->local_info.hmac, sizeof(check_mac)) == 0);
            memset(check_mac, 0, sizeof(check_mac));
            if (!match) {
                memset(hmac_key, 0, sizeof(hmac_key));
                ok_exfat_log_printf("ERROR: HMAC key in %s failed verification against local nsGetSystemDeliveryInfo\n",
                                    hk_paths[i]);
                return false;
            }
            ok_exfat_log_printf("Verified HMAC key (%s) against local SystemDeliveryInfo\n", hk_paths[i]);
        } else {
            ok_exfat_log_printf("Loaded HMAC key from %s\n", hk_paths[i]);
        }

        bool ok = OkExfatSignDeliveryInfoWithHmacKey(d, cat, hmac_key, out);
        memset(hmac_key, 0, sizeof(hmac_key));
        return ok;
    }

    u8 extracted_key[32];
    if (ok_exfat_keys_get_hmac_key_from_sd(extracted_key, data_dir,
                                           d->has_local_info ? &d->local_info : NULL)) {
        bool ok = OkExfatSignDeliveryInfoWithHmacKey(d, cat, extracted_key, out);
        memset(extracted_key, 0, sizeof(extracted_key));
        return ok;
    }

    if (!ok_exfat_stop_requested()) {
        ok_exfat_log_printf("Missing Switch 1 key material or DeliveryInfo on SD!\n");
        ok_exfat_log_printf("Provide one of the following on SD:\n");
        ok_exfat_log_printf("  1. %s/SW1 ProdKeys/prod.keys + %s/SW1FW/ (unpacked Switch 1 firmware)\n", data_dir, data_dir);
        ok_exfat_log_printf("  2. %s/delivery_info.bin (or %s/delivery_info.bin)\n", data_dir, fw_dir);
        ok_exfat_log_printf("  3. %s/hmac_key.bin or hmac_key.txt (32 raw bytes or 64 hex chars)\n", data_dir);
    }
    return false;
}

static bool OkExfatPrepareExfatReceiveFlag(const OkExfatHostInfo *host) {
    bool local_has = host->has_local_info && (host->local_info.data.has_exfat & 1);
    bool already_cached = false;
    bool known_cached = false;
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    already_cached = g_ok_exfat_already_exfat;
    known_cached = g_ok_exfat_status_known;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);

    if (already_cached || local_has) {
        ok_exfat_log_printf("ERROR: 0x040000000000081b (exFAT) is already installed! Refusing to flash it again.\n");
        return false;
    }
    if (!known_cached) {
        ok_exfat_log_printf("ERROR: could not verify that exFAT is absent! Refusing to install.\n");
        return false;
    }

    Result rc = nssuNotifyExFatDriverDownloadedForDebug();
    ok_exfat_log_printf("nssuNotifyExFatDriverDownloadedForDebug(): rc=0x%x\n", rc);
    if (R_FAILED(rc)) {
        ok_exfat_log_printf("Failed to enable local exFAT flag (rc=0x%x).\n", rc);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Receive + apply via ns:su                                          */
/* ------------------------------------------------------------------ */

static OkExfatApplyResult OkExfatExecuteReceiveAndApply(u32 server_ip_host,
                                                        const NsSystemDeliveryInfo *peer_info,
                                                        const OkExfatHostInfo *host) {
    (void)host;
    OkExfatApplyResult res;
    memset(&res, 0, sizeof(res));

    NsSystemUpdateControl ctrl = {0};
    Result rc = nssuOpenSystemUpdateControl(&ctrl);
    ok_exfat_log_printf("nssuOpenSystemUpdateControl: rc=0x%x\n", rc);
    if (R_FAILED(rc)) {
        res.rc = rc;
        snprintf(res.message, sizeof(res.message), "nssuOpenSystemUpdateControl failed (rc=0x%x)", (unsigned)rc);
        return res;
    }

    rc = nssuControlSetupToReceiveSystemUpdate(&ctrl);
    ok_exfat_log_printf("nssuControlSetupToReceiveSystemUpdate: rc=0x%x\n", rc);
    if (R_FAILED(rc)) {
        nssuControlClose(&ctrl);
        res.rc = rc;
        snprintf(res.message, sizeof(res.message), "nssuControlSetupToReceiveSystemUpdate failed (rc=0x%x)", (unsigned)rc);
        return res;
    }

    char ipbuf[32];
    OkExfatFormatHostIp(server_ip_host, ipbuf, sizeof(ipbuf));
    ok_exfat_log_printf("Connecting to %s:%u via RequestReceiveSystemUpdate...\n", ipbuf, OK_EXFAT_SYSUPDATE_PORT);

    AsyncResult async = {0};
    rc = nssuControlRequestReceiveSystemUpdate(&ctrl, &async, server_ip_host, OK_EXFAT_SYSUPDATE_PORT, peer_info);
    ok_exfat_log_printf("nssuControlRequestReceiveSystemUpdate: rc=0x%x\n", rc);
    if (R_FAILED(rc)) {
        nssuControlClose(&ctrl);
        res.rc = rc;
        snprintf(res.message, sizeof(res.message), "nssuControlRequestReceiveSystemUpdate failed (rc=0x%x)", (unsigned)rc);
        return res;
    }

    s64 last_cur = -1, last_tot = -1, last_log_cur = -1;
    u32 last_metas = 0, last_contents = 0;
    u64 last_nim_bytes = 0;
    u64 tick = 0;
    bool cancelled = false;

    while (true) {
        if (ok_exfat_stop_requested()) {
            ok_exfat_log_printf("Cancelling receive...\n");
            asyncResultCancel(&async);
            cancelled = true;
            break;
        }

        u32 metas = ok_exfat_nim_meta_served();
        u32 contents = ok_exfat_nim_content_served();
        u64 nim_bytes = ok_exfat_nim_bytes();
        if (metas != last_metas || contents != last_contents ||
            (nim_bytes >= last_nim_bytes + (512u * 1024u))) {
            last_metas = metas;
            last_contents = contents;
            last_nim_bytes = nim_bytes;
            ok_exfat_log_printf("  Local nim: metas=%u files=%u streamed=%llu B\n",
                                metas, contents, (unsigned long long)nim_bytes);
        }

        NsSystemUpdateProgress prog = {0};
        if (R_SUCCEEDED(nssuControlGetReceiveProgress(&ctrl, &prog))) {
            if (prog.current_size != last_cur || prog.total_size != last_tot || (tick % 20 == 0)) {
                last_cur = prog.current_size;
                last_tot = prog.total_size;
                bool log_now = (tick == 0) || (tick % 10 == 0) || (last_log_cur < 0) ||
                               (prog.current_size > last_log_cur + (1024 * 1024)) ||
                               (prog.total_size > 0 && prog.current_size == prog.total_size &&
                                prog.current_size != last_log_cur);
                if (log_now) {
                    last_log_cur = prog.current_size;
                    if (prog.total_size > 0) {
                        double pct = (100.0 * (double)prog.current_size) / (double)prog.total_size;
                        ok_exfat_log_printf("  Received: %lld / %lld bytes (%.1f%%)\n",
                                            (long long)prog.current_size,
                                            (long long)prog.total_size, pct);
                    } else {
                        ok_exfat_log_printf("  Received: %lld bytes\n", (long long)prog.current_size);
                    }
                }
            }
        }

        if (R_SUCCEEDED(asyncResultWait(&async, 100000000ULL))) {
            break;
        }
        tick++;
    }

    Result get_rc = asyncResultGet(&async);

    /* IMPORTANT: keep `async` open until AFTER ApplyReceivedUpdate!
       Closing async.s triggers ~AsyncReceiveSystemUpdateTask (0x14005c in ns),
       which destroys the received task and makes ApplyReceivedUpdate fail with 0xc810. */
    bool has_recv = false, has_dl = false;
    Result has_rc = 0, dl_rc = 0, prog_rc = 0;
    NsSystemUpdateProgress final_prog = {0};

    int tries = R_SUCCEEDED(get_rc) ? 10 : 1;
    for (int t = 0; t < tries; t++) {
        has_rc = nssuControlHasReceived(&ctrl, &has_recv);
        dl_rc = nssuControlHasDownloaded(&ctrl, &has_dl);
        prog_rc = nssuControlGetReceiveProgress(&ctrl, &final_prog);
        if (R_SUCCEEDED(has_rc) && has_recv) break;
        if (t + 1 < tries) svcSleepThread(200000000ULL);
    }

    ok_exfat_log_printf("Receive complete: get_rc=0x%x | HasReceived(0x%x)=%d | HasDownloaded(0x%x)=%d | Prog(0x%x)=%lld/%lld\n",
                        (unsigned)get_rc, (unsigned)has_rc, has_recv ? 1 : 0,
                        (unsigned)dl_rc, has_dl ? 1 : 0, (unsigned)prog_rc,
                        (long long)final_prog.current_size, (long long)final_prog.total_size);

    if (R_SUCCEEDED(get_rc) && !cancelled) {
        if (!has_recv) {
            ok_exfat_log_printf("Note: HasReceived=0 despite get_rc=0x0 (has_dl=%d). ApplyReceivedUpdate checks state==3 directly.\n",
                                has_dl ? 1 : 0);
        }
        atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_APPLYING);
        OkExfatSetStatus("Applying exFAT BootImagePackage...");
        ok_exfat_log_printf("Transfer OK! Applying via the official updater...\n");

        Result apply_rc = nssuControlApplyReceivedUpdate(&ctrl);
        bool applied = false;
        if (R_SUCCEEDED(apply_rc)) {
            ok_exfat_log_printf("SUCCESS! nssuControlApplyReceivedUpdate: rc=0x0\n");
            ok_exfat_log_printf("BootImagePackageExFat flashed by the official updater.\n");
            res.ok = true;
            applied = true;
        } else {
            ok_exfat_log_printf("nssuControlApplyReceivedUpdate: rc=0x%x\n", (unsigned)apply_rc);
            res.rc = apply_rc;
            if (has_dl) {
                ok_exfat_log_printf("ApplyReceivedUpdate failed, but HasDownloaded=1. Trying ApplyDownloadedUpdate...\n");
                Result dl_apply_rc = nssuControlApplyDownloadedUpdate(&ctrl);
                ok_exfat_log_printf("nssuControlApplyDownloadedUpdate: rc=0x%x\n", (unsigned)dl_apply_rc);
                if (R_SUCCEEDED(dl_apply_rc)) {
                    ok_exfat_log_printf("SUCCESS! nssuControlApplyDownloadedUpdate: rc=0x0\n");
                    res.ok = true;
                    applied = true;
                    res.rc = 0;
                } else {
                    snprintf(res.message, sizeof(res.message),
                             "ApplyReceivedUpdate failed (0x%x); ApplyDownloadedUpdate failed (0x%x)",
                             (unsigned)apply_rc, (unsigned)dl_apply_rc);
                }
            } else {
                snprintf(res.message, sizeof(res.message),
                         "nssuControlApplyReceivedUpdate failed (rc=0x%x)", (unsigned)apply_rc);
            }
        }
        if (!applied && res.message[0] == '\0') {
            snprintf(res.message, sizeof(res.message), "Applying the received update failed.");
        }
    } else {
        ok_exfat_log_printf("Receive failed (skipping apply).\n");
        res.rc = get_rc;
        if (res.message[0] == '\0') {
            snprintf(res.message, sizeof(res.message), "Receive failed (rc=0x%x)", (unsigned)get_rc);
        }
        char err_buf[160];
        ok_exfat_nim_copy_last_error(err_buf, sizeof(err_buf));
        if (err_buf[0] != '\0') {
            ok_exfat_log_printf("Local nim error: %s\n", err_buf);
        }
    }

    if (cancelled || R_FAILED(get_rc)) {
        asyncResultClose(&async);
    } else {
        serviceClose(&async.s);
        eventClose(&async.event);
    }

    nssuControlClose(&ctrl);

    if (cancelled) {
        res.ok = false;
        res.cancelled = true;
        res.rc = 0;
        snprintf(res.message, sizeof(res.message), "Cancelled by user.");
    }
    return res;
}

/* ------------------------------------------------------------------ */
/* Worker thread                                                      */
/* ------------------------------------------------------------------ */

static void *OkExfatWorker(void *arg) {
    (void)arg;

    OkExfatFirmwareCatalog cat;
    memset(&cat, 0, sizeof(cat));
    char err[200];
    err[0] = '\0';
    bool ok = false;
    bool ns_inited = false;
    bool nssu_inited = false;
    bool socket_inited = false;
    bool nim_started = false;

    OkExfatHostInfo host;
    memset(&host, 0, sizeof(host));
    NsSystemDeliveryInfo delivery_info;
    memset(&delivery_info, 0, sizeof(delivery_info));

    atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_VERIFYING);
    OkExfatSetStatus("Verifying firmware and key material...");
    OkExfatResetVerifyProgress();

    ok_exfat_log_printf("Starting offline exFAT install from SD\n");
    char fw_dir[OK_EXFAT_PATH_MAX];
    char fw_name[OK_EXFAT_FW_NAME_MAX];
    snprintf(fw_dir, sizeof(fw_dir), "%s", g_ok_exfat_run_fw_dir);
    snprintf(fw_name, sizeof(fw_name), "%s", g_ok_exfat_run_fw_name);
    if (fw_dir[0] == '\0') {
        snprintf(err, sizeof(err), "No firmware folder selected.");
        goto finish;
    }
    ok_exfat_log_printf("SD firmware dir: %s (%s)\n", fw_dir, fw_name[0] ? fw_name : "unnamed");

    /* ns: local SystemDeliveryInfo (for validating/signing the peer info). */
    Result rc_ns = nsInitialize();
    if (R_SUCCEEDED(rc_ns)) {
        ns_inited = true;
        Result rc_info = nsGetSystemDeliveryInfo(&host.local_info);
        ok_exfat_log_printf("nsGetSystemDeliveryInfo: rc=0x%x\n", rc_info);
        if (R_SUCCEEDED(rc_info)) {
            host.has_local_info = true;
            ok_exfat_log_printf("  Local ver=0x%08x sysup_id=0x%016llx var=%u plat=%u has_exfat=%u\n",
                                host.local_info.data.system_update_version,
                                (unsigned long long)host.local_info.data.system_update_id,
                                host.local_info.data.firmware_variation_id,
                                host.local_info.data.system_delivery_info_platform,
                                host.local_info.data.has_exfat);
        }
    } else {
        ok_exfat_log_printf("nsInitialize: rc=0x%x (continuing without local DeliveryInfo)\n", (unsigned)rc_ns);
    }

    if (ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
        goto finish;
    }

    Result rc_nssu = nssuInitialize();
    if (R_FAILED(rc_nssu)) {
        ok_exfat_log_printf("ns:su unavailable (rc=0x%x)\n", (unsigned)rc_nssu);
        snprintf(err, sizeof(err), "ns:su unavailable (rc=0x%x).", (unsigned)rc_nssu);
        goto finish;
    }
    nssu_inited = true;

    u64 peek_tid = 0;
    u32 peek_ver = 0;
    bool peek_exfat = false;
    if (!ok_exfat_catalog_peek_sysupdate(fw_dir, &peek_tid, &peek_ver, &peek_exfat)) {
        snprintf(err, sizeof(err), "No SystemUpdate (meta_type=3) .cnmt found in firmware folder.");
        ok_exfat_log_printf("No SystemUpdate .cnmt found in %s\n", fw_dir);
        goto finish;
    }
    ok_exfat_log_printf("Detected SD SysUp=0x%016llx ver=0x%08x has_exfat=%d\n",
                        (unsigned long long)peek_tid, peek_ver, peek_exfat ? 1 : 0);

    if (host.has_local_info && peek_ver < host.local_info.data.system_update_version) {
        ok_exfat_log_printf("ERROR: SD firmware version (0x%08x) < local (0x%08x)\n",
                            peek_ver, host.local_info.data.system_update_version);
        snprintf(err, sizeof(err), "SD firmware (0x%08x) is older than the console firmware (0x%08x).",
                 peek_ver, host.local_info.data.system_update_version);
        goto finish;
    }

    bool exfat_only = (host.has_local_info && peek_ver == host.local_info.data.system_update_version);
    ok_exfat_log_printf("Catalog mode: %s\n", exfat_only ? "exFAT-only fast sync" : "Full firmware update");

    if (!ok_exfat_catalog_load(&cat, fw_dir, exfat_only)) {
        if (ok_exfat_stop_requested()) {
            snprintf(err, sizeof(err), "Cancelled by user.");
        } else {
            snprintf(err, sizeof(err), "Firmware verification failed (see log).");
        }
        goto finish;
    }

    if (ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
        goto finish;
    }

    if (!OkExfatLoadOrBuildDeliveryInfo(&host, OK_EXFAT_DIR, fw_dir, &cat, &delivery_info)) {
        if (ok_exfat_stop_requested()) {
            snprintf(err, sizeof(err), "Cancelled by user.");
        } else {
            snprintf(err, sizeof(err), "Could not build or verify DeliveryInfo (keys/SW1FW mismatch or missing).");
        }
        goto finish;
    }

    if (ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
        goto finish;
    }

    if (!OkExfatPrepareExfatReceiveFlag(&host)) {
        snprintf(err, sizeof(err), "Failed to enable the local exFAT receive flag (ns:su).");
        goto finish;
    }

    if (ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
        goto finish;
    }

    Result rc_sock = socketInitializeDefault();
    ok_exfat_log_printf("socketInitializeDefault: rc=0x%x\n", (unsigned)rc_sock);
    if (R_FAILED(rc_sock)) {
        snprintf(err, sizeof(err), "socketInitializeDefault failed (rc=0x%x).", (unsigned)rc_sock);
        goto finish;
    }
    socket_inited = true;

    if (!ok_exfat_nim_start(&cat)) {
        char nerr[160];
        ok_exfat_nim_copy_last_error(nerr, sizeof(nerr));
        ok_exfat_log_printf("Failed starting local nim server: %s\n", nerr[0] ? nerr : "unknown error");
        snprintf(err, sizeof(err), "Failed to start local nim server: %s", nerr[0] ? nerr : "unknown error");
        goto finish;
    }
    nim_started = true;
    ok_exfat_log_printf("Local nim server listening on 0.0.0.0:%u\n", OK_EXFAT_SYSUPDATE_PORT);

    atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_STREAMING);
    OkExfatSetStatus("Streaming exFAT BootImagePackage to ns:su...");

    if (ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
        goto finish;
    }

    u32 wifi_ip_host = 0;
    if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
        u32 wifi_ip_be = 0;
        if (R_SUCCEEDED(nifmGetCurrentIpAddress(&wifi_ip_be)) && wifi_ip_be != 0) {
            wifi_ip_host = ntohl(wifi_ip_be);
        }
        nifmExit();
    }

    OkExfatApplyResult ar = OkExfatExecuteReceiveAndApply(0x7F000001u, &delivery_info, &host);
    if (!ar.ok && !ar.cancelled && !ok_exfat_nim_client_ever_connected() && !ok_exfat_stop_requested()) {
        ok_exfat_log_printf("Note: nim never connected to 127.0.0.1:%u (rc=0x%x).\n",
                            OK_EXFAT_SYSUPDATE_PORT, (unsigned)ar.rc);
        if (wifi_ip_host != 0 && wifi_ip_host != 0x7F000001u) {
            char wip[32];
            OkExfatFormatHostIp(wifi_ip_host, wip, sizeof(wip));
            ok_exfat_log_printf("127.0.0.1 was not reached by nim. Retrying via console Wi-Fi IP (%s)...\n", wip);
            ar = OkExfatExecuteReceiveAndApply(wifi_ip_host, &delivery_info, &host);
        } else {
            ok_exfat_log_printf("Hint: HOS may reject 127.0.0.1 or require an active Wi-Fi interface.\n");
            ok_exfat_log_printf("Connect to an isolated Wi-Fi/hotspot (no Internet needed) and retry.\n");
        }
    }

    if (ar.ok) {
        ok = true;
    } else if (ar.cancelled || ok_exfat_stop_requested()) {
        snprintf(err, sizeof(err), "Cancelled by user.");
    } else if (ar.message[0] != '\0') {
        snprintf(err, sizeof(err), "%s", ar.message);
    } else {
        snprintf(err, sizeof(err), "Receive/apply failed (rc=0x%x).", (unsigned)ar.rc);
    }

finish:
    if (nim_started) ok_exfat_nim_stop();
    if (socket_inited) socketExit();
    if (nssu_inited) nssuExit();
    if (ns_inited) nsExit();
    ok_exfat_catalog_free(&cat);

    if (ok) {
        const char *done = "exFAT driver installed. Reboot your Switch 2 to enable exFAT.";
        ok_exfat_log_printf("%s\n", done);
        OkExfatSetStatus("%s", done);
        /* The driver has been flashed: block any further install attempt. */
        pthread_mutex_lock(&g_ok_exfat_state_mutex);
        g_ok_exfat_already_exfat = true;
        g_ok_exfat_installed_this_boot = true;
        g_ok_exfat_status_known = true;
        pthread_mutex_unlock(&g_ok_exfat_state_mutex);
        OkExfatUpdateCachedPreflight();
        atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_DONE);
    } else {
        if (err[0] == '\0') snprintf(err, sizeof(err), "exFAT installation failed.");
        ok_exfat_log_printf("ERROR: %s\n", err);
        OkExfatSetStatus("%s", err);
        atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_ERROR);
    }
    atomic_store(&g_ok_exfat_thread_running, false);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

void ok_exfat_init(void) {
    if (g_ok_exfat_initialized) return;
    g_ok_exfat_initialized = true;

    atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_IDLE);
    atomic_store(&g_ok_exfat_thread_running, false);
    atomic_store(&g_ok_exfat_stop_requested, false);

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    g_ok_exfat_nssu_ok = false;
    g_ok_exfat_already_exfat = false;
    g_ok_exfat_status_known = false;
    g_ok_exfat_installed_this_boot = false;
    memset(&g_ok_exfat_cached_preflight, 0, sizeof(g_ok_exfat_cached_preflight));
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);

    OkExfatSetStatus("Idle");
    OkExfatResetVerifyProgress();
    ok_exfat_nim_reset_stats();
    OkExfatLogClear();

    ok_exfat_refresh();
}

void ok_exfat_shutdown(void) {
    if (!g_ok_exfat_initialized) return;

    atomic_store(&g_ok_exfat_stop_requested, true);
    ok_exfat_nim_request_stop();

    if (g_ok_exfat_thread_created) {
        pthread_join(g_ok_exfat_thread, NULL);
        g_ok_exfat_thread_created = false;
    }

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    free(g_ok_exfat_fw_entries);
    g_ok_exfat_fw_entries = NULL;
    g_ok_exfat_fw_count = 0;
    g_ok_exfat_fw_selected = -1;
    memset(&g_ok_exfat_cached_preflight, 0, sizeof(g_ok_exfat_cached_preflight));
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);

    atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_IDLE);
    atomic_store(&g_ok_exfat_thread_running, false);
    OkExfatSetStatus("Idle");
    g_ok_exfat_initialized = false;
}

void ok_exfat_refresh(void) {
    OkExfatPhase p = (OkExfatPhase)atomic_load(&g_ok_exfat_phase);
    if (p == OK_EXFAT_PHASE_VERIFYING || p == OK_EXFAT_PHASE_STREAMING ||
        p == OK_EXFAT_PHASE_APPLYING) {
        return;
    }

    if (g_ok_exfat_thread_created) {
        pthread_join(g_ok_exfat_thread, NULL);
        g_ok_exfat_thread_created = false;
    }
    atomic_store(&g_ok_exfat_stop_requested, false);

    OkExfatFwTemp temp;
    OkExfatScanFirmwares(&temp);

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    char prev_path[OK_EXFAT_PATH_MAX] = {0};
    if (g_ok_exfat_fw_entries && g_ok_exfat_fw_count > 0 &&
        g_ok_exfat_fw_selected >= 0 && g_ok_exfat_fw_selected < g_ok_exfat_fw_count) {
        snprintf(prev_path, sizeof(prev_path), "%s",
                 g_ok_exfat_fw_entries[g_ok_exfat_fw_selected].path);
    }
    free(g_ok_exfat_fw_entries);
    g_ok_exfat_fw_entries = temp.items;
    g_ok_exfat_fw_count = temp.count;

    int sel = -1;
    if (g_ok_exfat_fw_count > 0) {
        if (prev_path[0] != '\0') {
            for (int i = 0; i < g_ok_exfat_fw_count; i++) {
                if (strcmp(g_ok_exfat_fw_entries[i].path, prev_path) == 0) {
                    sel = i;
                    break;
                }
            }
        }
        if (sel < 0) sel = 0;
    }
    g_ok_exfat_fw_selected = sel;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);

    OkExfatProbeEnvironment();
    OkExfatUpdateCachedPreflight();

    OkExfatResetVerifyProgress();
    ok_exfat_nim_reset_stats();

    if (p == OK_EXFAT_PHASE_DONE || p == OK_EXFAT_PHASE_ERROR) {
        OkExfatLogClear();
        atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_IDLE);
        OkExfatSetStatus("Idle");
    }
    OkExfatUpdateCachedPreflight();
}

int ok_exfat_fw_count(void) {
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    int count = g_ok_exfat_fw_count;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    return count;
}

const char *ok_exfat_fw_name(int index) {
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    const char *name = "";
    if (g_ok_exfat_fw_entries && index >= 0 && index < g_ok_exfat_fw_count) {
        name = g_ok_exfat_fw_entries[index].name;
    }
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    return name;
}

int ok_exfat_fw_selected(void) {
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    int sel = g_ok_exfat_fw_selected;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    return sel;
}

void ok_exfat_select_fw(int index) {
    OkExfatPhase p = (OkExfatPhase)atomic_load(&g_ok_exfat_phase);
    if (p == OK_EXFAT_PHASE_VERIFYING || p == OK_EXFAT_PHASE_STREAMING ||
        p == OK_EXFAT_PHASE_APPLYING) {
        return;
    }
    bool changed = false;
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    if (g_ok_exfat_fw_entries && index >= 0 && index < g_ok_exfat_fw_count) {
        if (g_ok_exfat_fw_selected != index) {
            g_ok_exfat_fw_selected = index;
            changed = true;
        }
    }
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    if (changed) {
        OkExfatUpdateCachedPreflight();
    }
}

bool ok_exfat_preflight(OkExfatPreflight *out) {
    if (!out) return false;
    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    *out = g_ok_exfat_cached_preflight;
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    return true;
}

bool ok_exfat_ready(void) {
    OkExfatPreflight p;
    if (!ok_exfat_preflight(&p)) return false;
    return p.nssu_ok && p.exfat_status_known && !p.already_exfat &&
           p.fw_folder_ok && p.firmware_ok &&
           p.firmware_has_exfat && p.firmware_is_23_0_1 &&
           p.keys_ok && p.sw1_fw_ok;
}

bool ok_exfat_start(void) {
    OkExfatPhase p = (OkExfatPhase)atomic_load(&g_ok_exfat_phase);
    if (p == OK_EXFAT_PHASE_VERIFYING || p == OK_EXFAT_PHASE_STREAMING ||
        p == OK_EXFAT_PHASE_APPLYING) {
        return false;
    }
    if (!ok_exfat_ready()) return false;

    if (g_ok_exfat_thread_created) {
        pthread_join(g_ok_exfat_thread, NULL);
        g_ok_exfat_thread_created = false;
    }

    pthread_mutex_lock(&g_ok_exfat_state_mutex);
    int sel = g_ok_exfat_fw_selected;
    char dir[OK_EXFAT_PATH_MAX] = {0};
    char name[OK_EXFAT_FW_NAME_MAX] = {0};
    if (g_ok_exfat_fw_entries && sel >= 0 && sel < g_ok_exfat_fw_count) {
        snprintf(dir, sizeof(dir), "%s", g_ok_exfat_fw_entries[sel].path);
        snprintf(name, sizeof(name), "%s", g_ok_exfat_fw_entries[sel].name);
    }
    pthread_mutex_unlock(&g_ok_exfat_state_mutex);
    if (dir[0] == '\0') return false;

    snprintf(g_ok_exfat_run_fw_dir, sizeof(g_ok_exfat_run_fw_dir), "%s", dir);
    snprintf(g_ok_exfat_run_fw_name, sizeof(g_ok_exfat_run_fw_name), "%s", name);

    atomic_store(&g_ok_exfat_stop_requested, false);
    ok_exfat_nim_reset_stats();
    OkExfatResetVerifyProgress();
    OkExfatLogClear();
    OkExfatSetStatus("Verifying firmware and key material...");
    atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_VERIFYING);
    atomic_store(&g_ok_exfat_thread_running, true);

    if (pthread_create(&g_ok_exfat_thread, NULL, OkExfatWorker, NULL) != 0) {
        atomic_store(&g_ok_exfat_thread_running, false);
        ok_exfat_log_printf("Failed to create worker thread\n");
        OkExfatSetStatus("Failed to start worker thread.");
        atomic_store(&g_ok_exfat_phase, OK_EXFAT_PHASE_ERROR);
        return false;
    }
    g_ok_exfat_thread_created = true;
    return true;
}

void ok_exfat_stop(void) {
    atomic_store(&g_ok_exfat_stop_requested, true);
    ok_exfat_nim_request_stop();
}

OkExfatPhase ok_exfat_phase(void) {
    return (OkExfatPhase)atomic_load(&g_ok_exfat_phase);
}

bool ok_exfat_busy(void) {
    OkExfatPhase p = (OkExfatPhase)atomic_load(&g_ok_exfat_phase);
    return p == OK_EXFAT_PHASE_VERIFYING || p == OK_EXFAT_PHASE_STREAMING ||
           p == OK_EXFAT_PHASE_APPLYING;
}

bool ok_exfat_client_connected(void) {
    return ok_exfat_nim_client_connected();
}

unsigned int ok_exfat_meta_served(void) {
    return ok_exfat_nim_meta_served();
}

unsigned int ok_exfat_content_served(void) {
    return ok_exfat_nim_content_served();
}

unsigned long long ok_exfat_bytes(void) {
    return ok_exfat_nim_bytes();
}

unsigned long long ok_exfat_total_bytes(void) {
    return ok_exfat_nim_total_bytes();
}
