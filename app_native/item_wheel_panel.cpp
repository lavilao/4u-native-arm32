// The item wheel's panel (item_wheel_panel.h). The same file in every port.
#include "item_wheel_panel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "imgui_internal.h"  // (ImTextureData, RegisterUserTexture)

namespace item_wheel {

namespace {

const float PI = 3.14159265f;

ImU32 Alpha(ImU32 c, float a) {
    const float al = ((c >> IM_COL32_A_SHIFT) & 0xff) * a;
    return (c & ~IM_COL32_A_MASK) | ((ImU32)std::clamp(al, 0.f, 255.f) << IM_COL32_A_SHIFT);
}

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    auto ch = [&](int sh) {
        const float x = ((a >> sh) & 0xff) * (1 - t) + ((b >> sh) & 0xff) * t;
        return (ImU32)std::clamp(x, 0.f, 255.f) << sh;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}

// a place's middle direction (0 up, clockwise), radians from the x axis (y down)
float Direction(int k) { return -PI * .5f + k * (PI * .25f); }

// the place a direction (y down) points at
int PlaceOf(float dx, float dy) {
    float a = atan2f(dy, dx) + PI * .5f;  // (0 up)
    if (a < 0) a += 2 * PI;
    return (int)floorf(a / (PI * .25f) + .5f) % kSectors;
}

const Item* ItemAt(const Content& c, const State& s, int k) {
    if (c.pages.empty() || k < 0 || k >= kSectors) return nullptr;
    const int p = std::clamp(s.page, 0, (int)c.pages.size() - 1);
    return &c.pages[p].items[k];
}

bool Pickable(const Item* it) { return it && it->slot >= 0 && it->id > 0 && it->usable; }

// (1.2.1) How far it reaches from its middle, in the picture's height at size 1: across (the page buttons' outer
// edge), up (the gold ring and the mark of the item on the bar), down (the plate under it and the line under that); and
// the margin it keeps from the picture's edges (the picture's height)
const float kReachX = .335f + .095f + .052f, kReachUp = .335f + .012f, kReachDown = .335f + .13f, kMargin = .012f;

// The picture it goes in (State's area, else the window)
void Area(const State& s, float w, float h, float* x0, float* y0, float* W, float* H) {
    const bool area = s.aw > 0 && s.ah > 0;
    *x0 = area ? s.ax : 0, *y0 = area ? s.ay : 0, *W = area ? s.aw : w, *H = area ? s.ah : h;
}
// (1.2.1) The size it has in that picture (the player's, as large as fits whole) and the room its middle has there
float Room(const State& s, float W, float H, float x0, float y0, float* lx, float* hx, float* ly, float* hy) {
    const float m = H * kMargin;
    float k = std::clamp(s.size > 0 ? s.size : 1.f, kSizeMin, kSizeMax);
    k = std::min(k, std::max(.1f, (H - 2 * m) / (H * (kReachUp + kReachDown))));
    k = std::min(k, std::max(.1f, (W - 2 * m) / (H * 2 * kReachX)));
    *lx = x0 + m + H * kReachX * k, *hx = x0 + W - m - H * kReachX * k;
    *ly = y0 + m + H * kReachUp * k, *hy = y0 + H - m - H * kReachDown * k;
    return k;
}
// (1.2.1) A plate's middle across, `pw` wide: under the ring, moved in as far as it must to stay inside the picture
float PlateX(const State& s, float pw) {
    const float x0 = s.aw > 0 && s.ah > 0 ? s.ax : 0, W = s.aw > 0 && s.ah > 0 ? s.aw : s.w;
    const float m = (s.aw > 0 && s.ah > 0 ? s.ah : s.h) * kMargin;
    const float lo = x0 + m + pw * .5f, hi = x0 + W - m - pw * .5f;
    return lo < hi ? std::clamp(s.cx, lo, hi) : x0 + W * .5f;
}

// The ring's plate, its lines and rims (Draw's, Preview's): `u` the picture's height at its size, `e` its opacity;
// `between` drawn over the plate, under the lines (Draw's lit places)
template <typename F>
void Ring(ImDrawList* dl, ImVec2 C, float R, float r, float u, const Look& L, float e, F between) {
    const float mid = (R + r) * .5f, band = R - r;
    dl->PathArcTo(C, mid, 0, 2 * PI, 96);
    dl->PathStroke(Alpha(L.plate, .94f * e), band, ImDrawFlags_Closed);
    between();
    for (int k = 0; k < kSectors; k++) {
        const float d = Direction(k) + PI / 8;
        dl->AddLine(ImVec2(C.x + cosf(d) * (r + u * .006f), C.y + sinf(d) * (r + u * .006f)),
                    ImVec2(C.x + cosf(d) * (R - u * .008f), C.y + sinf(d) * (R - u * .008f)), Alpha(L.rim, .8f * e),
                    std::max(1.f, u * .0028f));
    }
    dl->AddCircle(C, R, Alpha(L.gold, e), 96, std::max(1.5f, u * .0045f));
    dl->AddCircle(C, R - u * .011f, Alpha(L.rim, .75f * e), 96, std::max(1.f, u * .0022f));
    dl->AddCircleFilled(C, r - u * .004f, Alpha(Mix(L.plate, IM_COL32(0, 0, 0, 255), .35f), .96f * e), 64);
    dl->AddCircle(C, r, Alpha(L.rim, e), 64, std::max(1.f, u * .0035f));
    dl->AddCircle(C, r - u * .009f, Alpha(L.gold, .55f * e), 64, std::max(1.f, u * .0018f));
}

// A page button, either side of the ring (dir -1 the left one)
void PageButton(ImDrawList* dl, const State& s, int dir, float u, const Look& L, float e) {
    const ImVec2 b(s.cx + dir * s.side, s.cy);
    dl->AddCircleFilled(b, s.btn_r, Alpha(L.plate, .94f * e), 32);
    dl->AddCircle(b, s.btn_r, Alpha(L.gold, e), 32, std::max(1.f, u * .0035f));
    const float q = s.btn_r * .42f;
    dl->AddTriangleFilled(ImVec2(b.x + dir * q, b.y), ImVec2(b.x - dir * q * .6f, b.y - q), ImVec2(b.x - dir * q * .6f, b.y + q),
                          Alpha(L.ink, e));
}

// ---- the game's icons as a texture (grey: tinted as they are drawn)
ImTextureData* g_tex = nullptr;
std::uint32_t g_tex_serial = 0;

ImTextureData* Texture(const Icons* ic) {
    if (!ic || ic->rgba.empty() || ic->cell <= 0 || ic->columns <= 0 || ic->rows <= 0) return nullptr;
    if (g_tex && g_tex_serial == ic->serial) return g_tex;
    const int w = ic->cell * ic->columns, h = ic->cell * ic->rows;
    if ((size_t)w * h * 4 != ic->rgba.size()) return nullptr;
    if (!g_tex) {
        g_tex = IM_NEW(ImTextureData)();
        g_tex->Create(ImTextureFormat_RGBA32, w, h);
        std::memcpy(g_tex->Pixels, ic->rgba.data(), ic->rgba.size());
        ImGui::RegisterUserTexture(g_tex);
    } else if (g_tex->Width == w && g_tex->Height == h && g_tex->Status == ImTextureStatus_OK) {
        std::memcpy(g_tex->Pixels, ic->rgba.data(), ic->rgba.size());  // (another language's sheet)
        ImTextureRect all;
        all.x = all.y = 0, all.w = (unsigned short)w, all.h = (unsigned short)h;
        g_tex->UpdateRect = all;
        g_tex->Updates.resize(0);
        g_tex->Updates.push_back(all);
        g_tex->SetStatus(ImTextureStatus_WantUpdates);
    } else {
        return g_tex->Width == w && g_tex->Height == h ? g_tex : nullptr;  // (not ready for new pixels yet)
    }
    g_tex_serial = ic->serial;
    return g_tex;
}

// text with a dark edge, as the games write their counts over an icon
void Outlined(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 col, const char* t, float a) {
    const ImU32 edge = IM_COL32(12, 6, 4, (int)(230 * a));
    const float o = std::max(1.f, size * .07f);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (dx || dy) dl->AddText(f, size, ImVec2(p.x + dx * o, p.y + dy * o), edge, t);
    dl->AddText(f, size, p, col, t);
}

// An item's icon in a square of side `side` centred at p: the game's (its cell, in its colour) or a drawn one (a disc
// in its colour with the name's first letter)
void Icon(ImDrawList* dl, const Content& c, const Item& it, ImVec2 p, float side, float a) {
    const ImU32 tint = Alpha(it.tint ? it.tint : ItemColour(it.colour), a);
    const Icons* ic = c.icons;
    ImTextureData* t = Texture(ic);
    if (t && it.icon >= 0 && it.icon < ic->columns * ic->rows) {
        const float u = 1.f / ic->columns, v = 1.f / ic->rows;
        const int cx = it.icon % ic->columns, cy = it.icon / ic->columns;
        dl->AddImage(t->GetTexRef(), ImVec2(p.x - side * .5f, p.y - side * .5f), ImVec2(p.x + side * .5f, p.y + side * .5f),
                     ImVec2(cx * u, cy * v), ImVec2((cx + 1) * u, (cy + 1) * v), tint);
        return;
    }
    dl->AddCircleFilled(p, side * .36f, tint, 24);
    dl->AddCircle(p, side * .36f, IM_COL32(20, 10, 6, (int)(220 * a)), 24, std::max(1.f, side * .04f));
    char l[8] = {};
    if (!it.name.empty()) {
        int n = 1;
        const unsigned char ch = (unsigned char)it.name[0];
        if (ch >= 0xf0) n = 4; else if (ch >= 0xe0) n = 3; else if (ch >= 0xc0) n = 2;
        std::memcpy(l, it.name.data(), std::min<size_t>(n, it.name.size()));
    }
    ImFont* f = ImGui::GetFont();
    const float fs = side * .4f;
    const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, l);
    dl->AddText(f, fs, ImVec2(p.x - ts.x * .5f, p.y - ts.y * .5f), IM_COL32(20, 10, 6, (int)(255 * a)), l);
}

// the hint under the wheel
const char* HintText(const Content& c, const State& s) {
    const bool es = c.spanish;
    if (s.way == kHeld)
        return c.hint == 2 ? Words("Move the mouse toward an item and let go of the key  \xC2\xB7  Wheel: page", es)
                           : Words("Tilt the right stick toward an item and let go  \xC2\xB7  L / R: page  \xC2\xB7  B: close", es);
    if (s.way == kDrag) return Words("Slide to an item and let go  \xC2\xB7  Let go in the middle: nothing", es);
    return Words("Tap an item to pick it  \xC2\xB7  Tap outside to close", es);
}

}  // namespace

ImU32 ItemColour(int colour) {
    // (the games' own order of icon colours, as their item tables number them and their HUD tints the grey icons)
    static const ImU32 k[] = {
        IM_COL32(236, 236, 236, 255),  // 0 white
        IM_COL32(234, 72, 60, 255),    // 1 red
        IM_COL32(96, 200, 76, 255),    // 2 green
        IM_COL32(70, 120, 238, 255),   // 3 blue
        IM_COL32(236, 214, 70, 255),   // 4 yellow
        IM_COL32(170, 92, 220, 255),   // 5 purple
        IM_COL32(96, 196, 240, 255),   // 6 light blue
        IM_COL32(242, 146, 52, 255),   // 7 orange
        IM_COL32(242, 140, 192, 255),  // 8 pink
        IM_COL32(178, 226, 60, 255),   // 9 lime
        IM_COL32(160, 160, 160, 255),  // 10 grey
        IM_COL32(196, 150, 96, 255),   // 11 tan
        IM_COL32(60, 170, 130, 255),   // 12 emerald
        IM_COL32(226, 204, 156, 255),  // 13 beige
        IM_COL32(176, 44, 52, 255),    // 14 dark red
        IM_COL32(120, 92, 206, 255),   // 15 violet
        IM_COL32(64, 82, 172, 255),    // 16 dark blue
    };
    return colour >= 0 && colour < (int)(sizeof k / sizeof *k) ? k[colour] : k[0];
}

const char* Words(const char* english, bool spanish) {
    if (!spanish) return english;
    static const char* const T[][2] = {
        {"Move the mouse toward an item and let go of the key  \xC2\xB7  Wheel: page",
         "Mueve el rat\xC3\xB3n hacia un objeto y suelta la tecla  \xC2\xB7  Rueda: p\xC3\xA1gina"},
        {"Tilt the right stick toward an item and let go  \xC2\xB7  L / R: page  \xC2\xB7  B: close",
         "Inclina la palanca derecha hacia un objeto y suelta  \xC2\xB7  L / R: p\xC3\xA1gina  \xC2\xB7  B: cerrar"},
        {"Slide to an item and let go  \xC2\xB7  Let go in the middle: nothing",
         "Desliza hasta un objeto y suelta  \xC2\xB7  Soltar en el centro: nada"},
        {"Tap an item to pick it  \xC2\xB7  Tap outside to close",
         "Toca un objeto para elegirlo  \xC2\xB7  Toca fuera para cerrar"},
        {"Empty pouch", "Bolsa vac\xC3\xAD" "a"},
        {"Item Pouch", "Bolsa de objetos"},
        {"On the item bar", "En la barra de objetos"},
        {"Can't be picked now", "No se puede elegir ahora"},
    };
    for (const auto& t : T)
        if (!std::strcmp(t[0], english)) return t[1];
    return english;
}

void Open(State& s, const Content& c, int way, float x, float y) {
    s.open = true, s.way = way, s.hot = -1, s.pressed = -1, s.moved = false;
    s.x0 = x, s.y0 = y, s.aim_x = s.aim_y = 0;
    s.page = 0;
    for (int p = 0; p < (int)c.pages.size(); p++)
        for (const Item& it : c.pages[p].items)
            if (c.on_bar >= 0 && it.slot == c.on_bar && it.id > 0) s.page = p;
}

void Close(State& s) { s.open = false, s.hot = s.pressed = -1; }

void Place(State& s, float w, float h, float scale) {
    s.w = w, s.h = h;
    float x0, y0, W, H, lx, hx, ly, hy;
    Area(s, w, h, &x0, &y0, &W, &H);
    // (1.2.1) at the player's size and place, inside the picture; the usual place the middle, a little above it
    const float k = s.k = Room(s, W, H, x0, y0, &lx, &hx, &ly, &hy);
    const float cx = s.at_x >= 0 ? lx + std::min(s.at_x, 1.f) * (hx - lx) : x0 + W * .5f;
    const float cy = s.at_y >= 0 ? ly + std::min(s.at_y, 1.f) * (hy - ly) : y0 + H * .455f;
    s.cx = hx > lx ? std::clamp(cx, lx, hx) : (lx + hx) * .5f;
    s.cy = hy > ly ? std::clamp(cy, ly, hy) : (ly + hy) * .5f;
    s.r_out = H * .335f * k * scale, s.r_in = s.r_out * .37f;
    s.side = s.r_out + H * .095f * k, s.btn_r = H * .052f * k;
    s.bx0 = s.cx - H * kReachX * k, s.bx1 = s.cx + H * kReachX * k;
    s.by0 = s.cy - H * kReachUp * k, s.by1 = s.cy + H * kReachDown * k;
}

void PlaceAt(State& s, float w, float h, float x, float y) {
    float x0, y0, W, H, lx, hx, ly, hy;
    Area(s, w, h, &x0, &y0, &W, &H);
    Room(s, W, H, x0, y0, &lx, &hx, &ly, &hy);
    s.at_x = hx > lx ? std::clamp((x - lx) / (hx - lx), 0.f, 1.f) : .5f;
    s.at_y = hy > ly ? std::clamp((y - ly) / (hy - ly), 0.f, 1.f) : .5f;
    Place(s, w, h);
}

bool OverPlate(const State& s, float x, float y) {
    const float u = (s.aw > 0 && s.ah > 0 ? s.ah : s.h) * s.k, half = s.r_out * .9f, px = PlateX(s, half * 2);
    return fabsf(x - px) <= half && y >= s.cy + s.r_out + u * .015f && y <= s.cy + s.r_out + u * .095f;
}

bool Over(const State& s, float x, float y) {
    if (hypotf(x - s.cx, y - s.cy) <= s.r_out * 1.05f) return true;
    for (int dir = -1; dir <= 1; dir += 2)
        if (hypotf(x - (s.cx + dir * s.side), y - s.cy) <= s.btn_r * 1.2f) return true;
    return false;
}

void Preview(ImDrawList* dl, float w, float h, float a, const Look& L, State& s, const char* label, bool lit, int parts) {
    Place(s, w, h);
    const float u = (s.aw > 0 && s.ah > 0 ? s.ah : h) * s.k;
    const float R = s.r_out, r = s.r_in, mid = (R + r) * .5f, band = R - r;
    const ImVec2 C(s.cx, s.cy);
    if (parts & kPreviewRing) {
        dl->AddCircleFilled(C, R * 1.05f, IM_COL32(0, 0, 0, (int)(70 * a)), 96);
        Ring(dl, C, R, r, u, L, a, [] {});
        for (int k = 0; k < kSectors; k++) {  // (its places, empty)
            const float d = Direction(k);
            dl->AddCircle(ImVec2(C.x + cosf(d) * mid, C.y + sinf(d) * mid), band * .6f * .16f, Alpha(L.dim, .5f * a), 16,
                          std::max(1.f, u * .002f));
        }
        for (int dir = -1; dir <= 1; dir += 2) PageButton(dl, s, dir, u, L, a);
        if (lit) dl->AddCircle(C, R + u * .012f, Alpha(L.glow, a), 96, std::max(2.f, u * .006f));
    }
    if ((parts & kPreviewPlate) && label && *label) {  // (the plate under it, as the name's; lit: a gold edge)
        ImFont* f = ImGui::GetFont();
        const float ns = u * .036f;
        const ImVec2 ts = f->CalcTextSizeA(ns, FLT_MAX, 0, label);
        const float pw = ts.x + u * .07f, ph = ns * 1.6f, py = C.y + R + u * .055f, px = PlateX(s, pw);
        const ImVec2 p0(px - pw * .5f, py - ph * .5f), p1(px + pw * .5f, py + ph * .5f);
        dl->AddRectFilled(p0, p1, Alpha(L.plate, .94f * a), ph * .2f);
        dl->AddLine(ImVec2(p0.x + ph * .3f, p0.y), ImVec2(p1.x - ph * .3f, p0.y), Alpha(L.gold, a), std::max(1.f, u * .003f));
        dl->AddLine(ImVec2(p0.x + ph * .3f, p1.y), ImVec2(p1.x - ph * .3f, p1.y), Alpha(L.gold, a), std::max(1.f, u * .003f));
        if (lit) dl->AddRect(p0, p1, Alpha(L.glow, a), ph * .2f, std::max(1.5f, u * .004f));  // (rounding, thickness)
        dl->AddText(f, ns, ImVec2(px - ts.x * .5f, py - ts.y * .5f), Alpha(lit ? L.glow : L.ink, a), label);
    }
}

void Draw(ImDrawList* dl, float w, float h, float a, const Content& c, State& s) {
    const float e = 1 - (1 - a) * (1 - a) * (1 - a);
    const Look& L = c.look;
    Place(s, w, h, .9f + .1f * e);
    // (sizes in the picture's height, at the size it has: phones and PCs alike; 1.2.1)
    const float u = (s.aw > 0 && s.ah > 0 ? s.ah : h) * s.k;
    const float aw = s.aw > 0 && s.ah > 0 ? s.aw : w, am = (s.aw > 0 && s.ah > 0 ? s.ah : h) * kMargin;
    const float R = s.r_out, r = s.r_in;
    const ImVec2 C(s.cx, s.cy);
    const int pages = std::max(1, (int)c.pages.size());
    s.page = std::clamp(s.page, 0, pages - 1);
    ImFont* f = ImGui::GetFont();

    // the game dimmed behind it, a soft shadow under the ring
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(0, 0, 0, (int)(95 * e)));
    dl->AddCircleFilled(C, R * 1.05f, IM_COL32(0, 0, 0, (int)(110 * e)), 96);
    // the ring: a dark plate, the lit place brighter; the lines between the places, the rims
    const float mid = (R + r) * .5f, band = R - r;
    Ring(dl, C, R, r, u, L, e, [&] {
        for (int k = 0; k < kSectors; k++) {
            const Item* it = ItemAt(c, s, k);
            const bool hot = k == s.hot;
            const float a0 = Direction(k) - PI / 8 + .012f, a1 = Direction(k) + PI / 8 - .012f;
            if (hot) {
                dl->PathArcTo(C, mid, a0, a1, 24);
                dl->PathStroke(Alpha(L.plate_lit, e), band - u * .006f);
                dl->PathArcTo(C, R - u * .006f, a0, a1, 24);
                dl->PathStroke(Alpha(L.glow, e), u * .006f);
                dl->PathArcTo(C, r + u * .004f, a0, a1, 16);
                dl->PathStroke(Alpha(L.glow, .7f * e), u * .003f);
            } else if (it && it->slot >= 0 && it->slot == c.on_bar && it->id > 0) {
                dl->PathArcTo(C, mid, a0, a1, 24);  // (the item on the bar now: its place a little warmer)
                dl->PathStroke(Alpha(Mix(L.plate, L.plate_lit, .45f), e), band - u * .006f);
            }
        }
    });

    // the items
    const float side = band * .6f, fs = u * .036f;
    bool any = false;
    for (int k = 0; k < kSectors; k++) {
        const Item* it = ItemAt(c, s, k);
        const float d = Direction(k);
        const ImVec2 p(C.x + cosf(d) * mid, C.y + sinf(d) * mid);
        if (!it || it->slot < 0 || it->id <= 0) {
            dl->AddCircle(p, side * .16f, Alpha(L.dim, .35f * e), 16, std::max(1.f, u * .002f));
            continue;
        }
        any = true;
        const bool hot = k == s.hot;
        const float ia = (it->usable ? 1.f : .35f) * e, sz = side * (hot ? 1.14f : 1.f);
        Icon(dl, c, *it, p, sz, ia);
        if (!it->endless) {
            char n[16];
            std::snprintf(n, sizeof n, "%d", it->count);
            const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, n);
            Outlined(dl, f, fs, ImVec2(p.x + sz * .5f - ts.x * .6f, p.y + sz * .5f - ts.y * .8f), Alpha(L.ink, ia), n, ia);
        }
        if (it->slot == c.on_bar) {  // (the item on the bar: a gold notch at the rim, pointing in)
            const float o = R + u * .004f, q = u * .016f;
            const ImVec2 t0(C.x + cosf(d) * (o - q * 1.4f), C.y + sinf(d) * (o - q * 1.4f));
            const ImVec2 b0(C.x + cosf(d) * (o + q * .3f) + cosf(d + PI / 2) * q, C.y + sinf(d) * (o + q * .3f) + sinf(d + PI / 2) * q);
            const ImVec2 b1(C.x + cosf(d) * (o + q * .3f) - cosf(d + PI / 2) * q, C.y + sinf(d) * (o + q * .3f) - sinf(d + PI / 2) * q);
            dl->AddTriangleFilled(t0, b0, b1, Alpha(L.gold, e));
        }
    }

    // the middle: the lit item large (else the one on the bar), the pages' dots under it
    const Item* shown = ItemAt(c, s, s.hot);
    if (!shown || shown->id <= 0) {
        shown = nullptr;
        for (int k = 0; k < kSectors; k++) {
            const Item* it = ItemAt(c, s, k);
            if (it && it->id > 0 && it->slot == c.on_bar) shown = it;
        }
    }
    if (shown) Icon(dl, c, *shown, ImVec2(C.x, C.y - r * .08f), r * 1.05f, (shown->usable ? 1.f : .4f) * e * (s.hot >= 0 ? 1.f : .55f));
    if (pages > 1) {
        const float dr = u * .0075f, gap = u * .026f, y = C.y + r * .62f;
        for (int p = 0; p < pages; p++) {
            const ImVec2 q(C.x + (p - (pages - 1) * .5f) * gap, y);
            if (p == s.page) dl->AddCircleFilled(q, dr * 1.3f, Alpha(L.gold, e), 12);
            else dl->AddCircle(q, dr, Alpha(L.dim, .8f * e), 12, std::max(1.f, u * .002f));
        }
        // the page buttons, either side of the ring
        for (int dir = -1; dir <= 1; dir += 2) PageButton(dl, s, dir, u, L, e);
    }
    if (!any) {
        const char* t = Words("Empty pouch", c.spanish);
        const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, t);
        dl->AddText(f, fs, ImVec2(C.x - ts.x * .5f, C.y - ts.y * .5f), Alpha(L.dim, e), t);
    }

    // under the ring, one plate: the lit item's name and count, else the hint (never over the game's own bar and its name)
    const Item* lit = ItemAt(c, s, s.hot);
    if (shown && lit == shown) {
        const float ns = u * .042f;
        char n[24] = "";
        if (!shown->endless) std::snprintf(n, sizeof n, "  x%d", shown->count);
        std::string t = shown->name.empty() ? std::string("?") : shown->name;
        ImGuiIO& io = ImGui::GetIO();  // (the titles' font: the second, a serif on phones; else the main one)
        ImFont* tf = io.Fonts->Fonts.Size > 1 ? io.Fonts->Fonts[1] : f;
        const ImVec2 ts = tf->CalcTextSizeA(ns, FLT_MAX, 0, t.c_str()), cs = f->CalcTextSizeA(ns * .85f, FLT_MAX, 0, n);
        const float pw = ts.x + cs.x + u * .07f, ph = ns * 1.55f, py = C.y + R + u * .055f, px = PlateX(s, pw);
        const ImVec2 p0(px - pw * .5f, py - ph * .5f), p1(px + pw * .5f, py + ph * .5f);
        const float na = e * (s.hot >= 0 ? 1.f : .7f);
        dl->AddRectFilled(p0, p1, Alpha(L.plate, .94f * na), ph * .2f);
        dl->AddLine(ImVec2(p0.x + ph * .3f, p0.y), ImVec2(p1.x - ph * .3f, p0.y), Alpha(L.gold, na), std::max(1.f, u * .003f));
        dl->AddLine(ImVec2(p0.x + ph * .3f, p1.y), ImVec2(p1.x - ph * .3f, p1.y), Alpha(L.gold, na), std::max(1.f, u * .003f));
        const float tx = px - (ts.x + cs.x) * .5f;
        dl->AddText(tf, ns, ImVec2(tx, py - ts.y * .5f), Alpha(shown->usable ? L.ink : L.dim, na), t.c_str());
        if (n[0]) dl->AddText(f, ns * .85f, ImVec2(tx + ts.x, py - cs.y * .5f), Alpha(L.gold, na), n);
        if (!shown->usable && s.hot >= 0) {
            const char* why = Words("Can't be picked now", c.spanish);
            const ImVec2 ws = f->CalcTextSizeA(u * .028f, FLT_MAX, 0, why);
            dl->AddText(f, u * .028f, ImVec2(PlateX(s, ws.x) - ws.x * .5f, p1.y + u * .008f), Alpha(L.dim, na), why);
        }
    } else {  // (the hint, in a quieter plate of its own)
        const char* hint = HintText(c, s);
        float hs = u * .029f;
        ImVec2 hz = f->CalcTextSizeA(hs, FLT_MAX, 0, hint);
        const float room = aw - 2 * am - u * .06f;  // (1.2.1: larger, or in a narrow picture: its letters as small as fit)
        if (hz.x > room && room > 0) hs *= std::max(.5f, room / hz.x), hz = f->CalcTextSizeA(hs, FLT_MAX, 0, hint);
        const float pw = std::min(hz.x + u * .06f, aw - 2 * am), ph = hs * 1.8f, py = C.y + R + u * .05f, px = PlateX(s, pw);
        const ImVec2 p0(px - pw * .5f, py - ph * .5f), p1(px + pw * .5f, py + ph * .5f);
        dl->AddRectFilled(p0, p1, Alpha(L.plate, .88f * e), ph * .5f);
        dl->AddRect(p0, p1, Alpha(L.rim, .7f * e), ph * .5f, std::max(1.f, u * .002f));  // (1.92.8: thickness, then flags)
        dl->AddText(f, hs, ImVec2(px - hz.x * .5f, py - hz.y * .5f), Alpha(L.ink, .85f * e), hint);
    }
}

namespace {
// what is at (x, y): a place 0..7, kCentre, kPrevPage, kNextPage, or -1 off the wheel
enum { kCentre = 100, kPrevPage, kNextPage };
int HitAt(float x, float y, const Content& c, const State& s) {
    const float dx = x - s.cx, dy = y - s.cy, d = hypotf(dx, dy);
    if (c.pages.size() > 1)
        for (int dir = -1; dir <= 1; dir += 2)
            if (hypotf(x - (s.cx + dir * s.side), dy) < s.btn_r * 1.45f) return dir < 0 ? kPrevPage : kNextPage;
    if (d < s.r_in * .9f) return kCentre;
    if (d <= s.r_out * 1.15f) return PlaceOf(dx, dy);
    return -1;
}
}  // namespace

Result Finger(int kind, float x, float y, const Content& c, State& s, bool* outside) {
    Result res;
    if (outside) *outside = false;
    if (!s.open) return res;
    const int at = HitAt(x, y, c, s);
    if (s.way == kDrag) {
        if (kind == kMove) {
            const float dead = s.r_in * .55f;
            if (hypotf(x - s.x0, y - s.y0) > dead) s.moved = true;
            if (at >= 0 && at < kSectors) s.hot = at;                // (over the ring: the place under the finger)
            else if (at == kCentre) s.hot = -1;                      // (the middle: none)
            else if (s.moved) s.hot = PlaceOf(x - s.x0, y - s.y0);   // (elsewhere: the way it slid, as a stick)
        } else if (kind == kUp) {
            if (Pickable(ItemAt(c, s, s.hot))) {
                res.act = Result::kPick, res.slot = ItemAt(c, s, s.hot)->slot;
            } else if (!s.moved) {
                s.way = kTap, s.hot = -1;  // (a tap on its button: it stays open, for a tap on an item)
            } else {
                res.act = Result::kClose;
            }
        } else if (kind == kDown && (at == kPrevPage || at == kNextPage)) {
            Turn(at == kNextPage ? 1 : -1, c, s);  // (another finger on a page button)
        }
        return res;
    }
    if (kind == kDown) {
        if (at == kPrevPage || at == kNextPage) {
            Turn(at == kNextPage ? 1 : -1, c, s);
        } else if (at == kCentre) {
            s.pressed = kCentre;
        } else if (at >= 0) {
            s.pressed = at, s.hot = at;
        } else {
            if (outside) *outside = true;
            res.act = Result::kClose;
        }
    } else if (kind == kMove) {
        if (s.pressed >= 0 && s.pressed < kSectors) s.hot = at >= 0 && at < kSectors ? at : -1;
    } else if (kind == kUp) {
        if (s.pressed >= 0 && s.pressed < kSectors && at >= 0 && at < kSectors && Pickable(ItemAt(c, s, at)))
            res.act = Result::kPick, res.slot = ItemAt(c, s, at)->slot;
        else if (s.pressed == kCentre && at == kCentre)
            res.act = Result::kClose;
        s.pressed = -1;
        if (res.act == Result::kNothing) s.hot = -1;
    }
    return res;
}

void Point(float dx, float dy, float length, const Content&, State& s) {
    if (length > .5f) s.hot = PlaceOf(dx, dy);  // (kept as the stick springs back: letting go picks it)
}

void MouseMove(float dx, float dy, float h, const Content& c, State& s) {
    s.aim_x += dx, s.aim_y += dy;
    const float lim = h * .2f, d = hypotf(s.aim_x, s.aim_y);
    if (d > lim) s.aim_x *= lim / d, s.aim_y *= lim / d;
    Point(s.aim_x, s.aim_y, d / (h * .08f), c, s);
}

Result Release(const Content& c, State& s) {
    Result res;
    const Item* it = ItemAt(c, s, s.hot);
    if (Pickable(it)) res.act = Result::kPick, res.slot = it->slot;
    else res.act = Result::kClose;
    return res;
}

void Turn(int dir, const Content& c, State& s) {
    const int n = std::max(1, (int)c.pages.size());
    s.page = ((s.page + dir) % n + n) % n;
    s.pressed = -1;
    if (s.way == kTap) s.hot = -1;  // (held or slid: the same direction on the new page)
}

}  // namespace item_wheel
