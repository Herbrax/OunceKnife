/*
 * OunceKnife - system firmware version check (requires 23.0.1).
 */

#include <switch.h>

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "ok_system.h"

static void copy_trimmed(const char *src, size_t src_size, char *dst, size_t dst_size) {
    if (dst_size == 0) return;
    dst[0] = 0;
    if (!src || src_size == 0) return;
    size_t n = 0;
    while (n < src_size && src[n] != 0) n++;
    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t' || src[n - 1] == '\r' ||
                     src[n - 1] == '\n')) n--;
    size_t start = 0;
    while (start < n && (src[start] == ' ' || src[start] == '\t' || src[start] == '\r' ||
                         src[start] == '\n')) start++;
    size_t out = 0;
    for (size_t i = start; i < n && out + 1 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[out++] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
    }
    dst[out] = 0;
    while (out > 0 && dst[out - 1] == ' ') dst[--out] = 0;
}

void ok_system_get_info(OkSystemInfo *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);

    bool have = false;
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        memset(&fw, 0, sizeof fw);
        Result rc = setsysGetFirmwareVersion(&fw);
        setsysExit();
        if (R_SUCCEEDED(rc) && (fw.major != 0 || fw.minor != 0 || fw.micro != 0)) {
            out->major = fw.major;
            out->minor = fw.minor;
            out->micro = fw.micro;
            out->revision_major = fw.revision_major;
            out->revision_minor = fw.revision_minor;
            copy_trimmed(fw.platform, sizeof fw.platform, out->platform, sizeof out->platform);
            copy_trimmed(fw.display_version, sizeof fw.display_version, out->display,
                         sizeof out->display);
            if (!out->display[0]) {
                snprintf(out->display, sizeof out->display, "%u.%u.%u",
                         out->major, out->minor, out->micro);
            }
            snprintf(out->source, sizeof out->source, "setsys");
            have = true;
        }
    }

    if (!have) {
        u32 v = hosversionGet();
        if (v != 0) {
            out->major = HOSVER_MAJOR(v);
            out->minor = HOSVER_MINOR(v);
            out->micro = HOSVER_MICRO(v);
            snprintf(out->display, sizeof out->display, "%u.%u.%u",
                     out->major, out->minor, out->micro);
            snprintf(out->source, sizeof out->source, "hosversion");
            have = true;
        }
    }

    out->detected = have;
    out->supported = have &&
                     out->major == OK_SYSTEM_REQ_MAJOR &&
                     out->minor == OK_SYSTEM_REQ_MINOR &&
                     out->micro == OK_SYSTEM_REQ_MICRO;
}

bool ok_system_is_supported(const OkSystemInfo *info) {
    return info && info->supported;
}
