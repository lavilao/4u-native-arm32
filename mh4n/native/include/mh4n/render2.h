// The renderer's render2 cuts (docs/research/mhxx-perf.md, Round 5): each one on unless its own variable is 0, and
// MH4N_RENDER2=0 turns them all off, so one APK measures with and without them (an A/B in the same install: a phone's
// Play Protect may stop a reinstall). Read once per call site (`static const bool on = Render2On("MH4N_...")`).
#pragma once

#include <cstdlib>

namespace mh4n {

inline bool Render2On(const char* name) {
    const char* all = std::getenv("MH4N_RENDER2");
    if (all != nullptr && *all == '0') {
        return false;
    }
    const char* v = name != nullptr ? std::getenv(name) : nullptr;
    return v == nullptr || *v != '0';
}

}  // namespace mh4n
