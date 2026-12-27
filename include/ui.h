#pragma once

#include "ok_system.h"

#ifdef __cplusplus
extern "C" {
#endif

int ok_ui_run(void);
/* Blocking full-screen panel shown when the running system is not 23.0.1.
 * Draws only (no SD writes) and returns 1 after the user exits. */
int ok_ui_run_version_block(const OkSystemInfo *info);

#ifdef __cplusplus
}
#endif
