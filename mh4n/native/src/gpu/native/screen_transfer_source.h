#pragma once

#include <optional>

#include "mh4n/types.h"

namespace mh4n::gpu::native {

// The same selection serves the actual transfer and the next frame-skip turn. Merely
// containing the input address is insufficient: targets can overlap at different sizes.
class ScreenTransferSource {
public:
    struct Candidate {
        u32 address, bytes, width, height, scale, format, bytes_per_pixel;
        bool depth, stale;
        u64 drawn;
    };

    ScreenTransferSource(u32 input, u32 width, u32 height, u32 format, u32 scale)
        : input_(input), width_(width), height_(height), format_(format), scale_(scale) {}

    // True when this candidate replaces the selected source. Row() belongs to the winner.
    bool Consider(const Candidate& c) {
        if (c.depth || c.scale != scale_ || c.width != width_ || c.format != format_ ||
            input_ < c.address || u64{input_} >= u64{c.address} + c.bytes) return false;
        // PICA widths are at most 2047, formats at most four bytes. Keep the
        // row arithmetic 32-bit on ARM32, as in the original transfer path.
        const u32 tile_row = c.width * 8 * c.bytes_per_pixel;
        if (tile_row == 0 || (input_ - c.address) % tile_row != 0) return false;
        const u32 row = (input_ - c.address) / tile_row * 8;
        if (u64{row} + height_ > c.height) return false;
        if (c.stale) {
            stale_ = true;
            return false;
        }
        if (row_.has_value() && c.drawn <= drawn_) return false;
        row_ = row;
        drawn_ = c.drawn;
        return true;
    }

    std::optional<u32> Row() const { return row_; }
    bool SawStale() const { return stale_; }

private:
    u32 input_, width_, height_, format_, scale_;
    std::optional<u32> row_;
    u64 drawn_ = 0;
    bool stale_ = false;
};

}  // namespace mh4n::gpu::native
