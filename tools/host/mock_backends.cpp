#include "mock_backends.h"
#include <cstring>

MockState g_mock;

extern "C" {

// ---- system ----
void ok_system_get_info(OkSystemInfo *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->detected = g_mock.sys_detected;
    out->major = g_mock.sys_major;
    out->minor = g_mock.sys_minor;
    out->micro = g_mock.sys_micro;
    if (g_mock.sys_display) strncpy(out->display, g_mock.sys_display, sizeof(out->display) - 1);
    if (g_mock.sys_source) strncpy(out->source, g_mock.sys_source, sizeof(out->source) - 1);
    out->supported = g_mock.sys_supported;
}
bool ok_system_is_supported(const OkSystemInfo *info) { return info && info->supported; }

// ---- exfat ----
void ok_exfat_init(void) {}
void ok_exfat_shutdown(void) {}
void ok_exfat_refresh(void) {}
int ok_exfat_fw_count(void) { return g_mock.ex_fw_count; }
const char *ok_exfat_fw_name(int index) {
    return (index >= 0 && index < 4) ? g_mock.ex_fw_names[index] : "";
}
int ok_exfat_fw_selected(void) { return g_mock.ex_sel; }
void ok_exfat_select_fw(int index) { g_mock.ex_sel = index; }
bool ok_exfat_preflight(OkExfatPreflight *out) { if (out) *out = g_mock.ex_pf; return true; }
bool ok_exfat_ready(void) {
    const OkExfatPreflight &p = g_mock.ex_pf;
    return p.nssu_ok && p.keys_ok && p.sw1_fw_ok && p.firmware_ok && p.firmware_has_exfat && p.fw_folder_ok;
}
bool ok_exfat_start(void) {
    g_mock.ex_phase = OK_EXFAT_PHASE_VERIFYING;
    g_mock.ex_busy = true;
    g_mock.ex_status = "Checking firmware integrity...";
    return true;
}
void ok_exfat_stop(void) {}
OkExfatPhase ok_exfat_phase(void) { return g_mock.ex_phase; }
bool ok_exfat_busy(void) { return g_mock.ex_busy; }
bool ok_exfat_client_connected(void) { return g_mock.ex_client; }
unsigned int ok_exfat_meta_served(void) { return g_mock.ex_meta; }
unsigned int ok_exfat_content_served(void) { return g_mock.ex_content; }
unsigned long long ok_exfat_bytes(void) { return g_mock.ex_bytes; }
unsigned long long ok_exfat_total_bytes(void) { return g_mock.ex_total; }
void ok_exfat_verify_progress(unsigned int *done, unsigned int *total,
                              unsigned long long *bytes, unsigned long long *total_bytes) {
    if (done) *done = g_mock.ex_vdone;
    if (total) *total = g_mock.ex_vtotal;
    if (bytes) *bytes = g_mock.ex_vbytes;
    if (total_bytes) *total_bytes = g_mock.ex_vtotalb;
}
const char *ok_exfat_status(void) { return g_mock.ex_status; }
const char *ok_exfat_log(void) { return g_mock.ex_log; }

// ---- save ----
static const char *kGameKeys[3] = {"Minecraft", "Seedsow", "Civilization7"};
static const char *kGameDisp[3] = {"Minecraft (Bedrock Edition)", "Seedsow Lullaby", "Sid Meier's Civilization VII"};
static const char *kGameFolders[3] = {
    OK_SAVE_DIR "/Minecraft", OK_SAVE_DIR "/Seedsow", OK_SAVE_DIR "/Civilization7"
};
static const uint64_t kTitles[3] = {0x0100D71004694000ULL, 0x010042D022AEA000ULL, 0x0100C3601518C000ULL};

void ok_save_init(void) {}
void ok_save_shutdown(void) {}
void ok_save_refresh(void) {
    g_mock.save_phase = OK_SAVE_PHASE_IDLE;
    g_mock.save_busy = false;
}
int ok_save_game_count(void) { return 3; }
const char *ok_save_game_key(int index) { return (index >= 0 && index < 3) ? kGameKeys[index] : ""; }
const char *ok_save_game_display(int index) { return (index >= 0 && index < 3) ? kGameDisp[index] : ""; }
const char *ok_save_game_folder(int index) { return (index >= 0 && index < 3) ? kGameFolders[index] : ""; }
const char *ok_save_game_folder_name(int index) { return (index >= 0 && index < 3) ? kGameKeys[index] : ""; }
uint64_t ok_save_game_title_id(int index) { return (index >= 0 && index < 3) ? kTitles[index] : 0; }
bool ok_save_game_title_overridden(int index) { (void)index; return false; }
bool ok_save_game_has_content(int index) { return (index >= 0 && index < 3) && g_mock.save_game_has[index]; }
int ok_save_game_file_count(int index) { return (index >= 0 && index < 3) ? g_mock.save_game_files[index] : 0; }
unsigned long long ok_save_game_byte_count(int index) { (void)index; return 0; }
bool ok_save_game_has_override_file(int index) { (void)index; return false; }
int ok_save_game_selected(void) { return g_mock.save_game_sel; }
void ok_save_select_game(int index) { g_mock.save_game_sel = index; g_mock.save_pkg_sel = 0; }
int ok_save_package_count(int game_index) {
    return (game_index >= 0 && game_index < 3) ? g_mock.save_pkg_count[game_index] : 0;
}
const char *ok_save_package_label(int game_index, int package_index) {
    if (game_index < 0 || game_index >= 3 || package_index < 0 || package_index >= 4) return "";
    return g_mock.save_pkg_labels[game_index][package_index] ? g_mock.save_pkg_labels[game_index][package_index] : "";
}
const char *ok_save_package_folder_name(int game_index, int package_index) {
    if (game_index < 0 || game_index >= 3 || package_index < 0 || package_index >= 4) return "";
    return g_mock.save_pkg_folders[game_index][package_index] ? g_mock.save_pkg_folders[game_index][package_index] : "";
}
const char *ok_save_package_rel_path(int game_index, int package_index) {
    return ok_save_package_folder_name(game_index, package_index);
}
int ok_save_package_selected(void) { return g_mock.save_pkg_sel; }
void ok_save_select_package(int index) { g_mock.save_pkg_sel = index; }
int ok_save_target_count(void) { return g_mock.save_target_count; }
const char *ok_save_target_label(int index) {
    return (index >= 0 && index < 4) ? g_mock.save_target_labels[index] : "";
}
int ok_save_target_selected(void) { return g_mock.save_target_sel; }
void ok_save_select_target(int index) { g_mock.save_target_sel = index; }
bool ok_save_game_running(void) { return !g_mock.save_pf.game_closed; }
bool ok_save_preflight(OkSavePreflight *out) { if (out) *out = g_mock.save_pf; return true; }
void ok_save_summary(OkSaveSummary *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->group_count = 3;
    out->any_ready = g_mock.save_pf.ready;
    out->any_save = g_mock.save_pf.save_exists;
    out->ready_count = g_mock.save_pf.ready ? 1 : 0;
    out->save_count = g_mock.save_pf.save_exists ? 1 : 0;
    out->package_count = g_mock.save_pkg_count[g_mock.save_game_sel];
}
bool ok_save_start(void) {
    g_mock.save_phase = OK_SAVE_PHASE_SCANNING;
    g_mock.save_busy = true;
    return true;
}
void ok_save_stop(void) {}
OkSavePhase ok_save_phase(void) { return g_mock.save_phase; }
bool ok_save_busy(void) { return g_mock.save_busy; }
int ok_save_step(void) { return g_mock.save_step; }
int ok_save_total(void) { return g_mock.save_total; }
unsigned long long ok_save_bytes_done(void) { return g_mock.save_bytes_done; }
unsigned long long ok_save_bytes_total(void) { return g_mock.save_bytes_total; }
const char *ok_save_status(void) { return g_mock.save_status; }
const char *ok_save_log(void) { return g_mock.save_log; }
const char *ok_save_backup_path(void) { return g_mock.save_backup; }
const char *ok_save_verify_result(void) { return g_mock.save_verify; }

// ---- blacklist ----
void ok_blacklist_init(void) {}
void ok_blacklist_shutdown(void) {}
void ok_blacklist_refresh(void) {
    g_mock.bl_phase = OK_BLACKLIST_PHASE_IDLE;
    g_mock.bl_busy = false;
}
bool ok_blacklist_status(OkBlacklistStatus *out) { if (out) *out = g_mock.bl_st; return true; }
int ok_blacklist_active_source(void) { return g_mock.bl_active_source; }
bool ok_blacklist_active_has_version(void) { return g_mock.bl_active_has_version; }
unsigned long long ok_blacklist_active_version(void) { return g_mock.bl_active_version; }
int ok_blacklist_record_count(void) { return g_mock.bl_record_count; }
bool ok_blacklist_record(int index, OkBlacklistRecord *out) {
    if (!out || index < 0 || index >= g_mock.bl_record_count || index >= 8) return false;
    *out = g_mock.bl_records[index];
    return true;
}
bool ok_blacklist_ready_to_erase(void) { return g_mock.bl_st.bcat_save_found; }
bool ok_blacklist_can_restore(void) { return g_mock.bl_st.backups > 0; }
bool ok_blacklist_start_erase(void) {
    g_mock.bl_phase = OK_BLACKLIST_PHASE_BACKING_UP;
    g_mock.bl_busy = true;
    return true;
}
bool ok_blacklist_start_backup_only(void) {
    g_mock.bl_phase = OK_BLACKLIST_PHASE_BACKING_UP;
    g_mock.bl_busy = true;
    return true;
}
bool ok_blacklist_start_restore_latest(void) {
    g_mock.bl_phase = OK_BLACKLIST_PHASE_RESTORING;
    g_mock.bl_busy = true;
    return true;
}
void ok_blacklist_stop(void) {}
OkBlacklistPhase ok_blacklist_phase(void) { return g_mock.bl_phase; }
bool ok_blacklist_busy(void) { return g_mock.bl_busy; }
const char *ok_blacklist_status_text(void) { return g_mock.bl_status; }
const char *ok_blacklist_log(void) { return g_mock.bl_log; }
const char *ok_blacklist_last_backup(void) { return g_mock.bl_backup; }
bool ok_blacklist_last_backup_skipped(void) { return g_mock.bl_backup_skipped; }

}  // extern "C"
