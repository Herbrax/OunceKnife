# Feature 3 developer notes — Blacklist Tool (view, back up, erase `blacklist.json`)

Implementation: `source/ok_blacklist_main.c` (self-contained async C backend).
Public API: `include/ok_blacklist.h`.
Ported from **blacklist-tool** by **s8n/aveao** (Switch 2 build, `sources.c`, `actions.c`,
`bcatsave.c`, `bcat.c`, `json.c`). No console UI, pad input or `printf` is
included here; `ui.cpp` owns the screens.

## Mapping to upstream

| Upstream | OunceKnife | Notes |
| --- | --- | --- |
| `blacklist.h` IDs (`PFX \| 0x828/0x102E`, save `0x8000000000010005`) | `BL_SYSDATA_ID`, `BL_BCAT_ID`, `BL_BCAT_SAVE_ID` | Switch 2 values hard-coded (`0x0400000000000828`, `0x040000000000102E`). |
| `sources.c:read_sysdata` | `bl_read_sysdata` | `romfsMountFromDataArchive(SYSDATA_ID, NcmStorageId_BuiltInSystem, "bl828")`, reads `bl828:/blacklist.json`, unmounts `bl828`. |
| `sources.c:read_bcat_ipc` + `bcat.c` | `bl_read_bcat_ipc` + `bl_bcat_*` | Raw `serviceDispatch` client for `bcat:s` (fallback `bcat:a/m/u`), delivery ID `0x102E`: `CreateDeliveryCacheStorageServiceWithApplicationId`, list directories/files, read `blacklist/blacklist.json`. |
| `sources.c:read_bcat_save` + `bcatsave.c` | `bl_read_bcat_save`, `bl_read_save_file`, `bl_open_bcat_save_rw` | Searches `FsSaveDataInfoReader` in User/System/SdUser for save `0x8000000000010005`/app `0x102E`; read-only open with system-save fallback; direct `FsFileSystem` access. |
| `bcatsave.c` meta editing | `bl_write_save_blacklist`, `bl_remove_save_blacklist`, `bl_meta_*` | `directories.meta` (0x40-byte entries) + `directories/blacklist/files.meta` (0x80-byte entries); updates `blacklist.json` size at offset 0x28, keeps data_id/digest, adds missing entries, flushes and reads back. |
| `json.c` | `bl_json_*` | Same small permissive parser (UTF-8 BOM, string/hex version, `records` array validation). |
| `actions.c:write_bcat` | `bl_action_erase` | Erase = optional `payload.json` else empty list; version is `max(sysdata, current save, bcat:s) + 1`; `compatibility_version` must be 0 or 1. |
| `actions.c:save_sd` / `Dump` | `bl_do_backup` + `bl_write_report` | Timestamped folder, full save copy, JSON dumps, diagnostic `report.txt`, created marker. |
| `actions.c:restore_bcat` | `bl_action_restore` | Restores latest backup: full save tree for normal backups, `remove_save_blacklist` for created-marker backups. |
| `ui.c` log + `main.c` loop | `ok_blacklist_*` public API | Worker thread, mutex-protected status/log ring buffer, polling API. |

Not ported because OunceKnife does not need them: NCM title/firmware
diagnostics, `pl:s` version query, Dump-as-separate-menu-item, and
"Sync sysdata to BCAT". The backup is always made before erase as required.

## SD card layout

```text
sdmc:/switch/OunceKnife/Blacklist/
  payload.json                         optional replacement written instead of empty list
  titles.txt                           optional title ID -> game name overrides
  last-written-blacklist.json          provenance marker: exact bytes of the last file OunceKnife wrote
  backup/
    <YYYYMMDD-HHMMSS>/
      bcat-save/                       complete copy of the BCAT save tree
        directories.meta
        directories/...
      sysdata-blacklist.json           written when system data copy was read
      bcat-blacklist.json              written when bcat:s copy was read
      bcat-save-blacklist.json         written when save blacklist.json was read
      report.txt                       diagnostic readout + log snapshot
      bcat-created.txt                 marker when save had no blacklist.json
```

- The timestamp comes from `localtime_r(time(NULL))` formatted
  `%Y%m%d-%H%M%S`. If two runs start in the same second, a numeric suffix
  (`-0002`, ...) is appended to keep folders unique.
- All backup failures abort the erase before the save is touched; the partial
  folder is removed and `last_backup` reverts to the previous value.
- The created marker is stored per backup folder (unlike upstream's single
  `bcat-created.txt` in the tool directory). Restore inspects the marker of the
  chosen backup, so repeated restores of the same backup stay idempotent.

## Active copy and record viewer

`ok_blacklist_active_source()`, `ok_blacklist_active_has_version()`,
`ok_blacklist_active_version()`, `ok_blacklist_record_count()` and
`ok_blacklist_record()` expose the blacklist copy that `sdb` would load and
its `records[]` array for the UI:

- The active copy is chosen after each scan (`bl_compute_records`):
  - BCAT via `bcat:s` (`source = 2`) or the BCAT save copy (`source = 3`,
    used when `bcat:s` is unavailable) is active only when it has a version
    and either system data is unreadable/unversioned or the BCAT version is
    higher than system data's.
  - Otherwise system data (`source = 1`) is active.
  - If only a BCAT copy exists without a version it is used as a fallback;
    `source = 0` means nothing readable.
- `records[]` objects are parsed with the same JSON parser into
  `OkBlacklistRecord { application_id[32], title_name[96], function_id[32],
  type[32] }`, up to `OK_BLACKLIST_MAX_RECORDS` (128) entries.
  `application_id` accepts a string or integer (rendered as `0x%016llx`);
  if absent, `program_id` is used (Switchbrew documents both target keys).
  Switchbrew's `function_id_raw` (1 LocalNetworkMode, 2 SecureLdn, 3
  SecureLp2p, 4 InsecureLp2p, 5 Launch) and `type_raw` (1
  ApplicationUpdateRequired, 2 Prohibited, 3 SystemUpdateRequired) are used
  when the string fields are missing.
- **Title names:** `ok_titles_refresh()` loads `Blacklist/titles.txt`
  (`0xID = Game Name` or `ID Name`, max 256 entries) and
  `ok_title_name(id)` checks overrides first, then binary-searches the
  bundled generated database (`source/titles_data.c`: 30,424 IDs, 807 KB of
  ASCII names from `assets/titles.tsv`). `title_name` is filled at scan time;
  unknown IDs keep an empty `title_name` and the UI shows the hex ID.
- All values are copied under `g_lock` in `bl_scan_sources()` (after a
  finished erase the scan reflects the newly written list, so the viewer can
  refresh to show it empty).

## Edited-copy provenance and backup skipping

After a successful erase write, OunceKnife saves the exact bytes it wrote to
`Blacklist/last-written-blacklist.json`. On every scan the BCAT copies
(`bcat:s` and BCAT save) are compared byte-for-byte against that marker:

- Match -> `OkBlacklistStatus.bcat_edited` / `bcat_save_edited` /
  `active_edited` (whichever copy is active) are true, and the UI labels the
  copy **edited** instead of **Nintendo/original**. A mismatch (e.g. a newer
  BCAT delivery was downloaded, or a restore happened) means it is shown as
  an original/external copy again. Independently, any empty active BCAT list
  is shown as "This empty list was edited, not delivered by Nintendo." since
  another tool may be responsible.
- `bl_action_erase()` skips `bl_do_backup()` when the current BCAT save
  `blacklist.json` matches the marker, logs that the existing backup is kept,
  sets `g_backup_skipped` (`ok_blacklist_last_backup_skipped()`) and still
  writes the new list with a higher version (updating the marker). This
  prevents the newest backup folder from becoming an already-edited copy.
- `bl_action_backup_only()` returns `BL_RES_SKIP` ("Already edited - original
  backup kept.") without creating a folder when the current `blacklist.json`
  matches the marker. The UI disables Back up only in that state and toasts if
  pressed.
- `bl_action_restore()` removes the marker (`last-written-blacklist.json`)
  after a successful restore, so the restored original is never labelled as
  edited.
- `report.txt` records the marker match for the backed-up copy and notes that
  system data is never modified.

## Erase semantics

`ok_blacklist_start_erase()` requires the BCAT save to be found + earlier probe
opened it read/write, and a parsed system-data `version` to exist. The worker:

1. **SCANNING** – rereads system data, `bcat:s` and the BCAT save.
2. Opens the save read/write and reads the current `blacklist.json` (existence
   is remembered for the created marker).
3. Computes `top = max(sysdata.version, current_save.version, bcat:s.version)`.
4. Chooses the body:
   - If `Blacklist/payload.json` exists: reads it (non-empty, < 1 MiB), parses
     JSON, requires `compatibility_version` (0 or 1), `version` and a
     `records` array, and requires `version > top`. The file bytes are written
     unchanged.
   - Otherwise writes upstream's empty list with `compatibility_version: 1`,
     `version: top + 1`, `"records": []`.
5. **BACKING_UP** – copies the entire BCAT save tree, JSON dumps, report and
   (if needed) `bcat-created.txt`. Any failure aborts.
6. **ERASING** – calls `bl_write_save_blacklist`: writes the file, updates meta
   sizes/adds entries, commits (`fsFsCommit`) and reads back the file/meta to
   verify. Existing `files.meta` data_id/digest are preserved.
7. Rescans sources silently, sets **DONE**. The user must reboot so `sdb`
   reloads the blacklist.

If the user calls `ok_blacklist_stop()` during backup, the partial copy is
removed and the phase returns to **IDLE** (`"Stopped."`); if it happens after a
complete backup but before write, the backup is kept and the save is not
modified. Stop during the final commit/restore copy is not acted on mid-write
to avoid leaving a half-applied save.

`ok_blacklist_start_backup_only()` runs the same scan + backup (no erase) and
ends **DONE**. It also writes the marker if the save currently has no
`blacklist.json`.

## Restore semantics

`ok_blacklist_start_restore_latest()` finds the lexicographically latest valid
backup folder under `Blacklist/backup/` (folder containing `bcat-save/`, the
marker, or a dump). Every directory under `backup/` counts toward `backups`;
`can_restore` is true only when at least one valid folder exists, and the
latest valid one is targeted.

- **Marker present** (`bcat-save` was made from a save without
  `blacklist.json`): opens the BCAT save read/write and calls
  `remove_save_blacklist` — deletes `blacklist.json`, removes its
  `files.meta` entry, removes the `blacklist` directory when that leaves
  `files.meta` empty, updates `directories.meta`, commits and verifies.
- **No marker**: walks `<backup>/bcat-save/` recursively and writes every
  directory/file back into the BCAT save via direct `FsFileSystem` calls
  (`bl_write_whole_file`), then `fsFsCommit`. This restores the original
  `blacklist.json` and the exact meta bytes backed up.

Restore does not create another backup and does not delete the backup folder
or its marker, so restoring the same latest backup again is safe. The phase is
**RESTORING** during the action and **DONE** afterwards; reboot for `sdb` to
load the restored list.

## Service lifecycle / implementation notes

- `ok_blacklist_init()` initializes the mutex, clears the log ring buffer,
  reads the firmware version via `hosversionGet()` (no `set:sys` handle is
  opened by this module), creates `Blacklist/` + `backup/` if missing, and
  performs the first synchronous scan. `main.c` already creates the SD dirs.
- `ok_blacklist_refresh()` is a no-op while a worker is active. When not busy
  it resets the phase to `OK_BLACKLIST_PHASE_IDLE` (including after DONE or
  ERROR), rescans all sources/backups/payload and updates the idle status text,
  so the UI can re-enter and reuse the tool. It does not stop or join a
  finished worker; the next `start_*` or `shutdown` reaps the thread.
- `ok_blacklist_shutdown()` requests stop, waits for and closes the worker if
  one was started, frees cached source copies, and marks the module
  uninitialized.
- Worker actions use a single libnx `Thread` (`threadCreate` + `threadStart`,
  128 KiB stack, priority 0x2C). `busy()` is true only while the worker is
  running; DONE/ERROR are not busy. Starting is refused while busy or when
  preconditions from the last scan fail.
- Every source/handle is opened and closed within one scan/action:
  `romfsMountFromDataArchive` ↔ `romfsUnmount("bl828")`,
  `bl_bcat_open_storage` ↔ `bl_bcat_close_storage`, `FsFileSystem` handles ↔
  `fsFsClose`, `FsSaveDataInfoReader` ↔ `fsSaveDataInfoReaderClose`.
  `bcat:s` may be held open by `sdb`; the scan reports save not writable and
  the UI should tell the user to reboot and retry.
- Status, phase, `last_backup`, `can_restore` and the "last backup" target are
  mutex-protected. Logs are kept in a 96-line ring (`ok_blacklist_log()`
  returns a flat NUL-terminated snapshot rebuilt under the mutex; callers
  should copy it if they need it across further log writes).
- `ok_blacklist_last_backup()` returns the latest valid backup path, or the
  target folder currently being created. Empty string when none exists.

## UI notes

- The idle screen lists the active blacklist records (`ok_blacklist_record_count()`
  / `ok_blacklist_record()`) in a scrollable left panel - `application_id`
  plus `function_id` / `type` chips - with an explicit empty state when the
  list has no entries, and the active copy/version above it tagged
  `Nintendo/original` or `edited` in gold (empty active BCAT lists say
  "This empty list was edited, not delivered by Nintendo."). The right panel
  shows the active source, versions/state from `OkBlacklistStatus` (with
  `Nintendo/original` vs `edited` labels per copy, e.g. `v10 (edited)` and
  `N original in Blacklist/backup/`), the `payload_present` note, provenance
  note, gold ban/reboot warning and the three actions (A back up & erase,
  X back up only - disabled when `bcat_save_edited`, Y restore latest).
  Up/Down scrolls the record list. Erasing an already-edited copy still works
  (higher version, original backup kept) and its confirmation sheet explains
  that the current copy is not backed up again.
- Preflight rows should show from `OkBlacklistStatus`:
  - BCAT save found + writable: `bcat_save_found` and
    `ok_blacklist_ready_to_erase()` (the probe reopens the save read/write);
  - backup folder writable / existing: `backups` count; `detail` summarizes
    versions;
  - current versions: `sysdata_has_version`/`sysdata_version`,
    `bcat_has_version`/`bcat_version`, `bcat_save_has_blacklist`.
  - `payload_present`/`payload_len` should be shown so the user knows a custom
    payload will be written instead of an empty list.
  - `blacklist_erased` means the BCAT save currently has no `blacklist.json`
    (the erase action writes an empty one, so it becomes false afterwards).
- **Ban warning:** before calling `ok_blacklist_start_erase()`, show a
  confirmation sheet warning that writing the BCAT copy may lead to a console
  ban (Unknown risk, user assumes it), and that the change persists across
  reboots (and possibly factory resets). Upstream wording:
  "Warning: writing over the BCAT blacklist may lead to this console being
  banned. We simply do not know, but you assume the risk."
  Also show the exact backup destination from `ok_blacklist_last_backup()`
  or `OK_BLACKLIST_BACKUP_DIR/<timestamp>/`.
- Show the log tail (`ok_blacklist_log()`), phase text
  (`ok_blacklist_status_text()`), and last backup path during/after actions.
  Stop button calls `ok_blacklist_stop()` and waits for `!ok_blacklist_busy()`.
- After DONE (erase/restore) display a **Reboot to apply** message; changes to
  the blacklist are only loaded by `sdb` after a reboot. A "Run again" /
  "Back" flow should call `ok_blacklist_refresh()` first (it clears DONE/ERROR
  back to IDLE and rereads status/backups).
- Offer "Restore latest backup" whenever `ok_blacklist_can_restore()` is true
  (prefer showing it on the confirm/done screens; it is an undo for the latest
  timestamped backup). A backup-only run also enables restore.

## Caveats

- No devkitPro toolchain was available in the authoring environment; libnx API
  usage was copied from upstream (`romfsMountFromDataArchive`, raw `bcat`
  dispatch, `fsOpenSaveDataFileSystem*`, `fsFs*`, meta byte offsets) and the
  worker thread uses standard libnx `Thread`/`Mutex` calls. Build/test on the
  `ounce-devkit` toolchain is still required.
- Because the module never uses `set:sys`, firmware in `report.txt` comes from
  `hosversionGet()` and may read `0.0.0` if libnx did not populate it.
- Restoring the non-created tree overwrites files present in the backup but
  does not delete unrelated files that appeared in the save after the backup.
  The erase path only modifies `blacklist.json` and the two meta files, so
  those are covered by the tree copy.
- `payload.json` is validated as upstream (top-level fields only); `sdb`
  semantics for individual records are not rechecked here.
