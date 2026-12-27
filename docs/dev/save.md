# Feature 2 — Install Exploit Savefile (developer notes)

Implementation for `include/ok_save.h`, ported from the save-restore path of
**switch2-gamevault** by **flex36ty** (`console/source/saves.cpp`), with no
gamevault networking, MTP, SMB or UI code.

| File | Purpose |
| --- | --- |
| `source/ok_save.c` | Self-contained async save installer: scan game folders/packages, preflight, target enumeration, backup, write, SHA-256 verify, commit, reopen verify, stop/shutdown. |
| `include/ok_save.h` | Public API (game list, save packages, target selection, preflight, worker). |
| `docs/dev/save.md` | This document. |

Add `source/ok_save.c` through the Makefile's normal `source/*.c` wildcard; no
extra libraries beyond libnx are needed (SHA-256 is libnx's
`sha256Context*`, threads/mutexes are libnx kernel primitives).

---

## SD card layout

```text
sdmc:/switch/OunceKnife/Save/
  <AnyFolder>/savedata.txt                    package (depth 1, any name)
  <Folder>/<AnyFolder>/savedata.txt           package (depth 2)
  <Folder>/<Folder>/<AnyFolder>/savedata.txt  package (depth 3)
  <TitleID>/                                  no savedata.txt fallback
  <GameName>/<TitleID>/                       no savedata.txt fallback
  <TitleID>-othertext/                        title ID extracted from folder name
  <GameName>/<TitleID>/<AnyName>/             optional grouping (existing saves)

sdmc:/backups/
  <Title>-YYYYMMDD-HHMMSS/
    savefile.txt             "backup by OunceKnife - <stamp> - <game>" (one line)
    files/                   full copy of the previous save tree (save-root mirror)
    manifest.txt             DIR/FILE lines with SHA-256 and hex-encoded paths
    save-info.bin            raw FsSaveDataInfo of the backed-up container
    save-attribute.bin       raw FsSaveDataAttribute used to mount it
    seal.bin                 SHA-256(attribute || manifest bytes)
    COMPLETE.txt             present only after backup readback + seal passed
```

- **Scan scope:** `scan_save_tree()` walks `Save/` recursively to a maximum
  directory depth of 3 (`depth 1 = Save/<Folder>`, `depth 2 = Save/A/B`,
  `depth 3 = Save/A/B/C`). Top-level legacy `Save/backup/` and hidden entries
  are skipped. Directories are visited in sorted order; new backups live at
  `sdmc:/backups/` outside the scanned `Save/` tree.
- **Marker packages:** any directory at depth 1..3 containing `savedata.txt`,
  legacy `save.txt`, or `title_id.txt` is treated as a package and its subtree
  is not scanned further. A directory with a gamevault bundle (`save-<id>/files/`
  or `files/` plus `manifest.txt`/`seal.bin`/`save-info.bin`/
  `save-attribute.bin`/`COMPLETE.txt`) is also a package even without a marker
  file.
- **Title-ID fallback without `savedata.txt`:** a directory whose basename
  contains a valid 16-hex title ID token at depth 1 (`Save/<TitleID>/`) or
  depth 2 (`Save/<GameName>/<TitleID>/`) is a package when it contains no
  nested marker/bundle package. `parse_title_id_from_name()` extracts the token
  anywhere in the basename (`010042D022AEA000`, `0x...`, or
  `010042D022AEA000-othertext`; suffix text is kept for unknown-title
  fallbacks). Nested packages inside a title-ID folder (e.g.
  `Save/Game/TitleID/Package/files/` or `.../savedata.txt`) are still picked up
  because the parent is then treated as a grouping folder.
- **Legacy layout:** a raw immediate subdirectory of a built-in game folder
  alias (`Save/Minecraft/OldSave/`) is still accepted; title ID falls back to
  that built-in alias when no title-ID folder/override is present.
- **Package source tree:** `find_package_bundle_source()` checks `save-<id>/files/`
  (lexicographically latest) first, then `files/` next to bundle metadata, and
  otherwise uses the package folder itself (raw tree, e.g. JKSV; root
  `.nx_save_meta.bin` is ignored). Each source tree mirrors the **root** of the
  installed save container: `Save/Minecraft/<AnyName>/worlds/Bedrock level/level.dat`
  is written as `/worlds/Bedrock level/level.dat` inside the save.
- **Package metadata:** `savedata.txt` supports `name`/`title`/`label`,
  `description`/`note`/`notes`, and `title_id`/`titleid`/`title-id`/`id`
  (`#`/`;` comments); a plain first non-empty line is used as the name if no
  name key is present. Legacy `save.txt` (first non-empty line) remains
  supported. If neither file supplies a label, the fallback name is the
  inferred game title for a title-ID/top-level package, or the package folder
  name for an arbitrary subfolder.
- **Title/name inference:** `ok_titles_refresh()` loads the bundled title DB
  (`source/titles_data.c` generated from `assets/titles.tsv`, plus optional
  `Blacklist/titles.txt` overrides). If a title ID resolves, its name becomes
  `SavePackage.game_display` and the group display name (built-in groups keep
  their canonical display names). Unknown IDs fall back to the title-ID folder
  suffix, the top game folder name, or the package name.
- **Title ID precedence:** package `title_id.txt` -> `title_id` from
  `savedata.txt` -> source-tree `title_id.txt` (when different) -> 16-hex token
  in the path (nearest component first: package name, then ancestors) ->
  built-in game folder alias. Invalid explicit overrides fail closed
  (`title_ok = false`) instead of falling back. `title_id.txt` format: optional
  UTF-8 BOM, whitespace, optional `0x`, 1..16 hex digits, trailing whitespace,
  end of file; non-zero and aligned to `0x1000`; max 127 bytes.
- **Grouping:** packages are grouped by effective title ID. Groups 0..2 are
  always the built-ins (`Minecraft`, `Seedsow`, `Civilization7`); extra title
  IDs are appended up to `OK_SAVE_MAX_GAMES` (32), with at most
  `OK_SAVE_MAX_PACKAGES` (16) packages per group, sorted by `rel_path`.
  `rel_path` is relative to `Save/` (e.g. `Minecraft/0100D71004694000/RemoteJSLoader SaveFile`),
  exposed by `ok_save_package_rel_path()`. A group's `folder_name` is the
  actual top folder basename. `ok_save_refresh()` re-scans all packages/groups
  and restores the selected group key, package `rel_path` and target
  `save_data_id` when still present.
  `ok_save_select_package()` applies the selection immediately (source tree
  stats + effective title); `ok_save_start()` copies the selected package
  source folder into the worker job.
- **Ignored root-level files** (only at the top of the source tree):
  `title_id.txt`, `save.txt`, `savedata.txt`, JKSV `.nx_save_meta.bin` and
  `README*.md` (all case-insensitive). Everything else, including nested files
  named `README.md`, is treated as save content.

### Source tree validation

Validation runs during `ok_save_refresh()` (counts/errors) and again on the
worker in `OK_SAVE_PHASE_SCANNING` before anything is touched:

- Entry names: non-empty ASCII 32..126 only, no `/ \ :`, not `.`/`..`, no
  trailing `.` or space, at most 255 bytes.
- Relative save-root paths must be shorter than `FS_MAX_PATH` (769), and the
  full SD path `<game folder>/<relative>` must fit `FS_MAX_PATH` too.
- Maximum 32 levels of nesting, 10,000 entries total, 512 MiB total file bytes.
- No case-insensitive duplicate paths (e.g. `A.dat` and `a.dat`).
- Only regular files and directories; links/special entries are rejected.
- Root metadata files above are skipped before validation.

Limits are intentionally conservative and match/extends gamevault's
`10000` entries, safe-name rules and `512 MiB` save limit. Current save
containers larger than 512 MiB or deeper than 32 levels fail before clearing
(backup is retained/partial).

---

## Built-in title IDs

The three built-in example groups (used when no higher-priority title ID is
found in files or folder names):

| Built-in group | Built-in title ID | Display name |
| --- | --- | --- |
| `Minecraft` | `0100D71004694000` | Minecraft (Bedrock Edition) |
| `Seedsow` | `010042D022AEA000` | Seedsow Lullaby |
| `Civilization7` | `0100C3601518C000` | Sid Meier's Civilization VII |

Game folder aliases (legacy fallback when no title ID is set):
`Minecraft` / `Minecraft (Bedrock Edition)` / `Minecraft Bedrock Edition`;
`Seedsow` / `Seedsow Lullaby Demo` / `Seedsow Lullaby` / `Seedsow Demo`;
`Civilization7` / `Civ7` / `Civilization VII` / `Sid Meier's Civilization VII`.

Any other 16-hex title ID is supported through the fallback locations or
`savedata.txt`/`title_id.txt`; the display name comes from the bundled title
database when known. Some editions or console configurations enumerate a save
under a different application id (for example a native Switch 2 program id
such as `04008A90274EC000` for the Switch 2 Edition or
`0400C3601518C000`/`0400C3601518C001` for Civ VII); use a folder title ID or
`title_id.txt` if the console does not list the expected installed save.

---

## Installed-save discovery and preflight

Ported libnx usage (identical to gamevault `saves.cpp` / `visual.cpp`):

```c
fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User)
fsSaveDataInfoReaderRead(&reader, rows, 16, &count)   // pages of 16, max 4096 pages
fsSaveDataInfoReaderClose(&reader)
```

A row is accepted for a game when `application_id` equals the game title id
and:

- `save_data_space_id == FsSaveDataSpaceId_User`
- `save_data_rank == FsSaveDataRank_Primary`
- `save_data_type` is `FsSaveDataType_Account` or `FsSaveDataType_Device`
- `system_save_data_id == 0` (same constraint gamevault applies in
  `loadSaves()` / `compatibleSaveDestination()`)

Console users are resolved during every refresh via `accountInitialize` /
`accountListAllUsers(ACC_USER_LIST_SIZE)` / `accountGetProfile` /
`accountProfileGet` (`AccountProfileBase.nickname`), then `accountExit()`.
Failure is non-fatal. Each accepted row's `FsSaveDataInfo.uid` is matched to
that list; Account targets are ordered by console user order then
`save_data_id`, while Device targets sort after users. Each target is probed
with `fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr)` and
its used bytes are summed for the label `"<nickname> - <size>"` (Account
fallback: `"User <uid> - <size>"`; Device: `"Device save - <size>"`) and for the
size overview. Multiple users with a save for the same title each produce a
separate target row. Targets that cannot be opened are dropped. The selected
target is preserved by `save_data_id` across refreshes.

`ok_save_game_running()` / `game_closed` use the same check as gamevault's
`closed()`: `pmdmntInitialize()`, `pmdmntGetProcessId(&pid, title)`,
`pmdmntExit()`. Only `MAKERESULT(15, 1)` proves the title is not running; any
other result (including service errors) is treated as running/unknown, so
preflight stays red.

### Preflight rows (`OkSavePreflight`)

| Field | True when |
| --- | --- |
| `folder_ok` | selected package exists and passed source validation with at least one file |
| `title_ok` | effective title ID is valid (file override, savedata title_id, folder token, or built-in alias) |
| `save_exists` | at least one accepted installed save target (any console user) was found |
| `game_closed` | `pmdmnt` proved the title is not running |
| `target_selected` | a target index is selected |
| `ready` | all of the above |

`message` priority and wording:

1. package/folder problem or tree validation error (e.g. `Save/<Group>/ folder is missing`, `No save package found - add <TitleID>/ or savedata.txt`, invalid name/depth/count/size)
2. invalid title ID (`title_id.txt / savedata.txt title_id is not valid`)
3. no installed save: `Launch the game once so it creates a save, then return`
   (plus `(Save list unavailable)` if `fsOpenSaveDataInfoReader` failed)
4. game running: `Close <display> completely, then return`
5. `Choose an installed save container`
6. ready: `Ready: <n> files (<size>) -> <target label>`

The module **never creates a save container**; it only writes into one that
already exists for the selected title id. This is the red preflight when the
game has never been launched on the profile.

---

## Backup layout

`sdmc:/backups/<Title>-<YYYYMMDD-HHMMSS>/` is created with `mkdir` using console
local time (`localtime` + `strftime("%Y%m%d-%H%M%S")`). If that name already
exists, the worker sleeps 1 s and retries up to five times. The path is
published by `ok_save_backup_path()` as soon as the backup root is created, and
is retained on failure/cancel so the UI can show where recovery data is.

Files inside the backup (gamevault snapshot format, one container per folder):

- `save-info.bin` — raw `FsSaveDataInfo` copied from enumeration.
- `save-attribute.bin` — raw `FsSaveDataAttribute` (application id, uid,
  type/rank/index, system id) used for mounts.
- `files/<path>` — full mirror of the previous save root. Every directory is
  created during enumeration; every file is copied with a 256 KiB buffer.
- `manifest.txt` — lines in traversal order:
  - `DIR <lower-hex path bytes>`
  - `FILE <sha256 lower hex> <decimal size> <lower-hex path bytes>`
- `seal.bin` — 32-byte SHA-256 of `save-attribute.bin` bytes followed by the
  exact `manifest.txt` bytes read back from SD.
- `savefile.txt` — one-line text file:
  `backup by OunceKnife - <YYYYMMDD-HHMMSS> - <game display name>\n`.
- `COMPLETE.txt` — written only after manifest readback/seal, `savefile.txt`
  and all backup file readback verifications succeeded.

Backup procedure (worker, `OK_SAVE_PHASE_BACKING_UP`):

1. Write `save-info.bin` and `save-attribute.bin` with `fflush` + `fsync`.
2. Mount the current save read-only with `fsOpenReadOnlySaveDataFileSystem`.
3. Enumerate the save root with `fsFsOpenDirectory` (`ReadDirs | ReadFiles`),
   `fsDirRead`; reject unsafe/duplicate/oversized entries; create matching
   directories under `files/`.
4. Check SD card free space (`fsOpenSdCardFileSystem` + `fsFsGetFreeSpace("/")`)
   is at least the current save byte total.
5. For every file: `fsFsOpenFile(..., FsOpenMode_Read)`, `fsFileGetSize` size
   check, stream with `fsFileRead(..., FsReadOption_None, &got)`, write backup
   file, SHA-256 while copying, flush/fsync/close, recheck source size with
   `fsFileGetSize`, read the backup file back and compare SHA-256 with the
   copy hash, append manifest line.
6. Flush/fsync/close manifest, read it back (`<=16 MiB`), compute and write
   `seal.bin`, write `savefile.txt`, write `COMPLETE.txt`, log `Backup verified`.

The source save is never modified during backup. On any failure the partial
backup folder is left without `COMPLETE.txt`; the target save has not been
cleared yet.

Recovery is manual (the module has no restore UI): stop the game, then use a
save tool (e.g. gamevault's restore path or JKSV-style restore) with
`files/` as the save root and `save-attribute.bin` / `save-info.bin` for
identity. Keep the folder until the game has loaded and saved normally.

---

## Write / verify sequence

Worker thread (`threadCreate` 256 KiB stack, priority `0x2C`, default core) is
started by `ok_save_start()` after preflight is green and a job snapshot is
copied. All status/log/progress values are published under a libnx `Mutex`.

1. **SCANNING** — `pmdmnt` game-closed check; scan source tree (validation
   above); hash every source file with SHA-256 and record expected hashes
   (progress: step = files/entries hashed, bytes = source bytes).
2. Re-enumerate installed saves and require the exact selected save
   `save_data_id` + `FsSaveDataAttribute` still exists unchanged (`destinationNow`
   port: pages of 16 via `fsOpenSaveDataInfoReader` / `fsSaveDataInfoReaderRead`,
   `memcmp` with expected attribute). Probe read-only mount with
   `fsOpenReadOnlySaveDataFileSystem`.
3. **BACKING_UP** — create backup folder, snapshot as described above; publish
   backup path.
4. Re-check `pmdmnt` closed and `destinationNow` again.
5. **WRITING** — `fsOpenSaveDataFileSystem(&target, FsSaveDataSpaceId_User, &attr)`;
   verify the live target tree against the backup entries/hashes (detects the
   save changing during backup; nothing cleared on mismatch);
   `fsFsGetFreeSpace(&target, "/", &free)` and require
   `source_bytes <= backup_bytes + free` (else `Destination save is too small;
   no files changed`); `fsFsCleanDirectoryRecursively(&target, "/")`.
   Then for each source entry in parent-before-child order:
   - directory: `fsFsCreateDirectory`
   - file: `fopen` source, `fsFsCreateFile(size, 0)`, `fsFsOpenFile(Write)`,
     stream 256 KiB chunks with `fsFileWrite(..., FsWriteOption_None)`,
     re-hash source while writing (must equal scan hash and exact size),
     `fsFileFlush`, close. Progress step/bytes updated per entry/chunk.
6. **VERIFYING** — verify live target against source entries/hashes:
   enumerate every directory with `fsFsOpenDirectory`, `fsDirRead`; require
   exact entry set (no missing/unexpected/duplicate entries), type, size, and
   SHA-256 read via `fsFsOpenFile(Read)` + `fsFileRead`. Then `fsFsCommit`,
   `fsFsClose`, reopen with `fsOpenReadOnlySaveDataFileSystem`, and verify the
   whole tree again.
7. On success: `verify_result = "SHA-256 OK - <N> files"`, phase `DONE`,
   status `Save written and verified`; log reports file count, bytes and
   backup path. The UI presents this as the exploit savefile being installed. Done screen can also read `ok_save_game_file_count()` /
   `ok_save_game_byte_count()` and `ok_save_backup_path()`.

On any failure or cancellation: phase `ERROR`, status `Error: ...` (or
`Error: Stopped by user.`), log line `ERROR: ...`, backup folder retained.
Cancellation is cooperative and checked between chunks (`256 KiB`) and per
entry; stopping between clean and commit can leave the target save partially
written, so the backup is the recovery source. Before `fsFsCommit`, a failure
leaves the target uncommitted; after commit failure/reopen-verify failure the
new tree may already be committed while the backup remains available.

Progress fields by phase:

| Phase | step/total | bytes_done/bytes_total |
| --- | --- | --- |
| `SCANNING` | files/entries hashed of source entries | hashed bytes of source bytes |
| `BACKING_UP` | backup entries processed of current save entries | bytes copied of current save bytes |
| `WRITING` | source entries written of source entries (pre-clear verify briefly reports backup totals) | bytes written of source bytes |
| `VERIFYING` | entries verified of expected entries (pre-commit then post-commit passes) | bytes read of expected bytes |

`ok_save_busy()` is true only in `SCANNING`, `BACKING_UP`, `WRITING`,
`VERIFYING`. `ok_save_phase()` returns `DONE`/`ERROR` after the worker ends.

### Refresh / stop / shutdown semantics

- `ok_save_refresh()` is ignored while busy. When not busy (including phase
  `DONE` or `ERROR`) it joins/closes the finished worker, resets phase to
  `OK_SAVE_PHASE_IDLE`, clears progress/log/verify result and re-scans all
  Save folders plus installed saves for the current titles (selection per
  game is preserved by save id). `backup_path` is kept until the next start so
  the last recovery folder stays visible. The UI should call refresh after
  `ok_save_select_game()` and after done/error, including after launching the
  game once to create a save.
- `ok_save_select_game(i)` only changes the selected index (0..2); it does not
  refresh. Call `ok_save_refresh()` afterwards.
- `ok_save_select_target(i)` updates the selected target and remembers its id.
- `ok_save_start()` returns false without starting if busy or preflight is not
  ready (status/log explain the refusal). On success it clears the previous
  run's log/verify/backup path and starts the worker.
- `ok_save_stop()` sets a cancel flag; worker exits cooperatively and lands in
  `ERROR` (`Stopped by user.`) with any backup kept. It does not block the UI.
- `ok_save_shutdown()` requests cancel, waits via `threadWaitForExit` and
  closes the thread handle. Safe to call even if no worker ran.
- `ok_save_init()` creates `Save/` and `sdmc:/backups/`, resets state and does an
  initial refresh.

---

## Runtime prerequisites

- Switch 2 homebrew environment (kaiHEN / ounce) with libnx `fs`, `pmdmnt`
  access sufficient to enumerate user saves and mount another title's save
  read-only/read-write (same runtime requirement as gamevault's save restore:
  the fs permission / save access route must be active). No network services
  are used.
- SD card mounted at `sdmc:` with room for the recovery backup (checked against
  current save bytes) and the save folder tree.
- The selected game must already have an installed primary Account or Device
  save under `FsSaveDataSpaceId_User` for the chosen title id (launch it once
  on that profile first).
- The game must be fully closed (not suspended/running); `pmdmnt` query must
  return `MAKERESULT(15, 1)`.
- `sdmc:/switch/OunceKnife/Save/` containing at least one package: any
  folder at depth 1..3 with `savedata.txt`, or a title-ID fallback folder
  `Save/<TitleID>/` / `Save/<GameName>/<TitleID>/` (optionally
  `<TitleID>-othertext`); optional package-root `save.txt`/`title_id.txt`.
- Console clock set sanely for backup timestamp names (a wrong clock still
  works, only the folder name changes).

## UI integration notes

- Screen 1 (Select) is a full-width **three-column workspace** with no
  requirements panel: **GAME**, **SAVE PACKAGE**, **TARGET USER SAVE**; six
  visible rows per column (`SAVE_LIST_ROWS`) with auto-scroll and `selected /
  total` counters. **Left/Right** cycles focus across the three columns,
  **Up/Down** changes the focused selection, touch selects a row and its
  column. The focused column has an accent outline + white title; selected rows
  use the blue selected styling.
  - GAME uses `ok_save_game_count()` / `ok_save_game_key()` / display (three
    built-ins first, extra title IDs appended) and `ok_save_package_count()`
    per group. `ok_save_select_game()` only changes the index and does not
    refresh; the UI calls `ok_save_refresh()` after changing game (or on
    rescan).
  - SAVE PACKAGE uses `ok_save_package_label()` and
    `ok_save_package_rel_path()` (relative to `Save/`); selecting a package
    calls `ok_save_select_package()` (preflight fields/title override update
    immediately) and the UI refreshes to update target saves.
  - TARGET USER SAVE uses `ok_save_target_count()` /
    `ok_save_target_label()` (profile nickname + size; display splits them
    into the row's title/subtitle) and `ok_save_select_target()`. Empty state
    explains `No existing save for this title` / launch the game once per
    user, then press X.
- The bottom summary panel shows the selected package label, full relative
  path plus file count/size, and three status cells driven by
  `OkSavePreflight`: **TITLE ID** (`title_ok`, `ok_save_game_title_id()`),
  **TARGET USER** (`save_exists && target_selected`, target label), and
  **GAME CLOSED** (`game_closed`). A status line shows the ready message or
  `message` (red) when blocked; the primary **Install savefile** action is
  disabled until `ready`. The status line also notes only the selected user's
  save container is replaced.
- The top-right Save status pill uses `ok_save_summary()` (aggregated across
  **all** groups, not just the selected game), cached alongside `g_save_pf` in
  `cache_save()`: `any_ready` -> **Ready**, else no `any_save` -> **No save
  yet**, else **Setup needed**. This prevents a false "No save yet" when the
  selected built-in group has no save while another discovered title is ready.
- Confirmation sheet (destructive): show the selected package label/folder,
  source tree (file count/bytes), selected user/target label, game title id,
  and backup destination pattern
  `sdmc:/backups/<Title>-<YYYYMMDD-HHMMSS>/` (exact timestamp is created when
  the worker starts). Make clear the target save is
  cleared and replaced and the backup is a manual recovery copy.
- Progress screen: poll `ok_save_phase()`, `ok_save_busy()`, `ok_save_step()`,
  `ok_save_total()`, `ok_save_bytes_done()`, `ok_save_bytes_total()`,
  `ok_save_status()`, `ok_save_log()`, `ok_save_backup_path()` once per frame
  (getters are mutex-protected snapshots; call them from the UI thread and do
  not hold the returned pointers across frames if another thread may also call
  the same getter). Map phases to labels: Scanning / Backing up / Writing /
  Verifying.
- Stop button / B: call `ok_save_stop()`, keep polling until `ok_save_busy()`
  is false, then show the error state with the backup path; allow
  `ok_save_refresh()` to retry.
- Done screen: `ok_save_verify_result()` (e.g. `SHA-256 OK - 14 files`),
  source `file_count`/`byte_count`, and `ok_save_backup_path()` for the
  recovery folder. Error screen: `ok_save_status()` + backup path + log tail;
  offer retry via `ok_save_refresh()` then `ok_save_start()`. If preflight was
  red because the game was never launched, tell the user to launch the game
  once to create a save, close it, return to OunceKnife and press X
  (`ok_save_refresh()`).
- Title/override UI hint: show the active title id and "Override" badge;
  mention that `title_id.txt`, `savedata.txt` title_id, folder-name title IDs
  and inferred titles work. Built-in example IDs: Minecraft
  `0100D71004694000`, Seedsow Lullaby `010042D022AEA000`, Civilization VII
  `0100C3601518C000`.
- Call `ok_save_shutdown()` on app exit (main.c does).

## Caveats / limits

- No devkitPro hardware build or Switch 2 runtime test was available while
  writing this module; libnx calls are copied from gamevault `saves.cpp`,
  `profiles.cpp`, `visual.cpp` and `games.cpp` and checked against libnx
  headers bundled in the reference. Verify on console before shipping.
- The three built-in default IDs are only fallbacks for legacy game-folder
  aliases. Any title ID can be supplied via `savedata.txt`, `title_id.txt`, or
  a folder-name token; if a game updates to a new application id or the console
  enumerates a different edition, fix it with `title_id.txt` without a rebuild.
- Only Account/Device primary saves in `FsSaveDataSpaceId_User` with
  `system_save_data_id == 0` are listed/writable (matches gamevault's
  compatibility rule). Saves on SD (`SdUser`) or secondary ranks are not.
- Only one existing container (the selected user's target save) is rewritten;
  multi-user consoles pick the matching user/nickname target row. Account
  profile nicknames require `account` service access; if unavailable, rows
  still appear with `User <uid>` fallbacks and remain selectable.
- 512 MiB / 10,000 entry / 32 depth limits: a larger current save or source
  tree fails before clearing. Backup manifest readback is capped at 16 MiB.
- Backup folder name is timestamped to the second; collision retries wait up
  to 5 seconds.
- Backup is a snapshot, not an automatic restore; restoring it is manual.
- Stop/cancel is cooperative; a stop after clearing starts but before commit
  can leave a partial target save — the backup is the recovery path.
- No gamevault SMB/FTP/MTP/UI, no save creation, no license/account changes.
