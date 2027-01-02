// Buffers and ring buffers (N2-26).
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include <fmt/format.h>

#include "gpu/backend/core/impl.h"
#include "gpu/backend/core/ring_alloc.h"
#include "gpu/backend/core/ring_memory.h"
#include "mh4n/log.h"

namespace mh4n::gpu::rhi {

namespace core {

RingAllocator::Reservation RingAllocator::TryMap(u64 size, u64 alignment, TimelineValue completed) {
    Reservation result;
    open_ = false;
    if (size == 0 || size > capacity_) {
        result.error = fmt::format("a ring of {} bytes cannot hand out {} bytes", capacity_, size);
        return result;
    }
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
        result.error = fmt::format("the alignment {} is not a power of two", alignment);
        return result;
    }
    if (granularity_ == 0 || (granularity_ & (granularity_ - 1)) != 0 ||
        size > std::numeric_limits<u64>::max() - (granularity_ - 1)) {
        result.error = "invalid ring memory granularity or reservation overflow";
        return result;
    }
    const u64 reserved_size = (size + granularity_ - 1) & ~(granularity_ - 1);
    if (reserved_size > capacity_) {
        result.error = fmt::format("a ring of {} bytes cannot reserve {} bytes including cache atom padding", capacity_,
                                   reserved_size);
        return result;
    }
    alignment = std::max(alignment, granularity_);
    const u64 head_at_entry = head_;
    Retire(completed);
    if (spans_.empty()) {
        head_ = 0;
    }
    const auto align_up = [&](u64 value) { return (value + alignment - 1) & ~(alignment - 1); };

    for (int round = 0; round < 2; ++round) {
        const u64 tail = spans_.empty() ? 0 : spans_.front().begin;
        const bool wrapped_state = !spans_.empty() && head_ <= tail;
        const u64 offset = align_up(head_);
        if (!wrapped_state) {
            if (offset + reserved_size <= capacity_) {
                open_ = true;
                open_offset_ = offset;
                open_size_ = size;
                result.status = Status::Ok;
                result.offset = offset;
                result.wrapped = wrapped_pending_ || offset < head_at_entry;
                wrapped_pending_ = false;
                return result;
            }
            // The end is reached: the bytes from the head to the end are given up, and the allocation
            // restarts at the beginning (the gap is a span that is already free).
            if (head_ < capacity_) {
                spans_.push_back(Span{next_id_++, head_, capacity_, 0, true});
            }
            head_ = 0;
            wrapped_pending_ = true;
            Retire(completed);
            if (spans_.empty()) {
                head_ = 0;
            }
            continue;
        }
        if (offset + reserved_size <= tail) {
            open_ = true;
            open_offset_ = offset;
            open_size_ = size;
            result.status = Status::Ok;
            result.offset = offset;
            result.wrapped = wrapped_pending_ || offset < head_at_entry;
            wrapped_pending_ = false;
            return result;
        }
        // The space is held by the oldest span: wait for it, unless no submission is known to cover it.
        const Span& front = spans_.front();
        if (!front.stamped) {
            result.error = fmt::format("the ring is full of space committed in a recorder that has not been submitted "
                                       "(the oldest span is [{}, {})): submit it first",
                                       front.begin, front.end);
            return result;
        }
        result.status = Status::MustWait;
        result.wait_for = front.value;
        return result;
    }
    result.error = "ring bookkeeping did not settle";
    return result;
}

u64 RingAllocator::Commit(u64 used) {
    if (!open_ || used == 0 || used > open_size_) {
        open_ = false;
        return 0;
    }
    open_ = false;
    Span span;
    span.id = next_id_++;
    span.begin = open_offset_;
    span.end = open_offset_ + ((used + granularity_ - 1) & ~(granularity_ - 1));
    spans_.push_back(span);
    head_ = span.end;
    return span.id;
}

void RingAllocator::Stamp(u64 id, TimelineValue value) {
    if (spans_.empty() || id < spans_.front().id) {
        return;
    }
    // Ids are consecutive and spans leave from the front only: the span is at its distance from the front.
    const u64 index = id - spans_.front().id;
    if (index < spans_.size() && spans_[index].id == id) {
        spans_[index].value = value;
        spans_[index].stamped = true;
        return;
    }
    for (Span& span : spans_) {
        if (span.id == id) {
            span.value = value;
            span.stamped = true;
            return;
        }
    }
}

void RingAllocator::Retire(TimelineValue completed) {
    while (!spans_.empty() && spans_.front().stamped && spans_.front().value <= completed) {
        spans_.pop_front();
    }
}

} // namespace core

// ---- Buffer --------------------------------------------------------------------------------------

Buffer::Impl::~Impl() {
    if (mapped != nullptr && buffer != nullptr) {
        buffer->unmap();
    }
}

Buffer::Buffer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Buffer::~Buffer() = default;

u64 Buffer::Size() const {
    return impl_->desc.size;
}
Heap Buffer::GetHeap() const {
    return impl_->desc.heap;
}
BufferUsage Buffer::Usage() const {
    return impl_->desc.usage;
}
std::span<u8> Buffer::Mapped() const {
    return impl_->mapped != nullptr ? std::span<u8>(impl_->mapped, impl_->desc.size) : std::span<u8>();
}
bool Buffer::HostCached() const {
    VkMemoryPropertyFlags flags = 0;
    vmaGetAllocationMemoryProperties(impl_->backend->device->allocator, impl_->vulkan()->allocation, &flags);
    return impl_->mapped != nullptr && (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
}

void Buffer::Flush(u64 offset, u64 size) const {
    if (impl_->mapped != nullptr && offset < impl_->desc.size) {
        Backend::Impl& backend = *impl_->backend;
        vmaFlushAllocation(backend.device->allocator, impl_->vulkan()->allocation, offset,
                           std::min(size, impl_->desc.size - offset));
    }
}

void Buffer::Invalidate(u64 offset, u64 size) const {
    if (impl_->mapped != nullptr && offset < impl_->desc.size) {
        Backend::Impl& backend = *impl_->backend;
        vmaInvalidateAllocation(backend.device->allocator, impl_->vulkan()->allocation, offset,
                                std::min(size, impl_->desc.size - offset));
    }
}

namespace {
// CreateRing's choice for the buffer it makes (RingInHostMemory below): an Upload buffer in the host's cached memory
thread_local bool t_ring_in_host_memory = false;
}  // namespace

Result<std::shared_ptr<Buffer>> Backend::CreateBuffer(const BufferDesc& desc) {
    if (desc.size == 0) {
        return Error{fmt::format("buffer \"{}\": size 0", desc.name)};
    }
    ::plume::RenderBufferDesc plume_desc;
    plume_desc.size = desc.size;
    switch (desc.heap) {
    case Heap::Device: plume_desc.heapType = ::plume::RenderHeapType::DEFAULT; break;
    case Heap::Upload:
        // (plume's READBACK heap: the host's cached memory, written through the CPU's caches; UPLOAD: memory the
        // driver's writes combine into, on a card with a resizable BAR its own memory across the bus)
        plume_desc.heapType = t_ring_in_host_memory ? ::plume::RenderHeapType::READBACK : ::plume::RenderHeapType::UPLOAD;
        break;
    case Heap::Readback: plume_desc.heapType = ::plume::RenderHeapType::READBACK; break;
    }
    if (HasUsage(desc.usage, BufferUsage::Vertex)) plume_desc.flags |= ::plume::RenderBufferFlag::VERTEX;
    if (HasUsage(desc.usage, BufferUsage::Index)) plume_desc.flags |= ::plume::RenderBufferFlag::INDEX;
    if (HasUsage(desc.usage, BufferUsage::Uniform)) plume_desc.flags |= ::plume::RenderBufferFlag::CONSTANT;
    if (HasUsage(desc.usage, BufferUsage::Storage)) plume_desc.flags |= ::plume::RenderBufferFlag::STORAGE;
    if (HasUsage(desc.usage, BufferUsage::Texel)) plume_desc.flags |= ::plume::RenderBufferFlag::FORMATTED;

    auto impl = std::make_unique<Buffer::Impl>();
    impl->backend = impl_->shared_from_this();
    impl->desc = desc;
    impl->buffer = impl_->device_owner->createBuffer(plume_desc);
    if (impl->buffer == nullptr || impl->vulkan()->vk == VK_NULL_HANDLE) {
        return Error{fmt::format("buffer \"{}\" of {} bytes could not be made", desc.name, desc.size)};
    }
    if (!desc.name.empty()) {
        impl->buffer->setName(desc.name);
    }
    if (desc.heap != Heap::Device) {
        impl->mapped = static_cast<u8*>(impl->buffer->map());
        if (impl->mapped == nullptr) {
            return Error{fmt::format("buffer \"{}\" could not be mapped", desc.name)};
        }
    }
    return std::make_shared<Buffer>(std::move(impl));
}

// ---- Ring ----------------------------------------------------------------------------------------

namespace {

struct RingState {
    std::shared_ptr<Backend::Impl> backend;
    std::shared_ptr<Buffer> buffer;
    std::mutex mutex;
    core::RingAllocator allocator;
    // The spans each open recorder committed: one hook per recorder stamps them all when it is submitted.
    std::vector<std::pair<Recorder::Impl*, std::vector<u64>>> pending;
    // (Commit's fast path: the recorder the last commit went to and its entry's index in `pending`; a draw commits two
    // or three times, always to the same recorder until it is submitted)
    Recorder::Impl* last_recorder = nullptr;
    std::size_t last_index = 0;
    // The backend's completed value as Map last read it: Map tries with it first and asks the device (a driver call:
    // a timeline semaphore's value or the pending fences' status) only when the ring has no room with it. An older
    // value retires fewer spans, never too many.
    TimelineValue completed_seen = 0;
    const u64 prefix_size;
    RingState(std::shared_ptr<Backend::Impl> b, std::shared_ptr<Buffer> buf, u64 size, u64 prefix, u64 granularity)
        : backend(std::move(b)), buffer(std::move(buf)), allocator(size, granularity), prefix_size(prefix) {}
};

} // namespace

struct Ring::Impl {
    std::shared_ptr<RingState> state;
    u64 last_size = 0;   // the last Map's size
    u64 last_offset = 0; // and offset
};

Ring::Ring(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Ring::~Ring() = default;

const std::shared_ptr<Buffer>& Ring::GetBuffer() const {
    return impl_->state->buffer;
}
u64 Ring::Size() const {
    return impl_->state->allocator.capacity();
}

Result<RingAllocation> Ring::Map(u64 size, u64 alignment) {
    RingState& state = *impl_->state;
    if (alignment != 0 && state.prefix_size % alignment != 0) {
        return Error{"Ring::Map: the reserved prefix is not a multiple of the alignment"};
    }
    std::unique_lock lock(state.mutex);
    bool fresh = false;  // completed_seen was read from the device during this Map
    for (;;) {
        const core::RingAllocator::Reservation r = state.allocator.TryMap(size, alignment, state.completed_seen);
        if (r.status == core::RingAllocator::Status::Ok) {
            impl_->last_size = size;
            impl_->last_offset = state.prefix_size + r.offset;
            RingAllocation allocation;
            allocation.data = state.buffer->Mapped().subspan(impl_->last_offset, size);
            allocation.offset = impl_->last_offset;
            allocation.wrapped = r.wrapped;
            return allocation;
        }
        if (r.status == core::RingAllocator::Status::Failed && fresh) {
            return Error{"Ring::Map: " + r.error};
        }
        if (!fresh) {
            state.completed_seen = std::max(state.completed_seen, state.backend->Completed());
            fresh = true;
            continue;
        }
        lock.unlock();
        const auto wait_start = std::chrono::steady_clock::now();
        state.backend->WaitFor(r.wait_for);
        Tally().ring_waits.fetch_add(1, std::memory_order_relaxed);
        Tally().ring_wait_us.fetch_add(static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now() - wait_start).count()),
                                       std::memory_order_relaxed);
        lock.lock();
        state.completed_seen = std::max(state.completed_seen, state.backend->Completed());
    }
}

Result<void> Ring::Commit(u64 size, u64 host_bytes) {
    RingState& state = *impl_->state;
    if (host_bytes > size) {
        return Error{fmt::format("Ring::Commit: {} host bytes exceed the {} committed bytes", host_bytes, size)};
    }
    if (size > impl_->last_size) {
        return Error{fmt::format("Ring::Commit: {} bytes, but the last Map reserved {}", size, impl_->last_size)};
    }
    const ThreadState* thread_state = ThisThreadState(*state.backend);
    Recorder::Impl* recorder = thread_state != nullptr ? thread_state->open : nullptr;
    if (recorder == nullptr) {
        return Error{"Ring::Commit: the calling thread has no open recorder to attach the space to"};
    }
    u64 id = 0;
    bool hook = false;
    {
        std::lock_guard lock(state.mutex);
        id = state.allocator.Commit(size);
        if (id != 0) {
            if (state.last_recorder == recorder && state.last_index < state.pending.size() &&
                state.pending[state.last_index].first == recorder) {
                state.pending[state.last_index].second.push_back(id);
            } else {
                auto it = std::find_if(state.pending.begin(), state.pending.end(),
                                       [&](const auto& p) { return p.first == recorder; });
                if (it == state.pending.end()) {
                    std::vector<u64> ids;
                    ids.reserve(256);  // (a recording's commits: no reallocation draw after draw)
                    state.pending.emplace_back(recorder, std::move(ids));
                    it = std::prev(state.pending.end());
                    hook = true;
                }
                it->second.push_back(id);
                state.last_recorder = recorder;
                state.last_index = static_cast<std::size_t>(it - state.pending.begin());
            }
        }
    }
    if (id == 0) {
        return Result<void>{};
    }
    // VMA rounds the flush to cache atoms. The allocator above still owns every atom of the full span.
    if (host_bytes != 0) state.buffer->Flush(impl_->last_offset, host_bytes);
    if (hook) {
        recorder->on_submit.push_back([weak = std::weak_ptr<RingState>(impl_->state), recorder](TimelineValue value) {
            if (std::shared_ptr<RingState> state = weak.lock()) {
                std::lock_guard lock(state->mutex);
                const auto it = std::find_if(state->pending.begin(), state->pending.end(),
                                             [&](const auto& p) { return p.first == recorder; });
                if (it != state->pending.end()) {
                    for (const u64 span : it->second) {
                        state->allocator.Stamp(span, value);
                    }
                    state->pending.erase(it);
                    state->last_recorder = nullptr;  // (the indices behind it moved)
                }
            }
        });
    }
    return Result<void>{};
}

// The CPU writes vertex/index data directly into its ring. The upload heap prefers uncached memory; on an ARM32
// PowerVR integrated GPU, prefer cached memory for this data when the physical device actually has it. VMA's random
// host-access choice still falls back to another compatible host-visible type. Uniforms, tables and copy sources
// keep the upload path: frequent small writes can cost more to flush when the cached type is not coherent.
// MH4N_RING_MEMORY=host|device overrides the preference on any device.
static bool RingInHostMemory(const Backend::Impl& backend, BufferUsage usage) {
    core::RingMemoryDevice device;
#if defined(__ANDROID__) && defined(__arm__) && !defined(__aarch64__)
    device.android_arm32 = true;
#endif
    const VkPhysicalDeviceProperties* properties = nullptr;
    vmaGetPhysicalDeviceProperties(backend.device->allocator, &properties);
    device.vendor_id = properties->vendorID;
    device.integrated = properties->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    const VkPhysicalDeviceMemoryProperties* memory = nullptr;
    vmaGetMemoryProperties(backend.device->allocator, &memory);
    constexpr VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (u32 i = 0; i < memory->memoryTypeCount; ++i) {
        device.has_cached_host_memory |= (memory->memoryTypes[i].propertyFlags & wanted) == wanted;
    }
    const char* environment = std::getenv("MH4N_RING_MEMORY");
    return core::PreferCachedRingMemory(usage, environment != nullptr ? environment : "", device);
}

Result<std::unique_ptr<Ring>> Backend::CreateRing(u64 size, BufferUsage usage, std::string name, u64 prefix_size) {
    if (size == 0 || prefix_size > std::numeric_limits<u64>::max() - size) {
        return Error{"CreateRing: invalid capacity or prefix size"};
    }
    BufferDesc desc;
    desc.size = size + prefix_size;
    desc.heap = Heap::Upload;
    desc.usage = usage;
    desc.name = std::move(name);
    const bool prefer_cached = RingInHostMemory(*impl_, usage);
    t_ring_in_host_memory = prefer_cached;
    Result<std::shared_ptr<Buffer>> buffer = CreateBuffer(desc);
    t_ring_in_host_memory = false;
    bool upload_fallback = false;
    if (!buffer.ok() && prefer_cached) {
        MH4N_LOG(Warning, "RHI", "rhi: ring \"{}\": cached allocation failed ({}); retrying the upload heap",
                 desc.name, buffer.error());
        buffer = CreateBuffer(desc);
        upload_fallback = true;
    }
    if (!buffer.ok()) {
        return Error{buffer.error()};
    }
    const ::plume::VulkanBuffer* allocated = (*buffer)->impl().vulkan();
    VkMemoryPropertyFlags flags = 0;
    vmaGetAllocationMemoryProperties(impl_->device->allocator, allocated->allocation, &flags);
    const u64 granularity = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0
                               ? 1 : std::max<u64>(impl_->limits.nonCoherentAtomSize, 1);
    if (prefix_size % granularity != 0) {
        return Error{fmt::format("ring \"{}\": reserved prefix {} is not aligned to the noncoherent cache atom {}",
                                 desc.name, prefix_size, granularity)};
    }
    MH4N_LOG(Info, "RHI",
             "rhi: ring \"{}\": {} bytes, cached preference={}, upload fallback={}, memory type {} flags {:#x} "
             "(cached={} coherent={} device local={}), reservation granularity {}",
             desc.name, desc.size, prefer_cached, upload_fallback, allocated->allocationInfo.memoryType, flags,
             (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0, (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0,
             (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0, granularity);
    auto impl = std::make_unique<Ring::Impl>();
    impl->state = std::make_shared<RingState>(impl_, *buffer, size, prefix_size, granularity);
    return std::make_unique<Ring>(std::move(impl));
}

} // namespace mh4n::gpu::rhi
