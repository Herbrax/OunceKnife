# Install Exploit Savefile

Install a prepared save package into an **existing** installed game save on
the Switch 2. Packages can be grouped by a **title ID** or placed in any folder
with `savedata.txt`; when metadata is missing, the title ID and game name are
inferred from the folder name and the bundled title database.

Save install/restore logic is based on **switch2-gamevault** by **flex36ty**.

## What you need

- A Switch 2 running homebrew (kaiHEN / ounce environment).
- The game must already have a **savefile on this console** (launch the game
  once on the profile you want to install to and let it create a save).
- The game must be **closed** while OunceKnife installs.
- Your save package placed under `sdmc:/switch/OunceKnife/Save/`.
  Exploit save packages are included in this repository under `Save/`; copy
  them to `sdmc:/switch/OunceKnife/Save/` on the SD card.

## What gets scanned

OunceKnife scans `Save/` up to **3 folder levels deep**:

```text
sdmc:/switch/OunceKnife/Save/
  <AnyFolder>/savedata.txt                    package (depth 1, any name)
  <Folder>/<AnyFolder>/savedata.txt           package (depth 2)
  <Folder>/<Folder>/<AnyFolder>/savedata.txt  package (depth 3)

  <TitleID>/                                  fallback without savedata.txt
  <GameName>/<TitleID>/                       fallback without savedata.txt
  <TitleID>-othertext/                        title ID extracted from the name
  <GameName>/<TitleID>/<AnyName>/             optional grouping (existing saves)

sdmc:/backups/
  <Title>-YYYYMMDD-HHMMSS/                    automatic backup before each install
    savefile.txt                              backup by OunceKnife - timestamp - game name
    files/...                                 copy of the replaced save
```

Rules:

- **With `savedata.txt`:** any folder at depth 1, 2 or 3 containing
  `savedata.txt` is a save package, whatever the folder is called. Legacy
  `save.txt` and `title_id.txt` markers also identify a package.
- **Without `savedata.txt`:** the package itself must be in a title-ID folder
  at `Save/<TitleID>/` or `Save/<GameName>/<TitleID>/`. The title-ID folder may
  be just `010042D022AEA000`, or include extra text such as
  `010042D022AEA000-Seedsow`; the 16-hex title ID token is extracted from the
  folder name.
- **Package contents:** the package folder can hold:
  - the save tree **directly** (raw save-container root; JKSV dumps work, with
    root `.nx_save_meta.bin` ignored),
  - a gamevault-style `files/` tree next to `manifest.txt` / `seal.bin` /
    `save-info.bin` / `save-attribute.bin` / `COMPLETE.txt` (metadata is
    ignored), or
  - legacy gamevault-style `save-<id>/files/`.
- **Grouping:** packages are grouped by their effective title ID. The three
  built-in groups (Minecraft, Seedsow, Civilization VII) are always listed
  first; any other title ID found under `Save/` is added as its own group.
- **Fallback metadata:** if there is no `savedata.txt` or `save.txt`, the game
  title is looked up from the 16-hex title ID in the bundled title database
  (`Blacklist/titles.txt` overrides still apply). Unknown IDs fall back to the
  folder suffix, game folder name or package folder name. The label shown in
  the package list becomes the inferred game title for a title-ID folder, or
  the package folder name for an arbitrary subfolder.

Example layouts:

```text
Save/
  Minecraft/0100D71004694000/RemoteJSLoader SaveFile/
    savedata.txt
    main
    minecraftpe/...                 direct raw save tree

  Seedsow/010042D022AEA000/MySave/
    savedata.txt
    files/...                       gamevault-style tree
    manifest.txt

  Civilization7/0100c3601518c000/MySave/
    savedata.txt
    files/...

  Seedsow/010042D022AEA000-OtherText/
    main                            no savedata.txt: title ID parsed and
    ...                             game name inferred from title database

  0100D71004694000/                 no savedata.txt fallback, package is the
    main                            title-ID folder itself
    minecraftpe/...
```

The contents of the save tree mirror the **root of the save container**:
subfolders become folders, files become files. `README*.md`,
`title_id.txt`, `save.txt`, `savedata.txt` and `.nx_save_meta.bin` at the
package root are ignored.

Built-in title ID examples: Minecraft (Bedrock Edition) `0100D71004694000`,
Seedsow Lullaby `010042D022AEA000`, Civilization VII `0100C3601518C000`.
Other 16-hex title IDs work the same way.

## `savedata.txt` format

Optional file in the package folder (next to the save files / `files/`). It
gives the savefile a name/label, optional description and optional title ID.

```text
# Optional comments start with # or ;
name = Seedsow Demo Exploit Save
description = Exploit savefile for Seedsow Lullaby Demo
title_id = 010042D022AEA000
```

- `name` (aliases: `title`, `label`) - label shown in the package list. If no
  `name` key is present, the first non-empty plain line is used as the label.
- `description` (aliases: `note`, `notes`) - optional note about the save.
- `title_id` (aliases: `titleid`, `title-id`, `id`) - optional hex title ID
  override; `title_id.txt` still takes precedence if present.
- Title ID precedence: `title_id.txt` in the package -> `title_id` in
  `savedata.txt` -> `title_id.txt` in the save source -> 16-hex title ID
  extracted from the folder path -> built-in game folder alias.
- Without `savedata.txt` (or legacy `save.txt`), the label and game name are
  inferred from the title ID database/folder names as described above.

## Steps

1. Copy your save package under `Save/` (for example
   `Save/<TitleID>/`, `Save/<GameName>/<TitleID>/`, or any folder up to 3 deep
   with `savedata.txt`), then open OunceKnife.
2. Open **Install Exploit Savefile**.
3. Use the three-column workspace:
   - **GAME** - pick the title-ID group.
   - **SAVE PACKAGE** - pick the save package.
   - **TARGET USER SAVE** - pick the console user's installed save (profile
     nickname shown, or a user ID / `Device save` fallback). Each user with a
     save for this title is a separate row.

   **Left/Right** switches column and **Up/Down** changes the selected row in
   the focused column. The bottom summary panel shows the selected package
   path, file count/size and three green/red status cells: **Title ID**,
   **Target User** and **Game Closed**. Red cells and the message line below
   them show exactly what to fix; there is no separate requirements screen.
4. Press **A** when the summary is green. A confirmation sheet names the
   selected savefile and target user/save, and reminds you the current save is
   replaced.
5. OunceKnife first copies the current save into
   `/backups/<Title>-<timestamp>/`, then clears the save, writes your files,
   reads everything back and verifies the SHA-256 of every file before
   committing.
6. When the done screen appears, start the game and load your save.

Each backup folder also contains `savefile.txt` with a single line:

```text
backup by OunceKnife - <timestamp> - <game name>
```

plus the save snapshot (`files/`), `manifest.txt`, `save-info.bin`,
`save-attribute.bin`, `seal.bin` and `COMPLETE.txt`.

On the save screen, **Left/Right** switches between the game, save-package and
target-user columns, **Up/Down** changes the focused selection, **A** installs,
**X** re-scans the SD card and installed saves, **B** returns home. Touch selects
rows and their column directly.

## Troubleshooting

- **"No save on this console":** launch the game once with the user/profile you
  want to use, let it create its save, close it, then press **X** to re-scan.
- **Wrong user selected:** select the other row under **TARGET USER SAVE
  (INSTALLED)** (Up/Down or touch). Only that user's save container is changed.
- **"Close the game first":** fully close the game (Home -> X -> Close) and
  re-scan.
- **"No save package found":** add a folder with `savedata.txt`, or place the
  package in `Save/<TitleID>/` or `Save/<GameName>/<TitleID>/`. A folder name
  such as `010042D022AEA000-OtherText` is accepted.
- **Install failed:** the automatic backup folder path is shown on screen and
  in the log; your original save was copied there before anything was changed.
- **Wrong game / title ID:** put the hex title ID in `title_id.txt` inside the
  package folder, or add `title_id = 0100...` in `savedata.txt`. Check the
  folder name's 16-hex token also matches the intended title.

## Credit

Save backup/restore design and Switch 2 save FS handling: **flex36ty**
(switch2-gamevault). See CREDITS.md.
