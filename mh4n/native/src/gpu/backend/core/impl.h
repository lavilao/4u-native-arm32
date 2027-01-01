// The private state of the core (N2-26): what rhi.h's pimpl classes hold. The other modules of the
// backend (targets/, sync/, readback/, state/) include this header and never edit it; each keeps its
// per-backend state in its own slot of Backend::Impl (a pointer to a type it defines, made on first use
// with its own deleter), so the core links without them. Nothing outside native/src/gpu/backend/ includes it.
#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gpu/backend/core/policy.h"
#include "mh4n/render2.h"
#include "gpu/backend/rhi.h"
#include "gpu/backend/vulkan_access.h"
#include "plume_vulkan.h"

#ifndef MH4N_RHI_CHECKS
#error "MH4N_RHI_CHECKS is a public compile definition of mh4n_gpu_backend_core: link that module"
#endif

namespace mh4n::gpu::rhi {

// ---- Instance ------------------------------------------------------------------------------------

struct Instance::Impl {
    ~Impl();
    std::unique_ptr<::plume::RenderInterface> interface; // a ::plume::VulkanInterface
    std::vector<std::string> enabled_extensions;
    std::unique_ptr<DebugMessageHandler> debug_handler; // the messenger's user data
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;

    ::plume::VulkanInterface* vulkan() const { return static_cast<::plume::VulkanInterface*>(interface.get()); }
};

// ---- The per-backend state of the other modules --------------------------------------------------

// Types the owner module defines (targets/, sync/, readback/, state/); only declared here. A slot is made
// by its owner on first use, with its own deleter, and is destroyed before the device.
struct TargetsData;
struct SyncData;
struct ReadbackData;
struct StateData;
// The same for the per-recorder state of the other modules (Recorder::Impl::targets and ::state).
struct RecorderTargetsData;
struct RecorderStateData;
template <typename T> using Slot = std::unique_ptr<T, void (*)(T*)>;

// ---- Backend -------------------------------------------------------------------------------------

// The owner rule's bookkeeping for one thread.
struct ThreadState {
    Recorder::Impl* open =
        nullptr;           // the thread's open recorder, if any (the last one begun when a breach let two be open)
    u32 open_count = 0;    // recorders begun on the thread and neither submitted nor dropped
    u64 next_sequence = 0; // the sequence number of the next recorder the thread begins
    u64 last_submitted_sequence = 0; // the highest sequence number of a submitted recorder
    std::thread::id id;              // (render2) the thread's, for Backend::Impl::fast_thread (ThisThreadState)
};

struct PendingFence {
    TimelineValue value = 0;
    std::unique_ptr<::plume::RenderCommandFence> fence;
};
struct InFlightList {
    TimelineValue value = 0;
    std::unique_ptr<::plume::RenderCommandList> list;
};

struct Backend::Impl : std::enable_shared_from_this<Backend::Impl> {
    ~Impl();

    std::shared_ptr<Instance> instance;
    Capabilities caps;
    std::vector<std::string> enabled_extensions;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    bool present_wait_available = false;
    bool display_timing_available = false;
    bool present_wait_measures_display = false;
    // A pass may begin with a clear as its load op (plume patches 17 and 20: LoadOp::DontCare's colour and a depth clear
    // over the render area). Off on an Adreno with a Vulkan 1.1 driver (ClearLoadOpsFor, device.cpp): there such a pass
    // loads its attachments, and its depth clear is a clear command inside it.
    bool clear_load_ops = true;
    // Every pass's render area the whole of its attachments, its viewport and scissor still its own box (WholeRenderAreaFor,
    // device.cpp: an Adreno on a Vulkan 1.1 driver, the bloom's small passes beside each other in one target)
    bool whole_render_area = false;
    VkPhysicalDeviceLimits limits = {};
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;

    // The device, the one queue and its submit lock (the vendored backend's per-queue mutex).
    std::unique_ptr<::plume::RenderDevice> device_owner;
    ::plume::VulkanDevice* device = nullptr;
    std::unique_ptr<::plume::RenderCommandQueue> queue_owner;
    ::plume::VulkanCommandQueue* queue = nullptr;
    std::mutex* queue_mutex = nullptr;
    u32 queue_family = 0;
    VkQueue vk_queue = VK_NULL_HANDLE;

    // Submission. Values are assigned and the work submitted under `submit_mutex` (taken before the queue
    // mutex, never the other way), so signalled values rise in submission order. With the `timeline` bit
    // the completed value is the timeline semaphore's counter; without it each submission has a fence and
    // `fence_completed` follows them in order.
    std::unique_ptr<::plume::RenderCommandSemaphore> timeline_owner;
    VkSemaphore timeline = VK_NULL_HANDLE;
    std::mutex submit_mutex;
    std::atomic<TimelineValue> last_submitted{0};
    std::mutex fence_mutex;
    std::deque<PendingFence> pending_fences;
    std::vector<std::unique_ptr<::plume::RenderCommandFence>> free_fences;
    std::atomic<TimelineValue> fence_completed{0};
    // VK_ERROR_DEVICE_LOST was seen (DeviceLost, submit.cpp): the waits return at once from then on
    std::atomic<bool> device_lost{false};
    void DeviceLost(const char* where, VkResult result);

    // Command lists: reused once the value they were submitted with has passed.
    std::mutex list_mutex;
    std::vector<std::unique_ptr<::plume::RenderCommandList>> free_lists;
    std::deque<InFlightList> in_flight_lists;

    // The owner rule.
    std::mutex thread_mutex;
    std::unordered_map<std::thread::id, ThreadState> threads;  // (entries are never erased: their addresses hold)
    // (render2) the entry of the thread that asked ThisThreadState last: the renderer, nearly always; read without a lock
    // or a thread-local (an emulated one on Android before API 29: a function call per access, two a call, at every
    // ring commit and image use of every draw). An entry's `id` never changes once it is published here.
    std::atomic<ThreadState*> fast_thread{nullptr};
    // A number no other backend of the process had (OpenRecorderOfThisThread's cache tells backends apart by it, as a
    // new backend can come at the address of one destroyed).
    const u64 serial = [] {
        static std::atomic<u64> next{0};
        return next.fetch_add(1, std::memory_order_relaxed) + 1;
    }();

    // The framebuffers of passes with no attachments, by size (kept for the backend's life).
    std::mutex framebuffer_mutex;
    std::map<std::pair<u32, u32>, std::unique_ptr<::plume::RenderFramebuffer>> framebuffers;

    // The other modules' slots. Declared last: destroyed first.
    Slot<TargetsData> targets{nullptr, nullptr};
    Slot<SyncData> sync{nullptr, nullptr};
    Slot<ReadbackData> readback{nullptr, nullptr};
    Slot<StateData> state{nullptr, nullptr};

    TimelineValue Completed();
    void WaitFor(TimelineValue value);
};

// ---- Recorder ------------------------------------------------------------------------------------

// The calling thread's ThreadState in `backend`, without the thread map's lock once found (the rings and the
// binding arena ask at every draw). Only the thread itself writes its entry's `open`. Null until the thread has
// begun a recorder on that backend.
inline ThreadState* ThisThreadState(Backend::Impl& backend) {
    static const bool fast_on = Render2On("MH4N_FAST_THREAD");  // (render2; 0: the thread-local way only, as before)
    if (ThreadState* fast = fast_on ? backend.fast_thread.load(std::memory_order_acquire) : nullptr;
        fast != nullptr && fast->id == std::this_thread::get_id()) {
        return fast;
    }
    thread_local u64 cached_serial = 0;
    thread_local ThreadState* cached = nullptr;
    if (cached_serial != backend.serial) {
        std::lock_guard lock(backend.thread_mutex);
        const auto it = backend.threads.find(std::this_thread::get_id());
        if (it == backend.threads.end()) {
            return nullptr;
        }
        cached_serial = backend.serial;
        cached = &it->second;
        cached->id = it->first;
    }
    backend.fast_thread.store(cached, std::memory_order_release);
    return cached;
}

struct Recorder::Impl {
    ~Impl();

    std::shared_ptr<Backend::Impl> backend;
    std::unique_ptr<::plume::RenderCommandList> list; // a ::plume::VulkanCommandList
    std::thread::id thread;
    u64 sequence = 0;      // among the recorders of `thread`, in the order they were begun
    bool counted = false;  // counted in the thread's open_count
    bool internal = false; // made by the backend itself (ReadBuffer): outside the per-thread rules

    // The waits the submission must cover (clause 2 of the owner rule): the targets module appends the
    // wait of a hand-over when the thread first records on or samples the image. Value and stage.
    std::vector<Wait> required_waits;

    // Called with the submission's value when the recorder is submitted, or with 0 when it is dropped.
    // Rings and binding arenas stamp the space and the sets they gave this recorder with it.
    std::vector<std::function<void(TimelineValue)>> on_submit;

    // The other modules' per-recorder state, in the pattern of Backend::Impl's slots: a pointer to a type the
    // owner defines (targets/: the open pass, its attachments, the feedback copies of the recorder; state/:
    // what N2-13 tracks), made by the owner on first use with its own deleter and released where `on_submit`
    // runs: when the recorder is submitted (after the hooks) or dropped. They are destroyed before the
    // command list is returned to the pool.
    Slot<RecorderTargetsData> targets{nullptr, nullptr};
    Slot<RecorderStateData> state{nullptr, nullptr};

    // The pass state.
    bool in_pass = false;                     // a pass is open (BeginPass or the targets module's BeginTargetPass)
    bool attachmentless_pass = false;         // the open pass is BeginPass's: its end owes core::AttachmentlessPassEnded
    const Pipeline::Impl* pipeline = nullptr; // the pipeline last set
    // What this command buffer has bound already, so that a call that would bind the same again is skipped (each one
    // is driver work, and the renderer makes them at every draw): the graphics sets by index with their dynamic
    // offsets, the viewport and the scissor. A pipeline whose set shapes differ forgets the sets; a pass that sets
    // its own viewport and scissor (BeginPass, BeginTargetPass) forgets those.
    struct BoundSet {
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::array<u32, 4> offsets{};
        u32 offset_count = 0;
    };
    std::array<BoundSet, 4> bound_sets{};
    bool viewport_known = false, scissor_known = false;
    Viewport viewport{};
    Rect scissor{};
    // The vertex and index buffers bound, the same way: the renderer binds them at every draw, mostly the same ring
    // again (the index ring at offset 0 with the draw's first index, DrawComposer::Draw). Bindings stay in a command
    // buffer across passes and pipelines.
    struct BoundBuffers {
        std::array<VkBuffer, kMaxVertexBindings> vertex{};
        std::array<u64, kMaxVertexBindings> vertex_offset{};
        u32 vertex_known = 0;  // (a bit a binding)
        VkBuffer index = VK_NULL_HANDLE;
        u64 index_offset = 0;
        IndexType index_type = IndexType::U16;
        bool index_known = false;
    };
    BoundBuffers buffers{};

    // The prelude (Recorder::BeginPrelude), made at its first use: between BeginPrelude and EndPrelude it is `list`
    // and the fields above are its own, while `other` holds the main command list and the fields above are kept in
    // `other_state`; the swap goes back at EndPrelude.
    struct ListState {
        bool in_pass = false, attachmentless_pass = false;
        const Pipeline::Impl* pipeline = nullptr;
        std::array<BoundSet, 4> bound_sets{};
        bool viewport_known = false, scissor_known = false;
        Viewport viewport{};
        Rect scissor{};
        BoundBuffers buffers{};
    };
    std::unique_ptr<::plume::RenderCommandList> other;
    ListState other_state;
    bool has_prelude = false, in_prelude = false;
    void SwapLists() {
        std::swap(list, other);
        ListState current{in_pass, attachmentless_pass, pipeline, bound_sets, viewport_known, scissor_known, viewport, scissor,
                          buffers};
        in_pass = other_state.in_pass;
        attachmentless_pass = other_state.attachmentless_pass;
        pipeline = other_state.pipeline;
        bound_sets = other_state.bound_sets;
        viewport_known = other_state.viewport_known;
        scissor_known = other_state.scissor_known;
        viewport = other_state.viewport;
        scissor = other_state.scissor;
        buffers = other_state.buffers;
        other_state = current;
    }

    ::plume::VulkanCommandList* vulkan_list() const { return static_cast<::plume::VulkanCommandList*>(list.get()); }
};

// ---- Resources -----------------------------------------------------------------------------------

struct Buffer::Impl {
    ~Impl();
    std::shared_ptr<Backend::Impl> backend;
    std::unique_ptr<::plume::RenderBuffer> buffer; // a ::plume::VulkanBuffer
    BufferDesc desc;
    u8* mapped = nullptr; // the whole buffer, for the Upload and Readback heaps
    bool coherent = false; // (render2) its memory is host-coherent: Flush and Invalidate have nothing to do

    ::plume::VulkanBuffer* vulkan() const { return static_cast<::plume::VulkanBuffer*>(buffer.get()); }
};

// (render2) A number for each distinct set shape, and one for each distinct list of them (a pipeline's), the same for
// equal ones in the whole process: the recorder compares these instead of the shapes' slot vectors (at every set bound
// and every pipeline change of every draw).
u32 SetShapeId(const BindingSetDesc& desc);
u32 SetShapesId(const std::vector<BindingSetDesc>& sets);

struct BindingSet::Impl {
    std::shared_ptr<Backend::Impl> backend;
    std::unique_ptr<::plume::RenderDescriptorSet> set;
    BindingSetDesc desc;
    u32 shape_id = 0;       // (render2) SetShapeId(desc)
    u32 dynamic_count = 0;  // (render2) its UniformBufferDynamic slots
};

struct Pipeline::Impl {
    std::shared_ptr<Backend::Impl> backend;
    std::unique_ptr<::plume::RenderPipelineLayout> layout;
    std::unique_ptr<::plume::RenderPipeline> pipeline; // destroyed before the layout
    bool compute = false;
    std::vector<BindingSetDesc> sets;
    u32 sets_id = 0;               // (render2) SetShapesId(sets)
    std::vector<u32> set_shape_ids;  // (render2) SetShapeId of each
};

// ---- Functions the other modules use -------------------------------------------------------------

// The owner-rule checks exist only with MH4N_RHI_CHECKS.
#if MH4N_RHI_CHECKS
inline constexpr bool kRhiChecks = true;
#else
inline constexpr bool kRhiChecks = false;
#endif

namespace core {

// Submits a recorder's command list with `waits` (each keeps its own stage) and returns the value its
// completion signals. The one path every Submit takes, through the submit lock; checks the order and the
// required waits when MH4N_RHI_CHECKS is on. Without the `timeline` bit a wait is not submitted: the
// caller has already waited for its value on the CPU (N2-28).
TimelineValue SubmitRecorder(Backend::Impl& backend, Recorder&& recorder, std::span<const Wait> waits);

// A new recorder on the calling thread (what BeginRecording does).
Recorder MakeRecorder(const std::shared_ptr<Backend::Impl>& backend, bool internal);

// A command list from the pool (the GPU has passed its last submission) or a new one, begun.
std::unique_ptr<::plume::RenderCommandList> TakeCommandList(Backend::Impl& backend);

// The framebuffer of a pass with no attachments of that size.
::plume::RenderFramebuffer* ZeroAttachmentFramebuffer(Backend::Impl& backend, u32 width, u32 height);

// After the render pass of a pass with no attachments has ended (EndPass, or the targets module's Settle if it ends one): clears
// `attachmentless_pass` and records the memory barrier that makes the pass's storage writes visible to what follows (N2-12).
void AttachmentlessPassEnded(Recorder::Impl& recorder);

// (render4) The compute stage among the destination stages of the image barriers (targets/layouts.cpp's ImageBarrier)
// and of the attachmentless pass's barrier: 0, or VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT with MH4N_IMAGE_COMPUTE=1 (an
// A/B aid). No compute shader of the renderer touches one of its images except the readback's, which orders the image's
// earlier writes before its dispatch with a barrier of its own (readback.cpp); the compute stage stays in their sources.
VkPipelineStageFlags ImageBarrierComputeStage();

// A binding set of the given shape. `buffers_only` is what Backend::CreateBindingSet passes: a shape with
// images, samplers or texel buffers is refused there and made through here by the targets module.
Result<std::shared_ptr<BindingSet>> MakeBindingSet(const std::shared_ptr<Backend::Impl>& backend,
                                                   const BindingSetDesc& desc, bool buffers_only);

// A pipeline layout of the vendored backend for these set shapes (set index = position).
std::unique_ptr<::plume::RenderPipelineLayout> MakePipelineLayout(Backend::Impl& backend,
                                                                  const std::vector<BindingSetDesc>& sets);

// The stage group of the vendored backend for a Stage.
::plume::RenderBarrierStages ToPlumeStages(Stage stage);

} // namespace core
} // namespace mh4n::gpu::rhi
