// The PICA's command lists decoded ahead, on a thread of their own (render2; docs/research/mhxx-perf.md, Round 5).
//
// With the renderer on its own thread (gpu/queue), the renderer thread decoded every command list itself: the command
// processor's register writes, uniform uploads and draws were a sixth of its time on a Moto g06, the thread the frame
// waits for. Here the queue tells the renderer of each list submission and PICA register write as it queues them
// (gpu::AheadGpu, on the queue's caller's thread), and a decoding thread ("mh4n-pica") runs a command processor of its
// own over them in that order, at once, while the renderer is still on earlier work. Each command's outcome is a record
// of its draws, each with what the draw reads of the processor's state (every register, the shader setups and tables
// that changed, the small states), and its interrupts. When the renderer thread gets to the command (Execute, WriteReg)
// it replays the outcome: each draw's state into a copy of the processor's state (the mirror), then the draw on it as
// before, and each interrupt signalled where it falls among the draws. The draws, their order, the state each one sees and
// the interrupts' order are the same as decoding on the renderer thread; only the decoding moved.
//
// Without the queue (no AheadGpu calls: the runner's deterministic runs, --render-thread off) nothing changes: the renderer
// decodes as before. MH4N_PICA_AHEAD=0 (or MH4N_RENDER2=0): the same with the queue.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "gpu/cpuvertex/cpu_vertex.h"
#include "gpu/cpuvertex/primitive_assembly.h"
#include "gpu/cpuvertex/triangle_batch.h"
#include "gpu/pica/backend.h"
#include "gpu/pica/command_processor.h"
#include "gpu/pica/state.h"
#include "mh4n/gpu.h"
#include "mh4n/types.h"

namespace mh4n::gpu::native {

class PicaFront final : private pica::Backend {
public:
    // One command's outcome (records: its draws and interrupts, in order, then the registers after it).
    struct Outcome {
        u64 seq = 0;
        std::vector<u8> bytes;
    };

    PicaFront(Host& host, bool register_log);
    ~PicaFront() override;
    PicaFront(const PicaFront&) = delete;
    PicaFront& operator=(const PicaFront&) = delete;

    // The queue's caller's thread, in the queue's order: a command list at physical `paddr` (Execute's SubmitCmdList), a
    // write of PICA register `id` (WriteReg's).
    void PushList(u32 paddr, u32 size);
    void PushRegister(u32 id, u32 value);
    // ... a GX command that writes guest memory, its physical ranges (`all`: anywhere): what is decoded after it waits
    // for WriteDone(the serial returned) where it reads those ranges (FrontHost). WriteDone: the renderer thread, once the
    // command has run, in the queue's order.
    u64 PushWrite(std::vector<std::pair<u32, u32>> ranges, bool all);
    void WriteDone(u64 serial);
    // the decoding thread's waits for a write (front_write_waits) and their time
    u64 write_waits() const { return write_waits_.load(std::memory_order_relaxed); }
    u64 write_wait_ns() const { return write_wait_ns_.load(std::memory_order_relaxed); }

    // The renderer thread: the next command's outcome, waited for. Recycle gives its buffer back.
    std::unique_ptr<Outcome> Take();
    void Recycle(std::unique_ptr<Outcome> outcome);

    // The renderer thread, at a point where nothing is being pushed (the queue's synchronous calls: LoadInitState,
    // TakeRegisterWrites): the decoding thread's processor once everything pushed so far has been decoded and taken.
    pica::CommandProcessor& IdleProcessor();
    // ... and after changing its state that way (LoadInitState): every part of the state goes with the next draw.
    void StateReplaced();

    // A draw's CPU path, run on the decoding thread (MH4N_PICA_AHEAD_CPU; off: `present` false and the renderer runs it as
    // before): why the draw takes it (the decoding thread's assembler's view, CpuPathReason), and when it does, the run's
    // outcome and the triangles the primitive assembler made of it (each draw's vertex and geometry programs run there,
    // a tenth of the Moto's renderer in a quest).
    struct CpuResult {
        bool present = false;
        cpuvertex::CpuReason reason = cpuvertex::CpuReason::None;
        bool ran = false;
        cpuvertex::RunStatus status = cpuvertex::RunStatus::Ok;
        u64 vertices = 0, draws = 0, unhandled = 0, load_failed = 0;  // the runner's counters this draw added
        u32 count = 0;                                             // triangles' vertices
        const cpuvertex::HardwareVertex* triangles = nullptr;       // (into the outcome)
    };

    // The renderer thread: `outcome` replayed onto `mirror` (the processor's state as each draw saw it): `draw(call, cpu)`
    // for each draw (its `state` the mirror, its list serial in `list_serial`), `signal(id, delay_ns)` for each interrupt,
    // in their order. False when the outcome is not one this file wrote (nothing more is replayed then).
    static bool Replay(const Outcome& outcome, pica::PicaState& mirror, u32& list_serial,
                       const std::function<void(const pica::DrawCall&, const CpuResult&)>& draw,
                       const std::function<void(Interrupt, u64)>& signal);

private:
    enum class Record : u32 { Draw = 1, Interrupt = 2, Registers = 3 };
    enum class Kind : u8 { List, Register, Write };
    struct Request {
        Kind kind = Kind::List;
        u32 a = 0, b = 0;  // list: paddr, size; register: id, value
        u64 serial = 0;    // write: PushWrite's
        bool all = false;  // write: anywhere
        std::vector<std::pair<u32, u32>> ranges;  // write: [begin, end) physical
    };
    struct PendingWrite {
        u64 serial = 0;
        bool all = false;
        std::vector<std::pair<u32, u32>> ranges;
    };

    // The processor's host: the real one, but its interrupts recorded into the outcome (signalled at replay).
    class FrontHost final : public Host {
    public:
        FrontHost(Host& real, PicaFront& front) : real_(real), front_(front) {}
        // (every read of guest memory the decoding thread makes: after the pending writes to it, WaitWrites)
        u8* PhysicalPointer(u32 paddr, u32 size) override {
            front_.WaitWrites(paddr, size, true);
            return real_.PhysicalPointer(paddr, size);
        }
        std::optional<u32> VirtualToPhysical(u32 vaddr) override { return real_.VirtualToPhysical(vaddr); }
        u8* GuestPointer(u32 vaddr, u32 size) override {
            const std::optional<u32> p = real_.VirtualToPhysical(vaddr);
            front_.WaitWrites(p.value_or(0), size, p.has_value());
            return real_.GuestPointer(vaddr, size);
        }
        void SignalInterrupt(Interrupt id, u64 delay_ns) override;
        u64 InterruptDelayNs() const override { return real_.InterruptDelayNs(); }
        void Post(std::function<void()> work) override { real_.Post(std::move(work)); }
        void* CodeSymbol(const char* name) override { return real_.CodeSymbol(name); }

    private:
        Host& real_;
        PicaFront& front_;
    };

    void Draw(const pica::DrawCall& call) override;  // (the processor's: the draw's record)
    // The decoding thread, before reading [paddr, paddr + size) (`known` false: a place that is not physical memory, after
    // every pending write): waits for the pending writes to it that have not run yet.
    void WaitWrites(u32 paddr, u32 size, bool known);
    void Run();
    void Put(Record kind, const void* data, size_t bytes);
    template <typename T>
    void PutValue(const T& v) {
        const size_t at = out_->bytes.size();
        out_->bytes.resize(at + sizeof(T));
        std::memcpy(out_->bytes.data() + at, &v, sizeof(T));
    }
    void PutBytes(const void* data, size_t bytes) {
        const size_t at = out_->bytes.size();
        out_->bytes.resize(at + bytes);
        std::memcpy(out_->bytes.data() + at, data, bytes);
    }
    void PutSetup(const pica::ShaderSetup& s, u64 (&sent)[3], bool clear_written);

    FrontHost host_;
    pica::CommandProcessor processor_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable work_cv_, done_cv_;
    std::deque<Request> requests_;
    std::deque<std::unique_ptr<Outcome>> outcomes_;
    std::vector<std::unique_ptr<Outcome>> spare_;
    bool busy_ = false, stopping_ = false;
    // the writes (PushWrite): numbered as pushed; run (WriteDone) up to writes_done_; the decoding thread's list of those
    // pushed before what it decodes that may not have run yet
    u64 writes_pushed_ = 0;
    std::atomic<u64> writes_done_{0};
    std::condition_variable write_cv_;
    std::vector<PendingWrite> pending_writes_;
    std::atomic<u64> write_waits_{0}, write_wait_ns_{0};
    u64 pushed_ = 0, decoded_ = 0, taken_ = 0;
    std::unique_ptr<Outcome> out_;  // (the decoding thread's: the outcome being written)
    // the serials of the shader setups' parts last sent (vs, gs: uniforms, program, swizzle), so each goes once a change
    u64 sent_vs_[3] = {~0ull, ~0ull, ~0ull}, sent_gs_[3] = {~0ull, ~0ull, ~0ull};
    // the CPU path (CpuResult): the runner and the primitive assembler as the renderer had them, every draw seen in order
    bool cpu_ = false;
    cpuvertex::CpuVertexRunner runner_;
    cpuvertex::PrimitiveAssembler assembler_;
    cpuvertex::TriangleBatch batch_;
    cpuvertex::Counters seen_{};
};

}  // namespace mh4n::gpu::native
