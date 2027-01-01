// (genperf) A vertex program's key is the words it reads (shader::ReachOf), not every word loaded into the program
// memory: the words a longer program left past a shorter one's end are not part of the shorter one. Synthetic programs
// here (no game data); MH4N_REACH_SOURCES=<vertex.bin>[;<vertex.bin>...] also checks every saved vertex source of a
// pipeline folder: its translation from the words it reads is the same text as from every word loaded.
#include <doctest/doctest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "gpu/pica/regs.h"
#include "gpu/pica/state.h"
#include "gpu/shader/glsl_decompiler.h"
#include "gpu/shader/vertex_shader.h"

namespace {

using namespace mh4n;
using namespace mh4n::gpu;

constexpr u32 kSwz = 0xFu | (0xE4u << 5) | (0xE4u << 14) | (0xE4u << 23);  // xyzw, every source as it is

u32 Mov(u32 out, u32 in, u32 desc) { return (0x13u << 26) | (out << 21) | (in << 12) | desc; }
u32 Add(u32 out, u32 in, u32 desc) { return (0x00u << 26) | (out << 21) | (in << 12) | (1u << 7) | desc; }
u32 End() { return 0x22u << 26; }
u32 Nop() { return 0x21u << 26; }
u32 Call(u32 dest, u32 num) { return (0x24u << 26) | (dest << 10) | num; }

std::unique_ptr<pica::PicaState> Load(const std::vector<std::vector<u32>>& programs, const std::vector<u32>& swizzles) {
    auto state = std::make_unique<pica::PicaState>();
    for (const auto& p : programs) {
        state->vs.UpdateProgramCodeRange(0, p);
    }
    for (u32 n : swizzles) {
        std::vector<u32> table(n, kSwz);
        for (u32 i = 0; i < n; ++i) table[i] ^= i << 27;  // (each descriptor a word of its own)
        state->vs.UpdateSwizzleDataRange(0, table);
    }
    return state;
}

std::vector<u32> Long(u32 n, u32 salt) {
    std::vector<u32> p;
    for (u32 i = 0; i + 1 < n; ++i) p.push_back(Add(i % 8, (i + salt) % 8, (i * 3 + salt) % 20));
    p.push_back(End());
    return p;
}

std::string Translate(std::span<const u32> program, std::span<const u32> swizzle, u32 main, bool exact, bool& ok) {
    shader::DecompileInput in;
    in.program = program;
    in.swizzle = swizzle;
    in.main_offset = main;
    in.exact_arithmetic = exact;
    const shader::DecompileResult r = shader::DecompileProgram(
        in, [](u32 reg) { return fmt::format("vs_in_reg{}", reg & 15); },
        [](u32 reg) { return fmt::format("vs_out_attr{}", reg & 15); });
    ok = r.ok;
    return r.ok ? r.source : r.error_category;
}

}  // namespace

TEST_CASE("a program's key leaves out the words a longer program left past its end") {
    const std::vector<u32> shorter = {Mov(0, 0, 0), Mov(1, 1, 2), Mov(2, 2, 1), End()};
    auto alone = Load({shorter}, {3});
    auto over_a = Load({Long(40, 1), shorter}, {20, 3});
    auto over_b = Load({Long(25, 7), shorter}, {12, 3});
    const shader::VertexShaderConfig a = shader::MakeVertexShaderConfig(*alone, nullptr);
    const shader::VertexShaderConfig b = shader::MakeVertexShaderConfig(*over_a, nullptr);
    const shader::VertexShaderConfig c = shader::MakeVertexShaderConfig(*over_b, nullptr);
    CHECK(a.program_words == 4);
    CHECK(a.swizzle_words == 3);
    CHECK(b.program_words == 4);
    CHECK(b.swizzle_words == 3);
    CHECK(a.Hash() == b.Hash());
    CHECK(b.Hash() == c.Hash());
    // the same words again (a hit by the words' serial, then by their hash) and another program: other keys
    CHECK(shader::MakeVertexShaderConfig(*over_a, nullptr).Hash() == b.Hash());
    auto other = Load({Long(40, 1), {Mov(0, 0, 0), Mov(1, 1, 1), Mov(2, 2, 1), End()}}, {20, 3});
    CHECK(shader::MakeVertexShaderConfig(*other, nullptr).Hash() != b.Hash());
    // a descriptor the program names, changed: another key
    auto swz = Load({shorter}, {3});
    swz->vs.UpdateSwizzleDataRange(2, std::vector<u32>{kSwz ^ 0x10u});
    CHECK(shader::MakeVertexShaderConfig(*swz, nullptr).Hash() != a.Hash());
    // ... and one it does not name: the same key
    auto unnamed = Load({shorter}, {3});
    unnamed->vs.UpdateSwizzleDataRange(3, std::vector<u32>{kSwz ^ 0x10u});
    CHECK(shader::MakeVertexShaderConfig(*unnamed, nullptr).Hash() == a.Hash());
}

TEST_CASE("the reach follows calls past an END, and the entry point") {
    // 0: mov, 1: call 5 (2 words), 2: end, 3-4: left by another program, 5-6: the subroutine, 7-9: left
    std::vector<u32> p = {Mov(0, 0, 0), Call(5, 2), End(), Mov(3, 3, 30), Nop(), Mov(1, 1, 4), Add(2, 2, 6),
                          Mov(4, 4, 40), Mov(5, 5, 41), End()};
    auto reach = shader::ReachOf(p, 0);
    REQUIRE(reach.has_value());
    CHECK(reach->words == 7);
    CHECK(reach->swizzle == 7);
    // the program at word 3 (an entry point past the first END)
    auto later = shader::ReachOf(p, 3);
    REQUIRE(later.has_value());
    CHECK(later->words == 10);
    CHECK(later->swizzle == 42);
    // a program that never ends is refused (DecompileProgram refuses it too): keyed by every word loaded
    std::vector<u32> endless = {Mov(0, 0, 0), Mov(1, 1, 1)};
    CHECK_FALSE(shader::ReachOf(endless, 0).has_value());
    auto state = Load({endless}, {2});
    const shader::VertexShaderConfig cfg = shader::MakeVertexShaderConfig(*state, nullptr);
    CHECK(cfg.program_words == 2);
    CHECK(cfg.swizzle_words == 2);
}

TEST_CASE("a translation from the words a program reads is the same as from every word loaded") {
    // synthetic: every entry point of a few programs with words left past them
    std::vector<u32> p = {Mov(0, 0, 0), Call(5, 2), End(), Mov(3, 3, 9), End(), Mov(1, 1, 4), Add(2, 2, 6), End()};
    for (u32 i = 0; i < 40; ++i) p.push_back(Add(i % 8, i % 5, i % 32));
    std::vector<u32> swizzle(64, kSwz);
    for (u32 i = 0; i < swizzle.size(); ++i) swizzle[i] ^= (i * 0x9E37u) & 0x1FFu;
    for (u32 main : {0u, 3u, 5u}) {
        auto reach = shader::ReachOf(p, main);
        REQUIRE(reach.has_value());
        bool ok_whole = false, ok_cut = false;
        const std::string whole = Translate(p, swizzle, main, true, ok_whole);
        const std::string cut = Translate(std::span<const u32>(p).first(reach->words),
                                          std::span<const u32>(swizzle).first(std::min<size_t>(reach->swizzle, swizzle.size())),
                                          main, true, ok_cut);
        CHECK(ok_whole);
        CHECK(ok_cut == ok_whole);
        CHECK(cut == whole);
    }

    // the saved vertex sources of pipeline folders (vertex.bin: PipelineBuilder::SaveVertexSource's records)
    const char* env = std::getenv("MH4N_REACH_SOURCES");
    if (env == nullptr || *env == 0) {
        return;
    }
    std::stringstream list(env);
    std::string path;
    while (std::getline(list, path, ';')) {
        std::ifstream f(path, std::ios::binary);
        REQUIRE_MESSAGE(f.good(), path);
        const std::vector<u8> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const auto get32 = [&](size_t at) {
            u32 v = 0;
            std::memcpy(&v, b.data() + at, 4);
            return v;
        };
        REQUIRE(b.size() > 40);
        const u32 count = get32(28);
        size_t at = 32;
        u32 checked = 0, refused = 0, same = 0, words_whole = 0, words_cut = 0;
        std::set<std::string> distinct_whole, distinct_cut;
        for (u32 i = 0; i < count; ++i) {
            const u32 n = get32(at);
            const size_t r = at + 4;
            at = r + n;
            const u32 main = get32(r + 32);
            const u32 flags = get32(r + 136);
            const u32 words = get32(r + 268), swz = get32(r + 272);
            std::vector<u32> prog(words), table(swz);
            std::memcpy(prog.data(), b.data() + r + 276, 4ull * words);
            std::memcpy(table.data(), b.data() + r + 276 + 4ull * words, 4ull * swz);
            const std::string conf(reinterpret_cast<const char*>(b.data() + r + 32), 236);
            distinct_whole.insert(conf + std::string(reinterpret_cast<const char*>(prog.data()), 4 * prog.size()) + "|" +
                                  std::string(reinterpret_cast<const char*>(table.data()), 4 * table.size()));
            const auto reach = shader::ReachOf(prog, main);
            if (!reach) {
                ++refused;
                continue;
            }
            const u32 sw = std::min<u32>(reach->swizzle, swz);
            distinct_cut.insert(conf + std::string(reinterpret_cast<const char*>(prog.data()), 4 * reach->words) + "|" +
                                std::string(reinterpret_cast<const char*>(table.data()), 4 * sw));
            bool ok_whole = false, ok_cut = false;
            const bool exact = (flags & 8u) != 0;
            const std::string whole = Translate(prog, table, main, exact, ok_whole);
            const std::string cut = Translate(std::span<const u32>(prog).first(reach->words),
                                              std::span<const u32>(table).first(sw), main, exact, ok_cut);
            ++checked;
            words_whole += words;
            words_cut += reach->words;
            CHECK(ok_cut == ok_whole);
            CHECK(cut == whole);
            same += cut == whole ? 1 : 0;
        }
        MESSAGE(fmt::format("{}: {} sources, {} translated both ways ({} the same text), {} refused by the analysis; "
                            "{} distinct whole, {} distinct by their reach; {} words loaded, {} read",
                            path, count, checked, same, refused, distinct_whole.size(), distinct_cut.size(), words_whole,
                            words_cut));
    }
}
