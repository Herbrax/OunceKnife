#pragma once

/*
 * OunceKnife — internal interfaces for the exFAT feature modules.
 * Not part of the public API (see include/ok_exfat.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#include "ok_exfat_catalog.h"

/* ok_exfat.c: ring-buffer log, stop flag, verification progress. */
void ok_exfat_log_printf(const char *fmt, ...);
bool ok_exfat_stop_requested(void);
void ok_exfat_verify_begin(unsigned int total_count, unsigned long long total_bytes);
void ok_exfat_verify_update(unsigned int done_count, unsigned long long done_bytes);

/* ok_exfat_keys.c */
bool ok_exfat_read_delivery_info_file(const char *path, NsSystemDeliveryInfo *out, bool verbose);
bool ok_exfat_read_hmac_key_file(const char *path, u8 out_key[32], bool verbose);
bool ok_exfat_keys_prod_keys_usable(const char *data_dir);
bool ok_exfat_keys_sw1_fw_present(const char *data_dir);
bool ok_exfat_keys_get_hmac_key_from_sd(u8 out_key[32],
                                        const char *data_dir,
                                        const NsSystemDeliveryInfo *local_info);

/* ok_exfat_nim.c */
bool ok_exfat_nim_start(const OkExfatFirmwareCatalog *catalog);
void ok_exfat_nim_stop(void);
void ok_exfat_nim_request_stop(void);
void ok_exfat_nim_reset_stats(void);
bool ok_exfat_nim_client_connected(void);
bool ok_exfat_nim_client_ever_connected(void);
unsigned int ok_exfat_nim_meta_served(void);
unsigned int ok_exfat_nim_content_served(void);
unsigned long long ok_exfat_nim_bytes(void);
unsigned long long ok_exfat_nim_total_bytes(void);
void ok_exfat_nim_copy_last_error(char *out, size_t out_sz);
