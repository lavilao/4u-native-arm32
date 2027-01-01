// Touch controls for phones in the Monster Hunter style (touch.cpp, from the MHGU port's runtime/touch.cpp): a fixed
// stick on the left, the camera turned by dragging anywhere else, and the 3DS's buttons round the right thumb.
// Everything here runs on the app's main thread (ui.cpp calls it from ui_event and ui_frame).
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <string>

#include "ui.h"

// Once, after ImGui's context exists: the layout file (<data_dir>/touch_layout.txt) is read on the first event or frame.
void touch_init(SDL_Renderer* renderer, const std::string& data_dir);
// A finger event: true when it is the controls' (a finger on the touch screen's corner never is: the game's).
bool touch_event(const SDL_Event& e, const UiScreens& screens);
// Each frame, inside ImGui's frame: works out this frame's input (added to `out`) and draws the controls on the
// background draw list, in ImGui's display units (`width`, `height`: the window's pixels, as the fingers are).
void touch_frame(int width, int height, const UiScreens& screens, bool controller, UiInput& out);
// Every finger gone (the app went to the background: their ups will not come).
void touch_reset();
// (1.2) Buttons on the screen's Item wheel and Use the item picked on the wheel (item_wheel_ui.h)
bool touch_item_wheel_on();
bool touch_item_wheel_use();
// (1.2.1) Where the item wheel opens and its size, the layout in use's (the editor's stand-in of it, Buttons on the screen's
// Wheel size): item_wheel_panel.h State's at_x, at_y (-1 its usual place) and size
void touch_item_wheel_spot(float *x, float *y, float *size);
// The touch controls' vibration for a pressed control (town.cpp's plates too)
void touch_haptic_tap();
// What android_main.cpp knows of the game (ui_set_game_state). (The game's frame counter, for how long a quick tap is
// held, touch.cpp reads itself: a screen sink of its own on the display, registered as a boot step.)
void touch_set_game_state(const UiGameState& state);
// A controller's button for the touch controls (the right stick click: the lock-on); true when it took it.
bool touch_pad_button(const SDL_Event& e);
// A key's or the mouse's for the touch controls (controls.cpp, [Keybinds]): the right stick's click as the lock-on, and a
// step of the item bar (-1 the item on the left, 1 the one on the right; the mouse's wheel by default), as a swipe on it
void touch_lock_key();
void touch_item_key(int dir);
// A mouse's left click at click_ns (its event's timestamp) whose finger (SDL makes one of each left click, just before it)
// landed on the game's picture: no touch control there, not the touch screen's corner. Once a click: it forgets it
bool touch_mouse_click_on_picture(Uint64 click_ns);
// The touch screen's corner: wanted shown or not (one choice while the touch controls show, another while they hide).
bool touch_bottom_wanted();
// the touch controls are on the screen (or the settings button alone): the chat's button shows with them (chat_app.cpp)
bool touch_controls_shown();
// (1.0.2) a menu of the game's is open (the touch controls' menu layout): the chat window afloat hides meanwhile, and the
// chat's lines beside its button go (settings_panel.cpp, chat_app.cpp)
bool touch_game_menu();
void touch_toggle_bottom();
// Whether the touch screen's corner starts shown (the single-screen mod puts the game's touch menus on the top
// screen: the corner starts hidden, and the touch-screen button still brings it back).
void touch_set_bottom_default(bool shown);
// The game's touch-screen menus are drawn on the top screen (single-screen mode or a code mod's): while one is open, the
// settings button at its usual place goes to the screen's bottom-left corner when its column is over the picture, and
// the controls over the menu are drawn faint (they work as ever; nothing moves).
void touch_set_one_screen(bool on);
// (1.2.1: "wheel_size", 0.50 .. 1.20, and "wheel_x", "wheel_y", where the item wheel opens: 0 .. 1 across and down the top
// screen's picture, the usual place read as where it is now; the layout in use's, saved in its profile too)
// The controls' settings (the settings panel's Controls tab), by their keys in touch_layout.txt: "controls" (auto, on,
// off), "opacity" (0.20 .. 1.00), "camera_speed" (0.20 .. 5.00), "camera_smooth" (the drag's turn smoothed: 0 off .. 1,
// 1.0.1), "attack_style" (0 the pill, 1 two buttons, 2 the corner
// band) and "show_<button>" (1 shown, 0 hidden: show_attacks, show_dodge, ...). Empty for a key that isn't one.
std::string touch_setting(const std::string& key);
// Sets one at once and saves touch_layout.txt (a value out of its range is brought into it).
void touch_set_setting(const std::string& key, const std::string& value);
// The game's buttons combined button k (0..5, "combo<k+1>") presses, as mh4n::kPad* bits with ZL 1 << 14 and ZR 1 << 15
// (controls.cpp's): 0 none. A controller's button presses them too ([Controls] Combo<n>Pad, controls.h).
std::uint32_t touch_combo_buttons(int k);
// Opens the layout editor (the settings panel's Customize the layout; a long press on the settings button does too).
void touch_edit_begin();
#ifndef __ANDROID__
// (the PC) The editor with the mouse: the wheel over a control or a part that has a size (or else the one picked) sizes
// it, 5 % a notch (x, y: the window's pixels); Esc cancels it (a window over it, the profiles' or the pictures', closes
// first). True when it was the editor's
bool touch_edit_wheel(float x, float y, int notches);
bool touch_edit_escape();
// A finger of a real touch screen (not the mouse's) has touched it: the touch controls show at Auto from then on, and the
// settings button with them
bool touch_screen_touched();
#endif
// The control profiles from the settings menu (settings_panel.cpp, its Control profiles page): the profile in use (1 to
// 10); what slot n holds (-1 nothing, 0 the port's own layout, 1 an emulator-style one); and, at once, the layout in use
// (its HUD's parts in mh4u.ini) and its files written as the layout editor's Save does: slot n's layout in use, the layout
// in use saved into slot n (it is that profile from then on), a new layout of a kind in slot n and in use, slot n emptied
// (not the one in use). false: it couldn't be (no such file, the save folder not reached, the editor open). The MHGU
// port's the same
int touch_profile_active();
// (1.0.2) With an emulator-style layout in use: a Buttons on the screen row's (its show_<key> key) button of that layout
// shown (1) or hidden (0), its editor's Hide; -1 another layout, or a row with no button there. And shown or hidden so
int touch_emu_shown(const std::string &key);
void touch_emu_show(const std::string &key, bool on);
int touch_profile_kind(int n);
// (1.1, A10) A profile's name, the player's: "" none; and named so at once, its file written (false: the editor open, an
// empty slot, the file not written). The MHGU port's the same
std::string touch_profile_name(int n);
bool touch_profile_set_name(int n, const std::string &name);
bool touch_profile_use(int n);
bool touch_profile_store(int n);
bool touch_profile_new(int n, int kind);
bool touch_profile_clear(int n);
// (1.0.2, S3) A control profile in a .zip and back (the settings' profile page: Export, Import), as the MHGU port's. The
// .zip's name for slot n (MH4U_profile_<n>_<date>.zip); slot n written into the .zip `path`; a .zip made so put into
// slot n (it is the layout in use when n is), its pictures into the images folder: IMPORT_*. The .zip made in the app's
// folder for its screen (ProfileZipActivity) to copy out (profile_export/), and the one that screen copies in
// (profile_import.zip) taken for slot n once it is there (touch_profile_import_poll, the settings' page each frame).
// What the last one did, for the page (true: something new, into out)
enum { IMPORT_OK, IMPORT_NOT_ZIP, IMPORT_NOT_PROFILE, IMPORT_ESCAPES, IMPORT_FAILED };
std::string touch_profile_zip_name(int n);
bool touch_profile_export(int n, const std::string &path);
int touch_profile_import(int n, const std::string &path);
bool touch_profile_export_app(int n);
void touch_profile_import_wait(int n);
void touch_profile_import_poll();
bool touch_profile_said(std::string *out);
// (1.2) Control profiles of the other ports (MHGU, MHXX, MH4U, MH3U) on this device (profile_port.h: the copies each one
// keeps in Documents/<PORT>/profiles, the .zip files their Export made, khorne-ports' of 1.1): looked for again, how many;
// one's line ("MHGU · Profile 2 · Bow") and folder; one imported into slot n, converted, its pictures too (IMPORT_*). A
// .zip of another port's chosen with Import is converted as well. What had no equivalent here, touch_profile_said
int touch_profile_find();
std::string touch_profile_found_title(int i);
std::string touch_profile_found_where(int i);
int touch_profile_import_found(int n, int i);
