// The PC program's update notice, as Android's (android/.../Notices.java): at most once a day, on a thread of its own, one
// plain GET of GitHub's latest release of the repository (no other data is sent: the request names itself by the
// repository's name, the same for every PC), its tag and its zip's size kept in the home's notices.txt (its text in
// notices_notes.txt); a newer tag than this version is shown before the game starts, at most once a day. F1, System,
// Check for updates ([Interface] Updates = off) turns both off. Offline, or any error: nothing is said.
//  - (1.2) Our release build updates itself (pc_update.h): the card says the version, its size and See changes, with
//    Update and Not now; Update downloads and checks it on a screen with a bar and Cancel, then the program closes, the
//    helper puts the new files in and opens it again, and the next start says so (pc_update_after). Any other build: View
//    opens the release page, Later goes on. The same file in MHXX, MH4U and MH3U for PC (pc_game.h names the game).
//
// Tests: MH4U_TEST_LATEST=<tag> keeps that tag as GitHub's answer, without asking it; MH4U_TEST_SHOT_DIR saves the notice
// to update_notice.png (unanswered); MH4U_TEST_ANSWER=<n> answers it with button n, unshown; MH4U_TEST_NO_EXPLORER only
// logs the page View would open. The updater's test build (PC_UPDATER_TEST) asks its own server and every start checks.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "app_settings.h"
#include "app_version.h"
#include "common/utf8.h"
#include "pc_app.h"
#include "pc_update.h"
#if __has_include("pc_game.h")
#include "pc_game.h"  // (MHXX, MH3U: the game's names)
#endif
#ifndef PC_GAME  // (MH4U: its own)
#define PC_GAME "MH4U"
#define PC_GAME_REPO "4u-native"
#endif

#include <windows.h>  // (last: its macros)
#include <shellapi.h>

namespace fs = std::filesystem;

namespace {

constexpr const char* kRepo = PC_GAME_REPO;
constexpr const char* kPage = "https://github.com/khorne-hub/" PC_GAME_REPO "/releases/latest";
constexpr long long kDay = 24LL * 60 * 60;

std::mutex g_lock;  // (notices.txt: the check's thread and the start's notice)
std::string g_file, g_notes;

void Log(const std::string& line) { std::fprintf(stderr, "[updates] %s\n", line.c_str()); }
std::string TestEnv(const char* name) {
    char v[512];
    const DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n > 0 && n < sizeof v ? std::string(v, n) : std::string();
}
long long Now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
bool Testing() {
#ifdef PC_UPDATER_TEST
    return true;
#else
    return false;
#endif
}

// notices.txt: key=value lines (checked_at, shown_at: seconds since 1970; latest: GitHub's tag; latest_size: its zip's)
std::map<std::string, std::string> Read() {
    std::map<std::string, std::string> kv;
    std::ifstream in(mh4n::utf8::PathFromUtf8(g_file));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (const size_t eq = line.find('='); eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return kv;
}
void WriteFile(const std::string& file, const std::string& text) {
    const fs::path to = mh4n::utf8::PathFromUtf8(file), tmp = mh4n::utf8::PathFromUtf8(file + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) return;
    }
    std::error_code ec;
    fs::rename(tmp, to, ec);
}
void Write(const std::map<std::string, std::string>& kv) {
    std::string text;
    for (const auto& [k, v] : kv) text += k + '=' + v + '\n';
    WriteFile(g_file, text);
}
long long Number(const std::map<std::string, std::string>& kv, const char* key) {
    auto it = kv.find(key);
    return it == kv.end() ? 0 : std::atoll(it->second.c_str());
}
// (now - then < a day, and the clock didn't go back)
bool WithinADay(long long then) {
    const long long now = Now();
    return now >= then && now - then < kDay;
}

std::string Shown(std::string tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(tag.begin());
    return tag;
}
std::string Mb(uint64_t bytes, bool es) {
    char t[32];
    std::snprintf(t, sizeof t, "%.1f MB", bytes / 1048576.0);
    std::string s = t;
    if (es) std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

// The updater's test build only (PC_UPDATER_TEST): MH4U_TEST_UPDATE_ANSWERS="0,1,0..." answers its screens in turn as a
// player would (the card, See changes, Ready...), each one saved first to MH4U_TEST_SHOT_DIR as NN_<name>.png; the
// download's screen saved once and left to run to its end. A release build has none of this.
#ifdef PC_UPDATER_TEST
int g_shot_n = 0;
size_t g_answer_at = 0;
std::vector<int> Answers() {
    std::vector<int> out;
    std::stringstream ss(TestEnv("MH4U_TEST_UPDATE_ANSWERS"));
    for (std::string a; std::getline(ss, a, ',');)
        if (!a.empty()) out.push_back(std::atoi(a.c_str()));
    return out;
}
std::string NextShot(const char* name) {
    const std::string dir = TestEnv("MH4U_TEST_SHOT_DIR");
    if (dir.empty()) return "";
    char n[8];
    std::snprintf(n, sizeof n, "%02d_", ++g_shot_n);
    return dir + "/" + MH4U_APP_VERSION + "_" + n + name + ".png";  // (the version: the program the update opens again saves its own)
}
// (the program the update opens again goes on with the answers left: the helper hands it this environment)
void PassOnScript() {
    const std::vector<int> script = Answers();
    std::string rest;
    for (size_t i = g_answer_at; i < script.size(); ++i) rest += (rest.empty() ? "" : ",") + std::to_string(script[i]);
    SetEnvironmentVariableA("MH4U_TEST_UPDATE_ANSWERS", rest.empty() ? "-1" : rest.c_str());
}
#endif
// One of the update's screens: the button chosen (-1: closed)
int Ask(const std::string& title, const std::string& text, const std::vector<std::string>& buttons, bool es, const char* name) {
#ifdef PC_UPDATER_TEST
    const std::vector<int> script = Answers();
    if (!script.empty()) {
        const std::string shot = NextShot(name);
        if (!shot.empty()) pc_message_screen(title, text, {}, buttons, es, shot.c_str());
        const int answer = g_answer_at < script.size() ? script[g_answer_at++] : -1;
        Log(std::string("test: ") + name + " answered " + std::to_string(answer));
        return answer;
    }
#else
    (void)name;
#endif
    return pc_message_screen(title, text, {}, buttons, es);
}

// The download's screen: its bar until it is over (Ready, Failed) or cancelled (back to Available)
void DownloadScreen(bool es) {
    const PcUpdate u = pc_update_get();
    const std::string title = es ? "DESCARGANDO LA " + u.version : "DOWNLOADING " + u.version;
    const std::string text = es ? "Desde github.com/khorne-hub/" + std::string(kRepo) + ". Puedes cancelar cuando quieras: no se cambia nada hasta el final."
                                : "From github.com/khorne-hub/" + std::string(kRepo) + ". You can cancel at any time: nothing changes until the end.";
    bool cancelled = false;
    for (;;) {
        std::string shot;
#ifdef PC_UPDATER_TEST
        static bool shot_taken = false;
        if (!Answers().empty() && !shot_taken) shot = NextShot("download"), shot_taken = true;
#endif
        const int answer = pc_work_screen(title, text, [&](std::string* line, float* fill) {
            const PcUpdate now = pc_update_get();
            if (now.stage == PcUpdate::Downloading) {
                *fill = now.total > 0 ? static_cast<float>(now.done) / now.total : 0;
                *line = Mb(now.done, es) + (es ? " de " : " of ") + Mb(now.total, es) +
                        (now.total > 0 ? " (" + std::to_string(now.done * 100 / now.total) + " %)" : "");
                if (cancelled) *line = es ? "Cancelando..." : "Cancelling...";
                return true;
            }
            if (now.stage == PcUpdate::Verifying) {
                *fill = 1, *line = es ? "Comprobando la descarga (SHA-256) y descomprimiéndola..." : "Checking the download (SHA-256) and unpacking it...";
                return true;
            }
            return false;
        }, {es ? "Cancelar" : "Cancel"}, es, shot.empty() ? nullptr : shot.c_str());
        if (answer == -2) return;  // (over)
#ifdef PC_UPDATER_TEST
        if (!Answers().empty()) continue;  // (a test's shot: the screen again until the download is over)
#endif
        // Cancel, Esc or the window closed: the download stops (the screen stays until it has)
        cancelled = true;
        pc_update_cancel();
        if (pc_update_get().stage != PcUpdate::Downloading && pc_update_get().stage != PcUpdate::Verifying) return;
    }
}

}  // namespace

void pc_updates_check(const std::string& home) {
    g_file = home + "/notices.txt", g_notes = home + "/notices_notes.txt";
    const PcPaths& paths = pc_paths();
    pc_update_init({kRepo, PC_GAME, MH4U_APP_VERSION, home, paths.exe_dir, PC_GAME ".exe"});
    if (!app_setting_bool("Interface", "Updates", true)) return;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        auto kv = Read();
        if (TestEnv("MH4U_TEST_LATEST").empty() && !Testing() && WithinADay(Number(kv, "checked_at"))) return;
        kv["checked_at"] = std::to_string(Now());
        Write(kv);
    }
    std::thread([] {
        std::string tag = TestEnv("MH4U_TEST_LATEST"), notes, error;
        uint64_t size = 0;
        if (!tag.empty()) Log("MH4U_TEST_LATEST: " + tag + " (GitHub not asked)");
        else if (!pc_update_fetch(&tag, &size, &notes, &error)) {
            Log("no answer (" + error + ")");
            return;
        }
        std::lock_guard<std::mutex> hold(g_lock);
        auto kv = Read();
        kv["latest"] = tag, kv["latest_size"] = std::to_string(size);
        Write(kv);
        WriteFile(g_notes, notes);
        Log("the latest release is " + tag + (size ? " (zip " + std::to_string(size) + " bytes)" : ""));
    }).detach();
}

void pc_update_after(bool es) {
    if (!pc_update_on()) return;
    const std::string last = pc_update_result();
    if (last.empty()) return;
    const bool ok = last.rfind("ok ", 0) == 0;
    const std::string what = last.substr(last.find(' ') == std::string::npos ? last.size() : last.find(' ') + 1);
    std::string title, text;
    if (ok) {
        title = es ? "ACTUALIZADO A LA " + what : "UPDATED TO " + what;
        text = es ? "Ya tienes la versión " + what + ". Tus partidas, tus ajustes, tus mods y el código del juego que creaste siguen "
                    "como estaban. Si esta versión necesita el código del juego otra vez, la pantalla de la carpeta del juego lo dice "
                    "y lo crea."
                  : "You now have version " + what + ". Your saves, your settings, your mods and the game code you made are as they "
                    "were. If this version needs the game code again, the game folder screen says so and makes it.";
    } else {
        title = es ? "LA ACTUALIZACIÓN NO SE INSTALÓ" : "THE UPDATE DIDN'T GO IN";
        const std::string why = pc_update_failure_text(last, es);
        text = es ? "No se pudo poner la versión nueva: " + why + ". Así que se dejó todo como estaba: sigues con la " +
                        std::string(MH4U_APP_VERSION) + ". Cierra lo que use la carpeta del juego y prueba otra vez desde F1, Sistema, Buscar ahora."
                  : "The new version couldn't be put in: " + why + ". So everything was left as it was: you still have " +
                        std::string(MH4U_APP_VERSION) + ". Close whatever uses the program's folder and try again from F1, System, Check now.";
    }
    Log("the last update: " + last);
    if (TestEnv("MH4U_TEST_ANSWER").empty()) Ask(title, text, {es ? "Continuar" : "Continue"}, es, "after");
}

bool pc_update_notice(bool es) {
    if (g_file.empty() || !app_setting_bool("Interface", "Updates", true)) return false;
    std::string latest, notes;
    uint64_t size = 0;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        auto kv = Read();
        latest = kv.count("latest") ? kv["latest"] : "";
        size = static_cast<uint64_t>(Number(kv, "latest_size"));
        if (latest.empty() || !pc_update_newer(latest, MH4U_APP_VERSION) || (WithinADay(Number(kv, "shown_at")) && !Testing())) return false;
        kv["shown_at"] = std::to_string(Now());
        Write(kv);
        std::ifstream in(mh4n::utf8::PathFromUtf8(g_notes), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        notes = ss.str();
    }
    const std::string v = Shown(latest), mine = MH4U_APP_VERSION;
    Log("notice: " + latest + " is newer than " + mine);
    const std::string shots = TestEnv("MH4U_TEST_SHOT_DIR"), forced = TestEnv("MH4U_TEST_ANSWER");
    if (!pc_update_on()) {  // (a build of anyone else's: the page, as before 1.2)
        const std::string title = es ? "HAY UNA VERSIÓN NUEVA" : "A NEW VERSION IS OUT";
        const std::string text =
            es ? "La versión " + v + " ya está disponible (tienes la " + mine + "). Para actualizar, cierra el juego, descomprime "
                     "el zip nuevo y copia sus archivos sobre los de esta carpeta: tu partida y tus ajustes se quedan como están."
               : "Version " + v + " is out (you have " + mine + "). To update, close the game, unzip the new zip and copy its files "
                     "over the ones in this folder: your save and your settings stay as they are.";
        int answer = -1;
        if (!shots.empty()) pc_message_screen(title, text, {}, {es ? "Ver" : "View", es ? "Más tarde" : "Later"}, es, (shots + "/update_notice.png").c_str());
        else if (!forced.empty()) answer = std::atoi(forced.c_str());
        else answer = pc_message_screen(title, text, {}, {es ? "Ver" : "View", es ? "Más tarde" : "Later"}, es);
        if (answer != 0) return false;
        Log(std::string("View: ") + kPage);
        if (TestEnv("MH4U_TEST_NO_EXPLORER").empty())
            ShellExecuteW(nullptr, L"open", mh4n::utf8::ToWide(kPage).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return false;
    }
    // the official program: its own update
    pc_update_offer(latest, size, notes);
    for (;;) {
        const PcUpdate u = pc_update_get();
        std::string title, text;
        std::vector<std::string> buttons;
        if (u.stage == PcUpdate::Available) {
            title = es ? "HAY UNA VERSIÓN NUEVA" : "A NEW VERSION IS OUT";
            text = es ? "Versión " + u.version + " (tienes la " + mine + "). Descarga: " + Mb(u.size, es) + ".\n\nActualizar la descarga de "
                            "github.com/khorne-hub/" + std::string(kRepo) + " y comprueba que sea la oficial; después el juego se cierra, se "
                            "actualiza y se vuelve a abrir. Tus partidas, tus ajustes, tus mods y el código del juego que creaste se quedan como están."
                      : "Version " + u.version + " (you have " + mine + "). Download: " + Mb(u.size, es) + ".\n\nUpdate downloads it from "
                            "github.com/khorne-hub/" + std::string(kRepo) + " and checks that it is the official one; then the game closes, "
                            "updates and opens again. Your saves, your settings, your mods and the game code you made stay as they are.";
            buttons = {es ? "Actualizar" : "Update", es ? "Ver cambios" : "See changes", es ? "Ahora no" : "Not now"};
        } else if (u.stage == PcUpdate::Ready) {
            title = es ? "LISTA PARA INSTALAR" : "READY TO INSTALL";
            text = es ? "La versión " + u.version + " se descargó y se comprobó. El juego se cierra ahora, pone los archivos nuevos y se vuelve "
                            "a abrir solo (unos segundos)."
                      : "Version " + u.version + " was downloaded and checked. The game closes now, puts the new files in and opens again "
                            "by itself (a few seconds).";
            buttons = {es ? "Instalar ahora" : "Install now", es ? "Al cerrar el juego" : "When the game closes"};
        } else if (u.stage == PcUpdate::Failed) {
            title = es ? "NO SE INSTALÓ" : "NOT INSTALLED";
            text = es ? u.error_es : u.error_en;
            buttons = {es ? "Reintentar" : "Try again", es ? "Ahora no" : "Not now"};
        } else {  // (NoZip: the release has no zip yet)
            title = es ? "HAY UNA VERSIÓN NUEVA" : "A NEW VERSION IS OUT";
            text = es ? "La versión " + v + " ya está publicada, pero todavía no trae el zip para PC. Prueba más tarde."
                      : "Version " + v + " is out, but it doesn't have its PC zip yet. Try later.";
            buttons = {es ? "Ver la página" : "View the page", es ? "Ahora no" : "Not now"};
        }
        const int answer = Ask(title, text, buttons, es, u.stage == PcUpdate::Available ? "card" : u.stage == PcUpdate::Ready ? "ready"
                                                     : u.stage == PcUpdate::Failed ? "failed" : "nozip");
        if (u.stage == PcUpdate::Available) {
            if (answer == 1) {  // See changes
                Ask(es ? "CAMBIOS DE LA " + u.version : "WHAT'S NEW IN " + u.version,
                    u.notes.empty() ? (es ? "La versión no trae texto." : "The release has no text.") : u.notes, {es ? "Volver" : "Back"}, es,
                    "changes");
                continue;
            }
            if (answer != 0) return false;
            pc_update_start();
            DownloadScreen(es);
            continue;
        }
        if (u.stage == PcUpdate::Ready) {
            if (answer != 0) return false;  // (it goes in when the game closes: pc_update_at_exit)
#ifdef PC_UPDATER_TEST
            if (!Answers().empty()) PassOnScript();
#endif
            if (pc_update_apply()) return true;
            continue;  // (Failed: why)
        }
        if (u.stage == PcUpdate::Failed) {
            if (answer != 0) return false;
            pc_update_start();
            DownloadScreen(es);
            continue;
        }
        if (answer == 0) pc_update_open_page(latest);
        return false;
    }
}

bool pc_update_at_exit() { return pc_update_on() && pc_update_get().stage == PcUpdate::Ready && pc_update_apply(); }
