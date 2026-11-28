// PC cloud saves (runtime/cloud_ui.h): JianguoYun WebDAV through the Rust library. The panel is drawn inside the
// ordinary overlay frame, so it has the same mouse/keyboard handling as Settings and the encyclopedia.
#include "cloud_ui.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir_one(p) _mkdir(p)
#else
#include <unistd.h>
#define mkdir_one(p) mkdir(p, 0755)
#endif

#include "imgui.h"
#include "cloud.h"
#include "config.h"
#include "save_layout.h"
#include "settings_locale.h"

static std::atomic<bool> g_open{false};
static std::atomic<bool> g_busy{false};
static std::mutex g_lock;
static std::string g_status;
static std::vector<CloudItem> g_items;

static char g_email[128], g_password[128];

static void mkdirs(const char *path) {
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *q = tmp + 1; *q; q++)
        if (*q == '/' || *q == '\\') {
            char c = *q;
            *q = 0;
            mkdir_one(tmp);
            *q = c;
        }
    mkdir_one(tmp);
}

static void load_ini(void) {
    FILE *f = fopen("cloud.ini", "rb");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "email=", 6)) snprintf(g_email, sizeof g_email, "%s", line + 6);
        else if (!strncmp(line, "password=", 9)) snprintf(g_password, sizeof g_password, "%s", line + 9);
    }
    fclose(f);
}

static void save_ini(void) {
    FILE *f = fopen("cloud.ini.tmp", "wb");
    if (!f) return;
    fprintf(f, "email=%s\npassword=%s\n", g_email, g_password);
    fclose(f);
    remove("cloud.ini");
    rename("cloud.ini.tmp", "cloud.ini");
}

static void set_status(const char *s) {
    std::lock_guard<std::mutex> l(g_lock);
    g_status = s ? s : "";
}

static std::string save_file(void) {
    char slot[1200];
    save_layout_slot("save_0", slot, sizeof slot);
    return std::string(slot) + "/system";
}

static void start_test(void) {
    if (g_busy.exchange(true)) return;
    save_ini();
    std::string user = g_email, pass = g_password;
    std::thread([user, pass]() {
        char why[512] = "";
        int r = cloud_test(user.c_str(), pass.c_str(), why, sizeof why);
        set_status(r == 0 ? settings_text(config_language(), "Connected to JianguoYun.")
                          : (why[0] ? why : "Connection failed."));
        g_busy = false;
    }).detach();
}

static void start_list(void) {
    if (g_busy.exchange(true)) return;
    save_ini();
    std::string user = g_email, pass = g_password;
    std::thread([user, pass]() {
        CloudItem items[200];
        int count = 0;
        char why[512] = "";
        int r = cloud_list(user.c_str(), pass.c_str(), items, 200, &count, why, sizeof why);
        {
            std::lock_guard<std::mutex> l(g_lock);
            g_items.assign(items, items + (r == 0 && count > 0 ? count : 0));
            g_status = r == 0 ? (count ? "Cloud saves loaded." : "No cloud saves yet.") : (why[0] ? why : "Could not list the cloud folder.");
        }
        g_busy = false;
    }).detach();
}

static void start_upload(void) {
    if (g_busy.exchange(true)) return;
    save_ini();
    std::string user = g_email, pass = g_password, path = save_file();
    char stamp[64];
    time_t now = time(nullptr);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    strftime(stamp, sizeof stamp, "PC_MHGU_%Y%m%d_%H%M%S.zip", &tm);
    std::string name = stamp;
    std::thread([user, pass, path, name]() {
        char why[512] = "";
        int r = cloud_upload(user.c_str(), pass.c_str(), path.c_str(), name.c_str(), why, sizeof why);
        set_status(r == 0 ? "Uploaded and read back: the cloud save matches." : (why[0] ? why : "Upload failed."));
        g_busy = false;
    }).detach();
}

static void start_download(const std::string &name) {
    if (g_busy.exchange(true)) return;
    save_ini();
    std::string user = g_email, pass = g_password;
    char slot[1200];
    save_layout_slot("save_0", slot, sizeof slot);
    mkdirs(slot);
    std::string pending = std::string(slot) + "/.cloud-pending";
    std::thread([user, pass, name, pending]() {
        char why[512] = "";
        int r = cloud_download(user.c_str(), pass.c_str(), name.c_str(), pending.c_str(), why, sizeof why);
        set_status(r == 0 ? "Downloaded and verified. Restart the game to apply it (Settings > Restart)."
                          : (why[0] ? why : "Download failed."));
        g_busy = false;
    }).detach();
}

void cloud_show(void) {
    load_ini();
    g_open = true;
}

void cloud_hide(void) { g_open = false; }
bool cloud_visible(void) { return g_open; }

void cloud_draw(float width, float height) {
    if (!g_open) return;
    const float w = width * .78f, h = height * .82f;
    ImGui::SetNextWindowPos(ImVec2((width - w) * .5f, (height - h) * .5f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    bool open = true;
    ImGui::Begin("Cloud saves", &open, ImGuiWindowFlags_NoCollapse);
    if (!open) g_open = false;

    ImGui::TextWrapped("%s", settings_text(config_language(),
        "JianguoYun WebDAV. Use an application password, not your account password. The save is checked before it is "
        "written; a downloaded restore is applied at the next start."));
    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##email", "JianguoYun email", g_email, sizeof g_email);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##password", "Application password", g_password, sizeof g_password,
                             ImGuiInputTextFlags_Password);
    if (ImGui::Button("Test connection")) start_test();
    ImGui::SameLine();
    if (ImGui::Button("Upload current save")) start_upload();
    ImGui::SameLine();
    if (ImGui::Button("Refresh list")) start_list();
    if (g_busy) ImGui::SameLine(), ImGui::TextUnformatted("Working...");
    ImGui::Separator();

    std::vector<CloudItem> items;
    std::string status;
    {
        std::lock_guard<std::mutex> l(g_lock);
        items = g_items;
        status = g_status;
    }
    if (items.empty()) {
        ImGui::TextUnformatted(status.empty() ? "No cloud saves loaded. Press Refresh list." : status.c_str());
    } else {
        ImGui::TextUnformatted("Cloud saves (newest first)");
        if (ImGui::BeginTable("cloud-items", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                              ImVec2(0, h * .38f))) {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Date", ImGuiTableColumnFlags_WidthFixed, w * .22f);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, w * .09f);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, w * .16f);
            ImGui::TableHeadersRow();
            for (int i = 0; i < (int)items.size(); i++) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(items[i].name);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(items[i].modified);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f KB", items[i].size / 1024.0);
                ImGui::TableNextColumn();
                if (ImGui::Button((std::string("Download##") + std::to_string(i)).c_str()) && !g_busy)
                    start_download(items[i].name);
            }
            ImGui::EndTable();
        }
    }
    if (!status.empty() && !items.empty()) ImGui::TextWrapped("%s", status.c_str());
    ImGui::Separator();
    if (ImGui::Button("Close")) g_open = false;
    ImGui::End();
}
