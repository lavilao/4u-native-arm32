// The item wheel's panel (1.2, the suggestion "a radial menu for items"): the hunter's Item Pouch as a ring of eight
// places over the game, page by page as the pouch keeps them (each item always in the same direction: the player sets
// the wheel by arranging the pouch), each place the item's own icon in its colour (the game's icon sheet, read from the
// player's copy of the game) with how many there are; the item under the finger, the stick or the mouse lit, its name
// under the ring, the one on the item bar now marked. Picking one selects it on the game's item bar, as turning the bar
// to it would; the port may also use it then (an option). The same file in every port (MHGU's runtime, the 3DS ports'
// app_native): each port fills Content from its game and feeds the panel its fingers, its controller and its keys, and
// gives it its own colours (Look). Off unless the player turns it on (Controls > Buttons on the screen).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"

namespace item_wheel {

constexpr int kSectors = 8;  // a page's places: 0 up, then clockwise (1 up-right, 2 right ... 7 up-left)
// (1.2.1) The player's size for it (the settings' Wheel size, the layout editor's preview of it): 1 as 1.2's. At most
// what fits whole in a picture of 5:3, 16:9 or 4:3 (the ring and its plate: about 4/5 of its height at 1)
constexpr float kSizeMin = .5f, kSizeMax = 1.2f;

// One place of a page: a slot of the pouch (-1: none, an empty place) and what it holds
struct Item {
    int slot = -1;        // the game's pouch slot (what the pick asks for)
    int id = 0;           // the game's item number (0: the slot is empty)
    int count = 0;
    bool endless = false; // the game shows no count (ammo that never runs out, a tool kept)
    bool usable = true;   // the item bar stops on it now (else shown dim, not picked)
    int icon = -1;        // its icon's cell in the game's sheet (-1: none known: a drawn one)
    int colour = 0;       // the game's icon colour (its tables' number: 0 white, 1 red, 2 green...)
    ImU32 tint = 0;       // that colour as the game's own table has it (MH3U), 0: by its number (ItemColour)
    std::string name;     // in the game's language (UTF-8)
};

struct Page {
    Item items[kSectors];
};

// The game's icon sheet: `columns` x `rows` square cells of `cell` pixels, grey (the game tints them), RGBA, rows from
// the top. `serial`: a new picture each time it changes (0 none).
struct Icons {
    int cell = 0, columns = 0, rows = 0;
    std::vector<std::uint8_t> rgba;
    std::uint32_t serial = 0;
};

// The port's own colours (its settings menu's and touch controls')
struct Look {
    ImU32 plate = IM_COL32(26, 6, 12, 255);      // the ring
    ImU32 plate_lit = IM_COL32(106, 26, 42, 255); // the lit place
    ImU32 rim = IM_COL32(154, 106, 52, 255);      // its bronze rim, the lines between places
    ImU32 gold = IM_COL32(226, 182, 92, 255);     // the outer ring, the mark of the item on the bar
    ImU32 ink = IM_COL32(244, 232, 200, 255);     // text
    ImU32 dim = IM_COL32(170, 150, 128, 255);     // the hint, an empty place
    ImU32 glow = IM_COL32(255, 214, 92, 255);     // the lit place's edge
};

// What the wheel shows now
struct Content {
    std::vector<Page> pages;       // only those with something in them (at least one, maybe all empty)
    int on_bar = -1;               // the slot the item bar shows now (marked), -1 none
    const Icons* icons = nullptr;  // the game's icons (null or empty: drawn ones)
    bool spanish = false;          // the app's own words
    int hint = 0;                  // the line under it: 0 a finger's, 1 a controller's, 2 the mouse's and keys'
    Look look;
};

// How it was opened (how it is chosen from)
enum Way {
    kTap,    // a tap: it stays open, a tap on a place picks it
    kDrag,   // a finger held down (its button, the item bar): slid to a place and let go picks it
    kHeld,   // a controller's button or a key held: the stick or the mouse points, letting go picks
};

// Its state between frames (one per app)
struct State {
    bool open = false;
    int way = kTap;
    int page = 0;
    int hot = -1;           // the place lit (pointed at), -1 none
    int pressed = -1;       // (a tap) the place a finger went down on
    bool moved = false;     // (a drag) the finger went past the dead zone
    float x0 = 0, y0 = 0;   // (a drag) where the finger went down
    float aim_x = 0, aim_y = 0;  // (the mouse, held) where it has gone since it opened, pixels
    // (where the last frame drew it, window pixels)
    float cx = 0, cy = 0, r_out = 0, r_in = 0, side = 0;  // the ring; the page buttons' distance from its centre
    float btn_r = 0;
    float w = 0, h = 0;     // the window it was placed in
    float ax = 0, ay = 0, aw = 0, ah = 0;  // the part of the window to centre it in (the game's main picture), 0: all
    // (1.2.1) where it opens and how large, the player's (the layout editor's preview of it, the settings' Wheel size):
    // its middle's travel across and down the picture, 0 as far left or up as it fits whole, 1 as far right or down (-1
    // the usual place: the middle, a little above it), and its size (kSizeMin..kSizeMax, 1 as 1.2's). Place keeps the
    // ring, its page buttons and the plate under it inside the picture, smaller than asked where it has no room for it
    float at_x = -1, at_y = -1, size = 1;
    float k = 1;                           // (Place) the size it has there
    float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;  // (Place) the room it takes there: the ring, its buttons, its plate
};

// What an input asks for
struct Result {
    enum { kNothing, kPick, kClose } act = kNothing;
    int slot = -1;  // (kPick) the pouch slot
};

// Opens it (the page holding the item on the bar, else the first), `x`, `y` the finger (kDrag) in window pixels
void Open(State& s, const Content& c, int way, float x = 0, float y = 0);
void Close(State& s);

// Where it goes in a window of w x h pixels (State's ring and buttons), at `scale` of its size; Draw places it too
void Place(State& s, float w, float h, float scale = 1);
// (1.2.1) Its middle taken to (x, y), window pixels (the layout editor's drag): at_x, at_y for there, or as near as it
// fits whole, at its size now
void PlaceAt(State& s, float w, float h, float x, float y);
// (1.2.1) The layout editor's stand-in for it, where it opens and at its size (placed so): the ring with its empty
// places and its page buttons (parts 1), the plate under it with `label` (parts 2: the editor draws it over the HUD's
// frames, the ring under them); `lit` the editor's pick, `a` its opacity
enum { kPreviewRing = 1, kPreviewPlate = 2 };
void Preview(ImDrawList* dl, float w, float h, float a, const Look& look, State& s, const char* label, bool lit,
             int parts = kPreviewRing | kPreviewPlate);
// (1.2.1) (x, y) on it as Place put it (the ring or a page button): the editor's finger, the mouse; and on the band
// under the ring where the preview's plate is
bool Over(const State& s, float x, float y);
bool OverPlate(const State& s, float x, float y);
// Draws it on `dl` over a window of w x h pixels; `a` its opening (0..1: it fades and grows in)
void Draw(ImDrawList* dl, float w, float h, float a, const Content& c, State& s);

// A finger or the mouse's button (window pixels): kDown, kMove, kUp. `outside` is set for a finger that went down off
// the wheel and its buttons (the port may pass it on to its controls: the wheel closes)
enum { kDown, kMove, kUp };
Result Finger(int kind, float x, float y, const Content& c, State& s, bool* outside = nullptr);
// A controller's stick or the mouse while held (kHeld): a direction (y down), its length 0..1 (a stick's tilt; the
// mouse: its travel over a fifth of the screen's height); -1 lit none within the dead zone
void Point(float dx, float dy, float length, const Content& c, State& s);
// The mouse moved by dx, dy pixels while held: pointed with as a stick (its travel since it opened)
void MouseMove(float dx, float dy, float h, const Content& c, State& s);
// The held button or key let go: the lit place picked, or nothing (closed)
Result Release(const Content& c, State& s);
// A page on or back (a controller's L / R or d-pad, the mouse's wheel, a page button)
void Turn(int dir, const Content& c, State& s);

// The game's icon colours (its tables' numbers), as its HUD shows them
ImU32 ItemColour(int colour);

// The panel's words in the app's language
const char* Words(const char* english, bool spanish);

}  // namespace item_wheel
