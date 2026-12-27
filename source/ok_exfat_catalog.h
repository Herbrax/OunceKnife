#pragma once

/*
 * OunceKnife — internal exFAT firmware catalog.
 * Ported from nx2-exfat-installer/source/catalog.{h,c} by JmpCallPoo.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#define OK_EXFAT_CATALOG_MAX_PATH 512

typedef struct {
    u8 content_id[16];
    u64 size;
    char path[OK_EXFAT_CATALOG_MAX_PATH];
} OkExfatCatalogFile;

typedef struct {
    u64 title_id;
    u32 version;
    u8 meta_type;
    u8 attributes;
    u8 packaged_info[56]; /* NcmPackagedContentInfo: sha256[32] + cid[16] + le48_size[6] + type(0) + off(0) */
} OkExfatCatalogMeta;

typedef struct {
    OkExfatCatalogFile *files;
    size_t file_count;
    size_t file_cap;

    OkExfatCatalogMeta *metas;
    size_t meta_count;
    size_t meta_cap;

    bool has_sysupdate;
    u64 sysupdate_id;
    u32 sysupdate_version;
    bool has_exfat;
} OkExfatFirmwareCatalog;

void ok_exfat_catalog_init(OkExfatFirmwareCatalog *cat);
void ok_exfat_catalog_free(OkExfatFirmwareCatalog *cat);

/* Scan *.cnmt headers in fw_dir without hashing NCAs. */
bool ok_exfat_catalog_peek_sysupdate(const char *fw_dir, u64 *out_tid, u32 *out_ver, bool *out_has_exfat);

/* Scan fw_dir for .nca/.cnmt.nca + .cnmt, verifying SHA-256 hashes. */
bool ok_exfat_catalog_load(OkExfatFirmwareCatalog *cat, const char *fw_dir, bool exfat_only);

const OkExfatCatalogFile *ok_exfat_catalog_find_file(const OkExfatFirmwareCatalog *cat, const u8 content_id[16]);
const OkExfatCatalogMeta *ok_exfat_catalog_find_meta(const OkExfatFirmwareCatalog *cat, u64 title_id, u32 version, u8 meta_type);
