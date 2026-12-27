#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "ok_exfat.h"
#include "ok_save.h"
#include "ok_blacklist.h"
#include "ok_system.h"

struct MockState {
    // system
    bool sys_detected = true;
    unsigned sys_major = 23, sys_minor = 0, sys_micro = 1;
    const char *sys_display = "23.0.1";
    const char *sys_source = "setsys";
    bool sys_supported = true;

    // exfat
    OkExfatPreflight ex_pf = {};
    int ex_fw_count = 1;
    const char *ex_fw_names[4] = {"NX2_23_0_1", "", "", ""};
    int ex_sel = 0;
    OkExfatPhase ex_phase = OK_EXFAT_PHASE_IDLE;
    bool ex_busy = false;
    bool ex_client = false;
    unsigned ex_meta = 0, ex_content = 0;
    unsigned long long ex_bytes = 0, ex_total = 0;
    unsigned ex_vdone = 0, ex_vtotal = 0;
    unsigned long long ex_vbytes = 0, ex_vtotalb = 0;
    const char *ex_status = "";
    const char *ex_log = "";

    // save
    OkSavePreflight save_pf = {};
    int save_game_sel = 0;
    int save_target_count = 0, save_target_sel = 0;
    const char *save_target_labels[4] = {"", "", "", ""};
    int save_pkg_count[3] = {0, 0, 0};
    const char *save_pkg_labels[3][4] = {{"", "", "", ""}, {"", "", "", ""}, {"", "", "", ""}};
    const char *save_pkg_folders[3][4] = {{"", "", "", ""}, {"", "", "", ""}, {"", "", "", ""}};
    int save_pkg_sel = 0;
    bool save_game_has[3] = {true, false, false};
    int save_game_files[3] = {12, 0, 0};
    OkSavePhase save_phase = OK_SAVE_PHASE_IDLE;
    bool save_busy = false;
    int save_step = 0, save_total = 0;
    unsigned long long save_bytes_done = 0, save_bytes_total = 0;
    const char *save_status = "";
    const char *save_log = "";
    const char *save_backup = "";
    const char *save_verify = "";

    // blacklist
    OkBlacklistStatus bl_st = {};
    OkBlacklistPhase bl_phase = OK_BLACKLIST_PHASE_IDLE;
    bool bl_busy = false;
    const char *bl_status = "";
    const char *bl_log = "";
    const char *bl_backup = "";
    int bl_record_count = 0;
    OkBlacklistRecord bl_records[8] = {};
    int bl_active_source = 1;
    bool bl_active_has_version = true;
    unsigned long long bl_active_version = 7;
    bool bl_backup_skipped = false;
};

extern MockState g_mock;
