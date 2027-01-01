#pragma once

#include <cstdint>

namespace mh4n {

#if defined(__arm__) && (defined(__clang__) || defined(__GNUC__))
// The ARM32 code library still handles flush-to-zero in software. Match its
// fesetround path: change only RMode, leaving FZ, DN, exception bits and flags
// untouched. Avoid a libm call and a control-register write when already right.
inline void ApplyArmRounding(std::uint32_t fpscr) {
    constexpr std::uint32_t kRMode = 0x00C00000u;
    std::uint32_t current;
    asm volatile("vmrs %0, fpscr" : "=r"(current));
    const std::uint32_t wanted = (current & ~kRMode) | (fpscr & kRMode);
    if (wanted != current) {
        asm volatile("vmsr fpscr, %0" : : "r"(wanted));
    }
}
#endif

}  // namespace mh4n
