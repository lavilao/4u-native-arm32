// Small standalone regression: run on GitHub, no game files or GPU needed.
#include <array>
#include <cassert>
#include <map>

#include "cheats/black_2d_cheat.h"
#include "cheats/gateway_cheat.h"

using namespace mh4n;
using namespace mh4n::cheats;

struct Memory final : CheatTarget {
    std::map<u32, u8> bytes;
    unsigned writes = 0;
    u8 Read8(u32 a) override { return bytes[a]; }
    u16 Read16(u32 a) override { return Read8(a) | u16(Read8(a + 1)) << 8; }
    u32 Read32(u32 a) override { return Read16(a) | u32(Read16(a + 2)) << 16; }
    void Write8(u32 a, u8 v) override { bytes[a] = v; }
    void Write16(u32 a, u16 v) override { Write8(a, v); Write8(a + 1, v >> 8); }
    void Write32(u32 a, u32 v) override {
        ++writes;
        Write16(a, v);
        Write16(a + 2, v >> 16);
    }
    u32 PadState() override { return 0; }
};

int main() {
    assert(Black2dCheatApplies(0x0004000000126300ull, "usa_v130", true));
    assert(!Black2dCheatApplies(0x0004000000126300ull, "usa_v130", false));
    assert(!Black2dCheatApplies(0x0004000000126300ull, "usa_v010", true));
    assert(!Black2dCheatApplies(0x0004000000126100ull, "usa_v130", true));
    GatewayCheat cheat("probe", kBlack2dCheatCode, "");
    assert(cheat.InvalidLines() == 0);
    constexpr std::array<u32, 6> sources{
        0x010e8d60, 0x010e8de4, 0x010e8e68, 0x010e8f28, 0x010e8fac, 0x010e9030};
    // Missing templates, a different source, operation or alpha operation must
    // remain untouched. A failed guard must not suppress later templates.
    for (u32 source : {0u, 0x0eef0eefu, 0x0eef0e6fu}) {
        for (u32 op : {0u, 1u, 3u, 0x00010003u}) {
            for (u32 selected : sources) {
                Memory memory;
                for (u32 a : sources) {
                    memory.Write32(a, a == selected ? source : 0x0eef0e6f);
                    memory.Write32(a + 4, 0);
                    memory.Write32(a + 8, a == selected ? op : 3);
                    memory.Write32(a + 12, 1);
                }
                memory.writes = 0;
                cheat.Execute(memory);
                const bool selected_matches = source == 0x0eef0e6f && op == 3;
                assert(memory.writes == 5u + unsigned(selected_matches));
                for (u32 a : sources) {
                    assert(memory.Read32(a) == (a == selected ? source : 0x0eef0e6f));
                    assert(memory.Read32(a + 8) == (a == selected && !selected_matches ? op : 0));
                    assert(memory.Read32(a + 12) == 1);
                }
                memory.writes = 0;
                cheat.Execute(memory);
                assert(memory.writes == 0);
            }
        }
    }
}
