#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include "display_mem/display_mem.h"
#include "gpu/native/frame_skip.h"
#include "gpu/native/scaled_screens.h"
#include "gpu/native/screen_transfer_source.h"
#include "gpu_capture/capture_host.h"

using mh4n::gpu::native::FrameSkipCycle;
using mh4n::gpu::native::FrameSkipPictureState;
using mh4n::gpu::native::ScreenTransferSource;
using namespace mh4n;

TEST_CASE("frame_skip/auto_only_skips_when_late_and_never_skips_two_turns_in_a_row") {
    mh4n::gpu::native::AdaptiveFrameSkip cycle;
    u64 time = 1000000;
    for (int i = 0; i < 120; ++i) CHECK_FALSE(cycle.Next(true, time += 34000, 33333));
    CHECK_FALSE(cycle.Next(true, time += 50000, 33333));
    CHECK(cycle.Next(true, time += 50000, 33333));
    CHECK_FALSE(cycle.Next(true, time += 75000, 33333));
    CHECK_FALSE(cycle.Next(true, time += 500000, 33333));  // load or pause
    CHECK_FALSE(cycle.Next(false, time += 70000, 33333));
    CHECK_FALSE(cycle.Next(true, time += 70000, 33333));
    CHECK_FALSE(cycle.Next(true, time += 70000, 16667));  // new cap
    CHECK(cycle.Next(true, time += 33000, 16667));
    cycle.Reset();
    CHECK_FALSE(cycle.Next(true, time += 33000, 16667));
}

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

TEST_CASE("frame_skip/a_screen_source_change_restarts_with_a_rendered_turn") {
    FrameSkipCycle cycle;
    CHECK_FALSE(cycle.Next(3, true));
    CHECK(cycle.Next(3, true));
    cycle.Reset();  // a source size, format, scale or transfer-layout change
    CHECK_FALSE(cycle.Next(3, true));
    for (int i = 0; i < 3; ++i) CHECK(cycle.Next(3, true));
    CHECK_FALSE(cycle.Next(3, true));
}

TEST_CASE("frame_skip/a_retained_picture_does_not_authorise_skipping_after_any_transfer_identity_change") {
    const FrameSkipPictureState::Identity original{0x20010000, 240, 1024, 0, 1, 240, 400, 0, 0, 0x20010000, 0, 0x40000F0};
    for (size_t field = 0; field < original.size(); ++field) {
        FrameSkipPictureState state;
        CHECK_FALSE(state.Ready());
        CHECK(state.Update(original, true, false, false));
        CHECK(state.Ready());
        CHECK_FALSE(state.Update(original, false, true, true));
        CHECK(state.Ready());
        auto changed = original;
        ++changed[field];
        CHECK(state.Update(changed, false, true, true));
        CHECK_FALSE(state.Ready());  // the old pointer survives, but the next turn must render
        CHECK_FALSE(state.Update(changed, false, false, true));
        CHECK_FALSE(state.Ready());  // a partial rendered picture is still insufficient
        CHECK_FALSE(state.Update(changed, true, false, false));
        CHECK(state.Ready());
    }
}

TEST_CASE("frame_skip/a_partial_render_or_unavailable_shared_picture_requires_a_new_complete_render") {
    const FrameSkipPictureState::Identity identity{0x20010000, 240, 1024, 0, 1, 240, 400, 0, 0, 0x20010000, 0, 0x40000F0};
    FrameSkipPictureState state;
    state.Update(identity, true, false, true);
    REQUIRE(state.Ready());
    state.Update(identity, false, false, true);  // shader fallback; an older complete pointer remains
    CHECK_FALSE(state.Ready());
    state.Update(identity, false, true, true);
    CHECK_FALSE(state.Ready());
    state.Update(identity, true, false, false);
    REQUIRE(state.Ready());
    state.Update(identity, false, false, false);  // no shared slot: CPU readback fallback
    CHECK_FALSE(state.Ready());
    state.Update(identity, true, false, true);
    REQUIRE(state.Ready());
    state.Update(identity, false, true, false);  // a skip without its fallback is never eligible
    CHECK_FALSE(state.Ready());
}

TEST_CASE("frame_skip/the_actual_transfer_selects_a_matching_newest_source_among_overlapping_targets") {
    constexpr u32 input = 0x20010000, bytes = 240 * 1024 * 4;
    ScreenTransferSource selected(input, 240, 400, 0, 1);
    ScreenTransferSource::Candidate candidate{input, bytes, 256, 1024, 1, 0, 4, false, false, 100};
    CHECK_FALSE(selected.Consider(candidate));  // first containing target has the wrong width
    candidate.width = 240;
    candidate.stale = true;
    CHECK_FALSE(selected.Consider(candidate));
    CHECK(selected.SawStale());
    candidate.stale = false;
    candidate.drawn = 5;
    REQUIRE(selected.Consider(candidate));
    REQUIRE(selected.Row().has_value());
    CHECK(*selected.Row() == 0);
    candidate.address = input - 240 * 4 * 8;
    candidate.drawn = 6;
    REQUIRE(selected.Consider(candidate));  // newest matching target, transfer starts inside it
    CHECK(*selected.Row() == 8);
    candidate.address = input;
    candidate.drawn = 4;
    CHECK_FALSE(selected.Consider(candidate));
    CHECK(*selected.Row() == 8);
}

TEST_CASE("frame_skip/source_matching_checks_format_scale_alignment_and_available_rows") {
    constexpr u32 input = 0x20010000;
    const ScreenTransferSource::Candidate valid{input, 240 * 512 * 4, 240, 512, 1, 0, 4, false, false, 5};
    for (int invalid = 0; invalid < 7; ++invalid) {
        ScreenTransferSource selected(input, 240, 400, 0, 1);
        auto candidate = valid;
        switch (invalid) {
        case 0: candidate.format = 1; break;
        case 1: candidate.scale = 2; break;
        case 2: candidate.address -= 4; break;
        case 3: candidate.height = 399; break;
        case 4: candidate.depth = true; break;
        case 5: candidate.bytes = 0; break;
        case 6: candidate.bytes_per_pixel = 0; break;
        }
        CHECK_FALSE(selected.Consider(candidate));
        CHECK_FALSE(selected.Row().has_value());
        CHECK(selected.Consider(valid));
    }
}

namespace {
class TestPicture final : public present::SharedPicture {
public:
    explicit TestPicture(u64 id) : id_(id) {}
    void* HardwareBuffer() const override { return nullptr; }
    u64 BufferId() const override { return id_; }
    u32 BufferWidth() const override { return 2; }
    u32 BufferHeight() const override { return 2; }
    bool Ready() const override { return true; }
    int TakeSyncFd() const override { return -1; }
    bool WaitReady(u64) const override { return true; }
private:
    u64 id_;
};

class ScreenGpu final : public gpu::Gpu, public gpu::ScaledScreens {
public:
    bool repeat = false;
    unsigned reads = 0;
    std::shared_ptr<const present::SharedPicture> picture = std::make_shared<TestPicture>(1);
    std::shared_ptr<const present::SharedPicture> complete;
    void Execute(const gpu::GxCommand&) override {}
    void WriteReg(u32, u32) override {}
    u32 ReadReg(u32) override { return 0; }
    void SetBufferSwap(u32, const gpu::FrameBufferInfo&) override {}
    void SetColorFill(u32) override {}
    void FlushRegion(u32, u32) override {}
    void InvalidateRegion(u32, u32) override {}
    void VBlank(u32) override {}
    u32 ScreenScale() const override { return 1; }
    bool HasScreens() const override { return true; }
    bool RepeatTopScreen() const override { return repeat; }
    void PrepareMemory(u32, u32) override {}
    ScreenRead ReadScaledScreen(u32, u32, u32, u32, std::vector<u8>&, bool, u64*) override { return ScreenRead::None; }
    ScreenRead ReadSharedScreen(u32, u32, u32, u32, SharedScreen& out) override {
        ++reads;
        out.picture = picture;
        out.region = {0, 0, 2, 2};
        out.sequence = reads;
        return ScreenRead::Ready;
    }
    ScreenRead ReadRepeatedTopScreen(SharedScreen& out) override {
        if (complete == nullptr) return ScreenRead::None;
        out.picture = complete;
        out.region = {0, 0, 2, 2};
        out.sequence = reads;
        return ScreenRead::Ready;
    }
};

class ScreenCollector final : public present::ScreenSink {
public:
    std::vector<present::DisplayFrame> frames;
    bool WantsSharedPictures() const override { return true; }
    bool ScreenHidden(u32 screen) const override { return screen == 1; }
    void Publish(const present::DisplayFrame& frame) override { frames.push_back(frame); }
};
}  // namespace

TEST_CASE("frame_skip/repeated_top_pictures_use_the_strict_complete_image_after_a_partial_publication") {
    gpu_capture::CaptureHost host;
    auto inner = std::make_unique<ScreenGpu>();
    ScreenGpu* source = inner.get();
    display_mem::DisplayMemGpu display(host, std::move(inner));
    // Two rows of two RGBA8 pixels in the top framebuffer. The fake renderer
    // supplies shared pictures, so no Vulkan device or Android buffer is needed.
    constexpr u32 gpu_base = 0x1EF00000;
    display.WriteReg(gpu_base + 4 * 0x117, (2u << 16) | 2u);
    display.WriteReg(gpu_base + 4 * 0x11A, 0x18000000);
    display.WriteReg(gpu_base + 4 * 0x124, 8);
    auto link = std::make_shared<display_mem::RuntimeLink>();
    display.Attach(link);
    ScreenCollector sink;
    display.AddScreenSink(&sink);
    link->game_frame = 1;
    display.VBlank(0);
    REQUIRE(sink.frames.size() == 1);
    REQUIRE(sink.frames.back().top.has_value());
    const auto complete = sink.frames.back().top->shared;
    REQUIRE(complete != nullptr);
    CHECK(source->reads == 1);

    source->complete = complete;
    source->picture = std::make_shared<TestPicture>(2);  // a rendered turn with missing shader draws
    link->game_frame = 2;
    display.VBlank(0);
    REQUIRE(sink.frames.back().top.has_value());
    CHECK(sink.frames.back().top->shared == source->picture);
    CHECK(sink.frames.back().top->shared != complete);
    CHECK(source->reads == 2);

    source->repeat = true;
    source->picture = std::make_shared<TestPicture>(3);  // an intentionally skipped turn
    for (u32 frame = 3; frame <= 5; ++frame) {
        link->game_frame = frame;
        display.VBlank(0);
        REQUIRE(sink.frames.back().top.has_value());
        CHECK(sink.frames.back().top->shared == complete);
        CHECK(sink.frames.back().game_frame == frame);
        CHECK(source->reads == 2);  // no read/copy of the skipped turn
    }

    source->repeat = false;
    source->picture = std::make_shared<TestPicture>(4);
    link->game_frame = 6;
    display.VBlank(0);
    REQUIRE(sink.frames.back().top.has_value());
    CHECK(sink.frames.back().top->shared == source->picture);
    CHECK(sink.frames.back().top->shared != complete);
    CHECK(source->reads == 3);

    source->repeat = true;
    source->complete.reset();  // no strict fallback must not expose the skipped guest buffer
    link->game_frame = 7;
    display.VBlank(0);
    CHECK_FALSE(sink.frames.back().top.has_value());
    CHECK(sink.frames.back().game_frame == 7);
    CHECK(source->reads == 3);
    display.RemoveScreenSink(&sink);
}
