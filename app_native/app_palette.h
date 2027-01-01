// The MH4U app's colours, all in one place: dusk violet and gold, as the app's icon (res/mipmap-*/ic_launcher*, from
// tools_dev/make_icon_mh4u.py: a violet field, #10071a at its corners to #5c367c at its heart, a round gold shield,
// #e2b65c, its night-violet face #221232 with two gold peaks and their snowcaps in it). The settings menu, the touch
// controls and their editor, the chat, the FPS counter, the notices, the town's and the weapon tree's panels, the item
// wheel, the on-screen keyboard, the hunt bars, the PC's own screens: night-violet plates with a dusk-lilac rim and the
// icon's gold, the picked row lit violet (bright on the left, deep on the right) with the gold glow, the windows' frame an
// amethyst line with a pale snow-lilac one inside it (until 1.1: the MHGU's wine, bronze and cream, and red and green
// rules). Text is a snow white: 15:1 on a window, 7:1 or more on the picked row. What only says something stays as it
// was everywhere: on / online green, a warning's coral, an unread mark's red, the game's elements, rarities and
// sharpness, a chat channel's or a name's colour, and a player's own button pictures. The menu's Gold and Blue themes
// are the player's own picks and keep their colours.
// (The names are the MH3U's and MHXX's, so every file reads the same in the ports: SEA, TIDE, FOAM. Java has the same
// values: android/.../Look.java; and res/values/colors.xml. tools_dev/check_palette.py checks both, and the contrasts.)
#pragma once
#include "imgui.h"

namespace pal {
// c with its alpha set to a (0..255): pal::alpha(pal::PANEL, 230)
constexpr ImU32 alpha(ImU32 c, int a) { return (c & ~IM_COL32_A_MASK) | ((ImU32)a << IM_COL32_A_SHIFT); }
// its parts, for SDL's own drawing: SDL_SetRenderDrawColor(r, pal::red(c), pal::green(c), pal::blue(c), 255)
constexpr unsigned char red(ImU32 c) { return (unsigned char)((c >> IM_COL32_R_SHIFT) & 0xff); }
constexpr unsigned char green(ImU32 c) { return (unsigned char)((c >> IM_COL32_G_SHIFT) & 0xff); }
constexpr unsigned char blue(ImU32 c) { return (unsigned char)((c >> IM_COL32_B_SHIFT) & 0xff); }

// ---- the icon's own
constexpr ImU32 ABYSS = IM_COL32(16, 7, 26, 255);     // #10071a (its corners)
constexpr ImU32 SEA = IM_COL32(57, 32, 79, 255);      // #39204f (between)
constexpr ImU32 TIDE = IM_COL32(92, 54, 124, 255);    // #5c367c (its heart; the PC launcher's header band)
constexpr ImU32 GOLD = IM_COL32(226, 182, 92, 255);   // #e2b65c (the shield and the peaks): rules, rims' inner rings, titles, studs

// ---- windows: the menu, its pop-ups and notices, the counters, the town's, the keyboard's, the PC's screens
constexpr ImU32 PANEL = IM_COL32(34, 18, 50, 255);    // #221232 a window (the shield's night-violet face)
constexpr ImU32 BAND = IM_COL32(54, 30, 80, 255);     // #361e50 its header band; the keyboard's main keys
constexpr ImU32 POPUP = IM_COL32(41, 22, 60, 255);    // #29163c a pop-up over a window
constexpr ImU32 HELP = IM_COL32(46, 26, 68, 255);     // #2e1a44 a row's help, opened under it
constexpr ImU32 DIVIDER = IM_COL32(82, 64, 106, 255); // #52406a the lines between a list's rows
constexpr ImU32 RULE_OUT = IM_COL32(140, 80, 200, 255);   // #8c50c8 a window's frame: its outer line, amethyst (MHGU: red)
constexpr ImU32 RULE_IN = IM_COL32(220, 204, 248, 255);   // #dcccf8 and the thin one inside it, the snow (MHGU: green)

// ---- plates: the touch controls, the menu's buttons, the editor's tags
constexpr ImU32 PLATE = IM_COL32(20, 10, 31, 255);      // #140a1f a control's face
constexpr ImU32 PLATE_LIT = IM_COL32(84, 46, 128, 255); // #542e80 held, pressed
constexpr ImU32 RIM = IM_COL32(120, 90, 160, 255);      // #785aa0 its rim (dusk lilac; MHGU: bronze)
constexpr ImU32 FACE = IM_COL32(42, 22, 64, 255);       // #2a1640 the menu pad's keys, a d-pad's arms
constexpr ImU32 FACE_LIT = IM_COL32(100, 56, 152, 255); // #643898 pressed; both of a diagonal's
constexpr ImU32 WELL = IM_COL32(12, 5, 19, 255);        // #0c0513 a dark well: a field to type in, a letter's disc, a switch off
constexpr ImU32 BUTTON = IM_COL32(60, 32, 92, 255);     // #3c205c a big button on a window (the PC's screens; Java's BUTTON)
constexpr ImU32 BUTTON_LIT = IM_COL32(90, 50, 136, 255);   // #5a3288 under the mouse, the main one

// ---- the picked row, as the game's cursor: lit violet, bright (left) to deep (right), a gold glow round it
constexpr ImU32 BAR_HI = IM_COL32(114, 64, 172, 255);   // #7240ac
constexpr ImU32 BAR_MID = IM_COL32(86, 46, 134, 255);   // #562e86
constexpr ImU32 BAR_LO = IM_COL32(56, 28, 90, 255);     // #381c5a
constexpr ImU32 GLOW = IM_COL32(255, 214, 110, 255);    // #ffd66e the picked one's edge and mark, a held control's ring
constexpr ImU32 FOAM = IM_COL32(238, 228, 252, 255);    // #eee4fc a pressed row's wash (faint), a lit tile's edge (snow)
constexpr ImU32 SWITCH_ON = IM_COL32(126, 72, 190, 255);  // #7e48be a switch's slot when on (its stud lights GLOW)
constexpr ImU32 KNOB_OFF = IM_COL32(136, 122, 156, 255);  // #887a9c its stud when off

// ---- letters (snow white)
constexpr ImU32 INK = IM_COL32(240, 234, 248, 255);     // #f0eaf8 text (MHGU: cream)
constexpr ImU32 INK_LIT = IM_COL32(252, 250, 255, 255); // #fcfaff on the picked row
constexpr ImU32 INK_DIM = IM_COL32(192, 178, 214, 255); // #c0b2d6 a second line, a value, a note
constexpr ImU32 INK_FAINT = IM_COL32(146, 130, 170, 255);  // #9282aa
constexpr ImU32 INK_OFF = IM_COL32(126, 112, 148, 255); // #7e7094 greyed: does nothing now
constexpr ImU32 SILHOUETTE = IM_COL32(76, 62, 96, 255); // #4c3e60 the weapon tree's "?" icons

// ---- what says something (as the MHGU's and the other ports': they read the same on any colour)
constexpr ImU32 WARN = IM_COL32(255, 110, 84, 255);     // #ff6e54 a warning, an error (coral)
constexpr ImU32 WARN_SOFT = IM_COL32(255, 150, 120, 255);  // #ff9678
constexpr ImU32 GOOD = IM_COL32(132, 204, 96, 255);     // fine (the FPS counter)
constexpr ImU32 BAD = IM_COL32(236, 84, 64, 255);       // not fine
constexpr ImU32 ONLINE = IM_COL32(132, 206, 98, 255);   // online, in a room, done
constexpr ImU32 BADGE = IM_COL32(176, 34, 30, 255);     // an unread count's disc
}  // namespace pal
