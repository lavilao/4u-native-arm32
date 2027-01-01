// The vignette (v11, B6: the suggestion "Vignette and blurred edges in Colour", the vignette only): the top screen's
// corners and edges a little darker, as a camera's lens, [Colour] Vignette = 0..100 in mh4u-app.ini (the menu's Graphics &
// Audio > Colour, 0 as it comes: off, nothing drawn). A grid of black triangles whose alpha grows from the middle of the
// screen out to its corners (vignette_alpha), drawn over the game's top screen right after it reaches the window and
// before anything else (the touch screen, the touch controls, this app's menus and notices stay as they are). The game
// draws its HUD into the same picture, so the HUD's corners darken with it. The MHGU port has the same rule (its
// runtime's vignette.h). Main thread only (SDL's renderer's).
#pragma once

#include <SDL3/SDL.h>

inline constexpr int kVignetteMax = 100;
// The strength from now on (the settings panel's draft while it is open, the saved value otherwise), 0..kVignetteMax
void vignette_set(int strength);
int vignette_get();
// The darkening's alpha (0..1) at a point of the screen, `x` and `y` 0..1 across it, for a strength and the screen's
// width over its height: 0 in an oval round the middle, rising smoothly to strength x 0.8 at the corners
float vignette_alpha(float x, float y, int strength, float aspect);
// Over the top screen where the window shows it (`dst`); nothing with the strength at 0
void vignette_draw(SDL_Renderer* renderer, const SDL_FRect& dst);
