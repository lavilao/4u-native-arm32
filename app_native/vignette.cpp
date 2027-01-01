// The vignette (vignette.h).
#include "vignette.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace {
std::atomic<int> g_strength{0};
constexpr int kColumns = 32, kRows = 18;  // (the grid: a smooth ramp at any window size, 1188 vertices)
}  // namespace

void vignette_set(int strength) { g_strength.store(std::clamp(strength, 0, kVignetteMax), std::memory_order_relaxed); }
int vignette_get() { return g_strength.load(std::memory_order_relaxed); }

float vignette_alpha(float x, float y, int strength, float aspect) {
    if (strength <= 0) return 0.0f;
    // (the distance from the middle, the screen's shape kept: 0 there, 1 at a corner)
    const float a = std::max(aspect, 0.1f), dx = (x - 0.5f) * a, dy = y - 0.5f;
    const float d = std::sqrt(dx * dx + dy * dy) / std::sqrt(a * a * 0.25f + 0.25f);
    const float t = std::clamp((d - 0.4f) / 0.6f, 0.0f, 1.0f);
    return 0.8f * std::min(strength, kVignetteMax) / kVignetteMax * t * t * (3.0f - 2.0f * t);
}

void vignette_draw(SDL_Renderer* renderer, const SDL_FRect& dst) {
    const int strength = vignette_get();
    if (strength <= 0 || renderer == nullptr || dst.w < 2 || dst.h < 2) return;
    static std::vector<SDL_Vertex> v;
    static std::vector<int> index;
    v.resize((kColumns + 1) * (kRows + 1));
    const float aspect = dst.w / dst.h;
    for (int j = 0; j <= kRows; ++j)
        for (int i = 0; i <= kColumns; ++i) {
            const float x = static_cast<float>(i) / kColumns, y = static_cast<float>(j) / kRows;
            SDL_Vertex& p = v[j * (kColumns + 1) + i];
            p.position = SDL_FPoint{dst.x + x * dst.w, dst.y + y * dst.h};
            p.color = SDL_FColor{0, 0, 0, vignette_alpha(x, y, strength, aspect)};
            p.tex_coord = SDL_FPoint{0, 0};
        }
    if (index.empty()) {
        for (int j = 0; j < kRows; ++j)
            for (int i = 0; i < kColumns; ++i) {
                const int a = j * (kColumns + 1) + i, b = a + 1, c = a + kColumns + 1, d = c + 1;
                index.insert(index.end(), {a, b, c, b, d, c});
            }
    }
    SDL_BlendMode was = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer, &was);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer, nullptr, v.data(), static_cast<int>(v.size()), index.data(), static_cast<int>(index.size()));
    SDL_SetRenderDrawBlendMode(renderer, was);
}
