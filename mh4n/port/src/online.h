// The MHGU port's online options on MH4U (online.cpp): the health of the large monsters by the number of hunters in
// the Gathering Hall's quests (monster_hp_1 .. monster_hp_4, the hall's host's values for everyone in its hall) and the
// Caravan quests' factor in the hall (monster_hp_village), the Caravan's quests at the hall's counter (village_in_hub)
// and the small monsters synced (sync_small_monsters). The keys are MHGU's and MHXX's ([Monster HP] 1Player .. 4Players,
// [Village Quests] HubHP). The health needs no hook point: the game's own difficulty table is scaled while a quest is
// played, and the host's values travel as a port message over the room; the sync has one (uEnemy::netReceive).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct RCtx;
typedef void (*RFunc)(RCtx*);

namespace Port {
class Platform;
}

namespace Port::Online {

/// The options: monster_hp_1 .. monster_hp_4 and monster_hp_village (factors, 0.05 to 20), village_in_hub,
/// sync_small_monsters, online_trace (research: a line a second in a quest with the monsters' health, flags and places,
/// and the quest's start). False for another key.
bool SetOption(const std::string& key, const std::string& value);

/// A new boot: the options back to their defaults (1.0 each, the village factor 2.0) and nothing remembered.
void Reset();

/// hooks.cpp's Install: the platform (the local wireless's role, the host's messages) and where the lines go.
void Install(Platform* platform, void (*log)(const std::string& line));

/// The start's log lines (hooks.cpp's Install).
void Describe(std::vector<std::string>& log);

/// hooks.cpp's sMhMain::frame, before the game's frame: the host's values sent (on the hall's host) or taken (on its
/// guests), the table put back once the quest is over, the research trace.
void Frame(RCtx* ctx);

/// The hook point on uEnemy::netReceive(monster, ?, message) (0x00827524: r0 the monster, r2 the message, byte 1 its
/// sender's player number): a small monster's message dropped on its master's game and from a player in another area
/// (sync_small_monsters), else the game's.
void EmReceive(RCtx* ctx, RFunc original);

/// hooks.cpp's sMhPad::update, after the game's: L or R at the hall's counter switches its quests (the hall's, the
/// Caravan's).
void PadStep(RCtx* ctx, std::uint32_t held);

/// hooks.cpp's QuestFlow::startQuest, before the game's own: the quest `quest` (its number) is about to be set up, its
/// monsters with it: the difficulty table scaled for it.
void QuestStarting(RCtx* ctx, std::uint32_t quest);

}  // namespace Port::Online
