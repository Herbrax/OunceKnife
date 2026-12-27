# Credits and thanks

**OunceKnife** is created by **Herbrax**.

OunceKnife exists because of other people's research, tools and testing. Huge thanks to:

## Install exFAT Driver — nx2-exfat-installer

- **JmpCallPoo** — **nx2-exfat-installer**: the Switch 2 homebrew that
  installs the exFAT BootImagePackage offline through the console's own
  SystemUpdate receiver with a loopback nim server, plus the firmware
  verification, SD key extraction, exFAT receive flag and flashing flow ported
  into Feature 1. Also the Switch 2 23.0.1 LDN firmware-update research and
  guide.

## Install Exploit Savefile — switch2-gamevault

- **flex36ty** — [flex36ty/switch2-gamevault](https://github.com/flex36ty/switch2-gamevault):
  the Switch 2 save backup/restore path (`console/source/saves.cpp`), save
  container enumeration, rollback backup, clear/write/readback SHA-256
  verification and save-attribute handling that Feature 2 is ported from.
- Upstream projects acknowledged by Game Vault:
  - **kaiHEN** — [ouncebrew/kaihen](https://github.com/ouncebrew/kaihen),
    **kurumuz**, the **ouncebrew** team and kaiHEN contributors, for the
    Switch 2 homebrew environment, loader and libraries.
  - **CivSwitch** — [Gezine/CivSwitch](https://github.com/Gezine/CivSwitch)
    by **Gezine** and contributors.
  - **OunceCake** — [misshexa66/OunceCake](https://github.com/misshexa66/OunceCake)
    by **misshexa66** and contributors.
  - **OunceCake-Civ7** — [BlafKing/OunceCake-Civ7](https://github.com/BlafKing/OunceCake-Civ7)
    by **BlafKing** and contributors.
  - **civ7-fs** — [HerXayah/civ7-fs](https://github.com/HerXayah/civ7-fs) by
    **HerXayah**, the civ7-fs-kaihen developers,
    **civswitch-kit** (gitee.com/mza1010/civswitch-kit), **slapah/Hokage**, and
    **pepsipu/ns2jb**.
  - The **libounce/libnx**, **devkitPro**, **mtp-server-nx**, **libsmb2**,
    **stb** and **Atkinson Hyperlegible** developers and contributors.

## Blacklist Tool — blacklist-tool

- **s8n/aveao** — [s8n/blacklist-tool](https://github.com/s8n/blacklist-tool): the
  Switch 2 FunctionBlackList research, system data / BCAT / BCAT-save access,
  `bcatsave` meta editing, JSON handling and the backup/erase/restore actions
  that Feature 3 is ported from.
- **Syboxez** and **fryskii** — testing blacklist-tool.

## Title ID / game name data

- **Nintendo Switch Brew (switchbrew.org)** — the `Shared Database services`
  (`FunctionBlackList` format, `ApplicationFunctionAuthorizationId`, record
  types) research and the Switch 1/2 title list pages used for title IDs.
- **blawar/titledb** — `US.en.json` used to fill title IDs not yet on the
  Switchbrew lists. Names are normalized to ASCII; `OunceKnife` does not
  bundle the raw titledb dump.

## Platform and libraries

- **switchbrew / devkitPro** — libnx, devkitA64, toolchain, conventions.
- **ouncebrew** — libounce and the Switch 2 `ounce-devkit` build rules.
- **stb_truetype** (Sean Barrett) — font rasterisation inside the `gfx` renderer.
- **Noto Sans** and **IBM Plex Mono** — UI fonts (SIL Open Font License; see
  `assets/fonts/OFL-*.txt`).

---

If you believe a project or person is missing here, open an issue and it will
be added. Each linked project keeps its own licence — see
[LICENSES.md](LICENSES.md).
