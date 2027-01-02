#pragma once

#include <algorithm>
#include <span>

#include "mh4n/gpu_debug.h"

namespace mh4n::display_mem {

// One window spans N top VBlanks. Work totals include every VBlank (even a transfer-only
// wait); active counts only intervals containing draws. Neither is a presentation count.
struct RenderWindow {
    u64 active = 0, draws = 0, draw_us = 0, peak_us = 0, vertex_us = 0, prepare_us = 0, upload_us = 0, compose_us = 0;
    u64 pipeline_us = 0, pace_us = 0, ring_us = 0, hits = 0, misses = 0, direct = 0, pull = 0, skipped = 0;

    void Add(std::span<const gpu::Counter> counters) {
        for (const auto& c : counters) {
            if (!c.value) continue;
            const auto& n = c.name;
            if (n == "native_draws") { ++active; draws += c.value; }
            else if (n == "draw_us") { draw_us += c.value; peak_us = std::max(peak_us, c.value); }
            else if (n == "vtx_us") vertex_us += c.value;
            else if (n == "vtx_prepare_us") prepare_us += c.value;
            else if (n == "vtx_upload_us") upload_us += c.value;
            else if (n == "compose_us") compose_us += c.value;
            else if (n == "pipeline_sync_us") pipeline_us += c.value;
            else if (n == "pace_us") pace_us += c.value;
            else if (n == "ring_wait_us") ring_us += c.value;
            else if (n == "pull_draws") pull += c.value;
            else if (n == "pull_index_hits") hits += c.value;
            else if (n == "pull_index_misses") misses += c.value;
            else if (n == "pull_direct_draws") direct += c.value;
            else if (n == "frames_skipped") skipped += c.value;
        }
    }
};

}  // namespace mh4n::display_mem
