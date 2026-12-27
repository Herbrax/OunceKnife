# About OunceKnife v1.0.0

**OunceKnife** is a Switch 2 jailbreak toolbox created by **Herbrax**.

It bundles three tools in one homebrew app: install the exFAT driver, restore
save packages with exploits, and manage the game blacklist.

## Included tools

- **Install exFAT Driver** - offline exFAT activation from SD using the
  console's own SystemUpdate receiver (`ns:su` over a local loopback `nim`
  connection).
- **Install Exploit Savefile** - restore a save package into an existing
  installed save for a chosen console user. The current save is backed up to
  `/backups/` first and every written file is verified with SHA-256.
- **Blacklist Tool** - inspect the active blacklist.json, back up original
  copies, erase the BCAT blacklist, or restore the latest backup.

## Requirements

- Nintendo Switch 2 running homebrew (kaiHEN / ounce environment).
- System version **23.0.1** only. OunceKnife refuses to run on any other
  version before touching the SD card.
- No Switch 1 firmware, Switch 2 firmware or `prod.keys` are provided.
  Exploit save packages are included in the repository under `Save/`.

## Credits

- **Herbrax** - OunceKnife author (UI, integration, GPLv3).
- **JmpCallPoo** - nx2-exfat-installer (exFAT driver installation).
- **flex36ty** - switch2-gamevault (save backup and restore design).
- **s8n/aveao** - blacklist-tool (blacklist viewer, backup and erase), with
  thanks to **Syboxez** and **fryskii**.

## License and disclaimer

Distributed under the **GNU GPL v3.0**. See `LICENSE` for the full text.

> OunceKnife is unofficial and unaffiliated with Nintendo. Trademarks belong
> to their owners. Use at your own risk - see `DISCLAIMER.md`.
