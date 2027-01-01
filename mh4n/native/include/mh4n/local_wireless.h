// What this console is in the game's local wireless (nwm::UDS) right now: the host of a network (the game's own
// Gathering Hall or port, made by "Create"), a client of one, or neither; and the host's MAC address in the room. A
// snapshot that nwm::UDS publishes as its status changes (native/src/services/nwm/nwm_uds.cpp), for the port's code that
// must tell the network's host from its guests (port/src/online.cpp: the host's monster health settings). It lives in
// the room's module (native/src/net/local_wireless.cpp), which the platform already links. Any thread.
#pragma once

#include <array>
#include <cstdint>

namespace mh4n::local_wireless {

enum class Role : std::uint8_t { None, Host, Client };

struct Snapshot {
    Role role = Role::None;
    std::array<std::uint8_t, 6> host_mac{};  // the network's host (this console's own address when it hosts)
};

Snapshot Current();
void Publish(const Snapshot& now);  // (nwm::UDS, after each change of its status)

}  // namespace mh4n::local_wireless
