// The hooks' platform on the native runtime (N1-20). See the header next to this file.
//
// The Azahar build's platform (platform_azahar.cpp of the port) is the model for what each method
// answers; the pinned Azahar sources were read for the two things it takes from the emulator:
// GameSeconds is Timing::GetGlobalTicks() over BASE_CLOCK_RATE_ARM11 (core_timing.cpp: the ticks the
// emulated CPU has run, so it stops with the emulation), which here is the game clock's reading over
// the same rate; IsRunning is System::IsPoweredOn().
#include "platform/platform_native.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>
#include <utility>

#include "../common/utf8.h"
#include "game_addr.h"
#include "hooks.h"
#include "mh4n/clock.h"
#include "mh4n/cpu.h"
#include "mh4n/kernel.h"
#include "mh4n/local_wireless.h"
#include "mh4n/log.h"
#include "mh4n/options.h"
#include "mh4n/registry.h"
#include "mh4n/service.h"
#include "services/fs/fs_state.h"

extern "C" {
#include "recomp.h"
}

// Last, so that the names windows.h defines as macros reach none of the headers above.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace mh4n::platform {

namespace {

constexpr const char* kLog = "Platform";

// The host's monotonic seconds (the net sync's timing: host time, not the game's)
double HostSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

MH4N_OPTION("runner", "--set", "MS|fN:KEY=VALUE",
            "at that game time (ms) or game frame (fN), change one of the hooks' options that can change "
            "while the game runs, e.g. 0:fps=120 or f600:fps=60 (repeatable)");
MH4N_OPTION("runner", "--options", "FILE",
            "the host's own settings in the layout of mh4u-app.ini ([Section] lines, key = value lines); "
            "aspect_ratio is the one the hooks read and set");

// Names of the aspect ratios the hooks may set (the port's Settings::AspectRatio names, as
// platform_azahar.cpp lists them).
constexpr const char* kAspectRatios[] = {"default", "16:9", "4:3", "21:9", "16:10", "stretch"};

bool KnownAspectRatio(const std::string& value) {
    return std::find(std::begin(kAspectRatios), std::end(kAspectRatios), value) != std::end(kAspectRatios);
}

std::string Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

bool IsAscii(const std::string& text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

#if defined(_WIN32)
// GetShortPathNameW for a UTF-8 folder; nothing when Windows has no short name for it (8.3 names can be
// turned off for a volume, and the folder must exist).
std::optional<std::string> WindowsShortPath(const std::string& folder) {
    std::wstring wide = utf8::ToWide(folder);
    for (wchar_t& c : wide) {
        if (c == L'/') {
            c = L'\\';
        }
    }
    const DWORD needed = GetShortPathNameW(wide.c_str(), nullptr, 0);  // with the terminating null
    if (needed == 0) {
        return std::nullopt;
    }
    std::wstring buffer(needed, L'\0');
    const DWORD written = GetShortPathNameW(wide.c_str(), buffer.data(), needed);
    if (written == 0 || written >= needed) {
        return std::nullopt;  // failed, or the name grew between the two calls
    }
    buffer.resize(written);
    return utf8::FromWide(buffer);
}
#endif

// Platforms by runtime, for NativePlatform::Find.
std::mutex g_registry_mutex;
std::map<Runtime*, NativePlatform*>& Registry() {
    static std::map<Runtime*, NativePlatform*> registry;
    return registry;
}

}  // namespace

ShortPathFunction ShortPathFunctionFor(unsigned ansi_code_page) {
#if defined(_WIN32)
    // A program whose manifest makes UTF-8 its ANSI code page (MH4U.exe's activeCodePage) opens a UTF-8
    // std::string path as it is: nothing to shorten, and a volume without 8.3 names keeps its mh4u.ini.
    if (ansi_code_page == CP_UTF8) {
        return {};
    }
    return WindowsShortPath;
#else
    (void)ansi_code_page;
    return {};
#endif
}

ShortPathFunction HostShortPathFunction() {
#if defined(_WIN32)
    return ShortPathFunctionFor(GetACP());
#else
    return {};
#endif
}

std::string ResolveUserDir(const std::string& user_dir, const ShortPathFunction& short_path,
                           std::string* warning) {
    if (user_dir.empty() || IsAscii(user_dir) || !short_path) {
        return user_dir;
    }
    // The call takes the folder without its trailing separator (as a name, not as a directory entry).
    std::string folder = user_dir;
    std::string separator;
    while (folder.size() > 1 && (folder.back() == '/' || folder.back() == '\\')) {
        separator = std::string(1, folder.back());
        folder.pop_back();
    }
    if (separator.empty()) {
        separator = "/";
    }
    const std::optional<std::string> short_name = short_path(folder);
    if (short_name && !short_name->empty() && IsAscii(*short_name)) {
        std::string result = *short_name;
        while (result.size() > 1 && (result.back() == '/' || result.back() == '\\')) {
            result.pop_back();
        }
        return result + separator;
    }
    if (warning != nullptr) {
        *warning = "the --user folder " + folder +
                   " has a character outside ASCII in its name and Windows has no short (8.3) name for it "
                   "(short names can be turned off for a volume, and the folder must exist): the hooks open "
                   "mh4u.ini through an ANSI path and cannot read it from there, so they run on their "
                   "defaults; use a --user folder whose path is ASCII, or turn on short names for the "
                   "volume (fsutil 8dot3name)";
    }
    return kNoUserDir;
}

bool ParseAppOptions(std::string_view text, std::map<std::string, std::string>* options,
                     std::string* error) {
    std::map<std::string, std::string> parsed;
    std::size_t line_number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++line_number;
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            continue;  // a section header: the keys are looked up without it
        }
        const auto eq = line.find('=');
        const std::string key = eq == std::string::npos ? std::string() : Trim(line.substr(0, eq));
        if (key.empty()) {
            *error = "line " + std::to_string(line_number) + ": expected key = value";
            return false;
        }
        parsed[key] = Trim(line.substr(eq + 1));
    }
    *options = std::move(parsed);
    return true;
}

// ---- NativePlatform ----------------------------------------------------------------------------------

NativePlatform::NativePlatform(Runtime& runtime, std::string user_dir,
                               std::map<std::string, std::string> app_options, ShortPathFunction short_path)
    : runtime_(runtime), user_dir_(std::move(user_dir)), app_options_(std::move(app_options)) {
    const auto it = app_options_.find("aspect_ratio");
    if (it != app_options_.end() && KnownAspectRatio(it->second)) {
        aspect_ratio_ = it->second;
    }
    if (user_dir_.empty()) {
        // The hooks would open ./mh4u.ini: a stray file in the current directory would silently change
        // fps and widescreen. Hand them a folder that holds nothing (D44).
        user_dir_ = kNoUserDir;
        MH4N_LOG(Info, kLog, "no --user folder: the hooks use their defaults and read no mh4u.ini");
    } else {
        std::string warning;
        user_dir_ = ResolveUserDir(user_dir_, short_path, &warning);
        if (!warning.empty()) {
            MH4N_LOG(Warning, kLog, "{}", warning);
        }
    }
    std::lock_guard lock(g_registry_mutex);
    Registry()[&runtime_] = this;
}

NativePlatform::~NativePlatform() {
    {
        std::lock_guard lock(g_registry_mutex);
        auto& registry = Registry();
        const auto it = registry.find(&runtime_);
        if (it != registry.end() && it->second == this) {
            registry.erase(it);
        }
    }
    // The hooks keep the pointer they were given: back to their null platform.
    Port::Hooks::SetPlatform(nullptr);
    if (netsync_listener_ != 0) rooms::Default().RemoveWifiListener(netsync_listener_);  // (it calls into this object)
    if (host_message_listener_ != 0) rooms::Default().RemoveWifiListener(host_message_listener_);
}

void NativePlatform::Log(Port::LogLevel level, const std::string& message) {
    // The category is the Azahar build's (LOG_*(Frontend, ...)).
    switch (level) {
    case Port::LogLevel::Debug:
        MH4N_LOG(Debug, "Frontend", "{}", message);
        break;
    case Port::LogLevel::Info:
        MH4N_LOG(Info, "Frontend", "{}", message);
        break;
    case Port::LogLevel::Warning:
        MH4N_LOG(Warning, "Frontend", "{}", message);
        break;
    case Port::LogLevel::Error:
        MH4N_LOG(Error, "Frontend", "{}", message);
        break;
    }
}

void NativePlatform::SetRefreshRate(double hz) {
    {
        std::lock_guard lock(mutex_);
        refresh_hz_ = hz;
    }
    // 0 is the default (59.83 Hz); the GSP's sink turns the rate into the VBlank period.
    runtime_.SetRefreshRate(hz);
}

void NativePlatform::SetTopScreenRows(std::uint32_t rows) {
    std::lock_guard lock(mutex_);
    top_rows_ = rows;
}

double NativePlatform::GameSeconds() {
    // The game clock, not the host's: it stands still while the clock is paused and counts the
    // game's ticks whatever the host's speed.
    return static_cast<double>(runtime_.Clock().Now()) / static_cast<double>(kTicksPerSecond);
}

bool NativePlatform::IsRunning() {
    return runtime_.MainThread() != nullptr && !runtime_.ExitStatus().has_value();
}

void NativePlatform::RefreshScreenLayout() {
    // Nothing to redo until the renderer (N2b) has a layout; the count is for it and the tests.
    std::lock_guard lock(mutex_);
    ++layout_refreshes_;
}

void NativePlatform::SetScreenOverlay(const Port::ScreenOverlay& overlay) {
    std::lock_guard lock(mutex_);
    overlay_ = overlay;
}

void NativePlatform::SetTopScreenWidth(std::uint32_t width) {
    std::lock_guard lock(mutex_);
    top_width_ = width;
}

bool NativePlatform::SetOption(const std::string& key, const std::string& value) {
    if (key != "aspect_ratio" || !KnownAspectRatio(value)) {
        return false;
    }
    std::lock_guard lock(mutex_);
    aspect_ratio_ = value;
    return true;
}

std::string NativePlatform::GetOption(const std::string& key) {
    if (key != "aspect_ratio") {
        return {};
    }
    std::lock_guard lock(mutex_);
    return aspect_ratio_;
}

// The net sync (1.0.2, netsync_native.h): the room's listener takes the peers' reports and counts the game data addressed
// to this console; NetSyncFrame, on the guest's thread, reports and waits. The log's lines are those the Azahar build's
// Install writes for the same options (the port's netsync.cpp), and one more when it is on.
void NativePlatform::InstallNetSync(Port::NetSyncMode mode, double slack_ms, std::vector<std::string>& log) {
    netsync_.Configure(mode, slack_ms);
    // (off too: the reports carry the end of the wait's votes, and the peers who have not voted are waited for there;
    // off only means this console waits for no console that stalls)
    if (netsync_listener_ == 0) {
        netsync_listener_ = rooms::Default().AddWifiListener([this](const rooms::WifiPacket& packet) {
            if (static_cast<std::uint8_t>(packet.type) == netsync::kPacketType) {
                if (const std::optional<netsync::Report> report = netsync::Decode(packet.data)) {
                    netsync_.OnReport(packet.transmitter, *report, HostSeconds());
                }
            } else if (packet.type == rooms::WifiPacket::Type::Data) {
                netsync_.OnData(packet.transmitter, packet.destination);
            }
        });
    }
    if (mode == Port::NetSyncMode::Off) {
        log.push_back("net sync off");
        return;
    }
    log.push_back(mode == Port::NetSyncMode::All ? "net sync with every port console in the room"
                                                 : "net sync on: a port console that stalls is waited for");
    if (slack_ms > 0.0 && slack_ms != netsync::kDefaultSlackMs) {
        log.push_back("net sync slack " + [&] {
            char buffer[32];
            std::snprintf(buffer, sizeof buffer, "%.0f", slack_ms);
            return std::string(buffer);
        }() + " ms");
    }
}

void NativePlatform::NetSyncSend(double now_s, const netsync::MacAddress& waiting_for) {
    if (now_s - netsync_last_send_s_ < netsync::kSendEveryS) return;
    netsync_last_send_s_ = now_s;
    rooms::WifiPacket packet;
    packet.type = static_cast<rooms::WifiPacket::Type>(netsync::kPacketType);
    packet.destination = rooms::kBroadcastMac;
    packet.channel = 0;
    bool vote = false;
    {
        std::lock_guard lock(mutex_);
        vote = end_skip_vote_ || now_s < end_skip_until_s_;  // (a vote withdrawn is still told kVoteLingerS)
    }
    packet.data = netsync::Encode(netsync_run_ms_, waiting_for, vote ? netsync::kFlagEndSkip : 0);
    rooms::Default().SendWifi(std::move(packet));
}

void NativePlatform::NetSyncFrame() {
    double now_s = HostSeconds();
    const double step_ms = netsync_last_frame_s_ < 0.0 ? 0.0 : (now_s - netsync_last_frame_s_) * 1000.0;
    netsync_last_frame_s_ = now_s;
    netsync_run_ms_ += std::clamp(step_ms, 0.0, netsync::kStepCapMs);
    // (off: the reports and the peers still, for the end of the wait's votes; Compute never asks to wait then)
    const std::optional<rooms::MacAddress> self = rooms::Default().RoomMac();
    if (!self) {
        netsync_.Clear();
        return;
    }
    netsync_.SetSelf(*self);
    NetSyncSend(now_s, {});
    std::vector<std::string> log;
    netsync::Peers::Ahead ahead = netsync_.Compute(netsync_run_ms_, now_s, false, &log);
    const double slack = netsync_.Slack();
    if (ahead.lead > slack) {
        // wait, the game clock held so that the game doesn't see the time jump when it goes on
        GameClock& clock = runtime_.Clock();
        clock.Hold(clock.Now());
        const double from_s = now_s;
        const netsync::MacAddress first = ahead.mac;
        while (ahead.lead > slack && netsync_.Mode() != Port::NetSyncMode::Off && rooms::Default().RoomMac()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            now_s = HostSeconds();
            NetSyncSend(now_s, ahead.mac);
            ahead = netsync_.Compute(netsync_run_ms_, now_s, now_s - from_s > netsync::kMaxWaitS, &log);
        }
        clock.ReleaseHold();
        now_s = HostSeconds();
        if (now_s - from_s >= 0.1) {
            char line[160];
            std::snprintf(line, sizeof line, "net sync: waited %.0f ms at %.0f ms for %s", (now_s - from_s) * 1000.0,
                          netsync_run_ms_, netsync::MacText(first).c_str());
            log.push_back(line);
        }
        netsync_last_frame_s_ = now_s;  // (the wait is not the game's run)
    }
    for (const std::string& line : log) MH4N_LOG(Info, kLog, "{}", line);
}

void NativePlatform::VoteEndSkip(bool vote) {
    std::lock_guard lock(mutex_);
    if (end_skip_vote_ != vote) {
        MH4N_LOG(Info, kLog, "net sync: {} to end the wait after the quest", vote ? "asking" : "no longer asking");
        if (!vote) end_skip_until_s_ = HostSeconds() + netsync::kVoteLingerS;
    }
    end_skip_vote_ = vote;
}

bool NativePlatform::EndSkipAgreed() {
    // No room: this console's say-so is everyone's (the hooks ask only after their own vote). In a room: once every port
    // console this one plays with has asked too (their reports' flags; NetSyncFrame keeps the peers in every mode), as
    // the Azahar build's EndSkipAgreed. A console that has not voted is named in the log, once each time the list changes.
    if (!rooms::Default().RoomMac()) return true;
    const std::vector<netsync::MacAddress> pending = netsync_.PendingEndSkip();
    std::string names;
    for (const netsync::MacAddress& mac : pending) names += (names.empty() ? "" : ", ") + netsync::MacText(mac);
    bool vote = false;
    {
        std::lock_guard lock(mutex_);
        vote = end_skip_vote_;
        if (vote && names != end_skip_pending_logged_) {
            end_skip_pending_logged_ = names;
            if (!names.empty()) {
                MH4N_LOG(Info, kLog, "net sync: the end of the wait waits for {} console(s) to ask too: {}", pending.size(),
                         names);
            } else {
                MH4N_LOG(Info, kLog, "net sync: every console in the session asks to end the wait");
            }
        }
        if (!vote) end_skip_pending_logged_ = "-";
    }
    return vote && pending.empty();
}

// The host's port messages (port/src/online.cpp: the hall's host tells its guests the monster health to use). A room
// passes Wi-Fi packets on without looking at them, and nwm::UDS (and Azahar's local wireless) leaves this type alone, as
// it does the net sync's 0x4d.
namespace {
constexpr auto kHostMessageType = static_cast<rooms::WifiPacket::Type>(0x4e);
constexpr std::size_t kHostMessageMax = 1024;
}  // namespace

int NativePlatform::LocalWirelessRole() {
    switch (local_wireless::Current().role) {
    case local_wireless::Role::Host:
        return 1;
    case local_wireless::Role::Client:
        return 2;
    default:
        return 0;
    }
}

void NativePlatform::SendHostMessage(const std::vector<std::uint8_t>& data) {
    if (data.empty() || data.size() > kHostMessageMax || !rooms::Default().RoomMac()) return;
    rooms::WifiPacket packet;
    packet.type = kHostMessageType;
    packet.channel = 0;
    packet.destination = rooms::kBroadcastMac;
    packet.data = data;
    rooms::Default().SendWifi(std::move(packet));
}

void NativePlatform::ListenForPortMessages() {
    // (the listener from the first call on: the guest's thread is the only caller, and the room calls it on its own)
    if (host_message_listener_ != 0) return;
    host_message_listener_ = rooms::Default().AddWifiListener([this](const rooms::WifiPacket& packet) {
        if (packet.type != kHostMessageType || packet.data.size() < 4 || packet.data.size() > kHostMessageMax) return;
        std::uint32_t magic = 0;
        std::memcpy(&magic, packet.data.data(), 4);
        std::lock_guard lock(host_message_mutex_);
        const auto key = std::make_pair(packet.transmitter, magic);
        if (host_messages_.size() > 64 && !host_messages_.count(key)) host_messages_.clear();
        host_messages_[key] = {packet.data, false};
        if (port_messages_.size() >= 256) port_messages_.pop_front();
        port_messages_.emplace_back(packet.transmitter, packet.data);
    });
}

bool NativePlatform::TakeHostMessage(std::vector<std::uint8_t>* data, std::uint32_t magic) {
    ListenForPortMessages();
    const local_wireless::Snapshot lw = local_wireless::Current();
    if (lw.role != local_wireless::Role::Client) return false;
    std::lock_guard lock(host_message_mutex_);
    const auto it = host_messages_.find(std::make_pair(lw.host_mac, magic));
    if (it == host_messages_.end() || it->second.taken) return false;
    it->second.taken = true;
    if (data != nullptr) *data = it->second.data;
    return true;
}

void NativePlatform::TakePortMessages(
    std::vector<std::pair<std::array<std::uint8_t, 6>, std::vector<std::uint8_t>>>* out) {
    ListenForPortMessages();
    out->clear();
    std::lock_guard lock(host_message_mutex_);
    out->assign(port_messages_.begin(), port_messages_.end());
    port_messages_.clear();
}

std::array<std::uint8_t, 6> NativePlatform::LocalWirelessHost() {
    const local_wireless::Snapshot lw = local_wireless::Current();
    return lw.role == local_wireless::Role::None ? std::array<std::uint8_t, 6>{} : lw.host_mac;
}

bool NativePlatform::DlcInstalled() {
    ServiceManager* manager = FindServiceManager(runtime_);
    return manager != nullptr && fs::HasReadableGameDlc(*fs::GetFsState(manager->Context()));
}

std::string NativePlatform::BackUpSave(const std::string& what, std::string* error) {
    ServiceManager* manager = FindServiceManager(runtime_);
    if (manager == nullptr) {
        if (error != nullptr) *error = "the runtime has no file system";
        return {};
    }
    return fs::BackUpGameSave(*fs::GetFsState(manager->Context()), what, error);
}

bool NativePlatform::Deterministic() {
    return runtime_.GetOptions().Has("--deterministic");
}

bool NativePlatform::GuestThreadId(std::uint32_t handle, std::uint32_t* id) {
    // as kernel/svc.cpp's GetThreadId: the calling thread for the current-thread handle, else the process's table
    Kernel& kernel = runtime_.GetKernel();
    const Object* object = handle == kHandleCurrentThread
                               ? static_cast<const Object*>(kernel.CurrentThread())
                               : kernel.CurrentProcess()->handle_table.PeekGeneric(handle);
    if (object == nullptr || object->GetHandleType() != Thread::kHandleType) return false;
    *id = static_cast<const Thread*>(object)->thread_id;
    return true;
}

std::uint32_t NativePlatform::TopScreenRows() const {
    std::lock_guard lock(mutex_);
    return top_rows_;
}

std::uint32_t NativePlatform::TopScreenWidth() const {
    std::lock_guard lock(mutex_);
    return top_width_;
}

Port::ScreenOverlay NativePlatform::Overlay() const {
    std::lock_guard lock(mutex_);
    return overlay_;
}

std::uint64_t NativePlatform::LayoutRefreshes() const {
    std::lock_guard lock(mutex_);
    return layout_refreshes_;
}

double NativePlatform::RequestedRefreshRate() const {
    std::lock_guard lock(mutex_);
    return refresh_hz_;
}

bool NativePlatform::EndSkipVote() const {
    std::lock_guard lock(mutex_);
    return end_skip_vote_;
}

std::map<std::string, std::string> NativePlatform::AppOptions() const {
    std::lock_guard lock(mutex_);
    return app_options_;
}

std::shared_ptr<NativePlatform> NativePlatform::Find(Runtime& runtime) {
    // The runtime owns the platform (Own); the registry only points at it.
    std::lock_guard lock(g_registry_mutex);
    const auto it = Registry().find(&runtime);
    if (it == Registry().end()) {
        return nullptr;
    }
    return it->second->weak_from_this().lock();
}

// ---- --set ---------------------------------------------------------------------------------------------

#if MH4N_HAVE_SCHEDULE

namespace {

struct PendingChange {
    Schedule::OptionChange change;
    bool done = false;
};

struct ChangeSet {
    Runtime* runtime = nullptr;
    u64 start_tick = 0;
    ApplyOption apply;
    std::vector<PendingChange> changes;

    void Run(PendingChange& pending) {
        if (pending.done) {
            return;
        }
        pending.done = true;
        const double ms = static_cast<double>(runtime->Clock().Now() - start_tick) /
                          (static_cast<double>(kTicksPerSecond) / 1000.0);
        if (!apply(pending.change.key, pending.change.value)) {
            const std::string message = "--set: " + pending.change.key +
                                        " is not an option that can change while the game runs";
            MH4N_LOG(Error, kLog, "{}", message);
            runtime->RequestExit(2, message);
            return;
        }
        MH4N_LOG(Info, kLog, "set {} = {} at {:.0f} ms", pending.change.key, pending.change.value, ms);
    }
};

}  // namespace

void ScheduleOptionChanges(Runtime& runtime, const std::vector<Schedule::OptionChange>& changes,
                           ApplyOption apply) {
    auto set = std::make_shared<ChangeSet>();
    set->runtime = &runtime;
    set->start_tick = runtime.Clock().Now();
    set->apply = std::move(apply);
    for (const Schedule::OptionChange& change : changes) {
        set->changes.push_back({change, false});
    }
    runtime.Own(set);

    bool any_frame = false;
    for (PendingChange& pending : set->changes) {
        if (pending.change.when.by_frame) {
            any_frame = true;
            continue;
        }
        // Due when the game time in ms has reached the change's: the first tick at or after it.
        const double ticks = std::ceil(pending.change.when.ms * (static_cast<double>(kTicksPerSecond) / 1000.0));
        if (!(ticks > 0.0)) {
            continue;  // 0 ms: applied below, before the program runs
        }
        const u64 due = ticks >= 1.0e18 ? u64{1000000000000000000} : static_cast<u64>(ticks);
        runtime.Scheduler().ScheduleAt(set->start_tick + due, [set, &pending] { set->Run(pending); });
    }
    if (any_frame) {
        runtime.OnFrame([set](u32 frame, u64) {
            for (PendingChange& pending : set->changes) {
                if (!pending.done && pending.change.when.by_frame && frame >= pending.change.when.frame) {
                    set->Run(pending);
                }
            }
        });
    }
    // The changes for time 0, in the order given, before anything runs.
    for (PendingChange& pending : set->changes) {
        if (!pending.change.when.by_frame && !(std::ceil(pending.change.when.ms) > 0.0)) {
            set->Run(pending);
        }
    }
}

#endif  // MH4N_HAVE_SCHEDULE

// ---- the started step ----------------------------------------------------------------------------------

std::shared_ptr<NativePlatform> InstallPlatform(Runtime& runtime) {
    const Options& options = runtime.GetOptions();

    std::map<std::string, std::string> app_options;
    if (const auto path = options.Get("--options")) {
        // The file of the player's command line (UTF-8 text, D45): opened through the wide-character path.
        std::ifstream file(utf8::PathFromUtf8(*path), std::ios::binary);
        std::string error;
        std::ostringstream text;
        if (!file) {
            error = "--options: cannot read " + *path;
        } else {
            text << file.rdbuf();
            if (!ParseAppOptions(text.str(), &app_options, &error)) {
                error = "--options " + *path + ": " + error;
            } else if (const auto it = app_options.find("aspect_ratio");
                       it != app_options.end() && !KnownAspectRatio(it->second)) {
                error = "--options " + *path + ": aspect_ratio " + it->second + " is not one of default, 16:9, 4:3, 21:9, 16:10, stretch";
            }
        }
        if (!error.empty()) {
            MH4N_LOG(Error, kLog, "{}", error);
            runtime.RequestExit(2, error);
            return nullptr;
        }
    }

    // The hooks open <UserDir()>mh4u.ini: the separator is part of what they get, as from Azahar.
    // Without --user it is empty, and NativePlatform turns that into kNoUserDir.
    std::string user_dir = runtime.UserFolder();
    if (!user_dir.empty() && user_dir.back() != '/' && user_dir.back() != '\\') {
        user_dir.push_back('/');
    }
    auto platform = std::make_shared<NativePlatform>(runtime, std::move(user_dir), std::move(app_options));
    runtime.Own(platform);
    Port::Hooks::SetPlatform(platform.get());

    return platform;
}

bool InstallOptionChanges(Runtime& runtime) {
    const Options& options = runtime.GetOptions();
#if MH4N_HAVE_SCHEDULE
    Schedule::Plan plan;
    for (const std::string& arg : options.All("--set")) {
        std::string error;
        if (!Schedule::ParseOptionChange(arg, plan, error)) {
            error = "--set " + arg + ": " + error;
            MH4N_LOG(Error, kLog, "{}", error);
            runtime.RequestExit(2, error);
            return false;
        }
    }
    if (!plan.option_changes.empty()) {
        ScheduleOptionChanges(runtime, plan.option_changes, [](const std::string& key, const std::string& value) {
            return Port::Hooks::SetOption(key, value);
        });
    }
    // MH4N_SET_LIVE=<file> (research: a session driven by hand): each "key=value" line appended to the file while the
    // game runs is a --set change at the next game frame that looks (every 15 frames)
    if (const char* live = std::getenv("MH4N_SET_LIVE"); live != nullptr && *live != 0) {
        auto read = std::make_shared<long>(0);
        const std::string path = live;
        runtime.OnFrame([read, path](u32 frame, u64) {
            if (frame % 15 != 0) return;
            std::FILE* f = std::fopen(path.c_str(), "rb");
            if (f == nullptr) return;
            std::fseek(f, 0, SEEK_END);
            const long size = std::ftell(f);
            std::string text;
            if (size > *read) {
                text.resize(static_cast<size_t>(size - *read));
                std::fseek(f, *read, SEEK_SET);
                text.resize(std::fread(text.data(), 1, text.size(), f));
            }
            std::fclose(f);
            const size_t end = text.rfind('\n');
            if (end == std::string::npos) return;
            *read += static_cast<long>(end + 1);
            size_t start = 0;
            while (start <= end) {
                const size_t stop = text.find('\n', start);
                std::string line = text.substr(start, stop - start);
                start = stop + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                const size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                if (line.compare(0, eq, "room_chat") == 0) {  // (tests: a chat line to the room, as the app's chat)
                    const bool sent = rooms::Default().SendChat(line.substr(eq + 1));
                    MH4N_LOG(Info, kLog, "live set room_chat at frame {}: {}", frame, sent ? "sent" : "not in a room");
                    continue;
                }
                const bool ok = Port::Hooks::SetOption(line.substr(0, eq), line.substr(eq + 1));
                MH4N_LOG(Info, kLog, "live set {} at frame {}{}", line, frame, ok ? "" : ": not an option that changes live");
            }
        });
    }
#else
    if (options.Has("--set")) {
        const std::string message = "--set needs port/src/schedule.cpp, which is not around native/";
        MH4N_LOG(Error, kLog, "{}", message);
        runtime.RequestExit(2, message);
        return false;
    }
#endif
    return true;
}

void InstallHooks(const RCodeInfo& info) {
    for (const std::string& line : Port::Hooks::Install(info)) {
        // The Azahar build logs these as LOG_INFO(Core_ARM11, "hooks: {}", line).
        MH4N_LOG(Info, "Core.ARM11", "hooks: {}", line);
    }
}

namespace {

// Phase `started`: the code library is loaded and the main thread exists but has not run. As in the
// Azahar build (ARM_Recomp::LoadCode): the platform, then the hooks on the library. The --set changes
// come last: Hooks::Install reads its options afresh, so a change for 0 ms made before it is lost.
void StartedStep(Runtime& runtime) {
    if (!InstallPlatform(runtime)) {
        return;
    }
    if (const CodeLibrary* library = runtime.GetCodeHost().Library()) {
        // the port's addresses in the library's game version (game_addr.h), before the hooks use them
        std::vector<u32> usa, here;
        for (const auto& [u, h] : library->PortAddresses()) {
            usa.push_back(u);
            here.push_back(h);
        }
        // (a library made by older tools lacks the addresses listed since: the port's copy of its version's map gives
        // them, game_addr.h)
        std::vector<std::pair<u32, u32>> from_map;
        const std::vector<u32> missing = Port::SetGameAddresses(usa.data(), here.data(), static_cast<u32>(usa.size()),
                                                                library->GameVersion().c_str(), &from_map);
        if (!from_map.empty()) {
            std::string list;
            for (const auto& [u, h] : from_map) list += fmt::format(" {:08X}>{:08X}", u, h);
            MH4N_LOG(Info, kLog, "the code library (made before the port listed them) has no address for {} of the port's "
                     "addresses: taken from the port's copy of the {} map (config/shifts):{}", from_map.size(),
                     library->GameVersion(), list);
        }
        // (fix1208) one line, not one per address, as the MH3U and MHXX ports' runtimes (their libraries have none of
        // MH4U's: 75 lines a session there); the port's code reads none of those unknown ones (GameAddr::Known)
        if (!missing.empty()) {
            std::string list;
            for (size_t i = 0; i < missing.size() && i < 8; ++i) list += fmt::format(" 0x{:08X}", missing[i]);
            if (missing.size() > 8) list += fmt::format(" (+{} more)", missing.size() - 8);
            MH4N_LOG(Warning, kLog, "the code library has no address for {} of the port's addresses "
                     "(config/port_addresses.txt; each keeps its MH4U USA v1.3.0 value, GameAddr::Known false):{}",
                     missing.size(), list);
        }
        InstallHooks(library->Info());
    }
    InstallOptionChanges(runtime);
}

MH4N_REGISTER(BootStep, "platform.hooks", BootStep{Phase::Started, StartedStep});

}  // namespace

}  // namespace mh4n::platform

// hooks.cpp calls recompiled game functions from its hooks (CallGame) through the runtime contract's
// rc_call, which the program that links the hooks provides: the Azahar build defines it in
// the port's arm_recomp.cpp. Here a guest function is called on the guest thread whose context the hook
// received (RCtx::user, set by the code host), exactly as the code library's own indirect calls are
// routed (CodeHostCallbacks::Call). A code library keeps its own rc_call hidden.
extern "C" void rc_call(RCtx* ctx, u32 target) {
    auto* thread = static_cast<mh4n::GuestThread*>(ctx->user);
    thread->Host().Call(*thread, target);
}
