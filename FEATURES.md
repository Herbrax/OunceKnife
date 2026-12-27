# OunceKnife — feature / UX overview

OunceKnife is a Switch 2 jailbreak toolbox by Herbrax:
1920–1080 logical layout rendered by the built-in `gfx` software renderer, same
palette, rounded cards, wordmark top bar, contextual status pill, bottom
controller hints, first-run pre-flight pop-ups, stepper tool screens with
requirements checklists and log tails, a `-` menu and an embedded guide reader.

**Controls:** D-pad move/choose · **A** confirm/start · **B** back/home ·
**L/R** switch tool · **X/Y** context actions · **-** menu · hold **+** exit ·
touch taps on rows/buttons.

---

## Startup system-version gate

Before creating folders or starting any backend, OunceKnife queries the
running system version (`set:sys` `setsysGetFirmwareVersion`, with libnx
`hosversionGet` fallback). Only system **23.0.1** is allowed. On any other
version (or if detection fails) it shows a full-screen blocking
panel with **Detected** and **Required: 23.0.1**, states that nothing was
changed, and exits on A / B / + without touching the SD card.

---

## Home — “Choose a tool”

Three large cards in a row:

| Card | Status dot | Opens |
|---|---|---|
| **Install exFAT Driver** — “Offline exFAT activation for Switch 2” | Ready / Setup needed / exFAT installed / Installing | exFAT tool |
| **Install Exploit Savefile** - "Restore save packages with exploits" | Ready / No save yet / Setup needed / Installing (aggregated across all discovered title groups) | Save tool |
| **Blacklist Tool** - "View, back up and erase blacklist.json" | Ready / Unavailable / Erased - reboot / Working | Blacklist tool |

Top-left wordmark uses the gold OunceKnife logo tile + "OunceKnife" text; the
exFAT card uses the gold exFAT driver logo tile. No status chip on Home.
Bottom bar: Move · A Open · `-` Menu · Hold + to exit.

---

## First-run pre-flight pop-ups (one per tool)

First time a tool is opened, a centered modal explains the tool and its risks:

- title and description
- warning line (gold)
- **Y — Open the guide** button (also opens the same guide in the reader)
- **A / B — Close**

The guide reader is the built-in markdown viewer: H1/H2/H3 headings, bullets,
numbered lists, quotes, rules, code fences, word-wrapped, scroll with
Up/Down, page indicator, **B** back to the Help list.

---

## Install exFAT Driver

4-step header: **Firmware → Keys → Install → Done**

### Step 1 — Pre-flight (REQUIREMENTS)
Left panel rows with green ✓ / red ✗ and fix paths:

1. **prod.keys** — `exfat/SW1 ProdKeys/prod.keys` present (or a key shortcut; legacy `exfat/prod.keys` also accepted).
2. **Switch 1 firmware** — `exfat/SW1FW/` (searched recursively for the
   `ns` program NCA; legacy `nx1_fw/` also accepted) or `delivery_info.bin` /
   `hmac_key.bin` shortcut.
3. **Switch 2 exFAT firmware (23.0.1)** — selected folder found recursively
   under `exfat/SW2FW/` (folder name can be anything) with SystemUpdate meta
   + exFAT BIP + NCAs; shows the folder name/path and whether it looks like
   23.0.1. Legacy `exfat/firmwares/` still works.
4. **SystemUpdate service** — `ns:su` available.
5. **exFAT driver state** — green *Not installed - ready to install*; red
   *Already installed on this console* when `nsGetSystemDeliveryInfo().has_exfat`
   or NCM BIP `0x040000000000081b` reports it; red *Could not verify exFAT
   state* if both probes fail.

Right panel: selectable firmware folder list, a status box when the exFAT
state is already installed / unverifiable or when not ready, and the primary
action **Install exFAT driver** (A). The action is **disabled** when exFAT is
already installed or its absence cannot be confirmed. **X** re-scans,
**Up/Down** changes folder. Starting always shows a confirmation sheet.

### Step 2 — Verify
Progress bar of hashed NCAs / MB, status line, live log tail on the left;
“CHECKING / Hashing the firmware” panel on the right.

### Step 3 — Install (streaming / applying)
Left: firmware summary, LOCAL UPDATE state, bytes / total bytes, meta & NCA
counters, progress bar, status, log tail. Right: status strip
(“Serving exFAT firmware” / “Flashing the driver”), loopback port note,
“do not power off” instructions.

### Done / Error
Done: green block “exFAT driver installed — Reboot the Switch 2 to enable
exFAT.”, status + log; right offers **Back to home** (reinstall is blocked for
the rest of the session).
Error: red problem panel with status, log tail, **Try again** / **X** rescan.

---

## Install Exploit Savefile

4-step header: **Select -> Check -> Install -> Done**

### Step 1 - Selection workspace
There is no separate requirements panel. The screen is a full-width
three-column picker:

1. **GAME** - title-ID groups (Minecraft, Seedsow, Civilization VII first,
   then any discovered title IDs), each row showing the display name and
   folder/package count, with a selected/total counter and six visible rows
   (auto-scrolling). The focused column has an accent outline and white header.
2. **SAVE PACKAGE** - packages of the selected group, showing the label
   (`savedata.txt` / `save.txt` name, inferred title or folder name) and
   `Save/<relative path>/` below it, six visible rows.
3. **TARGET USER SAVE** - installed target containers for the selected title
   across console users; each row shows the profile nickname (or `User <uid>` /
   `Device save` fallback) and save size, six visible rows. Empty state explains
   "No existing save for this title" / "Launch the game once per user, then
   press X."

**Left/Right** wraps focus across the three columns; **Up/Down** changes the
selected row in the focused column; touch selects a row and its column.
**X** re-scans, **B** returns home.

Below the picker, a summary panel shows the selected package label, full
relative path, file count and size, plus three status cells with green/red
icons: **TITLE ID**, **TARGET USER** and **GAME CLOSED**. A status line shows
"Ready - the selected save will be backed up first." or the exact blocking
reason (no package, no installed save, game running, invalid title ID, etc.),
with a reminder that only the selected user's save is replaced. The primary
action **Install savefile** is enabled only when all cells are green and opens
the confirmation sheet naming the selected package, target user/save and path.

### Step 2 — Check / Step 3 — Install
Progress panel with spinner, step title (validating, backing up current save,
installing the exploit savefile, verifying), entry/byte progress bar, status,
recovery backup path, live log tail. Right panel mirrors the phase, selected
game/package and backup path.

### Done / Error
Done: “Exploit savefile installed” + readback SHA-256 result + recovery
backup path; right panel “Start the game and load it”, **Install again**.
Error: red “Exploit savefile install failed” panel with status and backup
note; **Try again**.

---

## Blacklist Tool

4-step header: **Inspect → Backup → Erase → Done**

### Step 1 — Viewer / pre-flight
Left panel: **BLACKLISTED TITLES (N)** — the entries in the active
blacklist copy (`sdb` semantics: BCAT only when its version is higher than
system data), each row showing the **game name** resolved from the bundled
title-ID database (or `titles.txt` overrides), the hex `application_id` /
`program_id` below it, and `function_id` / `type` chips (`Prohibited` in red,
update/system requirements in gold). Unknown IDs show the hex ID prominently.
Scroll with Up/Down; an
empty state reads "No titles are blacklisted" and, for an empty BCAT copy,
"This empty list was edited, not delivered by Nintendo." Above the list the
active copy is tagged **Nintendo/original** vs **edited** (gold), and edited
copies are tagged as never re-saved as restore backups.

Right panel: status headline ("Edited BCAT is active" in gold when
applicable), **Active copy**, **System data** (`vN - Nintendo`), **BCAT
(bcat:s)** and **BCAT save** each labelled `Nintendo/original` or `edited`
(active copy shows e.g. `BCAT (bcat:s) - v10 (edited)`), **Backups**
(`N original in Blacklist/backup/`), **Active list** count, optional
`payload.json` notice, an edited-copy provenance note, gold ban/reboot
warning, and three actions:
- **A - Back up & erase blacklist.json** (danger style; confirmation sheet
  with the ban warning and backup path; if the current BCAT copy is already
  edited the sheet says it is not backed up again and the original backup is
  kept)
- **X - Back up only** (no changes; disabled with a skipped notice while the
  current BCAT copy is edited)
- **Y - Restore latest backup** (confirmation; disabled when no backup)

If `Blacklist/payload.json` exists, the right panel notes it will be written
instead of the empty list.

### Step 2/3 — Working
Spinner panel, current step title, live status + backup path, log tail; right
strip shows “Backing up the BCAT save” / “Writing blacklist.json” /
“Restoring the backup”.

### Done / Error
Done: green block depending on the action — “Blacklist erased” (reboot note),
“Backup complete”, or “Backup restored” — with the backup path; right panel
repeats the result. Error: red “Blacklist action failed” panel.

---

## Status pill (top-right, per tool)

- **exFAT:** Setup needed / Ready / exFAT installed / Installing / Reboot
  needed / Failed
- **Save:** Setup needed / No save yet / Ready / Installing / Installed / Failed
  - **Ready** is shown when **any** discovered title has a valid package, title
    ID, installed target save and closed game.
  - **No save yet** is shown only when **no** discovered title has an installed
    save at all.
  - **Setup needed** means at least one installed save exists, but none of the
    titles is currently ready.
- **Blacklist:** Unavailable / Ready / Working / Done - reboot / Erased -
  reboot / Failed

---

## `-` Menu

- **Rescan SD card** — refresh all three tools' SD/service state.
- **Help** — list of the three guides (exFAT, Save, Blacklist) → guide reader.
- **About OunceKnife** - opens `About.md` in the same markdown reader (scroll
  with Up/Down, B returns to the menu).
- **About OunceKnife** — description, current system version (requires
  23.0.1), credits (Herbrax, JmpCallPoo, flex36ty, s8n/aveao), GPLv3 notice.

---

## SD card layout

```text
sdmc:/switch/OunceKnife.nro
sdmc:/switch/OunceKnife/
  Help/
    Exfat-Tutorial.md
    Save-Tutorial.md
    Blacklist-Tutorial.md
    About.md
  exfat/
    SW2FW/<anything>/        Switch 2 23.0.1 firmware (.cnmt/.cnmt.nca/.nca)
    SW1FW/                   unpacked Switch 1 firmware (recursive)
    SW1 ProdKeys/prod.keys   Switch 1 keys
  Save/
    <AnyFolder>[/<Folder>[/<Folder>]]/  package when savedata.txt is present
    <TitleID>/                          fallback raw/bundle package
    <GameName>/<TitleID>/               fallback raw/bundle package
    Minecraft/<TitleID>/<AnyName>/      example grouped package (also aliases)
    Seedsow/<TitleID>/<AnyName>/        e.g. Seedsow/010042D022AEA000-MySave/
    Civilization7/<TitleID>/<AnyName>/  e.g. Civilization7/0100C3601518C000/
  Blacklist/
    backup/                  original (Nintendo-delivered) copies only
    payload.json             optional
    titles.txt               optional title ID -> game name overrides
    last-written-blacklist.json  provenance marker (removed on restore)
```

Automatic recovery copies are stored at the SD root:

```text
sdmc:/backups/<Title>-YYYYMMDD-HHMMSS>/
  savefile.txt          backup by OunceKnife - <timestamp> - <game name>
  files/                copy of the replaced save
  manifest.txt, save-info.bin, save-attribute.bin, seal.bin, COMPLETE.txt
```

On first launch OunceKnife creates `exfat/SW2FW/`, `exfat/SW1FW/`,
`exfat/SW1 ProdKeys/`, `Save/`, `Blacklist/` and `/backups/` if they are
missing. Embedded tutorials are written into `Help/` on launch (updated when
the embedded copy changes).
