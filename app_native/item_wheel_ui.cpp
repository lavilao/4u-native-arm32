// The item wheel over the game (item_wheel_ui.h): the app's side of mh4n's Port::Hooks wheel (the pouch read and the pick
// put on the bar) and of its platform's Looks (the game's icons and names). The panel is item_wheel_panel.cpp, the MHGU
// port's the same.
//
// The pouch's slots as the wheel shows them: the items' three pages as the game keeps them (0..7, 8..15, 16..23: each
// item always in the same direction, 0 up and on clockwise), then what else the bar stops on (a gunner's ammo or
// coatings), eight to a page in the bar's order. A page with nothing is left out.
#include "item_wheel_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

#if __has_include("app_palette.h")
#include "app_palette.h"
#define ITEM_WHEEL_PALETTE 1
#endif
#include "hooks.h"
#include "imgui.h"
#include "item_wheel_panel.h"
#include "mh4n/host.h"
#include "platform/weapon_names.h"
#include "settings_panel.h"
#include "touch.h"
#include "ui.h"

namespace {

constexpr float ANIM_MS = 120.f;
bool g_open = false;
item_wheel::State g_state;
item_wheel::Content g_content;
item_wheel::Icons g_icons;
std::shared_ptr<const mh4n::platform::weapon_names::ItemLooks> g_looks;  // (the game's icons and names, once read)
int g_looks_language = -2;
std::uint32_t g_serial = 0;      // the pouch's read the content was built from
const void* g_built_looks = nullptr;
SDL_FingerID g_drag = 0, g_tap = 0;
bool g_tap_on = false;
bool g_by_mouse = false;         // opened by a key: the mouse points
bool g_held_was = false;
std::uint32_t g_prev_buttons = 0;
Uint64 g_in = 0, g_out = 0, g_gone = 0, g_closed_off = 0;
float g_w = 1280, g_h = 720;
bool g_use_pending = false;
std::uint32_t g_use_base = 0;
Uint64 g_use_t0 = 0, g_use_until = 0;
int g_log = -1;  // MH4U_WHEEL_LOG=1

float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return 1 - (1 - t) * (1 - t);
}

void log_on() {
    if (g_log < 0) g_log = std::getenv("MH4U_WHEEL_LOG") ? std::atoi(std::getenv("MH4U_WHEEL_LOG")) : 0;
}

// The game's looks in its language, once read (the platform reads them on a thread of its own)
void want_looks(int language) {
    if (g_looks && g_looks_language == language) return;
    auto l = mh4n::platform::weapon_names::Looks(language);
    if (!l) return;
    g_looks = l, g_looks_language = language;
    if (!l->rgba.empty() && l->cell > 0) {
        item_wheel::Icons ic;
        ic.cell = l->cell, ic.columns = l->columns, ic.rows = l->rows, ic.rgba = l->rgba;
        ic.serial = g_icons.serial + 1;
        g_icons = std::move(ic);
    }
}

// What the wheel shows, from the hooks' last read of the pouch
void build(const Port::Hooks::WheelPouch& p) {
    using namespace item_wheel;
    Content& c = g_content;
    c.pages.clear();
    c.on_bar = p.selected;
    c.spanish = settings_spanish();
    c.icons = g_icons.rgba.empty() ? nullptr : &g_icons;
    const auto* l = g_looks.get();
    auto item = [&](int slot) {
        Item it;
        if (slot < 0 || slot >= p.slots) return it;
        it.slot = slot, it.id = p.id[slot], it.count = p.count[slot], it.usable = p.usable[slot] != 0;
        if (it.id > 0) {
            if (p.icon[slot] != 0xff) it.icon = p.icon[slot], it.colour = p.colour[slot];
            if (p.tint[slot]) it.tint = p.tint[slot];
            else if (l && (size_t)it.id < l->icon.size()) it.icon = l->icon[it.id], it.colour = l->colour[it.id];
            if (l && (size_t)it.id < l->names.size()) it.name = l->names[it.id];
        }
        if (it.count <= 0 && !it.usable) it.id = 0;
        return it;
    };
    const int own = std::min(p.item_pages * kSectors, p.slots);
    for (int pg = 0; pg * kSectors < own; pg++) {  // (the items: their own places)
        Page page;
        bool any = false;
        for (int k = 0; k < kSectors; k++) {
            page.items[k] = item(pg * kSectors + k);
            any |= page.items[k].id > 0;
        }
        if (any) c.pages.push_back(page);
    }
    Page extra;  // (the rest the bar stops on, in its order)
    int n = 0;
    for (int k = 0; k < p.n_order; k++) {
        const int s = p.order[k];
        if (s < own || s == p.empty) continue;
        extra.items[n++] = item(s);
        if (n == kSectors) c.pages.push_back(extra), extra = Page(), n = 0;
    }
    if (n) c.pages.push_back(extra);
    if (c.pages.empty()) c.pages.push_back(Page());
    // (the app's colours: app_palette.h, MH4U's touch.cpp's)
    Look& L = c.look;
#ifdef ITEM_WHEEL_PALETTE
    L.plate = pal::PLATE, L.plate_lit = pal::PLATE_LIT, L.rim = pal::RIM, L.gold = pal::GOLD;
    L.ink = pal::INK, L.dim = pal::INK_DIM, L.glow = pal::GLOW;  // (1.2: the letters too, as the palette's)
#else  // (no palette: the MHGU's bronze and gold on a deep brown, touch.cpp's until 1.1)
    L.plate = IM_COL32(28, 20, 15, 255), L.plate_lit = IM_COL32(96, 40, 30, 255), L.rim = IM_COL32(112, 76, 34, 255);
    L.gold = IM_COL32(222, 186, 96, 255);
    L.ink = IM_COL32(244, 232, 200, 255), L.dim = IM_COL32(186, 166, 140, 255), L.glow = IM_COL32(255, 214, 92, 255);
#endif
}

bool refresh() {  // (the content from the hooks' last read; false: no bar now)
    Port::Hooks::WheelPouch p;
    if (!Port::Hooks::WheelPouchNow(&p) && p.serial == 0) return false;
    want_looks(p.language);
    if (p.serial != g_serial || g_built_looks != g_looks.get()) {
        g_serial = p.serial, g_built_looks = g_looks.get();
        build(p);
    }
    g_content.hint = g_state.way == item_wheel::kHeld ? (g_by_mouse ? 2 : 1) : 0;
    return true;
}

// (1.2.1) Where it opens and its size, the layout in use's (touch.cpp: the editor's preview of it, Wheel size)
void spot() { touch_item_wheel_spot(&g_state.at_x, &g_state.at_y, &g_state.size); }

void open(int way, float x, float y) {
    log_on();
    Port::Hooks::WatchWheel();
    refresh();
    spot();
    item_wheel::Place(g_state, g_w, g_h);
    item_wheel::Open(g_state, g_content, way, x * g_w, y * g_h);
    g_open = true, g_in = SDL_GetTicks(), g_out = 0, g_tap_on = false, g_gone = 0;
    if (g_log > 0)
        std::fprintf(stderr, "[Info] Item wheel: opened (%s), page %d of %d, at %.0f %.0f, size %.2f (asked %.2f)\n",
                     way == item_wheel::kDrag ? "held" : way == item_wheel::kHeld ? (g_by_mouse ? "a key" : "a controller") : "a tap",
                     g_state.page + 1, (int)g_content.pages.size(), g_state.cx, g_state.cy, g_state.k, g_state.size);
}

void close(const char* why) {
    if (!g_open) return;
    g_open = false, g_out = SDL_GetTicks(), g_tap_on = false;
    item_wheel::Close(g_state);
    if (g_log > 0) std::fprintf(stderr, "[Info] Item wheel: closed (%s)\n", why);
}

void result(const item_wheel::Result& r) {
    if (r.act == item_wheel::Result::kPick) {
        Port::Hooks::PickWheelSlot(r.slot);
        if (touch_item_wheel_use()) g_use_pending = true, g_use_base = Port::Hooks::WheelPicks(), g_use_t0 = SDL_GetTicks();
        touch_haptic_tap();
        if (g_log > 0) std::fprintf(stderr, "[Info] Item wheel: slot %d picked%s\n", r.slot, g_use_pending ? ", to be used" : "");
        close("picked");
    } else if (r.act == item_wheel::Result::kClose) {
        close("closed by the player");
    }
}

int kind_of(Uint32 type) {
    return type == SDL_EVENT_FINGER_DOWN ? item_wheel::kDown : type == SDL_EVENT_FINGER_MOTION ? item_wheel::kMove : item_wheel::kUp;
}

}  // namespace

bool item_wheel_available() {
    return touch_item_wheel_on() && Port::Hooks::WheelReady();
}

bool item_wheel_is_open() {
    return g_open;
}

void item_wheel_open_drag(SDL_FingerID finger, float x, float y) {
    if (g_open || !item_wheel_available()) return;
    if (g_closed_off && SDL_GetTicks() - g_closed_off < 300) return;  // (its button tapped to close it: no new one)
    g_drag = finger, g_by_mouse = false;
    open(item_wheel::kDrag, x, y);
    touch_haptic_tap();
}

bool item_wheel_back() {
    if (!g_open) return false;
    close("Back");
    return true;
}

bool item_wheel_event(const SDL_Event& e) {
    if (!g_open) return false;
    const float w = g_w, h = g_h;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
        if (!e.key.repeat && (e.key.scancode == SDL_SCANCODE_AC_BACK || e.key.scancode == SDL_SCANCODE_ESCAPE)) {
            close("Back");
            return true;
        }
        return false;
    case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED: {
        const SDL_FingerID id = e.tfinger.fingerID;
        const float x = e.tfinger.x * w, y = e.tfinger.y * h;
        const bool up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
        if (g_state.way == item_wheel::kDrag && id == g_drag) {
            if (e.type == SDL_EVENT_FINGER_CANCELED) {
                close("the finger taken by the system");
                return false;
            }
            result(item_wheel::Finger(kind_of(e.type), x, y, g_content, g_state));
            return !up;  // (its lift goes on to the touch controls too: the button's finger ends there, pressing nothing)
        }
        if (e.type == SDL_EVENT_FINGER_DOWN) {
            if (g_state.way == item_wheel::kDrag) {  // (another finger while one slides: only the page buttons)
                bool off = false;
                item_wheel::Finger(item_wheel::kDown, x, y, g_content, g_state, &off);
                return false;
            }
            if (g_tap_on) return false;
            bool off = false;
            const item_wheel::Result r = item_wheel::Finger(item_wheel::kDown, x, y, g_content, g_state, &off);
            if (off) {  // (off the wheel: it closes, and the finger goes on to the controls)
                close("a finger off it");
                g_closed_off = SDL_GetTicks();
                return false;
            }
            g_tap = id, g_tap_on = true;
            result(r);
            return true;
        }
        if (!g_tap_on || id != g_tap) return false;
        if (up) g_tap_on = false;
        if (e.type == SDL_EVENT_FINGER_CANCELED) return true;
        result(item_wheel::Finger(kind_of(e.type), x, y, g_content, g_state));
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION:
        if (e.motion.which == SDL_TOUCH_MOUSEID) return false;
        if (g_state.way == item_wheel::kHeld) return false;  // (held by a key: its movement comes through item_wheel_input)
        if (e.motion.state & SDL_BUTTON_LMASK) {
            int ww = 0, wh = 0;
            if (SDL_Window* win = SDL_GetWindowFromID(e.motion.windowID)) SDL_GetWindowSize(win, &ww, &wh);
            if (ww > 0 && wh > 0) result(item_wheel::Finger(item_wheel::kMove, e.motion.x / ww * w, e.motion.y / wh * h, g_content, g_state));
        }
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (e.button.which == SDL_TOUCH_MOUSEID) return false;
        const bool down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        if (e.button.button == SDL_BUTTON_RIGHT) {
            if (down) close("a right click");
            return true;
        }
        if (e.button.button != SDL_BUTTON_LEFT) return true;
        if (g_state.way != item_wheel::kHeld) return false;  // (a click is also SDL's finger: its taps come as fingers)
        if (down) result(item_wheel::Release(g_content, g_state));  // (a click while its key is held: the item pointed at)
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        if (e.wheel.y != 0) item_wheel::Turn(e.wheel.y < 0 ? 1 : -1, g_content, g_state);
        return true;
    default: return false;
    }
}

void item_wheel_input(bool held, bool mouse, std::uint32_t* buttons, float* right_x, float* right_y, float* mouse_dx,
                      float* mouse_dy) {
    const Uint64 now = SDL_GetTicks();
    log_on();
    const bool avail = item_wheel_available();
    // (the bar gone a moment - a menu of the game's, a cutscene, the quest's end -, or the settings: closed)
    if (g_open && (!avail || ui_settings_open())) {
        if (!g_gone) g_gone = now;
        if (now - g_gone > 250 || ui_settings_open()) close(avail ? "the settings" : "the item bar gone");
    } else {
        g_gone = 0;
    }
    const std::uint32_t pressed = *buttons & ~g_prev_buttons;
    g_prev_buttons = *buttons;
    if (held && !g_held_was && avail && !g_open) {
        g_by_mouse = mouse;
        open(item_wheel::kHeld, .5f, .5f);
    }
    if (g_open && g_state.way == item_wheel::kHeld) {
        if (!held) {
            result(item_wheel::Release(g_content, g_state));
        } else {
            if (g_by_mouse && (*mouse_dx != 0 || *mouse_dy != 0)) item_wheel::MouseMove(*mouse_dx, *mouse_dy, g_h, g_content, g_state);
            const float x = *right_x, y = -*right_y, len = std::min(1.f, std::hypot(x, y));
            item_wheel::Point(x, y, len, g_content, g_state);
            *right_x = *right_y = 0;  // (the stick and the mouse point: the camera stays)
            *mouse_dx = *mouse_dy = 0;
        }
    }
    if (g_open) {
        Port::Hooks::WatchWheel();
        if (pressed & (mh4n::kPadL | mh4n::kPadLeft)) item_wheel::Turn(-1, g_content, g_state);
        if (pressed & (mh4n::kPadR | mh4n::kPadRight)) item_wheel::Turn(1, g_content, g_state);
        if (pressed & mh4n::kPadB) close("B");
        *buttons &= ~(mh4n::kPadL | mh4n::kPadR | mh4n::kPadLeft | mh4n::kPadRight | mh4n::kPadB);
    }
    g_held_was = held;
    // the item picked used: Y once the bar has it (a moment at most), as a tap on the bar uses it
    if (g_use_pending) {
        if (Port::Hooks::WheelPicks() != g_use_base) g_use_pending = false, g_use_until = now + 110;
        else if ((Sint64)(now - g_use_t0) > 900) g_use_pending = false;  // (signed: a held key's pick starts after `now`)
    }
    if (now < g_use_until) *buttons |= mh4n::kPadY;
}

void item_wheel_frame(int w, int h, const SDL_FRect& top) {
    if (w <= 0 || h <= 0) return;
    // (centred on the top screen, the game's main picture, when it shows; else on the window)
    const bool on_top = top.w > 0 && top.h > 0;
    g_state.ax = on_top ? top.x : 0, g_state.ay = on_top ? top.y : 0;
    g_state.aw = on_top ? top.w : 0, g_state.ah = on_top ? top.h : 0;
    spot();
    const Uint64 now = SDL_GetTicks();
    g_w = (float)w, g_h = (float)h;
    if (g_open) {
        Port::Hooks::WatchWheel();
        refresh();
    } else if (!g_looks && item_wheel_available()) {  // (the looks read before it first opens: one read for the language)
        Port::Hooks::WatchWheel();
        Port::Hooks::WheelPouch p;
        if (Port::Hooks::WheelPouchNow(&p)) want_looks(p.language);
    }
    float a;
    if (g_open) a = ease((now - g_in) / ANIM_MS);
    else if (g_out && now - g_out < (Uint64)ANIM_MS) a = 1 - ease((now - g_out) / ANIM_MS);
    else a = 0;
    if (a <= 0) return;
    item_wheel::Draw(ImGui::GetForegroundDrawList(), (float)w, (float)h, a, g_content, g_state);
}
