// The PICA's command lists decoded ahead (pica_front.h).
#include "gpu/native/pica_front.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#if defined(__linux__)
#include <sched.h>
#endif

#include "mh4n/host_thread_name.h"
#include "mh4n/log.h"
#include "mh4n/render2.h"
#include "pica_native.h"

namespace mh4n::gpu::native {

namespace {

constexpr const char* kLog = "GPU.Ahead";

struct RecordHead {
    u32 kind = 0;
    u32 bytes = 0;  // the payload after this head
};

struct DrawHead {
    pica::DrawKind kind = pica::DrawKind::Arrays;
    u32 sequence = 0;
    u32 vertex_base_address = 0;
    u32 num_vertices = 0;
    u32 vertex_offset = 0;
    u32 index_offset = 0;
    u32 list_serial = 0;
    u8 index_u16 = 0;
    u8 geometry_reconfigured = 0;
};

struct SetupHead {
    u8 program_dirty = 0, swizzle_dirty = 0, uniforms_dirty = 0;
    u8 has_uniforms = 0, has_program = 0, has_swizzle = 0;
    u32 entry_point = 0, biggest_program_size = 0, biggest_swizzle_size = 0;
    u64 program_serial = 0, swizzle_serial = 0, uniforms_serial = 0;
    u64 floats_written[2] = {};
    std::array<bool, 16> uniform_b{};
    std::array<std::array<u8, 4>, 4> uniform_i{};
    pica::PackedAttribute uniform_queue;
};

struct CpuHead {
    u8 present = 0, ran = 0;
    cpuvertex::CpuReason reason = cpuvertex::CpuReason::None;
    cpuvertex::RunStatus status = cpuvertex::RunStatus::Ok;
    u64 vertices = 0, draws = 0, unhandled = 0, load_failed = 0;
    u32 count = 0;
};

struct InterruptRecord {
    Interrupt id{};
    u64 delay_ns = 0;
};

static_assert(std::is_trivially_copyable_v<pica::Gas>);
static_assert(std::is_trivially_copyable_v<pica::ImmediateState>);
static_assert(std::is_trivially_copyable_v<pica::GeometryPipelineState>);
static_assert(std::is_trivially_copyable_v<pica::Vec4f>);

// The proctex tables, in one order (sent whole when any of them changed: 896 words)
template <typename F>
void ForProcTexTables(pica::ProcTex& p, F&& f) {
    f(p.noise_table.data(), p.noise_table.size());
    f(p.color_map_table.data(), p.color_map_table.size());
    f(p.alpha_map_table.data(), p.alpha_map_table.size());
    f(p.color_table.data(), p.color_table.size());
    f(p.color_diff_table.data(), p.color_diff_table.size());
}

class Reader {
public:
    Reader(const u8* p, const u8* end) : p_(p), end_(end) {}
    template <typename T>
    bool Get(T& v) {
        if (static_cast<size_t>(end_ - p_) < sizeof(T)) return false;
        std::memcpy(&v, p_, sizeof(T));
        p_ += sizeof(T);
        return true;
    }
    bool Bytes(void* out, size_t n) {
        if (static_cast<size_t>(end_ - p_) < n) return false;
        std::memcpy(out, p_, n);
        p_ += n;
        return true;
    }
    const u8* at() const { return p_; }

private:
    const u8* p_;
    const u8* end_;
};

bool ReadSetup(Reader& r, pica::ShaderSetup& s) {
    SetupHead h;
    if (!r.Get(h)) return false;
    s.program_dirty = h.program_dirty != 0;
    s.swizzle_dirty = h.swizzle_dirty != 0;
    s.uniforms_dirty = h.uniforms_dirty != 0;
    s.entry_point = h.entry_point;
    s.biggest_program_size = h.biggest_program_size;
    s.biggest_swizzle_size = h.biggest_swizzle_size;
    s.program_serial = h.program_serial;
    s.swizzle_serial = h.swizzle_serial;
    s.uniforms_serial = h.uniforms_serial;
    s.uniform_b = h.uniform_b;
    s.uniform_i = h.uniform_i;
    s.uniform_queue = h.uniform_queue;
    if (h.has_uniforms && !r.Bytes(s.uniform_f.data(), sizeof(s.uniform_f))) return false;
    if (h.has_program) {
        const u32 n = std::min<u32>(h.biggest_program_size, pica::kMaxProgramWords);
        if (!r.Bytes(s.program_code.data(), 4 * size_t{n})) return false;
    }
    if (h.has_swizzle) {
        const u32 n = std::min<u32>(h.biggest_swizzle_size, pica::kMaxSwizzleWords);
        if (!r.Bytes(s.swizzle_data.data(), 4 * size_t{n})) return false;
    }
    return true;
}

}  // namespace

void PicaFront::FrontHost::SignalInterrupt(Interrupt id, u64 delay_ns) {
    if (front_.out_ == nullptr) {  // (not while decoding a command: at once, as the renderer's processor did)
        real_.SignalInterrupt(id, delay_ns);
        return;
    }
    const InterruptRecord rec{id, delay_ns};
    front_.Put(Record::Interrupt, &rec, sizeof rec);
}

PicaFront::PicaFront(Host& host, bool register_log) : host_(host, *this), processor_(host_, *this) {
    processor_.SetRegisterWriteLog(register_log);
    cpu_ = Render2On("MH4N_PICA_AHEAD_CPU");
    // (the renderer's EnsureRenderer does the same for its own runner: the code library's compiled PICA programs)
    const char* native_mode = std::getenv("MH4N_PICA_NATIVE");
    const std::string pica_native = native_mode != nullptr ? native_mode : "on";
    if (cpu_ && pica_native != "off") {
        if (const auto table = reinterpret_cast<PicaNativeTableFunction>(host.CodeSymbol(PICA_NATIVE_TABLE_SYMBOL))) {
            unsigned count = 0, version = 0;
            const PicaNativeEntry* entries = table(&count, &version);
            if (version == PICA_NATIVE_VERSION && entries != nullptr) {
                runner_.SetNativePrograms(entries, count, pica_native == "check");
            }
        }
    }
    thread_ = std::thread([this] { Run(); });
}

PicaFront::~PicaFront() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    work_cv_.notify_all();
    write_cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void PicaFront::PushList(u32 paddr, u32 size) {
    {
        std::lock_guard lock(mutex_);
        Request r;
        r.kind = Kind::List, r.a = paddr, r.b = size;
        requests_.push_back(std::move(r));
        ++pushed_;
    }
    work_cv_.notify_one();
}

void PicaFront::PushRegister(u32 id, u32 value) {
    {
        std::lock_guard lock(mutex_);
        Request r;
        r.kind = Kind::Register, r.a = id, r.b = value;
        requests_.push_back(std::move(r));
        ++pushed_;
    }
    work_cv_.notify_one();
}

u64 PicaFront::PushWrite(std::vector<std::pair<u32, u32>> ranges, bool all) {
    u64 serial = 0;
    {
        std::lock_guard lock(mutex_);
        serial = ++writes_pushed_;
        Request r;
        r.kind = Kind::Write, r.serial = serial, r.all = all, r.ranges = std::move(ranges);
        requests_.push_back(std::move(r));  // (no outcome: not counted in pushed_)
    }
    work_cv_.notify_one();
    return serial;
}

void PicaFront::WriteDone(u64 serial) {
    {
        std::lock_guard lock(mutex_);
        if (serial > writes_done_.load(std::memory_order_relaxed)) {
            writes_done_.store(serial, std::memory_order_release);
        }
    }
    write_cv_.notify_all();
}

void PicaFront::WaitWrites(u32 paddr, u32 size, bool known) {
    if (pending_writes_.empty()) {
        return;
    }
    const u64 done = writes_done_.load(std::memory_order_acquire);
    u64 wait_for = 0;
    size_t keep = 0;
    const u64 begin = paddr, end = u64{paddr} + size;
    for (size_t i = 0; i < pending_writes_.size(); ++i) {
        PendingWrite& w = pending_writes_[i];
        if (w.serial <= done) {
            continue;  // run already
        }
        bool hit = w.all || !known;
        for (size_t k = 0; !hit && k < w.ranges.size(); ++k) {
            hit = w.ranges[k].first < end && begin < w.ranges[k].second;
        }
        if (hit) {
            wait_for = std::max(wait_for, w.serial);
        }
        if (keep != i) {
            pending_writes_[keep] = std::move(w);
        }
        ++keep;
    }
    pending_writes_.resize(keep);
    if (wait_for == 0) {
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    {
        std::unique_lock lock(mutex_);
        write_cv_.wait(lock, [&] { return stopping_ || writes_done_.load(std::memory_order_relaxed) >= wait_for; });
    }
    write_waits_.fetch_add(1, std::memory_order_relaxed);
    write_wait_ns_.fetch_add(
        static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
        std::memory_order_relaxed);
}

std::unique_ptr<PicaFront::Outcome> PicaFront::Take() {
    std::unique_lock lock(mutex_);
    done_cv_.wait(lock, [this] { return !outcomes_.empty(); });
    std::unique_ptr<Outcome> o = std::move(outcomes_.front());
    outcomes_.pop_front();
    ++taken_;
    return o;
}

void PicaFront::Recycle(std::unique_ptr<Outcome> outcome) {
    std::lock_guard lock(mutex_);
    if (spare_.size() < 8) {
        outcome->bytes.clear();
        spare_.push_back(std::move(outcome));
    }
}

pica::CommandProcessor& PicaFront::IdleProcessor() {
    std::unique_lock lock(mutex_);
    done_cv_.wait(lock, [this] { return requests_.empty() && !busy_; });
    return processor_;
}

void PicaFront::StateReplaced() {
    std::lock_guard lock(mutex_);
    for (u64& s : sent_vs_) s = ~0ull;
    for (u64& s : sent_gs_) s = ~0ull;
}

namespace {

// The decoding thread on the slowest cores (MH4N_PICA_CPUS=little, the default; =any: where the system puts it; or a
// hexadecimal mask of CPUs), as the backend's recording thread (deferred.cpp): on a Moto g06 the two big cores are the
// game's and the renderer's, and a third busy thread there took them from both (measured: the game thread 13.6 ms busy a
// frame instead of 10, the quest at 44 FPS instead of 50). It only has to keep ahead of the renderer.
void PlaceDecodingThread() {
#if defined(__linux__)
    const char* env = std::getenv("MH4N_PICA_CPUS");
    const std::string want = env != nullptr ? env : "little";
    if (want == "any") {
        return;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    u32 count = 0;
    if (want == "little") {
        std::vector<long> max_khz;
        for (u32 cpu = 0; cpu < 32; ++cpu) {
            const std::string path = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/cpuinfo_max_freq";
            FILE* f = std::fopen(path.c_str(), "r");
            if (f == nullptr) break;
            long khz = 0;
            if (std::fscanf(f, "%ld", &khz) != 1) khz = 0;
            std::fclose(f);
            max_khz.push_back(khz);
        }
        if (max_khz.empty()) return;
        const long lowest = *std::min_element(max_khz.begin(), max_khz.end());
        const long highest = *std::max_element(max_khz.begin(), max_khz.end());
        if (lowest <= 0 || lowest == highest) return;  // (one kind of core: nothing to choose)
        for (u32 cpu = 0; cpu < max_khz.size(); ++cpu) {
            if (max_khz[cpu] == lowest) {
                CPU_SET(cpu, &set);
                ++count;
            }
        }
    } else {
        const unsigned long mask = std::strtoul(want.c_str(), nullptr, 16);
        for (u32 cpu = 0; cpu < 32; ++cpu) {
            if ((mask >> cpu) & 1) {
                CPU_SET(cpu, &set);
                ++count;
            }
        }
    }
    if (count == 0) return;
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        MH4N_LOG(Warning, kLog, "the decoding thread could not be placed ({})", want);
        return;
    }
    MH4N_LOG(Info, kLog, "the decoding thread on {} CPUs ({})", count, want);
#endif
}

}  // namespace

void PicaFront::Run() {
    SetHostThreadName("mh4n-pica");
    PlaceDecodingThread();
    for (;;) {
        Request req;
        {
            std::unique_lock lock(mutex_);
            work_cv_.wait(lock, [this] { return stopping_ || !requests_.empty(); });
            if (stopping_) {
                return;
            }
            req = std::move(requests_.front());
            requests_.pop_front();
            if (req.kind == Kind::Write) {
                // (in the queue's order: what follows it reads after it, WaitWrites)
                if (req.serial > writes_done_.load(std::memory_order_relaxed)) {
                    pending_writes_.push_back(PendingWrite{req.serial, req.all, std::move(req.ranges)});
                }
                done_cv_.notify_all();  // (IdleProcessor: the requests may be empty now)
                continue;
            }
            busy_ = true;
            if (!spare_.empty()) {
                out_ = std::move(spare_.back());
                spare_.pop_back();
            } else {
                out_ = std::make_unique<Outcome>();
                out_->bytes.reserve(1 << 20);
            }
        }
        out_->seq = decoded_;
        if (req.kind == Kind::List) {
            processor_.SubmitGxCmdList(req.a, req.b);
        } else {
            processor_.WriteHardwareRegister(req.a, req.b);
        }
        // the registers after the command (the renderer's ReadReg of one the lists wrote)
        Put(Record::Registers, processor_.state().regs.data(), sizeof(processor_.state().regs));
        {
            std::lock_guard lock(mutex_);
            ++decoded_;
            outcomes_.push_back(std::move(out_));
            busy_ = false;
        }
        done_cv_.notify_all();
    }
}

void PicaFront::Put(Record kind, const void* data, size_t bytes) {
    PutValue(RecordHead{static_cast<u32>(kind), static_cast<u32>(bytes)});
    PutBytes(data, bytes);
}

void PicaFront::PutSetup(const pica::ShaderSetup& s, u64 (&sent)[3], bool clear_written) {
    SetupHead h;
    h.program_dirty = s.program_dirty;
    h.swizzle_dirty = s.swizzle_dirty;
    h.uniforms_dirty = s.uniforms_dirty;
    h.entry_point = s.entry_point;
    h.biggest_program_size = s.biggest_program_size;
    h.biggest_swizzle_size = s.biggest_swizzle_size;
    h.program_serial = s.program_serial;
    h.swizzle_serial = s.swizzle_serial;
    h.uniforms_serial = s.uniforms_serial;
    (void)clear_written;  // (MHXX's floats-written mask: not in this port's state)
    h.uniform_b = s.uniform_b;
    h.uniform_i = s.uniform_i;
    h.uniform_queue = s.uniform_queue;
    // A part whose serial changed (or that has none: 0) goes whole; one whose serial is the one last sent is the
    // mirror's already (a serial changes with every change of a value).
    h.has_uniforms = s.uniforms_serial == 0 || s.uniforms_serial != sent[0];
    h.has_program = s.program_serial == 0 || s.program_serial != sent[1];
    h.has_swizzle = s.swizzle_serial == 0 || s.swizzle_serial != sent[2];
    PutValue(h);
    if (h.has_uniforms) {
        PutBytes(s.uniform_f.data(), sizeof(s.uniform_f));
        sent[0] = s.uniforms_serial;
    }
    if (h.has_program) {
        PutBytes(s.program_code.data(), 4 * size_t{std::min<u32>(s.biggest_program_size, pica::kMaxProgramWords)});
        sent[1] = s.program_serial;
    }
    if (h.has_swizzle) {
        PutBytes(s.swizzle_data.data(), 4 * size_t{std::min<u32>(s.biggest_swizzle_size, pica::kMaxSwizzleWords)});
        sent[2] = s.swizzle_serial;
    }
}

void PicaFront::Draw(const pica::DrawCall& call) {
    const pica::PicaState& s = *call.state;
    // (the record's size is written once it is complete)
    const size_t head_at = out_->bytes.size();
    PutValue(RecordHead{static_cast<u32>(Record::Draw), 0});
    DrawHead h;
    h.kind = call.kind;
    h.sequence = call.sequence;
    h.vertex_base_address = call.vertex_base_address;
    h.num_vertices = call.num_vertices;
    h.vertex_offset = call.vertex_offset;
    h.index_offset = call.index_offset;
    h.index_u16 = call.index_u16 ? 1 : 0;
    h.geometry_reconfigured = call.geometry_reconfigured ? 1 : 0;
    h.list_serial = processor_.command_lists_processed();
    PutValue(h);
    PutBytes(s.regs.data(), sizeof(s.regs));
    PutBytes(s.dirty.qwords.data(), sizeof(s.dirty.qwords));
    // (the geometry unit's floats written: with the CPU path here, its runner's SyncGsUniforms reads them at the end of
    // this draw and clears them, so the next draw's are those since; a sync that finds nothing to do leaves them, a
    // superset the mirror's reader takes as well. Without it, those since this draw.)
    PutSetup(s.vs, sent_vs_, true);
    PutSetup(s.gs, sent_gs_, !cpu_);
    PutValue(s.lighting.lut_dirty);
    for (u32 t = 0; t < pica::Lighting::kTables; ++t) {
        if ((s.lighting.lut_dirty >> t) & 1u) PutBytes(s.lighting.luts[t].data(), sizeof(s.lighting.luts[t]));
    }
    PutValue(static_cast<u8>(s.fog.lut_dirty ? 1 : 0));
    if (s.fog.lut_dirty) PutBytes(s.fog.lut.data(), sizeof(s.fog.lut));
    PutValue(s.gas);
    PutValue(s.proctex.table_dirty);
    if (s.proctex.table_dirty != 0) {
        ForProcTexTables(const_cast<pica::ProcTex&>(s.proctex), [&](u32* p, size_t n) { PutBytes(p, 4 * n); });
    }
    PutBytes(s.default_attributes.data(), sizeof(s.default_attributes));
    PutValue(s.immediate);
    PutValue(s.geometry);
    // The CPU path here (CpuResult), in the renderer's order: the assembler takes every draw's register side effects, a
    // draw that takes the path is run in full and its stream assembled, any other one is noted (the runner's view of the
    // geometry unit's uniforms, NoteDraw), as the renderer did each draw.
    CpuHead ch;
    ch.present = cpu_ ? 1 : 0;
    if (cpu_) {
        assembler_.ApplyRegisterWrites(s);
        ch.reason = cpuvertex::CpuPathReason(call, assembler_.IsEmpty());
        if (ch.reason != cpuvertex::CpuReason::None) {
            ch.ran = 1;
            ch.status = runner_.Run(host_, call, cpuvertex::RunMode::Full);
            const cpuvertex::Counters& c = runner_.counters();
            ch.vertices = c.vertices - seen_.vertices;
            ch.draws = c.draws - seen_.draws;
            ch.unhandled = c.unhandled - seen_.unhandled;
            ch.load_failed = c.load_failed - seen_.load_failed;
            seen_ = c;
            if (ch.status == cpuvertex::RunStatus::Ok) {
                batch_.Clear();
                assembler_.SubmitStream(runner_.output(), [&](const cpuvertex::OutputVertex& a, const cpuvertex::OutputVertex& b,
                                                              const cpuvertex::OutputVertex& v) { batch_.AddTriangle(a, b, v); });
                ch.count = static_cast<u32>(batch_.VertexCount());
            }
        } else {
            runner_.NoteDraw(call);
        }
    }
    PutValue(ch);
    if (ch.count != 0) {
        // (on 16 bytes from the outcome's start, as the buffer is: the renderer reads the floats where they are)
        out_->bytes.resize((out_->bytes.size() + 15) & ~size_t{15}, 0);
        PutBytes(batch_.Data(), size_t{ch.count} * sizeof(cpuvertex::HardwareVertex));
    }
    const u32 bytes = static_cast<u32>(out_->bytes.size() - head_at - sizeof(RecordHead));
    std::memcpy(out_->bytes.data() + head_at + offsetof(RecordHead, bytes), &bytes, sizeof bytes);
}

bool PicaFront::Replay(const Outcome& outcome, pica::PicaState& mirror, u32& list_serial,
                       const std::function<void(const pica::DrawCall&, const CpuResult&)>& draw,
                       const std::function<void(Interrupt, u64)>& signal) {
    const u8* p = outcome.bytes.data();
    const u8* const end = p + outcome.bytes.size();
    while (p < end) {
        RecordHead head;
        if (static_cast<size_t>(end - p) < sizeof head) return false;
        std::memcpy(&head, p, sizeof head);
        p += sizeof head;
        if (static_cast<size_t>(end - p) < head.bytes) return false;
        Reader r(p, p + head.bytes);
        switch (static_cast<Record>(head.kind)) {
        case Record::Draw: {
            DrawHead h;
            if (!r.Get(h) || !r.Bytes(mirror.regs.data(), sizeof(mirror.regs)) ||
                !r.Bytes(mirror.dirty.qwords.data(), sizeof(mirror.dirty.qwords)) || !ReadSetup(r, mirror.vs) ||
                !ReadSetup(r, mirror.gs) || !r.Get(mirror.lighting.lut_dirty)) {
                return false;
            }
            for (u32 t = 0; t < pica::Lighting::kTables; ++t) {
                if (((mirror.lighting.lut_dirty >> t) & 1u) && !r.Bytes(mirror.lighting.luts[t].data(), sizeof(mirror.lighting.luts[t]))) {
                    return false;
                }
            }
            u8 fog_dirty = 0;
            if (!r.Get(fog_dirty)) return false;
            mirror.fog.lut_dirty = fog_dirty != 0;
            if (fog_dirty && !r.Bytes(mirror.fog.lut.data(), sizeof(mirror.fog.lut))) return false;
            if (!r.Get(mirror.gas) || !r.Get(mirror.proctex.table_dirty)) return false;
            if (mirror.proctex.table_dirty != 0) {
                bool ok = true;
                ForProcTexTables(mirror.proctex, [&](u32* q, size_t n) { ok = ok && r.Bytes(q, 4 * n); });
                if (!ok) return false;
            }
            CpuHead ch;
            if (!r.Bytes(mirror.default_attributes.data(), sizeof(mirror.default_attributes)) || !r.Get(mirror.immediate) ||
                !r.Get(mirror.geometry) || !r.Get(ch)) {
                return false;
            }
            CpuResult cpu;
            cpu.present = ch.present != 0;
            cpu.reason = ch.reason;
            cpu.ran = ch.ran != 0;
            cpu.status = ch.status;
            cpu.vertices = ch.vertices;
            cpu.draws = ch.draws;
            cpu.unhandled = ch.unhandled;
            cpu.load_failed = ch.load_failed;
            cpu.count = ch.count;
            if (ch.count != 0) {
                const size_t n = size_t{ch.count} * sizeof(cpuvertex::HardwareVertex);
                const size_t off = (static_cast<size_t>(r.at() - outcome.bytes.data()) + 15) & ~size_t{15};
                const u8* at = outcome.bytes.data() + off;
                if (at > p + head.bytes || static_cast<size_t>(p + head.bytes - at) < n) return false;
                cpu.triangles = reinterpret_cast<const cpuvertex::HardwareVertex*>(at);  // (16-byte aligned, as written)
            }
            pica::DrawCall call;
            call.kind = h.kind;
            call.sequence = h.sequence;
            call.vertex_base_address = h.vertex_base_address;
            call.num_vertices = h.num_vertices;
            call.vertex_offset = h.vertex_offset;
            call.index_offset = h.index_offset;
            call.index_u16 = h.index_u16 != 0;
            call.geometry_reconfigured = h.geometry_reconfigured != 0;
            call.state = &mirror;
            list_serial = h.list_serial;
            draw(call, cpu);
            break;
        }
        case Record::Interrupt: {
            InterruptRecord rec;
            if (!r.Get(rec)) return false;
            signal(rec.id, rec.delay_ns);
            break;
        }
        case Record::Registers:
            if (!r.Bytes(mirror.regs.data(), sizeof(mirror.regs))) return false;
            break;
        default:
            return false;
        }
        p += head.bytes;
    }
    return true;
}

}  // namespace mh4n::gpu::native
