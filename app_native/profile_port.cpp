// (1.2) A control profile of another of the four ports into this one's: profile_port.h. The same file in the four ports'
// repositories.
#include "profile_port.h"

#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>  // (SHGetFolderPathA: the Documents folder)
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace profport {
namespace {

const char *const NAMES[GAME_COUNT] = {"MHGU", "MHXX", "MH4U", "MH3U"};

bool starts_i(const std::string &s, const char *p) {
    const size_t n = strlen(p);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (toupper((unsigned char)s[i]) != toupper((unsigned char)p[i])) return false;
    return true;
}
bool three_ds(Game g) { return g == GAME_XX || g == GAME_4U || g == GAME_3U; }
// The lines of a text, without their '\r'
std::vector<std::string> lines_of(const std::string &text) {
    std::vector<std::string> out;
    for (size_t at = 0, end; at < text.size(); at = end + 1) {
        end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string l = text.substr(at, end - at);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) l.pop_back();
        out.push_back(l);
    }
    return out;
}
bool has_line(const std::string &text, const char *start) {
    const size_t n = strlen(start);
    for (size_t at = text.find(start); at != std::string::npos; at = text.find(start, at + 1))
        if ((at == 0 || text[at - 1] == '\n') && at + n <= text.size()) return true;
    return false;
}
// A control of one port's with another key in the other: the MHGU port's Plus and Minus (the game's menu, the hunt's
// Minus, the emulator-style layout's, the menu pad's) are the 3DS ports' START and SELECT
const struct { const char *gu, *ds; } SAME[] = {
    {"menu", "start"}, {"minus_hunt", "select_hunt"}, {"emu_plus", "emu_start"}, {"emu_minus", "emu_select"},
    {"mminus", "mselect"},
};
std::string twin(const std::string &key, Game from, Game to) {
    if ((from == GAME_GU) == (to == GAME_GU)) return "";
    for (const auto &s : SAME) {
        if (from == GAME_GU && key == s.gu) return s.ds;
        if (to == GAME_GU && key == s.ds) return s.gu;
    }
    return "";
}
// A control placed from the left edge in one port and from the right in the other (x in screen heights from its edge)
bool flipped(const std::string &key, Game from, Game to) {
    return (from == GAME_GU) != (to == GAME_GU) && key == "item_wheel";  // (the MHGU port's from the left)
}
// The combined buttons' names: the MHGU port's (config_combo_mask: A, B, X, Y, L3, R3, L, R, ZL, ZR, Plus, Minus, Left,
// Up, Right, Down) and the 3DS ports' (A, B, X, Y, L, R, ZL, ZR, START, SELECT, UP, DOWN, LEFT, RIGHT; any case)
std::string combo_part(const std::string &part, Game from, Game to) {
    std::string up = part;
    for (char &c : up) c = (char)toupper((unsigned char)c);
    static const char *const BOTH[] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR"};
    for (const char *b : BOTH)
        if (up == b) return b;
    if (to == GAME_GU) {
        if (up == "START" || up == "PLUS") return "Plus";
        if (up == "SELECT" || up == "MINUS") return "Minus";
        if (up == "UP") return "Up";
        if (up == "DOWN") return "Down";
        if (up == "LEFT") return "Left";
        if (up == "RIGHT") return "Right";
        if (up == "L3" || up == "R3") return from == GAME_GU ? (up == "L3" ? "L3" : "R3") : "";
        return "";
    }
    if (up == "PLUS" || up == "START") return "START";
    if (up == "MINUS" || up == "SELECT") return "SELECT";
    if (up == "UP" || up == "DOWN" || up == "LEFT" || up == "RIGHT") return up;
    return "";  // (L3, R3: the 3DS has neither)
}
std::string combo_convert(const std::string &buttons, Game from, Game to) {
    if (buttons == "-") return "-";
    std::string out;
    for (size_t at = 0, end; at <= buttons.size(); at = end + 1) {
        end = buttons.find('+', at);
        if (end == std::string::npos) end = buttons.size();
        std::string p = combo_part(buttons.substr(at, end - at), from, to);
        if (p.empty()) return "";
        out += (out.empty() ? "" : "+") + p;
    }
    return out;
}
// A key's name for the list of those with no equivalent: the controls one port has and another hasn't
struct Title {
    const char *keys, *en, *es;
};
const Title TITLES[] = {
    {" map emu_l3 ", "L3 (the left stick's click)", "L3 (clic de la palanca izquierda)"},
    {" r3 emu_r3 ", "R3 (the right stick's click)", "R3 (clic de la palanca derecha)"},
    {" mzl mzr ", "The menu pad's ZL and ZR", "ZL y ZR del panel de menú"},
    {" screen ", "The touch screen's button", "El botón de la pantalla táctil"},
    {" town ", "The town's actions' button", "El botón de acciones del pueblo"},
    {" menu_y ", "Y in menus", "Y en los menús"},
    {" art1 art2 art3 ", "The Hunter Arts' buttons", "Los botones de las Artes de Caza"},
    {" art4 art5 art6 art7 art8 ", "A Prowler's support moves 4 to 8", "Los movimientos de apoyo 4 a 8 de un Felyne"},
    {" chat_button ", "The chat's button", "El botón del chat"},
    {" weapon_tree ", "The weapon tree's button", "El botón del árbol de armas"},
    {" item_wheel ", "The item wheel's button", "El botón de la rueda de objetos"},
};
std::string key_title(const std::string &key, bool spanish) {
    const std::string k = " " + key + " ";
    for (const Title &t : TITLES)
        if (strstr(t.keys, k.c_str())) return spanish ? t.es : t.en;
    return key;
}
// A line's words: the first, and the rest after one space or more
void split(const std::string &line, std::string *first, std::string *rest) {
    size_t sp = line.find_first_of(" \t");
    *first = line.substr(0, sp);
    if (sp == std::string::npos) {
        rest->clear();
        return;
    }
    sp = line.find_first_not_of(" \t", sp);
    *rest = sp == std::string::npos ? std::string() : line.substr(sp);
}
void add_once(std::vector<std::string> &v, const std::string &s) {
    if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
}
long long mtime_of(const std::string &path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? (long long)st.st_mtime : 0;
}
int profile_of_text(const std::string &text) {  // ("profile <n>": its slot; 0 none)
    for (const std::string &l : lines_of(text))
        if (l.compare(0, 8, "profile ") == 0) {
            const int n = atoi(l.c_str() + 8);
            return n >= 1 && n <= 10 ? n : 0;
        }
    return 0;
}
int number_after(const std::string &s, const char *mark) {
    size_t at = s.find(mark);
    if (at == std::string::npos) return 0;
    int n = atoi(s.c_str() + at + strlen(mark));
    return n >= 1 && n <= 10 ? n : 0;
}

}  // namespace

const char *game_name(Game g) { return g >= 0 && g < GAME_COUNT ? NAMES[g] : "?"; }

Game game_of_name(const std::string &name) {
    if (starts_i(name, "MHGU")) return GAME_GU;
    if (starts_i(name, "MHXX") || starts_i(name, "MHGen")) return GAME_XX;
    if (starts_i(name, "MH4U") || starts_i(name, "MH4G")) return GAME_4U;
    if (starts_i(name, "MH3U") || starts_i(name, "MH3G")) return GAME_3U;
    return GAME_NONE;
}

Game game_of_text(const std::string &text, Game hint) {
    // (the 3DS ports' first line names the game: "# MHXX's touch controls" ...; a profile converted here too)
    if (has_line(text, "# MHXX's touch controls")) return GAME_XX;
    if (has_line(text, "# MH4U's touch controls")) return GAME_4U;
    if (has_line(text, "# MH3U's touch controls")) return GAME_3U;
    if (has_line(text, "# MHGU's touch controls")) return GAME_GU;
    // (else its keys: every profile file has every control of its port's - the MHGU port's Plus, Minus, L3 and R3, the
    // 3DS ports' START, SELECT, the touch screen's and the town's buttons)
    const bool gu = has_line(text, "emu_plus ") || has_line(text, "minus_hunt ") || has_line(text, "mzl ") || has_line(text, "r3 ") ||
                    has_line(text, "menu ");
    const bool ds = has_line(text, "emu_start ") || has_line(text, "select_hunt ") || has_line(text, "mselect ") ||
                    has_line(text, "screen ") || has_line(text, "town ") || has_line(text, "start ");
    if (gu && !ds) return GAME_GU;
    if (ds && !gu) return has_line(text, "art4 ") ? GAME_XX : three_ds(hint) ? hint : GAME_4U;
    return hint;
}

std::string name_of_text(const std::string &text) {
    for (const std::string &l : lines_of(text))
        if (l.compare(0, 5, "name ") == 0) {
            size_t at = l.find_first_not_of(" \t", 5);
            return at == std::string::npos ? std::string() : l.substr(at);
        }
    return "";
}

Converted convert(const std::string &text, Game from, Game to, float aspect, bool (*known)(const char *key), bool spanish) {
    Converted c;
    if (!(aspect > .5f && aspect < 4.0f)) aspect = 16.0f / 9.0f;
    const bool ds_both = three_ds(from) && three_ds(to);
    char buf[256];
    std::string &out = c.text;
    out = std::string("# ") + game_name(to) + "'s touch controls, from a profile of the " + game_name(from) + " port's\n";
    // (a key of the other port's as this port's: its own, or its twin's; "" none)
    auto ours = [&](const std::string &key) -> std::string {
        if (key == "stick_knob") return key;  // (the stick's knob: pictures only)
        if (known(key.c_str())) return key;
        std::string t = twin(key, from, to);
        return !t.empty() && known(t.c_str()) ? t : std::string();
    };
    auto missing = [&](const std::string &key) {
        if (key == "layout") return;  // (the 3DS ports' old menu layout button: never shown)
        // (buttons every port has, which this one places apart from its profiles' controls: not missing, its own place)
        static const char *const OWN_PLACE[] = {"weapon_tree", "item_wheel", "chat_button", "lock_on", "map_toggle", "settings"};
        for (const char *k : OWN_PLACE)
            if (key == k) return;
        add_once(c.missing, key_title(key, spanish));
    };
    std::vector<std::string> later;  // (lines kept for after the places: as this port's own files have them)
    for (const std::string &line : lines_of(text)) {
        if (line.empty() || line[0] == '#') continue;
        std::string key, rest;
        split(line, &key, &rest);
        if (key == "layout_kind" || key == "attack_style") {
            out += key + " " + std::to_string(atoi(rest.c_str())) + "\n";
            continue;
        }
        if (key == "name") {
            later.push_back(line);
            continue;
        }
        if (key == "combo") {
            int k = 0;
            char word[96] = "";
            if (sscanf(rest.c_str(), "%d %95s", &k, word) != 2 || k < 1 || k > 15) continue;
            std::string b = combo_convert(word, from, to);
            if (b.empty()) {
                snprintf(buf, sizeof buf, spanish ? "Botón combinado %d (%s)" : "Combined button %d (%s)", k, word);
                add_once(c.missing, buf);
                b = "-";
            }
            later.push_back("combo " + std::to_string(k) + " " + b);
            continue;
        }
        if (key == "hidden" || key == "hold" || key == "letters") {
            std::string k = ours(rest);
            if (!k.empty() && k != "stick_knob") later.push_back(key + " " + k);
            continue;
        }
        if (key == "image") {  // (image <key> <file>)
            std::string k, file;
            split(rest, &k, &file);
            k = ours(k);
            if (!k.empty() && !file.empty()) later.push_back("image " + k + " " + file), add_once(c.pictures, file);
            continue;
        }
        if (key == "image_knob") {
            if (!rest.empty()) later.push_back(line), add_once(c.pictures, rest);
            continue;
        }
        if (key == "image_weapon") {  // (image_weapon <weapon> <key> <file>: the same weapons' names in the four)
            std::string w, more, k, file;
            split(rest, &w, &more);
            split(more, &k, &file);
            k = ours(k);
            if (!k.empty() && !file.empty()) later.push_back("image_weapon " + w + " " + k + " " + file), add_once(c.pictures, file);
            continue;
        }
        float x = 0, y = 0, s = 0;
        const int n = sscanf(rest.c_str(), "%f %f %f", &x, &y, &s);
        if (key == "chat_button" && n >= 2) {
            // (the MHGU port's chat button is a control - screen heights from the left and from the bottom -, the 3DS
            // ports' a place in the window - its fractions from the left and from the top -, with a size)
            if (ds_both) out += line + "\n";
            else if (from == GAME_GU && n == 3 && x > 0 && y > 0)
                snprintf(buf, sizeof buf, "chat_button %.4f %.4f %.2f\n", std::clamp(x / aspect, 0.0f, 1.0f),
                         std::clamp(1.0f - y, 0.0f, 1.0f), std::clamp(s, .6f, 2.0f)), out += buf;
            else if (to == GAME_GU && x >= 0 && y >= 0 && known("chat_button"))
                snprintf(buf, sizeof buf, "chat_button %.4f %.4f %.3f\n", x * aspect, 1.0f - y, n >= 3 ? std::clamp(s, .6f, 2.0f) : 1.0f),
                    out += buf, c.placed++;
            continue;
        }
        if (key.compare(0, 7, "pc_hud_") == 0) continue;  // (the MHGU port's HUD without the touch controls: its own game's)
        if (key == "item_wheel_place" || key == "item_wheel_size") {  // (1.2.1: where the item wheel opens on the game's main
            later.push_back(line);                                   // picture and its size, the same in the four)
            continue;
        }
        if (key == "fps_counter" || key == "monster_bars" || key == "quick_items" || key == "item_zone" || key.compare(0, 4, "hud_") == 0) {
            if (ds_both) later.push_back(line);  // (the 3DS ports' own pieces: the same in the three)
            continue;
        }
        if (key == "profile" || key == "editor_panel" || key == "opacity" || key == "camera_speed" || key == "camera_smooth" ||
            key == "controls" || key == "debug" || key == "combo_buttons" || key.compare(0, 5, "show_") == 0 || n != 3)
            continue;  // (the settings a touch_layout.txt has, never a profile's; anything else this doesn't know)
        // a control's place: "<key> x y size"
        std::string k = ours(key);
        if (k.empty()) {
            missing(key);
            continue;
        }
        // (1.2.1) the item wheel's button where the other port has it by default (not placed by the player: it follows the
        // item bar there): this port's default, so that it follows the bar here too
        if (key == "item_wheel" && (from == GAME_GU) != (to == GAME_GU) && fabsf(x - (from == GAME_GU ? .54f : .75f)) < 1e-3f &&
            fabsf(y - .09f) < 1e-3f)
            x = to == GAME_GU ? .54f : .75f;
        else if (flipped(key, from, to) && x > 0)
            x = std::max(.01f, aspect - x);
        snprintf(buf, sizeof buf, "%s %.4f %.4f %.3f\n", k.c_str(), x, y, s);
        out += buf;
        c.placed++;
    }
    for (const std::string &l : later) out += l + "\n";
    return c;
}

Places places_here() {
    Places at;
    if (const char *t = getenv("KHORNE_PROFILES_TEST")) {
        at.documents = std::string(t) + "/Documents", at.downloads = std::string(t) + "/Download", at.khorne = std::string(t) + "/khorne-ports";
        return at;
    }
#ifdef __ANDROID__
    at.documents = "/storage/emulated/0/Documents", at.downloads = "/storage/emulated/0/Download";
    at.khorne = "/storage/emulated/0/khorne-ports";
#elif defined(_WIN32)
    // (a test's home - MH4U_HOME, MHGU_HOME - without KHORNE_PROFILES_TEST: none of the player's folders, neither read
    // nor written)
    if (getenv("MH4U_HOME") || getenv("MHGU_HOME")) return at;
    char p[MAX_PATH];
    if (SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, p) == S_OK) at.documents = p;
    if (const char *u = getenv("USERPROFILE")) at.downloads = std::string(u) + "/Downloads";
    if (const char *a = getenv("APPDATA")) {  // (its first line: the khorne-ports folder the ports of this PC use)
        if (FILE *f = fopen((std::string(a) + "/khorne-ports.txt").c_str(), "rb")) {
            char line[1024] = "";
            if (fgets(line, sizeof line, f)) {
                std::string t = line;
                while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ' || t.back() == '/' || t.back() == '\\'))
                    t.pop_back();
                at.khorne = t;
            }
            fclose(f);
        }
    }
#endif
    for (std::string *d : {&at.documents, &at.downloads, &at.khorne})
        for (char &ch : *d)
            if (ch == '\\') ch = '/';
    return at;
}

std::string mirror_name(Game g, int n) {
    char t[64];
    snprintf(t, sizeof t, "%s_profile_%02d.zip", game_name(g), n);
    return t;
}

std::string title(const Found &f, bool spanish) {
    std::string t = game_name(f.game);
    if (f.profile) t += std::string(spanish ? " · Perfil " : " · Profile ") + std::to_string(f.profile);
    if (!f.name.empty()) t += " · " + f.name;
    return t;
}

std::vector<Found> find(Game self, const Places &at, std::string (*zip_text)(const std::string &path),
                        std::string (*file_text)(const std::string &path)) {
    std::vector<Found> out;
    std::vector<std::string> seen;  // (a folder looked in once)
    auto look = [&](const std::string &dir, const std::string &where, Game only, bool profiles_folder) {
        if (dir.empty() || std::find(seen.begin(), seen.end(), dir) != seen.end()) return;
        seen.push_back(dir);
        DIR *d = opendir(dir.c_str());
        if (!d) return;
        std::vector<std::string> names;
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.') names.push_back(e->d_name);
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const std::string &nm : names) {
            if (out.size() >= 80) break;
            Found f;
            f.path = dir + "/" + nm;
            f.where = where;
            std::string text;
            if (profiles_folder) {  // (a "layout profiles" folder: profile_NN.txt)
                if (nm.compare(0, 8, "profile_") != 0 || nm.size() < 12 || nm.compare(nm.size() - 4, 4, ".txt") != 0) continue;
                text = file_text(f.path);
                f.profile = atoi(nm.c_str() + 8);
                f.game = game_of_text(text, only);
            } else {  // (a .zip of a port's: <PORT>_profile_...)
                if (nm.size() < 5 || !starts_i(nm.substr(nm.size() - 4), ".zip")) continue;
                const Game named = game_of_name(nm);
                if (named == GAME_NONE || nm.find("_profile_") == std::string::npos || (only != GAME_NONE && named != only)) continue;
                text = zip_text(f.path);
                f.zip = true;
                f.profile = number_after(nm, "_profile_");
                f.game = game_of_text(text, named);
            }
            if (text.empty() || f.game == GAME_NONE || f.game == self || !has_line(text, "layout_kind ")) continue;
            if (int p = profile_of_text(text)) f.profile = p;
            f.name = name_of_text(text);
            f.when = mtime_of(f.path);
            out.push_back(f);
        }
    };
    for (int g = 0; g < GAME_COUNT; g++) {
        if (g == self) continue;
        const std::string n = NAMES[g];
        if (!at.documents.empty()) {
            look(at.documents + "/" + n + "/profiles", "Documents/" + n + "/profiles", (Game)g, false);
            look(at.documents + "/" + n, "Documents/" + n, (Game)g, false);
        }
        if (!at.khorne.empty()) look(at.khorne + "/" + n + "/layout profiles", "khorne-ports/" + n, (Game)g, true);
    }
    if (!at.documents.empty()) look(at.documents, "Documents", GAME_NONE, false);
    if (!at.downloads.empty()) look(at.downloads, "Download", GAME_NONE, false);
    std::stable_sort(out.begin(), out.end(), [](const Found &a, const Found &b) {
        if (a.game != b.game) return a.game < b.game;
        if (a.profile != b.profile) return a.profile < b.profile;
        return a.when > b.when;
    });
    return out;
}

}  // namespace profport
