// Device-validated memory workaround; see docs/debugging/black-2d-arm32.md.
// Keep the renderer's TEV semantics intact. This is the same guarded Gateway
// program used on the Redmi 9A, run independently of the player's cheat file.
#pragma once

#include <string_view>
#include "mh4n/types.h"

namespace mh4n::cheats {

inline bool Black2dCheatApplies(u64 title, std::string_view version, bool android_arm32) {
    return android_arm32 && title == 0x0004000000126300ull && version == "usa_v130";
}

inline constexpr char kBlack2dCheatCode[] = R"gateway(
510E8D60 0EEF0E6F
510E8D68 00000003
010E8D68 00000000
D2000000 00000000
510E8DE4 0EEF0E6F
510E8DEC 00000003
010E8DEC 00000000
D2000000 00000000
510E8E68 0EEF0E6F
510E8E70 00000003
010E8E70 00000000
D2000000 00000000
510E8F28 0EEF0E6F
510E8F30 00000003
010E8F30 00000000
D2000000 00000000
510E8FAC 0EEF0E6F
510E8FB4 00000003
010E8FB4 00000000
D2000000 00000000
510E9030 0EEF0E6F
510E9038 00000003
010E9038 00000000
D2000000 00000000
)gateway";

}  // namespace mh4n::cheats
