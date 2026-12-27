// OunceKnife UI (by Herbrax): software gfx
// renderer, 1920x1080 logical layout, wordmark top bar, contextual status pill,
// bottom controller bar, pre-flight modals, stepper tool screens, guide reader
// and - menu. GPLv3 (see LICENSE / CREDITS.md).

#include <switch.h>

#include <algorithm>
#include <cfloat>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "imgui_compat.h"
#include "gfx.h"

extern "C" {
#include "logos_data.h"
#include "ok_blacklist.h"
#include "ok_common.h"
#include "ok_exfat.h"
#include "ok_save.h"
#include "ok_system.h"
}

extern "C" {
extern const unsigned char font_regular_ttf[];
extern const unsigned long font_regular_ttf_size;
extern const unsigned char font_bold_ttf[];
extern const unsigned long font_bold_ttf_size;
extern const unsigned char font_mono_ttf[];
extern const unsigned long font_mono_ttf_size;
}

namespace platform {
ImFont *font_regular = nullptr;
ImFont *font_bold = nullptr;
ImFont *font_mono = nullptr;
}  // namespace platform

namespace {

constexpr float W = 1920.0f;
constexpr float H = 1080.0f;
constexpr float MARGIN = 36.0f;
constexpr float GAP = 24.0f;
constexpr float TOP = 104.0f;
constexpr float BOTTOM = 92.0f;
constexpr float CONTENT_Y = TOP + 24.0f;
constexpr float COL_GAP = 24.0f;
constexpr int SAVE_LIST_ROWS = 6;
constexpr int SAVE_PATH_MAX = 800;

enum Action {
    ACT_NONE,
    ACT_UP,
    ACT_DOWN,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_CROSS,
    ACT_CIRCLE,
    ACT_SQUARE,
    ACT_TRIANGLE,
    ACT_L1,
    ACT_L2,
    ACT_R1,
    ACT_OPTIONS,
    ACT_TOUCHPAD,
};

namespace draw {
const ImU32 BG = IM_COL32(26, 28, 38, 255);
const ImU32 PANEL = IM_COL32(34, 38, 54, 255);
const ImU32 PANEL2 = IM_COL32(46, 52, 72, 255);
const ImU32 LINE = IM_COL32(58, 66, 92, 255);
const ImU32 TEXT = IM_COL32(232, 237, 245, 255);
const ImU32 MUTED = IM_COL32(142, 154, 179, 255);
const ImU32 ACCENT = IM_COL32(47, 140, 255, 255);
const ImU32 ACCENT2 = IM_COL32(255, 196, 64, 255);
const ImU32 OK = IM_COL32(60, 207, 145, 255);
const ImU32 ERR = IM_COL32(255, 107, 107, 255);
const ImU32 SEL = IM_COL32(36, 70, 122, 255);
const ImU32 GOLD = IM_COL32(217, 182, 94, 255);
const ImU32 WHITE = IM_COL32(255, 255, 255, 255);
const ImU32 FOCUS_GLOW = IM_COL32(255, 255, 255, 26);
const ImU32 RED_HOT = IM_COL32(255, 64, 82, 255);

ImDrawList *dl() { return ImGui::GetBackgroundDrawList(); }
ImFont *pick(bool bold) { return bold ? platform::font_bold : platform::font_regular; }

ImVec2 text_size(float size, const char *t, bool bold = false) {
    return pick(bold)->CalcTextSizeA(size, FLT_MAX, 0, t);
}
void text(float x, float y, float size, ImU32 col, const char *t, bool bold = false) {
    dl()->AddText(pick(bold), size, ImVec2(x, y), col, t);
}
void text_centered(float cx, float cy, float size, ImU32 col, const char *t, bool bold = false) {
    float x0, y0, x1, y1;
    gfx::text_ink_box(pick(bold)->id, size, t, &x0, &y0, &x1, &y1);
    dl()->AddText(pick(bold), size, ImVec2(cx - (x0 + x1) * 0.5f, cy - (y0 + y1) * 0.5f), col, t);
}
void text_clip(float x, float y, float size, ImU32 col, const char *t, float max_w, bool bold = false) {
    ImFont *f = pick(bold);
    if (f->CalcTextSizeA(size, FLT_MAX, 0, t).x <= max_w) {
        dl()->AddText(f, size, ImVec2(x, y), col, t);
        return;
    }
    float ell = f->CalcTextSizeA(size, FLT_MAX, 0, "...").x;
    const char *end = t + strlen(t);
    while (end > t && f->CalcTextSizeA(size, FLT_MAX, 0, t, end).x + ell > max_w) {
        end--;
        while (end > t && ((unsigned char)*end & 0xC0) == 0x80) end--;
    }
    dl()->AddText(f, size, ImVec2(x, y), col, t, end);
    float w = f->CalcTextSizeA(size, FLT_MAX, 0, t, end).x;
    dl()->AddText(f, size, ImVec2(x + w, y), col, "...");
}
void rect(float x, float y, float w, float h, ImU32 col, float rounding = 0) {
    dl()->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col, rounding);
}
void frame(float x, float y, float w, float h, ImU32 col, float rounding = 0, float thick = 2) {
    dl()->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col, rounding, ImDrawFlags_None, thick);
}
// Vector tick (the font's U+2713 glyph is not reachable through stb's cmap).
void check(float cx, float cy, float s, ImU32 col, float thick = 4.0f) {
    ImDrawList *d = dl();
    d->AddLine(ImVec2(cx - s * 0.38f, cy + s * 0.02f), ImVec2(cx - s * 0.08f, cy + s * 0.32f), col, thick);
    d->AddLine(ImVec2(cx - s * 0.08f, cy + s * 0.32f), ImVec2(cx + s * 0.42f, cy - s * 0.30f), col, thick);
}
float button(float x, float y, float s, Action a) {
    ImDrawList *d = dl();
    const float r = s / 2;
    const ImVec2 c(x + r, y + r);
    const char *label = nullptr;
    switch (a) {
        case ACT_CROSS:
        case ACT_CIRCLE:
        case ACT_SQUARE:
        case ACT_TRIANGLE: {
            const char *letter = a == ACT_CROSS ? "A" : a == ACT_CIRCLE ? "B" : a == ACT_SQUARE ? "Y" : "X";
            ImU32 col = a == ACT_CROSS   ? IM_COL32(124, 168, 255, 255)
                        : a == ACT_CIRCLE ? IM_COL32(255, 107, 129, 255)
                        : a == ACT_SQUARE ? IM_COL32(241, 154, 222, 255)
                                          : IM_COL32(63, 224, 181, 255);
            d->AddCircleFilled(c, r, IM_COL32(32, 44, 70, 255), 32);
            d->AddCircle(c, r - 1.5f, col, 32, 2.0f);
            text_centered(c.x, c.y, s * 0.58f, col, letter, true);
            return s;
        }
        case ACT_OPTIONS:
        case ACT_TOUCHPAD: {
            const float bar = s * 0.17f, arm = s * 0.27f;
            const ImU32 face = IM_COL32(206, 216, 232, 255), ink = IM_COL32(16, 24, 40, 255);
            d->AddCircleFilled(c, r, face, 32);
            d->AddRectFilled(ImVec2(c.x - arm, c.y - bar / 2), ImVec2(c.x + arm, c.y + bar / 2), ink, bar * 0.35f);
            if (a == ACT_OPTIONS)
                d->AddRectFilled(ImVec2(c.x - bar / 2, c.y - arm), ImVec2(c.x + bar / 2, c.y + arm), ink, bar * 0.35f);
            return s;
        }
        case ACT_L1: label = "L"; break;
        case ACT_L2: label = "ZL"; break;
        case ACT_R1: label = "R"; break;
        case ACT_UP:
        case ACT_DOWN:
        case ACT_LEFT:
        case ACT_RIGHT: {
            float t = s * 0.28f;
            ImU32 dim = IM_COL32(60, 74, 104, 255);
            d->AddRectFilled(ImVec2(c.x - t / 2, y + 2), ImVec2(c.x + t / 2, y + s - 2), dim, 3);
            d->AddRectFilled(ImVec2(x + 2, c.y - t / 2), ImVec2(x + s - 2, c.y + t / 2), dim, 3);
            ImU32 on = TEXT;
            if (a == ACT_UP || a == ACT_DOWN) d->AddRectFilled(ImVec2(c.x - t / 2, y + 2), ImVec2(c.x + t / 2, y + s - 2), on, 3);
            else d->AddRectFilled(ImVec2(x + 2, c.y - t / 2), ImVec2(x + s - 2, c.y + t / 2), on, 3);
            return s;
        }
        default: return 0;
    }
    float fs = s * 0.52f;
    ImVec2 ts = text_size(fs, label, true);
    float w = ts.x + s * 0.7f;
    if (w < s * 0.8f) w = s * 0.8f;
    d->AddRectFilled(ImVec2(x, y + s * 0.10f), ImVec2(x + w, y + s * 0.90f), IM_COL32(206, 216, 232, 255), s * 0.32f);
    text_centered(x + w * 0.5f, y + s * 0.5f, fs, IM_COL32(16, 24, 40, 255), label, true);
    return w;
}
float hint(float x, float y, Action a, const char *caption) {
    const float s = 44;
    float w = button(x, y, s, a);
    if (w <= 0) return 0;
    text(x + w + 12, y + (s - 30) / 2 - 1, 30, MUTED, caption);
    return w + 12 + text_size(30, caption).x + 34;
}
float wordmark(float x, float y, float size) {
    float s = size * 1.12f;
    float ty = y - (s - size) * 0.5f;
    gfx::blit_rgba(x, ty, s, s, (const gfx::Color *)ok_logo_ounceknife,
                   OK_LOGO_OUNCEKNIFE_DIM, OK_LOGO_OUNCEKNIFE_DIM);
    float tx = x + s + 16;
    const ImU32 cream = IM_COL32(240, 236, 228, 255), ochre = IM_COL32(217, 182, 94, 255);
    text(tx, y, size, cream, "Ounce", true);
    float w1 = text_size(size, "Ounce", true).x;
    text(tx + w1, y, size, ochre, "Knife", true);
    float w2 = text_size(size, "Knife", true).x;
    return (tx + w1 + w2) - x;
}
void panel(float x, float y, float w, float h) {
    rect(x, y, w, h, PANEL, 16);
    frame(x, y, w, h, LINE, 16, 1.5f);
}
float pill(float x, float y, const char *label, ImU32 dot) {
    ImVec2 ts = text_size(22, label, true);
    const float w = ts.x + 50, h = 40;
    rect(x, y, w, h, PANEL2, 20);
    frame(x, y, w, h, LINE, 20, 1.0f);
    dl()->AddCircleFilled(ImVec2(x + 20, y + h / 2), 6, dot, 12);
    text(x + 34, y + (h - ts.y) / 2 - 1, 22, TEXT, label, true);
    return w;
}
void spinner(float cx, float cy, float r, ImU32 col) {
    float t = (float)ImGui::GetTime() * 6.0f;
    ImDrawList *d = dl();
    d->PathClear();
    d->PathArcTo(ImVec2(cx, cy), r, t, t + 4.2f, 24);
    d->PathStroke(col, ImDrawFlags_None, 4.0f);
}
}  // namespace draw

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool hit(float tx, float ty) const { return w > 0 && h > 0 && tx >= x && tx <= x + w && ty >= y && ty <= y + h; }
};
struct Input {
    bool up = false, down = false, left = false, right = false;
    bool a = false, b = false, x = false, y = false, plus = false, minus = false;
    bool l = false, r = false, zl = false, zr = false;
    bool plus_held = false, minus_held = false;
    bool touch = false, touch_down = false, touch_up = false, touch_held = false;
    float tx = 0, ty = 0;
};
struct Hint { Action a; const char *text; };

enum Tab { TAB_HOME = 0, TAB_EXFAT = 1, TAB_SAVE = 2, TAB_BLACKLIST = 3 };
enum MenuPage { MENU_NONE, MENU_ROOT, MENU_HELP, MENU_DOC };

// ---- platform / frame state ----
NWindow *g_win = nullptr;
Framebuffer g_fb;
bool g_fb_ready = false;
uint32_t *g_fb_cur = nullptr;
int g_render_w = 1920, g_render_h = 1080;
float g_render_scale = 1.0f;
PadState g_pad;
bool g_touch_ready = false;
uint64_t g_prev_buttons = 0;
bool g_prev_touch = false;
uint64_t g_plus_start = 0;
bool g_quit = false;

// ---- app state ----
Tab g_tab = TAB_HOME;
int g_home_sel = 0;
Rect g_home_rects[3];

char g_toast[192] = {0};
uint64_t g_toast_until = 0;

unsigned g_pre_seen = 0;
int g_pre_modal = 0;       // 1 exfat, 2 save, 3 blacklist
int g_pre_guide_doc = -1;
Rect g_pre_guide_btn{};

bool g_confirm = false;
int g_confirm_kind = 0;    // 1 exfat, 2 save, 3 blacklist erase, 4 blacklist restore
Rect g_confirm_yes{}, g_confirm_no{};

// exfat screen
int g_exfat_sel = 0;
Rect g_exfat_fw_rects[16];
Rect g_exfat_act_rects[2];
OkExfatPreflight g_exfat_pf{};

// save screen
int g_save_game_sel = 0;
int g_save_game_first = 0;
int g_save_target_sel = 0;
int g_save_target_first = 0;
int g_save_pkg_sel = 0;
int g_save_pkg_first = 0;
int g_save_focus = 0;  // 0 games, 1 packages, 2 target
Rect g_save_game_rects[OK_SAVE_MAX_GAMES];
Rect g_save_pkg_rects[OK_SAVE_MAX_PACKAGES];
Rect g_save_target_rects[32];
Rect g_save_act_rects[2];
OkSavePreflight g_save_pf{};
OkSaveSummary g_save_summary{};

// blacklist screen
Rect g_bl_act_rects[3];
OkBlacklistStatus g_bl_st{};
int g_bl_last_action = 0;  // 1 erase, 2 backup only, 3 restore
int g_bl_sel = 0;
int g_bl_first = 0;
Rect g_bl_row_rects[12];

// phase tracking for cache updates
OkExfatPhase g_prev_exfat = OK_EXFAT_PHASE_IDLE;
OkSavePhase g_prev_save = OK_SAVE_PHASE_IDLE;
OkBlacklistPhase g_prev_bl = OK_BLACKLIST_PHASE_IDLE;
int g_prev_tab = TAB_HOME;

// menu + doc reader
MenuPage g_menu = MENU_NONE;
int g_menu_sel = 0;
Rect g_menu_item_rects[8];
int g_menu_item_count = 0;
int g_help_sel = 0;

#define DOC_MAX_LINES 1400
#define DOC_LINE_CAP 256
#define DOC_PANEL_W 1728
#define DOC_PANEL_H 972
#define DOC_CONTENT_W (DOC_PANEL_W - 80)
enum DocKind { DK_BLANK = 0, DK_H1, DK_H2, DK_H3, DK_BODY, DK_BULLET, DK_NUM, DK_QUOTE, DK_RULE };
static char g_doc_lines[DOC_MAX_LINES][DOC_LINE_CAP];
static unsigned char g_doc_kind[DOC_MAX_LINES];
static short g_doc_x[DOC_MAX_LINES];
static unsigned char g_doc_mark[DOC_MAX_LINES];
static int g_doc_count = 0;
static int g_doc_scroll = 0;
static const char *HELP_DOCS[4] = {"Exfat-Tutorial.md", "Save-Tutorial.md",
                                   "Blacklist-Tutorial.md", "About.md"};
static const char *HELP_TITLES[4] = {"Install exFAT Driver", "Install Exploit Savefile",
                                     "Blacklist Tool", "About OunceKnife"};
static const int HELP_DOC_COUNT = 3;
static const int ABOUT_DOC_INDEX = 3;
static const int DOC_FILE_COUNT = 4;

uint64_t ticks_ms() { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

void set_toast(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_toast, sizeof(g_toast), fmt, args);
    va_end(args);
    g_toast_until = ticks_ms() + 3500;
}

// ---------------------------------------------------------------- doc reader
static void doc_style(int kind, float *size, bool *bold, ImU32 *col) {
    switch (kind) {
        case DK_H1:     *size = 52; *bold = true;  *col = draw::ACCENT2; break;
        case DK_H2:     *size = 44; *bold = true;  *col = draw::TEXT; break;
        case DK_H3:     *size = 36; *bold = true;  *col = draw::ACCENT; break;
        case DK_QUOTE:  *size = 34; *bold = false; *col = draw::GOLD; break;
        case DK_BULLET:
        case DK_NUM:
        case DK_BODY:   *size = 34; *bold = false; *col = draw::TEXT; break;
        default:        *size = 34; *bold = false; *col = draw::MUTED; break;
    }
}
static void doc_unicode(const char *src, char *dst, size_t dstsz) {
    const unsigned char *s = (const unsigned char *)src;
    size_t o = 0;
    while (*s && o + 4 < dstsz) {
        unsigned char c = *s;
        if (c < 0x80) { dst[o++] = (char)c; s++; continue; }
        if (c == 0xC2 && s[1] == 0xA0) { dst[o++] = ' '; s += 2; continue; }
        if (c == 0xE2 && s[1] == 0x80) {
            const char *rep = "";
            switch (s[2]) {
                case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0xA2: rep = "-"; break;
                case 0x98: case 0x99: rep = "'"; break;
                case 0x9C: case 0x9D: rep = "\""; break;
                case 0xA6: rep = "..."; break;
                default: rep = ""; break;
            }
            for (const char *r = rep; *r && o + 1 < dstsz; r++) dst[o++] = *r;
            s += 3; continue;
        }
        if (c == 0xE2 && s[1] == 0x86 && s[2] == 0x92) {
            if (o + 2 < dstsz) { dst[o++] = '-'; dst[o++] = '>'; }
            s += 3; continue;
        }
        if (c >= 0xF0) s += 4; else if (c >= 0xE0) s += 3; else if (c >= 0xC0) s += 2; else s++;
    }
    dst[o] = 0;
}
static void doc_inline(const char *src, char *dst, size_t dstsz) {
    const char *s = src;
    size_t o = 0;
    while (*s && o + 1 < dstsz) {
        if (s[0] == '*') { s++; continue; }
        if (s[0] == '`') { s++; continue; }
        if (s[0] == '<') {
            const char *close = s + 1;
            while (*close && *close != '>' && *close != ' ') close++;
            if (*close == '>') {
                s++;
                while (*s != '>' && *s && o + 1 < dstsz) dst[o++] = *s++;
                if (*s == '>') s++;
                continue;
            }
        }
        if (s[0] == '[') {
            const char *close = s + 1;
            while (*close && *close != ']') close++;
            if (close[0] == ']' && close[1] == '(') {
                s++;
                while (*s && *s != ']' && o + 1 < dstsz) dst[o++] = *s++;
                if (*s == ']') s++;
                if (*s == '(') { while (*s && *s != ')') s++; if (*s == ')') s++; }
                continue;
            }
        }
        dst[o++] = *s++;
    }
    dst[o] = 0;
}
static bool doc_is_rule(const char *t) {
    int n = 0;
    for (const char *p = t; *p; p++) {
        if (*p == '-' || *p == '*' || *p == '_') n++;
        else if (*p != ' ') return false;
    }
    return n >= 3;
}
static void doc_emit(const char *text, int kind, float textX, float contX, int mark) {
    float size; bool bold; ImU32 col; doc_style(kind, &size, &bold, &col);
    float wrapW = (float)DOC_CONTENT_W - textX;
    const char *p = text;
    bool first = true;
    while (*p && g_doc_count < DOC_MAX_LINES) {
        while (*p == ' ') p++;
        if (!*p) break;
        char line[DOC_LINE_CAP]; line[0] = 0;
        const char *next = p;
        float avail = wrapW - (first ? 0 : (textX - contX));
        while (*next) {
            const char *ws = next;
            while (*next && *next != ' ') next++;
            size_t wl = (size_t)(next - ws);
            size_t candlen = line[0] ? strlen(line) + 1 + wl : wl;
            char cand[DOC_LINE_CAP];
            bool over = candlen >= (size_t)DOC_LINE_CAP;
            if (!over) {
                if (line[0]) snprintf(cand, sizeof(cand), "%s %.*s", line, (int)wl, ws);
                else snprintf(cand, sizeof(cand), "%.*s", (int)wl, ws);
                over = draw::text_size(size, cand, bold).x > avail;
            }
            if (over) {
                if (line[0]) { next = ws; break; }
                size_t bo = 0;
                const char *q = ws;
                while (q < next) {
                    size_t cl = 1;
                    unsigned char c0 = (unsigned char)*q;
                    if (c0 >= 0xF0) cl = 4; else if (c0 >= 0xE0) cl = 3; else if (c0 >= 0xC0) cl = 2;
                    if (q + cl > next) cl = (size_t)(next - q);
                    if (bo + cl >= sizeof(line) - 1) break;
                    char test[DOC_LINE_CAP];
                    memcpy(test, line, bo); memcpy(test + bo, q, cl); test[bo + cl] = 0;
                    if (bo > 0 && draw::text_size(size, test, bold).x > avail) break;
                    memcpy(line + bo, q, cl); bo += cl; q += cl;
                }
                line[bo] = 0;
                next = q;
                break;
            }
            snprintf(line, sizeof(line), "%s", cand);
            if (*next == ' ') next++;
        }
        if (!line[0]) {
            size_t cl = 1; unsigned char c0 = (unsigned char)*p;
            if (c0 >= 0xF0) cl = 4; else if (c0 >= 0xE0) cl = 3; else if (c0 >= 0xC0) cl = 2;
            snprintf(line, sizeof(line), "%.*s", (int)cl, p); next = p + cl;
        }
        snprintf(g_doc_lines[g_doc_count], sizeof(g_doc_lines[0]), "%s", line);
        g_doc_kind[g_doc_count] = (unsigned char)kind;
        g_doc_x[g_doc_count] = (short)(first ? textX : contX);
        g_doc_mark[g_doc_count] = (unsigned char)(first ? mark : (kind == DK_QUOTE ? 2 : 0));
        g_doc_count++;
        first = false;
        p = next;
    }
}
static void help_open_doc(int idx) {
    g_doc_count = 0; g_doc_scroll = 0;
    if (idx < 0 || idx >= DOC_FILE_COUNT) return;
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s", OK_HELP_DIR, HELP_DOCS[idx]) >= (int)sizeof(path)) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 200000) { fclose(f); return; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f); fclose(f);
    if (rd != (size_t)sz) { free(buf); return; }
    buf[sz] = 0;
    bool in_fence = false;
    char para[2048]; para[0] = 0;
    int pk = DK_BODY, pm = 0;
    float ptx = 0, pcx = 0;
#define DOC_FLUSH() do { if (para[0]) { doc_emit(para, pk, ptx, pcx, pm); para[0] = 0; } } while (0)
#define DOC_APPEND(txt) do { \
        size_t _l = strlen(para); \
        if (_l && _l + 1 < sizeof(para)) para[_l++] = ' '; \
        snprintf(para + _l, sizeof(para) - _l, "%s", (txt)); \
    } while (0)
#define DOC_STRUCT(KIND) do { \
        DOC_FLUSH(); \
        g_doc_lines[g_doc_count][0] = 0; g_doc_kind[g_doc_count] = (KIND); \
        g_doc_x[g_doc_count] = 0; g_doc_mark[g_doc_count] = 0; g_doc_count++; \
    } while (0)
    char *p = buf;
    while (*p && g_doc_count < DOC_MAX_LINES) {
        char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        char raw[512];
        if (ll > sizeof(raw) - 1) ll = sizeof(raw) - 1;
        memcpy(raw, p, ll); raw[ll] = 0;
        if (ll && raw[ll - 1] == '\r') raw[--ll] = 0;
        char norm[512];
        doc_unicode(raw, norm, sizeof(norm));
        int lead = 0;
        while (norm[lead] == ' ' || norm[lead] == '\t') lead++;
        const char *t = norm + lead;
        float indent = (lead >= 2) ? 28.0f : 0.0f;
        char body[512];
        if (t[0] == '`' && t[1] == '`' && t[2] == '`') { DOC_FLUSH(); in_fence = !in_fence; }
        else if (in_fence) { DOC_FLUSH(); doc_emit(t, DK_BODY, indent + 14, indent + 14, 0); }
        else if (t[0] == 0) { DOC_FLUSH(); DOC_STRUCT(DK_BLANK); }
        else if (doc_is_rule(t)) { DOC_STRUCT(DK_RULE); }
        else if (t[0] == '#' && t[1] == '#' && t[2] == '#' && t[3] == ' ') {
            DOC_FLUSH(); doc_inline(t + 4, body, sizeof(body)); doc_emit(body, DK_H3, indent, indent, 0);
        } else if (t[0] == '#' && t[1] == '#' && t[2] == ' ') {
            DOC_FLUSH(); doc_inline(t + 3, body, sizeof(body)); doc_emit(body, DK_H2, indent, indent, 0);
        } else if (t[0] == '#' && t[1] == ' ') {
            DOC_FLUSH(); doc_inline(t + 2, body, sizeof(body)); doc_emit(body, DK_H1, indent, indent, 0);
        } else if (t[0] == '>') {
            const char *q = t + 1; if (*q == ' ') q++;
            doc_inline(q, body, sizeof(body));
            if (para[0] && pk == DK_QUOTE) DOC_APPEND(body);
            else { DOC_FLUSH(); snprintf(para, sizeof(para), "%s", body); pk = DK_QUOTE; ptx = indent + 22; pcx = indent + 22; pm = 2; }
        } else if ((t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') {
            DOC_FLUSH(); doc_inline(t + 2, body, sizeof(body));
            snprintf(para, sizeof(para), "%s", body); pk = DK_BULLET; ptx = indent + 30; pcx = indent + 30; pm = 1;
        } else {
            int d = 0; while (t[d] >= '0' && t[d] <= '9') d++;
            if (d > 0 && t[d] == '.' && t[d + 1] == ' ') {
                DOC_FLUSH(); doc_inline(t, body, sizeof(body));
                snprintf(para, sizeof(para), "%s", body); pk = DK_NUM; ptx = indent + 6; pcx = indent + 36; pm = 0;
            } else {
                doc_inline(t, body, sizeof(body));
                if (para[0]) DOC_APPEND(body);
                else { snprintf(para, sizeof(para), "%s", body); pk = DK_BODY; ptx = indent; pcx = indent; pm = 0; }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    DOC_FLUSH();
#undef DOC_FLUSH
#undef DOC_APPEND
#undef DOC_STRUCT
    free(buf);
}
static void open_help_doc(int idx) {
    if (idx < 0 || idx >= HELP_DOC_COUNT) return;
    g_help_sel = idx;
    help_open_doc(idx);
}

// ---------------------------------------------------------------- platform
bool gfx_init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    hidInitializeTouchScreen();
    g_touch_ready = true;

    g_win = nwindowGetDefault();
    if (!g_win) return false;
    AppletOperationMode mode = appletGetOperationMode();
    if (mode == AppletOperationMode_Console) { g_render_w = 1920; g_render_h = 1080; }
    else { g_render_w = 1280; g_render_h = 720; }
    g_render_scale = (float)g_render_w / W;
    if (R_FAILED(framebufferCreate(&g_fb, g_win, (u32)g_render_w, (u32)g_render_h, PIXEL_FORMAT_RGBA_8888, 2))) return false;
    if (R_FAILED(framebufferMakeLinear(&g_fb))) { framebufferClose(&g_fb); return false; }
    g_fb_ready = true;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(W, H);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.BackendRendererName = "ouncknife-raster";
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH = cfg.OversampleV = 1;
    platform::font_regular = io.Fonts->AddFontFromMemoryTTF((void *)font_regular_ttf, (int)font_regular_ttf_size, 40.0f, &cfg);
    platform::font_bold = io.Fonts->AddFontFromMemoryTTF((void *)font_bold_ttf, (int)font_bold_ttf_size, 52.0f, &cfg);
    platform::font_mono = io.Fonts->AddFontFromMemoryTTF((void *)font_mono_ttf, (int)font_mono_ttf_size, 52.0f, &cfg);
    return platform::font_regular && platform::font_bold && platform::font_mono;
}
void gfx_shutdown() {
    if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
    if (g_fb_ready) { framebufferClose(&g_fb); g_fb_ready = false; }
    g_fb_cur = nullptr;
    g_win = nullptr;
}
void frame_begin() {
    u32 stride = 0;
    g_fb_cur = (uint32_t *)framebufferBegin(&g_fb, &stride);
    if (g_fb_cur)
        gfx::begin(gfx::Canvas{(gfx::Color *)g_fb_cur, g_render_w, g_render_h, (int)(stride / 4)}, g_render_scale);
    else
        gfx::begin(gfx::Canvas{nullptr, 0, 0, 0}, g_render_scale);
    gfx::fill_rect(0, 0, W, H, draw::BG);
}
void frame_end() {
    if (g_fb_cur) { framebufferEnd(&g_fb); g_fb_cur = nullptr; }
}
Input poll_input() {
    Input in;
    if (!appletMainLoop()) { g_quit = true; return in; }
    padUpdate(&g_pad);
    uint64_t cur = padGetButtons(&g_pad);
    uint64_t down = cur & ~g_prev_buttons;
    g_prev_buttons = cur;
    in.up = (down & HidNpadButton_AnyUp) != 0;
    in.down = (down & HidNpadButton_AnyDown) != 0;
    in.left = (down & HidNpadButton_AnyLeft) != 0;
    in.right = (down & HidNpadButton_AnyRight) != 0;
    in.a = (down & HidNpadButton_A) != 0;
    in.b = (down & HidNpadButton_B) != 0;
    in.x = (down & HidNpadButton_X) != 0;
    in.y = (down & HidNpadButton_Y) != 0;
    in.l = (down & HidNpadButton_L) != 0;
    in.r = (down & HidNpadButton_R) != 0;
    in.zl = (down & HidNpadButton_ZL) != 0;
    in.zr = (down & HidNpadButton_ZR) != 0;
    in.plus = (down & HidNpadButton_Plus) != 0;
    in.plus_held = (cur & HidNpadButton_Plus) != 0;
    in.minus = (down & HidNpadButton_Minus) != 0;
    in.minus_held = (cur & HidNpadButton_Minus) != 0;

    HidTouchScreenState ts{};
    bool has_touch = g_touch_ready && hidGetTouchScreenStates(&ts, 1) && ts.count > 0;
    if (has_touch) {
        in.touch = !g_prev_touch;
        in.touch_down = in.touch;
        in.touch_held = true;
        in.tx = (float)ts.touches[0].x * (W / 1280.0f);
        in.ty = (float)ts.touches[0].y * (H / 720.0f);
    } else {
        in.touch_up = g_prev_touch;
    }
    g_prev_touch = has_touch;
    return in;
}

// ---------------------------------------------------------------- components
void toggle_switch(float x, float y, bool on) {
    float w = 64, h = 36;
    draw::rect(x, y, w, h, on ? draw::OK : draw::LINE, h / 2);
    float r = h / 2 - 5;
    float cx = on ? x + w - h / 2 : x + h / 2;
    draw::dl()->AddCircleFilled(ImVec2(cx, y + h / 2), r, draw::WHITE, 20);
}

void format_size(long long n, char *buf, size_t len) {
    if (n < 1024) snprintf(buf, len, "%lld B", n);
    else if (n < 1024LL * 1024) snprintf(buf, len, "%.1f KB", (double)n / 1024.0);
    else if (n < 1024LL * 1024 * 1024) snprintf(buf, len, "%.1f MB", (double)n / (1024.0 * 1024.0));
    else snprintf(buf, len, "%.2f GB", (double)n / (1024.0 * 1024.0 * 1024.0));
}

float stepper_n(float x, float y, float w, int n, const char *const *labels,
                const char *const *subs, int cur) {
    if (n < 2) n = 2;
    if (n > 5) n = 5;
    float gap = 10, aw = (w - (n - 1) * gap) / n, h = 60;
    for (int i = 0; i < n; i++) {
        int num = i + 1;
        bool cur_s = num == cur, done = num < cur;
        float bx = x + i * (aw + gap);
        ImU32 fr = cur_s ? draw::ACCENT : done ? draw::OK : draw::LINE;
        ImU32 bg = cur_s ? IM_COL32(31, 54, 92, 255) : draw::PANEL;
        draw::rect(bx, y, aw, h, bg, 14);
        draw::frame(bx, y, aw, h, fr, 14, cur_s ? 2.0f : 1.3f);
        float bd = 36, bdx = bx + 22, bdy = y + (h - bd) / 2;
        if (done) {
            draw::dl()->AddCircleFilled(ImVec2(bdx + bd / 2, bdy + bd / 2), bd / 2, draw::OK, 20);
            draw::check(bdx + bd / 2, bdy + bd / 2, 20, draw::BG, 3.0f);
        } else {
            ImU32 c = cur_s ? draw::ACCENT : draw::MUTED;
            if (cur_s) draw::dl()->AddCircleFilled(ImVec2(bdx + bd / 2, bdy + bd / 2), bd / 2, draw::ACCENT, 20);
            else draw::dl()->AddCircle(ImVec2(bdx + bd / 2, bdy + bd / 2), bd / 2, c, 20, 2.0f);
            char ns[2] = {(char)('0' + num), 0};
            ImVec2 nt = draw::text_size(20, ns, true);
            draw::text(bdx + (bd - nt.x) / 2, bdy + (bd - nt.y) / 2, 20, cur_s ? draw::WHITE : c, ns, true);
        }
        ImU32 tc = cur_s ? draw::TEXT : done ? draw::OK : draw::MUTED;
        float tlx = bdx + bd + 14, subw = 0;
        if (subs && subs[i] && subs[i][0]) subw = draw::text_size(20, subs[i]).x + 14;
        draw::text_clip(tlx, y + (h - 26) / 2, 26, tc, labels[i], aw - (tlx - bx) - 18 - subw, true);
        if (subw > 0) {
            ImVec2 st = draw::text_size(20, subs[i]);
            draw::text(bx + aw - 18 - st.x, y + (h - st.y) / 2, 20, draw::MUTED, subs[i]);
        }
    }
    return y + h;
}

Rect action(float x, float y, float w, float h, Action glyph, const char *title,
            const char *sub, bool primary, bool focus, bool danger, bool disabled) {
    ImU32 bg = primary ? (disabled ? draw::PANEL2 : draw::ACCENT) : draw::PANEL2;
    if (danger && !disabled) bg = IM_COL32(150, 40, 50, 255);
    ImU32 br = focus ? draw::WHITE : (primary || danger) && !disabled ? (danger ? draw::ERR : draw::ACCENT) : draw::LINE;
    if (focus) draw::dl()->AddRectFilled(ImVec2(x - 6, y - 6), ImVec2(x + w + 6, y + h + 6), draw::FOCUS_GLOW, 18);
    draw::rect(x, y, w, h, bg, 16);
    draw::frame(x, y, w, h, br, 16, focus ? 3.0f : 1.6f);
    bool compact = sub && h <= 80;
    float gs = compact ? 40.0f : (sub ? 56.0f : 48.0f);
    draw::button(x + 26, y + (h - gs) / 2, gs, glyph);
    float tx = x + 26 + gs + 22;
    ImU32 fg = disabled ? draw::MUTED : primary ? draw::WHITE : danger ? IM_COL32(255, 220, 220, 255) : draw::TEXT;
    draw::text(tx, y + (compact ? 8 : sub ? 22 : (h - 32) / 2), compact ? 26 : sub ? 34 : 32, fg, title, true);
    if (sub) {
        ImU32 sc = primary ? IM_COL32(255, 255, 255, 210) : draw::MUTED;
        draw::text_clip(tx, y + (compact ? 43 : 68), compact ? 19 : 21, sc, sub, w - (tx - x) - 24);
    }
    return {x, y, w, h};
}

void scrim(float a = 200) {
    draw::dl()->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(4, 8, 16, (int)a));
}

void howto(float x, float y, float w, const char *title, const char *lead,
           const char *const steps[][2], int n) {
    draw::text_clip(x, y, 44, draw::TEXT, title, w, true);
    if (lead && lead[0]) draw::text_clip(x, y + 56, 29, draw::MUTED, lead, w);
    for (int i = 0; i < n; i++) {
        float ry = y + 128 + i * 86;
        draw::text_clip(x, ry, 30, draw::TEXT, steps[i][0], w, true);
        draw::text_clip(x + 40, ry + 38, 25, draw::MUTED, steps[i][1], w - 40);
    }
}

float done_block(float x, float y, float w, const char *title, const char *line,
                 const char *b1, const char *b2) {
    draw::dl()->AddCircleFilled(ImVec2(x + 42, y + 42), 42, IM_COL32(60, 207, 145, 40), 24);
    draw::check(x + 42, y + 42, 40, draw::OK, 5.0f);
    draw::text_clip(x + 100, y + 8, 36, draw::OK, title, w - 100, true);
    if (line && line[0]) draw::text_clip(x + 100, y + 54, 24, draw::MUTED, line, w - 100);
    float cy = y + 124;
    if (b1 && b1[0]) { draw::text_clip(x, cy, 24, draw::MUTED, b1, w); cy += 34; }
    if (b2 && b2[0]) { draw::text_clip(x, cy, 24, draw::MUTED, b2, w); cy += 34; }
    return cy;
}

Rect conn_strip(float x, float y, float w, float h, ImU32 dot, bool spin,
                const char *head, const char *status) {
    draw::panel(x, y, w, h);
    float cx = x + 46, cy = y + h / 2;
    draw::dl()->AddCircleFilled(ImVec2(cx, cy), 18, IM_COL32(255, 255, 255, 14), 20);
    if (spin) draw::spinner(cx, cy, 13, draw::ACCENT);
    else draw::dl()->AddCircleFilled(ImVec2(cx, cy), 8, dot, 16);
    float tx = x + 76;
    draw::text_clip(tx, y + 14, 28, draw::TEXT, head, x + w - 28 - tx, true);
    if (status && status[0]) draw::text_clip(tx, y + 48, 22, draw::MUTED, status, x + w - 28 - tx);
    return {};
}

void log_tail(float x, float y, float w, const char *lg, int rows) {
    if (!lg || !lg[0] || rows < 1) return;
    if (rows > 6) rows = 6;
    size_t L = strlen(lg);
    const char *tail = L > 1600 ? lg + L - 1600 : lg;
    char copy[1664];
    snprintf(copy, sizeof(copy), "%s", tail);
    const char *ring[6];
    int ri = 0, rc = 0;
    char *p = copy;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        if (*p) {
            ring[ri] = p;
            ri = (ri + 1) % rows;
            if (rc < rows) rc++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    int first = (ri - rc + rows) % rows;
    for (int i = 0; i < rc; i++) {
        draw::text_clip(x, y, 20, draw::MUTED, ring[(first + i) % rows], w);
        y += 24;
    }
}

void modal_close_button(float cx, float cy) {
    draw::dl()->AddCircleFilled(ImVec2(cx, cy), 22, IM_COL32(40, 52, 74, 255), 24);
    draw::dl()->AddCircle(ImVec2(cx, cy), 22, draw::LINE, 24, 1.5f);
    ImVec2 xs = draw::text_size(26, "x", true);
    draw::text(cx - xs.x / 2, cy - xs.y / 2, 26, draw::TEXT, "x", true);
}

void draw_wrapped(float x, float y, float size, ImU32 col, const char *text, float maxw, float lh, int max_lines) {
    const char *p = text;
    float cy = y;
    int lines = 0;
    while (*p && lines < max_lines) {
        while (*p == ' ') p++;
        if (!*p) break;
        char line[256]; line[0] = 0;
        const char *next = p;
        while (*next) {
            const char *ws = next;
            while (*next && *next != ' ') next++;
            size_t wl = (size_t)(next - ws);
            char cand[256];
            if (line[0]) snprintf(cand, sizeof(cand), "%s %.*s", line, (int)wl, ws);
            else snprintf(cand, sizeof(cand), "%.*s", (int)wl, ws);
            if (line[0] && draw::text_size(size, cand).x > maxw) { next = ws; break; }
            snprintf(line, sizeof(line), "%s", cand);
            if (*next == ' ') next++;
        }
        if (!line[0]) break;
        draw::text(x, cy, size, col, line);
        cy += lh;
        lines++;
        p = next;
    }
}

void modal_action_btn(const Rect &r, Action glyph, const char *label, int kind) {
    // kind 0 = normal, 1 = primary blue, 2 = danger red
    ImU32 bg = kind == 1 ? IM_COL32(40, 86, 150, 255) : kind == 2 ? IM_COL32(120, 32, 42, 255) : draw::PANEL2;
    ImU32 fr = kind == 1 ? draw::ACCENT : kind == 2 ? draw::ERR : draw::LINE;
    draw::rect(r.x, r.y, r.w, r.h, bg, 12);
    draw::frame(r.x, r.y, r.w, r.h, fr, 12, 1.5f);
    draw::button(r.x + 16, r.y + (r.h - 40) / 2, 40, glyph);
    draw::text(r.x + 70, r.y + (r.h - 23) / 2, 23, draw::TEXT, label, true);
}

// One requirements row: green check / red cross, title, up to two detail lines.
void ok_req_row(float x, float y, float w, bool ok,
                const char *title, const char *l1, const char *l2) {
    draw::rect(x, y, w, 104, draw::PANEL2, 14);
    draw::frame(x, y, w, 104, ok ? IM_COL32(60, 207, 145, 120) : IM_COL32(255, 107, 107, 150),
                14, 1.6f);
    float cx = x + 46, cy = y + 52;
    draw::dl()->AddCircleFilled(ImVec2(cx, cy), 23, ok ? draw::OK : draw::ERR, 24);
    if (ok) {
        draw::check(cx, cy, 24, draw::BG, 3.5f);
    } else {
        ImVec2 xx = draw::text_size(26, "x", true);
        draw::text(cx - xx.x / 2, cy - xx.y / 2, 26, draw::BG, "x", true);
    }
    draw::text_clip(x + 88, y + 14, 27, draw::TEXT, title, w - 108, true);
    draw::text_clip(x + 88, y + 48, 21, ok ? draw::MUTED : draw::ERR, l1, w - 108);
    if (l2 && l2[0]) draw::text_clip(x + 88, y + 76, 20, draw::MUTED, l2, w - 108);
}

struct ToolLayout {
    float sx, sw, py0, ph, lx, lw, rx, rw, ax, aw, abh, abh2, aby;
};
ToolLayout tool_layout(int step, const char *const *labels, const char *const *subs) {
    ToolLayout L{};
    L.sx = MARGIN; L.sw = W - 2 * MARGIN;
    L.py0 = stepper_n(L.sx, CONTENT_Y, L.sw, 4, labels, subs, step) + 14;
    L.ph = H - BOTTOM - L.py0 - 16;
    L.lw = 1120; L.lx = MARGIN;
    L.rx = MARGIN + L.lw + COL_GAP; L.rw = W - MARGIN - L.rx;
    L.ax = L.rx + 28; L.aw = L.rw - 56;
    L.abh = 112; L.abh2 = 76;
    L.aby = L.py0 + L.ph - 28 - L.abh;
    return L;
}

// ---------------------------------------------------------------- top / bottom
bool exfat_ui_ready() {
    const OkExfatPreflight &p = g_exfat_pf;
    return p.nssu_ok && p.exfat_status_known && !p.already_exfat &&
           p.keys_ok && p.sw1_fw_ok && p.firmware_ok && p.firmware_has_exfat &&
           p.firmware_is_23_0_1 && p.fw_folder_ok;
}

bool tab_busy() {
    if (g_tab == TAB_EXFAT) return ok_exfat_busy();
    if (g_tab == TAB_SAVE) return ok_save_busy();
    if (g_tab == TAB_BLACKLIST) return ok_blacklist_busy();
    return false;
}

void draw_top() {
    draw::wordmark(MARGIN, 24, 48);
    const char *chip_txt = nullptr;
    ImU32 dot = draw::OK;
    if (g_tab == TAB_EXFAT) {
        OkExfatPhase ph = ok_exfat_phase();
        bool ready = exfat_ui_ready();
        if (ph == OK_EXFAT_PHASE_VERIFYING || ph == OK_EXFAT_PHASE_STREAMING || ph == OK_EXFAT_PHASE_APPLYING) {
            chip_txt = "Installing"; dot = draw::ACCENT2;
        } else if (ph == OK_EXFAT_PHASE_DONE) { chip_txt = "Reboot needed"; dot = draw::ACCENT2; }
        else if (ph == OK_EXFAT_PHASE_ERROR) { chip_txt = "Failed"; dot = draw::ERR; }
        else if (g_exfat_pf.already_exfat) { chip_txt = "exFAT installed"; dot = draw::OK; }
        else if (!g_exfat_pf.exfat_status_known) { chip_txt = "Detection failed"; dot = draw::ERR; }
        else if (ready) { chip_txt = "Ready"; dot = draw::OK; }
        else { chip_txt = "Setup needed"; dot = draw::ERR; }
    } else if (g_tab == TAB_SAVE) {
        OkSavePhase ph = ok_save_phase();
        if (ph != OK_SAVE_PHASE_IDLE) {
            if (ph == OK_SAVE_PHASE_DONE) { chip_txt = "Installed"; dot = draw::OK; }
            else if (ph == OK_SAVE_PHASE_ERROR) { chip_txt = "Failed"; dot = draw::ERR; }
            else { chip_txt = "Installing"; dot = draw::ACCENT2; }
        } else if (g_save_summary.any_ready) { chip_txt = "Ready"; dot = draw::OK; }
        else if (!g_save_summary.any_save) { chip_txt = "No save yet"; dot = draw::ACCENT2; }
        else { chip_txt = "Setup needed"; dot = draw::ERR; }
    } else if (g_tab == TAB_BLACKLIST) {
        OkBlacklistPhase ph = ok_blacklist_phase();
        if (ph == OK_BLACKLIST_PHASE_BACKING_UP || ph == OK_BLACKLIST_PHASE_ERASING ||
            ph == OK_BLACKLIST_PHASE_RESTORING || ph == OK_BLACKLIST_PHASE_SCANNING) {
            chip_txt = "Working"; dot = draw::ACCENT2;
        } else if (ph == OK_BLACKLIST_PHASE_DONE) { chip_txt = "Done - reboot"; dot = draw::OK; }
        else if (ph == OK_BLACKLIST_PHASE_ERROR) { chip_txt = "Failed"; dot = draw::ERR; }
        else if (g_bl_st.bcat_save_found) {
            chip_txt = g_bl_st.blacklist_erased ? "Erased - reboot" : "Ready";
            dot = g_bl_st.blacklist_erased ? draw::ACCENT2 : draw::OK;
        } else { chip_txt = "Unavailable"; dot = draw::ERR; }
    }
    if (g_tab != TAB_HOME && chip_txt) {
        float cw = draw::text_size(22, chip_txt, true).x + 50;
        draw::pill(W - MARGIN - cw, 34, chip_txt, dot);
    }
}

void draw_bottom(const Hint *hints, int n, bool allow_b) {
    draw::rect(0, H - BOTTOM, W, BOTTOM, draw::PANEL, 0);
    draw::rect(0, H - BOTTOM, W, 1.5f, draw::LINE, 0);
    float x = MARGIN;
    float y = H - BOTTOM + (BOTTOM - 44) / 2 - 2;
    Hint list[8];
    int m = 0;
    for (int i = 0; i < n && m < 7; i++) {
        if (hints[i].a == ACT_L1 || hints[i].a == ACT_R1 || hints[i].a == ACT_NONE) continue;
        if (!hints[i].text || !hints[i].text[0]) continue;
        list[m++] = hints[i];
    }
    if (allow_b && m < 8) list[m++] = Hint{ACT_CIRCLE, "Return to Menu"};
    for (int i = 0; i < m; i++) x += draw::hint(x, y, list[i].a, list[i].text);
    if (allow_b) {
        x += 18;
        x += draw::button(x, y, 40, ACT_L1) + 4;
        x += draw::button(x, y, 40, ACT_R1) + 10;
        draw::text(x, y + (40 - 30) / 2 - 1, 30, draw::MUTED, "Switch tool");
    }
    const char *exit_txt = "Hold + to exit";
    float ew = draw::text_size(30, exit_txt).x;
    float ex = W - MARGIN - ew;
    draw::text(ex, H - BOTTOM + (BOTTOM - 30) / 2 - 1, 30, draw::MUTED, exit_txt);
    const char *mlbl = "Menu";
    float mlw = draw::text_size(30, mlbl).x;
    float menux = ex - 44 - mlw;
    draw::text(menux, y + (40 - 30) / 2 - 1, 30, draw::MUTED, mlbl);
    float pillw = 42, pillx = menux - 12 - pillw;
    draw::rect(pillx, y, pillw, 40, IM_COL32(206, 216, 232, 255), 13);
    ImVec2 ms = draw::text_size(30, "-", true);
    draw::dl()->AddText(platform::font_bold, 30, ImVec2(pillx + (pillw - ms.x) / 2, y + (40 - ms.y) / 2 - 2), IM_COL32(16, 24, 40, 255), "-");
}

void draw_toast() {
    if (!g_toast[0] || ticks_ms() >= g_toast_until) return;
    ImVec2 ts = draw::text_size(28, g_toast, true);
    float w = ts.x + 56, h = 64;
    float x = (W - w) / 2, y = TOP + 12;
    draw::rect(x, y, w, h, draw::PANEL2, 14);
    draw::frame(x, y, w, h, draw::ACCENT, 14, 2);
    draw::text(x + 28, y + (h - ts.y) / 2, 28, draw::TEXT, g_toast, true);
}

// ---------------------------------------------------------------- cache sync
void cache_exfat() {
    ok_exfat_preflight(&g_exfat_pf);
    int n = ok_exfat_fw_count();
    g_exfat_sel = ok_exfat_fw_selected();
    if (g_exfat_sel >= n) g_exfat_sel = n > 0 ? n - 1 : 0;
    if (g_exfat_sel < 0) g_exfat_sel = 0;
}
void cache_save() {
    ok_save_preflight(&g_save_pf);
    ok_save_summary(&g_save_summary);
    int n = ok_save_game_count();
    g_save_game_sel = ok_save_game_selected();
    if (g_save_game_sel >= n) g_save_game_sel = n > 0 ? n - 1 : 0;
    if (g_save_game_sel < 0) g_save_game_sel = 0;
    int np = ok_save_package_count(g_save_game_sel);
    g_save_pkg_sel = ok_save_package_selected();
    if (g_save_pkg_sel >= np) g_save_pkg_sel = np > 0 ? np - 1 : 0;
    if (g_save_pkg_sel < 0) g_save_pkg_sel = 0;
    int nt = ok_save_target_count();
    g_save_target_sel = ok_save_target_selected();
    if (g_save_target_sel >= nt) g_save_target_sel = nt > 0 ? nt - 1 : 0;
    if (g_save_target_sel < 0) g_save_target_sel = 0;
}
void cache_blacklist() {
    OkBlacklistStatus st{};
    if (ok_blacklist_status(&st)) g_bl_st = st;
    int rc = ok_blacklist_record_count();
    if (g_bl_sel >= rc) g_bl_sel = rc > 0 ? rc - 1 : 0;
    if (g_bl_sel < 0) g_bl_sel = 0;
}

void rescan_all() {
    if (ok_exfat_phase() == OK_EXFAT_PHASE_IDLE) ok_exfat_refresh();
    if (ok_save_phase() == OK_SAVE_PHASE_IDLE) ok_save_refresh();
    if (ok_blacklist_phase() == OK_BLACKLIST_PHASE_IDLE) ok_blacklist_refresh();
    cache_exfat();
    cache_save();
    cache_blacklist();
}

void sync_phases() {
    OkExfatPhase ep = ok_exfat_phase();
    if (ep != g_prev_exfat) {
        if (ep == OK_EXFAT_PHASE_DONE || ep == OK_EXFAT_PHASE_ERROR || ep == OK_EXFAT_PHASE_IDLE) cache_exfat();
        g_prev_exfat = ep;
    }
    OkSavePhase sp = ok_save_phase();
    if (sp != g_prev_save) {
        if (sp == OK_SAVE_PHASE_DONE || sp == OK_SAVE_PHASE_ERROR || sp == OK_SAVE_PHASE_IDLE) cache_save();
        g_prev_save = sp;
    }
    OkBlacklistPhase bp = ok_blacklist_phase();
    if (bp != g_prev_bl) {
        if (bp == OK_BLACKLIST_PHASE_DONE || bp == OK_BLACKLIST_PHASE_ERROR || bp == OK_BLACKLIST_PHASE_IDLE) cache_blacklist();
        g_prev_bl = bp;
    }
}

// ---------------------------------------------------------------- menu + docs
enum { MI_RESCAN = 0, MI_HELP, MI_ABOUT, MI_COUNT };

void menu_activate(int item) {
    switch (item) {
        case MI_RESCAN: rescan_all(); set_toast("Re-scanned SD card and services"); break;
        case MI_HELP: g_menu = MENU_HELP; g_help_sel = 0; break;
        case MI_ABOUT:
            g_help_sel = ABOUT_DOC_INDEX;
            help_open_doc(ABOUT_DOC_INDEX);
            g_menu = MENU_DOC;
            break;
    }
}

void menu_input(Input &in) {
    if (g_menu == MENU_ROOT) {
        if (in.up) g_menu_sel = (g_menu_sel + MI_COUNT - 1) % MI_COUNT;
        if (in.down) g_menu_sel = (g_menu_sel + 1) % MI_COUNT;
        if (in.a) menu_activate(g_menu_sel);
        if (in.b) g_menu = MENU_NONE;
        if (in.touch) {
            for (int i = 0; i < g_menu_item_count; i++)
                if (g_menu_item_rects[i].hit(in.tx, in.ty)) { g_menu_sel = i; menu_activate(i); break; }
        }
    } else if (g_menu == MENU_HELP) {
        if (in.up) g_help_sel = (g_help_sel + HELP_DOC_COUNT - 1) % HELP_DOC_COUNT;
        if (in.down) g_help_sel = (g_help_sel + 1) % HELP_DOC_COUNT;
        if (in.a) { help_open_doc(g_help_sel); g_menu = MENU_DOC; }
        if (in.b) g_menu = MENU_ROOT;
        if (in.touch) {
            for (int i = 0; i < g_menu_item_count; i++)
                if (g_menu_item_rects[i].hit(in.tx, in.ty)) { g_help_sel = i; help_open_doc(i); g_menu = MENU_DOC; break; }
        }
    } else if (g_menu == MENU_DOC) {
        if (in.up) g_doc_scroll -= 3;
        if (in.down) g_doc_scroll += 3;
        if (g_doc_scroll < 0) g_doc_scroll = 0;
        if (in.b) g_menu = (g_help_sel == ABOUT_DOC_INDEX) ? MENU_ROOT : MENU_HELP;
    }
}

void draw_menu() {
    draw::rect(0, 0, W, H, IM_COL32(0, 0, 0, 180), 0);
    bool doc = (g_menu == MENU_DOC);
    float mw = doc ? (float)DOC_PANEL_W : 820, mh = doc ? (float)DOC_PANEL_H : 620;
    float mx = (W - mw) / 2, my = (H - mh) / 2;
    draw::panel(mx, my, mw, mh);
    g_menu_item_count = 0;

    if (g_menu == MENU_ROOT) {
        draw::text(mx + 40, my + 32, 42, draw::TEXT, "OunceKnife", true);
        struct Row { const char *label; const char *value; const char *hint; };
        const Row rows[MI_COUNT] = {
            {"Rescan SD card", "", "Re-read the exfat/ and Save/ folders, installed saves and blacklist state."},
            {"Help", "", "Step-by-step guides embedded in the app."},
            {"About OunceKnife", "", "What this app is and who it's for."},
        };
        float ry = my + 108, rh = 84, rg = 12;
        for (int i = 0; i < MI_COUNT; i++) {
            g_menu_item_rects[g_menu_item_count++] = {mx + 40, ry, mw - 80, rh};
            bool on = i == g_menu_sel;
            draw::rect(mx + 40, ry, mw - 80, rh, on ? IM_COL32(33, 45, 72, 255) : draw::PANEL2, 14);
            draw::frame(mx + 40, ry, mw - 80, rh, on ? draw::ACCENT : draw::LINE, 14, on ? 2.0f : 1.2f);
            draw::text(mx + 68, ry + (rh - 32) / 2, 30, on ? draw::WHITE : draw::TEXT, rows[i].label, true);
            draw::text(mx + mw - 68 - 14, ry + (rh - 28) / 2, 28, on ? draw::ACCENT : draw::MUTED, ">", true);
            ry += rh + rg;
        }
        draw::text(mx + 40, my + mh - 64, 22, draw::MUTED, rows[g_menu_sel].hint, true);
    } else if (g_menu == MENU_HELP) {
        draw::text(mx + 40, my + 32, 40, draw::TEXT, "Help", true);
        draw::text(mx + 40, my + 84, 22, draw::MUTED, "Pick a guide:", true);
        static const char *HELP_DESCS[3] = {
            "Install the exFAT driver offline from SD (23.0.1).",
            "Install a save package by title ID or savedata.txt into an existing save.",
            "View, back up and erase blacklist.json (reboot afterwards).",
        };
        float ry = my + 140, rh = 96, rg = 14;
        for (int i = 0; i < HELP_DOC_COUNT; i++) {
            g_menu_item_rects[g_menu_item_count++] = {mx + 40, ry, mw - 80, rh};
            bool on = (i == g_help_sel);
            draw::rect(mx + 40, ry, mw - 80, rh, on ? IM_COL32(33, 45, 72, 255) : draw::PANEL2, 14);
            draw::frame(mx + 40, ry, mw - 80, rh, on ? draw::ACCENT : draw::LINE, 14, on ? 2.0f : 1.2f);
            draw::text(mx + 68, ry + 18, 28, on ? draw::WHITE : draw::TEXT, HELP_TITLES[i], true);
            draw::text(mx + 68, ry + 54, 21, draw::MUTED, HELP_DESCS[i], true);
            draw::text(mx + mw - 68 - 14, ry + (rh - 28) / 2, 28, on ? draw::ACCENT : draw::MUTED, ">", true);
            ry += rh + rg;
        }
    } else if (g_menu == MENU_DOC) {
        draw::text(mx + 40, my + 26, 32, draw::ACCENT2, HELP_TITLES[g_help_sel], true);
        draw::rect(mx + 40, my + 70, mw - 80, 2, draw::LINE, 0);
        float top = my + 90, bottom = my + mh - 44;
        if (g_doc_scroll < 0) g_doc_scroll = 0;
        {
            float budget = bottom - top, used = 0; int ms = 0;
            for (int j = g_doc_count - 1; j >= 0; j--) {
                int k = g_doc_kind[j];
                float size; bool bold; ImU32 col; doc_style(k, &size, &bold, &col);
                float pad = (k == DK_H1) ? 16 : (k == DK_H2 || k == DK_H3) ? 12 : 0;
                float a = (k == DK_BLANK) ? 14 : (k == DK_RULE) ? 24 : size * 1.34f;
                used += pad + a;
                if (used > budget) { ms = j + 1; break; }
                ms = j;
            }
            if (g_doc_scroll > ms) g_doc_scroll = ms;
        }
        float y = top;
        int i = g_doc_scroll, last = g_doc_scroll;
        for (; i < g_doc_count; i++) {
            int kind = g_doc_kind[i];
            float size; bool bold; ImU32 col; doc_style(kind, &size, &bold, &col);
            float pad = (kind == DK_H1) ? 16 : (kind == DK_H2 || kind == DK_H3) ? 12 : 0;
            float adv = (kind == DK_BLANK) ? 14 : (kind == DK_RULE) ? 24 : size * 1.34f;
            if (y + pad + adv > bottom) break;
            y += pad;
            float tx = mx + 40 + g_doc_x[i];
            if (kind == DK_RULE) {
                draw::rect(mx + 56, y + 9, mw - 112, 2, draw::LINE, 0);
            } else if (kind != DK_BLANK) {
                if (g_doc_mark[i] == 1)
                    draw::rect(tx - 22, y + size * 0.4f, 8, 8, draw::ACCENT, 4);
                else if (g_doc_mark[i] == 2)
                    draw::rect(mx + 40 + g_doc_x[i] - 16, y + 2, 4, adv - 6, draw::GOLD, 2);
                draw::text(tx, y, size, col, g_doc_lines[i], bold);
            }
            y += adv;
            last = i;
        }
        if (g_doc_count > 1) {
            float tkx = mx + mw - 26, tky = top, tkh = bottom - top;
            draw::rect(tkx, tky, 4, tkh, draw::LINE, 2);
            float frac = (float)(last - g_doc_scroll + 1) / (float)g_doc_count;
            if (frac > 1) frac = 1;
            float th = tkh * frac; if (th < 24) th = 24;
            float ty = tky + tkh * ((float)g_doc_scroll / (float)g_doc_count);
            if (ty + th > tky + tkh) ty = tky + tkh - th;
            draw::rect(tkx, ty, 4, th, draw::ACCENT, 2);
        }
        char pg[64];
        snprintf(pg, sizeof(pg), "%d-%d / %d", g_doc_scroll + 1, last + 1, g_doc_count > 0 ? g_doc_count : 1);
        draw::text(mx + mw - 64 - draw::text_size(20, pg).x, my + mh - 34, 20, draw::MUTED, pg);
    }

    if (g_menu == MENU_ROOT) {
        Hint hints[] = {{ACT_UP, "Move"}, {ACT_CROSS, "Open"}, {ACT_CIRCLE, "Close"}};
        draw_bottom(hints, 3, false);
    } else if (g_menu == MENU_HELP) {
        Hint hints[] = {{ACT_UP, "Move"}, {ACT_CROSS, "Open"}, {ACT_CIRCLE, "Back"}};
        draw_bottom(hints, 3, false);
    } else if (g_menu == MENU_DOC) {
        const char *back = (g_help_sel == ABOUT_DOC_INDEX) ? "Back to menu" : "Back to help";
        Hint hints[] = {{ACT_UP, "Scroll"}, {ACT_CIRCLE, back}};
        draw_bottom(hints, 2, false);
    }
}

// ---------------------------------------------------------------- home
void draw_home() {
    float x = MARGIN, w = W - 2 * MARGIN, y = CONTENT_Y;
    draw::text(x, y, 44, draw::TEXT, "Choose a tool", true);
    draw::text(x, y + 54, 24, draw::MUTED,
               "Jailbreak toolbox for Nintendo Switch 2 homebrew - v" OK_APP_VERSION, true);

    struct HCard { const char *title; const char *sub; ImU32 accent; int glyph; };
    static const HCard cards[3] = {
        {"Install exFAT Driver", "Offline exFAT activation for Switch 2",
         IM_COL32(217, 182, 94, 255), 0},
        {"Install Exploit Savefile", "Restore save packages with exploits",
         IM_COL32(196, 166, 255, 255), 1},
        {"Blacklist Tool", "View, back up and erase blacklist.json",
         IM_COL32(150, 220, 255, 255), 2},
    };
    auto dim = [](ImU32 c, int a) -> ImU32 { return (c & 0x00FFFFFFu) | ((unsigned)a << 24); };
    ImDrawList *dl = draw::dl();

    auto card_glyph = [&](int kind, float cx, float cy, ImU32 ink, ImU32 cut) {
        if (kind == 0) {
            // drive: rounded body + slot + LED
            dl->AddRectFilled(ImVec2(cx - 26, cy - 18), ImVec2(cx + 26, cy + 18), ink, 6);
            dl->AddRectFilled(ImVec2(cx - 16, cy - 10), ImVec2(cx + 2, cy - 4), cut, 2);
            dl->AddCircleFilled(ImVec2(cx + 14, cy - 7), 4, cut, 12);
            dl->AddRectFilled(ImVec2(cx - 16, cy + 4), ImVec2(cx + 16, cy + 8), cut, 2);
        } else if (kind == 1) {
            // memory card / save: card with notch + down arrow
            dl->AddRectFilled(ImVec2(cx - 20, cy - 24), ImVec2(cx + 20, cy + 24), ink, 5);
            dl->AddTriangleFilled(ImVec2(cx + 4, cy - 24), ImVec2(cx + 20, cy - 24), ImVec2(cx + 20, cy - 8), cut);
            dl->AddRectFilled(ImVec2(cx - 12, cy - 15), ImVec2(cx + 2, cy - 7), cut, 2);
            dl->AddRectFilled(ImVec2(cx - 4, cy + 2), ImVec2(cx + 4, cy + 12), cut, 1);
            dl->AddTriangleFilled(ImVec2(cx - 10, cy + 10), ImVec2(cx + 10, cy + 10), ImVec2(cx, cy + 20), cut);
        } else {
            // document with slash
            dl->AddRectFilled(ImVec2(cx - 16, cy - 24), ImVec2(cx + 16, cy + 24), ink, 5);
            dl->AddRectFilled(ImVec2(cx - 9, cy - 14), ImVec2(cx + 9, cy - 10), cut, 2);
            dl->AddRectFilled(ImVec2(cx - 9, cy - 4), ImVec2(cx + 9, cy + 0), cut, 2);
            dl->AddLine(ImVec2(cx - 18, cy + 18), ImVec2(cx + 18, cy - 18), cut, 5.0f);
        }
    };

    // readiness per card (from cached backend state)
    bool ex_ready = exfat_ui_ready();
    const char *stat_txt[3];
    ImU32 stat_col[3];
    if (ok_exfat_phase() != OK_EXFAT_PHASE_IDLE) {
        stat_txt[0] = ok_exfat_phase() == OK_EXFAT_PHASE_DONE ? "Installed - reboot" : "Installing";
        stat_col[0] = draw::OK;
    } else if (g_exfat_pf.already_exfat) { stat_txt[0] = "exFAT installed"; stat_col[0] = draw::OK; }
    else if (!g_exfat_pf.exfat_status_known) { stat_txt[0] = "Detection failed"; stat_col[0] = draw::ERR; }
    else if (ex_ready) { stat_txt[0] = "Ready"; stat_col[0] = draw::OK; }
    else { stat_txt[0] = "Setup needed"; stat_col[0] = draw::ERR; }

    if (ok_save_phase() != OK_SAVE_PHASE_IDLE) {
        stat_txt[1] = ok_save_phase() == OK_SAVE_PHASE_SCANNING ||
                      ok_save_phase() == OK_SAVE_PHASE_BACKING_UP ||
                      ok_save_phase() == OK_SAVE_PHASE_WRITING ||
                      ok_save_phase() == OK_SAVE_PHASE_VERIFYING ? "Installing" : "Installed";
        stat_col[1] = ok_save_phase() == OK_SAVE_PHASE_ERROR ? draw::ERR : draw::OK;
    } else if (g_save_summary.any_ready) { stat_txt[1] = "Ready"; stat_col[1] = draw::OK; }
    else if (!g_save_summary.any_save) { stat_txt[1] = "No save yet"; stat_col[1] = draw::ACCENT2; }
    else { stat_txt[1] = "Setup needed"; stat_col[1] = draw::ERR; }

    if (ok_blacklist_phase() != OK_BLACKLIST_PHASE_IDLE) {
        stat_txt[2] = ok_blacklist_phase() == OK_BLACKLIST_PHASE_DONE ? "Done - reboot" : "Working";
        stat_col[2] = ok_blacklist_phase() == OK_BLACKLIST_PHASE_ERROR ? draw::ERR : draw::OK;
    } else if (g_bl_st.bcat_save_found) {
        stat_txt[2] = g_bl_st.blacklist_erased ? "Erased - reboot" : "Ready";
        stat_col[2] = g_bl_st.blacklist_erased ? draw::ACCENT2 : draw::OK;
    } else { stat_txt[2] = "Unavailable"; stat_col[2] = draw::ERR; }

    float gy = y + 112, gap = 24, cw = (w - 2 * gap) / 3, ch = 436;
    for (int i = 0; i < 3; i++) {
        const HCard &c = cards[i];
        Rect r{x + i * (cw + gap), gy, cw, ch};
        g_home_rects[i] = r;
        bool on = (g_home_sel == i);
        draw::rect(r.x, r.y, r.w, r.h, on ? IM_COL32(33, 45, 72, 255) : draw::PANEL2, 18);
        draw::frame(r.x, r.y, r.w, r.h, on ? c.accent : draw::LINE, 18, on ? 2.6f : 1.2f);
        dl->AddRectFilled(ImVec2(r.x + 2, r.y + 20), ImVec2(r.x + 6, r.y + ch - 20),
                          dim(c.accent, on ? 255 : 150), 2);
        float it = 96, ix = r.x + 32, iy = r.y + 40;
        if (c.glyph == 0) {
            gfx::blit_rgba(ix, iy, it, it, (const gfx::Color *)ok_logo_exfat,
                           OK_LOGO_EXFAT_DIM, OK_LOGO_EXFAT_DIM);
        } else {
            draw::rect(ix, iy, it, it, c.accent, 20);
            card_glyph(c.glyph, ix + it / 2, iy + it / 2, draw::BG, c.accent);
        }
        draw::text_clip(r.x + 32, r.y + 170, 34, draw::TEXT, c.title, r.w - 64, true);
        draw::text_clip(r.x + 32, r.y + 216, 24, draw::MUTED, c.sub, r.w - 64);
        float dvy = r.y + ch - 92;
        dl->AddLine(ImVec2(r.x + 32, dvy), ImVec2(r.x + r.w - 32, dvy), draw::LINE, 1.5f);
        float fy = r.y + ch - 64;
        dl->AddCircleFilled(ImVec2(r.x + 32 + 7, fy + 14), 7, stat_col[i], 20);
        draw::text_clip(r.x + 32 + 26, fy + 2, 22, draw::TEXT, stat_txt[i], 300, true);
        const char *open = "Open";
        float ow = draw::text_size(24, open, true).x;
        float chv = draw::text_size(24, ">", true).x;
        float ox = r.x + r.w - 32 - ow - 10 - chv;
        ImU32 oc = on ? c.accent : dim(c.accent, 170);
        draw::text(ox, fy + 2, 24, oc, open, true);
        draw::text(ox + ow + 10, fy + 2, 24, oc, ">", true);
    }
    Hint hints[] = {{ACT_UP, "Move"}, {ACT_CROSS, "Open"}, {ACT_L1, ""}, {ACT_R1, ""}};
    draw_bottom(hints, 4, false);
}

// ---------------------------------------------------------------- exFAT screen
void draw_exfat() {
    static const char *labels[4] = {"Firmware", "Keys", "Install", "Done"};
    char sub1[24] = {0}, sub3[24] = {0};
    int fw_n = ok_exfat_fw_count();
    if (fw_n > 0) snprintf(sub1, sizeof(sub1), "%d found", fw_n);
    OkExfatPhase ph = ok_exfat_phase();
    unsigned long long bytes = ok_exfat_bytes();
    unsigned long long total = ok_exfat_total_bytes();
    int pct = total > 0 ? (int)((100.0 * (double)bytes) / (double)total) : 0;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (ph == OK_EXFAT_PHASE_STREAMING || ph == OK_EXFAT_PHASE_APPLYING) {
        char p[12];
        if (total > 0) { snprintf(p, sizeof(p), "%d%%", pct); snprintf(sub3, sizeof(sub3), "%s", p); }
    }
    const char *subs[4] = {sub1, nullptr, sub3, nullptr};
    int step = 1;
    if (ph == OK_EXFAT_PHASE_VERIFYING) step = 2;
    else if (ph == OK_EXFAT_PHASE_STREAMING || ph == OK_EXFAT_PHASE_APPLYING) step = 3;
    else if (ph == OK_EXFAT_PHASE_DONE) step = 4;

    ToolLayout L = tool_layout(step, labels, subs);
    for (int i = 0; i < 16; i++) g_exfat_fw_rects[i] = Rect{};
    for (int i = 0; i < 2; i++) g_exfat_act_rects[i] = Rect{};
    draw::panel(L.lx, L.py0, L.lw, L.ph);
    draw::panel(L.rx, L.py0, L.rw, L.ph);

    bool ready = exfat_ui_ready();

    // LEFT
    if (ph == OK_EXFAT_PHASE_IDLE) {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, "REQUIREMENTS", true);
        char l1[192], l2[192];
        bool keys = g_exfat_pf.keys_ok;
        snprintf(l1, sizeof(l1), "%s", keys ? "Found (prod.keys or key shortcut)" : "Missing from exfat/");
        snprintf(l2, sizeof(l2), "%s", keys ? "Read in RAM during verification." :
                 "Place your Switch 1 prod.keys at sdmc:/switch/OunceKnife/exfat/SW1 ProdKeys/prod.keys");
        ok_req_row(L.lx + 16, L.py0 + 64, L.lw - 32, keys, "prod.keys", l1, l2);

        bool sw1 = g_exfat_pf.sw1_fw_ok;
        snprintf(l1, sizeof(l1), "%s", sw1 ? "Unpacked Switch 1 firmware OK" : "Missing SW1FW/ (or key shortcut)");
        snprintf(l2, sizeof(l2), "%s", sw1 ? "The ns program NCA is found recursively." :
                 "Copy the unpacked Switch 1 firmware to sdmc:/switch/OunceKnife/exfat/SW1FW/");
        ok_req_row(L.lx + 16, L.py0 + 176, L.lw - 32, sw1, "Switch 1 firmware", l1, l2);

        bool fw = g_exfat_pf.fw_folder_ok && g_exfat_pf.firmware_ok && g_exfat_pf.firmware_has_exfat;
        if (fw) {
            snprintf(l1, sizeof(l1), "%s - SystemUpdate + exFAT BIP", g_exfat_pf.firmware_name);
            snprintf(l2, sizeof(l2), "%s",
                     g_exfat_pf.firmware_is_23_0_1 ? "23.0.1 firmware detected." : "Firmware detected (expects 23.0.1).");
        } else if (g_exfat_pf.fw_folder_ok) {
            snprintf(l1, sizeof(l1), "%s - incomplete or no exFAT BIP", g_exfat_pf.firmware_name);
            snprintf(l2, sizeof(l2), "%s", "Copy the complete Switch 2 23.0.1 update into the folder.");
        } else {
            snprintf(l1, sizeof(l1), "%s", "No firmware folder found");
            snprintf(l2, sizeof(l2), "%s", "Copy 23.0.1 to sdmc:/switch/OunceKnife/exfat/SW2FW/<anything>/");
        }
        ok_req_row(L.lx + 16, L.py0 + 288, L.lw - 32, fw, "Switch 2 exFAT firmware (23.0.1)", l1, l2);

        bool nssu = g_exfat_pf.nssu_ok;
        snprintf(l1, sizeof(l1), "%s", nssu ? "ns:su available" : "ns:su unavailable");
        snprintf(l2, sizeof(l2), "%s", nssu ? "The console's own updater flashes the driver." :
                 "Launch OunceKnife from the Switch 2 kaiHEN homebrew environment.");
        ok_req_row(L.lx + 16, L.py0 + 400, L.lw - 32, nssu, "SystemUpdate service", l1, l2);

        bool exfat_absent = g_exfat_pf.exfat_status_known && !g_exfat_pf.already_exfat;
        if (g_exfat_pf.already_exfat) {
            snprintf(l1, sizeof(l1), "%s", "Already installed on this console");
            snprintf(l2, sizeof(l2), "%s", "Installer disabled - nothing to flash.");
        } else if (!g_exfat_pf.exfat_status_known) {
            snprintf(l1, sizeof(l1), "%s", "Could not verify exFAT state");
            snprintf(l2, sizeof(l2), "%s", "ns:delivery info / NCM query failed; installer disabled.");
        } else {
            snprintf(l1, sizeof(l1), "%s", "Not installed - ready to install");
            snprintf(l2, sizeof(l2), "%s", "Checked via ns:delivery info and NCM BootImagePackage.");
        }
        ok_req_row(L.lx + 16, L.py0 + 512, L.lw - 32, exfat_absent, "exFAT driver state", l1, l2);

        draw::text(L.lx + 28, L.py0 + L.ph - 44, 22, draw::MUTED,
                   "Re-scanned when you open this tool or press X.", true);
    } else if (ph == OK_EXFAT_PHASE_VERIFYING) {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, "VERIFYING FIRMWARE", true);
        draw::spinner(L.lx + L.lw - 44, L.py0 + 38, 14, draw::ACCENT);
        unsigned int done = 0, vtot = 0;
        unsigned long long vby = 0, vtotb = 0;
        ok_exfat_verify_progress(&done, &vtot, &vby, &vtotb);
        float by = L.py0 + 96;
        draw::text(L.lx + 28, by, 34, draw::TEXT, "Checking every NCA on the SD card", true);
        draw::text(L.lx + 28, by + 46, 24, draw::MUTED,
                   "SHA-256 of the firmware, then the Switch 1 key extraction.");
        float bx = L.lx + 28, bw = L.lw - 56;
        draw::rect(bx, by + 110, bw, 24, draw::PANEL2, 12);
        float frac = vtot > 0 ? (float)done / (float)vtot : 0;
        if (frac > 1) frac = 1;
        if (frac > 0) draw::rect(bx, by + 110, bw * frac, 24, draw::ACCENT, 12);
        char line[128];
        if (vtot > 0) {
            snprintf(line, sizeof(line), "%u / %u NCAs - %.1f / %.1f MB",
                     done, vtot, (double)vby / (1024.0 * 1024.0), (double)vtotb / (1024.0 * 1024.0));
        } else snprintf(line, sizeof(line), "Reading the firmware folder...");
        draw::text(L.lx + 28, by + 146, 26, draw::TEXT, line);
        draw::text_clip(L.lx + 28, by + 186, 23, draw::MUTED, ok_exfat_status(), L.lw - 56);
        log_tail(L.lx + 28, L.py0 + L.ph - 150, L.lw - 56, ok_exfat_log(), 5);
    } else {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, "FIRMWARE", true);
        draw::text_clip(L.lx + 28, L.py0 + 62, 40, draw::TEXT,
                        g_exfat_pf.firmware_name[0] ? g_exfat_pf.firmware_name : "Switch 2 exFAT firmware", L.lw - 56, true);
        draw::text_clip(L.lx + 28, L.py0 + 112, 24, draw::MUTED,
                        "Switch 2 23.0.1 - exFAT BootImagePackage (offline loopback)", L.lw - 56);
        draw::dl()->AddLine(ImVec2(L.lx + 28, L.py0 + 156), ImVec2(L.lx + L.lw - 28, L.py0 + 156), draw::LINE, 1.5f);
        float y = L.py0 + 180;
        if (ph == OK_EXFAT_PHASE_STREAMING || ph == OK_EXFAT_PHASE_APPLYING) {
            draw::text(L.lx + 28, y, 22, draw::MUTED, "LOCAL UPDATE", true);
            y += 38;
            draw::dl()->AddCircleFilled(ImVec2(L.lx + 38, y + 14), 8,
                                        ok_exfat_client_connected() ? draw::OK : draw::MUTED, 16);
            draw::text(L.lx + 58, y, 30, draw::TEXT,
                       ph == OK_EXFAT_PHASE_APPLYING ? "Flashing the exFAT driver"
                       : ok_exfat_client_connected() ? "Serving the firmware (loopback)" : "Waiting for ns:su...",
                       true);
            y += 48;
            char l4[192], l2[32], l3[32];
            format_size((long long)bytes, l2, sizeof(l2));
            format_size((long long)(total ? total : bytes), l3, sizeof(l3));
            snprintf(l4, sizeof(l4), "%s / %s   -   %u metas, %u NCAs",
                     l2, l3, ok_exfat_meta_served(), ok_exfat_content_served());
            draw::text(L.lx + 28, y, 24, draw::TEXT, l4);
            y += 46;
            if (total > 0) {
                draw::rect(L.lx + 28, y, L.lw - 56, 24, draw::PANEL2, 12);
                if (pct > 0) draw::rect(L.lx + 28, y, (L.lw - 56) * (pct / 100.0f), 24, draw::OK, 12);
                y += 44;
            }
            draw::text_clip(L.lx + 28, y, 23, draw::MUTED, ok_exfat_status(), L.lw - 56);
        }
        if (ph == OK_EXFAT_PHASE_DONE) {
            done_block(L.lx + 28, y, L.lw - 56, "exFAT driver installed",
                       "Reboot the Switch 2 to enable exFAT.",
                       "Do not remove power while the console restarts.", nullptr);
            y += 170;
        }
        if (ph == OK_EXFAT_PHASE_ERROR) {
            draw::rect(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.lx + 48, y + 14, 28, draw::ERR, "Install failed", true);
            draw::text_clip(L.lx + 48, y + 54, 22, draw::MUTED, ok_exfat_status(), L.lw - 100);
        }
        log_tail(L.lx + 28, L.py0 + L.ph - 132, L.lw - 56, ok_exfat_log(), 5);
    }

    // RIGHT
    if (ph == OK_EXFAT_PHASE_IDLE) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, fw_n > 0 ? "FIRMWARE FOLDER" : "WHERE THE FILES GO", true);
        if (fw_n == 0) {
            static const char *const steps[3][2] = {
                {"1  Firmware", "exfat/SW2FW/<anything>/"},
                {"2  Switch 1", "exfat/SW1FW/ (unpacked)"},
                {"3  Keys", "exfat/SW1 ProdKeys/prod.keys"},
            };
            howto(L.ax, L.py0 + 62, L.aw, "Copy three things", nullptr, steps, 3);
            Hint hints[] = {{ACT_TRIANGLE, "Rescan"}};
            draw_bottom(hints, 1, true);
        } else {
            const float rtop = 64, rh = 82, rg = 10;
            for (int i = 0; i < fw_n && i < 16; i++) {
                Rect r{L.ax, L.py0 + rtop + i * (rh + rg), L.aw, rh};
                if (r.y + rh > L.aby - 16) break;
                g_exfat_fw_rects[i] = r;
                bool sel = i == g_exfat_sel;
                draw::rect(r.x, r.y, r.w, r.h, sel ? draw::SEL : draw::PANEL2, 12);
                draw::frame(r.x, r.y, r.w, r.h, sel ? draw::ACCENT : draw::LINE, 12, sel ? 2.4f : 1.2f);
                draw::text_clip(r.x + 20, r.y + 14, 28, draw::TEXT, ok_exfat_fw_name(i), r.w - 150, true);
                draw::text_clip(r.x + 20, r.y + 50, 20, draw::MUTED,
                                i == g_exfat_sel ? "Selected firmware folder" : "Switch 2 23.0.1 firmware folder",
                                r.w - 40);
                ImVec2 st = draw::text_size(18, sel ? "SELECTED" : "PICK", true);
                float bw = st.x + 22;
                draw::rect(r.x + r.w - 16 - bw, r.y + (r.h - 28) / 2, bw, 28,
                           sel ? IM_COL32(47, 140, 255, 40) : IM_COL32(60, 207, 145, 26), 8);
                draw::text(r.x + r.w - 16 - bw + 11, r.y + (r.h - st.y) / 2, 18,
                           sel ? draw::ACCENT : draw::OK, sel ? "SELECTED" : "PICK", true);
            }
            float warn_y = L.aby;
            if (g_exfat_pf.already_exfat) {
                draw::rect(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 196, 64, 22), 12);
                draw::frame(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 196, 64, 120), 12, 1.3f);
                draw::text(L.ax + 16, L.aby - 76, 25, draw::GOLD, "exFAT driver is already installed", true);
                draw::text_clip(L.ax + 16, L.aby - 44, 20, draw::MUTED,
                                "Installer disabled - nothing to flash.", L.aw - 32);
            } else if (!g_exfat_pf.exfat_status_known) {
                draw::rect(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 107, 107, 22), 12);
                draw::frame(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 107, 107, 120), 12, 1.3f);
                draw::text(L.ax + 16, L.aby - 76, 25, draw::ERR, "Cannot verify exFAT state", true);
                draw::text_clip(L.ax + 16, L.aby - 44, 20, draw::MUTED,
                                "Installer disabled until absence can be confirmed.", L.aw - 32);
            } else if (!ready) {
                draw::rect(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 107, 107, 22), 12);
                draw::frame(L.ax, L.aby - 88, L.aw, 72, IM_COL32(255, 107, 107, 120), 12, 1.3f);
                draw::text(L.ax + 16, L.aby - 76, 25, draw::ERR, "This tool cannot run yet", true);
                draw::text_clip(L.ax + 16, L.aby - 44, 20, draw::MUTED,
                                "Fix the red checks on the left, then come back.", L.aw - 32);
            }
            const char *act_sub = "Fix the red checks first";
            if (ready) act_sub = "Flashes the exFAT driver via ns:su - reboot afterwards";
            else if (g_exfat_pf.already_exfat) act_sub = "Disabled - exFAT driver is already installed";
            else if (!g_exfat_pf.exfat_status_known) act_sub = "Disabled - exFAT state could not be verified";
            g_exfat_act_rects[0] = action(L.ax, L.aby, L.aw, L.abh, ACT_CROSS, "Install exFAT driver",
                                          act_sub,
                                          true, false, false, !ready);
            (void)warn_y;
            if (ready) {
                Hint hints[] = {{ACT_UP, "Choose folder"}, {ACT_CROSS, "Install"},
                                {ACT_TRIANGLE, "Rescan"}};
                draw_bottom(hints, 3, true);
            } else {
                Hint hints[] = {{ACT_UP, "Choose folder"}, {ACT_TRIANGLE, "Rescan"}};
                draw_bottom(hints, 2, true);
            }
        }
    } else if (ph == OK_EXFAT_PHASE_VERIFYING) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, "CHECKING", true);
        draw::text(L.ax, L.py0 + 66, 34, draw::TEXT, "Hashing the firmware", true);
        draw::text(L.ax, L.py0 + 112, 24, draw::MUTED, "This reads every NCA on the SD card.");
        draw::text(L.ax, L.py0 + 148, 24, draw::MUTED, "Keep the console powered on.");
        draw::text_clip(L.ax, L.py0 + 216, 23, draw::MUTED, ok_exfat_status(), L.aw);
        Hint hints[] = {{ACT_NONE, ""}};
        draw_bottom(hints, 0, true);
    } else if (ph == OK_EXFAT_PHASE_STREAMING || ph == OK_EXFAT_PHASE_APPLYING) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, "LOCAL UPDATE", true);
        bool conn = ok_exfat_client_connected();
        conn_strip(L.ax, L.py0 + 40, L.aw, 84, conn ? draw::OK : draw::ACCENT2, !conn,
                   ph == OK_EXFAT_PHASE_APPLYING ? "Flashing the driver" : "Serving exFAT firmware",
                   ph == OK_EXFAT_PHASE_APPLYING ? "Do not turn off the console"
                                                 : "Loopback nim - TCP 55556");
        float ty = L.py0 + 148;
        draw::text(L.ax, ty, 28, draw::TEXT,
                   ph == OK_EXFAT_PHASE_APPLYING ? "Do not power off." : "The console is receiving the update.", true);
        draw::text(L.ax, ty + 44, 23, draw::MUTED, "ns:su writes the system partition from the");
        draw::text(L.ax, ty + 76, 23, draw::MUTED, "SD firmware over the local loopback link.");
        draw::text(L.ax, ty + 120, 23, draw::MUTED, "A reboot is required when it finishes.");
        draw::text_clip(L.ax, ty + 176, 23, draw::MUTED, ok_exfat_status(), L.aw);
        Hint hints[] = {{ACT_NONE, ""}};
        draw_bottom(hints, 0, true);
    } else if (ph == OK_EXFAT_PHASE_DONE || ph == OK_EXFAT_PHASE_ERROR) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, ph == OK_EXFAT_PHASE_DONE ? "DONE" : "PROBLEM", true);
        float ty = L.py0 + 66;
        if (ph == OK_EXFAT_PHASE_DONE) {
            draw::text(L.ax, ty, 34, draw::TEXT, "Reboot the Switch 2", true);
            draw::text(L.ax, ty + 48, 24, draw::MUTED, "exFAT is enabled after the reboot.");
            draw::text(L.ax, ty + 84, 24, draw::MUTED, "Check the SD card works with exFAT files.");
            draw::text_clip(L.ax, ty + 150, 23, draw::MUTED, ok_exfat_status(), L.aw);
        } else {
            draw::rect(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.ax + 20, ty + 16, 28, draw::ERR, "exFAT install failed", true);
            draw::text_clip(L.ax + 20, ty + 56, 22, draw::MUTED, ok_exfat_status(), L.aw - 40);
            draw::text_clip(L.ax + 20, ty + 86, 21, draw::MUTED,
                            "See the log on the left and fix the SD files.", L.aw - 40);
        }
        bool done = ph == OK_EXFAT_PHASE_DONE;
        g_exfat_act_rects[0] = action(L.ax, L.aby, L.aw, L.abh, ACT_CROSS,
                                      done ? "Back to home" : "Try again",
                                      done ? "Reboot the Switch 2 to enable exFAT"
                                           : (ready ? "Re-run the offline exFAT install" : "Fix the red checks first"),
                                      true, false, false, done ? false : !ready);
        Hint hints[] = {{ACT_CROSS, done ? "Back to home" : "Try again"}};
        draw_bottom(hints, 1, true);
    }
}

// ---------------------------------------------------------------- save screen
void save_select_game(int idx) {
    int n = ok_save_game_count();
    if (n <= 0) return;
    idx = (idx % n + n) % n;
    g_save_game_sel = idx;
    ok_save_select_game(idx);
    if (ok_save_phase() == OK_SAVE_PHASE_IDLE) ok_save_refresh();
    cache_save();
    g_save_focus = 0;
    g_save_pkg_first = 0;
    g_save_target_first = 0;
}
void save_select_target(int idx) {
    int n = ok_save_target_count();
    if (n <= 0) return;
    idx = (idx % n + n) % n;
    g_save_target_sel = idx;
    ok_save_select_target(idx);
    cache_save();
}
void save_select_package(int idx) {
    int n = ok_save_package_count(g_save_game_sel);
    if (n <= 0) return;
    idx = (idx % n + n) % n;
    g_save_pkg_sel = idx;
    ok_save_select_package(idx);
    if (ok_save_phase() == OK_SAVE_PHASE_IDLE) ok_save_refresh();
    cache_save();
}

void save_status_cell(float x, float y, float w, bool ok,
                      const char *label, const char *value) {
    const float h = 58;
    draw::rect(x, y, w, h, draw::PANEL2, 12);
    draw::frame(x, y, w, h, ok ? IM_COL32(60, 207, 145, 105) : IM_COL32(255, 107, 107, 140),
                12, 1.3f);
    float cx = x + 28, cy = y + h / 2;
    if (ok) {
        draw::dl()->AddCircleFilled(ImVec2(cx, cy), 15, draw::OK, 20);
        draw::check(cx, cy, 16, draw::BG, 2.4f);
    } else {
        draw::dl()->AddCircleFilled(ImVec2(cx, cy), 15, draw::ERR, 20);
        ImVec2 xs = draw::text_size(18, "x", true);
        draw::text(cx - xs.x / 2, cy - xs.y / 2 - 1, 18, draw::BG, "x", true);
    }
    draw::text(x + 52, y + 7, 16, draw::MUTED, label, true);
    draw::text_clip(x + 52, y + 28, 20, ok ? draw::TEXT : draw::ERR, value, w - 64);
}

static void split_target_label(const char *label, char *user, size_t usersz,
                               char *detail, size_t detailsz) {
    if (usersz) user[0] = 0;
    if (detailsz) detail[0] = 0;
    if (!label) return;
    const char *sep = NULL;
    for (const char *q = label; (q = strstr(q, " - ")) != NULL; q += 3) sep = q;
    if (sep) {
        size_t n = (size_t)(sep - label);
        if (n >= usersz) n = usersz - 1;
        memcpy(user, label, n);
        user[n] = 0;
        snprintf(detail, detailsz, "%s", sep + 3);
    } else {
        snprintf(user, usersz, "%s", label);
    }
}

void draw_save() {
    static const char *labels[4] = {"Select", "Check", "Install", "Done"};
    char sub1[24] = {0}, sub3[24] = {0};
    int gn = ok_save_game_count();
    if (gn > 0 && g_save_game_sel >= 0 && g_save_game_sel < gn)
        snprintf(sub1, sizeof(sub1), "%s", ok_save_game_folder_name(g_save_game_sel));
    OkSavePhase ph = ok_save_phase();
    if (ph == OK_SAVE_PHASE_WRITING || ph == OK_SAVE_PHASE_VERIFYING) {
        int tot = ok_save_total();
        if (tot > 0) snprintf(sub3, sizeof(sub3), "%d / %d", ok_save_step(), tot);
    }
    const char *subs[4] = {sub1, nullptr, sub3, nullptr};
    int step = 1;
    if (ph == OK_SAVE_PHASE_SCANNING || ph == OK_SAVE_PHASE_BACKING_UP) step = 2;
    else if (ph == OK_SAVE_PHASE_WRITING || ph == OK_SAVE_PHASE_VERIFYING) step = 3;
    else if (ph == OK_SAVE_PHASE_DONE) step = 4;

    ToolLayout L = tool_layout(step, labels, subs);
    for (int i = 0; i < OK_SAVE_MAX_GAMES; i++) g_save_game_rects[i] = Rect{};
    for (int i = 0; i < OK_SAVE_MAX_PACKAGES; i++) g_save_pkg_rects[i] = Rect{};
    for (int i = 0; i < 32; i++) g_save_target_rects[i] = Rect{};
    for (int i = 0; i < 2; i++) g_save_act_rects[i] = Rect{};

    const char *game_key = (gn > 0 && g_save_game_sel >= 0 && g_save_game_sel < gn)
                               ? ok_save_game_folder_name(g_save_game_sel) : "Game";
    const char *game_disp = (gn > 0 && g_save_game_sel >= 0 && g_save_game_sel < gn)
                                ? ok_save_game_display(g_save_game_sel) : "Game";
    int pn = (gn > 0 && g_save_game_sel >= 0 && g_save_game_sel < gn)
                 ? ok_save_package_count(g_save_game_sel) : 0;
    if (g_save_pkg_sel >= pn) g_save_pkg_sel = pn > 0 ? pn - 1 : 0;
    if (g_save_pkg_sel < 0) g_save_pkg_sel = 0;
    const char *pkg_label = (pn > 0) ? ok_save_package_label(g_save_game_sel, g_save_pkg_sel) : "";
    const char *pkg_folder = (pn > 0) ? ok_save_package_folder_name(g_save_game_sel, g_save_pkg_sel) : "";
    const char *pkg_rel = (pn > 0) ? ok_save_package_rel_path(g_save_game_sel, g_save_pkg_sel) : "";
    if (!pkg_rel[0]) pkg_rel = pkg_folder;

    if (ph == OK_SAVE_PHASE_IDLE) {
        const float col_gap = 20.0f;
        const float area_w = W - 2.0f * MARGIN;
        const float col_w = (area_w - 2.0f * col_gap) / 3.0f;
        const float col_y = L.py0;
        const float summary_h = 226.0f;
        const float summary_gap = 14.0f;
        const float col_h = L.ph - summary_h - summary_gap;
        const float col_x[3] = {
            MARGIN,
            MARGIN + col_w + col_gap,
            MARGIN + 2.0f * (col_w + col_gap),
        };
        const char *col_titles[3] = {"GAME", "SAVE PACKAGE", "TARGET USER SAVE"};
        const bool col_focus[3] = {
            g_save_focus == 0, g_save_focus == 1, g_save_focus == 2
        };

        float row_h = 68.0f, row_gap = 6.0f, list_top = col_y + 60.0f;
        int vis = (int)((col_h - 60.0f - 18.0f + row_gap) / (row_h + row_gap));
        if (vis < 1) vis = 1;
        if (vis > SAVE_LIST_ROWS) vis = SAVE_LIST_ROWS;

        for (int ci = 0; ci < 3; ci++) {
            draw::panel(col_x[ci], col_y, col_w, col_h);
            if (col_focus[ci])
                draw::frame(col_x[ci], col_y, col_w, col_h, draw::ACCENT, 16, 2.4f);
            draw::text(col_x[ci] + 24, col_y + 20, 22,
                       col_focus[ci] ? draw::WHITE : draw::MUTED, col_titles[ci], true);
        }

        auto draw_option = [&](float x, float y, float w, float h, bool selected,
                               bool focused, const char *title, const char *sub) {
            Rect r{x, y, w, h};
            draw::rect(r.x, r.y, r.w, r.h, selected ? draw::SEL : draw::PANEL2, 14);
            draw::frame(r.x, r.y, r.w, r.h,
                        focused ? draw::WHITE : selected ? draw::ACCENT : draw::LINE,
                        14, focused ? 2.6f : selected ? 2.0f : 1.2f);
            if (sub && sub[0]) {
                draw::text_clip(r.x + 16, r.y + 8, 22,
                                selected ? draw::WHITE : draw::TEXT, title, r.w - 32, selected);
                draw::text_clip(r.x + 16, r.y + 38, 16, draw::MUTED, sub, r.w - 32);
            } else {
                ImVec2 ts = draw::text_size(22, title, selected);
                draw::text_clip(r.x + 16, r.y + (r.h - ts.y) / 2, 22,
                                selected ? draw::WHITE : draw::TEXT, title, r.w - 32, selected);
            }
            return r;
        };

        // --- Column 0: game / title groups ---
        {
            int sel = g_save_game_sel;
            char cnt[32];
            if (gn > 0) snprintf(cnt, sizeof(cnt), "%d / %d", sel + 1, gn);
            else snprintf(cnt, sizeof(cnt), "0");
            draw::text(col_x[0] + col_w - 24 - draw::text_size(20, cnt).x,
                       col_y + 22, 20, draw::MUTED, cnt);
            if (gn <= 0) {
                draw::text_clip(col_x[0] + 24, list_top + 12, 22, draw::ERR,
                                "No save groups found", col_w - 48);
                draw::text_clip(col_x[0] + 24, list_top + 46, 18, draw::MUTED,
                                "Add save packages under Save/", col_w - 48);
            } else {
                if (g_save_game_first > gn - vis) g_save_game_first = gn - vis;
                if (g_save_game_first < 0) g_save_game_first = 0;
                if (sel < g_save_game_first) g_save_game_first = sel;
                if (sel >= g_save_game_first + vis) g_save_game_first = sel - vis + 1;
                for (int row = 0; row < vis; row++) {
                    int idx = g_save_game_first + row;
                    if (idx >= gn) break;
                    char sub[192];
                    int np = ok_save_package_count(idx);
                    snprintf(sub, sizeof(sub), "%s  -  %d package%s",
                             ok_save_game_folder_name(idx), np, np == 1 ? "" : "s");
                    Rect r = draw_option(col_x[0] + 16,
                                         list_top + row * (row_h + row_gap),
                                         col_w - 32, row_h, idx == sel,
                                         idx == sel && g_save_focus == 0,
                                         ok_save_game_display(idx), sub);
                    g_save_game_rects[idx] = r;
                }
            }
        }

        // --- Column 1: save packages ---
        {
            char cnt[32];
            if (pn > 0) snprintf(cnt, sizeof(cnt), "%d / %d", g_save_pkg_sel + 1, pn);
            else snprintf(cnt, sizeof(cnt), "0");
            draw::text(col_x[1] + col_w - 24 - draw::text_size(20, cnt).x,
                       col_y + 22, 20, draw::MUTED, cnt);
            if (pn <= 0) {
                draw::text_clip(col_x[1] + 24, list_top + 12, 22, draw::ERR,
                                "No save package found", col_w - 48);
                draw::text_clip(col_x[1] + 24, list_top + 46, 18, draw::MUTED,
                                "Add Save/<TitleID>/ or savedata.txt", col_w - 48);
            } else {
                int sel = g_save_pkg_sel;
                if (g_save_pkg_first > pn - vis) g_save_pkg_first = pn - vis;
                if (g_save_pkg_first < 0) g_save_pkg_first = 0;
                if (sel < g_save_pkg_first) g_save_pkg_first = sel;
                if (sel >= g_save_pkg_first + vis) g_save_pkg_first = sel - vis + 1;
                for (int row = 0; row < vis; row++) {
                    int idx = g_save_pkg_first + row;
                    if (idx >= pn) break;
                    char sub[SAVE_PATH_MAX];
                    const char *rel = ok_save_package_rel_path(g_save_game_sel, idx);
                    if (!rel || !rel[0]) rel = ok_save_package_folder_name(g_save_game_sel, idx);
                    snprintf(sub, sizeof(sub), "Save/%s/", rel ? rel : "");
                    Rect r = draw_option(col_x[1] + 16,
                                         list_top + row * (row_h + row_gap),
                                         col_w - 32, row_h, idx == sel,
                                         idx == sel && g_save_focus == 1,
                                         ok_save_package_label(g_save_game_sel, idx), sub);
                    g_save_pkg_rects[idx] = r;
                }
            }
        }

        // --- Column 2: target user saves ---
        int tn = ok_save_target_count();
        {
            char cnt[32];
            if (tn > 0)
                snprintf(cnt, sizeof(cnt), "%d / %d",
                         g_save_target_sel >= 0 ? g_save_target_sel + 1 : 0, tn);
            else snprintf(cnt, sizeof(cnt), "0");
            draw::text(col_x[2] + col_w - 24 - draw::text_size(20, cnt).x,
                       col_y + 22, 20, draw::MUTED, cnt);
            if (tn <= 0) {
                draw::text_clip(col_x[2] + 24, list_top + 12, 22, draw::ERR,
                                "No existing save for this title", col_w - 48);
                draw::text_clip(col_x[2] + 24, list_top + 46, 18, draw::MUTED,
                                "Launch the game once per user, then press X", col_w - 48);
            } else {
                int sel = g_save_target_sel;
                if (g_save_target_first > tn - vis) g_save_target_first = tn - vis;
                if (g_save_target_first < 0) g_save_target_first = 0;
                if (sel < g_save_target_first) g_save_target_first = sel;
                if (sel >= g_save_target_first + vis) g_save_target_first = sel - vis + 1;
                for (int row = 0; row < vis; row++) {
                    int idx = g_save_target_first + row;
                    if (idx >= tn) break;
                    char tuser[96], tdetail[64];
                    split_target_label(ok_save_target_label(idx), tuser, sizeof(tuser),
                                       tdetail, sizeof(tdetail));
                    Rect r = draw_option(col_x[2] + 16,
                                         list_top + row * (row_h + row_gap),
                                         col_w - 32, row_h, idx == sel,
                                         idx == sel && g_save_focus == 2,
                                         tuser, tdetail);
                    g_save_target_rects[idx] = r;
                }
            }
        }

        // --- Summary / readiness bar ---
        float sum_y = col_y + col_h + summary_gap;
        draw::panel(MARGIN, sum_y, area_w, summary_h);
        const float btn_w = 520.0f;
        const float left_w = area_w - 48.0f - btn_w - 24.0f;
        float sx = MARGIN + 24.0f;
        char sum_l1[192], sum_l2[SAVE_PATH_MAX + 96], sz[32];
        format_size((long long)g_save_pf.bytes, sz, sizeof(sz));
        if (pn > 0 && pkg_label[0])
            snprintf(sum_l1, sizeof(sum_l1), "%s", pkg_label);
        else if (gn > 0)
            snprintf(sum_l1, sizeof(sum_l1), "%s", game_disp);
        else
            snprintf(sum_l1, sizeof(sum_l1), "No save package selected");
        if (pn > 0) {
            snprintf(sum_l2, sizeof(sum_l2), "Save/%s/  -  %d file%s  -  %s",
                     pkg_rel, g_save_pf.file_count,
                     g_save_pf.file_count == 1 ? "" : "s", sz);
        } else {
            snprintf(sum_l2, sizeof(sum_l2), "Add Save/<TitleID>/ or any folder with savedata.txt");
        }
        draw::text_clip(sx, sum_y + 12, 27, draw::TEXT, sum_l1, left_w, true);
        draw::text_clip(sx, sum_y + 46, 19, draw::MUTED, sum_l2, left_w);

        const float chip_gap = 12.0f;
        const float chip_w = (left_w - 2.0f * chip_gap) / 3.0f;
        char tv[96], uv[192], gv[96];
        bool title_ok = g_save_pf.title_ok;
        if (title_ok)
            snprintf(tv, sizeof(tv), "0x%016llx",
                     (unsigned long long)ok_save_game_title_id(g_save_game_sel));
        else
            snprintf(tv, sizeof(tv), "Unknown title");
        save_status_cell(sx, sum_y + 78, chip_w, title_ok, "TITLE ID", tv);

        bool target_ok = g_save_pf.save_exists && g_save_pf.target_selected;
        int tsel = ok_save_target_selected();
        if (target_ok && tsel >= 0)
            snprintf(uv, sizeof(uv), "%s", ok_save_target_label(tsel));
        else if (g_save_pf.save_exists)
            snprintf(uv, sizeof(uv), "Choose a target user");
        else
            snprintf(uv, sizeof(uv), "None - launch game once");
        save_status_cell(sx + chip_w + chip_gap, sum_y + 78, chip_w,
                         target_ok, "TARGET USER", uv);

        bool closed_ok = title_ok && g_save_pf.game_closed;
        if (!title_ok)
            snprintf(gv, sizeof(gv), "Unknown title");
        else
            snprintf(gv, sizeof(gv), "%s",
                     g_save_pf.game_closed ? "Closed - safe to write" : "Still running - close it");
        save_status_cell(sx + 2.0f * (chip_w + chip_gap), sum_y + 78, chip_w,
                         closed_ok, "GAME CLOSED", gv);

        if (g_save_pf.ready)
            draw::text_clip(sx, sum_y + 152, 21, draw::OK,
                            "Ready - the selected save will be backed up first.", left_w, true);
        else {
            const char *msg = g_save_pf.message[0]
                                  ? g_save_pf.message
                                  : "Select a save package and target user first.";
            draw::text_clip(sx, sum_y + 152, 21, draw::ERR, msg, left_w);
        }
        draw::text_clip(sx, sum_y + 184, 18, draw::MUTED,
                        "Only the selected user's save container is replaced. Press X to re-scan.",
                        left_w);

        float btn_x = MARGIN + area_w - 24.0f - btn_w;
        float btn_y = sum_y + (summary_h - 112.0f) / 2.0f;
        g_save_act_rects[0] = action(btn_x, btn_y, btn_w, 112.0f, ACT_CROSS,
                                     "Install savefile",
                                     g_save_pf.ready
                                         ? "Backup first, then replace selected save"
                                         : "Complete the red items above",
                                     true, false, false, !g_save_pf.ready);
        Hint hints[] = {{ACT_UP, "Change"}, {ACT_LEFT, "Switch column"},
                        {ACT_CROSS, "Install"}, {ACT_TRIANGLE, "Rescan"}};
        draw_bottom(hints, 4, true);
        return;
    }

    draw::panel(L.lx, L.py0, L.lw, L.ph);
    draw::panel(L.rx, L.py0, L.rw, L.ph);

    if (ph == OK_SAVE_PHASE_SCANNING || ph == OK_SAVE_PHASE_BACKING_UP ||
        ph == OK_SAVE_PHASE_WRITING || ph == OK_SAVE_PHASE_VERIFYING) {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED,
                   ph == OK_SAVE_PHASE_SCANNING ? "CHECKING SAVEFILE" :
                   ph == OK_SAVE_PHASE_BACKING_UP ? "BACKING UP CURRENT SAVE" :
                   ph == OK_SAVE_PHASE_WRITING ? "INSTALLING EXPLOIT SAVEFILE" : "VERIFYING INSTALL", true);
        draw::spinner(L.lx + L.lw - 44, L.py0 + 38, 14, draw::ACCENT);
        float by = L.py0 + 96;
        draw::text(L.lx + 28, by, 34, draw::TEXT,
                   ph == OK_SAVE_PHASE_SCANNING ? "Validating the save package" :
                   ph == OK_SAVE_PHASE_BACKING_UP ? "Backing up the current save" :
                   ph == OK_SAVE_PHASE_WRITING ? "Installing the exploit savefile" : "Verifying the installed save", true);
        draw::text(L.lx + 28, by + 46, 24, draw::MUTED,
                   ph == OK_SAVE_PHASE_BACKING_UP ? "A recovery copy is written under /backups/ first." :
                   ph == OK_SAVE_PHASE_VERIFYING ? "Reading every file back and checking SHA-256." :
                   "Do not touch the console while this runs.");
        // progress details
        float bx = L.lx + 28, bw = L.lw - 56;
        unsigned long long bd = ok_save_bytes_done(), bt = ok_save_bytes_total();
        float frac = 0;
        int stp = ok_save_step(), tot = ok_save_total();
        if (bt > 0) frac = (float)((double)bd / (double)bt);
        else if (tot > 0) frac = (float)stp / (float)tot;
        if (frac > 1) frac = 1;
        draw::rect(bx, by + 110, bw, 24, draw::PANEL2, 12);
        if (frac > 0) draw::rect(bx, by + 110, bw * frac, 24, draw::ACCENT, 12);
        char line[160], b1[32], b2[32];
        format_size((long long)bd, b1, sizeof(b1));
        format_size((long long)bt, b2, sizeof(b2));
        if (tot > 0) snprintf(line, sizeof(line), "Entry %d / %d - %s / %s", stp, tot, b1, b2);
        else snprintf(line, sizeof(line), "%s / %s", b1, b2);
        draw::text(L.lx + 28, by + 146, 26, draw::TEXT, line);
        draw::text_clip(L.lx + 28, by + 186, 23, draw::MUTED, ok_save_status(), L.lw - 56);
        if (ok_save_backup_path()[0])
            draw::text_clip(L.lx + 28, by + 222, 21, draw::MUTED, ok_save_backup_path(), L.lw - 56);
        log_tail(L.lx + 28, L.py0 + L.ph - 150, L.lw - 56, ok_save_log(), 5);

        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, "INSTALLING SAVEFILE", true);
        const char *head = ph == OK_SAVE_PHASE_SCANNING ? "Validating the save package"
                         : ph == OK_SAVE_PHASE_BACKING_UP ? "Backing up the current save"
                         : ph == OK_SAVE_PHASE_WRITING ? "Installing the exploit savefile" : "Verifying the install";
        conn_strip(L.ax, L.py0 + 40, L.aw, 84, draw::ACCENT2, true, head, ok_save_status());
        float ty = L.py0 + 148;
        draw::text_clip(L.ax, ty, 28, draw::TEXT, game_disp[0] ? game_disp : "Game", L.aw, true);
        if (pn > 0 && pkg_label[0]) draw::text_clip(L.ax, ty + 38, 22, draw::MUTED, pkg_label, L.aw);
        draw::text(L.ax, ty + 86, 23, draw::MUTED, "Keep the game closed and the console powered.");
        if (ok_save_backup_path()[0]) {
            draw::text(L.ax, ty + 132, 21, draw::MUTED, "Backup:");
            draw::text_clip(L.ax, ty + 160, 20, draw::MUTED, ok_save_backup_path(), L.aw);
        }
        Hint hints[] = {{ACT_NONE, ""}};
        draw_bottom(hints, 0, true);
    } else {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, "EXPLOIT SAVEFILE", true);
        draw::text_clip(L.lx + 28, L.py0 + 62, 40, draw::TEXT, game_disp, L.lw - 56, true);
        char meta[192];
        char sz[32];
        format_size((long long)g_save_pf.bytes, sz, sizeof(sz));
        if (pn > 0 && pkg_label[0])
            snprintf(meta, sizeof(meta), "%.90s - %d files - %s", pkg_label, g_save_pf.file_count, sz);
        else
            snprintf(meta, sizeof(meta), "Save/%s - %d files - %s",
                     pkg_rel[0] ? pkg_rel : game_key, g_save_pf.file_count, sz);
        draw::text_clip(L.lx + 28, L.py0 + 112, 24, draw::MUTED, meta, L.lw - 56);
        draw::dl()->AddLine(ImVec2(L.lx + 28, L.py0 + 156), ImVec2(L.lx + L.lw - 28, L.py0 + 156), draw::LINE, 1.5f);
        float y = L.py0 + 180;
        if (ph == OK_SAVE_PHASE_DONE) {
            done_block(L.lx + 28, y, L.lw - 56, "Exploit savefile installed",
                       ok_save_verify_result()[0] ? ok_save_verify_result() : "Readback SHA-256 verified.",
                       ok_save_backup_path()[0] ? "Recovery backup:" : nullptr,
                       ok_save_backup_path()[0] ? ok_save_backup_path() : nullptr);
            y += 190;
        }
        if (ph == OK_SAVE_PHASE_ERROR) {
            draw::rect(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.lx + 48, y + 14, 28, draw::ERR, "Exploit savefile install failed", true);
            draw::text_clip(L.lx + 48, y + 54, 22, draw::MUTED, ok_save_status(), L.lw - 100);
            y += 116;
        }
        log_tail(L.lx + 28, L.py0 + L.ph - 132, L.lw - 56, ok_save_log(), 5);

        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, ph == OK_SAVE_PHASE_DONE ? "DONE" : "PROBLEM", true);
        float ty = L.py0 + 66;
        if (ph == OK_SAVE_PHASE_DONE) {
            draw::text(L.ax, ty, 34, draw::TEXT, "Start the game and load it", true);
            draw::text(L.ax, ty + 48, 24, draw::MUTED, "The exploit savefile was committed and re-verified.");
            draw::text(L.ax, ty + 84, 24, draw::MUTED, "Keep the backup until you are sure it works.");
        } else {
            draw::rect(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.ax + 20, ty + 16, 28, draw::ERR, "Exploit savefile install failed", true);
            draw::text_clip(L.ax + 20, ty + 56, 22, draw::MUTED, ok_save_status(), L.aw - 40);
            draw::text_clip(L.ax + 20, ty + 86, 21, draw::MUTED,
                            "The recovery backup is kept under /backups/.", L.aw - 40);
        }
        g_save_act_rects[0] = action(L.ax, L.aby, L.aw, L.abh, ACT_CROSS,
                                     ph == OK_SAVE_PHASE_DONE ? "Install again" : "Try again",
                                     "Re-installs the selected savefile (backup first)",
                                     true, false, false, false);
        Hint hints[] = {{ACT_CROSS, ph == OK_SAVE_PHASE_DONE ? "Install again" : "Try again"}};
        draw_bottom(hints, 1, true);
    }
}

// ---------------------------------------------------------------- blacklist screen
static const char *bl_source_short(int src) {
    switch (src) {
        case 1: return "system data";
        case 2: return "BCAT (bcat:s)";
        case 3: return "BCAT save";
        default: return "none";
    }
}

void draw_blacklist() {
    static const char *labels[4] = {"Inspect", "Backup", "Erase", "Done"};
    char sub1[32] = {0}, sub3[24] = {0};
    int active_src = ok_blacklist_active_source();
    bool active_has_v = ok_blacklist_active_has_version();
    unsigned long long active_v = ok_blacklist_active_version();
    if (active_src != 0) {
        if (active_has_v) snprintf(sub1, sizeof(sub1), "%s v%llu", bl_source_short(active_src), active_v);
        else snprintf(sub1, sizeof(sub1), "%s", bl_source_short(active_src));
    }
    OkBlacklistPhase ph = ok_blacklist_phase();
    const char *subs[4] = {sub1, nullptr, sub3, nullptr};
    int step = 1;
    if (ph == OK_BLACKLIST_PHASE_SCANNING || ph == OK_BLACKLIST_PHASE_BACKING_UP) step = 2;
    else if (ph == OK_BLACKLIST_PHASE_ERASING || ph == OK_BLACKLIST_PHASE_RESTORING) step = 3;
    else if (ph == OK_BLACKLIST_PHASE_DONE) step = 4;

    ToolLayout L = tool_layout(step, labels, subs);
    for (int i = 0; i < 3; i++) g_bl_act_rects[i] = Rect{};
    for (int i = 0; i < 12; i++) g_bl_row_rects[i] = Rect{};
    draw::panel(L.lx, L.py0, L.lw, L.ph);
    draw::panel(L.rx, L.py0, L.rw, L.ph);

    bool ready = ok_blacklist_ready_to_erase();
    bool can_restore = ok_blacklist_can_restore();

    // LEFT
    if (ph == OK_BLACKLIST_PHASE_IDLE) {
        int rc = ok_blacklist_record_count();
        if (g_bl_sel >= rc) g_bl_sel = rc > 0 ? rc - 1 : 0;
        if (g_bl_sel < 0) g_bl_sel = 0;
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "BLACKLISTED TITLES (%d)", rc);
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, hdr, true);
        bool active_edited_marker = g_bl_st.active_edited;
        bool active_bcat_empty = rc <= 0 && (active_src == 2 || active_src == 3);
        bool active_edited = active_edited_marker || active_bcat_empty;
        char src[192];
        if (active_src == 0)
            snprintf(src, sizeof(src), "Active copy: none readable");
        else if (active_src == 1) {
            if (active_has_v)
                snprintf(src, sizeof(src), "Active copy: system data - version %llu - Nintendo system copy",
                         active_v);
            else
                snprintf(src, sizeof(src), "Active copy: system data - Nintendo system copy");
        } else {
            const char *prov = active_edited ? "edited" : "not edited";
            if (active_has_v)
                snprintf(src, sizeof(src), "Active copy: %s - version %llu - %s",
                         bl_source_short(active_src), active_v, prov);
            else
                snprintf(src, sizeof(src), "Active copy: %s - %s",
                         bl_source_short(active_src), prov);
        }
        draw::text_clip(L.lx + 28, L.py0 + 56, 22,
                        active_edited ? draw::GOLD : draw::MUTED, src, L.lw - 56,
                        active_edited);

        const float ltop = L.py0 + 94;
        const float rh = 64, rg = 6;
        int vis = (int)((L.ph - (ltop - L.py0) - 54) / (rh + rg));
        if (vis < 1) vis = 1;
        if (vis > 8) vis = 8;

        if (rc <= 0) {
            const char *a = active_src == 0 ? "No readable blacklist copy" : "No titles are blacklisted";
            const char *b = active_src == 0
                ? "System data and BCAT blacklist.json could not be read."
                : active_src == 1
                      ? "The active blacklist is empty - all titles are allowed."
                      : "This empty list was edited, not delivered by Nintendo.";
            ImVec2 ta = draw::text_size(36, a, true), tb = draw::text_size(25, b);
            draw::text(L.lx + (L.lw - ta.x) / 2, L.py0 + L.ph / 2 - 50, 36,
                       active_src == 0 ? draw::ERR : draw::TEXT, a, true);
            draw::text(L.lx + (L.lw - tb.x) / 2, L.py0 + L.ph / 2 + 6, 25,
                       active_edited && active_src != 0 ? draw::GOLD : draw::MUTED, b);
        } else {
            if (g_bl_sel < g_bl_first) g_bl_first = g_bl_sel;
            if (g_bl_sel >= g_bl_first + vis) g_bl_first = g_bl_sel - vis + 1;
            if (g_bl_first < 0) g_bl_first = 0;
            for (int i = 0; i < vis; i++) {
                int idx = g_bl_first + i;
                if (idx >= rc) break;
                OkBlacklistRecord rec;
                if (!ok_blacklist_record(idx, &rec)) break;
                Rect r{L.lx + 16, ltop + i * (rh + rg), L.lw - 32, rh};
                g_bl_row_rects[i] = r;
                bool on = idx == g_bl_sel;
                draw::rect(r.x, r.y, r.w, r.h, on ? draw::SEL : draw::PANEL2, 12);
                draw::frame(r.x, r.y, r.w, r.h, on ? draw::ACCENT : draw::LINE, 12, on ? 2.2f : 1.1f);
                bool prohib = strstr(rec.type, "Prohibit") != NULL;
                ImU32 tcol = prohib ? draw::ERR : draw::GOLD;
                ImU32 tbg = prohib ? IM_COL32(255, 107, 107, 32) : IM_COL32(255, 196, 64, 26);
                ImVec2 tts = draw::text_size(19, rec.type, true);
                float tw = tts.x + 26;
                float bx = r.x + r.w - 18 - tw;
                draw::rect(bx, r.y + (r.h - 32) / 2, tw, 32, tbg, 8);
                draw::frame(bx, r.y + (r.h - 32) / 2, tw, 32, tcol, 8, 1.2f);
                draw::text(bx + 13, r.y + (r.h - tts.y) / 2, 19, tcol, rec.type, true);
                ImVec2 fts = draw::text_size(19, rec.function_id, true);
                float fw = fts.x + 26;
                float fx = bx - 10 - fw;
                draw::rect(fx, r.y + (r.h - 32) / 2, fw, 32, draw::PANEL, 8);
                draw::frame(fx, r.y + (r.h - 32) / 2, fw, 32, draw::LINE, 8, 1.2f);
                draw::text(fx + 13, r.y + (r.h - fts.y) / 2, 19, draw::ACCENT, rec.function_id, true);

                float text_w = fx - (r.x + 20) - 14;
                if (text_w < 120) text_w = 120;
                if (rec.title_name[0]) {
                    draw::text_clip(r.x + 20, r.y + 7, 23, on ? draw::WHITE : draw::TEXT,
                                    rec.title_name, text_w, true);
                    draw::text_clip(r.x + 20, r.y + 35, 17, draw::MUTED,
                                    rec.application_id, text_w);
                } else {
                    ImVec2 ats = draw::text_size(27, rec.application_id, true);
                    draw::text_clip(r.x + 20, r.y + (r.h - ats.y) / 2, 27,
                                    on ? draw::WHITE : draw::TEXT, rec.application_id, text_w, true);
                }
            }
            if (rc > vis) {
                char cnt[48];
                snprintf(cnt, sizeof(cnt), "%d-%d / %d", g_bl_first + 1, std::min(g_bl_first + vis, rc), rc);
                draw::text(L.lx + L.lw - 28 - draw::text_size(19, cnt).x, ltop - 30, 19, draw::MUTED, cnt);
                if (g_bl_first > 0) draw::text(L.lx + L.lw / 2 - 8, ltop - 30, 22, draw::MUTED, "^");
                if (g_bl_first + vis < rc) draw::text(L.lx + L.lw / 2 - 8, L.py0 + L.ph - 66, 22, draw::MUTED, "v");
            }
        }
        draw::text(L.lx + 28, L.py0 + L.ph - 44, 21,
                   active_edited ? draw::GOLD : draw::MUTED,
                   active_edited
                       ? "Edited copies are never re-saved as restore backups."
                       : "sdb uses the copy with the higher version (BCAT only when it is higher).",
                   true);
    } else if (ph == OK_BLACKLIST_PHASE_SCANNING || ph == OK_BLACKLIST_PHASE_BACKING_UP ||
               ph == OK_BLACKLIST_PHASE_ERASING || ph == OK_BLACKLIST_PHASE_RESTORING) {
        const char *head = ph == OK_BLACKLIST_PHASE_SCANNING ? "READING BLACKLIST"
                         : ph == OK_BLACKLIST_PHASE_BACKING_UP ? "BACKING UP"
                         : ph == OK_BLACKLIST_PHASE_ERASING ? "ERASING BLACKLIST.JSON" : "RESTORING BACKUP";
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, head, true);
        draw::spinner(L.lx + L.lw - 44, L.py0 + 38, 14, draw::ACCENT);
        float by = L.py0 + 110;
        draw::text(L.lx + 28, by, 34, draw::TEXT,
                   ph == OK_BLACKLIST_PHASE_BACKING_UP ? "Copying the BCAT save to backup/" :
                   ph == OK_BLACKLIST_PHASE_ERASING ? "Writing the empty blacklist.json" :
                   ph == OK_BLACKLIST_PHASE_RESTORING ? "Restoring the latest backup" : "Reading the blacklist copies", true);
        draw::text(L.lx + 28, by + 48, 24, draw::MUTED,
                   ph == OK_BLACKLIST_PHASE_ERASING ? "Updating the BCAT save metadata and committing." :
                   "Do not power off the console while this runs.");
        draw::text_clip(L.lx + 28, by + 110, 25, draw::TEXT, ok_blacklist_status_text(), L.lw - 56);
        if (ok_blacklist_last_backup()[0])
            draw::text_clip(L.lx + 28, by + 150, 21, draw::MUTED, ok_blacklist_last_backup(), L.lw - 56);
        log_tail(L.lx + 28, L.py0 + L.ph - 150, L.lw - 56, ok_blacklist_log(), 5);
    } else {
        draw::text(L.lx + 28, L.py0 + 22, 24, draw::MUTED, "BLACKLIST TOOL", true);
        draw::text_clip(L.lx + 28, L.py0 + 62, 40, draw::TEXT, "FunctionBlackList", L.lw - 56, true);
        bool skipped = ok_blacklist_last_backup_skipped();
        char meta[192];
        snprintf(meta, sizeof(meta), "System data v%llu - BCAT v%llu%s - %d backup(s)",
                 g_bl_st.sysdata_has_version ? g_bl_st.sysdata_version : 0ULL,
                 g_bl_st.bcat_has_version ? g_bl_st.bcat_version : 0ULL,
                 g_bl_st.bcat_save_edited ? " (edited)" : "", g_bl_st.backups);
        draw::text_clip(L.lx + 28, L.py0 + 112, 24, draw::MUTED, meta, L.lw - 56);
        draw::dl()->AddLine(ImVec2(L.lx + 28, L.py0 + 156), ImVec2(L.lx + L.lw - 28, L.py0 + 156), draw::LINE, 1.5f);
        float y = L.py0 + 180;
        if (ph == OK_BLACKLIST_PHASE_DONE) {
            const char *title = g_bl_last_action == 2
                                    ? (skipped ? "Already edited - backup kept" : "Backup complete")
                              : g_bl_last_action == 3 ? "Backup restored"
                                                      : "Blacklist erased";
            const char *line = g_bl_last_action == 2
                                   ? (skipped ? "The current BCAT copy is edited; no new backup was made."
                                              : "No changes were made to the BCAT save.")
                             : g_bl_last_action == 3 ? "The BCAT save tree was restored from backup."
                                                     : "Reboot the Switch 2 to apply the change.";
            done_block(L.lx + 28, y, L.lw - 56, title, line,
                       ok_blacklist_last_backup()[0] ? (skipped ? "Original backup:" : "Backup:") : nullptr,
                       ok_blacklist_last_backup()[0] ? ok_blacklist_last_backup() : nullptr);
            y += 190;
        }
        if (ph == OK_BLACKLIST_PHASE_ERROR) {
            draw::rect(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.lx + 28, y, L.lw - 56, 96, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.lx + 48, y + 14, 28, draw::ERR, "Blacklist action failed", true);
            draw::text_clip(L.lx + 48, y + 54, 22, draw::MUTED, ok_blacklist_status_text(), L.lw - 100);
            y += 116;
        }
        log_tail(L.lx + 28, L.py0 + L.ph - 132, L.lw - 56, ok_blacklist_log(), 5);
    }

    // RIGHT
    if (ph == OK_BLACKLIST_PHASE_IDLE) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, "BLACKLIST TOOL", true);
        float ty = L.py0 + 64;
        int rc_now = ok_blacklist_record_count();
        bool active_edited_marker = g_bl_st.active_edited;
        bool active_edited = active_edited_marker ||
                             (rc_now <= 0 && (active_src == 2 || active_src == 3));
        bool save_edited = g_bl_st.bcat_save_edited;
        bool bcat_edited_ui = g_bl_st.bcat_edited || (rc_now <= 0 && active_src == 2);
        bool save_edited_ui = save_edited || (rc_now <= 0 && active_src == 3);
        const char *headline = !ready ? "BCAT save unavailable"
                             : active_edited ? "Edited BCAT is active"
                                             : "Blacklist copies ready";
        draw::text(L.ax, ty, 34, active_edited ? draw::GOLD : draw::TEXT, headline, true);
        ty += 50;
        float rowy = ty;
        auto info_row = [&](const char *k, const char *v, ImU32 vcol) {
            draw::text(L.ax, rowy, 21, draw::MUTED, k);
            draw::text_clip(L.ax + 158, rowy, 22, vcol, v, L.aw - 158);
            rowy += 32;
        };
        char v[128];
        if (active_src == 0) snprintf(v, sizeof(v), "none readable");
        else if (active_has_v)
            snprintf(v, sizeof(v), "%s - v%llu%s", bl_source_short(active_src), active_v,
                     active_edited ? " (edited)" : "");
        else snprintf(v, sizeof(v), "%s%s", bl_source_short(active_src),
                      active_edited ? " (edited)" : "");
        info_row("Active copy", v, active_edited ? draw::GOLD : draw::TEXT);

        if (g_bl_st.sysdata_ok && g_bl_st.sysdata_has_version)
            snprintf(v, sizeof(v), "v%llu - Nintendo", g_bl_st.sysdata_version);
        else if (g_bl_st.sysdata_ok)
            snprintf(v, sizeof(v), "readable (no version)");
        else snprintf(v, sizeof(v), "unreadable");
        info_row("System data", v, g_bl_st.sysdata_ok ? draw::TEXT : draw::MUTED);

        if (g_bl_st.bcat_ok && g_bl_st.bcat_has_version)
            snprintf(v, sizeof(v), "v%llu - %s", g_bl_st.bcat_version,
                     bcat_edited_ui ? "edited" : "Nintendo/original");
        else if (g_bl_st.bcat_ok)
            snprintf(v, sizeof(v), "readable (no version)%s",
                     bcat_edited_ui ? " - edited" : "");
        else snprintf(v, sizeof(v), "no copy");
        info_row("BCAT (bcat:s)", v,
                 !g_bl_st.bcat_ok ? draw::MUTED : bcat_edited_ui ? draw::GOLD : draw::TEXT);

        if (!g_bl_st.bcat_save_found) snprintf(v, sizeof(v), "not found");
        else if (g_bl_st.bcat_save_has_blacklist) {
            if (g_bl_st.bcat_save_has_version)
                snprintf(v, sizeof(v), "found - v%llu - %s", g_bl_st.bcat_save_version,
                         save_edited_ui ? "edited" : "Nintendo/original");
            else
                snprintf(v, sizeof(v), "found - %s",
                         save_edited_ui ? "edited" : "Nintendo/original");
        } else snprintf(v, sizeof(v), "found - no blacklist.json");
        info_row("BCAT save", v,
                 !g_bl_st.bcat_save_found ? draw::ERR : save_edited_ui ? draw::GOLD : draw::TEXT);

        snprintf(v, sizeof(v), "%d original in Blacklist/backup/", g_bl_st.backups);
        info_row("Backups", v, draw::TEXT);
        snprintf(v, sizeof(v), "%d title%s listed", ok_blacklist_record_count(),
                 ok_blacklist_record_count() == 1 ? "" : "s");
        info_row("Active list", v, draw::TEXT);

        ty = rowy + 10;
        if (g_bl_st.payload_present) {
            draw::text_clip(L.ax, ty, 21, draw::GOLD,
                            "payload.json present - it will be written instead of the empty list.", L.aw);
            ty += 30;
        }
        if (active_edited || save_edited_ui) {
            draw::text_clip(L.ax, ty, 21, draw::GOLD,
                            active_edited
                                ? "Active copy is edited, not a Nintendo-delivered list."
                                : "BCAT save holds an edited list, not a Nintendo-delivered list.",
                            L.aw);
            ty += 30;
        }
        draw::text(L.ax, ty, 21, draw::GOLD, "Writing the BCAT copy may risk a console ban.", true);
        draw::text(L.ax, ty + 26, 21, draw::GOLD, "Changes persist across reboots. Reboot afterwards.", true);

        if (!ready) {
            float rby = L.py0 + L.ph - 28 - (L.abh + 12 + L.abh2 + 12 + L.abh2) - 78;
            draw::rect(L.ax, rby, L.aw, 62, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.ax, rby, L.aw, 62, IM_COL32(255, 107, 107, 120), 12, 1.3f);
            draw::text(L.ax + 16, rby + 14, 24, draw::ERR, "BCAT delivery cache save unavailable", true);
            draw::text_clip(L.ax + 16, rby + 40, 19, draw::MUTED,
                            "Boot into homebrew with the BCAT save present, then re-open this tool.", L.aw - 32);
        }

        float by = L.py0 + L.ph - 28 - (L.abh + 12 + L.abh2 + 12 + L.abh2);
        g_bl_act_rects[0] = action(L.ax, by, L.aw, L.abh, ACT_CROSS, "Back up & erase blacklist.json",
                                   !ready ? "BCAT delivery cache save not available"
                                          : save_edited
                                                ? "Writes a higher version again - original backup kept"
                                                : "Creates a backup first, then writes the empty list",
                                   true, false, true, !ready);
        g_bl_act_rects[1] = action(L.ax, by + L.abh + 12, L.aw, L.abh2, ACT_TRIANGLE,
                                   "Back up only",
                                   save_edited ? "Current BCAT copy is edited - skipped"
                                               : "Copies everything to Blacklist/backup/ - no changes",
                                   false, false, false, !ready || save_edited);
        g_bl_act_rects[2] = action(L.ax, by + L.abh + 12 + L.abh2 + 12, L.aw, L.abh2, ACT_SQUARE,
                                   "Restore latest backup", can_restore ? "Puts the newest original backup back into the BCAT save"
                                                                        : "No backup to restore yet",
                                   false, false, false, !can_restore);
        Hint hints[] = {{ACT_UP, "Scroll"}, {ACT_CROSS, "Back up & erase"},
                        {ACT_TRIANGLE, "Backup only"}, {ACT_SQUARE, "Restore"}};
        draw_bottom(hints, 4, true);
    } else if (ph == OK_BLACKLIST_PHASE_SCANNING || ph == OK_BLACKLIST_PHASE_BACKING_UP ||
               ph == OK_BLACKLIST_PHASE_ERASING || ph == OK_BLACKLIST_PHASE_RESTORING) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, "WORKING", true);
        const char *head = ph == OK_BLACKLIST_PHASE_BACKING_UP ? "Backing up the BCAT save"
                         : ph == OK_BLACKLIST_PHASE_ERASING ? "Writing blacklist.json"
                         : ph == OK_BLACKLIST_PHASE_RESTORING ? "Restoring the backup" : "Reading blacklist copies";
        conn_strip(L.ax, L.py0 + 40, L.aw, 84, draw::ACCENT2, true, head, ok_blacklist_status_text());
        float ty = L.py0 + 148;
        draw::text(L.ax, ty, 28, draw::TEXT, "Do not power off the console", true);
        draw::text(L.ax, ty + 44, 23, draw::MUTED,
                   ok_blacklist_last_backup_skipped()
                       ? "Current copy is edited - original backup kept."
                       : "The backup is written before anything is erased.");
        draw::text(L.ax, ty + 76, 23, draw::MUTED, "Reboot the Switch 2 when it finishes.");
        if (ok_blacklist_last_backup()[0]) {
            draw::text(L.ax, ty + 122, 21, draw::MUTED, "Backup:");
            draw::text_clip(L.ax, ty + 150, 20, draw::MUTED, ok_blacklist_last_backup(), L.aw);
        }
        Hint hints[] = {{ACT_NONE, ""}};
        draw_bottom(hints, 0, true);
    } else if (ph == OK_BLACKLIST_PHASE_DONE || ph == OK_BLACKLIST_PHASE_ERROR) {
        draw::text(L.rx + 28, L.py0 + 22, 22, draw::MUTED, ph == OK_BLACKLIST_PHASE_DONE ? "DONE" : "PROBLEM", true);
        float ty = L.py0 + 66;
        if (ph == OK_BLACKLIST_PHASE_DONE) {
            bool skipped = ok_blacklist_last_backup_skipped();
            draw::text(L.ax, ty, 34, draw::TEXT,
                       g_bl_last_action == 2
                           ? (skipped ? "No new backup needed" : "Backup created")
                       : g_bl_last_action == 3 ? "Restored - reboot" : "Erased - reboot", true);
            if (g_bl_last_action == 2 && skipped) {
                draw::text(L.ax, ty + 48, 24, draw::MUTED,
                           "Current BCAT copy is edited.");
                draw::text(L.ax, ty + 84, 24, draw::MUTED,
                           "Original backup stays in Blacklist/backup/.");
            } else {
                draw::text(L.ax, ty + 48, 24, draw::MUTED,
                           g_bl_last_action == 2 ? "You can erase or restore later."
                                                 : "Reboot the Switch 2 to apply the change.");
                draw::text(L.ax, ty + 84, 24, draw::MUTED,
                           g_bl_last_action == 1 && skipped
                               ? "Original backup kept - no fake copy saved."
                               : "Backups stay in Blacklist/backup/.");
            }
        } else {
            draw::rect(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 22), 12);
            draw::frame(L.ax, ty, L.aw, 118, IM_COL32(255, 107, 107, 110), 12, 1.4f);
            draw::text(L.ax + 20, ty + 16, 28, draw::ERR, "Blacklist action failed", true);
            draw::text_clip(L.ax + 20, ty + 56, 22, draw::MUTED, ok_blacklist_status_text(), L.aw - 40);
            draw::text_clip(L.ax + 20, ty + 86, 21, draw::MUTED,
                            "Nothing was erased unless the log says so.", L.aw - 40);
        }
        g_bl_act_rects[0] = action(L.ax, L.aby, L.aw, L.abh, ACT_CROSS, "Back to blacklist",
                                   "Re-read the blacklist copies", true, false, false, false);
        Hint hints[] = {{ACT_CROSS, "Back to blacklist"}};
        draw_bottom(hints, 1, true);
    }
}

// ---------------------------------------------------------------- modals
struct ModalInfo {
    const char *title;
    const char *l1;
    const char *l2;
    const char *l3;
};
const ModalInfo g_modal_info[4] = {
    {"OunceKnife", "", "", ""},
    {"Install exFAT Driver",
     "Installs the exFAT BootImagePackage offline using the console's own SystemUpdate receiver. Needs exfat/SW2FW (Switch 2 23.0.1, any subfolder), exfat/SW1FW (unpacked Switch 1 firmware, recursive) and exfat/SW1 ProdKeys/prod.keys.",
     "If the exFAT driver is already installed (detected via ns:delivery info and NCM BootImagePackage) the installer is disabled. Reboot after installing.",
     "Do not power off the console while the install runs. Based on nx2-exfat-installer by JmpCallPoo."},
    {"Install Exploit Savefile",
     "Installs a save package from Save/ into an existing installed save. Any Save/<TitleID>/ (also <TitleID>-othertext) or any folder up to 3 deep with savedata.txt is scanned; the title ID and game name are inferred from the folder/title database when savedata.txt does not set them.",
     "The current save is copied to /backups/<Title>-<timestamp>/ first. Use Left/Right and Up/Down to pick the game, save package and target user. savedata.txt can set name, description and title_id; the game must already have a savefile and be closed.",
     "Only use save files you have the right to use. Based on switch2-gamevault by flex36ty."},
    {"Blacklist Tool",
     "Shows the titles currently listed in the active blacklist.json (system data and BCAT delivery cache copies), labels edited copies, and can erase the BCAT blacklist copy or restore an original backup.",
     "Only Nintendo-delivered copies are backed up to Blacklist/backup/<timestamp>/; an edited copy is tagged and not saved again. Writing the BCAT copy may lead to a console ban, changes persist across reboots - reboot after erasing.",
     "Based on blacklist-tool by s8n/aveao."},
};

void draw_pre_modal() {
    scrim(180);
    int kind = g_pre_modal;
    if (kind < 1 || kind > 3) kind = 1;
    const ModalInfo &mi = g_modal_info[kind];
    float cw = 1080, ch = 560;
    float cx = (W - cw) / 2, cy = (H - ch) / 2;
    draw::panel(cx, cy, cw, ch);
    draw::text(cx + 40, cy + 26, 32, draw::TEXT, mi.title, true);
    draw_wrapped(cx + 40, cy + 88, 24, draw::TEXT, mi.l1, cw - 80, 30, 4);
    draw_wrapped(cx + 40, cy + 214, 23, kind == 3 ? draw::GOLD : draw::MUTED, mi.l2, cw - 80, 29, 3);
    draw_wrapped(cx + 40, cy + 308, 23, kind == 3 ? draw::MUTED : draw::GOLD, mi.l3, cw - 80, 29, 3);
    g_pre_guide_btn = {cx + 40, cy + ch - 104, cw - 80, 72};
    modal_action_btn(g_pre_guide_btn, ACT_SQUARE, "Open the guide", 1);
    modal_close_button(cx + cw - 44, cy + 44);
    Hint hints[] = {{ACT_SQUARE, "Open guide"}, {ACT_CROSS, "Close"}, {ACT_CIRCLE, "Close"}};
    draw_bottom(hints, 3, false);
}

void draw_confirm() {
    g_toast[0] = 0;
    scrim(190);
    int kind = g_confirm_kind;
    const char *title = "Confirm";
    char titlebuf[128];
    char body[512];
    const char *line2 = "";
    const char *warn = "";
    int btn_kind = 2;
    const char *yes_label = "Confirm";
    if (kind == 1) {
        snprintf(titlebuf, sizeof(titlebuf), "Install the exFAT driver?");
        snprintf(body, sizeof(body),
                 "OunceKnife will verify the firmware on the SD card and feed it to the console's SystemUpdate service over a local loopback connection.");
        line2 = "The console flashes the exFAT driver; reboot when it finishes.";
        warn = "Do not power off the console while the install runs.";
        yes_label = "Install";
    } else if (kind == 2) {
        const char *glabel = "game";
        const char *gkey = "Game";
        const char *pklabel = "save";
        const char *pkgfolder = "";
        const char *tlabel = "";
        int gsel = g_save_game_sel;
        int tsel = ok_save_target_selected();
        if (tsel >= 0) tlabel = ok_save_target_label(tsel);
        if (gsel >= 0 && gsel < ok_save_game_count()) {
            glabel = ok_save_game_display(gsel);
            gkey = ok_save_game_folder_name(gsel);
            int psel = ok_save_package_selected();
            if (psel >= 0 && ok_save_package_count(gsel) > 0) {
                pklabel = ok_save_package_label(gsel, psel);
                pkgfolder = ok_save_package_rel_path(gsel, psel);
                if (!pkgfolder[0]) pkgfolder = ok_save_package_folder_name(gsel, psel);
            }
        }
        snprintf(titlebuf, sizeof(titlebuf), "Install \"%.80s\"?", pklabel);
        if (pkgfolder[0] && tlabel[0])
            snprintf(body, sizeof(body),
                     "The selected save container (%.56s) for %s will be replaced by \"%.68s\" (Save/%s/).",
                     tlabel, glabel, pklabel, pkgfolder);
        else if (pkgfolder[0])
            snprintf(body, sizeof(body),
                     "The existing %s save container on this console will be replaced by \"%.68s\" (Save/%s/).",
                     glabel, pklabel, pkgfolder);
        else
            snprintf(body, sizeof(body),
                     "The existing %s save container on this console will be replaced by \"%.68s\" (Save/%s/).",
                     glabel, pklabel, gkey);
        line2 = "A recovery copy of the current save is made under /backups/ first.";
        warn = "Only the selected user's save container is changed.";
        yes_label = "Install";
    } else if (kind == 3) {
        snprintf(titlebuf, sizeof(titlebuf), "Erase blacklist.json?");
        if (g_bl_st.bcat_save_edited) {
            snprintf(body, sizeof(body),
                     "The current BCAT copy is edited, not delivered by Nintendo, so it is not backed up again. The existing original backup is kept. %s with a higher version will be written to the BCAT save.",
                     g_bl_st.payload_present ? "Blacklist/payload.json" : "An empty blacklist.json");
        } else {
            snprintf(body, sizeof(body),
                     "The active blacklist lists %d title%s. A full backup of the BCAT delivery cache save and the blacklist copies is written to Blacklist/backup/<timestamp>/ first, then %s is written to the BCAT save.",
                     ok_blacklist_record_count(), ok_blacklist_record_count() == 1 ? "" : "s",
                     g_bl_st.payload_present ? "Blacklist/payload.json" : "an empty blacklist.json");
        }
        line2 = "Writing the BCAT blacklist may lead to a console ban. Changes persist across reboots.";
        warn = "Reboot the Switch 2 afterwards.";
        yes_label = "Erase";
    } else if (kind == 4) {
        snprintf(titlebuf, sizeof(titlebuf), "Restore the latest backup?");
        snprintf(body, sizeof(body),
                 "The most recent backup in Blacklist/backup/ is restored into the BCAT delivery cache save (a created blacklist.json is removed instead).");
        line2 = "The current BCAT blacklist copy is replaced by the backup.";
        warn = "Reboot the Switch 2 afterwards.";
        yes_label = "Restore";
    }
    title = titlebuf;
    float cw = 1080, ch = 500;
    float cx = (W - cw) / 2, cy = (H - ch) / 2;
    draw::panel(cx, cy, cw, ch);
    draw::text(cx + 40, cy + 26, 32, draw::TEXT, title, true);
    draw_wrapped(cx + 40, cy + 88, 24, draw::TEXT, body, cw - 80, 30, 4);
    draw_wrapped(cx + 40, cy + 214, 23, (kind == 3 || kind == 1) ? draw::GOLD : draw::MUTED, line2, cw - 80, 29, 3);
    draw_wrapped(cx + 40, cy + 292, 22, draw::MUTED, warn, cw - 80, 28, 2);
    float bw = (cw - 80 - 20) / 2, by = cy + ch - 104, bh = 72;
    g_confirm_yes = {cx + 40, by, bw, bh};
    g_confirm_no = {cx + 40 + bw + 20, by, bw, bh};
    modal_action_btn(g_confirm_yes, ACT_CROSS, yes_label, btn_kind);
    modal_action_btn(g_confirm_no, ACT_CIRCLE, "Cancel", 0);
    Hint hints[] = {{ACT_CROSS, "Confirm"}, {ACT_CIRCLE, "Cancel"}};
    draw_bottom(hints, 2, false);
}

// ---------------------------------------------------------------- input
void set_tab(Tab t);

void confirm_accept() {
    int k = g_confirm_kind;
    g_confirm = false;
    if (k == 1) {
        if (ok_exfat_ready()) ok_exfat_start(); else set_toast("Fix the red checks first");
    } else if (k == 2) {
        OkSavePreflight p{};
        if (ok_save_preflight(&p) && p.ready) ok_save_start(); else set_toast("Fix the red checks first");
    } else if (k == 3) {
        if (ok_blacklist_ready_to_erase()) { g_bl_last_action = 1; ok_blacklist_start_erase(); }
        else set_toast("BCAT save not available");
    } else if (k == 4) {
        if (ok_blacklist_can_restore()) { g_bl_last_action = 3; ok_blacklist_start_restore_latest(); }
        else set_toast("No backup to restore");
    }
}

void set_tab(Tab t) {
    if (t == g_tab) return;
    if (g_tab == TAB_EXFAT) { if (ok_exfat_busy()) ok_exfat_stop(); }
    if (g_tab == TAB_SAVE) { if (ok_save_busy()) ok_save_stop(); }
    if (g_tab == TAB_BLACKLIST) { if (ok_blacklist_busy()) ok_blacklist_stop(); }
    g_tab = t;
    if (g_tab == TAB_EXFAT) {
        if (!(g_pre_seen & 1u)) { g_pre_seen |= 1u; g_pre_modal = 1; g_pre_guide_doc = 0; }
        if (!ok_exfat_busy()) { ok_exfat_refresh(); cache_exfat(); }
    } else if (g_tab == TAB_SAVE) {
        if (!(g_pre_seen & 2u)) { g_pre_seen |= 2u; g_pre_modal = 2; g_pre_guide_doc = 1; }
        if (!ok_save_busy()) { ok_save_refresh(); cache_save(); g_save_focus = 0; }
    } else if (g_tab == TAB_BLACKLIST) {
        if (!(g_pre_seen & 4u)) { g_pre_seen |= 4u; g_pre_modal = 3; g_pre_guide_doc = 2; }
        if (!ok_blacklist_busy()) { ok_blacklist_refresh(); cache_blacklist(); }
    }
    g_prev_tab = g_tab;
}

void handle_input(const Input &in) {
    if (in.minus) {
        if (g_menu == MENU_NONE) { g_menu = MENU_ROOT; g_menu_sel = 0; }
        return;
    }
    if (g_pre_modal) {
        if (in.y && g_pre_guide_doc >= 0) { open_help_doc(g_pre_guide_doc); g_menu = MENU_DOC; g_pre_modal = 0; return; }
        if (in.touch) {
            if (g_pre_guide_btn.hit(in.tx, in.ty) && g_pre_guide_doc >= 0) {
                open_help_doc(g_pre_guide_doc); g_menu = MENU_DOC; g_pre_modal = 0; return;
            }
            g_pre_modal = 0; return;
        }
        if (in.a || in.b) g_pre_modal = 0;
        return;
    }
    if (g_confirm) {
        if (in.a || (in.touch && g_confirm_yes.hit(in.tx, in.ty))) { confirm_accept(); return; }
        if (in.b || (in.touch && g_confirm_no.hit(in.tx, in.ty))) { g_confirm = false; return; }
        return;
    }
    if (g_tab != TAB_HOME) {
        if (in.b) { set_tab(TAB_HOME); return; }
        if (in.l || in.r) {
            if (tab_busy()) { set_toast("Please wait for the current operation to finish"); return; }
            static const Tab order[] = {TAB_EXFAT, TAB_SAVE, TAB_BLACKLIST};
            int cur = 0;
            for (int i = 0; i < 3; i++) if (order[i] == g_tab) { cur = i; break; }
            int nx = in.r ? (cur + 1) % 3 : (cur + 2) % 3;
            set_tab(order[nx]);
            return;
        }
    }

    switch (g_tab) {
        case TAB_HOME: {
            if (in.left) g_home_sel = (g_home_sel + 2) % 3;
            if (in.right) g_home_sel = (g_home_sel + 1) % 3;
            if (in.a) set_tab((Tab)(TAB_EXFAT + g_home_sel));
            if (in.touch) {
                for (int i = 0; i < 3; i++)
                    if (g_home_rects[i].hit(in.tx, in.ty)) { g_home_sel = i; set_tab((Tab)(TAB_EXFAT + i)); break; }
            }
            break;
        }
        case TAB_EXFAT: {
            OkExfatPhase ph = ok_exfat_phase();
            if (ph == OK_EXFAT_PHASE_IDLE) {
                if (in.x) {
                    ok_exfat_refresh(); cache_exfat(); set_toast("Re-scanned exfat/"); break;
                }
                int n = ok_exfat_fw_count();
                if (n > 0) {
                    if (g_exfat_sel >= n) g_exfat_sel = n - 1;
                    if (g_exfat_sel < 0) g_exfat_sel = 0;
                    bool changed = false;
                    if (in.up) { g_exfat_sel = (g_exfat_sel + n - 1) % n; changed = true; }
                    if (in.down) { g_exfat_sel = (g_exfat_sel + 1) % n; changed = true; }
                    if (changed) { ok_exfat_select_fw(g_exfat_sel); cache_exfat(); set_toast("Selected %s", ok_exfat_fw_name(g_exfat_sel)); }
                    if (in.touch) {
                        if (g_exfat_act_rects[0].hit(in.tx, in.ty)) { /* handled below */ }
                        else for (int i = 0; i < n && i < 16; i++)
                            if (g_exfat_fw_rects[i].hit(in.tx, in.ty)) {
                                g_exfat_sel = i; ok_exfat_select_fw(i); cache_exfat(); break;
                            }
                    }
                }
                bool ready = exfat_ui_ready();
                bool want_start = (in.a || (in.touch && g_exfat_act_rects[0].hit(in.tx, in.ty)));
                if (want_start) {
                    if (ready) { g_confirm = true; g_confirm_kind = 1; }
                    else if (g_exfat_pf.already_exfat)
                        set_toast("exFAT driver is already installed - installer disabled");
                    else if (!g_exfat_pf.exfat_status_known)
                        set_toast("Cannot verify exFAT state - installer disabled");
                    else set_toast("Fix the red checks first");
                }
            } else if (ph == OK_EXFAT_PHASE_DONE || ph == OK_EXFAT_PHASE_ERROR) {
                bool ready = exfat_ui_ready();
                bool press = (in.a || (in.touch && g_exfat_act_rects[0].hit(in.tx, in.ty)));
                if (ph == OK_EXFAT_PHASE_DONE) {
                    if (press) set_tab(TAB_HOME);
                } else if (in.x) {
                    ok_exfat_refresh(); cache_exfat();
                } else if (press) {
                    if (ready) { g_confirm = true; g_confirm_kind = 1; }
                    else { ok_exfat_refresh(); cache_exfat(); set_toast("Fix the red checks first"); }
                }
            }
            break;
        }
        case TAB_SAVE: {
            OkSavePhase ph = ok_save_phase();
            if (ph == OK_SAVE_PHASE_IDLE) {
                if (in.x) {
                    ok_save_select_game(g_save_game_sel);
                    ok_save_refresh(); cache_save(); g_save_focus = 0;
                    set_toast("Re-scanned Save/ and installed saves"); break;
                }
                int gn = ok_save_game_count();
                int pn = ok_save_package_count(g_save_game_sel);
                int tn = ok_save_target_count();
                if (in.right) g_save_focus = (g_save_focus + 1) % 3;
                if (in.left) g_save_focus = (g_save_focus + 2) % 3;
                if (g_save_focus == 0) {
                    if (gn > 0 && (in.up || in.down)) {
                        int ni = (g_save_game_sel + (in.down ? 1 : gn - 1)) % gn;
                        save_select_game(ni);
                    }
                } else if (g_save_focus == 1 && pn > 0) {
                    if (in.up || in.down) {
                        int ni = (g_save_pkg_sel + (in.down ? 1 : pn - 1)) % pn;
                        save_select_package(ni);
                    }
                } else if (g_save_focus == 2 && tn > 0) {
                    if (in.up || in.down) {
                        int ni = (g_save_target_sel + (in.down ? 1 : tn - 1)) % tn;
                        save_select_target(ni);
                    }
                }
                if (in.touch) {
                    bool hit = false;
                    for (int i = 0; i < gn && i < OK_SAVE_MAX_GAMES; i++)
                        if (g_save_game_rects[i].hit(in.tx, in.ty)) {
                            g_save_focus = 0; save_select_game(i);
                            hit = true; break;
                        }
                    if (!hit)
                        for (int i = 0; i < pn && i < OK_SAVE_MAX_PACKAGES; i++)
                            if (g_save_pkg_rects[i].hit(in.tx, in.ty)) {
                                g_save_focus = 1; save_select_package(i); hit = true; break;
                            }
                    if (!hit)
                        for (int i = 0; i < tn && i < 32; i++)
                            if (g_save_target_rects[i].hit(in.tx, in.ty)) {
                                g_save_focus = 2;
                                save_select_target(i);
                                hit = true;
                                break;
                            }
                }
                bool ready = g_save_pf.ready;
                bool want = in.a || (in.touch && g_save_act_rects[0].hit(in.tx, in.ty));
                if (want) {
                    if (ready) { g_confirm = true; g_confirm_kind = 2; }
                    else set_toast("Fix the red checks first");
                }
            } else if (ph == OK_SAVE_PHASE_DONE || ph == OK_SAVE_PHASE_ERROR) {
                bool want = in.a || (in.touch && g_save_act_rects[0].hit(in.tx, in.ty));
                if (ph == OK_SAVE_PHASE_ERROR && in.x) {
                    ok_save_select_game(g_save_game_sel); ok_save_refresh(); cache_save();
                } else if (want) {
                    OkSavePreflight p{};
                    if (ok_save_preflight(&p) && p.ready) { g_confirm = true; g_confirm_kind = 2; }
                    else {
                        ok_save_select_game(g_save_game_sel); ok_save_refresh(); cache_save();
                        set_toast("Fix the red checks first");
                    }
                }
            }
            break;
        }
        case TAB_BLACKLIST: {
            OkBlacklistPhase ph = ok_blacklist_phase();
            if (ph == OK_BLACKLIST_PHASE_IDLE) {
                int rc = ok_blacklist_record_count();
                if (rc > 0 && (in.up || in.down)) {
                    g_bl_sel = (g_bl_sel + (in.down ? 1 : rc - 1)) % rc;
                }
                bool ready = ok_blacklist_ready_to_erase();
                bool can_restore = ok_blacklist_can_restore();
                bool erase = in.a || (in.touch && g_bl_act_rects[0].hit(in.tx, in.ty));
                bool backup = in.x || (in.touch && g_bl_act_rects[1].hit(in.tx, in.ty));
                bool restore = in.y || (in.touch && g_bl_act_rects[2].hit(in.tx, in.ty));
                if (erase) {
                    if (ready) { g_confirm = true; g_confirm_kind = 3; }
                    else set_toast("BCAT delivery cache save not available");
                } else if (backup) {
                    if (!ready) set_toast("BCAT delivery cache save not available");
                    else if (g_bl_st.bcat_save_edited)
                        set_toast("Current BCAT copy is already edited");
                    else { g_bl_last_action = 2; ok_blacklist_start_backup_only(); }
                } else if (restore) {
                    if (can_restore) { g_confirm = true; g_confirm_kind = 4; }
                    else set_toast("No backup to restore yet");
                }
            } else if (ph == OK_BLACKLIST_PHASE_DONE || ph == OK_BLACKLIST_PHASE_ERROR) {
                bool press = in.a || (in.touch && g_bl_act_rects[0].hit(in.tx, in.ty));
                if (press) { ok_blacklist_refresh(); cache_blacklist(); }
                else if (ph == OK_BLACKLIST_PHASE_ERROR && in.x) { ok_blacklist_refresh(); cache_blacklist(); }
            }
            break;
        }
    }
}

}  // namespace

extern "C" int ok_ui_run(void) {
    if (!gfx_init()) { gfx_shutdown(); return 1; }
    rescan_all();
    g_prev_exfat = ok_exfat_phase();
    g_prev_save = ok_save_phase();
    g_prev_bl = ok_blacklist_phase();

    while (!g_quit) {
        Input in = poll_input();
        if (g_quit) break;
        if (g_menu != MENU_NONE) {
            menu_input(in);
        } else {
            if (in.plus_held) {
                if (g_plus_start == 0) g_plus_start = ticks_ms();
                else if (ticks_ms() - g_plus_start >= 2000) { g_plus_start = 0; g_quit = true; }
            } else {
                g_plus_start = 0;
            }
            handle_input(in);
        }
        sync_phases();

        frame_begin();
        draw::rect(0, 0, W, H, draw::BG, 0);
        draw_top();
        switch (g_tab) {
            case TAB_HOME: draw_home(); break;
            case TAB_EXFAT: draw_exfat(); break;
            case TAB_SAVE: draw_save(); break;
            case TAB_BLACKLIST: draw_blacklist(); break;
        }
        if (g_menu != MENU_NONE) draw_menu();
        if (g_pre_modal) draw_pre_modal();
        if (g_confirm) draw_confirm();
        draw_toast();
        frame_end();
        svcSleepThread(16000000ull);
    }

    if (ok_exfat_busy()) ok_exfat_stop();
    if (ok_save_busy()) ok_save_stop();
    if (ok_blacklist_busy()) ok_blacklist_stop();
    gfx_shutdown();
    return 0;
}

extern "C" int ok_ui_run_version_block(const OkSystemInfo *info) {
    if (!gfx_init()) { gfx_shutdown(); return 1; }

    char detected[192];
    if (info && info->detected && info->display[0]) {
        const char *src = !strcmp(info->source, "setsys") ? "set:sys"
                        : !strcmp(info->source, "hosversion") ? "libnx hosversion" : "";
        if (src[0]) snprintf(detected, sizeof detected, "%s (%s)", info->display, src);
        else snprintf(detected, sizeof detected, "%s", info->display);
    } else if (info && info->detected) {
        snprintf(detected, sizeof detected, "%u.%u.%u", info->major, info->minor, info->micro);
    } else {
        snprintf(detected, sizeof detected, "unknown (system version query failed)");
    }

    while (true) {
        Input in = poll_input();
        if (g_quit) break;
        if (in.a || in.b || in.plus || in.minus || in.touch) break;

        frame_begin();
        draw::rect(0, 0, W, H, draw::BG, 0);
        draw::wordmark(MARGIN, 24, 48);

        const float pw = 1280, ph = 580;
        const float px = (W - pw) / 2, py = (H - ph) / 2 + 20;
        draw::panel(px, py, pw, ph);

        draw::rect(px + 48, py + 48, 96, 96, IM_COL32(255, 107, 107, 26), 24);
        draw::frame(px + 48, py + 48, 96, 96, IM_COL32(255, 107, 107, 130), 24, 1.6f);
        draw::text(px + 48 + 39, py + 48 + 20, 58, draw::ERR, "!", true);
        draw::text(px + 176, py + 50, 22, draw::GOLD, "SYSTEM VERSION CHECK", true);
        draw::text(px + 176, py + 84, 42, draw::TEXT, "Unsupported system version", true);

        float y = py + 202;
        draw::text(px + 48, y, 28, draw::TEXT,
                   "OunceKnife only runs on Nintendo Switch 2 system version 23.0.1.", true);
        y += 66;
        char line[192];
        snprintf(line, sizeof line, "Detected: %s", detected);
        draw::text(px + 48, y, 27, draw::GOLD, line);
        y += 44;
        snprintf(line, sizeof line, "Required: %s", OK_SYSTEM_REQ_STRING);
        draw::text(px + 48, y, 26, draw::MUTED, line);
        y += 72;

        draw::rect(px + 48, y, pw - 96, 108, IM_COL32(255, 107, 107, 22), 12);
        draw::frame(px + 48, y, pw - 96, 108, IM_COL32(255, 107, 107, 120), 12, 1.4f);
        draw::text(px + 72, y + 18, 26, draw::ERR,
                   "Nothing was changed on this console.", true);
        draw::text(px + 72, y + 58, 22, draw::MUTED,
                   "Update the system to 23.0.1, then launch OunceKnife again.");
        y += 140;
        draw::text(px + 48, y, 21, draw::MUTED, "Press A / B / + to exit.");

        draw::rect(0, H - 86, W, 86, draw::PANEL, 0);
        draw::rect(0, H - 86, W, 1.5f, draw::LINE, 0);
        draw::text(MARGIN, H - 56, 24, draw::MUTED,
                   "OunceKnife cannot continue on this system version.", true);
        draw::text(W - MARGIN - 230, H - 56, 24, draw::TEXT, "A / B / + - Exit", true);
        frame_end();
        svcSleepThread(16000000ull);
    }
    gfx_shutdown();
    return 1;
}
