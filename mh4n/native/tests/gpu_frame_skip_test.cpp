#include <doctest/doctest.h>
#include "gpu/native/frame_skip.h"

using mh4n::gpu::native::FrameSkipCycle;

TEST_CASE("frame_skip/each_level_renders_one_then_skips_the_requested_turns") {
    for (int level = 0; level <= 3; ++level) {
        FrameSkipCycle cycle;
        for (int turn = 0; turn < 32; ++turn) {
            CHECK(cycle.Next(level, true) == (turn % (level + 1) != 0));
        }
    }
}
TEST_CASE("frame_skip/setting_changes_and_lost_pictures_restart_with_a_complete_frame") {
    FrameSkipCycle cycle;
    CHECK_FALSE(cycle.Next(3, true));
    CHECK(cycle.Next(3, true));
    CHECK_FALSE(cycle.Next(1, true));
    CHECK(cycle.Next(1, true));
    CHECK_FALSE(cycle.Next(1, false));
    CHECK_FALSE(cycle.Next(1, true));
    CHECK(cycle.Next(1, true));
    CHECK_FALSE(cycle.Next(0, true));
    CHECK_FALSE(cycle.Next(0, true));
    CHECK_FALSE(cycle.Next(-5, true));
    CHECK_FALSE(cycle.Next(99, true));
    for (int i = 0; i < 3; ++i) CHECK(cycle.Next(99, true));
    CHECK_FALSE(cycle.Next(99, true));
}
