// Host harness: runs the real OunceKnife ui.cpp + gfx.cpp + imgui_shim.cpp
// against stub libnx + mock backends, scripted input, and captures PPM frames.
#include "switch.h"
#include "mock_backends.h"
#include "preload.h"
#include "ui.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>

struct Frame {
    u64 buttons = 0;
    bool apply = false;
    MockState state{};
    const char *capture = nullptr;
};

static std::vector<Frame> g_frames;
static size_t g_frame_index = 0;
static u64 g_cur_buttons = 0;
static const char *g_capture = nullptr;
static bool g_stop_after = false;
static std::string g_outdir = "tools/preview";
static NWindow g_win;
static std::vector<uint32_t> g_pixels(1920 * 1080);

extern "C" {

void padConfigureInput(u32 id, u64 style) { (void)id; (void)style; }
void padInitializeDefault(PadState *p) { if (p) p->buttons = 0; }
void padUpdate(PadState *p) {
    (void)p;
    g_capture = nullptr;
    if (g_frame_index < g_frames.size()) {
        const Frame &f = g_frames[g_frame_index];
        if (f.apply) g_mock = f.state;
        g_cur_buttons = f.buttons;
        g_capture = f.capture;
    } else {
        g_cur_buttons = 0;
        g_stop_after = true;
    }
    g_frame_index++;
}
u64 padGetButtons(const PadState *p) { (void)p; return g_cur_buttons; }
Result hidInitializeTouchScreen(void) { return 0; }
int hidGetTouchScreenStates(HidTouchScreenState *state, size_t count) {
    (void)state; (void)count; return 0;
}
NWindow *nwindowGetDefault(void) { return &g_win; }
Result framebufferCreate(Framebuffer *fb, NWindow *win, u32 w, u32 h, u32 fmt, u32 nb) {
    (void)win; (void)fmt; (void)nb;
    if (fb) { fb->width = (int)w; fb->height = (int)h; }
    return 0;
}
Result framebufferMakeLinear(Framebuffer *fb) { (void)fb; return 0; }
void framebufferClose(Framebuffer *fb) { (void)fb; }
void *framebufferBegin(Framebuffer *fb, u32 *stride) {
    (void)fb;
    if (stride) *stride = 1920 * 4;
    return g_pixels.data();
}
void framebufferEnd(Framebuffer *fb) {
    (void)fb;
    if (g_capture && g_capture[0]) {
        std::string path = g_outdir + "/" + g_capture + ".ppm";
        FILE *o = fopen(path.c_str(), "wb");
        if (o) {
            int w = 1920, h = 1080;
            fprintf(o, "P6\n%d %d\n255\n", w, h);
            std::vector<unsigned char> row((size_t)w * 3);
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    uint32_t c = g_pixels[(size_t)y * w + x];
                    row[x * 3 + 0] = (unsigned char)(c & 0xFF);
                    row[x * 3 + 1] = (unsigned char)((c >> 8) & 0xFF);
                    row[x * 3 + 2] = (unsigned char)((c >> 16) & 0xFF);
                }
                fwrite(row.data(), 1, row.size(), o);
            }
            fclose(o);
            printf("wrote %s\n", path.c_str());
        }
    }
    if (g_frame_index >= g_frames.size()) g_stop_after = true;
}
AppletOperationMode appletGetOperationMode(void) { return AppletOperationMode_Console; }
bool appletMainLoop(void) { return !g_stop_after; }
u64 armGetSystemTick(void) { return (u64)g_frame_index * 30720000ULL + 123456ULL; }
u64 armTicksToNs(u64 tick) { return tick * 52ULL; }
void svcSleepThread(u64 ns) { (void)ns; }

}  // extern "C"

static const char *LOG_EX_VERIFY =
    "keys: loaded sdmc:/switch/OunceKnife/exfat/prod.keys\n"
    "keys: found Switch 1 ns NCA: nx1_fw/010000000000001f.nca\n"
    "keys: extracted & verified hmac_key in RAM from Switch 1 ns NCA!\n"
    "Built & signed DeliveryInfo: ver=0x00000000 sysup=0x0100000000001000 has_exfat=1\n"
    "Firmware VALIDATED: 12 sub-metas + 44 content NCAs (4608.0 MB) SHA-256 OK!";

static const char *LOG_EX_STREAM =
    "Loopback nim server listening on 0.0.0.0:55556\n"
    "nssuOpenSystemUpdateControl: rc=0x0\n"
    "nim: cmd1 GetMetaPackagedContentInfo tid=0x0100000000000809 ver=0x0 type=3\n"
    "nim: [3] sent 2097152 B (total 2315255808 / 4831838208 B)";

static const char *LOG_SAVE =
    "SAVE folder validated: 14 entries, 2468123 bytes\n"
    "Backup created: sdmc:/switch/OunceKnife/Save/backup/Minecraft-20261226-153000\n"
    "Clearing target save root...\n"
    "Writing world/level.dat (84512 bytes)...\n"
    "Writing world/region/r.0.0.mca (1920448 bytes)...";

static const char *LOG_BL =
    "System data 0400000000000828: blacklist.json 412 bytes, version 7\n"
    "BCAT 040000000000102E via bcat:s: blacklist.json 388 bytes, version 9\n"
    "Backup written: sdmc:/switch/OunceKnife/Blacklist/backup/20261226-153000\n"
    "Writing 26 bytes to BCAT save /directories/blacklist/files/blacklist.json\n"
    "BCAT meta updated; commit OK";

int main(int argc, char **argv) {
    if (argc > 1) g_outdir = argv[1];

    // SD paths for the embedded help docs.
    mkdir("sdmc:", 0777);
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/OunceKnife", 0777);
    mkdir("sdmc:/switch/OunceKnife/Help", 0777);
    preload_docs();

    // ---- base mock states ----
    MockState base{};
    base.ex_pf.nssu_ok = true;
    base.ex_pf.already_exfat = false;
    base.ex_pf.exfat_status_known = true;
    base.ex_pf.fw_folder_ok = true;
    base.ex_pf.firmware_ok = true;
    base.ex_pf.firmware_has_exfat = true;
    base.ex_pf.firmware_is_23_0_1 = true;
    base.ex_pf.keys_ok = true;
    base.ex_pf.sw1_fw_ok = true;
    base.ex_pf.fw_count = 1;
    snprintf(base.ex_pf.firmware_name, sizeof(base.ex_pf.firmware_name), "NX2_23_0_1");
    base.ex_fw_count = 1;
    base.ex_sel = 0;
    base.ex_phase = OK_EXFAT_PHASE_IDLE;
    base.ex_busy = false;
    base.ex_status = "1 firmware folder ready to check";

    base.save_pf.folder_ok = true;
    base.save_pf.title_ok = true;
    base.save_pf.save_exists = true;
    base.save_pf.game_closed = true;
    base.save_pf.target_selected = true;
    base.save_pf.ready = true;
    base.save_pf.file_count = 14;
    base.save_pf.bytes = 2468123;
    base.save_pf.target_count = 2;
    snprintf(base.save_pf.message, sizeof(base.save_pf.message), "Ready to write.");
    base.save_game_sel = 0;
    base.save_target_count = 2;
    base.save_target_sel = 0;
    base.save_target_labels[0] = "Herbrax - 2.3 MB";
    base.save_target_labels[1] = "Player 2 - 1.1 MB";
    base.save_target_labels[2] = "";
    base.save_target_labels[3] = "";
    base.save_game_has[0] = true; base.save_game_has[1] = false; base.save_game_has[2] = true;
    base.save_game_files[0] = 14; base.save_game_files[1] = 0; base.save_game_files[2] = 27;
    base.save_pkg_count[0] = 1;
    base.save_pkg_count[1] = 0;
    base.save_pkg_count[2] = 2;
    base.save_pkg_labels[0][0] = "Minecraft Exploit Save v1.0";
    base.save_pkg_folders[0][0] = "0100D71004694000/Minecraft Exploit Save v1.0";
    base.save_pkg_labels[2][0] = "KaiHEN Persist Save v1.1 - Civ7";
    base.save_pkg_folders[2][0] = "0100c3601518c000/KaiHEN Persist Save v1.1";
    base.save_pkg_labels[2][1] = "RemoteJSLoader v1.0 - Civ7";
    base.save_pkg_folders[2][1] = "0100c3601518c000/RemoteJSLoader v1.0";
    base.save_pkg_sel = 0;
    base.save_phase = OK_SAVE_PHASE_IDLE;

    base.bl_st.sysdata_ok = true;
    base.bl_st.sysdata_has_version = true;
    base.bl_st.sysdata_version = 7;
    base.bl_st.bcat_ok = true;
    base.bl_st.bcat_has_version = true;
    base.bl_st.bcat_version = 9;
    base.bl_st.bcat_save_found = true;
    base.bl_st.bcat_save_has_blacklist = true;
    base.bl_st.bcat_save_has_version = true;
    base.bl_st.bcat_save_version = 9;
    base.bl_st.payload_present = false;
    base.bl_st.backups = 2;
    base.bl_st.blacklist_erased = false;
    base.bl_st.bcat_edited = false;
    base.bl_st.bcat_save_edited = false;
    base.bl_st.active_edited = false;
    base.bl_backup_skipped = false;
    snprintf(base.bl_st.detail, sizeof(base.bl_st.detail),
             "BCAT copy (version 9) is active over system data (version 7).");
    base.bl_active_source = 2;
    base.bl_active_has_version = true;
    base.bl_active_version = 9;
    base.bl_record_count = 3;
    strncpy(base.bl_records[0].application_id, "0x0100f2c0115b6000", sizeof(base.bl_records[0].application_id) - 1);
    strncpy(base.bl_records[0].title_name, "The Legend of Zelda: Tears of the Kingdom",
            sizeof(base.bl_records[0].title_name) - 1);
    strncpy(base.bl_records[0].function_id, "Launch", sizeof(base.bl_records[0].function_id) - 1);
    strncpy(base.bl_records[0].type, "Prohibited", sizeof(base.bl_records[0].type) - 1);
    strncpy(base.bl_records[1].application_id, "0x0100d71004694000", sizeof(base.bl_records[1].application_id) - 1);
    strncpy(base.bl_records[1].title_name, "Minecraft (Bedrock Edition)",
            sizeof(base.bl_records[1].title_name) - 1);
    strncpy(base.bl_records[1].function_id, "Launch", sizeof(base.bl_records[1].function_id) - 1);
    strncpy(base.bl_records[1].type, "Prohibited", sizeof(base.bl_records[1].type) - 1);
    strncpy(base.bl_records[2].application_id, "0x0100c3601518c000", sizeof(base.bl_records[2].application_id) - 1);
    strncpy(base.bl_records[2].title_name, "Sid Meier's Civilization VII",
            sizeof(base.bl_records[2].title_name) - 1);
    strncpy(base.bl_records[2].function_id, "HomeMenu", sizeof(base.bl_records[2].function_id) - 1);
    strncpy(base.bl_records[2].type, "Prohibited", sizeof(base.bl_records[2].type) - 1);
    base.bl_phase = OK_BLACKLIST_PHASE_IDLE;

    g_mock = base;
    MockState cur = base;

    auto push = [&](u64 buttons, const MockState *st, const char *cap) {
        Frame f;
        f.buttons = buttons;
        if (st) { f.apply = true; f.state = *st; }
        f.capture = cap;
        g_frames.push_back(f);
    };
    auto wait = [&](int n, const char *cap = nullptr) {
        for (int i = 0; i < n; i++) push(0, nullptr, (i == n - 1) ? cap : nullptr);
    };
    auto press = [&](u64 b, const char *cap = nullptr) {
        push(b, nullptr, cap);
        push(0, nullptr, nullptr);
    };

    // Unsupported system version gate (22.5.0) - blocking screen preview
    {
        g_frames.clear();
        g_frame_index = 0;
        g_stop_after = false;
        push(0, nullptr, nullptr);
        push(0, nullptr, "00_version_block");
        push(HidNpadButton_A, nullptr, nullptr);
        OkSystemInfo bad{};
        bad.detected = true;
        bad.major = 22; bad.minor = 5; bad.micro = 0;
        strncpy(bad.display, "22.5.0", sizeof(bad.display) - 1);
        strncpy(bad.source, "setsys", sizeof(bad.source) - 1);
        bad.supported = false;
        ok_ui_run_version_block(&bad);
        g_frames.clear();
        g_frame_index = 0;
        g_stop_after = false;
    }

    push(0, nullptr, nullptr);
    push(0, nullptr, "01_home");

    // Enter exFAT (first time -> modal)
    push(HidNpadButton_A, nullptr, "02_exfat_modal");
    push(0, nullptr, nullptr);
    // Close modal, capture preflight
    push(HidNpadButton_A, nullptr, "03_exfat_preflight");
    push(0, nullptr, nullptr);

    // exFAT already installed: installer is disabled
    {
        MockState m = cur;
        m.ex_pf.already_exfat = true;
        push(0, &m, nullptr);
        push(HidNpadButton_X, nullptr, "03b_exfat_already");
        push(0, nullptr, nullptr);
    }

    // Missing exfat pieces
    {
        MockState m = cur;
        m.ex_pf.keys_ok = false;
        m.ex_pf.firmware_has_exfat = false;
        push(0, &m, nullptr);
        push(HidNpadButton_X, nullptr, "04_exfat_missing");
        push(0, nullptr, nullptr);
    }
    // restore + rescan
    push(0, &cur, nullptr);
    push(HidNpadButton_X, nullptr, nullptr);
    push(0, nullptr, nullptr);

    // start -> confirm sheet
    push(HidNpadButton_A, nullptr, "05_exfat_confirm");
    push(0, nullptr, nullptr);

    // prepare verification numbers, accept
    {
        MockState m = cur;
        m.ex_vdone = 29; m.ex_vtotal = 44;
        m.ex_vbytes = 3221225472ULL; m.ex_vtotalb = 4831838208ULL;
        m.ex_log = LOG_EX_VERIFY;
        m.ex_status = "Checking firmware integrity...";
        push(0, &m, nullptr);
    }
    push(HidNpadButton_A, nullptr, "06_exfat_verifying");
    push(0, nullptr, nullptr);

    // streaming
    {
        MockState m = cur;
        m.ex_phase = OK_EXFAT_PHASE_STREAMING;
        m.ex_busy = true;
        m.ex_client = true;
        m.ex_meta = 21; m.ex_content = 19;
        m.ex_bytes = 2315255808ULL; m.ex_total = 4831838208ULL;
        m.ex_status = "Serving exFAT firmware via loopback nim";
        m.ex_log = LOG_EX_STREAM;
        push(0, &m, "07_exfat_streaming");
        cur = m;
    }
    // done
    {
        MockState m = cur;
        m.ex_phase = OK_EXFAT_PHASE_DONE;
        m.ex_busy = false;
        m.ex_status = "exFAT driver installed - reboot to enable exFAT";
        push(0, &m, "08_exfat_done");
        cur = m;
    }
    // Done screen now offers "Back to home"; leave it and switch to the Save tab.

    // ---- Save tab ----
    // ensure save/bl state ready + exfat idle for chip logic
    {
        MockState m = cur;
        m.ex_phase = OK_EXFAT_PHASE_IDLE;
        m.ex_busy = false;
        m.save_pf = base.save_pf;
        m.save_target_count = base.save_target_count;
        m.save_target_sel = 0;
        for (int i = 0; i < 4; i++) m.save_target_labels[i] = base.save_target_labels[i];
        m.save_phase = OK_SAVE_PHASE_IDLE;
        m.save_busy = false;
        m.save_game_sel = 0;
        m.save_verify = "";
        m.save_backup = "";
        push(0, &m, nullptr);
        cur = m;
    }
    push(HidNpadButton_R, nullptr, "09_save_modal");
    push(0, nullptr, nullptr);
    push(HidNpadButton_B, nullptr, "10_save_preflight");
    push(0, nullptr, nullptr);
    // Select Civilization VII to show its two save packages
    push(HidNpadButton_Down, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_Down, nullptr, "10b_save_civ7_packages");
    push(0, nullptr, nullptr);
    push(HidNpadButton_Up, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_Up, nullptr, nullptr);
    push(0, nullptr, nullptr);

    // no save yet state
    {
        MockState m = cur;
        m.save_pf.save_exists = false;
        m.save_pf.target_selected = false;
        m.save_pf.ready = false;
        m.save_pf.target_count = 0;
        snprintf(m.save_pf.message, sizeof(m.save_pf.message),
                 "No Minecraft save on this console. Launch the game once, then press X.");
        m.save_target_count = 0;
        push(0, &m, nullptr);
        push(HidNpadButton_X, nullptr, "11_save_nosave");
        push(0, nullptr, nullptr);
    }
    // restore ready state + rescan
    push(0, &cur, nullptr);
    push(HidNpadButton_X, nullptr, nullptr);
    push(0, nullptr, nullptr);
    // write -> confirm
    push(HidNpadButton_A, nullptr, "12_save_confirm");
    push(0, nullptr, nullptr);

    // writing
    {
        MockState m = cur;
        m.save_phase = OK_SAVE_PHASE_WRITING;
        m.save_busy = true;
        m.save_step = 7; m.save_total = 18;
        m.save_bytes_done = 1200000ULL; m.save_bytes_total = 2468123ULL;
        m.save_status = "Writing world/region/r.0.0.mca";
        m.save_log = LOG_SAVE;
        m.save_backup = "sdmc:/switch/OunceKnife/Save/backup/Minecraft-20261226-153000";
        push(0, &m, nullptr);
        push(0, nullptr, nullptr);
    }
    press(HidNpadButton_A, nullptr); // accept confirm -> mock starts SCANNING
    {
        MockState m = cur;
        m.save_phase = OK_SAVE_PHASE_WRITING;
        m.save_busy = true;
        m.save_step = 7; m.save_total = 18;
        m.save_bytes_done = 1200000ULL; m.save_bytes_total = 2468123ULL;
        m.save_status = "Writing world/region/r.0.0.mca";
        m.save_log = LOG_SAVE;
        m.save_backup = "sdmc:/switch/OunceKnife/Save/backup/Minecraft-20261226-153000";
        push(0, &m, "13_save_writing");
        cur = m;
    }
    {
        MockState m = cur;
        m.save_phase = OK_SAVE_PHASE_DONE;
        m.save_busy = false;
        m.save_verify = "SHA-256 OK - 14 files, 2468123 bytes";
        m.save_status = "Save committed and verified";
        push(0, &m, "14_save_done");
        cur = m;
    }

    // ---- Blacklist tab ----
    {
        MockState m = cur;
        m.save_phase = OK_SAVE_PHASE_IDLE;
        m.save_busy = false;
        m.bl_st = base.bl_st;
        m.bl_phase = OK_BLACKLIST_PHASE_IDLE;
        m.bl_busy = false;
        push(0, &m, nullptr);
        cur = m;
    }
    push(HidNpadButton_R, nullptr, "15_blacklist_modal");
    push(0, nullptr, nullptr);
    push(HidNpadButton_B, nullptr, "16_blacklist_preflight");
    push(0, nullptr, nullptr);
    push(HidNpadButton_A, nullptr, "17_blacklist_confirm");
    push(0, nullptr, nullptr);
    press(HidNpadButton_A, nullptr);
    {
        MockState m = cur;
        m.bl_phase = OK_BLACKLIST_PHASE_ERASING;
        m.bl_busy = true;
        m.bl_status = "Writing blacklist.json (version 10) and updating BCAT meta...";
        m.bl_log = LOG_BL;
        m.bl_backup = "sdmc:/switch/OunceKnife/Blacklist/backup/20261226-153000";
        push(0, &m, "18_blacklist_working");
        cur = m;
    }
    {
        MockState m = cur;
        m.bl_phase = OK_BLACKLIST_PHASE_DONE;
        m.bl_busy = false;
        m.bl_st.bcat_save_has_blacklist = true;
        m.bl_st.bcat_save_has_version = true;
        m.bl_st.bcat_save_version = 10;
        m.bl_st.bcat_version = 10;
        m.bl_st.bcat_edited = true;
        m.bl_st.bcat_save_edited = true;
        m.bl_st.active_edited = true;
        m.bl_st.blacklist_erased = false;
        m.bl_st.backups = 3;
        m.bl_record_count = 0;
        m.bl_active_source = 2;
        m.bl_active_version = 10;
        m.bl_status = "Erased - reboot to apply";
        push(0, &m, "19_blacklist_done");
        cur = m;
    }
    // Back to the viewer after erase: empty OunceKnife-edited BCAT v10 active
    {
        MockState m = cur;
        m.bl_phase = OK_BLACKLIST_PHASE_IDLE;
        m.bl_busy = false;
        m.bl_record_count = 0;
        m.bl_active_source = 2;
        m.bl_active_version = 10;
        m.bl_st.bcat_version = 10;
        m.bl_st.bcat_has_version = true;
        m.bl_st.bcat_save_has_blacklist = true;
        m.bl_st.bcat_save_has_version = true;
        m.bl_st.bcat_save_version = 10;
        m.bl_st.bcat_edited = true;
        m.bl_st.bcat_save_edited = true;
        m.bl_st.active_edited = true;
        m.bl_st.blacklist_erased = false;
        push(0, &m, "19b_blacklist_after_erase");
        push(0, nullptr, nullptr);
        // Pressing erase again on an OunceKnife-edited copy warns that no new backup will be made.
        push(HidNpadButton_A, nullptr, "19c_blacklist_edited_confirm");
        push(0, nullptr, nullptr);
        push(HidNpadButton_B, nullptr, nullptr);
        push(0, nullptr, nullptr);
        cur = m;
    }

    // ---- Menu + Help + guide ----
    push(HidNpadButton_Minus, nullptr, "20_menu");
    push(0, nullptr, nullptr);
    push(HidNpadButton_Down, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_A, nullptr, "21_help_list");
    push(0, nullptr, nullptr);
    push(HidNpadButton_A, nullptr, "22_guide_exfat");
    push(0, nullptr, nullptr);
    push(HidNpadButton_B, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_B, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_Down, nullptr, nullptr);
    push(0, nullptr, nullptr);
    push(HidNpadButton_A, nullptr, "23_about");
    push(0, nullptr, nullptr);

    int rc = ok_ui_run();
    return rc;
}
