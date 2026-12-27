#include <switch.h>

#include <stdio.h>
#include <sys/stat.h>

#include "ok_blacklist.h"
#include "ok_common.h"
#include "ok_exfat.h"
#include "ok_save.h"
#include "ok_system.h"
#include "preload.h"
#include "ui.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    /* OunceKnife only runs on Switch 2 system version 23.0.1. Refuse before
     * touching the SD card or starting any backend. */
    OkSystemInfo sys;
    ok_system_get_info(&sys);
    if (!ok_system_is_supported(&sys)) {
        return ok_ui_run_version_block(&sys);
    }

    mkdir("sdmc:/switch", 0777);
    mkdir(OK_ROOT_DIR, 0777);
    mkdir(OK_HELP_DIR, 0777);
    mkdir(OK_EXFAT_DIR, 0777);
    mkdir(OK_EXFAT_DIR "/SW2FW", 0777);
    mkdir(OK_EXFAT_DIR "/SW1FW", 0777);
    mkdir(OK_EXFAT_DIR "/SW1 ProdKeys", 0777);
    mkdir(OK_SAVE_DIR, 0777);
    mkdir(OK_SAVE_BACKUP_DIR, 0777);
    mkdir(OK_BLACKLIST_DIR, 0777);
    mkdir(OK_BLACKLIST_BACKUP_DIR, 0777);

    preload_docs();

    ok_exfat_init();
    ok_save_init();
    ok_blacklist_init();

    int rc = ok_ui_run();

    ok_blacklist_shutdown();
    ok_save_shutdown();
    ok_exfat_shutdown();
    return rc;
}
