<p align="center"><img src="OunceKnife.jpg" alt="OunceKnife" width="160"></p>

<h1 align="center">OunceKnife</h1>

<p align="center"><b>A Switch 2 jailbreak toolbox: installs the exFAT driver, restores prepared save packages and removes game blacklist restrictions.</b></p>

OunceKnife is a Nintendo Switch 2 homebrew (kaiHEN / ounce homebrew
environment) that bundles three tools in one `.nro`:

| Tool | What it does |
|---|---|
| **Install exFAT Driver** | Offline exFAT activation from SD using the console's own SystemUpdate receiver (loopback nim). Needs Switch 2 firmware 23.0.1, unpacked Switch 1 firmware and `prod.keys`. |
| **Install Exploit Savefile** | Restores save packages with exploits into an existing installed save. Scans `Save/` up to 3 folders deep for any package with `savedata.txt`, plus title-ID fallback locations `Save/<TitleID>/` and `Save/<GameName>/<TitleID>/` (including `<TitleID>-othertext`). Title ID/game name are inferred from the bundled title database when `savedata.txt` does not set them. Select the target console user by profile nickname. Only works when the game already has a savefile and is closed. Backs up the current save first, verifies SHA-256 on readback. |
| **Blacklist Tool** | Shows which titles are currently in the active `blacklist.json` (system data and BCAT delivery cache copies), resolves game names from the bundled title-ID database, labels edited copies, then backs up the FunctionBlackList copies and the whole BCAT delivery cache save to `Blacklist/backup/<timestamp>/` and can write an empty `blacklist.json` (or `Blacklist/payload.json`) into the BCAT save. Also supports backup-only and restoring the latest backup. |

OunceKnife is created by **Herbrax**. It has a built-in UI (1920x1080 software
renderer, palette, cards, stepper screens, pre-flight modals, markdown guide
reader, `-` menu). See [CREDITS.md](CREDITS.md) and
[LICENSES.md](LICENSES.md).

> Unofficial and unaffiliated. Use at your own risk - see
> [DISCLAIMER.md](DISCLAIMER.md).
> **Status:** builds cleanly with `ounce-devkit` (`OunceKnife.nro`, ~3.3 MB) and
> the host UI harness rendered all screens (`tools/preview/`). Hardware testing
> on a retail Switch 2 is still recommended - see
> [REQUIREMENTS.md](REQUIREMENTS.md) for the design brief and `docs/dev/` for
> integration notes.

> **Firmware and keys are NOT provided:** this repository does not provide
> Nintendo Switch 1 firmware, Switch 2 firmware or `prod.keys`. You must dump
> and supply your own files in `exfat/` on the SD card. Exploit save packages
> are included in this repository under `Save/` and can be copied to the SD
> card.

---

## Tools

### 1. Install exFAT Driver

Ported from **nx2-exfat-installer** by **JmpCallPoo**. Runs the standalone SD
install: it validates the firmware on SD, extracts the HMAC key in RAM from the
unpacked Switch 1 firmware + `prod.keys`, serves the update on a loopback `nim`
server (TCP 55556) and lets `ns:su` flash the exFAT BootImagePackage.

**Already installed?** OunceKnife probes `nsGetSystemDeliveryInfo().has_exfat`
and the NCM BuiltInSystem `BootImagePackage` list (`0x040000000000081b`).
If the exFAT driver is already present - or if neither probe can confirm it
is absent - the installer is **disabled**; reflashing is not allowed.

SD layout (`sdmc:/switch/OunceKnife/exfat/`):

```text
exfat/
  SW2FW/<anything>/      Switch 2 23.0.1 firmware (.cnmt + .cnmt.nca + .nca)
  SW1FW/                 unpacked Switch 1 firmware (ns program NCA)
  SW1 ProdKeys/prod.keys Switch 1 prod.keys
  delivery_info.bin      optional shortcut
  hmac_key.bin/.txt      optional shortcut
```

`SW2FW/` is scanned recursively for folders containing a `.cnmt` (any folder
name/layout works). `SW1FW/` is searched recursively for the Switch 1 `ns`
program NCA. Legacy `firmwares/<NAME>/` and `nx1_fw/` layouts are still
accepted. `prod.keys` is read from `exfat/SW1 ProdKeys/prod.keys`, with legacy
fallbacks `exfat/prod.keys` and `sdmc:/switch/prod.keys`.

Reboot the Switch 2 after a successful install.

### 2. Install Exploit Savefile

Ported from the save-restore path of **switch2-gamevault** by **flex36ty**.

SD layout (`sdmc:/switch/OunceKnife/Save/`):

```text
Save/
  <AnyFolder>/savedata.txt                    package (depth 1, any name)
  <Folder>/<AnyFolder>/savedata.txt           package (depth 2)
  <Folder>/<Folder>/<AnyFolder>/savedata.txt  package (depth 3)
  <TitleID>/                                  no savedata.txt fallback
  <GameName>/<TitleID>/                       no savedata.txt fallback
  <GameName>/<TitleID>/<AnyName>/             optional grouping (e.g. existing saves)
  <TitleID>-othertext/                        title ID extracted from folder name
```

Automatic recovery backups are written to the SD root:

```text
sdmc:/backups/<Title>-<YYYYMMDD-HHMMSS>/
  savefile.txt          backup by OunceKnife - <timestamp> - <game name>
  files/...             copy of the replaced save
  manifest.txt, save-info.bin, save-attribute.bin, seal.bin, COMPLETE.txt
```

Discovery rules:

- **Any save with `savedata.txt`:** every directory under `Save/` at depth 1,
  2 or 3 containing `savedata.txt` is a package, regardless of folder names.
  Legacy `save.txt` and `title_id.txt` markers are still accepted too.
- **Fallback without `savedata.txt`:** the package itself must be a title-ID
  folder at `Save/<TitleID>/` or `Save/<GameName>/<TitleID>/`, where
  `<TitleID>` can also look like `010042D022AEA000-othertext` (the 16-hex title
  ID token is extracted). Gamevault-style `files/` bundles and legacy
  `save-<id>/files/` are detected automatically as well.
- **Inferred metadata:** if `savedata.txt`/`save.txt` has no label, the game
  name is looked up in the bundled title database (`assets/titles.tsv` ->
  `source/titles_data.c`, with optional `Blacklist/titles.txt` overrides)
  using the effective title ID. Unknown IDs fall back to the folder suffix,
  game folder name or package name. Packages are grouped by effective title ID
  (the three built-ins plus any extra title IDs discovered).
- **Package sources:** a package can contain `files/` next to
  `manifest.txt`/`seal.bin`/`save-info.bin`/`save-attribute.bin`/`COMPLETE.txt`,
  legacy `save-<id>/files/`, or the save tree directly (including JKSV dumps;
  root `.nx_save_meta.bin` is ignored). The save tree mirrors the root of the
  installed save container.

`savedata.txt` supports `name = ...`, `description = ...` and `title_id = ...`
(aliases `title`/`label`, `note`/`notes`, `titleid`/`title-id`/`id`); a plain
first non-empty line also works as the name. Title ID precedence is:
`title_id.txt` in the package -> `title_id` in `savedata.txt` -> `title_id.txt`
in the source tree -> title-ID token in the folder path -> built-in game folder
alias. Built-in title IDs/examples: Minecraft (Bedrock Edition)
`0100D71004694000`, Seedsow Lullaby `010042D022AEA000`, Civilization VII
`0100C3601518C000`.

The Home save card status and the top-right Save status pill are both
aggregated across **all** discovered title groups: **Ready** when any group is
ready, **No save yet** only when no group has an installed save, and **Setup
needed** when saves exist but none is ready.

The Save tool opens on a full-width three-column selector: **GAME** (title-ID
groups), **SAVE PACKAGE**, and **TARGET USER SAVE** (installed saves per
console user). There is no separate requirements panel: **Left/Right** moves
between the three columns, **Up/Down** changes the selected row in the focused
column, and the bottom summary bar shows the selected package path/file
count/size plus three green/red status cells (**Title ID**, **Target User**,
**Game Closed**) and the blocking reason when not ready. Install stays disabled
until those cells are green.

Installed saves are enumerated for every console user; each target row shows
the profile nickname and save size (from `account:u` / `accountListAllUsers`,
with `User <uid>` / `Device save` fallbacks). Select the target user row to
choose whose save container is replaced. The UI shows up to 32 title-ID groups
and 16 packages per group, with six visible rows per column and auto-scroll.

On the save screen, press **A** to install the selected package. **Left/Right**
switches column, **Up/Down** changes the focused selection, **X** re-scans,
**B** returns home.

### 3. Blacklist Tool

Ported from **blacklist-tool** by **s8n/aveao** (Switch 2 build). The tool first
shows the titles currently listed in the blacklist copy `sdb` would use (BCAT
only when its version is higher than system data), then offers backup/erase,
backup-only and restore.

```text
sdmc:/switch/OunceKnife/Blacklist/
  backup/<YYYYMMDD-HHMMSS>/
    bcat-save/                 full copy of the BCAT delivery cache save
    sysdata-blacklist.json
    bcat-blacklist.json
    bcat-save-blacklist.json
    report.txt
    bcat-created.txt           when blacklist.json did not exist before
  payload.json                 optional custom blacklist (written instead of empty)
  titles.txt                   optional title ID -> game name overrides
  last-written-blacklist.json  provenance marker: copy of the last file OunceKnife wrote
```

The viewer resolves each record's `application_id` (or `program_id`) to a
**game name** using a bundled ~30k-entry title-ID database (Switchbrew title
lists + titledb, generated into `source/titles_data.c` from
`assets/titles.tsv`); unknown IDs show the hex ID. Add or override names with
`Blacklist/titles.txt` (`0x0100... = Game Name`). Function/type raw fields are
also decoded.

The Viewer labels copies as **Nintendo/original** or **edited** (gold). An
empty BCAT list is shown as **"This empty list was edited, not delivered by
Nintendo."** OunceKnife stores the last file it wrote in
`Blacklist/last-written-blacklist.json` so it can recognize edited copies it
wrote. Such an edited BCAT copy is never backed up again (no fake "latest"
backup); **Back up only** is disabled for it, erasing again only writes a
higher version and keeps the existing original backup, and **Restore latest
backup** clears the marker.

**Warning:** writing the BCAT blacklist copy may risk a console ban. Changes
persist across reboots. Reboot after erasing.

---

## Requirements

- Nintendo Switch 2 running homebrew (kaiHEN / ounce environment) on system
  version **23.0.1**. OunceKnife checks the running system version at startup
  via `set:sys` (`setsysGetFirmwareVersion`, fallback `hosversionGet`) and
  refuses to run on any other version (shows a blocking screen and exits
  without touching the SD card).
- microSD card with `sdmc:/switch/OunceKnife/` data folders.
- For exFAT: Switch 2 23.0.1 firmware update files, unpacked Switch 1
  firmware, Switch 1 `prod.keys` (not included in this repository).
- For saves: an existing savefile for the game on the console (per user; select
  the target user in the tool); the game closed.
- Exploit save packages are included in this repository under `Save/`.
- No Switch 1 firmware, Switch 2 firmware or `prod.keys` are provided in this
  repository.

## Install

1. Copy `OunceKnife.nro` to `/switch/` on the Switch 2 SD card.
2. Launch OunceKnife from the homebrew menu (kaiHEN running).
3. On first launch OunceKnife creates `sdmc:/switch/OunceKnife/`, the
   `exfat/SW2FW/`, `exfat/SW1FW/` and `exfat/SW1 ProdKeys/` folders, `Save/`,
   `Blacklist/` and the SD-root `backups/` folder, and writes its help guides
   and `About.md` into `sdmc:/switch/OunceKnife/Help/`.

## Controls

- **D-pad** move / choose (in the save tool Left/Right switches column),
  **A** confirm/start, **B** back to home, **L/R** switch tool, **X/Y**
  context actions (rescan, backup, restore), **-** Menu (Rescan SD card, Help,
  About), **hold +** exit.
- Touch: tap rows and buttons.

Inside every tool, **Menu -> Help** and the first-run pop-up (`Y Open guide`)
open the embedded step-by-step guides. **About OunceKnife** opens `About.md` in
the same markdown reader.

---

## Building

Needs the **ounce-devkit** Switch 2 toolchain (libnx + libounce +
`switch2_rules`), i.e. https://github.com/ouncebrew/ounce-devkit.

```sh
./build.sh docker     # build inside the ounce-devkit Docker image
# or, with DEVKITPRO pointing at an installed Switch 2 devkit:
./build.sh
```

The Makefile regenerates `source/fonts_data.c`, `source/preload_data.c`,
`source/titles_data.c` and `source/logos_data.c` from `assets/fonts/`,
`payloads/*.md`, `assets/titles.tsv` and `assets/logos/` (requires Python 3
and Pillow for the logo/icon generators `tools/gen_logos.py` and
`tools/gen_icon.py`). The NRO app icon is `OunceKnife.jpg` (256x256 JPEG).

Host UX previews (no devkit needed, WSL/Linux g++ + Python/Pillow) are under
`tools/preview/`; the generator is `tools/host/` (stub libnx + mock backends
that run the real `source/ui.cpp`).

---

## Repository layout

```text
assets/                 fonts, title-ID list, logos
docs/dev/               developer notes (exfat.md, save.md, blacklist.md)
include/                public headers
payloads/               embedded guides + About.md
Save/                   bundled exploit save packages
source/                 app, UI and backend sources
tools/                  generators + host preview harness + preview PNGs
UX-Mockups/             mockup index page
```

## Documentation

- [FEATURES.md](FEATURES.md) - screen-by-screen UX reference
- [REQUIREMENTS.md](REQUIREMENTS.md) - design brief and acceptance list
- [CREDITS.md](CREDITS.md) - authors of the ported projects and upstream thanks
- [LICENSES.md](LICENSES.md) - licensing summary
- [DISCLAIMER.md](DISCLAIMER.md) - unofficial, risks and warranty notice
- `docs/dev/` - per-feature integration notes (exfat.md, save.md, blacklist.md)
- `payloads/*-Tutorial.md` and `payloads/About.md` - guides embedded in the app
- `Save/README.txt` - save package layout and metadata reference

## Credits

**OunceKnife** - Herbrax  
**nx2-exfat-installer** - JmpCallPoo  
**switch2-gamevault** - flex36ty  
**blacklist-tool** - s8n/aveao (testing thanks: Syboxez, fryskii)  
Plus the upstream projects acknowledged in [CREDITS.md](CREDITS.md).

## License

GNU General Public License v3.0 - see [LICENSE](LICENSE).
