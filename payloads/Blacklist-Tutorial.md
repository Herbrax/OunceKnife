# Blacklist Tool

View, back up and erase the Switch 2 **FunctionBlackList** (`blacklist.json`)
so games with mandatory updates are no longer blocked.

Based on **blacklist-tool** by **s8n/aveao**.

## What this does

`blacklist.json` is read by `sdb` from two places:

- **System data** `0400000000000828` (`FunctionBlackList`), shipped in system
  updates.
- **BCAT delivery cache** (`040000000000102E`, stored in BCAT save
  `8000000000010005`).

Whichever copy has the higher `version` wins. OunceKnife shows which copy is
active and lists the titles in it with the **game name** (looked up from a
bundled title-ID database), the hex `application_id`, `function_id` and
`type`. It labels each copy as **Nintendo/original** or **edited** so you can
tell a delivered blacklist from an edited one. An empty BCAT list is shown as
"This empty list was edited, not delivered by Nintendo." It can back up the
original copies and the whole BCAT save, then write an **empty list** into the
BCAT save (updating its metadata), matching the original blacklist-tool
"Write Empty" action.

## Where backups go

```text
sdmc:/switch/OunceKnife/Blacklist/
  backup/
    20261226-153000/
      bcat-save/                  full copy of the BCAT delivery cache save
      sysdata-blacklist.json      system data copy (if readable)
      bcat-blacklist.json         BCAT copy via bcat:s (if readable)
      bcat-save-blacklist.json    BCAT save copy (if it had one)
      report.txt                  diagnostic report
      bcat-created.txt            marker when blacklist.json did not exist before
  payload.json                    optional: written instead of the empty list
  titles.txt                      optional title ID -> game name overrides
  last-written-blacklist.json     provenance marker: copy of the last file OunceKnife wrote
```

## Game names for title IDs

OunceKnife bundles a title-ID -> game-name list (Switchbrew title lists plus
titledb) so the viewer shows the game name above each hex ID. Unknown/new IDs
still show their hex ID. To add or override a name, create `titles.txt` in
`sdmc:/switch/OunceKnife/Blacklist/`:

```text
# Title ID = Game name
0x0100D71004694000 = Minecraft (Bedrock Edition)
010042D022AEA000 = Seedsow Lullaby
```

## Steps

1. Launch OunceKnife on the Switch 2 (homebrew environment running).
2. Open **Blacklist Tool**. The left panel lists the titles in the active
   blacklist copy (scroll with **Up/Down**); the right panel shows the active
   copy, source versions and backup count.
3. Press **A** to **Back up & erase blacklist.json**. Read the warning
   carefully: writing the BCAT copy may lead to a console ban, and changes
   persist across reboots. Confirm with **A** or cancel with **B**.
4. OunceKnife creates a new timestamped backup folder first (if the backup
   cannot be written, nothing is erased), then writes the empty blacklist.
5. **Reboot the Switch 2** when it finishes.

**X** creates a backup only (no changes); it is disabled when the current
BCAT copy is already edited. **Y** restores the most recent original backup
(puts the original BCAT save tree back and clears the edited marker). On the
result screen **A** returns to the viewer. **B** returns home.

## Edited copies are not backed up again

OunceKnife saves the exact file it wrote in
`Blacklist/last-written-blacklist.json`. If the current BCAT copy matches that
marker, it is shown as **edited** (not a Nintendo-delivered copy) and Back up
only is skipped. Erasing again simply writes a higher version while keeping
the original backup - so the newest backup never becomes a copy that was
already edited. An empty list is always shown as edited / not delivered by
Nintendo, since another tool may have written it.

## Custom blacklist

Drop a `payload.json` into `sdmc:/switch/OunceKnife/Blacklist/` (see the format in
the blacklist-tool repository) and OunceKnife writes that file instead of the
empty list. The right panel notes when a payload is present.

## Warning

Writing the BCAT blacklist copy may lead to a console ban if Nintendo chooses
to act on it. You assume the risk. Changes made here survive reboots and
possibly factory resets. Use the backup/restore actions if you need to undo.

## Credit

Blacklist research, BCAT save access and JSON handling: **s8n/aveao**
(blacklist-tool), with thanks to **Syboxez** and **fryskii** for upstream
testing. See CREDITS.md.
