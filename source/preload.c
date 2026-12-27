#include "preload.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ok_common.h"
#include "preload_data.h"

static void write_if_changed(const char *dir, const char *name,
                             const unsigned char *data, size_t len) {
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) return;
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size == (off_t)len) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, len, f);
    fclose(f);
}

void preload_docs(void) {
    mkdir(OK_HELP_DIR, 0777);
    write_if_changed(OK_HELP_DIR, "Exfat-Tutorial.md", ok_preload_doc_exfat, ok_preload_doc_exfat_len);
    write_if_changed(OK_HELP_DIR, "Save-Tutorial.md", ok_preload_doc_save, ok_preload_doc_save_len);
    write_if_changed(OK_HELP_DIR, "Blacklist-Tutorial.md", ok_preload_doc_blacklist, ok_preload_doc_blacklist_len);
    write_if_changed(OK_HELP_DIR, "About.md", ok_preload_doc_about, ok_preload_doc_about_len);
}
