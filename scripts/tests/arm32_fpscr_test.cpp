// Build with the Android NDK in GitHub Actions; run the resulting binary on an
// ARM32 Android device. Checks actual VFP rounding and preservation of the other
// FPSCR bits, including the software-FZ convention of existing game libraries.
#include <bit>
#include <cstdint>
#include <cstdio>

#include "cpu/arm_fpscr.h"

#if !defined(__arm__)
#error This hardware test must be built for ARM32.
#endif

static std::uint32_t ReadFpscr() {
    std::uint32_t result;
    asm volatile("vmrs %0, fpscr" : "=r"(result));
    return result;
}

static void WriteFpscr(std::uint32_t value) {
    asm volatile("vmsr fpscr, %0" : : "r"(value));
}

static std::int32_t RoundByHardware(float value) {
    std::int32_t result;
    // VCVTR uses FPSCR.RMode (plain VCVT would always round toward zero).
    asm volatile("vmov s0, %1\n\tvcvtr.s32.f32 s0, s0\n\tvmov %0, s0"
                 : "=r"(result) : "r"(std::bit_cast<std::uint32_t>(value)) : "s0");
    return result;
}

int main() {
    const std::uint32_t saved = ReadFpscr();
    constexpr std::uint32_t kRMode = 0x00C00000u;
    constexpr std::int32_t positive[] = {2, 2, 1, 1};
    constexpr std::int32_t negative[] = {-2, -1, -2, -1};
    unsigned checks = 0;
    bool okay = true;
    for (unsigned fz = 0; fz < 2; ++fz) {
        for (unsigned previous = 0; previous < 4; ++previous) {
            for (unsigned mode = 0; mode < 4; ++mode) {
                const std::uint32_t initial =
                    (saved & ~(kRMode | 0x01000000u)) | (previous << 22) |
                    (fz << 24) | 0xA800009Fu;
                WriteFpscr(initial);
                const std::uint32_t before = ReadFpscr();
                // Deliberately request opposite FZ: the helper must ignore it.
                mh4n::ApplyArmRounding((mode << 22) | ((1u - fz) << 24));
                const std::uint32_t expected = (before & ~kRMode) | (mode << 22);
                okay &= ReadFpscr() == expected;
                mh4n::ApplyArmRounding(mode << 22); // repeat, including no-change path
                okay &= ReadFpscr() == expected;
                okay &= RoundByHardware(1.5f) == positive[mode];
                okay &= RoundByHardware(-1.5f) == negative[mode];
                ++checks;
            }
        }
    }
    WriteFpscr(saved);
    std::printf("ARM32 FPSCR: %s (%u cases, rounding and preserved control/status bits)\n",
                okay ? "PASS" : "FAIL", checks);
    return okay ? 0 : 1;
}
