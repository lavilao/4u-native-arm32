// Which mapped memory to prefer for a ring. The allocator still chooses a compatible type.
#pragma once

#include <string_view>

#include "gpu/backend/rhi.h"

namespace mh4n::gpu::rhi::core {

struct RingMemoryDevice {
    bool android_arm32 = false;
    u32 vendor_id = 0;
    bool integrated = false;
    bool has_cached_host_memory = false;
};

constexpr bool PreferCachedRingMemory(BufferUsage usage, std::string_view override_text, const RingMemoryDevice& device) {
    // Copy sources keep the upload heap, including when host memory is explicitly requested.
    if (HasUsage(usage, BufferUsage::Transfer)) return false;
    if (!override_text.empty()) return override_text == "host";
    // Keep frequent small uniform/table writes on their existing path. Prefer cached memory by default only for
    // streamed vertex/index data; coherent uploads can be preferable to flushing cached memory at every small update.
    if (HasUsage(usage, BufferUsage::Uniform) || !HasUsage(usage, BufferUsage::Vertex | BufferUsage::Index)) return false;
    return device.android_arm32 && device.vendor_id == 0x1010 && device.integrated && device.has_cached_host_memory;
}

}  // namespace mh4n::gpu::rhi::core
