// MH4U for Android: the app's native side. SDL3 gives the window, the events, the controllers and the
// sound; the game runs on the native runtime (mh4n) on a thread of its own, with the native renderer,
// and its two screens come back here as pictures that this file draws in the window: straight from the buffers the
// renderer draws them into (shared_screens.cpp, no copy through the CPU) where the device can, else as pixels.
//
// The Java side (GameActivity) writes launch.txt in the app's external files folder (the private one when another app
// made that one and the app can't write it: AppHome.java decides, home.txt in the internal folder says so):
//   game=<the game folder: exheader.bin, code.bin, romfs.bin, update_romfs.bin, icon.bin>
//   code=<the game's code library, built on the player's PC>
//   user=<the user folder: saves, extdata, mh4u.ini>
// save_folder.txt beside it (Settings -> Save folder, SaveFolder.java): the folder that holds the save's sdmc/, given to
// the runtime as --saves; there .mh4u-in-use says the save is open here (kept fresh, closed at a clean exit). Only
// with the app's own user folder: a test run's launch.txt with a user folder of its own never plays with that save.
// The library is copied into the app's internal storage first: Android runs no code from shared storage.
#include <filesystem>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <android/log.h>
#include <jni.h>
#include <poll.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "hooks.h"
#include "app_jni.h"
#include "app_palette.h"
#include "app_live.h"
#include "app_settings.h"
#include "app_version.h"
#include "colour_filter.h"
#include "cache_clear.h"
#include "content.h"
#include "controls.h"
#include "crash_screen.h"
#include "diag.h"
#include "display_vsync.h"
#include "first_run.h"
#include "frame_gen.h"
#include "fsr1.h"
#include "vignette.h"
#include "game_options.h"
#include "gpu_driver.h"
#include "perf_hint.h"
#include "thread_place.h"
#include "present_pacing.h"
#include "perfstats.h"
#include "settings_panel.h"
#include "quick_items.h"
#include "second_screen.h"
#include "shared_screens.h"
#include "town.h"
#include "verify_files.h"
#include "ui.h"
#include "gpu/queue/queue_gpu.h"
#include "input_live/live_input.h"
#include "mh4n/host.h"
#include "mh4n/host_thread_name.h"
#include "mh4n/log.h"
#include "mh4n/memory.h"
#include "mh4n/options.h"
#include "mh4n/pacing_trace.h"
#include "mh4n/present.h"
#include "mh4n/registry.h"
#include "mh4n/rooms.h"
#include "mh4n/runtime.h"

extern std::atomic<uint64_t> g_pictures_presented;  // (perfstats.cpp, fix1208: the game's pictures the window presented)
namespace {

using mh4n::s16;
using mh4n::u16;
using mh4n::u32;
using mh4n::u64;
using mh4n::u8;

constexpr const char* kTag = "MH4U";

void Logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    __android_log_vprint(ANDROID_LOG_INFO, kTag, fmt, ap);
    va_end(ap);
}

// A static method of GameActivity, from the SDL thread (the one SDL gave a JNIEnv): "crashReport", "setFrameCap"...
void CallActivity(const char* method, const char* signature, ...) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID id = env->GetStaticMethodID(cls, method, signature);
    if (id != nullptr) {
        va_list ap;
        va_start(ap, signature);
        env->CallStaticVoidMethodV(cls, id, ap);
        va_end(ap);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// A static long method of GameActivity without arguments, from the SDL thread (0 if it cannot be called)
std::int64_t CallActivityLong(const char* method) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr) return 0;
    jclass cls = env->GetObjectClass(activity);
    jmethodID id = env->GetStaticMethodID(cls, method, "()J");
    std::int64_t value = 0;
    if (id != nullptr) value = env->CallStaticLongMethod(cls, id);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        value = 0;
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return value;
}

// The game's frames shown (perfstats.cpp counts them over half a second)
extern "C" {
volatile uint64_t g_present_count = 0;
}

// (1.0.2) Back after a long time in the background, Android has often swapped the app's memory out, and the next load
// paged it back in one fault at a time (MHGU's GU#272, a Galaxy S24 Ultra after an hour away: resident 1068 MB, 819 of it
// the app's own, before; 277 and 64 after; the next area took 26 s instead of 2). A thread of low priority asks for it all
// back at once (madvise MADV_WILLNEED over each private writable mapping and the code library's file), so the swap is read
// ahead while the player looks at the screen. MH4U_WARM_AFTER=<s>: after how long a background (default 60; 0 never)
long ResidentMb() {
    std::FILE* f = std::fopen("/proc/self/status", "r");
    long kb = 0;
    char line[256];
    while (f != nullptr && std::fgets(line, sizeof line, f) != nullptr)
        if (std::sscanf(line, "VmRSS: %ld kB", &kb) == 1) break;
    if (f != nullptr) std::fclose(f);
    return kb / 1024;
}
void WarmMemory(double away_s) {
    static const double after = [] {
        const char* v = std::getenv("MH4U_WARM_AFTER");
        return v != nullptr ? std::atof(v) : 60.0;
    }();
    if (after <= 0 || away_s < after) return;
    std::thread([away_s] {
        setpriority(PRIO_PROCESS, 0, 10);  // (this thread: the game and the renderer first)
        const Uint64 t0 = SDL_GetTicksNS();
        const long before = ResidentMb();
        double asked = 0;
        int n = 0;
        if (std::FILE* f = std::fopen("/proc/self/maps", "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, f) != nullptr) {
                unsigned long lo = 0, hi = 0;
                char perms[8] = "";
                if (std::sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3 || hi <= lo || perms[0] != 'r') continue;
                const bool own = perms[1] == 'w' && perms[3] == 'p', code = std::strstr(line, "libmh4u_code") != nullptr;
                if (!own && !code) continue;
                if (madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_WILLNEED) == 0) asked += static_cast<double>(hi - lo), n++;
            }
            std::fclose(f);
        }
        std::fprintf(stderr, "[app] back after %.0f s away: %d mappings (%.0f MB) asked back from the swap in %.0f ms, "
                             "resident %ld MB before, %ld after\n", away_s, n, asked / 1048576.0,
                     static_cast<double>(SDL_GetTicksNS() - t0) / 1e6, before, ResidentMb());
    }).detach();
}

// (1.0.1, diag) The window's events the log's timeline wants, with the session's time (diag_clock): to the background and
// back, the focus (the notification shade, a dialog over the game), a new size (split screen, DeX; 40 at most) and the
// system's low memory warning
void DiagWindowEvent(const SDL_Event& e) {
    static Uint64 background_ns = 0;
    static int sizes = 0, last_w = 0, last_h = 0;
    switch (e.type) {
    case SDL_EVENT_DID_ENTER_BACKGROUND:
        background_ns = SDL_GetTicksNS();
        std::fprintf(stderr, "[app] %s: to the background\n", diag_clock());
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        std::fprintf(stderr, "[app] %s: back in front after %.0f s\n", diag_clock(),
                     background_ns ? (SDL_GetTicksNS() - background_ns) / 1e9 : 0.0);
        if (background_ns) WarmMemory((SDL_GetTicksNS() - background_ns) / 1e9);  // (1.0.2: the swap read back ahead)
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: std::fprintf(stderr, "[app] %s: the window lost the focus\n", diag_clock()); break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: std::fprintf(stderr, "[app] %s: the window has the focus\n", diag_clock()); break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if ((e.window.data1 != last_w || e.window.data2 != last_h) && sizes++ < 40)
            std::fprintf(stderr, "[app] %s: the window is %dx%d pixels\n", diag_clock(), static_cast<int>(e.window.data1),
                         static_cast<int>(e.window.data2));
        last_w = e.window.data1, last_h = e.window.data2;
        break;
    case SDL_EVENT_LOW_MEMORY: std::fprintf(stderr, "[app] %s: the system says memory is low\n", diag_clock()); break;
    default: break;
    }
}

}  // namespace

// app_jni.h: GameActivity's static void methods without arguments (the settings' Import save, Share log, ...)
void app_call_activity(const char* method) {
    CallActivity(method, "()V");
}

namespace {

// ---- the screens, from the game thread to the window ---------------------------------------------

// The newest picture of a screen: CPU pixels or a shared picture (the renderer's buffer), whichever came last.
struct ScreenPicture {
    std::shared_ptr<const std::vector<u8>> pixels;
    std::shared_ptr<const mh4n::present::SharedPicture> shared;
    mh4n::present::ImageRegion region;  // (the shared form: the screen in its buffer)
    u32 w = 0, h = 0;
};

struct Screens {
    std::mutex mutex;
    u64 sequence = 0;
    ScreenPicture top, bottom;
    u32 game_frame = 0;
};
Screens g_screens;
// Written at each publication: the main loop's wait wakes up at once for a new picture.
int g_publish_event = -1;
// The screens straight from the renderer's buffers (shared_screens.h): on when the device's EGL can, unless
// MH4U_PRESENT_CPU=1 (a measurement aid: the pixels read back and uploaded, as before).
bool g_want_shared = false;
// The touch screen's corner is hidden (the main loop's layout): the renderer may leave its draws out (ScreenHidden).
// 0 shown, 1 hidden, 2 hidden but for the quick items' piece (1.0.1.1): the touch screen drawn kItemsWindow frames in
// kItemsPeriod, its picture taken from the last of each run, and every frame for a moment after a finger on the piece
// or after it shows (a used item's count at once). Drawn every frame for the piece, the touch screen cost a hunt
// 103 -> 86 FPS on the owner's Galaxy (an Adreno 830 at 3x: its draws were 18 % of the GPU's frame).
// (1.0.2) The first pictures of the touch screen once it is drawn again are of turns whose draws were left out: the top
// screen in small (the target the two screens share still holds it). Measured on the PC (MH4N_SHOTS_TOUCH_DUTY, a hunt
// at 3x): the 1st to 3rd with the renderer on its own thread (as on a phone), the 1st to 4th without; 1.0.1.1 took the
// 3rd of 3, so the piece showed the top screen a few seconds after it came up. Now the 8th of 8 in 30 (twice a second at
// 60 FPS), and no picture of the touch screen is taken in the first 8 frames it is drawn again, whatever shows it (the
// corner too: it showed the top screen for a moment as it opened). The renderer itself no longer publishes a touch
// screen of a turn whose draws it left out (mh4n's ScreenLeftOut): these frames are the margin, should a phone's
// renderer lag more.
std::atomic<int> g_touch_mode{0};
std::atomic<Uint64> g_items_hot_until{0};  // (SDL ticks, ms: every frame until then)
std::atomic<bool> g_items_picture{false};  // (a picture of the touch screen taken since the piece showed: drawn then)
constexpr int kItemsPeriod = 30, kItemsWindow = 8;

class WindowSink final : public mh4n::present::ScreenSink {
public:
    void Publish(const mh4n::present::DisplayFrame& frame) override {
        {
            std::lock_guard lock(g_screens.mutex);
            Take(frame.top, g_screens.top);
            // (only a picture of a frame the touch screen has been drawn in for kItemsWindow frames: the piece's, the
            // last of a run)
            if (items_accept_) {
                Take(frame.bottom, g_screens.bottom);
                if (frame.bottom) g_items_picture.store(true, std::memory_order_relaxed);
            }
            ++g_screens.sequence;
            g_screens.game_frame = frame.game_frame;
        }
        if (g_publish_event >= 0) {
            const uint64_t one = 1;
            (void)!write(g_publish_event, &one, sizeof(one));
        }
    }
    bool WantsSharedPictures() const override { return g_want_shared; }
    // (once a frame, before the frame is published: display_mem)
    bool ScreenHidden(u32 screen) const override {
        if (screen != 1) return false;
        const int mode = g_touch_mode.load(std::memory_order_relaxed);
        bool draw = mode == 0;
        if (mode == 2) {
            const bool hot = SDL_GetTicks() < g_items_hot_until.load(std::memory_order_relaxed);
            draw = hot || items_frames_++ % kItemsPeriod < kItemsWindow;
        }
        // (the frames in a row the touch screen has been drawn, in any mode: the corner shown after it was hidden waits
        // as the piece does)
        items_streak_ = draw ? std::min(items_streak_ + 1, kItemsWindow) : 0;
        items_accept_ = items_streak_ >= kItemsWindow;  // (what Publish takes of this frame)
        return !draw;
    }

private:
    mutable unsigned items_frames_ = 0;  // (the piece's: frames counted, and the touch screen drawn these last ones)
    mutable int items_streak_ = kItemsWindow;  // (never hidden yet: taken from the first frame)
    mutable bool items_accept_ = true;
    static void Take(const std::optional<mh4n::present::ScreenImage>& image, ScreenPicture& out) {
        if (!image) return;
        if (image->IsCpu()) {
            out.pixels = image->pixels;
            out.shared.reset();
            out.w = image->width;
            out.h = image->height;
        } else if (image->IsShared() && image->Valid()) {
            out.shared = image->shared;
            out.pixels.reset();
            out.region = image->region;
            out.w = image->region.width;
            out.h = image->region.height;
        }
    }
};
WindowSink g_sink;

// Any event SDL takes in (a touch, a key, a controller, the window) wakes the main loop's wait at once (SDL calls the
// watch on the thread that adds the event): the wait need not be short for the input's sake.
bool SDLCALL WakeMainLoop(void*, SDL_Event*) {
    if (g_publish_event >= 0) {
        const uint64_t one = 1;
        (void)!write(g_publish_event, &one, sizeof(one));
    }
    return true;
}

std::atomic<mh4n::Runtime*> g_runtime{nullptr};
std::atomic<bool> g_game_done{false};
std::atomic<int> g_game_status{0};

// The display GPU is made in the `devices` phase; this step, after it, hands it the window's sink and
// keeps the runtime for the input.
void AttachWindow(mh4n::Runtime& rt) {
    if (auto* display = mh4n::present::FindDisplay(rt.Interfaces().gpu)) {
        display->AddScreenSink(&g_sink);
    } else {
        Logf("the GPU shows no screens: nothing will be drawn");
    }
    g_runtime.store(&rt);
}
MH4N_REGISTER(mh4n::BootStep, "zz.android.window", mh4n::BootStep{mh4n::Phase::Started, AttachWindow});

// ---- files ---------------------------------------------------------------------------------------

std::map<std::string, std::string> ReadKeyValues(const std::string& path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        out[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return out;
}

bool FileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

// Whether two paths name the same folder (through /sdcard's links and a slash at the end); while one of them isn't
// there, as they are written
bool SameFolder(const std::string& a, const std::string& b) {
    struct stat sa{}, sb{};
    if (stat(a.c_str(), &sa) == 0 && stat(b.c_str(), &sb) == 0) return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
    auto trimmed = [](std::string s) {
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        return s;
    };
    return trimmed(a) == trimmed(b);
}

// The first line of a small file, trimmed ("" when it can't be read)
std::string FirstLine(const std::string& path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\n')) line.pop_back();
    return line;
}

// The save folder's in-use mark (SaveFolder.java's MARKER): this device has the game open with that save. Written at
// the start (by the start gate, SaveFolder.started, and here at the first tick: every start marks it, whatever opened the
// game), again every 5 minutes, closed (closed=) at a clean exit; another device's start warns while it is younger than 15.
struct SaveFolderMark {
    static const char* MarkName() { return "/.mh4u-in-use"; }
    static const char* MarkFile() { return "/mh4u-in-use.txt"; }  // (1.2: the same, visible: Autosync's default leaves hidden files out)
    std::string folder, id, name;
    u64 next_ms = 0;
    void Write() {
        if (folder.empty() || id.empty()) return;
        for (const char* n : {MarkFile(), MarkName()}) {
            std::ofstream out(folder + n, std::ios::trunc);
            out << "id=" << id << "\nname=" << name << "\ntime=" << static_cast<long long>(std::time(nullptr)) << "\n";
        }
    }
    // (1.2) closed= (as new as its time= or newer): the mark rewritten at a clean exit (Remove) or for the background
    // (SaveFolder.unmark): nobody has the game open there; an open mark is there and not closed
    static bool Closed(std::map<std::string, std::string> m) {
        const long long c = std::atoll(m["closed"].c_str());
        return c > 0 && c >= std::atoll(m["time"].c_str());
    }
    bool Open(const char* n) const { return FileExists(folder + n) && !Closed(ReadKeyValues(folder + n)); }
    void Tick(u64 now_ms) {
        if (folder.empty() || (next_ms != 0 && now_ms < next_ms)) return;
        // (1.2) renewed only while it is there: in the background the app takes it out (SaveFolder.away), so a phone
        // closed from there leaves none, and puts it back when the game is back (SaveFolder.back)
        if (next_ms == 0 || Open(MarkFile()) || Open(MarkName())) Write();
        next_ms = now_ms + 5 * 60 * 1000;
    }
    void Remove() {
        if (folder.empty() || id.empty()) return;
        // (1.2) the visible one rewritten with closed=, not taken out: a sync app (Autosync) uploads a change at once
        // but a removal only at its next run, and meanwhile the other devices read the old mark as open; 1.1's taken out
        const std::string v = folder + MarkFile(), h = folder + MarkName();
        auto m = ReadKeyValues(v);
        if (m["id"] == id && !Closed(m)) {
            const long long now = static_cast<long long>(std::time(nullptr));
            std::ofstream out(v, std::ios::trunc);
            out << "id=" << id << "\nname=" << name << "\ntime=" << now << "\nclosed=" << now << "\n";
        }
        if (ReadKeyValues(h)["id"] == id) std::remove(h.c_str());
    }
};

// Copies `from` to `to` unless `to` already has the same size and is not older.
bool CopyIfChanged(const std::string& from, const std::string& to) {
    struct stat a{}, b{};
    if (stat(from.c_str(), &a) != 0) return false;
    if (stat(to.c_str(), &b) == 0 && a.st_size == b.st_size && b.st_mtime >= a.st_mtime) return true;
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to + ".tmp", std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
    out.close();
    if (!out || std::rename((to + ".tmp").c_str(), to.c_str()) != 0) return false;
    chmod(to.c_str(), 0700);
    return true;
}

// ---- layout --------------------------------------------------------------------------------------

struct Layout {
    SDL_FRect top{}, bottom{};
    bool bottom_shown = true;
    u8 bottom_alpha = 255;
};

// [Display] of mh4u-app.ini (the settings panel writes it): where the touch screen goes. Second (1.0.2): on a second
// display of the device (second_screen.h), and while there is none (or its window has no surface yet) `before`, the
// layout the player had before choosing it ([Display] LayoutBefore)
struct DisplayOptions {
    enum Mode { Overlay, Stacked, Side, Second } mode = Overlay;
    Mode before = Overlay;
    int corner = 0;        // 0 bottom right, 1 bottom left, 2 top right, 3 top left
    float size = 0.42f;    // the touch screen's height, as a share of the window's (overlay)
    u8 opacity = 255;
};

DisplayOptions ReadDisplayOptions(const std::string& ini_path) {
    DisplayOptions d;
    std::ifstream in(ini_path);
    std::string line, section;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            section = line.substr(1, line.find(']') - 1);
            continue;
        }
        const auto eq = line.find('=');
        if (section != "Display" || eq == std::string::npos) continue;
        std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        while (!key.empty() && key.back() == ' ') key.pop_back();
        while (!value.empty() && value.front() == ' ') value.erase(0, 1);
        if (key == "Layout")
            d.mode = value == "stacked" ? DisplayOptions::Stacked : value == "side" ? DisplayOptions::Side
                     : value == "second" ? DisplayOptions::Second : DisplayOptions::Overlay;
        else if (key == "LayoutBefore")
            d.before = value == "stacked" ? DisplayOptions::Stacked : value == "side" ? DisplayOptions::Side : DisplayOptions::Overlay;
        else if (key == "Corner") d.corner = value == "bottom-left" ? 1 : value == "top-right" ? 2 : value == "top-left" ? 3 : 0;
        else if (key == "Size") d.size = std::clamp(std::atoi(value.c_str()), 20, 60) / 100.0f;
        else if (key == "Opacity") d.opacity = static_cast<u8>(std::clamp(std::atoi(value.c_str()), 30, 100) * 255 / 100);
    }
    return d;
}

// The top screen's shape on the phone (mh4u.ini's widescreen, as the hooks resolve it at start: match is the window's
// own), 0 for the picture's. A screen narrower than the 3DS's 5:3 (the Anbernic's 4:3) gets a picture drawn 5:3 with
// its 3D view narrowed to that shape (hooks.cpp GetProjMatrix), to be squeezed to it here: without this it was shown
// 5:3 with black bars above and below.
float g_top_aspect = 0.0f;

float TopAspectFromIni(const std::string& ini_path, int win_w, int win_h) {
    std::string value;
    for (const auto& [k, v] : ReadKeyValues(ini_path)) {
        std::string key = k;
        while (!key.empty() && key.back() == ' ') key.pop_back();
        if (key == "widescreen") value = v;
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\r')) value.pop_back();
    while (!value.empty() && value.front() == ' ') value.erase(0, 1);
    const int w = std::max(win_w, win_h), h = std::min(win_w, win_h);
    if (value == "match" || value == "auto" || value == "screen") return h > 0 ? static_cast<float>(w) / h : 0.0f;
    const auto colon = value.find(':');
    if (colon != std::string::npos) {
        const float a = std::strtof(value.c_str(), nullptr), b = std::strtof(value.c_str() + colon + 1, nullptr);
        return b > 0 ? a / b : 0.0f;
    }
    return std::max(0.0f, std::strtof(value.c_str(), nullptr));
}

// (1.0.2) The window's display cutout at its left and right edges (GameActivity.cutoutSides, by JNI), in the window's
// pixels: Side keeps both screens clear of it. Asked at the start and when the window changes size. Kingdomhero's 20:9
// capture (#testing, 19-11): side by side, the touch screen ran to the window's right edge, where a punch hole or a curved
// edge can be (the app draws under the cutout: GameActivity.drawUnderCutout), and its rightmost column looked cut.
float g_cut_left = 0, g_cut_right = 0;
void ReadCutoutSides(int win_w) {
    float left = 0, right = 0;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto act = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (act) {
        jclass cls = env->GetObjectClass(act);
        jmethodID m = cls ? env->GetStaticMethodID(cls, "cutoutSides", "()[I") : nullptr;
        jintArray sides = !env->ExceptionCheck() && m ? static_cast<jintArray>(env->CallStaticObjectMethod(cls, m)) : nullptr;
        if (env->ExceptionCheck()) env->ExceptionClear(), sides = nullptr;
        if (sides && env->GetArrayLength(sides) == 3) {
            jint v[3] = {};
            env->GetIntArrayRegion(sides, 0, 3, v);
            const float k = v[2] > 0 && win_w > 0 ? static_cast<float>(win_w) / v[2] : 1.0f;  // (to SDL's pixels)
            left = std::clamp(v[0] * k, 0.0f, win_w * .2f), right = std::clamp(v[1] * k, 0.0f, win_w * .2f);
        }
        if (sides) env->DeleteLocalRef(sides);
        if (cls) env->DeleteLocalRef(cls);
        env->DeleteLocalRef(act);
    }
    if (left != g_cut_left || right != g_cut_right)
        Logf("screens: the display cutout at the window's left %.0f, right %.0f pixels (side by side keeps clear of it)", left, right);
    g_cut_left = left, g_cut_right = right;
}

// The screens in the window. Overlay: the top screen as large as the window allows, the touch screen over it in a
// corner. Stacked: one above the other, as on the 3DS (4:3 screens). Side: the touch screen beside the top one. Second:
// the top screen alone, as Overlay without the touch screen (that one is on the second display).
Layout ComputeLayout(int w, int h, u32 top_w, u32 top_h, u32 bot_w, u32 bot_h, bool bottom_shown,
                     const DisplayOptions& d) {
    Layout l;
    if (d.mode == DisplayOptions::Second) bottom_shown = false;
    l.bottom_shown = bottom_shown;
    l.bottom_alpha = d.mode == DisplayOptions::Overlay ? d.opacity : 255;
    const float th = top_h ? static_cast<float>(top_h) : 240.0f;
    const float tw = g_top_aspect > 0 ? th * g_top_aspect : top_w ? static_cast<float>(top_w) : 400.0f;
    const float bw = bot_w ? static_cast<float>(bot_w) : 320.0f, bh = bot_h ? static_cast<float>(bot_h) : 240.0f;
    if (bottom_shown && d.mode == DisplayOptions::Stacked) {
        const float scale = std::min(w / std::max(tw, bw), h / (th + bh));
        const float x0 = (w - tw * scale) / 2, y0 = (h - (th + bh) * scale) / 2;
        l.top = {x0, y0, tw * scale, th * scale};
        l.bottom = {(w - bw * scale) / 2, y0 + th * scale, bw * scale, bh * scale};
        return l;
    }
    if (bottom_shown && d.mode == DisplayOptions::Side) {
        // the top screen gets what the touch screen (at the top screen's height scale, up to half of it) leaves, both
        // clear of the display cutout at the window's sides (1.0.2: g_cut_left, g_cut_right; none, as before)
        const float room = std::max(1.0f, w - g_cut_left - g_cut_right);
        const float scale = std::min(room / (tw + bw * 0.5f), h / th);
        const float bs = scale * 0.5f;
        const float x0 = g_cut_left + (room - (tw * scale + bw * bs)) / 2;
        l.top = {x0, (h - th * scale) / 2, tw * scale, th * scale};
        l.bottom = {x0 + tw * scale, (h - bh * bs) / 2, bw * bs, bh * bs};
        return l;
    }
    const float scale = std::min(w / tw, h / th);
    l.top = {(w - tw * scale) / 2, (h - th * scale) / 2, tw * scale, th * scale};
    if (bottom_shown) {
        const float bs = (h * d.size) / bh;
        const float bwp = bw * bs, bhp = bh * bs, m = 8;
        const bool right = d.corner == 0 || d.corner == 2, below = d.corner == 0 || d.corner == 1;
        l.bottom = {right ? w - bwp - m : m, below ? h - bhp - m : m, bwp, bhp};
    }
    return l;
}

// (1.0.2, S6) FSR 1 on the top screen as mh4u-app.ini has it ([Graphics] Upscale, Fsr1Sharpness; fsr1.h), never with
// PS1 style (the PS1 filter, Low-end mode's Brick): at the start and when the settings close (the panel sets its draft
// while it is open)
void ApplyFsr1() {
    const bool ps1 = app_setting_bool("Graphics", "Ps1Filter", false) ||
                     app_low_end_level(app_setting("Graphics", "LowEnd", "off")) == LOW_END_BRICK;
    fsr1_set(ps1 ? UPSCALE_OFF : fsr1_mode_of(app_setting("Graphics", "Upscale", "smooth").c_str()),  // (v11: SGSR 1 too)
             std::clamp(app_setting_int("Graphics", "Fsr1Sharpness", 80), 0, 100) / 100.0f);
}

}  // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    // The guest's 1 GiB of address space first, before SDL, EGL, the GPU driver, ImGui's fonts and everything else
    // have their share of a 32-bit phone's ~3 GiB: by the time the runtime starts, no 1 GiB hole is left (a Redmi 9A:
    // "cannot reserve 1024 MiB of address space for the guest", some 2800 map entries). pocket-native reserves its
    // view here for the same reason. On a 64-bit host the 4 GiB are just as easy to take now.
    mh4n::ReserveGuestAddressSpaceEarly();
    diag_start();  // (the session's clock on the log's lines: diag.h)
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_SENSOR)) {  // (sensors: the gyro's aim)
        Logf("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    const std::string internal = SDL_GetAndroidInternalStoragePath() ? SDL_GetAndroidInternalStoragePath() : "";
    // the app's own folder: the external one, or the internal one when the system has no external storage for it, as
    // GameFolderActivity.home() does (a Redmi Note 8: launch.txt was written there and never read, "No game folder at /game")
    std::string ext = SDL_GetAndroidExternalStoragePath() ? SDL_GetAndroidExternalStoragePath() : internal;
    // (the private folder instead when another app made the external one: AppHome.java, MHGU's gu-native #176)
    if (const std::string moved = FirstLine(internal + "/home.txt"); !moved.empty()) ext = moved;
    // the runtime logs to stderr: into log.txt in the app's external folder (Share log reads it there). (1.0.1) The last two
    // sessions' kept as log_prev.txt and log_prev2.txt: Share log has always sent "the session before", but nothing made it,
    // so every player's log had it empty and a crash's log was gone at the next start (MH4U_CATEGORIZADOS M03, M05)
    if (!ext.empty()) {
        std::rename((ext + "/log_prev.txt").c_str(), (ext + "/log_prev2.txt").c_str());
        std::rename((ext + "/log.txt").c_str(), (ext + "/log_prev.txt").c_str());
        std::freopen((ext + "/log.txt").c_str(), "w", stderr);
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
        diag_log_ready();  // (the Java side's lines may come in: com.mh4u.port.Diag)
    }
    // (the first line: which version a shared log comes from)
    std::fprintf(stderr, "[Info] App: MH4U for Android %s\n", MH4U_APP_VERSION);
    auto launch = ReadKeyValues(ext + "/launch.txt");
    // env=NAME=value NAME2=value: variables for this run (test runs over adb: MH4U_ADPF=0, MH4N_GPU_COUNTERS=1, ...)
    if (launch.count("env")) {
        std::istringstream vars(launch["env"]);
        std::string var;
        while (vars >> var) {
            const auto eq = var.find('=');
            if (eq != std::string::npos && eq > 0) setenv(var.substr(0, eq).c_str(), var.substr(eq + 1).c_str(), 1);
        }
    }
    diag_log_env();  // (the variables this start runs with: a test run's env=)
    const std::string game = launch.count("game") ? launch["game"] : ext + "/game";
    const std::string code_src = launch.count("code") ? launch["code"] : ext + "/libmh4u_code_native.so";
    const std::string user = launch.count("user") ? launch["user"] : ext + "/user";
    // Settings -> Save folder: the folder that holds the save's sdmc/ (the runtime opens no save there, and makes no new
    // one, while it can't be reached; SaveFolderActivity's start gate says so before the game starts). Only with the
    // app's own user folder, the one the entry's launch.txt always names: a test run's launch.txt names a user folder of
    // its own (a copy of a save) and plays with that, never with the player's save in the chosen folder. Its
    // save_folder= can name a folder of its own (a copy that holds sdmc/), to try the save folder without the player's
    const bool own_user = SameFolder(user, ext + "/user");
    const std::string save_folder =
        own_user ? FirstLine(ext + "/save_folder.txt") : (launch.count("save_folder") ? launch["save_folder"] : "");
    if (!own_user && FileExists(ext + "/save_folder.txt")) {
        Logf("a test run's user folder (%s): the player's save folder is not used", user.c_str());
    }
    SaveFolderMark mark;
    if (!save_folder.empty()) {
        auto device = ReadKeyValues(ext + "/device.txt");
        mark = SaveFolderMark{save_folder, device["id"], device["name"]};
        Logf("the save folder: %s%s", save_folder.c_str(), FileExists(save_folder + "/sdmc") ? "" : " (its sdmc folder is not there now)");
    }
    // (1.2) a notice the start gate left for the game's first pictures (SaveFolder.inGame: the save came from another device)
    if (auto notice = ReadKeyValues(ext + "/start_notice.txt"); !notice["en"].empty()) {
        std::remove((ext + "/start_notice.txt").c_str());
        Logf("start notice: %s", notice["en"].c_str());
        settings_panel_notice(notice["en"], notice["es"].empty() ? notice["en"] : notice["es"], 8);
    }
    // settings=<folder>: the app's own options (mh4u-app.ini) of this run, a test run's (the player's are in the external
    // files folder)
    app_settings_init(launch.count("settings") ? launch["settings"] : ext);
    diag_log_ini("mh4u-app.ini (the app's options; names and passwords hidden)", app_settings_path());
    cache_clear_start(user);  // (the menu's Clear shader cache: before the runtime reads any of it)
    // (1.0.2) Sound in screen recordings ([Audio] ScreenRecording, off): SDL's AAudio stream without its low-latency mode.
    // Low latency plays through the phone's MMAP path where it has one, which bypasses the mixer that a screen recorder
    // listens to (Android's playback capture): the recordings had no sound (MHGU's report, the same SDL here). Before the
    // runtime opens its sound
    if (app_setting_bool("Audio", "ScreenRecording", false)) {
        SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, "0");
        std::fprintf(stderr, "[Info] App: sound in screen recordings: the sound without the low-latency mode\n");
    }
    // HD texture packs (1.0's S26; mh4n gpu/native/hd_textures.h): the game folder's textures/, read in place, the
    // emulators' packs as they come (a folder of tex1_*.png with its pack.json, or Azahar's load/textures/<title id>/).
    // Never shipped: each player brings their own, and its memory is their call (the log says it)
    if (const std::string folder = FirstLine(ext + "/game_folder.txt"); !folder.empty() && !std::getenv("MH4N_TEXTURE_PACKS")) {
        const std::string packs = folder + "/textures";
        struct stat st {};
        if (stat(packs.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            setenv("MH4N_TEXTURE_PACKS", packs.c_str(), 1);
            std::fprintf(stderr, "[Info] App: texture packs from %s\n", packs.c_str());
        }
    }
    // (1.0.2) .nomedia in the game folder: the phone's gallery leaves out the pictures and videos in it and below it (a
    // texture pack's thousands of PNGs, a mod's files; gu-native #256: MHGU's movies showed in the gallery). Made once,
    // where the app can write; the files themselves are not touched.
    if (const std::string folder = FirstLine(ext + "/game_folder.txt");
        !folder.empty() && !FileExists(folder + "/.nomedia")) {
        if (std::FILE* f = std::fopen((folder + "/.nomedia").c_str(), "w")) {
            std::fclose(f);
            std::fprintf(stderr, "[Info] App: a .nomedia in the game folder now: the gallery leaves its pictures and videos out\n");
        }
    }
    // Texture packs > Pack texture size: Half (1.0.1, 4u-native #56; launch.txt's env= can set MH4N_HD_SCALE itself)
    if (app_setting("Graphics", "HdPackSize", "full") == "half") setenv("MH4N_HD_SCALE", "half", 0);
    // the single-screen mod (a code mod that is on in the user folder's load/mods, GameFolderActivity.syncMods or the
    // settings' Mods page): the game's touch menus are on the top screen, so the touch screen's corner starts hidden
    bool code_mod = false, touch_start_set = false;
    {
        const auto mods = mh4n::mods::Enabled(mh4n::mods::Folder(user), content_title_of(game));
        code_mod = std::any_of(mods.begin(), mods.end(), [](const mh4n::mods::Mod& m) { return m.code; });
        // (MH4U_TOUCH_START=hidden|shown in launch.txt's env=: a test run's start, whatever the library)
        const char* start = std::getenv("MH4U_TOUCH_START");
        if (start != nullptr && (std::strcmp(start, "hidden") == 0 || std::strcmp(start, "shown") == 0)) {
            ui_set_bottom_default(std::strcmp(start, "shown") == 0);
            touch_start_set = true;
        } else if (code_mod) {
            ui_set_bottom_default(false);
        }
    }
    const std::string code = internal + "/libmh4u_code_native.so";
    mkdir(user.c_str(), 0770);
    game_options_init(user);
    diag_log_ini("mh4u.ini (the port's game options)", user + "/mh4u.ini");
    content_init(user);  // (the settings' Mods and Cheats pages)
    content_set_game(game);  // (their title: USA or EUR, as the game folder's exheader says)
    {  // System > Your game > Verify game files (verify_files.h): where everything is, and the code library id this app runs with
        std::string wanted;
        size_t size = 0;
        if (void* data = SDL_LoadFile("code_library_id.txt", &size)) {  // (the APK's assets, as GameFolderActivity.wantedId)
            wanted.assign(static_cast<const char*>(data), size);
            SDL_free(data);
            while (!wanted.empty() && std::isspace(static_cast<unsigned char>(wanted.back()))) wanted.pop_back();
        }
        verify_files_init(VerifyPaths{ext, game, code, user, save_folder.empty() ? user : save_folder, wanted});
    }
    std::string eat_fast;  // the app's own cheats (faster eating and drinking) an earlier build added, taken out: the
    {                      // one that was on becomes the Comforts' row (eat_fast, written below)
        size_t size = 0;
        if (void* data = SDL_LoadFile("cheats/comer_rapido.txt", &size)) {  // (the APK's assets)
            eat_fast = content_take_port_cheats(std::string(static_cast<const char*>(data), size));
            SDL_free(data);
        }
    }
    // the port's options (the hooks read <user>/mh4u.ini): the first start writes this phone's (first_run.h: a weak
    // phone in Low-end mode at 30 FPS, the others at 60; the picture as wide as the screen); afterwards the player's own
    // file only gets a key the settings show with the app's default that the app's own file lacks (first_run_fill)
    if (!FileExists(user + "/mh4u.ini")) first_run_write(user + "/mh4u.ini", first_run_probe());
    else first_run_fill(user + "/mh4u.ini");
    if (!eat_fast.empty()) game_option_set("eat_fast", eat_fast);  // (the cheat that was on, as the row)
    // one screen (S45, mh4u.ini's single_screen: mh4n port/src/onescreen.cpp puts the touch screen's menus on the top
    // screen): the touch screen's corner starts hidden too (its button brings it back). Off for the game while a code mod
    // is on: a single-screen mod (jM5557's, Heavenfall) moves the same menus with its own code (the hooks read the
    // environment after mh4u.ini; the settings' row says why it is off)
    {
        std::string one;
        for (const auto& [k, v] : ReadKeyValues(user + "/mh4u.ini")) {
            std::string key = k, value = v;
            while (!key.empty() && key.back() == ' ') key.pop_back();
            while (!value.empty() && (value.back() == ' ' || value.back() == '\r')) value.pop_back();
            while (!value.empty() && value.front() == ' ') value.erase(0, 1);
            if (key == "single_screen") one = value;
        }
        const bool on = one == "1" || one == "on" || one == "true" || one == "yes";
        // (the settings button's place while those menus are open: touch_set_one_screen; a test run's MH4U_SINGLE_SCREEN
        // in launch.txt's env= sets the mode as the hooks read it)
        const char* env_one = std::getenv("MH4U_SINGLE_SCREEN");
        const std::string run_one = env_one != nullptr ? env_one : one;
        const bool run_on = run_one == "1" || run_one == "on" || run_one == "true" || run_one == "yes";
        ui_set_one_screen(code_mod || (run_on && content_title() == kContentTitle));
        if (code_mod) {
            setenv("MH4U_SINGLE_SCREEN", "off", 1);
            if (on) Logf("one screen: off for this start (a code mod is on)");
        } else if (on && !touch_start_set && content_title() == kContentTitle) {
            // (the USA game only: another region's library made before 1.0 has no addresses for it, and the hooks keep
            // the mode off then, so its touch screen stays in view)
            ui_set_bottom_default(false);
        }
    }
    Logf("game %s, code %s, user %s", game.c_str(), code_src.c_str(), user.c_str());
    {
        auto ini = ReadKeyValues(user + "/mh4u.ini");
        float fps = 30;
        for (const auto& [k, v] : ini) {
            std::string key = k;
            while (!key.empty() && key.back() == ' ') key.pop_back();
            if (key == "fps") fps = static_cast<float>(std::atof(v.c_str()));
        }
        CallActivity("setFrameCap", "(F)V", static_cast<double>(fps > 0 ? fps : 30));  // (a float goes as a double)
        perf_hint_set_fps(fps > 0 ? fps : 30);
    }

    SDL_Window* window = SDL_CreateWindow("MH4U", 0, 0, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        Logf("SDL_CreateWindow: %s", SDL_GetError());
        return 1;
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        Logf("SDL_CreateRenderer: %s", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    {
        float fps = 30;
        for (const auto& [k, v] : ReadKeyValues(user + "/mh4u.ini")) {
            std::string key = k;
            while (!key.empty() && key.back() == ' ') key.pop_back();
            if (key == "fps") fps = static_cast<float>(std::atof(v.c_str()));
        }
        display_set_frame_rate(window, fps > 0 ? fps : 30);
    }
    int win_w = 0, win_h = 0;
    SDL_GetRenderOutputSize(renderer, &win_w, &win_h);
    Logf("window %dx%d, renderer %s", win_w, win_h, SDL_GetRendererName(renderer));
    // The screen's own size for the shape and the 3D resolution: the window can be smaller here, before the system
    // bars are hidden (the Anbernic's came 960x678 on a 960x720 screen, and the picture kept bars above and below)
    int screen_w = win_w, screen_h = win_h;
    if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window))) {
        if (mode->w > 0 && mode->h > 0) {
            screen_w = std::max(mode->w, mode->h);
            screen_h = std::min(mode->w, mode->h);
        }
    }
    Logf("screen %dx%d", screen_w, screen_h);
    g_top_aspect = TopAspectFromIni(user + "/mh4u.ini", screen_w, screen_h);
    Logf("top screen shape %.4f (0: the picture's)", g_top_aspect);
    // (the touch layout and its profiles beside the settings: a test run's settings= folder keeps them apart from the
    // player's own, as MHGU_HOME does in the MHGU port; a player's start has no settings= and keeps them in ext)
    ui_init(window, renderer, launch.count("settings") ? launch["settings"] : ext);
    {
        const char* cpu = std::getenv("MH4U_PRESENT_CPU");
        g_want_shared = shared_screens_init(renderer) && !(cpu != nullptr && *cpu == '1');
        second_screen_init(renderer);  // (1.0.2: the touch screen on a second display, when the player wants it)
        g_publish_event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (g_publish_event >= 0) SDL_AddEventWatch(WakeMainLoop, nullptr);
        Logf("screens: %s", g_want_shared ? "straight from the renderer's buffers" : "pixels read back and uploaded");
        const bool frame_gen = app_setting_bool("Graphics", "FrameGen", false);
        frame_gen_set_enabled(frame_gen);  // ([Graphics] FrameGen: frame_gen.h)
        // (and the screen's refresh rate picked again: twice the FPS limit or more with it on, where the screen has one)
        CallActivity("setFrameGen", "(Z)V", static_cast<int>(frame_gen));  // (a boolean goes as an int)
        std::fprintf(stderr, "[Info] App: screens: %s\n",
                     g_want_shared ? "straight from the renderer's buffers" : "pixels read back and uploaded");
    }
    // the controllers and a keyboard (the maps of controllers the player made are kept beside mh4u-app.ini); the touch
    // screen for the input script of a test run (MH4U_TEST_INPUT)
    controls_init(ext, [](bool down, int x, int y) {
        auto* rt = g_runtime.load();
        auto live = rt ? mh4n::input_live::Find(*rt) : nullptr;
        if (!live) return;
        if (down) live->SetTouch(mh4n::input_live::TouchPoint{static_cast<u16>(x), static_cast<u16>(y)});
        else live->SetTouch(std::nullopt);
    });
    perf_hint_thread(PERF_RENDER);
    thread_place_role(PLACE_PRESENT);
    thread_place_init();  // (MH4N_PERF_NICE, MH4N_PERF_AFFINITY: off unless launch.txt's env= turns them on)
    // the game's frames start on its VBlank and the VBlank follows the display's vsync (hooks.cpp UpdateFrameTiming,
    // display_vsync.cpp): one picture a vsync, without the beat of three clocks; the limiter's spin is a sleep
    // (launch.txt's env= can set MH4U_PACE=limiter, MH4U_LIMITER_SLEEP=0, MH4U_VBLANK_LOCK=off: as before)
    setenv("MH4U_PACE", "vblank", 0);
    setenv("MH4U_LIMITER_SLEEP", "1", 0);
    // the cartridge's modelled file delays at a quarter (D26, D71; fs FsState::Delay): a load's longest frame on the
    // three phones 120-153 -> 49-90 ms, the game's scenes as at 100 % on the PC runner (pacing.md, section 13); the
    // runners keep 100 %. launch.txt's env= can set MH4N_IO_LATENCY_SCALE=100: as before
    setenv("MH4N_IO_LATENCY_SCALE", "25", 0);
    display_vsync_start();
    present_pacing_set_deadline_query([] { return CallActivityLong("presentationDeadlineNs"); });
    gpu_driver_setup();  // (the driver the game's Vulkan goes through: the system's, or the player's own for an Adreno)
    crash_screen_install();  // (a crash: the error screen with Share log, instead of the app vanishing)
    app_live_start();        // (the shadows and the reverb as mh4u-app.ini has them)
    {  // (the colour filter as mh4u-app.ini has it: Graphics & Audio > Colour; all 0, the screens drawn as always)
        ColourAdjust colour;
        app_colour(&colour);
        shared_screens_set_colour(colour);
        shared_screens_set_ps1(app_setting_bool("Graphics", "Ps1Filter", false),  // (PS1 style, 1.0.1.1: off as it comes)
                               app_low_end_level(app_setting("Graphics", "LowEnd", "off")) == LOW_END_BRICK ||
                                   app_setting("Graphics", "Upscale", "smooth") == "sharp");  // (v11: Sharp pixels)
        ApplyFsr1();  // (1.0.2: FSR 1 on the top screen, off as it comes)
        shared_screens_set_fast_top(app_setting_bool("Graphics", "FastTopScreen", false));  // (1.0.2: off as it comes)
        vignette_set(app_setting_int("Colour", "Vignette", 0));  // (v11: off as it comes, vignette.h)
        perf_hint_set_heat_limit(app_heat_limit());  // (v11, 1.2: the Heat limit, normal as it comes)
    }

    std::string problem;
    if (!FileExists(game + "/exheader.bin")) problem = "No game folder at " + game;
    else if (!CopyIfChanged(code_src, code)) problem = "No code library at " + code_src;
    if (problem.empty()) {  // (and its .id beside it: the runtime checks that the two come from the same build, S48)
        // (always copied: a few bytes, and an .id of the same size and an older date is another build's)
        const auto stem = [](const std::string& so) { return so.substr(0, so.size() - 3); };
        std::ifstream in(stem(code_src) + ".id", std::ios::binary);
        std::string id((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.is_open() && !id.empty()) std::ofstream(stem(code) + ".id", std::ios::binary | std::ios::trunc) << id;
        else unlink((stem(code) + ".id").c_str());
    }

    // the game, on its own thread
    std::thread game_thread;
    if (problem.empty()) {
        Port::Hooks::SetWindowSize(static_cast<std::uint32_t>(std::max(screen_w, screen_h)),
                                   static_cast<std::uint32_t>(std::min(screen_w, screen_h)));
        std::vector<std::string> args = {"mh4u", game, "--code", code, "--user", user, "--gpu", "native-display",
                                         "--input-source", "live", "--audio", "sdl",
                                         // (--frames without --ms: no time limit; this frame is years away)
                                         "--frames", "4000000000"};
        if (!save_folder.empty()) {
            args.push_back("--saves");
            args.push_back(save_folder + "/sdmc");
        }
        // the settings that apply at start (mh4u-app.ini): the sound's volume, the 3D resolution, the renderer's thread
        std::string render_thread = "on";
        std::string renderer = "vulkan";  // [Graphics] Renderer: vulkan (gpu/native) or gles (gpu/gles, the alternative)
        int render_percent = kRenderScaleDefault;  // (the phone's own resolution unless the player chose less)
        app_set_window_size(screen_w, screen_h);
        {
            std::ifstream app_ini(app_settings_path());
            std::string line, section;
            while (std::getline(app_ini, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (!line.empty() && line[0] == '[') section = line.substr(1, line.find(']') - 1);
                const auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string key = line.substr(0, eq), value = line.substr(eq + 1);
                while (!key.empty() && key.back() == ' ') key.pop_back();
                while (!value.empty() && value.front() == ' ') value.erase(0, 1);
                if (section == "Audio" && key == "Volume") {
                    args.push_back("--volume");
                    args.push_back(std::to_string(std::clamp(std::atoi(value.c_str()), 0, 100)));
                }
                if (section == "Graphics" && key == "RenderScale") {  // the 3D resolution: % of the phone's, 0 the 3DS's
                    render_percent = std::clamp(std::atoi(value.c_str()), 0, kRenderScaleMax);
                }
                if (section == "Graphics" && key == "RenderThread") {  // the renderer on a thread of its own (on|off)
                    render_thread = value == "off" ? "off" : "on";
                }
                if (section == "Graphics" && key == "Renderer") {
                    // (vulkan, the renderer on the phone's Vulkan driver; gles, the alternative one on its own GLES 3
                    // context: gpu/gles, for a Vulkan driver that misdraws the game's draws)
                    renderer = value;
                }
            }
        }
        // the 3D resolution, and the Adreno fix's floor (first_run.h: an Adreno on a system driver older than 1.1.128
        // misdraws below 720 lines, 4u-native #7), both told in log.txt: what a shared log has to show
        const int asked_times = render_scale_times(render_percent);
        const int scale_times = render_scale_used(render_percent, app_adreno_fix());
        {
            const uint32_t api = first_run_gpu_api();
            std::fprintf(stderr, "[Info] App: 3D resolution %d %% of %dx%d: %dx the 3DS's\n", render_percent, screen_w, screen_h,
                         asked_times);
            if (adreno_fix_applies()) {
                std::fprintf(stderr, "[Info] App: Adreno fix %s: %s on a Vulkan %u.%u.%u driver (V@%04d)%s\n",
                             app_adreno_fix() ? "auto" : "off", first_run_gpu_name().c_str(), (api >> 22) & 0x7Fu,
                             (api >> 12) & 0x3FFu, api & 0xFFFu, first_run_qualcomm_driver(),
                             scale_times != asked_times ? ": drawn at 3x (it misdraws below 720 lines)" : "");
            } else if (first_run_gpu_name().find("610") != std::string::npos && first_run_qualcomm_driver() >= 600) {
                std::fprintf(stderr, "[Info] App: Adreno fix: %s on its driver V@%04d: no 3x floor (its lost devices came on V@0502)\n",
                             first_run_gpu_name().c_str(), first_run_qualcomm_driver());
            }
            if (const int limit = gpu_scale_limit(); limit > 0 && adreno_fix_scale(asked_times, app_adreno_fix()) > limit) {
                std::fprintf(stderr, "[Info] App: 3D resolution: drawn at %dx, the most this GPU can (its images go up to %u "
                                     "pixels, the render targets are 1024 of the 3DS's rows times it)\n",
                             scale_times, first_run_gpu_max_image());
            }
        }
        args.push_back("--scale");
        args.push_back(std::to_string(scale_times));
        // the game's dither pattern is a fine grid over everything above 1x: off there unless mh4u.ini says otherwise
        if (scale_times > 1) {
            bool dither_set = false;
            for (const auto& [k, v] : ReadKeyValues(user + "/mh4u.ini")) {
                std::string key = k;
                while (!key.empty() && key.back() == ' ') key.pop_back();
                dither_set |= key == "dither";
            }
            if (!dither_set) setenv("MH4U_DITHER", "0", 1);
        }
        args.push_back("--render-thread");
        args.push_back(render_thread);
        // PowerVR's shader compiler crashes building the ubershader (libusc.so, a GE8300): no background builds there, a
        // missing pipeline is built when it is first drawn (tested with --no-ubershader on a Mali: the same picture)
        // (its compiler also crashed building the saved list on a worker while the renderer built its own: so 0.1.6 to
        // 0.1.9.2 built every pipeline on the renderer thread when first drawn, with no list, and the game stopped at every
        // new effect in every session, 4u-native #48. 1.0, as MHGU for Android's: the list again, compiled from the start
        // on one worker, and every driver compile, the renderer's too, takes one lock (mh4n backend/core/device.cpp
        // OneCompileAtATime): never two at once.)
        // A PowerVR Rogue (GE8300, GE8320, GM9446...) is back to 0.1.9.2's way, with no list: on 1.0 a GE8300 and a
        // GE8320 (driver 1.15@6070602) closed at every start from their second session on, the first one with a list to
        // compile, with a SIGSEGV in the driver's compiler (libusc.so PVRUniFlexCompileToHw) on the renderer's thread
        // while the worker compiled the list (243 of 350 keys done, and 865 keys). The lock covers the app's calls into
        // the compiler, but the Rogue driver also compiles inside the renderer's own Vulkan calls, outside it. 0.1.6 to
        // 0.1.9.2 built every pipeline on the renderer thread and never closed so. A PowerVR B-Series (BXM-8-256, its
        // own driver) keeps 1.0's list on one worker: it plays so (4u-native #31). MH4U_POWERVR_LIST=1: the list on any
        // PowerVR, =0: on none (test aids; launch.txt's env=).
        if (first_run_gpu_name().find("PowerVR") != std::string::npos) {
            const char* list_env = std::getenv("MH4U_POWERVR_LIST");
            const bool rogue = first_run_gpu_name().find("Rogue") != std::string::npos;
            const bool list = list_env != nullptr && (*list_env == '0' || *list_env == '1') ? *list_env == '1' : !rogue;
            args.push_back("--no-ubershader");
            if (list) {
                args.push_back("--pipeline-workers");
                args.push_back("1");
            } else {
                args.push_back("--no-pipeline-list");
            }
            const char* how = list ? "pipelines built one at a time, the saved list on one worker from the start, no ubershader"
                              : rogue && list_env == nullptr
                                  ? "pipelines built one at a time when first drawn, no ubershader, no list at start (a Rogue: "
                                    "as 0.1.9.2, its compiler closed the game with the list on a worker)"
                                  : "pipelines built one at a time when first drawn, no ubershader, no list at start";
            Logf("PowerVR: %s", how);
            // (in log.txt too: what a shared log has to show, 4u-native #31)
            std::fprintf(stderr, "[Info] App: PowerVR (%s): %s\n", first_run_gpu_name().c_str(), how);
            // A PowerVR GM9446 (Helio P90, P95) played on with the screen black: no Vulkan error, the renderer drawing and
            // the shared buffers made and shown, with nothing on them (Discord: an Oppo Reno4 F on driver 1.13@5776728 and
            // an Oppo Reno 3, MH4U 1.0 and 1.0.1). It gets the screens as pixels read back and uploaded, as every phone did
            // before the shared buffers (the renderer asks WantsSharedPictures later, when it starts).
            // MH4U_PRESENT_CPU=0: the shared buffers there too (a test aid; =1 the pixels on any GPU).
            const char* cpu = std::getenv("MH4U_PRESENT_CPU");
            if (g_want_shared && first_run_gpu_name().find("GM9446") != std::string::npos && !(cpu != nullptr && *cpu == '0')) {
                g_want_shared = false;
                Logf("screens: pixels read back and uploaded (a PowerVR GM9446: its shared buffers showed black)");
                std::fprintf(stderr, "[Info] App: screens: pixels read back and uploaded (%s: its shared buffers showed black)\n",
                             first_run_gpu_name().c_str());
            }
        }
        // A Huawei Maleoon's compiler closed the game while three workers built pipelines at once (a Maleoon 910 on driver
        // B236: a SIGSEGV in libbishenggpucompiler at 0:46 and at 3:44 into two sessions; Discord, MH4U 1.0.2.5): the saved
        // list on one worker, and every driver compile, the renderer's own too, one at a time (mh4n's OneCompileAtATime
        // takes a Maleoon as well). MH4U_MALEOON_WORKERS=<n>: n workers there (a test aid; launch.txt's env=).
        if (first_run_gpu_name().find("Maleoon") != std::string::npos) {
            const char* w = std::getenv("MH4U_MALEOON_WORKERS");
            const std::string workers = w != nullptr && std::atoi(w) > 0 ? std::to_string(std::atoi(w)) : "1";
            args.push_back("--pipeline-workers");
            args.push_back(workers);
            Logf("Maleoon: the saved list on %s worker(s), one driver compile at a time", workers.c_str());
            std::fprintf(stderr, "[Info] App: Maleoon (%s): the saved list on %s worker(s), one driver compile at a time\n",
                         first_run_gpu_name().c_str(), workers.c_str());
        }
        // the renderer's thread joins the performance-hint session as the game's does (it carries the frame as much;
        // PERF_SUBMIT would join only after reporting frame after frame)
        mh4n::gpu::queue::SetRendererThreadStartHook([] {
            perf_hint_thread(PERF_GAME);
            thread_place_role(PLACE_RENDER);
        });
        // The renderer: the phone's Vulkan driver (the default) or the alternative GLES path (gpu/gles)
        const bool gles_renderer = renderer == "gles" || renderer == "GLES" || renderer == "gles3" ||
                                   renderer == "GLES3" || renderer == "gl" || renderer == "opengl";
        if (gles_renderer) {
            for (std::size_t i = 0; i + 1 < args.size(); ++i) {
                if (args[i] == "--gpu") {
                    args[i + 1] = "gles-display";
                }
            }
            Logf("renderer: GLES (gpu/gles), an OpenGL ES context of its own, not the Vulkan driver");
        } else if (renderer != "vulkan" && renderer != "Vulkan") {
            Logf("renderer: \"%s\" is not one: Vulkan is used (vulkan|gles)", renderer.c_str());
        }
        if (launch.count("args")) {
            std::istringstream extra(launch["args"]);
            std::string a;
            while (extra >> a) args.push_back(a);
        }
        // The link hold (mh4n's --link-hold, as on PC): in a Gathering Hall, when the host has sent nothing for half a
        // second, the game clock waits for it, so that the game doesn't take a late host for gone and leave the hall. A
        // room sends every frame reliably and in order, so one lost on a hub's slow link (or a PC host's stall) holds
        // the rest back for about a second, which the game counts as a host that left. launch.txt's args may set another
        // value (--link-hold 0: off).
        if (std::find(args.begin(), args.end(), "--link-hold") == args.end()) {
            args.push_back("--link-hold");
            args.push_back("500");
        }
        // The controls reach the game at its next HID update (about 4 ms), not at the next boundary of a game frame
        // (--input-latch frame, the runner's default, D59: a recorded session then replays exactly). That boundary (the
        // frame counter's change) falls in the middle of a frame's work, after the game read its pad, and the game reads
        // it again only after its next wait for the VBlank: a press waited from one to two frames (33 to 67 ms at 30 FPS)
        // more than the game's own reading needs. Not with --record-input or an --input-latch of launch.txt's, nor with
        // MH4U_INPUT_LATCH=frame.
        {
            const bool given = std::any_of(args.begin(), args.end(), [](const std::string& a) {
                return a == "--input-latch" || a == "--record-input";
            });
            const char* latch = std::getenv("MH4U_INPUT_LATCH");
            if (!given) {
                args.push_back("--input-latch");
                args.push_back(latch != nullptr && std::strcmp(latch, "frame") == 0 ? "frame" : "none");
            }
        }
        game_thread = std::thread([args] {
            mh4n::SetHostThreadName("mh4u-game");
            perf_hint_thread(PERF_GAME);  // (the guest's code and the renderer both run here)
            thread_place_role(PLACE_GAME);
            std::vector<const char*> argv;
            for (const auto& a : args) argv.push_back(a.c_str());
            const mh4n::Options options = mh4n::ParseOptions("runner", static_cast<int>(argv.size()), argv.data());
            int status = 2;
            if (options.ok()) {
                mh4n::Runtime runtime;
                status = runtime.Boot(options);
            }
            Logf("the game ended with status %d", status);
            g_game_status.store(status);
            g_runtime.store(nullptr);
            g_game_done.store(true);
        });
    } else {
        Logf("%s", problem.c_str());
    }

    // the two screens as the window shows them (shared_screens.h): a screen whose picture did not change (the game at
    // 30 FPS, the touch screen between menus) is not taken again, and the touch screen only when it is shown
    SharedScreenView views[2];
    SharedScreenView& top_view = views[0];
    top_view.top = true;  // (PS1 style's dithering: the top screen only)
    SharedScreenView& bottom_view = views[1];
    u64 shown_sequence = 0;
    u32 shown_game_frame = 0;
    bool bottom_shown = true;
    bool running = true;
    bool quitting = false;  // (the player closed the app: the game's end is no error)
    bool paused_in_background = false;  // (the game's clock stopped while the app was away)
    bool paused_for_menu = false;       // (and while the settings are open, playing alone: [Interface] PauseInMenu)
    SDL_FingerID touch_finger = 0;
    bool touching = false;
    bool touching_items = false;  // (the finger came down on the quick items' piece: its part of the touch screen)
    // (1.0.2) the touch screen on the second display (second_screen.h): asked of the Java side, shown there now (its
    // window has a surface), a finger on it is the touch screen's, its picture changed since it was last drawn there
    bool second_asked = false, second_active = false, touching_second = false, second_dirty = false;
    int second_touches_logged = 0;
    // MH4U_TEST_SECOND_SCREEN=1 (launch.txt's env=): a test card as the touch screen while the game gives none, a cross
    // where the last finger on the second display was
    static const bool second_test = [] { const char* v = std::getenv("MH4U_TEST_SECOND_SCREEN"); return v != nullptr && *v == '1'; }();
    int second_test_x = -1, second_test_y = -1;
    bool second_test_new = second_test;
    DisplayOptions display = ReadDisplayOptions(app_settings_path());
    ReadCutoutSides(win_w);
    Layout layout = ComputeLayout(win_w, win_h, 400, 240, 320, 240, bottom_shown, display);
    mh4n::InputState last_sent;

    auto touch_at = [&](float x, float y, bool down) {
        auto* rt = g_runtime.load();
        if (rt == nullptr) return;
        auto live = mh4n::input_live::Find(*rt);
        if (!live) return;
        if (!down) {
            live->SetTouch(std::nullopt);
            return;
        }
        int tx = 0, ty = 0;
        if (touching_items) g_items_hot_until.store(SDL_GetTicks() + 1500, std::memory_order_relaxed);  // (its count)
        if (touching_items && quick_items_touch(x, y, &tx, &ty)) {  // (1.0.1.1: the piece's part of the touch screen)
            live->SetTouch(mh4n::input_live::TouchPoint{static_cast<u16>(tx), static_cast<u16>(ty)});
            return;
        }
        const SDL_FRect& b = layout.bottom;
        const float u = (x - b.x) / b.w, v = (y - b.y) / b.h;
        live->SetTouch(mh4n::input_live::TouchPoint{static_cast<u16>(std::clamp(u, 0.0f, 0.999f) * 320),
                                                    static_cast<u16>(std::clamp(v, 0.0f, 0.999f) * 240)});
    };
    auto inside_bottom = [&](float x, float y) {
        const SDL_FRect& b = layout.bottom;
        return layout.bottom_shown && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
    };

    int town_touch_last = -1, town_touch_x = 0, town_touch_y = 0;  // (the town's tap last given: town.h)
    // the controllers', the keyboard's and the touch controls' state, to the game when it changed
    auto send_input = [&] {
        const UiInput ui = ui_take_input();
        const ControlsInput pad = controls_input(shown_game_frame);
        mh4n::InputState in;
        in.buttons = pad.buttons | ui.buttons;
        const bool ui_circle = ui.circle_x != 0 || ui.circle_y != 0, ui_cstick = ui.cstick_x != 0 || ui.cstick_y != 0;
        in.circle_x = ui_circle ? ui.circle_x : pad.circle_x;  // (the circle pad is positive upwards)
        in.circle_y = ui_circle ? ui.circle_y : pad.circle_y;
        in.cstick_x = ui_cstick ? ui.cstick_x : pad.cstick_x;
        in.cstick_y = ui_cstick ? ui.cstick_y : pad.cstick_y;
        in.zl = pad.zl || ui.zl;
        in.zr = pad.zr || ui.zr;
        // (the port's kick, target and skip buttons see ZL and ZR even with the game's Circle Pad Pro option off)
        Port::Hooks::SetHostTriggers(in.zl, in.zr);
        const float yaw = ui.cam_yaw + pad.cam_yaw, pitch = ui.cam_pitch + pad.cam_pitch;
        if (yaw != 0 || pitch != 0) {
            Port::Hooks::AddCameraTurn(yaw, pitch);
        }
        // the town's actions (town.h): a tap on the touch screen where the town's panel has one, and the large touch
        // screen's cursor and Back; a finger on the touch screen has it first
        in.buttons |= town_buttons();
        {
            int tx = 0, ty = 0;
            const int t = touching ? -1 : town_touch(&tx, &ty);
            if (t != town_touch_last || (t == 1 && (tx != town_touch_x || ty != town_touch_y))) {
                if (auto* rt = g_runtime.load()) {
                    if (auto live = mh4n::input_live::Find(*rt)) {
                        if (t == 1) live->SetTouch(mh4n::input_live::TouchPoint{static_cast<u16>(tx), static_cast<u16>(ty)});
                        else if (town_touch_last == 1 && !touching) live->SetTouch(std::nullopt);
                    }
                }
                town_touch_last = t, town_touch_x = tx, town_touch_y = ty;
            }
        }
        if (auto* rt = g_runtime.load(); rt != nullptr && !(in == last_sent)) {
            if (auto live = mh4n::input_live::Find(*rt)) {
                live->Set(in);
                last_sent = in;
                mh4n::pacing::Mark(mh4n::pacing::kInputSet, in.buttons);  // (the pacing trace: a press's way to the screen)
            }
        }
    };
    // Presenting costs the phone (the UI drawn, the buffer queued to the system): a loop turn presents when there
    // is something to show (a new picture of the game, an input, the menu open), and at 30 a second for a moment
    // after an input (held buttons and sticks); otherwise it sends the input and waits for an event a moment.
    u64 last_present_ms = 0, last_input_ms = 0, last_frame_present_ms = 0;
    bool new_picture = false;
    bool new_frame = false;     // (the top screen's picture changed since the last present: a new game frame)
    bool bottom_dirty = false;  // (the touch screen changed and is not presented yet)
    while (running) {
        mark.Tick(SDL_GetTicks());
        bool had_events = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            had_events = true;
            last_input_ms = SDL_GetTicks();
            DiagWindowEvent(e);  // (the log's timeline: background, focus, size, low memory)
            switch (e.type) {  // (the pacing trace: when an input came, and how long SDL had it)
            case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: case SDL_EVENT_JOYSTICK_BUTTON_DOWN: case SDL_EVENT_JOYSTICK_BUTTON_UP:
            case SDL_EVENT_JOYSTICK_AXIS_MOTION: case SDL_EVENT_JOYSTICK_HAT_MOTION: case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
                if (mh4n::pacing::Trace::Get().On()) {
                    const Uint64 t = SDL_GetTicksNS();
                    mh4n::pacing::Mark(mh4n::pacing::kAppInput,
                                       static_cast<std::uint32_t>(t > e.common.timestamp ? (t - e.common.timestamp) / 1000 : 0));
                }
                break;
            default:
                break;
            }
            if (e.type != 0 && e.type == second_screen_event_type()) {
                // (1.0.2) the second display: a finger on the touch screen shown there (as one on the window's touch
                // screen: one finger, the first), or its surface came or went (the loop looks again below)
                int tx = 0, ty = 0;
                bool inside = false;
                const SecondScreenAction act = second_screen_event(e, &tx, &ty, &inside);
                const auto give = [&](bool down) {
                    auto* rt = g_runtime.load();
                    auto live = rt ? mh4n::input_live::Find(*rt) : nullptr;
                    if (!live) return;
                    if (down) live->SetTouch(mh4n::input_live::TouchPoint{static_cast<u16>(tx), static_cast<u16>(ty)});
                    else live->SetTouch(std::nullopt);
                };
                if (act == SECOND_TOUCH_DOWN && !touching && second_active && inside) {
                    touching = true, touching_second = true, touching_items = false;
                    give(true);
                    if (second_test) second_test_x = tx, second_test_y = ty, second_test_new = true;
                    if (second_touches_logged < 10 || second_test)  // (the first ten a session: where the fingers land)
                        std::fprintf(stderr, "[app] %s: a finger on the second display at %d,%d of the touch screen%s\n", diag_clock(),
                                     tx, ty, ++second_touches_logged == 10 && !second_test ? " (no more of these this session)" : "");
                } else if (act == SECOND_TOUCH_MOVE && touching && touching_second) {
                    give(true);
                    if (second_test) second_test_x = tx, second_test_y = ty, second_test_new = true;
                } else if (act == SECOND_TOUCH_UP && touching && touching_second) {
                    touching = false, touching_second = false;
                    give(false);
                    if (second_test) std::fprintf(stderr, "[app] %s: the finger left the second display at %d,%d\n", diag_clock(), tx, ty);
                }
                continue;
            }
            // (the controllers and the keyboard: controls.cpp keeps their state, and takes START with SELECT)
            if (controls_event(e) || ui_event(e, UiScreens{layout.top, layout.bottom, layout.bottom_shown})) {
                continue;
            }
            switch (e.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_TERMINATING:
                running = false;
                quitting = true;
                break;
            case SDL_EVENT_DID_ENTER_BACKGROUND:
                // the game stops where it is while the app is away (its clock stands still: no time is made up), unless
                // the player wants it to go on ([Interface] PauseInBackground off: a hunt with others online)
                if (auto* rt = g_runtime.load(); rt != nullptr && app_setting_bool("Interface", "PauseInBackground", true)) {
                    rt->Clock().Pause();
                    paused_in_background = true;
                }
                break;
            case SDL_EVENT_DID_ENTER_FOREGROUND:
                display_frame_rate_refresh();  // (the surface may be a new one)
                thread_place_resume();         // (Android's cpuset gave the threads back all of its cores)
                if (auto* rt = g_runtime.load(); rt != nullptr && paused_in_background && !paused_for_menu) rt->Clock().Resume();
                paused_in_background = false;
                break;
            case SDL_EVENT_FINGER_DOWN: {
                const float x = e.tfinger.x * win_w, y = e.tfinger.y * win_h;
                if (!touching && inside_bottom(x, y)) {
                    touching = true, touching_items = false;
                    touch_finger = e.tfinger.fingerID;
                    touch_at(x, y, true);
                } else if (!touching && !touch_editing() && quick_items_hit(x, y)) {
                    touching = true, touching_items = true;
                    touch_finger = e.tfinger.fingerID;
                    touch_at(x, y, true);
                }
                break;
            }
            case SDL_EVENT_FINGER_MOTION:
                if (touching && !touching_second && e.tfinger.fingerID == touch_finger) {
                    touch_at(e.tfinger.x * win_w, e.tfinger.y * win_h, true);
                }
                break;
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_CANCELED:
                if (touching && !touching_second && e.tfinger.fingerID == touch_finger) {
                    touching = false;
                    if (touching_items) g_items_hot_until.store(SDL_GetTicks() + 1500, std::memory_order_relaxed);
                    touch_at(0, 0, false);
                    touching_items = false;
                }
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                display_frame_rate_refresh();
                SDL_GetRenderOutputSize(renderer, &win_w, &win_h);
                ReadCutoutSides(win_w);
                break;
            case SDL_EVENT_RENDER_DEVICE_RESET:
                // the GL context was lost: every texture of the screens is made again from the next picture
                shared_screens_reset(views, 2);
                second_screen_reset();
                frame_gen_reset();
                fsr1_reset();
                shown_sequence = 0;
                Logf("the renderer's device was reset: the screens' textures are made again");
                break;
            default:
                break;
            }
        }
        if (g_game_done.load()) {
            running = false;
        }
        // the settings open while playing alone: the game waits, as on the console's HOME menu (gu-native #94, the same
        // in MHGU for Android); in a room it goes on, as the others' games do
        if (auto* rt = g_runtime.load()) {
            const auto room = mh4n::rooms::GetStatus().state;
            const bool alone = room != mh4n::rooms::State::Joined && room != mh4n::rooms::State::Moderator;
            static unsigned read_version = ~0u;
            static bool pause_in_menu = true;
            if (read_version != app_settings_version()) {
                read_version = app_settings_version();
                pause_in_menu = app_setting_bool("Interface", "PauseInMenu", true);
            }
            // (the layout editor too; the settings' HUD size just changed: a moment of every 100 ms runs, touch.cpp)
            // (1.0.2: not the chat window afloat - the game goes on under it, settings_panel.h)
            const bool want = ((ui_settings_open() && !settings_panel_chat_floating() && !touch_hud_size_runs()) || touch_editor_holds()) &&
                              alone && pause_in_menu;
            static bool said_in_editor = false;  // (the editor's steps while a part is dragged: logged once)
            if (want && !paused_for_menu) {
                rt->Clock().Pause();
                paused_for_menu = true;
                if ((!touch_editing() || !said_in_editor) && !touch_hud_size_recent()) {
                    Logf("the game waits while the menu is open");
                    std::fprintf(stderr, "[app] %s: the game waits while the menu is open\n", diag_clock());  // (1.0.1: in log.txt too)
                }
                said_in_editor = touch_editing();
            } else if (!want && paused_for_menu) {
                paused_for_menu = false;
                if (!paused_in_background) rt->Clock().Resume();
                if (!touch_editing() && !touch_hud_size_recent()) {
                    Logf("the game goes on"), said_in_editor = false;
                    std::fprintf(stderr, "[app] %s: the game goes on\n", diag_clock());
                }
            }
        }
        // the controls to the game now, before this turn draws and presents (a present can wait for a buffer of the
        // window's: the press would wait with it)
        if (had_events) send_input();

        // the newest screens (taken under the lock, shown outside it: the renderer publishes meanwhile). A shared
        // picture is drawn from the renderer's buffer, CPU pixels are uploaded.
        {
            ScreenPicture top, bottom;
            {
                std::lock_guard lock(g_screens.mutex);
                if (g_screens.sequence != shown_sequence) {
                    shown_sequence = g_screens.sequence;
                    if (g_screens.game_frame != shown_game_frame) {
                        shown_game_frame = g_screens.game_frame;
                        g_present_count = g_present_count + 1;
                        static Uint64 last_frame_ns = 0;  // (the minute's frame intervals: diag.h, perf_hint.c's line)
                        const Uint64 frame_ns = SDL_GetTicksNS();
                        if (last_frame_ns) diag_frame_interval(frame_ns - last_frame_ns);
                        last_frame_ns = frame_ns;
                    }
                }
                top = g_screens.top;
                bottom = g_screens.bottom;
            }
            const auto take = [&](SharedScreenView& view, const ScreenPicture& p) {
                if (p.shared != nullptr) {
                    if (p.shared != view.picture && shared_screens_show(view, p.shared, p.region)) new_picture = true;
                } else if (p.pixels != nullptr && p.pixels != view.uploaded) {
                    shared_screens_show_pixels(view, p.pixels, static_cast<int>(p.w), static_cast<int>(p.h));
                    new_picture = true;
                }
            };
            {
                const void* before = top_view.picture.get();
                take(top_view, top);
                if (top_view.picture.get() != before) {
                    mh4n::pacing::Mark(mh4n::pacing::kAppPicture, shown_game_frame);
                    new_frame = true;
                }
            }
            // The touch screen's new picture waits for the top screen's of the same game frame when that one is still on
            // the GPU (it is smaller and comes first): one present a game frame instead of two. On a Mali-G52 at 3x, with
            // the touch screen shown, the window presented twice a game frame and its GPU work slowed the game's frames.
            if (bottom_shown || second_active || bottom_view.texture == nullptr || quick_items_needs_touch_screen()) {
                const bool before = new_picture;
                new_picture = false;
                take(bottom_view, bottom);
                bottom_dirty = bottom_dirty || new_picture;
                second_dirty = second_dirty || new_picture;
                new_picture = before;
            }
            // (MH4U_TEST_SECOND_SCREEN=1: the test card while the game gives no touch screen)
            if (second_test && second_test_new && bottom.shared == nullptr && bottom.pixels == nullptr) {
                shared_screens_show_pixels(bottom_view, second_screen_test_card(second_test_x, second_test_y), 320, 240);
                second_test_new = false;
                bottom_dirty = second_dirty = true;
            }
            if (bottom_dirty && (new_picture || top_view.pending_count == 0)) {
                new_picture = true;
                bottom_dirty = false;
            }
        }
        SDL_FRect town_rect{};
        float town_alpha = 1;
        const bool town_large = town_view(win_w, win_h, &town_rect, &town_alpha);  // (the town's action's screen: town.h)
        bottom_shown = ui_bottom_wanted() || town_large;
        if (settings_panel_closed_now()) {
            display = ReadDisplayOptions(app_settings_path());  // (the settings may have moved the touch screen)
            ColourAdjust colour;  // (and the colour: as saved, a change not saved goes with the menu)
            app_colour(&colour);
            shared_screens_set_colour(colour);
            shared_screens_set_ps1(app_setting_bool("Graphics", "Ps1Filter", false),  // (PS1 style's: the same)
                                   app_low_end_level(app_setting("Graphics", "LowEnd", "off")) == LOW_END_BRICK ||
                                       app_setting("Graphics", "Upscale", "smooth") == "sharp");  // (v11: Sharp pixels)
            ApplyFsr1();
            shared_screens_set_fast_top(app_setting_bool("Graphics", "FastTopScreen", false));
            vignette_set(app_setting_int("Colour", "Vignette", 0));  // (v11: off as it comes, vignette.h)
            perf_hint_set_heat_limit(app_heat_limit());  // (v11, 1.2: the Heat limit, normal as it comes)
        }
        {  // (the cutout's sides again now and then: the window's insets come after its first frames)
            static Uint64 cut_next = 0;
            if (SDL_GetTicks() >= cut_next) cut_next = SDL_GetTicks() + 2000, ReadCutoutSides(win_w);
        }
        // (1.0.2) Layout: On the second screen: the Java side opens its window on the second display while one is there;
        // the touch screen goes there once that window has a surface, and until then (and once it is gone) the window
        // shows it with the layout the player had before
        DisplayOptions shown_display = display;
        {
            const bool want = display.mode == DisplayOptions::Second && second_screen_display_present();
            if (want != second_asked) {
                second_asked = want;
                CallActivity("setSecondScreen", "(Z)V", static_cast<int>(want));  // (a boolean goes as an int)
            }
            const bool active = want && second_screen_ready();
            if (active != second_active) {
                static const char* const kNames[] = {"in a corner", "stacked", "side by side", "?"};
                const DisplayOptions::Mode back = display.mode == DisplayOptions::Second ? display.before : display.mode;
                if (active) std::fprintf(stderr, "[app] %s: the touch screen on the second display\n", diag_clock());
                else std::fprintf(stderr, "[app] %s: the touch screen back in the window (%s)\n", diag_clock(), kNames[back]);
                second_active = active;
                second_dirty = true;
                if (!active && touching_second) {  // (a finger on it when it went: let go)
                    touching = touching_second = false;
                    if (auto* rt = g_runtime.load())
                        if (auto live = mh4n::input_live::Find(*rt)) live->SetTouch(std::nullopt);
                }
            }
            if (display.mode == DisplayOptions::Second && !active) shown_display.mode = display.before;
        }
        layout = ComputeLayout(win_w, win_h, static_cast<u32>(top_view.width), static_cast<u32>(top_view.height),
                               static_cast<u32>(bottom_view.width), static_cast<u32>(bottom_view.height), bottom_shown,
                               shown_display);
        // (1.0.1.1) the quick items' piece: where it goes this frame; the renderer draws the touch screen for it too
        quick_items_update(win_w, win_h, bottom_shown && !second_active);
        {
            // ([Graphics] QuickItemsEveryFrame on: the touch screen drawn every frame for the piece, as in 1.0.1.1's first
            // build: a way back should a phone show the piece's picture wrong between its refreshes)
            static unsigned every_read = ~0u;
            static bool every_frame = false;
            if (every_read != app_settings_version())
                every_read = app_settings_version(), every_frame = app_setting_bool("Graphics", "QuickItemsEveryFrame", false);
            const int mode = bottom_shown || second_active ? 0 : quick_items_needs_touch_screen() ? (every_frame ? 0 : 2) : 1;
            if (mode == 2 && g_touch_mode.load(std::memory_order_relaxed) != 2) {  // (it shows: its picture at once,
                g_items_hot_until.store(SDL_GetTicks() + 600, std::memory_order_relaxed);  // and not an old one before)
                if (g_touch_mode.load(std::memory_order_relaxed) == 1) g_items_picture.store(false, std::memory_order_relaxed);
            }
            g_touch_mode.store(mode, std::memory_order_relaxed);
        }
        if (town_large) {
            layout.bottom = town_rect, layout.bottom_shown = true;
            layout.bottom_alpha = static_cast<u8>(std::clamp(town_alpha, 0.0f, 1.0f) * 255);
        }
        // the game's state for the touch controls (the menu or the hunt layout, no dash with the weapon out, a bow's or
        // a bowgun's layout, the item bar where it is drawn): the hooks work it out once a game frame
        {
            const Port::Hooks::GameState game = Port::Hooks::CurrentGameState();
            {  // (1.0.1, diag) [place]: where the game is, at each change, with the session's time: a crash, a black screen or
               // a slowdown is tied to the title, a town or a quest (and the weapon's class there) without asking
                // (a change is told once it has held a second: a frame's flicker during a load is not a place)
                static int last_place = -2, last_front = -2, last_weapon = -2;
                static Uint64 since_ns = 0, changed_ns = 0;
                const bool differs = game.place != last_place || game.front_end != last_front ||
                                     (game.place == Port::Hooks::GameState::PLACE_QUEST && game.weapon != last_weapon);
                static int pending_key = 0;
                const int key = (game.place + 2) * 1000 + (game.front_end + 2) * 100 + (game.weapon + 2);
                const Uint64 now_ns = SDL_GetTicksNS();
                if (!differs) changed_ns = 0;
                else if (changed_ns == 0 || key != pending_key) changed_ns = now_ns, pending_key = key;
                if (differs && now_ns - changed_ns >= 1000000000ull) {
                    changed_ns = 0;
                    const char* where = game.front_end == 1 ? "the title, a save's choice or the creation"
                                        : game.place == Port::Hooks::GameState::PLACE_TOWN ? "a town (a village or the Gathering Hall)"
                                        : game.place == Port::Hooks::GameState::PLACE_QUEST ? "a quest"
                                        : game.place == Port::Hooks::GameState::PLACE_OTHER ? "another place (a load, the Arena's gear...)"
                                                                                           : "not known (a place no rule covers)";
                    char weapon[32] = "";
                    if (game.place == Port::Hooks::GameState::PLACE_QUEST && game.weapon >= 0) std::snprintf(weapon, sizeof weapon, ", weapon class %d", game.weapon);
                    std::fprintf(stderr, "[place] %s: %s%s%s\n", diag_clock(), where, weapon,
                                 since_ns ? (", after " + std::to_string((now_ns - since_ns) / 1000000000ull) + " s").c_str() : "");
                    since_ns = now_ns;
                    last_place = game.place, last_front = game.front_end, last_weapon = game.weapon;
                }
            }
            UiGameState state;
            state.menu = game.menu;
            state.weapon_drawn = game.weapon_drawn;
            state.ranged = game.ranged;
            state.weapon = game.weapon;  // (fix1208: the slide from R, touch.cpp)
            state.bow_type = game.bow_type;
            state.item_bar_shown = game.item_bar_shown;
            state.top_width = game.top_width;
            state.place = game.place;
            state.front_end = game.front_end;
            state.action = game.action;
            const SDL_FRect& t = layout.top;  // (fractions of the top screen's picture, to the window's pixels)
            const auto to_window = [&t](const float* f) {
                return SDL_FRect{t.x + f[0] * t.w, t.y + f[1] * t.h, (f[2] - f[0]) * t.w, (f[3] - f[1]) * t.h};
            };
            if (game.item_bar_shown == 1) state.item_bar = to_window(game.item_bar);
            static_assert(UiGameState::HUD_PARTS == Port::Hooks::HUD_PART_COUNT, "the HUD's parts");
            for (int k = 0; k < UiGameState::HUD_PARTS; ++k) {
                state.hud[k].shown = game.hud[k].shown;
                state.hud[k].seen = game.hud[k].seen;
                state.hud[k].r = to_window(game.hud[k].rect);
                state.hud[k].dx = game.hud[k].offset[0], state.hud[k].dy = game.hud[k].offset[1];
                state.hud[k].scale = game.hud[k].scale, state.hud[k].hidden = game.hud[k].hidden;
                state.hud[k].anchor = SDL_FPoint{t.x + game.hud[k].anchor[0] * t.w, t.y + game.hud[k].anchor[1] * t.h};
            }
            ui_set_game_state(state);
            town_set_game(game.place, game.menu, game.frame, game.town_panel);
        }
        {
            const u64 now = SDL_GetTicks();
            const bool recent_input = now - last_input_ms < 400;
            const bool due = now - last_present_ms >= (recent_input ? 33u : 250u);
            // MH4U_DEBUG_NO_PRESENT=1 (a measurement aid): nothing is drawn or presented, the game runs alone
            static const bool no_present = [] {
                const char* v = std::getenv("MH4U_DEBUG_NO_PRESENT");
                return v != nullptr && *v == '1';
            }();
            // A present with nothing new from the game while its frames come (one presented in the last 40 ms, or one
            // waiting for its vsync with the FPS limit's pacing) only takes another of the window's buffers: the touch
            // controls' look goes with the next frame's present, within a frame, and their input is taken now
            // (ui_update). A window with all its buffers waiting made the present wait for one to come back, and the next
            // frame's present and the controls with it (a Moto g06 at 30 FPS: 28 ms, an Anbernic GPU-bound at 52: 16 ms).
            const bool nothing_new = !new_picture && !ui_settings_open() && problem.empty() &&
                                     !(second_active && second_screen_needs_draw());
            const bool frames_come = now - last_frame_present_ms < 40 || present_pacing_frame_pending();
            if (no_present || (nothing_new && ((!had_events && !due) || frames_come))) {
                if (had_events && !no_present) {
                    ui_update(win_w, win_h, UiScreens{layout.top, layout.bottom, layout.bottom_shown}, controls_real_pad());
                }
                send_input();
                // (a sleep, not SDL_WaitEventTimeout: on Android that polls the controllers and the clock in a loop and
                // kept a core busy). It ends at once when a picture is published, when the renderer's GPU finishes the
                // picture a frame of the window waits for, and when an event comes (WakeMainLoop); otherwise after 4 ms
                // for a moment after an input (the touch controls' timed presses end on time) and 16 ms else (it was 3
                // ms always: some 300 wakeups a second for nothing, a core kept out of its idle state; MH4U_LOOP_WAIT=ms)
                if (no_present || g_publish_event < 0) {
                    SDL_Delay(3);
                } else {
                    int waits[3];
                    const int n = shared_screens_wait_fds(views, 2, waits, 3);
                    pollfd fds[4] = {{g_publish_event, POLLIN, 0}};
                    for (int i = 0; i < n; ++i) fds[1 + i] = pollfd{waits[i], POLLIN, 0};
                    static const int wait_ms = [] {
                        const char* v = std::getenv("MH4U_LOOP_WAIT");
                        return v != nullptr ? std::clamp(std::atoi(v), 1, 50) : 0;
                    }();
                    const int ms = wait_ms > 0 ? wait_ms : now - last_input_ms < 400 ? 4 : 16;
                    if (poll(fds, static_cast<nfds_t>(1 + n), ms) > 0 && (fds[0].revents & POLLIN) != 0) {
                        uint64_t count = 0;
                        (void)!read(g_publish_event, &count, sizeof(count));
                    }
                }
                continue;
            }
            last_present_ms = now;
            new_picture = false;
        }
        // FRAMEGEN: ([Graphics] FrameGen, frame_gen.h) a new top picture at half the display's rate or less: the picture
        // made between the last one and it is presented first, with the touch screen, the controls and the menus over it
        // as over the game's own; the game's follows the vsyncs frame_gen says. With the setting off nothing here runs.
        bool made_shown = false;
        if (new_frame && frame_gen_enabled()) {
            const Port::Hooks::GameState game = Port::Hooks::CurrentGameState();
            const char* skip = ui_settings_open() || touch_editor_holds() ? "the settings or the layout editor are open"
                               : game.front_end == 1                       ? "the title or a save's choice"
                               : game.menu == 1                            ? "a menu or a window of the game's"
                               : !problem.empty()                          ? "a message on the screen"
                                                                           : nullptr;
            FrameGenBox boxes[Port::Hooks::HUD_PART_COUNT];
            int nb = 0;
            for (int k = 0; k < Port::Hooks::HUD_PART_COUNT; ++k)
                if (game.hud[k].shown == 1) std::memcpy(boxes[nb++].r, game.hud[k].rect, sizeof boxes[0].r);
            int follow = 0;
            SDL_Texture* made = frame_gen_make(renderer, top_view, present_pacing_cadence(), boxes, nb, skip, &follow);
            if (made != nullptr) {
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderClear(renderer);
                SDL_FRect top = layout.top;
                if (top.y < 0.5f) {  // (as the game's picture below: one 3DS row taller, that row above the window)
                    const float row = top.h / 240.0f * 2;
                    top.y -= row;
                    top.h += row;
                }
                {  // (drawn as a screen SDL would draw: whatever shared_screens puts on the game's screens goes on it too)
                    SharedScreenView made_view;
                    float fw = 0, fh = 0;
                    SDL_GetTextureSize(made, &fw, &fh);
                    made_view.texture = made;
                    made_view.top = true;
                    made_view.source = SDL_FRect{0, 0, fw, fh};
                    made_view.width = static_cast<int>(fw), made_view.height = static_cast<int>(fh);
                    if (!fsr1_draw(renderer, made_view, top, win_w, win_h)) shared_screens_draw(made_view, top, win_w, win_h);
                }
                vignette_draw(renderer, layout.top);  // (v11: [Colour] Vignette, vignette.h)
                if (layout.bottom_shown) {
                    if (town_large) {
                        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                        SDL_SetRenderDrawColor(renderer, 0, 0, 0, static_cast<u8>(160 * std::clamp(town_alpha, 0.0f, 1.0f)));
                        SDL_RenderFillRect(renderer, nullptr);
                    }
                    shared_screens_draw(bottom_view, layout.bottom, win_w, win_h, layout.bottom_alpha);
                }
                if (g_items_picture.load(std::memory_order_relaxed))  // (1.0.1.1: the quick items' piece)
                    quick_items_draw(bottom_view, win_w, win_h, display.opacity);
                static const bool no_ui_made = [] { const char* v = std::getenv("MH4U_DEBUG_NO_UI"); return v != nullptr && *v == '1'; }();
                if (!no_ui_made) ui_frame(win_w, win_h, UiScreens{layout.top, layout.bottom, layout.bottom_shown}, controls_real_pad());
                send_input();
                present_pacing_before_present(true, perfstats_fps_cap());
                SDL_RenderPresent(renderer);
                frame_gen_presented();
                present_pacing_follow(follow);
                made_shown = true;
            }
        }
        shared_screens_frame_begin();
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        // (a render target's picture is turned upright as it is drawn: shared_screens.h)
        {  // (the top screen's first row is an edge the game never draws: a strip of stale colours, a whole row at 1x
           // (4u-native #9; a third of one at 3x); drawn one 3DS row taller and that row above the window, when it is at its top)
            SDL_FRect top = layout.top;
            if (top.y < 0.5f) {
                const float row = top.h / 240.0f * 2;  // (two: the filtering blends the undrawn row into the next)
                top.y -= row;
                top.h += row;
            }
            if (!fsr1_draw(renderer, top_view, top, win_w, win_h)) shared_screens_draw(top_view, top, win_w, win_h);  // (FSR 1: fsr1.h)
        }
        vignette_draw(renderer, layout.top);  // (v11: [Colour] Vignette, vignette.h)
        shared_screens_check(top_view, layout.top, win_w, win_h, ext.c_str());
        if (layout.bottom_shown) {
            if (town_large) {  // (the top screen dimmed under the town's large touch screen)
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, static_cast<u8>(160 * std::clamp(town_alpha, 0.0f, 1.0f)));
                SDL_RenderFillRect(renderer, nullptr);
            }
            shared_screens_draw(bottom_view, layout.bottom, win_w, win_h, layout.bottom_alpha);
        }
        if (g_items_picture.load(std::memory_order_relaxed))  // (1.0.1.1: the quick items' piece, under the UI)
            quick_items_draw(bottom_view, win_w, win_h, display.opacity);
        if (!problem.empty()) {
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_SetRenderScale(renderer, 3, 3);
            SDL_RenderDebugText(renderer, 10, 10, problem.c_str());
            SDL_SetRenderScale(renderer, 1, 1);
        }
        // MH4U_DEBUG_NO_UI=1 (a measurement aid): the screens alone, without the touch controls and the menus
        static const bool no_ui = [] { const char* v = std::getenv("MH4U_DEBUG_NO_UI"); return v != nullptr && *v == '1'; }();
        if (!no_ui && made_shown) ui_redraw();  // (FRAMEGEN: the same controls as over the made picture just presented)
        else if (!no_ui) ui_frame(win_w, win_h, UiScreens{layout.top, layout.bottom, layout.bottom_shown}, controls_real_pad());
        send_input();  // (the touch controls' input of this frame now: the present may wait for a buffer)
        // A test run (launch.txt's args with a scripted input) ignores the controls: say so on the screen, or a player who
        // picks the phone up thinks the game is broken
        // (a mixed one, a script and the controls together, a short band: the controls are tested then)
        static const bool script_run = launch.count("args") && launch["args"].find("--input-source script") != std::string::npos;
        static const bool mixed_run = launch.count("args") && launch["args"].find("--input-source mixed") != std::string::npos;
        if (script_run || mixed_run) {
            const char* text = mixed_run ? (settings_spanish() ? "PRUEBA AUTOMATICA" : "AUTOMATED TEST")
                               : settings_spanish() ? "PRUEBA AUTOMATICA: los controles no responden"
                                                    : "AUTOMATED TEST: the controls are ignored";
            const float s = 2.0f, w = static_cast<float>(std::strlen(text)) * 8 * s + 24, h = 8 * s + 16;
            const SDL_FRect band{(win_w - w) / 2, win_h - h - 12.0f, w, h};
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, pal::red(pal::PANEL), pal::green(pal::PANEL), pal::blue(pal::PANEL), 220);
            SDL_RenderFillRect(renderer, &band);
            SDL_SetRenderDrawColor(renderer, pal::red(pal::GOLD), pal::green(pal::GOLD), pal::blue(pal::GOLD), 255);
            SDL_RenderRect(renderer, &band);
            SDL_SetRenderScale(renderer, s, s);
            SDL_RenderDebugText(renderer, (band.x + 12) / s, (band.y + 8) / s, text);
            SDL_SetRenderScale(renderer, 1, 1);
        }
        {
            const u64 start = SDL_GetTicksNS();
            shared_screens_frame_end();
            present_pacing_before_present(new_frame, perfstats_fps_cap());
            if (new_frame) last_frame_present_ms = SDL_GetTicks(), thread_place_shown(), g_pictures_presented.fetch_add(1, std::memory_order_relaxed);
            new_frame = false;
            mh4n::pacing::Mark(mh4n::pacing::kAppPresentIn);
            SDL_RenderPresent(renderer);
            mh4n::pacing::Mark(mh4n::pacing::kAppPresentOut);
            shared_screens_note_present((SDL_GetTicksNS() - start) / 1000);
        }
        // (1.0.2) the touch screen on the second display, after the window's present (the window's frame waits for
        // nothing of it), when its picture changed or its surface is new
        if (second_active && (second_dirty || second_screen_needs_draw())) {
            if (second_screen_draw(bottom_view)) second_dirty = false;
        }
        shared_screens_frame_done();
        perf_hint_frame();
        perfstats_poll();

        send_input();
    }

    if (auto* rt = g_runtime.load()) {
        rt->RequestExit(0, "the app is closing");
    }
    // the screens' pictures go before the game does (the renderer's buffers are its own)
    second_screen_shutdown();
    shared_screens_shutdown(views, 2);
    {
        std::lock_guard lock(g_screens.mutex);
        g_screens.top = ScreenPicture{};
        g_screens.bottom = ScreenPicture{};
    }
    if (game_thread.joinable()) game_thread.join();
    mark.Remove();
    // the game stopped by itself with an error: the screen that shares the log, in its own process
    if (!quitting && (g_game_status.load() != 0 || !problem.empty())) {
        std::fflush(stderr);
        CallActivity("crashReport", "()V");
    }
    ui_shutdown();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return g_game_status.load();
}
