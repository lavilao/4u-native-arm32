// The hooks' platform on the native runtime (N1-20): what port/src/hooks.cpp needs of the program
// that runs the game (port/src/platform.h), answered from the runtime instead of from Azahar.
//
//   - GameSeconds is the game clock (never the host's): ticks over 268111856, paused when the clock is;
//   - SetRefreshRate goes to Runtime::SetRefreshRate, and from there to the GSP's VBlank period;
//   - UserDir is --user (the folder that holds mh4u.ini), Log is MH4N_LOG; without --user it is
//     kNoUserDir, a path that holds no file, so the hooks run on their defaults and a stray
//     ./mh4u.ini in the current directory changes nothing. The hooks open the file through an ANSI
//     std::string path (port/src/hooks.cpp is the port's file and is not edited), so on Windows a --user
//     folder with a non-ASCII character is handed over as its 8.3 short name (ASCII by construction), or
//     as kNoUserDir with a Warning when the volume has no short name for it (ResolveUserDir); unless
//     the program's ANSI code page is UTF-8 (MH4U.exe's manifest: activeCodePage), where the folder is
//     handed over as it is;
//   - the screen layout (top-screen rows and width, the overlay) is stored for the renderer (N2b);
//   - network sync does nothing and the end-skip vote is always agreed: local only until N4.
//
// Options of the runner registered by this module (scope `runner`):
//   --set MS|fN:KEY=VALUE   at that game time (or game frame), change one of the hooks' options
//                           (the keys of mh4u.ini that can change while the game runs); repeatable;
//   --options FILE          the host's own settings, in the layout of mh4u-app.ini (`[Section]`
//                           lines, `key = value` lines, `#` and `;` comment lines): stored, with
//                           `aspect_ratio` also answering Platform::GetOption.
//
// Threads (principle 6): the hooks call the platform on the scheduler thread, from guest code; so
// does the timer queue and the frame watcher that apply --set. The stored layout is guarded by a
// mutex all the same, since the renderer reads it from its own thread.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "platform.h"  // port/src/platform.h
#include "platform/netsync_native.h"
#include "mh4n/runtime.h"
#include "mh4n/types.h"

#if MH4N_HAVE_SCHEDULE
#include "schedule.h"
#endif

struct RCodeInfo;

namespace mh4n::platform {

// The host settings of an mh4u-app.ini-style text, key to value (the section names are dropped; a
// later value of a key wins). False and a message in *error for a line that is neither blank, a
// comment, a section header nor `key = value`.
bool ParseAppOptions(std::string_view text, std::map<std::string, std::string>* options,
                     std::string* error);

// What UserDir() returns when there is no --user: the hooks open <UserDir()>mh4u.ini, and this is
// the same on every platform and obviously a placeholder. '<' and '>' are not allowed in a Windows
// file name, and on the other systems the folder would have to be made on purpose, so no mh4u.ini is
// ever found there (an empty string would have made the hooks read ./mh4u.ini).
inline constexpr const char* kNoUserDir = "<no --user folder>/";

// The 8.3 short name of a folder (UTF-8 text in, ASCII text out), or nothing when there is none: the one
// call that needs the operating system, so the decision around it is a plain function the tests drive
// with a fake. HostShortPathFunction() is GetShortPathNameW on Windows; elsewhere it is an empty function,
// which ResolveUserDir takes to mean that the system's ANSI paths are UTF-8 already (nothing to do).
using ShortPathFunction = std::function<std::optional<std::string>(const std::string& folder)>;
ShortPathFunction HostShortPathFunction();
// The same for a given ANSI code page (HostShortPathFunction passes GetACP()): on Windows empty when it is
// UTF-8 (65001: a manifest's activeCodePage, as MH4U.exe's, makes the program's narrow paths UTF-8, so the
// hooks open the UTF-8 folder as it is), else GetShortPathNameW; elsewhere always empty.
ShortPathFunction ShortPathFunctionFor(unsigned ansi_code_page);

// The folder text the hooks get from UserDir(), for the --user folder `user_dir` (with its trailing
// separator, or empty):
//   - empty, ASCII only, or `short_path` empty: `user_dir` unchanged;
//   - otherwise (a non-ASCII character in it, on a system whose ANSI paths cannot hold it): what
//     `short_path` gives for the folder, with the separator put back, when that is non-empty ASCII text;
//   - else kNoUserDir, and *warning (when given) says why the hooks will not find mh4u.ini.
std::string ResolveUserDir(const std::string& user_dir, const ShortPathFunction& short_path,
                           std::string* warning = nullptr);

class NativePlatform final : public Port::Platform, public std::enable_shared_from_this<NativePlatform> {
public:
    // `user_dir` is the folder mh4u.ini lives in, as the hooks get it from UserDir(): with a
    // trailing separator. Empty means there is none: UserDir() is then kNoUserDir (logged once).
    // `app_options` are the host settings of --options.
    // `short_path` is the system's short-name call (see ResolveUserDir); the tests pass a fake.
    NativePlatform(Runtime& runtime, std::string user_dir, std::map<std::string, std::string> app_options,
                   ShortPathFunction short_path = HostShortPathFunction());
    ~NativePlatform() override;

    // ---- Port::Platform ------------------------------------------------------------------------
    void Log(Port::LogLevel level, const std::string& message) override;
    std::string UserDir() override { return user_dir_; }
    void SetRefreshRate(double hz) override;
    void SetTopScreenRows(std::uint32_t rows) override;
    double GameSeconds() override;
    bool IsRunning() override;
    void RefreshScreenLayout() override;
    void SetScreenOverlay(const Port::ScreenOverlay& overlay) override;
    void SetTopScreenWidth(std::uint32_t width) override;
    bool SetOption(const std::string& key, const std::string& value) override;
    std::string GetOption(const std::string& key) override;
    void InstallNetSync(Port::NetSyncMode mode, double slack_ms, std::vector<std::string>& log) override;
    void NetSyncFrame() override;
    void VoteEndSkip(bool vote) override;
    bool EndSkipAgreed() override;
    // The game's local wireless (mh4n/local_wireless.h) and the host's port messages (a room's Wi-Fi packets of type
    // kHostMessageType, the latest of each sender kept by the room's listener).
    int LocalWirelessRole() override;
    void SendHostMessage(const std::vector<std::uint8_t>& data) override;
    bool TakeHostMessage(std::vector<std::uint8_t>* data, std::uint32_t magic) override;
    void TakePortMessages(std::vector<std::pair<std::array<std::uint8_t, 6>, std::vector<std::uint8_t>>>* out) override;
    std::array<std::uint8_t, 6> LocalWirelessHost() override;
    // The file system's: fs::HasReadableGameDlc and fs::BackUpGameSave (services/fs/dlc_titles.h).
    bool DlcInstalled() override;
    std::string BackUpSave(const std::string& what, std::string* error) override;
    // The kernel's own look-up of svcGetThreadId (kernel/svc.cpp), in place.
    bool GuestThreadId(std::uint32_t handle, std::uint32_t* id) override;
    bool Deterministic() override;

    // ---- what the renderer (N2b) reads -----------------------------------------------------------
    std::uint32_t TopScreenRows() const;      // 0 until the hooks set it
    std::uint32_t TopScreenWidth() const;     // 0: the 3DS's 400
    Port::ScreenOverlay Overlay() const;
    // How many times the hooks asked for the layout to be worked out again.
    std::uint64_t LayoutRefreshes() const;
    // The last refresh rate the hooks asked for (0: the 3DS's own).
    double RequestedRefreshRate() const;
    // This console's vote to end the wait after a quest, as the hooks last cast it.
    bool EndSkipVote() const;
    // The settings of --options (all of them, including aspect_ratio).
    std::map<std::string, std::string> AppOptions() const;

    // The platform made for `runtime` by InstallPlatform, while it is alive.
    static std::shared_ptr<NativePlatform> Find(Runtime& runtime);

private:
    Runtime& runtime_;
    std::string user_dir_;
    mutable std::mutex mutex_;
    std::map<std::string, std::string> app_options_;
    std::string aspect_ratio_ = "default";
    std::uint32_t top_rows_ = 0;
    std::uint32_t top_width_ = 0;
    Port::ScreenOverlay overlay_;
    std::uint64_t layout_refreshes_ = 0;
    double refresh_hz_ = 0.0;
    bool end_skip_vote_ = false;
    double end_skip_until_s_ = -1e9;              // a withdrawn vote is still told until then (netsync::kVoteLingerS)
    std::string end_skip_pending_logged_ = "-";   // the consoles the log last said the end of the wait waits for
    // the net sync (netsync_native.h): the peers, the room's listener, and how far this game has run (the guest's thread)
    netsync::Peers netsync_;
    std::uint64_t netsync_listener_ = 0;
    // the port messages: the newest of each sender (its room MAC address) and kind (the first 4 bytes), and whether it
    // was taken; and all of them in order, for TakePortMessages (the last 256)
    struct HostMessage {
        std::vector<std::uint8_t> data;
        bool taken = false;
    };
    std::mutex host_message_mutex_;  // (the room's thread writes, the guest's reads)
    std::map<std::pair<std::array<std::uint8_t, 6>, std::uint32_t>, HostMessage> host_messages_;
    std::deque<std::pair<std::array<std::uint8_t, 6>, std::vector<std::uint8_t>>> port_messages_;
    std::uint64_t host_message_listener_ = 0;
    void ListenForPortMessages();
    double netsync_run_ms_ = 0.0;
    double netsync_last_frame_s_ = -1.0, netsync_last_send_s_ = -1e9;
    void NetSyncSend(double now_s, const netsync::MacAddress& waiting_for);
};

// The `started` step, in three parts (the tests call them one by one):
// 1. makes the platform from the runner's options (--user, --options), gives it to the hooks
//    (Hooks::SetPlatform) and keeps it alive with the runtime. On a bad --options file it logs,
//    calls Runtime::RequestExit(2, ...) and returns null.
std::shared_ptr<NativePlatform> InstallPlatform(Runtime& runtime);

// 2. Hooks::Install on the code library `info` (after InstallPlatform), every line it returns logged
//    as the Azahar build does ("hooks: <line>"). The step does it only when a code library is loaded.
void InstallHooks(const RCodeInfo& info);
// 3. Parses the --set options and schedules them (ScheduleOptionChanges, with Hooks::SetOption). After
//    InstallHooks, which reads the hooks' options afresh. False, after RequestExit(2, ...), for a
//    bad --set.
bool InstallOptionChanges(Runtime& runtime);

#if MH4N_HAVE_SCHEDULE
// Applies the changes of --set: each at its game time (the clock's tick when the platform was made
// plus the milliseconds, on the timer queue, so exact in ticks), or at the first frame of the game's
// counter that has reached its frame, in the order given. Changes due now (0 ms) are applied before
// this returns. `apply` takes the key and the value and returns false for a key that cannot change
// while the game runs: the run then ends with status 2 (docs/native/runner.md). Everything runs on
// the scheduler thread.
using ApplyOption = std::function<bool(const std::string& key, const std::string& value)>;
void ScheduleOptionChanges(Runtime& runtime, const std::vector<Schedule::OptionChange>& changes,
                           ApplyOption apply);
#endif

}  // namespace mh4n::platform
