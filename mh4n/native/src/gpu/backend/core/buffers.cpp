// Buffers and ring buffers (N2-26).
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <fmt/format.h>

#include "gpu/backend/core/impl.h"
#include "gpu/backend/core/ring_alloc.h"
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
            if (offset + size <= capacity_) {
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
        if (offset + size <= tail) {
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
    span.end = open_offset_ + used;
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

void Buffer::Flush(u64 offset, u64 size) const {
    // (render2: nothing to do on coherent memory, without the allocator's call: three times a draw on the rings)
    static const bool skip = Render2On("MH4N_COHERENT_SKIP");  // (render2; 0: the allocator's call every time)
    if (impl_->mapped != nullptr && !(skip && impl_->coherent) && offset < impl_->desc.size) {
        Backend::Impl& backend = *impl_->backend;
        vmaFlushAllocation(backend.device->allocator, impl_->vulkan()->allocation, offset,
                           std::min(size, impl_->desc.size - offset));
    }
}

void Buffer::Invalidate(u64 offset, u64 size) const {
    if (impl_->mapped != nullptr && !impl_->coherent && offset < impl_->desc.size) {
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
        VkMemoryPropertyFlags flags = 0;
        vmaGetAllocationMemoryProperties(impl_->device->allocator, impl->vulkan()->allocation, &flags);
        impl->coherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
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
    RingState(std::shared_ptr<Backend::Impl> b, std::shared_ptr<Buffer> buf, u64 size)
        : backend(std::move(b)), buffer(std::move(buf)), allocator(size) {}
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
    std::unique_lock lock(state.mutex);
    bool fresh = false;  // completed_seen was read from the device during this Map
    for (;;) {
        const core::RingAllocator::Reservation r = state.allocator.TryMap(size, alignment, state.completed_seen);
        if (r.status == core::RingAllocator::Status::Ok) {
            impl_->last_size = size;
            impl_->last_offset = r.offset;
            RingAllocation allocation;
            allocation.data = state.buffer->Mapped().subspan(r.offset, size);
            allocation.offset = r.offset;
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

Result<void> Ring::Commit(u64 size) {
    RingState& state = *impl_->state;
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
    state.buffer->Flush(impl_->last_offset, size); // a no-op on coherent memory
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

// Where a ring that the GPU reads from (vertices, uniforms, tables: not a copy's source) lives. MH4N_RING_MEMORY=host:
// the host's cached memory, read by the GPU across the bus at its draws; else (device, the default) the memory the
// driver offers for uploads, which on a discrete card with a resizable BAR is the card's own: the renderer's writes of a
// draw's vertices and uniforms there go across the bus as they are made.
static bool RingInHostMemory(BufferUsage usage) {
    static const bool host = [] {
        const char* v = std::getenv("MH4N_RING_MEMORY");
        return v != nullptr && std::string_view(v) == "host";
    }();
    return host && !HasUsage(usage, BufferUsage::Transfer);
}

Result<std::unique_ptr<Ring>> Backend::CreateRing(u64 size, BufferUsage usage, std::string name, u64 tail_bytes) {
    BufferDesc desc;
    desc.size = size + tail_bytes;
    desc.heap = Heap::Upload;
    desc.usage = usage;
    desc.name = std::move(name);
    t_ring_in_host_memory = RingInHostMemory(usage);
    Result<std::shared_ptr<Buffer>> buffer = CreateBuffer(desc);
    t_ring_in_host_memory = false;
    if (!buffer.ok()) {
        return Error{buffer.error()};
    }
    auto impl = std::make_unique<Ring::Impl>();
    impl->state = std::make_shared<RingState>(impl_, *buffer, size);
    return std::make_unique<Ring>(std::move(impl));
}

} // namespace mh4n::gpu::rhi
