#pragma once

#include <algorithm>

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
}  // namespace mh4n::gpu::native
