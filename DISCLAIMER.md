# Disclaimer

OunceKnife is an **unofficial, unaffiliated** homebrew project. It is not
endorsed by, sponsored by, or connected to Nintendo, iMel, Aniplex, Mojang,
Microsoft, 2K, Firaxis, Take-Two or any other rights holder.

- **Nintendo Switch 2**, **Nintendo Switch**, **Minecraft**, **Seedsow
  Lullaby** (*Tanetsumi no Uta*), **Civilization VII**, **exFAT** and related
  names, logos and marks belong to their respective owners.

## Your responsibility and risk

- **exFAT driver install:** flashing the BootImagePackage modifies system
  firmware state through the console's own SystemUpdate service. A failed or
  interrupted install can leave the console needing recovery. Do not power off
  the console during the install; reboot only after OunceKnife reports
  success.
- **Writing a game save:** replaces the contents of an existing save container.
  OunceKnife makes a recovery backup first under `Save/backup/`, but you are
  responsible for keeping that backup until you have confirmed the game loads
  the save correctly. Only use save files you have the right to use.
- **Blacklist erase / restore:** writing the BCAT blacklist copy **may lead to a
  console ban** if Nintendo chooses to act on it. Changes persist across
  reboots and possibly factory resets. Backups are stored under
  `Blacklist/backup/`; restore them if you need to undo.
- **Homebrew environment:** OunceKnife targets a Switch 2 already running
  homebrew (kaiHEN / ounce environment). Running homebrew and modifying system
  state may violate terms of service and can damage your console or data.

No warranty is provided — see the GNU GPL v3.0 (`LICENSE`) for the full
warranty and liability terms. You use this software entirely at your own risk.

## No firmware or keys included

This repository and OunceKnife do not contain, download or distribute Nintendo
Switch 1 firmware, Nintendo Switch 2 firmware, `prod.keys`, Nintendo encryption
keys or console dumps. You must supply your own `prod.keys` and firmware files
under `exfat/` on the SD card.

Exploit save packages are included under `Save/` in the repository for
convenience; only use save files you have the right to use. OunceKnife still
requires an existing save on the console and backs up the current save to
`/backups/` before replacing it.

