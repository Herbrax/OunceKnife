# Install the exFAT Driver

Enable the **exFAT** filesystem driver on a Switch 2 completely offline, using
the console's own SystemUpdate receiver fed by a loopback `nim` server.

Based on **nx2-exfat-installer** by **JmpCallPoo**.

## What you need

- A Switch 2 already running homebrew (kaiHEN / ounce environment).
- **Switch 2 firmware 23.0.1**: the `.cnmt`, `.cnmt.nca` and `.nca` files of
  the update, including the exFAT BootImagePackage.
- **Switch 1 firmware unpacked** (the `ns` program NCA is read in RAM to
  extract the HMAC key).
- **`prod.keys`** from the **Switch 1**.

The repository does not provide Switch 1 firmware, Switch 2 firmware
or `prod.keys`; supply your own files under `exfat/`. No keys or firmware are
bundled with OunceKnife.

## SD card layout

```text
sdmc:/switch/OunceKnife/exfat/
  SW2FW/
    <anything>/        Switch 2 23.0.1 firmware (.cnmt + .cnmt.nca + .nca)
  SW1FW/               unpacked Switch 1 firmware (recursive search)
  SW1 ProdKeys/
    prod.keys          Switch 1 prod.keys (legacy exfat/prod.keys still works)
```

Folder names inside `SW2FW/` can be anything; OunceKnife scans `SW2FW/`
recursively for a folder containing a `.cnmt` (with its `.cnmt.nca`/`.nca`
files) and lists each match. `SW1FW/` is also searched recursively for the
Switch 1 `ns` program NCA. Legacy `firmwares/<NAME>/` and `nx1_fw/` folders
are still accepted as fallbacks.

OunceKnife creates `SW2FW/`, `SW1FW/` and `SW1 ProdKeys/` on first launch if
they are missing.

Optional shortcuts are accepted too, like in the original tool:
`exfat/delivery_info.bin`, `exfat/hmac_key.bin` or `exfat/hmac_key.txt`.

## Steps

1. Copy the files above to the Switch 2 microSD card and launch OunceKnife.
2. Open **Install exFAT Driver**. The requirements screen checks the firmware
   folder, the unpacked Switch 1 firmware, `prod.keys` and the SystemUpdate
   service (`ns:su`). Red rows show what is missing and where it goes.
3. Pick the firmware folder with **Up** / **Down**.
4. Press **A** to start. OunceKnife hashes the firmware, extracts the HMAC key
   in RAM, serves the firmware on a local loopback connection and lets the
   console's own updater flash the exFAT driver.
5. Do not turn off the console while the progress runs. When it finishes,
   **reboot the Switch 2** to enable exFAT.

**X** re-scans the SD folder and the console state, **B** goes back home.

## Already installed / detection

OunceKnife checks whether the exFAT driver is already present using
`nsGetSystemDeliveryInfo().has_exfat` and the NCM BuiltInSystem
`BootImagePackage` list (exFAT BIP `0x040000000000081b`). If it is already
installed - or if neither check can confirm it is absent - the installer is
**disabled** and cannot be started. Reflashing an existing exFAT driver is not
offered. After a successful install the tool is locked for the rest of the
session and shows a **Back to home** button; reboot to enable exFAT.

## Troubleshooting

- **`ns:su unavailable`:** the SystemUpdate service is not available. Make sure
  homebrew is launched through kaiHEN / the supported environment.
- **Firmware rejected / missing exFAT BIP:** the folder is incomplete or does
  not contain an exFAT-capable SystemUpdate. Copy the full 23.0.1 update under
  `exfat/SW2FW/<anything>/`; subfolders are found recursively.
- **`prod.keys` missing:** put it at `exfat/SW1 ProdKeys/prod.keys`; legacy
  `exfat/prod.keys` and `sdmc:/switch/prod.keys` are also checked.
  It must be the Switch 1 `prod.keys` (Lockpick_RCM; use Lockpick_RCM_PRO on
  Switch 1 HOS 20+).
- **`SW1FW` missing:** provide the unpacked Switch 1 firmware under
  `exfat/SW1FW/` (any subfolder layout), or one of the optional
  `delivery_info.bin` / `hmac_key.bin` shortcuts. Legacy `nx1_fw/` still works.
- **Loopback receive fails:** connect the Switch 2 to any Wi-Fi (no internet is
  needed) and try again; OunceKnife falls back to the console's own IP
  automatically when 127.0.0.1 is not accepted.
- **Installer disabled / "exFAT driver is already installed":** the console
  already has the exFAT driver; nothing needs to be flashed.
- **Installer disabled / "Could not verify exFAT state":** the console state
  query failed; reboot into homebrew and rescan. The installer fails closed.

## Credit

Original Switch 2 exFAT installer and protocol work: **JmpCallPoo**
(nx2-exfat-installer). See CREDITS.md.
