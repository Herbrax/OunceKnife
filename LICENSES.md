# Licences

This file summarises the licensing of OunceKnife and the third-party
components it uses or adapts. It is a summary, not legal advice. Always check
each upstream repository for the authoritative licence text.

## This project

- **OunceKnife** is created by **Herbrax** and distributed under the
  **GNU General Public License v3.0** (see [`LICENSE`](LICENSE)).

## Components and adapted code

| Component | Used for | Licence |
|---|---|---|
| **libnx** (switchbrew) | Switch homebrew runtime/services | ISC |
| **libounce** / ounce-devkit (ouncebrew) | Switch 2 build rules and libraries | see upstream (ouncebrew) |
| **stb_truetype** (Sean Barrett) | font rasterisation inside `gfx.cpp` | MIT / public domain (see stb) |
| **Noto Sans** (Google) | UI font | SIL Open Font License 1.1 (`assets/fonts/OFL-NotoSans.txt`) |
| **IBM Plex Mono** (IBM) | UI mono font | SIL Open Font License 1.1 (`assets/fonts/OFL-IBMPlexMono.txt`) |

## Ported feature sources

| Feature | Upstream project | Author | Notes |
|---|---|---|---|
| Install exFAT Driver | **nx2-exfat-installer** | JmpCallPoo | Local copy at `D:\nx2-exfat-installer` carried no licence file. Code is adapted with credit; all rights remain with the original author. If a licence is published upstream, its terms apply. |
| Install Exploit Savefile | **switch2-gamevault** (https://github.com/flex36ty/switch2-gamevault) | flex36ty | Ported from the save backup/restore path. See upstream `THIRD-PARTY.txt` / `CREDITS.md` for bundled component notices (kaiHEN GPL-2.0, libsmb2 LGPL, mtp-server-nx Apache-2.0, stb, OFL font). Not all upstream components are used here. |
| Blacklist Tool | **blacklist-tool** (https://github.com/s8n/blacklist-tool) | s8n/aveao | Ported from the Switch 2 build. The upstream repository carried no licence file at the time of porting; code is adapted with credit, rights remain with the original author. |

## kaiHEN / ns2jb note

kaiHEN, ns2jb and code derived from them are distributed under their own
licences (GPL-2.0 per the Game Vault notices). OunceKnife runs inside the
kaiHEN homebrew environment but does not bundle kaiHEN binaries. If you
redistribute a combined work, review the compatibility of upstream licences
with GPL-3.0.

## Bundled title-name data

`assets/titles.tsv` / `source/titles_data.c` contain normalized game titles
and application IDs compiled from the community **Switchbrew** wiki title
lists and **blawar/titledb** `US.en.json`, plus a few OunceKnife entries.
Game names are trademarks of their respective owners; see `DISCLAIMER.md`.
`tools/gen_titles.py` documents the exact extraction (`--update`).

## Not bundled

- No Nintendo keys (`prod.keys`), firmware files, game saves or console
  title dumps are included in this repository.
- No kaiHEN / HEN runtime binaries are included.

---

*Trademarks belong to their owners; this project is unofficial and
unaffiliated.* See [DISCLAIMER.md](DISCLAIMER.md).
