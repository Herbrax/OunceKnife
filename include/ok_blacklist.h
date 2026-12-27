#pragma once

/*
 * OunceKnife — Feature 3: Blacklist Tool (view, back up and erase blacklist.json).
 *
 * Ported from s8n/blacklist-tool (Switch 2 build, GPL/community homebrew):
 * sdb reads FunctionBlackList `blacklist.json` from system data title
 * 0x0400000000000828 and the BCAT delivery cache (title 0x040000000000102E,
 * BCAT save 0x8000000000010005) and picks the copy with the higher version.
 * "Erase" makes a timestamped copy of everything under
 *   sdmc:/switch/OunceKnife/Blacklist/backup/<YYYYMMDD-HHMMSS>/
 * (full BCAT save tree + system-data/BCAT/BCAT-save JSON dumps + report.txt)
 * and then writes an empty blacklist list into the BCAT save (updating the
 * BCAT meta files), matching the upstream "Write Empty" path. If
 * sdmc:/switch/OunceKnife/Blacklist/payload.json exists it is written instead
 * of the empty list (upstream payload.json behaviour). Reboot afterwards.
 *
 * This also supports restoring the most recent backup.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OK_BLACKLIST_DIR "sdmc:/switch/OunceKnife/Blacklist"
#define OK_BLACKLIST_BACKUP_DIR OK_BLACKLIST_DIR "/backup"

typedef enum {
    OK_BLACKLIST_PHASE_IDLE = 0,
    OK_BLACKLIST_PHASE_SCANNING,
    OK_BLACKLIST_PHASE_BACKING_UP,
    OK_BLACKLIST_PHASE_ERASING,
    OK_BLACKLIST_PHASE_RESTORING,
    OK_BLACKLIST_PHASE_DONE,
    OK_BLACKLIST_PHASE_ERROR,
} OkBlacklistPhase;

typedef struct {
    bool sysdata_ok;            /* system data 0x...0828 blacklist read */
    bool sysdata_has_version;
    unsigned long long sysdata_version;
    bool bcat_ok;               /* BCAT copy via bcat:s read */
    bool bcat_has_version;
    unsigned long long bcat_version;
    bool bcat_save_found;       /* BCAT delivery cache save present */
    bool bcat_save_has_blacklist;
    bool bcat_save_has_version;
    unsigned long long bcat_save_version;
    bool payload_present;       /* Blacklist/payload.json present */
    unsigned long long payload_len;
    int backups;                /* backup folders in Blacklist/backup/ */
    bool blacklist_erased;      /* BCAT save has no blacklist.json */
    /* Provenance: true when the copy byte-matches the last blacklist OunceKnife
     * wrote (recorded on SD in Blacklist/last-written-blacklist.json). Used to
     * label edited BCAT copies and to skip backing them up again. */
    bool bcat_edited;           /* BCAT (bcat:s) copy matches the edited marker */
    bool bcat_save_edited;      /* BCAT save copy matches the edited marker */
    bool active_edited;         /* the active copy matches the edited marker */
    char detail[192];
} OkBlacklistStatus;

/* One parsed entry from the active blacklist.json `records` array. */
typedef struct {
    char application_id[32];    /* application_id (or program_id), e.g. "0x0100f2c0115b6000" */
    char title_name[96];        /* game name from the bundled DB / titles.txt, or "" */
    char function_id[32];       /* e.g. "Launch" */
    char type[32];              /* e.g. "Prohibited", "ApplicationUpdateRequired" */
} OkBlacklistRecord;

#define OK_BLACKLIST_MAX_RECORDS 128

/* Active copy = the one sdb would use (BCAT only when its version is higher). */
int ok_blacklist_active_source(void); /* 0 none, 1 system data, 2 BCAT (bcat:s), 3 BCAT save */
bool ok_blacklist_active_has_version(void);
unsigned long long ok_blacklist_active_version(void);
int ok_blacklist_record_count(void);
bool ok_blacklist_record(int index, OkBlacklistRecord *out);

void ok_blacklist_init(void);
void ok_blacklist_shutdown(void);
void ok_blacklist_refresh(void);

bool ok_blacklist_status(OkBlacklistStatus *out);
/* True when the BCAT delivery cache save is available + writable. */
bool ok_blacklist_ready_to_erase(void);
/* True when a backup exists that can be restored. */
bool ok_blacklist_can_restore(void);

/* Async worker actions. phases: backup first, then erase/restore. */
bool ok_blacklist_start_erase(void);
bool ok_blacklist_start_backup_only(void);
bool ok_blacklist_start_restore_latest(void);
void ok_blacklist_stop(void);

OkBlacklistPhase ok_blacklist_phase(void);
bool ok_blacklist_busy(void);
const char *ok_blacklist_status_text(void);
const char *ok_blacklist_log(void);
const char *ok_blacklist_last_backup(void); /* full path of latest/target backup */
/* True when the last erase/backup-only action kept the existing original backup
 * instead of saving the current BCAT copy (because OunceKnife had already
 * written that current copy). */
bool ok_blacklist_last_backup_skipped(void);

#ifdef __cplusplus
}
#endif
