#pragma once

/*
 * OunceKnife — title ID -> game name lookup for the Blacklist Tool viewer.
 *
 * Built-in names come from source/titles_data.c (generated from
 * assets/titles.tsv, which combines the Switchbrew Switch 1 / Switch 2 title
 * lists with missing entries from blawar/titledb US.en.json and a few
 * OunceKnife-specific overrides).
 *
 * Optional user overrides live in sdmc:/switch/OunceKnife/Blacklist/titles.txt:
 *   # comments
 *   0x0100D71004694000 = Minecraft (Bedrock Edition)
 *   010042D022AEA000 = Seedsow Lullaby
 * Both `=` and whitespace separators are accepted; the file is re-read on
 * every Blacklist scan.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OK_TITLES_SD_PATH "sdmc:/switch/OunceKnife/Blacklist/titles.txt"
#define OK_TITLES_MAX_OVERRIDES 256

void ok_titles_refresh(void);
const char *ok_title_name(unsigned long long title_id);
unsigned int ok_titles_builtin_count(void);
int ok_titles_override_count(void);

#ifdef __cplusplus
}
#endif
