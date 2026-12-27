/*
 * OunceKnife - title ID -> game name lookup for the Blacklist Tool viewer.
 */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ok_titles.h"
#include "titles_data.h"

typedef struct {
    unsigned long long id;
    char name[96];
} TitleOverride;

static TitleOverride g_overrides[OK_TITLES_MAX_OVERRIDES];
static int g_override_count;

unsigned int ok_titles_builtin_count(void) {
    return ok_title_id_count;
}

int ok_titles_override_count(void) {
    return g_override_count;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

static bool parse_hex_id(const char *s, unsigned long long *out) {
    char *end = NULL;
    if (!s || !*s) return false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return false;
    }
    for (const char *p = s; *p; p++) {
        if (!isxdigit((unsigned char)*p)) return false;
    }
    unsigned long long v = strtoull(s, &end, 16);
    if (end == s || *end) return false;
    if (v == 0) return false;
    *out = v;
    return true;
}

static void add_override(unsigned long long id, const char *name) {
    if (!name || !*name) return;
    for (int i = 0; i < g_override_count; i++) {
        if (g_overrides[i].id == id) {
            snprintf(g_overrides[i].name, sizeof g_overrides[i].name, "%.*s", 95, name);
            return;
        }
    }
    if (g_override_count >= OK_TITLES_MAX_OVERRIDES) return;
    TitleOverride *o = &g_overrides[g_override_count++];
    o->id = id;
    snprintf(o->name, sizeof o->name, "%.*s", 95, name);
}

void ok_titles_refresh(void) {
    g_override_count = 0;
    FILE *f = fopen(OK_TITLES_SD_PATH, "rb");
    if (!f) return;
    char line[512];
    bool first = true;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        if (first && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
            (unsigned char)p[2] == 0xBF) {
            p += 3;
        }
        first = false;
        p = trim(p);
        if (!*p || *p == '#' || *p == ';') continue;

        /* Split into ID and name: '=' or tab or first whitespace. */
        char *idpart = p;
        char *name = NULL;
        char *eq = strchr(p, '=');
        char *tab = strchr(p, '\t');
        if (eq && (!tab || eq < tab)) {
            *eq = 0;
            name = trim(eq + 1);
        } else if (tab) {
            *tab = 0;
            name = trim(tab + 1);
        } else {
            char *sp = p;
            while (*sp && !isspace((unsigned char)*sp)) sp++;
            if (*sp) {
                *sp = 0;
                name = trim(sp + 1);
            }
        }
        idpart = trim(idpart);
        if (!name || !*name) continue;
        unsigned long long id = 0;
        if (!parse_hex_id(idpart, &id)) continue;
        add_override(id, name);
    }
    fclose(f);
}

const char *ok_title_name(unsigned long long title_id) {
    if (title_id == 0) return NULL;
    for (int i = 0; i < g_override_count; i++) {
        if (g_overrides[i].id == title_id) return g_overrides[i].name;
    }
    unsigned int lo = 0, hi = ok_title_id_count;
    while (lo < hi) {
        unsigned int mid = lo + (hi - lo) / 2;
        unsigned long long v = ok_title_ids[mid];
        if (v == title_id) return &ok_title_names[ok_title_name_offsets[mid]];
        if (v < title_id) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}
