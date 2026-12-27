# Feature 1 — exFAT driver install (developer notes)

Implementation of `include/ok_exfat.h`, ported from
[`nx2-exfat-installer`](https://github.com/JmpCallPoo) by **JmpCallPoo**
(`D:\nx2-exfat-installer` reference, unmodified), specifically its offline
`InstallFromSd` path. The driver never touches the network: a local TCP 55556
NIM contents server feeds a signed `NsSystemDeliveryInfo` and the firmware NCAs
to the console's own `ns:su` SystemUpdate receiver, which applies the exFAT
BootImagePackage. Reboot is required afterwards.

## Source mapping

| Upstream (`D:\nx2-exfat-installer\source`) | OunceKnife (`source/`) | Notes |
|---|---|---|
| `catalog.c/.h` | `ok_exfat_catalog.c/.h` | Firmware `.cnmt`/`.nca` hashing and catalog. ANSI/printf replaced with the log ring; cancellation checks added; verification progress hooks added. |
| `key_extractor.c/.h` | `ok_exfat_keys.c` | Extracts/verifies the 32-byte DeliveryInfo HMAC key from `prod.keys` + Switch 1 `ns` NCA in RAM. Same NCA/PFS0/NSO/LZ4/instruction-scan logic. Also holds `delivery_info.bin` / `hmac_key.*` readers and quiet preflight probes. |
| `nim_server.c/.h` | `ok_exfat_nim.c` | TCP 55556 delivery protocol (LDRq/LDRs, cmd 0/1/2/4). Global state replaces the struct; counters/gates are atomics. No log file; server log goes to the UI ring. |
| `log.c/.h`, console UI in `main.c` | `ok_exfat.c` | Public API, SD scan/preflight cache, environment probe, worker thread, status + log ring, apply flow, 127.0.0.1 → Wi-Fi IP fallback. No `consoleInit`, `PadState`, `appletMainLoop`, or `printf`. |
| `main.c` DeliveryInfo helpers + `InstallFromSd` + `ExecuteReceiveAndApply` | `ok_exfat.c` (`OkExfatLoadOrBuildDeliveryInfo`, `OkExfatExecuteReceiveAndApply`, `OkExfatWorker`) | `AskConfirm` prompts are removed; the UI confirmation sheet is the confirm step. |

All non-static symbols are prefixed `ok_exfat_` / `OkExfat`; file-scope
variables use `g_ok_exfat_`; helpers are `static`.

## SD layout / preflight

Root: `sdmc:/switch/OunceKnife/exfat/` (`OK_EXFAT_DIR`).

`main.c` creates `SW2FW/`, `SW1FW/` and `SW1 ProdKeys/` under this root on
startup if they are missing (before any backend scan).

- Firmware folders: `exfat/SW2FW/` is walked recursively (up to depth 8);
  every directory containing a `.cnmt` file becomes a selectable firmware
  folder (its relative path under `SW2FW/` is the display name, or `SW2FW` if
  the files are directly in the root). Legacy `exfat/firmwares/<NAME>/`
  directories are still scanned as before. An explicit `exfat/fw_dir` is also
  accepted: either a directory containing `.cnmt`, or a text file holding one
  path (`sdmc:/...`, `/...` or relative to `exfat/`).
- `SW1FW/`: unpacked Switch 1 firmware, searched recursively (up to depth 8)
  for a non-`.cnmt.nca` `.nca`; legacy `nx1_fw/`, `NX1_FW/`,
  `nx1_firmware/` are still accepted. The `ns` program NCA is found
  recursively in the same roots (up to depth 8).
- `prod.keys` at `exfat/SW1 ProdKeys/prod.keys` (legacy fallback
  `exfat/prod.keys`, then upstream fallback `sdmc:/switch/prod.keys`).
- Optional shortcuts (in `exfat/` or the selected firmware folder):
  `delivery_info.bin` (exactly 256 bytes), `hmac_key.bin` / `hmac_key.txt`
  (32 raw bytes or 64 hex chars + whitespace). A shortcut satisfies both the
  key and `SW1FW` preflight rows.

`OkExfatPreflight`:

| Field | Meaning |
|---|---|
| `nssu_ok` | `nssuInitialize()` succeeded during the last scan. |
| `already_exfat` | exFAT BIP (`0x040000000000081b`) found in the `ncm` BuiltInSystem BootImagePackage list, local `nsGetSystemDeliveryInfo()` advertises `has_exfat`, or this run already flashed it. Blocks ready. |
| `exfat_status_known` | At least one of the `nsGetSystemDeliveryInfo` / NCM BootImagePackage probes succeeded. Required for ready (fail-closed). |
| `fw_folder_ok` | At least one firmware folder is present/selected. |
| `firmware_ok` | Selected folder has a SystemUpdate (type 3) `.cnmt` and at least one `.nca`. |
| `firmware_has_exfat` | Selected folder has the exFAT BIP meta (`tid 0x040000000000081b` or BIP meta type with attr bit 0). |
| `firmware_is_23_0_1` | CNMT SystemUpdate version encodes 23.0.1 (bits 31-26 major, 25-20 minor, 19-16 micro; real 23.0.1 meta is `0x5c01753c`), or the folder name contains `23.0.1` / `23_0_1` / `23-0-1` / `2301`. |
| `keys_ok` | Usable `prod.keys` (`header_key` present) or shortcut. |
| `sw1_fw_ok` | `SW1FW` (or legacy `nx1_fw`) has a candidate NCA recursively, or a shortcut is present. |
| `fw_count`, `firmware_name` | List count and selected folder display name. |

`ok_exfat_ready()` requires `nssu_ok && exfat_status_known &&
!already_exfat && fw_folder_ok && firmware_ok && firmware_has_exfat &&
firmware_is_23_0_1 && keys_ok && sw1_fw_ok`. If exFAT is installed or its
absence cannot be verified, the installer is disabled.

Preflight is computed on `ok_exfat_init()`, `ok_exfat_refresh()` and
`ok_exfat_select_fw()`, then cached: `ok_exfat_preflight()` / `ok_exfat_ready()`
are cheap and safe to call every frame. `ok_exfat_select_fw(i)` re-probes the
newly selected folder immediately; invalid indices are ignored. Out-of-range
`ok_exfat_fw_name()` returns `""`; `ok_exfat_fw_selected()` is `-1` when no
folder is found. Returned name pointers point into the scanned list and stay
valid until the next refresh/selection.

`ok_exfat_refresh()` is a no-op while busy. When the phase is `DONE` or `ERROR`
it joins the finished worker, re-scans, resets phase to `OK_EXFAT_PHASE_IDLE`,
clears the log and sets status back to `Idle`, so the tool can be reused.

## Run flow (worker thread)

1. `ok_exfat_start()` requires `ok_exfat_ready()`, snapshots the selected
   firmware folder, clears log/counters, resets the stop flag, sets phase
   `VERIFYING`, and creates the worker thread. Returns `false` if busy or not
   ready.
2. Worker initializes `ns` and reads local `NsSystemDeliveryInfo` (if
   available), initializes `ns:su`, peeks the SystemUpdate CNMT and rejects a
   firmware older than local. Catalog mode is `exFAT-only` when the SD
   SystemUpdate version equals local, otherwise the upstream full-firmware
   update path is used. `CatalogLoad` hashes meta NCAs and every required
   content NCA (SHA-256), updating verify progress; stop cancels hashing.
3. Builds `NsSystemDeliveryInfo`: `delivery_info.bin` (must match firmware
   version/id and validate), then `hmac_key.*` (verified against local info),
   then extract from `prod.keys` + `SW1FW`. Signs with HMAC-SHA256.
4. `OkExfatPrepareExfatReceiveFlag()` refuses to continue if the cached
   probe or local `NsSystemDeliveryInfo` says exFAT is installed, or if the
   probe was unknown; otherwise calls
   `nssuNotifyExFatDriverDownloadedForDebug()`.
5. Worker-owned `socketInitializeDefault()` / `socketExit()`. Starts the NIM
   server on `0.0.0.0:55556` (SO_REUSEADDR). Phase `STREAMING`.
6. Queries Wi-Fi IP with `nifm`; calls `ExecuteReceiveAndApply(127.0.0.1)`.
   If it fails and the NIM server never saw a client connection (and not
   stopped) and a non-loopback Wi-Fi IP exists, retries automatically with the
   Wi-Fi IP (no confirmation). Otherwise logs a hotspot/interface hint.
7. On successful receive, phase `APPLYING`; calls
   `nssuControlApplyReceivedUpdate()`. If that fails and `HasDownloaded=1`,
   automatically tries `nssuControlApplyDownloadedUpdate()`. `async` is kept
   open until after apply (closing it early breaks apply with `0xc810`).
   Stop (`ok_exfat_stop()`) cancels during verify/receive only; once apply is
   in progress it is allowed to finish.
8. Cleans up (server stop, `socketExit`, `nssuExit`, `nsExit`, catalog free).
   On success it marks the cached state as already-installed/known and updates
   preflight, then sets `DONE` with status/log
   `exFAT driver installed. Reboot your Switch 2 to enable exFAT.` or `ERROR`
   with the failure message.

## Getter semantics / thread safety

- `ok_exfat_phase()` / `ok_exfat_busy()` are atomics; busy = `VERIFYING`,
  `STREAMING` or `APPLYING`.
- `ok_exfat_stop()` is a non-blocking request; poll `ok_exfat_busy()` until it
  drops. `ok_exfat_shutdown()` requests stop and joins the worker.
- `ok_exfat_verify_progress()` reports `(NCAs verified, total NCAs, bytes
  hashed, total bytes)`; bytes advance per 128 KiB chunk while hashing the
  selected content NCAs. Zeroed on start/refresh.
- Transfer getters are atomic snapshots of the NIM server state:
  `client_connected` (active session), `meta_served` (cmd1), `content_served`
  (cmd2 files completed), `bytes` (streamed bytes for cmd2 with flag 0),
  `total_bytes` (last `UpdateProgress` total reported by `ns:su`). Reset at
  start/refresh and kept after finish.
- `ok_exfat_status()` returns the short one-line status (snapshot copied under
  its mutex).
- `ok_exfat_log()` returns the tail of a 160-line × 200-char ring buffer,
  newest lines last, joined by `\n`, fitted into a 16 KiB snapshot buffer under
  the log mutex. The worker/NIM thread only append to the ring; the snapshot is
  written only by `ok_exfat_log()`, so call it from the UI thread.
- No ANSI escapes, no console output, no SD log file are produced by this
  module.

## Caveats / deviations from upstream CLI

- Upstream interactive prompts (`AskConfirm`) are intentionally gone; apply
  confirmation, apply-downloaded fallback and the 127.0.0.1 → Wi-Fi IP retry
  proceed automatically. The UI still shows its own confirmation sheet before
  `ok_exfat_start()` and a reboot prompt on `DONE`. Unlike upstream, an
  already-installed exFAT driver is a hard block instead of a warning.
- `ok_exfat_refresh()` / `ok_exfat_init()` perform SD scans and service probes
  on the caller's (UI) thread. Keep refresh on explicit rescan, not per frame;
  preflight getters are cached.
- Console services are initialized per probe and per worker run, not held for
  the whole app lifetime like upstream `main()`.
- Upstream quirk kept: if `delivery_info.bin` is present but fails validation or
  does not match the firmware, loading aborts instead of trying the other
  shortcut source. Likewise a readable `hmac_key.*` that fails local HMAC
  verification aborts.
- `already_exfat` (and `!exfat_status_known`) blocks install completely.
  Upstream allowed continuing after a warning; OunceKnife intentionally does
  not, to avoid reflashing an existing exFAT driver.
- `prod.keys` must contain `header_key`; key-area keys may be explicit
  `key_area_key_<type>_<xx>` entries or derived from `master_key_XX` +
  `*_generation_source`. Key material is wiped from RAM on the extraction path.
- The NIM session uses blocking `recv()` like upstream; stop cancellation
  relies on `ns:su` closing the connection after `asyncResultCancel()`. Stop
  during apply cannot roll back a flash already in progress.
- No keys or firmware are bundled; all parsing/verification happens on console
  in RAM.

## UI notes

- Screen phases map directly to `OkExfatPhase`: IDLE = preflight/selection,
  VERIFYING = verify progress bar (`ok_exfat_verify_progress`), STREAMING =
  nim counters (`meta_served`, `content_served`, `bytes` / `total_bytes`,
  `client_connected`), APPLYING = indeterminate/95–100% flash step, DONE =
  reboot message + prominent "Reboot" hint, ERROR = status text + Retry
  (`ok_exfat_refresh()` then `ok_exfat_start()`) / Back.
- Preflight checklist row order suggested: firmware folder, SystemUpdate +
  exFAT BIP + NCAs, 23.0.1 name/version, keys/prod.keys, Switch 1 `SW1FW` or
  shortcut, `ns:su` availability, and an **exFAT driver state** row that blocks
  the tool when `already_exfat` is true or `!exfat_status_known`.
- Controller hints: A start/confirm (after confirmation sheet), X rescan on
  preflight (`ok_exfat_refresh()`), B stop/cancel while busy (`ok_exfat_stop()`,
  then wait for `!ok_exfat_busy()`), Y guide.
- Log tail: render `ok_exfat_log()` in a mono scroll area; it is already
  bounded and ANSI-free. Poll status/log/getters at UI frame rate.
- Firmware selection list: use `ok_exfat_fw_count()` + `ok_exfat_fw_name(i)`,
  `ok_exfat_fw_selected()`, `ok_exfat_select_fw(i)`; selection updates
  preflight immediately.
