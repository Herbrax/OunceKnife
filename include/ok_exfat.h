#pragma once

/*
 * OunceKnife — Feature 1: install the Switch 2 exFAT driver (offline, from SD).
 *
 * Ported from nx2-exfat-installer by JmpCallPoo (Switch 2 homebrew, libnx /
 * libounce). Reads everything from:
 *
 *   sdmc:/switch/OunceKnife/exfat/
 *     SW2FW/<anything>/    Switch 2 23.0.1 firmware (.cnmt + .cnmt.nca + .nca);
 *                          discovered recursively under SW2FW/
 *     SW1FW/               unpacked Switch 1 firmware (recursive search for
 *                          the ns program NCA); legacy nx1_fw/ still accepted
 *     SW1 ProdKeys/prod.keys  Switch 1 prod.keys (header_key + key area keys);
 *                          legacy exfat/prod.keys and sdmc:/switch/prod.keys
 *                          are still accepted
 *     delivery_info.bin    optional shortcut (instead of SW1FW + prod.keys)
 *     hmac_key.bin/.txt    optional shortcut (32 raw bytes / 64 hex chars)
 *     firmwares/<NAME>/    legacy firmware folder layout (still accepted)
 *
 * The install runs fully offline: a loopback nim server on TCP 55556 feeds the
 * console's own ns:su SystemUpdate receiver, which flashes the exFAT BIP.
 * Reboot after a successful install.
 *
 * All slow work runs on a worker thread; the UI polls the getters below.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OK_EXFAT_DIR "sdmc:/switch/OunceKnife/exfat"

typedef enum {
    OK_EXFAT_PHASE_IDLE = 0, /* preflight, nothing running */
    OK_EXFAT_PHASE_VERIFYING, /* hashing firmware / extracting HMAC key */
    OK_EXFAT_PHASE_STREAMING, /* loopback nim + ns:su receive */
    OK_EXFAT_PHASE_APPLYING,  /* flashing / finalizing the exFAT BIP */
    OK_EXFAT_PHASE_DONE,      /* installed; reboot to enable exFAT */
    OK_EXFAT_PHASE_ERROR,
} OkExfatPhase;

/* Called once at app start; scans the SD folder and checks ns:su/ncm state. */
void ok_exfat_init(void);
void ok_exfat_shutdown(void);
/* Re-scan exfat/ (keys, SW1FW, SW2FW) + console state. Only while idle. */
void ok_exfat_refresh(void);

/* Firmware folders found recursively under exfat/SW2FW/ (plus legacy
 * exfat/firmwares/ and explicit exfat/fw_dir). */
int ok_exfat_fw_count(void);
const char *ok_exfat_fw_name(int index);
int ok_exfat_fw_selected(void);
void ok_exfat_select_fw(int index);

/* Preflight results for the selected folder + environment. */
typedef struct {
    bool nssu_ok;             /* ns:su service usable */
    bool already_exfat;       /* exFAT BIP already installed */
    bool exfat_status_known;  /* ns:delivery-info / NCM query succeeded */
    bool fw_folder_ok;        /* a firmware folder was found */
    bool firmware_ok;         /* selected folder has a SystemUpdate meta + NCAs */
    bool firmware_has_exfat;  /* selected folder carries the exFAT BIP meta */
    bool firmware_is_23_0_1;  /* folder/name/version looks like 23.0.1 */
    bool keys_ok;             /* prod.keys present (or delivery_info/hmac shortcut) */
    bool sw1_fw_ok;           /* SW1FW/ usable recursively (or shortcut present) */
    int fw_count;
    char firmware_name[96];
} OkExfatPreflight;

bool ok_exfat_preflight(OkExfatPreflight *out);
/* True when every required preflight row is green. */
bool ok_exfat_ready(void);

/* Start the offline install on a worker thread. Requires ok_exfat_ready(). */
bool ok_exfat_start(void);
/* Request stop (cancels verification / stops the loopback server). */
void ok_exfat_stop(void);

OkExfatPhase ok_exfat_phase(void);
bool ok_exfat_busy(void);

/* Live transfer counters (nim loopback). */
bool ok_exfat_client_connected(void);
unsigned int ok_exfat_meta_served(void);
unsigned int ok_exfat_content_served(void);
unsigned long long ok_exfat_bytes(void);
unsigned long long ok_exfat_total_bytes(void);
/* Verification progress (while OK_EXFAT_PHASE_VERIFYING). */
void ok_exfat_verify_progress(unsigned int *done, unsigned int *total,
                              unsigned long long *bytes, unsigned long long *total_bytes);

const char *ok_exfat_status(void);
const char *ok_exfat_log(void);

#ifdef __cplusplus
}
#endif
