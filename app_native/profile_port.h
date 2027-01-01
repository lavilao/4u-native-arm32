// (1.2) A control profile of another of the four ports (MHGU, MHXX, MH4U, MH3U) into this one's: their profiles' files
// have the same lines ("<key> x y size", hidden, hold, image, letters, image_weapon, name, combo...), and their controls
// the same keys wherever the games have the same button (attack, dodge, guard, stick, the item bar's arrows...). The
// other port's text is turned into this port's lines here (convert), and then read as any profile of this port; the
// controls this port has no equivalent of are listed for the player. Where each port keeps them (find): the copies each
// port leaves in its own visible folder (Documents/<PORT>/profiles: mirror_name), the .zip files Export made (named
// <PORT>_profile_...), and the profiles khorne-ports' shared folder had up to 1.1.
// The same file in the four ports' repositories (the MHGU port's runtime/, the others' app_native/).
#pragma once
#include <string>
#include <vector>

namespace profport {

enum Game { GAME_NONE = -1, GAME_GU = 0, GAME_XX, GAME_4U, GAME_3U, GAME_COUNT };
const char *game_name(Game g);  // MHGU, MHXX, MH4U, MH3U
// A .zip's or a folder's name: <game>_profile_... (MHGen_ an MHXX one, MH3G_ an MH3U one), a port's folder (MHGU...)
Game game_of_name(const std::string &name);
// Which port wrote a profile's text: its first comment line ("# MHXX's touch controls..."; the MHGU port's says none),
// else its keys; `hint` (the .zip's entry, its file's name) where neither tells
Game game_of_text(const std::string &text, Game hint);
// The profile's own name ("name <text>"), "" none
std::string name_of_text(const std::string &text);

struct Converted {
    std::string text;                  // the profile in this port's lines, for its own parser
    std::vector<std::string> missing;  // the other port's controls with no equivalent here (key_title's, each once)
    std::vector<std::string> pictures; // the picture files its lines name (to bring along)
    int placed = 0;                    // controls placed
};
// The other port's profile `text` (written by `from`) in `to`'s lines. known(key): a control of `to`'s that a profile
// places (its laid controls, the menu pad's tabs and its Minus or SELECT). aspect: this screen's width over its height,
// for a control placed from the left edge in one port and the right in the other (the item wheel's button) and the
// chat's button (the MHGU port's a control, the others' a place in the window). spanish: the missing ones' names
Converted convert(const std::string &text, Game from, Game to, float aspect, bool (*known)(const char *key), bool spanish);

// One profile of another port's found on this device (find)
struct Found {
    Game game = GAME_NONE;
    int profile = 0;      // its slot, 1..10 (0 not known)
    std::string name;     // the player's name for it ("" none)
    std::string path;     // a .zip, or a profile's .txt (its pictures in images/ beside it)
    std::string where;    // its folder, for people
    long long when = 0;   // its file's time (seconds)
    bool zip = false;
};
// Where to look: the device's Documents and Download folders and khorne-ports' folder ("" none); `self` left out.
// zip_text(path): a .zip's profile text ("" not one)
struct Places {
    std::string documents, downloads, khorne;
};
// This device's places (KHORNE_PROFILES_TEST=<folder>: a test's Documents, Download and khorne-ports in it, never the
// player's): Android's /storage/emulated/0 Documents, Download and khorne-ports; a PC's Documents (wherever Windows has it),
// Downloads and the khorne-ports folder %APPDATA%\khorne-ports.txt names. Paths with '/'
Places places_here();
std::vector<Found> find(Game self, const Places &at, std::string (*zip_text)(const std::string &path),
                        std::string (*file_text)(const std::string &path));
// The name of a profile's copy in the visible folder's profiles/ (mirror): <PORT>_profile_NN.zip
std::string mirror_name(Game g, int n);
// A found profile's line for the list: "MHGU · Profile 2 · Bow"
std::string title(const Found &f, bool spanish);

}  // namespace profport
