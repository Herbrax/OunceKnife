# OunceKnife — requirements & design brief

This document records everything requested for **OunceKnife**, the Nintendo
Switch 2 homebrew by **Herbrax**, and how each requirement is met.

## 1. Project identity

- **Name:** OunceKnife
- **Platform:** Nintendo Switch 2 homebrew (kaiHEN / ounce homebrew environment,
  libnx + libounce, built with the `ounce-devkit` Switch 2 toolchain).
- **Purpose:** a single `.nro` jailbreak toolbox with three utilities for
  a Switch 2 already running homebrew.
- **UX:** the same look and feel across all tools: 1920×1080 software-rendered UI, same palette,
  rounded panels, cards, wordmark top bar, contextual status pill, bottom
  controller hint bar, first-run pre-flight popups with guide buttons,
  step-by-step tool screens (preflight checklist → action → progress/log →
  done/error), confirmation sheets, toasts, and the `-` menu with
  Help (guide reader) / About.
- **Build:** C/C++ sources under `source/`, headers under `include/`, fonts
  under `assets/fonts/`, host preview renderer under `tools/`, CI workflow under
  `.github/workflows/`.

## 2. Feature 1 — Install the exFAT driver

**Reference:** `D:\nx2-exfat-installer` (**nx2-exfat-installer**, by
**JmpCallPoo**; Switch 2 homebrew).

- Ports the **standalone SD installation** path (`InstallFromSd`): it runs a
  loopback `nim` contents server on TCP 55556 and feeds the console's own
  `ns:su` SystemUpdate receiver (`ExecuteReceiveAndApply`), which flashes the
  exFAT BootImagePackage (`ns:su`, `ncm`, `nim`, `nssu` native services).
- **SD layout** (`sdmc:/switch/OunceKnife/exfat/`):

  ```text
  exfat/
    SW2FW/
      <anything>/        Switch 2 23.0.1 firmware: .cnmt + .cnmt.nca + .nca
    SW1FW/               unpacked Switch 1 firmware (recursive; contains ns NCA)
    SW1 ProdKeys/prod.keys Switch 1 prod.keys
    delivery_info.bin    (optional shortcut, upstream-compatible)
    hmac_key.bin/.txt    (optional shortcut, upstream-compatible)
  ```

  `SW2FW/` is scanned recursively for any folder containing a `.cnmt`
  firmware set (the subfolder name can be anything). `SW1FW/` is searched
  recursively for the Switch 1 `ns` program NCA. Legacy `firmwares/<NAME>/`
  and `nx1_fw/` layouts are still accepted. `prod.keys` is read from
  `exfat/SW1 ProdKeys/prod.keys`, with legacy fallbacks `exfat/prod.keys` and
  `sdmc:/switch/prod.keys`.
- **Requires** Switch 2 firmware **23.0.1**, the unpacked Switch 1 firmware and
  `prod.keys`. No Switch 1/2 firmware or `prod.keys` are provided in this repository; save packages are included under `Save/`.
- Preflight rows: exFAT firmware folder (SystemUpdate + exFAT BIP meta + NCAs),
  Switch 1 unpacked firmware / key material, `prod.keys`, `ns:su` available,
  and an **exFAT driver state** row. Device state is probed with
  `nsGetSystemDeliveryInfo().has_exfat` and the NCM BuiltInSystem
  `BootImagePackage` list (`0x040000000000081b`). When the driver is already
  installed, or when neither probe can confirm it is absent, `ok_exfat_ready()`
  is false and the installer is disabled (no reflash).
- Runs on a worker thread with a live phase (verifying → streaming → applying
  → done/error), nim byte/meta/content counters and a log tail. Falls back
  from `127.0.0.1` to the console's own Wi-Fi IP automatically if the loopback
  bind/receive is rejected.
- On success: reboot to enable exFAT.

## 3. Feature 2 - Install Exploit Savefile (save packages by title ID / savedata.txt)

**Reference:** https://github.com/flex36ty/switch2-gamevault (by **flex36ty**),
save backup/restore path (`console/source/saves.cpp`).

- **SD layout** (`sdmc:/switch/OunceKnife/Save/`):

  ```text
  Save/
    <AnyFolder>/savedata.txt                    package (depth 1, any name)
    <Folder>/<AnyFolder>/savedata.txt           package (depth 2)
    <Folder>/<Folder>/<AnyFolder>/savedata.txt  package (depth 3)
    <TitleID>/                                  no savedata.txt fallback
    <GameName>/<TitleID>/                       no savedata.txt fallback
    <GameName>/<TitleID>/<AnyName>/             optional grouping (existing saves)
    <TitleID>-othertext/                        title ID extracted from folder name

  sdmc:/backups/
    <Title>-YYYYMMDD-HHMMSS>/                   automatic rollback copy before each write
      savefile.txt                              backup by OunceKnife - timestamp - game name
  ```

- **Discovery rules:**
  - Any directory at depth 1, 2 or 3 under `Save/` containing `savedata.txt`
    is a package regardless of its folder name. Legacy `save.txt` and
    `title_id.txt` markers are also accepted.
  - Without `savedata.txt`, the package itself must sit in
    `Save/<TitleID>/` or `Save/<GameName>/<TitleID>/`. A folder name such as
    `010042D022AEA000-othertext` works: the 16-hex title ID token is extracted.
  - Gamevault-style `files/` bundles (with `manifest.txt`/`seal.bin`/etc.) and
    legacy `save-<id>/files/` are detected too; otherwise the package folder
    itself mirrors the root of the installed save container (JKSV dumps work;
    root `.nx_save_meta.bin` is ignored).
- **Metadata fallback:** without `savedata.txt`/`save.txt`, the game/title name
  is inferred from the bundled title-ID database (`assets/titles.tsv` ->
  `source/titles_data.c`, ~30k entries, with optional `Blacklist/titles.txt`
  overrides). The UI groups packages by effective title ID; the three built-in
  groups come first and any other title ID discovered is appended as a group.
  Unknown title IDs fall back to a folder suffix / game folder / package name.
- **Explicit metadata:** `savedata.txt` supplies a UI label (`name = ...`,
  plain first line, aliases `title`/`label`), optional `description = ...` and
  optional `title_id = ...`; legacy `save.txt` and `title_id.txt` still work.
  Title ID precedence: package `title_id.txt` -> `savedata.txt` title_id ->
  source-tree `title_id.txt` -> folder title-ID token -> built-in game folder
  alias.
- **Built-in title ID examples:** Minecraft (Bedrock Edition)
  `0100D71004694000`, Seedsow Lullaby `010042D022AEA000`, Civilization VII
  `0100C3601518C000`. Any other 16-hex title ID works the same way; `title_id.txt`
  overrides all of them.
- **Only writes if the game already has an installed savefile**: the target
  is discovered through `fsOpenSaveDataInfoReader(FsSaveDataSpaceId_User)` for
  that title id (account/device primary saves). If no save exists, preflight
  is red: "launch the game once so it creates a save, then return".
- **Per-user target selection:** installed saves are enumerated for all users
  (Account + Device primary saves), and console users are resolved with
  `accountInitialize` / `accountListAllUsers` / `accountGetProfile` /
  `accountProfileGet` so each target row shows that user's profile nickname
  (fallback `User <uid>` or `Device save` if profiles are unavailable). Selecting
  a target row uses that row's `FsSaveDataAttribute` (including `uid`) and
  `save_data_id`; only the chosen user's save container is replaced. Targets
  are ordered by console user order, then save ID, and the selected
  `save_data_id` is preserved across rescans.
- The game must be closed (checked with `pmdmnt`, as upstream does).
- **Write path:** validate the source tree (names, depth, counts, size), snapshot
  the current save contents to `/backups/<Title>-<timestamp>/` first, check
  free space, clear the save root, write every file/directory, read back and
  verify SHA-256 of the whole tree, commit and re-verify. Failure leaves the
  backup folder for recovery.
- Progress/log/status exposed to the UI; done screen reports verified file
  count/bytes and the backup path.

## 4. Feature 3 — Blacklist Tool (view, back up, erase `blacklist.json`)

**Reference:** https://github.com/s8n/blacklist-tool (by **s8n/aveao**).

- **Viewer:** the left panel lists the titles in the active blacklist copy
  (BCAT only when its version is higher than system data, matching `sdb`):
  `application_id`, `function_id` and `type` per record, scrollable with
  Up/Down, with an explicit empty state. The right panel shows which copy is
  active and its version alongside the source versions and backup count.
  Each row resolves the record's `application_id`/`program_id` to a game name
  from a bundled title-ID database (~30k entries generated from Switchbrew
  title lists + titledb, `assets/titles.tsv`), with `Blacklist/titles.txt`
  overrides; raw `function_id_raw`/`type_raw` are decoded too.
  Copies are labelled **Nintendo/original** vs **edited**: the exact last
  file OunceKnife wrote is stored in `Blacklist/last-written-blacklist.json`
  and compared against the current BCAT copies (removed by restore). An empty
  BCAT list is additionally shown as "This empty list was edited, not
  delivered by Nintendo." because another tool may have written it.
- **Original-only backups:** an edited BCAT copy recognized by that marker is
  never backed up again (no fake newest backup); Back up only is disabled for
  it, erasing again writes a higher version while keeping the existing
  original backup, and the erase confirmation sheet explains the skip.
- Same mechanics as the Switch 2 build of `blacklist-tool`:
  - system data `0x0400000000000828` (`FunctionBlackList`) via
    `romfsMountFromDataArchive`,
  - BCAT delivery cache via `bcat:s` (`0x040000000000102E`),
  - the BCAT delivery cache **save** `0x8000000000010005` via `fs` (direct
    `FsFileSystem` access, updating `/directories/blacklist/files.meta` with
    `write_save_blacklist`).
- **Backup copy location:** `sdmc:/switch/OunceKnife/Blacklist/backup/`
  (`<YYYYMMDD-HHMMSS>/` per run) containing:
  - `bcat-save/` — full copy of the BCAT delivery cache save before touching it,
  - `sysdata-blacklist.json`, `bcat-blacklist.json`, `bcat-save-blacklist.json`
    when read,
  - `report.txt` (diagnostic readout),
  - `bcat-created.txt` marker if the BCAT save had no `blacklist.json` before.
- **Erase:** write an empty list `{"version": <same/higher>}` into the BCAT
  save's `blacklist.json` (upstream "Write Empty" behaviour), or write
  `Blacklist/payload.json` instead if present (upstream option). Updating the
  BCAT meta keeps `bcat:s`/`sdb` able to open it. Reboot afterwards.
- Extra safety ported from upstream's "Restore Original": **Restore latest
  backup** puts the backed-up BCAT save tree back (or removes a
  created `blacklist.json`).
- Preflight rows: BCAT save found + writable, backup folder writable, plus
  current versions read from system data / BCAT. A ban-warning confirmation
  sheet is shown before writing (upstream warning: writing the BCAT copy may
  risk a console ban; changes persist across reboots).

## 5. SD card layout (summary)

```text
sdmc:/switch/OunceKnife.nro              built homebrew
sdmc:/switch/OunceKnife/                 app data dir (auto-created)
  Help/                                  embedded tutorials written on launch
    Exfat-Tutorial.md
    Save-Tutorial.md
    Blacklist-Tutorial.md
    About.md
  exfat/
    SW2FW/<anything>/                    Switch 2 23.0.1 firmware
    SW1FW/                               unpacked Switch 1 firmware (recursive)
    SW1 ProdKeys/prod.keys               Switch 1 keys
  Save/
    <AnyFolder>[/<Folder>[/<Folder>]]/   directory with savedata.txt (up to 3 deep)
    <TitleID>/                           fallback raw/bundle package (ID inferred)
    <GameName>/<TitleID>/                fallback raw/bundle package (ID inferred)
    Minecraft/<TitleID>/<AnyName>/       example title-ID grouped package
    Seedsow/<TitleID>/<AnyName>/         Seedsow Lullaby Demo/ etc. aliases also work
    Civilization7/<TitleID>/<AnyName>/   Civ7/ / Civilization VII/ aliases also work
  Blacklist/
    backup/                              original (Nintendo-delivered) copies only
    payload.json                         optional custom blacklist
    titles.txt                           optional title ID -> game name overrides
    last-written-blacklist.json          provenance marker for edited copies
  OunceKnife.log                         app log

sdmc:/backups/                            automatic save backups (SD root)
  <Title>-YYYYMMDD-HHMMSS>/
    savefile.txt                         backup by OunceKnife - timestamp - game name
```

On first launch OunceKnife creates `exfat/SW2FW/`, `exfat/SW1FW/` and
`exfat/SW1 ProdKeys/` if they are missing.

No Switch 1 firmware, Switch 2 firmware or `prod.keys` are provided in this repository. Save packages are included under `Save/`.

## 6. Documentation, credits and licensing

- `README.md` — overview, features, requirements, SD setup, build.
- `FEATURES.md` - UX/screen reference.
- `CREDITS.md` — authors of every ported project:
  - **JmpCallPoo** — **nx2-exfat-installer** (feature 1 exFAT driver install;
    original Switch 2 homebrew and the 23.0.1 LDN firmware research).
  - **flex36ty** — **switch2-gamevault** (feature 2 save write/restore logic).
  - **s8n/aveao** — **blacklist-tool** (feature 3 blacklist backup/erase; also
    thank **Syboxez** and **fryskii** for upstream testing).
  - **Herbrax** - OunceKnife author (UI/visual language + renderer code,
    GPLv3).
  - Upstream acknowledgements from those projects (kaiHEN/ouncebrew, kurumuz,
    Gezine/CivSwitch, misshexa66/OunceCake, BlafKing/OunceCake-Civ7,
    HerXayah/civ7-fs, civswitch-kit, slapah/Hokage, pepsipu/ns2jb, libnx,
    devkitPro, stb, Noto Sans / IBM Plex Mono (OFL)).
- `LICENSES.md` — component/licence summary (project GPLv3, libnx ISC, stb,
  fonts OFL, upstream repos' own terms, GPL note for kaiHEN-derived work).
- `LICENSE` - GNU GPL v3.0.
- `DISCLAIMER.md` — unofficial, unaffiliated, trademarks, no-ban-guarantee,
  data-loss warning for save writes / exFAT flash / blacklist writes.
- `payloads/*-Tutorial.md` — three user guides embedded in the NRO and written
  to `OunceKnife/Help/` on launch; reachable from Menu → Help and each tool's
  first-run modal (`Y Open guide`).

## 7. UX map

- **Home — "Choose a tool"**: wordmark top-left, three cards in a row:
  1. **Install exFAT Driver** — "Offline exFAT activation for Switch 2"
  2. **Install Exploit Savefile** - "Restore save packages with exploits"
  3. **Blacklist Tool** — "View, back up and erase blacklist.json"
  plus footer hints, and `-` menu (Help/About).
- **Per-tool screens**: first-run intro modal (with `Y Open guide`),
  requirements checklist where applicable (exFAT/blacklist), the save tool's
  full-width three-column selector (**GAME** / **SAVE PACKAGE** /
  **TARGET USER SAVE**) with a bottom summary bar of status cells and an
  action button, live progress bar + counters + log tail, done and error
  screens with retry.
- **Controls:** D-pad move/choose, **A** start/confirm, **Y** guide/auto where
  applicable, **X** rescan/verify-again, **B** back/home, touch on rows/buttons.
- **Destructive actions** (erase blacklist, write save, install exFAT) show a
  confirmation sheet with the exact backup destination before running.

## 8. Deliverables / done criteria

1. [x] Source tree under `C:\Users\Simo\eclipse-workspace\OunceKnife` with Makefile,
   `build.sh` (ounce-devkit docker or local devkitPro), and GitHub Actions
   workflow.
2. [x] Three feature backends implemented to the headers `include/ok_exfat.h`,
   `include/ok_save.h`, `include/ok_blacklist.h` (three subagents, one each) and
   documented in `docs/dev/`.
3. [x] Unified UI (`source/ui.cpp`), embedded help docs, preflight
   checks, confirmations, progress/log screens.
4. [x] 28 host-rendered UX preview PNGs under `tools/preview/` generated with the
   real `gfx` renderer + real `ui.cpp` against stub libnx/mock backends
   (`tools/host/`).
5. [x] Documentation set listed in section 6 (README, FEATURES, REQUIREMENTS,
   CREDITS, LICENSES, DISCLAIMER, LICENSE, `docs/dev/*`, `payloads/*-Tutorial.md`).
6. [x] No modification of the reference projects.
7. [x] Built with the `ounce-devkit` Switch 2 toolchain inside Docker —
   produces `OunceKnife.nro` (~3.4 MB). Hardware testing on a real Switch 2 is
   still to be done.
