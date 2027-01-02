#pragma once

#include <algorithm>
#include <array>

#include "mh4n/types.h"

namespace mh4n::gpu::native {
// Called at the beginning of a recognised top-screen turn. Settings changes and loss of
// the previous picture always restart with a rendered turn. No emulated timing is changed.
class FrameSkipCycle {
public:
    void Reset() { remaining_ = 0; }

    bool Next(int requested, bool available) {
        const int level = std::clamp(requested, 0, 3);
        if (!available || level != level_) remaining_ = 0;
        level_ = level;
        if (!available || level == 0) return false;
        if (remaining_ == 0) {
            remaining_ = level;
            return false;
        }
        --remaining_;
        return true;
    }
private:
    int level_ = 0, remaining_ = 0;
};

// Adaptive mode is opt-in. Accumulate lateness between complete screen turns, not VBlanks.
// A little jitter is free, a pause resets the estimate and every skip must be followed by a draw.
class AdaptiveFrameSkip {
public:
    void Reset() { *this = AdaptiveFrameSkip{}; }
    bool Next(bool available, u64 now_us, u32 budget_us) {
        if (!available || !budget_us) {
            Reset();
            return false;
        }
        if (budget_ != budget_us || now_us <= last_ || now_us - last_ > 4ull * budget_us) {
            Reset();
            budget_ = budget_us;
            last_ = now_us;
            return false;
        }
        const s64 elapsed = static_cast<s64>(now_us - last_);
        last_ = now_us;
        debt_ = std::clamp<s64>(debt_ + elapsed - budget_ - budget_ / 20, 0, budget_);
        if (skipped_) {
            skipped_ = false;
            return false;
        }
        if (debt_ < static_cast<s64>(budget_) * 3 / 4) return false;
        debt_ = 0;
        skipped_ = true;
        return true;
    }
private:
    u64 last_ = 0;
    s64 debt_ = 0;
    u32 budget_ = 0;
    bool skipped_ = false;
};

// Retaining an older complete image is useful for an already-skipped turn, but
// does not authorise another skip after the source changes or a partial render.
class FrameSkipPictureState {
public:
    using Identity = std::array<u32, 12>;

    bool Ready() const { return ready_; }

    // Returns whether the source/layout changed, so the cycle can render next.
    bool Update(const Identity& identity, bool rendered_complete, bool skipped, bool has_fallback) {
        const bool changed = !known_ || identity != identity_;
        ready_ = rendered_complete || (!changed && ready_ && skipped && has_fallback);
        identity_ = identity;
        known_ = true;
        return changed;
    }

private:
    Identity identity_{};
    bool known_ = false, ready_ = false;
};
}  // namespace mh4n::gpu::native
