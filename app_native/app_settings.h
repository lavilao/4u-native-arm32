// The app's own options (mh4u-app.ini in the app's data folder, the external files folder by default): the things the
// app decides and the game's mh4u.ini doesn't hold (game_options.h has those). The settings panel writes them;
// android_main.cpp and ui.cpp read them. An INI file of [Sections] and `Key = value` lines; its comments, its order and
// the keys this build doesn't know stay as they are when it is written again.
//
//   [Graphics]  RenderScale = 200|150|125|100|75|50|33|0 (the 3D resolution, as MHGU's: a percent of the phone's own, 0 the
//               3DS's; above 100 supersampling, kRenderScaleMax;
//               render_scale_times makes it the runtime's --scale; next start)
//               LowEnd = off|on|toaster (the preset's choice, as the panel last set it), FpsCounter = on|off,
//               Shadows = on|off (at once: app_live.h), AdrenoFix = auto|off (first_run.h adreno_fix_applies; next start),
//               Renderer = vulkan|gles (the renderer's driver: the phone's Vulkan, or the alternative OpenGL ES path,
//               gpu/gles; android_main.cpp picks gles-display for gles; next start), FastTopScreen = on|off
//               (off as it comes; at once: shared_screens.h shared_screens_set_fast_top)
//   [Audio]     Volume = 0..100, Reverb = on|off (at once: app_live.h)
//   [Display]   Layout = overlay|stacked|side, Corner = bottom-right|bottom-left|top-right|top-left,
//               Size = 20..60 (% of the window's height), Opacity = 30..100, TouchScreen = shown|hidden
//   [Controls]  Haptics = on|off (a short vibration for a pressed touch control)
//   [Interface] Language = auto|en|es (auto: the phone's), Theme = hunter|gold|blue, Scale = 50..200 (the menu's size, %),
//               PauseInBackground = on|off (the game stops while the app is away; off: it goes on, a room's hunt too),
//               PauseInMenu = on|off (the game waits while the settings are open, playing alone: android_main.cpp),
//               Updates = on|off (the start looks for a newer release once a day: Notices.java)
//   [Network]   Nickname (the room's), Address = host[:port] (the room to join; empty: none), Password,
//               HostPort = 1..65535 (24872), Slots = 2..16 (a room hosted on the phone), Lobby (a lobby's address;
//               empty: the default, a community lobby: settings_panel.cpp DEFAULT_LOBBY; Off: none), Notices = on|off
//               (the room's lines over the game), OnlineNoticeShown = 1 (the notice about playing online was let go),
//               RecentLobby1..24 (the lobbies typed and saved, the last first: the Lobby row's list, as MHGU's
//               RecentServer1..), OlderLobbyListed = 1 (the lobby typed in an older version went into that list, once,
//               at this version's first start: settings_panel.cpp list_older_lobby)
//
// Any thread (one lock); the file is read the first time it is asked for, and again by app_settings_reload().
#pragma once
#include <string>

// The folder of mh4u-app.ini (android_main.cpp: the external files folder, the one launch.txt is in). Without it, the
// app's external files folder (SDL_GetAndroidExternalStoragePath). Reads the file.
void app_settings_init(const std::string& data_dir);
std::string app_settings_path();
// Reads the file again (after something else wrote it).
void app_settings_reload();

// A value: the file's (sections and keys in any case), else `fallback`.
std::string app_setting(const char* section, const char* key, const std::string& fallback = "");
int app_setting_int(const char* section, const char* key, int fallback);
// on / 1 / true / yes / shown -> true; off / 0 / false / no / hidden -> false; anything else: `fallback`.
bool app_setting_bool(const char* section, const char* key, bool fallback);

// Sets a value in memory (app_settings_save writes it): under its section, where it was, else at the section's end.
void app_setting_set(const char* section, const char* key, const std::string& value);
// Takes a key out (each line of it), in memory too; nothing when the file doesn't have it.
void app_setting_remove(const char* section, const char* key);
void app_setting_set_int(const char* section, const char* key, int value);
// Writes the file (a temporary file renamed over it). False, with *error, when it can't.
bool app_settings_save(std::string* error = nullptr);
// Goes up by one each time the file is saved: a reader that keeps the number knows when to read the options again.
unsigned app_settings_version();

// The 3D resolution. The renderer draws at whole multiples of the 3DS's top screen (400x240, `--scale N`); the player
// picks a percent of the phone's own resolution, as in MHGU. The top screen shows at most as tall as the window and,
// on a screen narrower than 5:3, as wide: at 100 % the multiple that is at least that many lines (720 lines: 3x;
// 1080: 5x; 1440: 6x), below it the nearest one, and 0 is the 3DS's (1x). The window's size (landscape or not) is
// android_main's, given once to app_set_window_size.
inline constexpr int kRenderScaleDefault = 100;
// v11 (B7, as the MHGU port's RENDER_SCALE_MAX): above 100 % the picture is drawn bigger than the screen and scaled down to
// it (supersampling: smoother edges, the GPU's work and memory up to 4 times 100 %'s), at the player's own risk; never more
// than the renderer's 10x (render_scale_times) nor what the GPU can draw (gpu_scale_limit)
inline constexpr int kRenderScaleMax = 200;
void app_set_window_size(int w, int h);
int render_scale_times(int percent);
// What the renderer draws a 3D resolution at, the Adreno fix's floor taken in (first_run.h; `adreno_fix`: AdrenoFix is
// auto), and no more than the GPU can draw (first_run.h gpu_scale_limit). The dither's default follows it: the game's
// grid over a picture above 1x
int render_scale_used(int percent, bool adreno_fix);
// AdrenoFix as mh4u-app.ini has it: auto (true) unless "off"
bool app_adreno_fix();

// (v11, B8: the suggestion "Extended heat limits"; 1.2: No limit) the heat limit, in heat_limit.txt beside mh4u-app.ini
// ("high", "none"; anything else or no file: normal), a file of its own because the app's Java side writes it too (the
// builder's screen) and reads it (BuilderService's heat rule: HeatLimit.java). High, for a device with a fan: the game
// keeps the frames before the heat (perf_hint.h perf_hint_set_heat_limit) and the phone build allows more heat. None (No
// limit, the player's own risk): the game eases off for no heat of ours and the phone build neither slows down nor pauses
// for it; Android's and the maker's own slowing down stays. Normal as the app comes
enum { HEAT_NORMAL = 0, HEAT_HIGH = 1, HEAT_NONE = 2 };
int app_heat_limit();
bool app_heat_limit_store(int level);  // false when it can't be written

// Low-end mode, as MHGU's ([Graphics] LowEnd; the settings' preset, and a weak phone's first start, first_run.h). On: frames
// before looks: low_end_fps() (60, or 30 on a phone without a fast core), the 3D resolution at most kLowEndScale %, the
// game's screen filters and anti-aliasing and the shadows off. Toaster: the battery and the heat before everything: a
// steady kToasterFps, the 3DS's resolution, and the reverb off too. (An even 30: the performance hints' target at 70 % of
// the period, perf_hint.c, and the buffers' times on the vsync grid, present_pacing.) Each option can be changed again afterwards.
// Brick (1.0.1.1): Toaster's, and while LowEnd says brick, the renderer's 3D textures at a sixteenth of their size sampled
// nearest and the top screen's pixels sharp (app_live_ps1, shared_screens_set_ps1).
enum { LOW_END_OFF, LOW_END_ON, LOW_END_TOASTER, LOW_END_BRICK };
inline constexpr int kLowEndScale = 33, kToasterScale = 0;  // (33 %: 1x on a 720-line screen)
inline constexpr int kLowEndFpsFast = 60, kLowEndFpsSlow = 30, kToasterFps = 30;
// Low-end mode's frame rate on this phone: 60 where it has a fast core (Cortex-A75 class or newer: the game and the
// renderer each keep one busy; a Moto g06 runs 58-59 FPS at 1x in a hunt), 30 where every core is a small one (Cortex-A53,
// A55 and their kind: first_run_fast_cores)
int low_end_fps();

inline constexpr const char* kLowEndFilters[] = {"bloom", "motion_blur", "depth_of_field", "radial_blur", "haze"};
// LowEnd's text (off|on|toaster|brick, and the switch's 0/1/true/false of older files) as LOW_END_*
int app_low_end_level(const std::string& text);

// [Colour] Vignette = 0..100 (v11: the top screen's corners darker, vignette.h; 0 off as it comes, not in the presets).
// [Graphics] Upscale = smooth|fsr1|sgsr (fsr1.h; the PC's sharp and nearest too), Fsr1Sharpness = 0..100 (either's).
// [Colour] Hue (-180..180), Temperature, Tint, Brightness, Contrast, Saturation, Gamma (-100..100): the colour filter
// (colour_filter.h, shared_screens.cpp), each 0 when the file doesn't have it. Graphics & Audio > Colour writes them.
struct ColourAdjust;
void app_colour(ColourAdjust* out);
// [Colour] Preset1..3 (1.0.2, S13: abelhk96's 4u-native #68): a colour kept to go back to, as the MHGU port's ini has it,
// "hue,temperature,tint,brightness,contrast,saturation,gamma" (signed whole numbers in that order; no HDR); missing or
// empty: an empty slot. A number out of its range is clamped; a text that isn't seven numbers is an empty slot, said once
// in the log. The Colour page writes them at once, as the control profiles (not with the menu's Save).
inline constexpr int kColourPresets = 3;
bool app_colour_preset(int n, ColourAdjust* out);  // n 1..3; false: empty
// Keeps `a` in preset n (nullptr: empties it) and writes the file; false when it can't be written
bool app_colour_preset_store(int n, const ColourAdjust* a);
