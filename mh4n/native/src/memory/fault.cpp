// Bad guest accesses (N1-02): the report, the table of reservations and the guest thread context.
//
// Everything reachable from HandleFault is async-signal-safe: loads from fixed arrays and
// thread-local PODs with constant initialisation, write(2), the host's FatalHook (which must be
// async-signal-safe too) and _exit. No fmt, no allocation, no locks, no stdio.
#include <atomic>

#if defined(_WIN32)
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif

#include "host.h"

namespace mh4n {
namespace {

struct FaultContext {
    const u32* regs; // an RCtx; r[14] is the LR
    u32 thread_id;
};
thread_local FaultContext t_context = {nullptr, 0};
std::atomic<FatalHook> g_fatal_hook{nullptr};

class Writer {
public:
    Writer(char* out, std::size_t capacity) : out_(out), capacity_(capacity) {}
    void Str(const char* s) {
        while (*s != '\0') {
            Put(*s++);
        }
    }
    void Hex32(u32 value) {
        Str("0x");
        for (int shift = 28; shift >= 0; shift -= 4) {
            Put("0123456789abcdef"[(value >> shift) & 0xF]);
        }
    }
    void Dec(u32 value) {
        char digits[10];
        int n = 0;
        do {
            digits[n++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (n > 0) {
            Put(digits[--n]);
        }
    }
    std::size_t size() const { return size_; }

private:
    void Put(char c) {
        if (size_ < capacity_) {
            out_[size_] = c;
        }
        ++size_;
    }
    char* out_;
    std::size_t capacity_;
    std::size_t size_ = 0;
};

} // namespace

// The guest thread a host thread switched into last, of any host thread (fix1208, the log of a game that stood still: a
// Moto G9's minute at 0 frames with the game's thread at 99 %). Read only by mh4n_guest_last_call, from another thread,
// for the log; its RCtx's LR is that of the last call boundary, so a loop that calls nothing shows its last call.
std::atomic<const u32*> g_last_regs{nullptr};
std::atomic<u32> g_last_thread{0};

void SetFaultContext(const void* rctx, u32 thread_id) {
    t_context = {static_cast<const u32*>(rctx), thread_id};
    g_last_regs.store(static_cast<const u32*>(rctx), std::memory_order_relaxed);
    g_last_thread.store(thread_id, std::memory_order_relaxed);
}

void ForgetFaultContext(const void* rctx) {
    const u32* expected = static_cast<const u32*>(rctx);
    g_last_regs.compare_exchange_strong(expected, nullptr);
}

void ClearFaultContext() {
    t_context = {nullptr, 0};
}

void SetFatalHook(FatalHook hook) {
    g_fatal_hook.store(hook);
}

std::size_t FormatFaultReport(char* out, std::size_t capacity, u32 guest_addr, FaultAccess access,
                              bool has_context, u32 thread_id, u32 lr) {
    Writer w(out, capacity);
    w.Str("mh4n: bad guest memory access: ");
    w.Str(access == FaultAccess::Read ? "read" : access == FaultAccess::Write ? "write" : "access");
    w.Str(" at ");
    w.Hex32(guest_addr);
    if (has_context) {
        w.Str(" (guest thread ");
        w.Dec(thread_id);
        w.Str(", lr ");
        w.Hex32(lr);
        w.Str(")\n");
    } else {
        w.Str(" (no guest thread)\n");
    }
    return w.size() < capacity ? w.size() : capacity;
}

} // namespace mh4n

namespace mh4n::fault {
namespace {

constexpr std::size_t kMaxReservations = 16;
struct Slot {
    std::atomic<std::uintptr_t> base{0};
    std::atomic<std::uintptr_t> end{0};
};
Slot g_slots[kMaxReservations];

} // namespace

bool RegisterReservation(std::uintptr_t base, std::size_t size) {
    for (Slot& slot : g_slots) {
        std::uintptr_t expected = 0;
        // a slot whose end is still 0 matches nothing
        if (slot.base.compare_exchange_strong(expected, base)) {
            slot.end.store(base + size);
            return true;
        }
    }
    return false;
}

void UnregisterReservation(std::uintptr_t base) {
    for (Slot& slot : g_slots) {
        if (slot.base.load() == base) {
            slot.end.store(0);
            slot.base.store(0);
            return;
        }
    }
}

bool HandleFault(std::uintptr_t host_addr, FaultAccess access) {
    for (const Slot& slot : g_slots) {
        const std::uintptr_t base = slot.base.load();
        if (base == 0 || host_addr < base || host_addr >= slot.end.load()) {
            continue;
        }
        // A fault in the guard after the 4 GiB is reported as the address it would have been
        // (wrapped to 32 bits).
        const u32 guest_addr = static_cast<u32>(host_addr - base);
        char line[160];
        const FaultContext& ctx = t_context;
        const std::size_t n =
            FormatFaultReport(line, sizeof line, guest_addr, access, ctx.regs != nullptr,
                              ctx.thread_id, ctx.regs != nullptr ? ctx.regs[14] : 0);
#if defined(_WIN32)
        (void)!_write(2, line, static_cast<unsigned>(n));
#else
        (void)!write(2, line, n);
#endif
        if (const FatalHook hook = g_fatal_hook.load()) {
            hook();  // (the host's error screen, before the process is gone)
        }
        _exit(3);
    }
    return false;
}

} // namespace mh4n::fault

// (the app's minute line when no frame came: where the game's guest thread is, its LR at the last call boundary)
extern "C" int mh4n_guest_last_call(unsigned* lr, unsigned* thread_id) {
    const mh4n::u32* regs = mh4n::g_last_regs.load(std::memory_order_relaxed);
    if (regs == nullptr) return 0;
    *lr = static_cast<const volatile mh4n::u32*>(regs)[14];
    *thread_id = mh4n::g_last_thread.load(std::memory_order_relaxed);
    return 1;
}
