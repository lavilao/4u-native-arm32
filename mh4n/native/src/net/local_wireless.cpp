// mh4n/local_wireless.h: the snapshot nwm::UDS publishes and the port's code reads (two atomics: any thread).
#include "mh4n/local_wireless.h"

#include <atomic>

namespace mh4n::local_wireless {

namespace {
std::atomic<std::uint32_t> g_role{0};
std::atomic<std::uint64_t> g_host{0};
}  // namespace

void Publish(const Snapshot& now) {
    std::uint64_t packed = 0;
    for (const std::uint8_t b : now.host_mac) packed = packed << 8 | b;
    g_host.store(now.role != Role::None ? packed : 0);
    g_role.store(static_cast<std::uint32_t>(now.role));
}

Snapshot Current() {
    Snapshot out;
    const std::uint32_t role = g_role.load();
    out.role = role == 1 ? Role::Host : role == 2 ? Role::Client : Role::None;
    std::uint64_t packed = g_host.load();
    for (int i = 5; i >= 0; --i) {
        out.host_mac[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(packed & 0xff);
        packed >>= 8;
    }
    return out;
}

}  // namespace mh4n::local_wireless
