// The in-app update on PC (1.2): the same two files (pc_update.h, pc_update.cpp) in the PC programs of MHGU, MHXX,
// MH4U and MH3U; only what pc_update_init is given differs. Only our release build has it (PC_OFFICIAL_BUILD, set by the
// release's build when MH_OFFICIAL_RELEASE=1), or a test build (PC_UPDATER_TEST: a server on this PC instead of GitHub);
// a program anyone else builds keeps the plain notice that opens the release page.
//
//  - What is new: one GET of GitHub's latest release of the repository (api.github.com): its tag (a plain version), the
//    zip's size and the release's text; nothing else is read from it, nothing else is sent.
//  - The download: <NAME>-PC-<version>.zip and its .sha256 only from
//    https://github.com/khorne-hub/<repo>/releases/download/<tag>/, the address built here, redirects followed by hand and
//    only to GitHub's download hosts, over HTTPS. The zip's SHA-256 must be the .sha256's; then it is unpacked into
//    <home>/update/new: every file under its one top folder <NAME>/, each path checked (pc_update_path_ok: never a save,
//    a setting, a mod, the game code a player made or anything of theirs).
//  - The install, when the program closes: <NAME>-updater.exe (pc/update_helper.c, a copy of this version's run from
//    <home>/update) waits for the program to end, puts each new file in place (the old one kept aside), and on any failure
//    puts every old one back; then it opens the program again and leaves update_result.txt, which the next start reads
//    (pc_update_result).
#pragma once

#include <cstdint>
#include <string>

struct PcUpdateConfig {
    std::string repo;      // "4u-native"
    std::string name;      // "MH4U": the zip MH4U-PC-<v>.zip, its top folder MH4U/, the helper MH4U-updater.exe
    std::string mine;      // this version ("1.1")
    std::string home;      // where update/ and update_result.txt go (UTF-8, no slash at the end)
    std::string exe_dir;   // the program's folder, what the update replaces (UTF-8)
    std::string exe_name;  // "MH4U.exe": what the helper opens again
};
void pc_update_init(const PcUpdateConfig& c);
const PcUpdateConfig& pc_update_config();
// This program can update itself: our release build, or a test build
bool pc_update_on();

struct PcUpdate {
    enum Stage { Idle, Checking, CheckFailed, UpToDate, Available, NoZip, Downloading, Verifying, Ready, Failed };
    Stage stage = Idle;
    std::string tag, version, notes;  // the release (version: the tag without its v)
    std::string error_en, error_es;   // CheckFailed, Failed: why
    uint64_t size = 0;                // the zip's, from GitHub
    uint64_t done = 0, total = 0;     // Downloading
};
PcUpdate pc_update_get();
// The latest release asked now (on a thread of its own): Checking, then UpToDate, Available, NoZip or CheckFailed
void pc_update_check();
// A release already known (the day's check): Available at once, unless it isn't newer
void pc_update_offer(const std::string& tag, uint64_t size, const std::string& notes);
// Available (or Failed): the download, the checks and the unpacking (a thread): Downloading, Verifying, then Ready or Failed
void pc_update_start();
// Downloading: stopped, its files deleted; back to Available
void pc_update_cancel();
// Ready: the helper started (it waits for this program to end); the caller ends the program at once. false: not Ready, or
// the helper couldn't start (pc_update_get says why)
bool pc_update_apply();
// One GET of the latest release, for the day's check (pc_updates_check): its tag, the zip's size (0: none), its text
bool pc_update_fetch(std::string* tag, uint64_t* size, std::string* notes, std::string* error);
// What the last update did, once, at the start: "" nothing; "ok <version>"; "failed <why>" (its leftovers deleted)
std::string pc_update_result();
// The last update's failure (pc_update_result's "failed <code> <file>", from the helper) in the player's words
std::string pc_update_failure_text(const std::string& result, bool spanish);
// "v1.2" or "1.2.0.1": a plain version, newer than `mine`
bool pc_update_newer(const std::string& tag, const std::string& mine);
// The release's page in the browser
void pc_update_open_page(const std::string& tag);
// A path inside the zip's top folder that the update may write (also the helper's own check)
bool pc_update_path_ok(const std::string& rel);
