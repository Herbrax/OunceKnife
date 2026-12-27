#pragma once

/*
 * OunceKnife — system firmware version check.
 *
 * OunceKnife only supports Nintendo Switch 2 system version 23.0.1.
 * ok_system_get_info() queries set:sys (setsysGetFirmwareVersion) first and
 * falls back to libnx's startup-cached hosversionGet() if set:sys fails.
 */

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OK_SYSTEM_REQ_MAJOR 23
#define OK_SYSTEM_REQ_MINOR 0
#define OK_SYSTEM_REQ_MICRO 1
#define OK_SYSTEM_REQ_STRING "23.0.1"

typedef struct {
    bool detected;              /* version query succeeded and is non-zero */
    unsigned major, minor, micro;
    unsigned revision_major, revision_minor;
    char display[32];           /* e.g. "23.0.1" */
    char platform[32];          /* e.g. "NX" if reported */
    char source[16];            /* "setsys" or "hosversion" */
    bool supported;             /* exactly 23.0.1 */
} OkSystemInfo;

void ok_system_get_info(OkSystemInfo *out);
bool ok_system_is_supported(const OkSystemInfo *info);

#ifdef __cplusplus
}
#endif
