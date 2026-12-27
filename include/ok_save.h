#pragma once

/*
 * OunceKnife - Feature 2: install a prepared savefile into an existing save.
 *
 * Ported from the save-restore path of switch2-gamevault by flex36ty
 * (console/source/saves.cpp): it only writes into a save container the game
 * already has installed (launch the game once on that profile first), backs
 * up the current contents to a recovery folder, writes the replacement tree,
 * verifies the readback by SHA-256 and commits.
 *
 * SD layout (any save package under Save/, up to 3 folders deep, is scanned):
 *   sdmc:/switch/OunceKnife/Save/
 *     <Folder>/savedata.txt                    package (depth 1)
 *     <Folder>/<Folder>/savedata.txt           package (depth 2)
 *     <Folder>/<Folder>/<Folder>/savedata.txt  package (depth 3)
 *     <GameName>/<TitleID>/                    no savedata.txt fallback;
 *                                              title ID inferred from folder name
 *     <TitleID>/                               no savedata.txt fallback
 *     <GameName>/<TitleID>/<Package>/          optional title-ID grouping
 *   sdmc:/backups/<Title>-<YYYYMMDD-HHMMSS>/  automatic rollback copy before writing
 *     savefile.txt                             "backup by OunceKnife - <stamp> - <game>"
 *
 * `<TitleID>` may be `0100...` or `0100...-othertext`; the 16-hex token is
 * extracted and looked up in the bundled title database (see ok_titles.h) to
 * infer the game name. A package can contain the save tree directly,
 * gamevault-style `<files>/` plus metadata, or legacy `save-<id>/files/`.
 * `savedata.txt` (or legacy `save.txt`) supplies name/description/title_id;
 * without it, the inferred title/folder name supplies the label. Each actual
 * save tree mirrors the root of the installed save container.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OK_SAVE_DIR "sdmc:/switch/OunceKnife/Save"
#define OK_SAVE_BACKUP_DIR "sdmc:/backups"
#define OK_SAVE_MAX_GAMES 32
#define OK_SAVE_MAX_PACKAGES 16

typedef enum {
    OK_SAVE_PHASE_IDLE = 0,   /* preflight */
    OK_SAVE_PHASE_SCANNING,   /* validating folder layout + hashing source */
    OK_SAVE_PHASE_BACKING_UP, /* saving current contents to /backups/ */
    OK_SAVE_PHASE_WRITING,    /* clearing + writing the new save tree */
    OK_SAVE_PHASE_VERIFYING,  /* readback SHA-256 verification */
    OK_SAVE_PHASE_DONE,
    OK_SAVE_PHASE_ERROR,
} OkSavePhase;

void ok_save_init(void);
void ok_save_shutdown(void);
/* Re-scan Save/ folders + installed saves. Only while idle. */
void ok_save_refresh(void);

/* Discovered save groups. The three built-in groups (Minecraft, Seedsow,
 * Civilization7) come first in stable order; packages with any other title ID
 * are appended as extra groups. Display names are inferred from the bundled
 * title-ID database when no canonical built-in name applies. */
int ok_save_game_count(void);
const char *ok_save_game_key(int index);      /* stable group key, e.g. "Minecraft" or "010042D022AEA000" */
const char *ok_save_game_display(int index);  /* inferred or built-in game display name */
const char *ok_save_game_folder(int index);   /* full SD path of the group's top folder */
const char *ok_save_game_folder_name(int index); /* actual folder basename used, e.g. "Seedsow Lullaby Demo" */
uint64_t ok_save_game_title_id(int index);    /* effective title ID of the selected package */
bool ok_save_game_title_overridden(int index);
/* Source folder state. */
bool ok_save_game_has_content(int index);
int ok_save_game_file_count(int index);
unsigned long long ok_save_game_byte_count(int index);
bool ok_save_game_has_override_file(int index);

/* Selected game/group index (0 .. ok_save_game_count()-1). */
int ok_save_game_selected(void);
void ok_save_select_game(int index);

/* Save packages inside a group. Order = alphabetical by relative path. */
int ok_save_package_count(int game_index);
const char *ok_save_package_label(int game_index, int package_index);
const char *ok_save_package_folder_name(int game_index, int package_index);
const char *ok_save_package_rel_path(int game_index, int package_index); /* relative to Save/, e.g. "Game/TitleID/SaveName" */
int ok_save_package_selected(void);
void ok_save_select_package(int index);

/* Installed save containers found for the selected title, across all console
 * users (sorted by console user order, then save_data_id). Labels include the
 * profile nickname, e.g. "Herbrax - 12.3 MB", or "User <uid> - 12.3 MB" /
 * "Device save - 12.3 MB" fallbacks. */
int ok_save_target_count(void);
const char *ok_save_target_label(int index);
int ok_save_target_selected(void);
void ok_save_select_target(int index);
bool ok_save_game_running(void);

/* Preflight rows for the selected game/target. */
typedef struct {
    bool folder_ok;      /* selected package exists and has files */
    bool title_ok;       /* title id known (savedata/title_id/folder/built-in) */
    bool save_exists;    /* the game already has an installed save to write to */
    bool game_closed;    /* the game is not running */
    bool target_selected;/* a target save container is chosen */
    bool ready;          /* all of the above */
    int file_count;
    unsigned long long bytes;
    int target_count;
    char message[160];
} OkSavePreflight;

bool ok_save_preflight(OkSavePreflight *out);

/* Aggregate state across ALL discovered game groups, for the top status pill.
 * any_ready is true when at least one group has a valid package, title ID,
 * installed target save and closed game. any_save is true when at least one
 * group has an installed target save (even if its package is not ready). */
typedef struct {
    bool any_ready;
    bool any_save;
    int group_count;
    int ready_count;
    int save_count;
    int package_count;
} OkSaveSummary;

void ok_save_summary(OkSaveSummary *out);

/* Start writing the selected folder into the selected existing save. */
bool ok_save_start(void);
void ok_save_stop(void);

OkSavePhase ok_save_phase(void);
bool ok_save_busy(void);
int ok_save_step(void);          /* current entry index (0..total) */
int ok_save_total(void);         /* total entries */
unsigned long long ok_save_bytes_done(void);
unsigned long long ok_save_bytes_total(void);
const char *ok_save_status(void);
const char *ok_save_log(void);
const char *ok_save_backup_path(void); /* last recovery backup folder (or "") */
const char *ok_save_verify_result(void); /* e.g. "SHA-256 OK - 14 files" */

#ifdef __cplusplus
}
#endif
