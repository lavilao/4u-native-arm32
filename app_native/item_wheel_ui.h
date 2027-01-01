// The item wheel (1.2, the suggestion "a radial menu for items, as in Wilds"): in a quest, the hunter's Item Pouch as a
// ring of eight places over the game, page by page as the pouch keeps them (item_wheel_panel.h, the MHGU port's the
// same); picking one puts it on the game's item bar, as turning the bar to it would (mh4n's Port::Hooks::PickWheelSlot
// writes the selected slot past the bar's own checks), and with Use the item picked it is also used then (Y, as a tap
// on the bar). Off unless Buttons on the screen's Item wheel is on. Opened by:
// - its button on the screen (touch.cpp's "item_wheel"): held and slid to an item, let go picks it; a tap leaves it open
//   for a tap on an item; and a long press on the item bar does the same as holding the button;
// - a key held ([Keybinds] ItemWheelKey) or a controller's button ([Controls] ItemWheelPad): the mouse or the right stick
//   points, letting go picks; the page turns with the mouse's wheel or L / R, B or Esc closes it.
// It opens where the layout in use has it and at its size (1.2.1: touch.h touch_item_wheel_spot; the layout editor's
// preview of it, Buttons on the screen's Wheel size), on the top screen, kept inside it.
// The game's icons and names come from the player's RomFS (mh4n's platform/weapon_names.h Looks). Everything here runs on
// the app's main thread.
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>

// On, and the hunter's item bar is there now (its button shows)
bool item_wheel_available();
bool item_wheel_is_open();
// Its button or the item bar: a finger held there (x, y: fractions of the window), slid to an item and let go
void item_wheel_open_drag(SDL_FingerID finger, float x, float y);
// Android's Back, Esc: closes it (true when it was open)
bool item_wheel_back();
// While open: the fingers, the mouse, Esc; true when it took the event (a finger that lands off it closes it and is the
// controls' then: false)
bool item_wheel_event(const SDL_Event& e);
// Each input turn (controls_input): `held` its key or controller button down (`mouse`: by a key, the mouse points), the
// game's buttons (mh4n::kPad* bits) and the right stick (y up) and the mouse's movement for the camera: what the wheel
// takes is left out (the stick and the mouse while they point, L, R, B and the d-pad's sides while it is open), and the
// item picked is used (Y) with the option on
void item_wheel_input(bool held, bool mouse, std::uint32_t* buttons, float* right_x, float* right_y, float* mouse_dx,
                      float* mouse_dy);
// Draws it (ui_frame, in ImGui's frame), over the touch controls
void item_wheel_frame(int w, int h, const SDL_FRect& top);
