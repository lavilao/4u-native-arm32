// The MHGU port's online options on MH4U: the health of the large monsters by the number of hunters in the Gathering
// Hall's quests, with the hall's host's values for everyone in it (MHGU's runtime/hle/hpscale.c), and the factor of a
// Caravan quest played in the hall (monster_hp_village, MHGU's HubHP).
//
// The game (USA v1.3.0 addresses; the others through config/port_addresses.txt). A large monster's health is set up by
// 0x00934028(monster, base health): its maximum (status block + 0x3ec) is the base times the first float of its row of
// the game's difficulty table, `[0x00f3c960]` (a static table of the code's data, 0x00f3a330 in this version: 141 rows
// of 8 floats, the health first, then attack, defense and the rest; the status block's + 0x414 is the row of the
// health, + 0x416 the row of the others, which read floats 4 to 7), and for a Caravan quest (number up to 9999, the
// game's own test 0x006a22c8) times 0.8 (1 to 6 stars) or 0.9 (7 to 11). 0x00947bb8 calls it for the large monsters
// only (a small one's maximum is its base), and a few monsters' own set-ups call it too. Nothing else reads the health
// float of a row. So while a quest is played every row's health float is that times the factor, and put back after:
// every large monster of the quest gets its health times the factor, through the game's own set-up, and whatever the
// game works out from the maximum (the limp, the capture) follows it.
//
// The factor: monster_hp_<n> for the n hunters of the quest, and for a Caravan quest started in the hall (only the
// Caravan quests in the hall bring one there) monster_hp_village first. Caravan quests in the caravan keep the game's.
// Every quest of the hall is the hall's (Low, High and G Rank, the Arena, training, event and Guild Quests).
//
// Multiplayer: every console sets its monsters up itself, so all must use the same factors. The hall's host (the
// console that made it: the local wireless's host, mh4n/local_wireless.h) sends its values to the room every 2 s as a
// port message (platform.h's SendHostMessage); each of its guests uses them while it is in that hall, and its own again
// once it leaves. A console without this port (Azahar, an older version) sets up the game's health.
//
// Small monsters synced (sync_small_monsters, on as MHGU's and MHXX's). The game syncs its large monsters: a monster's
// status block has its network id (+ 0x1c4, u16) and flags (+ 0x1b4: 8, synced), the player number of its master
// (+ 0x1da) and whether this console is it (+ 0x1d9); the master's game runs it and sends its actions
// (0x00917e4c(monster, kind, data), only with 8), the others replay what arrives (the per-monster receive,
// uEnemy::netReceive 0x00827524). Small monsters (ids 10000 and up) never get 8, and each console is their master
// (0x0091c4e4: + 0x1da its own number), so each player sees them elsewhere. Here, per area of the map, one player is
// their master (the first one there: claims over the room's port messages, as MHGU's emsync.c and MHXX's
// xx_online.cpp): its game marks the area's small monsters as synced and its own (8, + 0x1d9 1), the others' as synced
// and the master's (8, + 0x1d9 0, + 0x1da the master's number), so their copies replay what it sends. Only that area's
// small monsters, only while this hunter stands there with another one; when this hunter's area changes, at once
// (before the areas settle), and at any other moment, the monsters marked get their own fields back and no other one
// is written. The hook point on the per-monster receive lets a small monster's message through only into a copy marked
// to follow, from the master it follows, in its area.
#include "online.h"

#include "game_addr.h"
#include "platform.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <fmt/format.h>

extern "C" {
#include "recomp.h"
}

namespace Port::Online {

namespace {

// (game addresses: GameAddr, port/src/game_addr.h and config/port_addresses.txt; USA v1.3.0's values)
GameAddr DIFFICULTY{0x00f3c960};       // the difficulty table* (static: 0x00f3a330), read by 0x00934028
GameAddr GAME_CONTROL{0x00fb6b7c};     // sGameControl*
GameAddr QUEST_HOLDER{0x00fbeffc};     // the quest's holder*
GameAddr LOBBY{0x00edbe90};            // cLbMain* (the towns' controller; null in a quest)
GameAddr SENEMY{0x00f32004};           // sEnemy*: the monsters, 32 slots at +0x18
GameAddr MONSTER_TABLE{0x00f3a020};    // [[[[table] + 4*kind]]]: bit 0 a large monster (0x0068882c)
GameAddr SAREA{0x01057298};            // sArea*: the areas alive, the topmost last
GameAddr SPLAYER{0x00fb83e8};          // sPlayer*: the hunters' units at +0xa98, by player number
GameAddr FRAME_COUNTER{0x010571d4};    // u32: the game's frame counter (the trace's lines: the runner's fN)
GameAddr NETWORK{0x00fb813c};          // sMhNetwork* (online_trace's dumps only)
GameAddr FN_LIST_LOAD{0x0069b21c};     // (holder, kind): the counter's quest files, if none: 0 the Caravan's, 1 the hall's, 2 events
GameAddr CARAVAN_TABLE{0x00efce2c};    // the Caravan's quest numbers (u16, 0-ended: 207), the hall's right after them
GameAddr CARAVAN_TABLE_END{0x00efcfca};  // the Caravan's 0, which the combined load turns into 45000 for a moment
GameAddr HALL_TABLE{0x00efcfcc};       // the hall's quest numbers (301)
GameAddr FN_RES_RELEASE{0x00be2718};   // (resource): one hold of it let go (0x006bc838's for each file)
GameAddr FN_FREE{0x002ff4cc};          // (block): the list's array freed (0x006bc838's)
GameAddr RESOURCE_MANAGER{0x010572ec}; // sResource*: vtable + 0x38 getResource(this, dti, path, mode)
GameAddr DTI_ARCHIVE{0x010e7370};      // rArchive's DTI
GameAddr PATH_QUEST00{0x00b7e808};     // "loc\\data\\quest00": the Caravan's quest files (the quest flow's own string)

constexpr u32 ROW_SIZE = 32, ROWS_MAX = 256;
constexpr u32 GC_MEMBERS = 0x2e08;     // u32: the quest's members (Hunters)
constexpr u32 GC_AREA_TYPE = 0x2f8a;   // u8: the town's kind (0x002b5ab8); 1, 0xc, 0xe and 0xf load the hall's quests
constexpr u32 HOLDER_QUEST = 0xad50;   // u32: the quest's number
constexpr u32 HOLDER_TABLE = 0xe604;   // u16*: the quest numbers the counter's list was made of
constexpr u32 HOLDER_LIST = 0xe608;    // the quests' files (rQuestData*), HOLDER_COUNT of them
constexpr u32 HOLDER_COUNT = 0xe610;
constexpr u32 LOBBY_MENU = 0x225;      // u8 in cLbMain: 1 while a menu, a talk or the World Map has the buttons
constexpr u32 LOBBY_PAGE = 0x172d5;    // u8: the touch screen's page (game-state.md), + 1 the one before, + 2 the menu
constexpr u32 PAD_L = 0x100, PAD_R = 0x200;  // (sMhPad's held word)
constexpr u32 RES_BUFFER = 0x64;       // a file's contents: the quest's data at + [contents] (+0x20 u16 its number)
constexpr u16 GUILD_QUEST = 45000;     // (a number the categories leave out: the combined table's bridge)
constexpr u32 ENEMY_SLOTS = 0x18, ENEMY_SLOT_COUNT = 32;
constexpr u32 EM_INFO = 0xe28;         // monster: its status block
constexpr u32 INFO_AREA = 0x14c;       // u8: the area of the map it is in
constexpr u32 INFO_KIND = 0x1c0;       // u8: its row of the monster table
constexpr u32 INFO_STATE = 0x1ca;      // u8: 0xb, 0xe dead
constexpr u32 INFO_HEALTH = 0x3e8;     // s32: health; + 4 its maximum
constexpr u32 INFO_HP_ROW = 0x414;     // u8: its row of the difficulty table for the health
constexpr u32 UNIT_CENTER = 0x168;     // vec3: the centre of the model's bounding sphere
constexpr u32 AREA_COUNT = 0x3818, AREA_TABLE = 0x3820;
constexpr u32 VT_AQUEST = 0x00e655c8, VT_AVILLAGE = 0x00e6c170;  // (USA addresses of the areas' vtables)
constexpr u32 SPLAYER_UNITS = 0xa98;
constexpr float FACTOR_MIN = 0.05f, FACTOR_MAX = 20.0f;
constexpr std::uint32_t MESSAGE_MAGIC = 0x50484d34;  // "4MHP": MH4U's monster health
constexpr std::uint32_t CLAIM_MAGIC = 0x59534d34;    // "4MSY": a small monsters' claim
constexpr u32 INFO_FLAGS = 0x1b4;      // u32: 8 synced (its master sends its actions)
constexpr u32 INFO_NET_ID = 0x1c4;     // u16: the network id (0xffff none; small monsters 10000 and up)
constexpr u32 INFO_RUNS_HERE = 0x1d9;  // u8: 1 this console is its master
constexpr u32 INFO_MASTER = 0x1da;     // s8: its master's player number
constexpr u32 F_SYNCED = 8;
constexpr u32 ZAKO_FIRST = 10000;
constexpr u32 GC_PLAYER = 0x2f;        // s8: this console's player number (the messages' byte 1)
constexpr u32 GC_ONLINE = 0x5d;        // u8: a network session (0x002b5aa8)
constexpr u32 HUNTER_STATE = 0xe30;    // a hunter's state*: + 9 its area of the map (gather.cpp)
// (1.1) A hunter's move flags: bit 16 is set as the hunter walks out of its area, frames before its area byte changes
// and before the game lets the old area's small monsters go (USA v1.3.0, online_trace = move: the Ancestral Steppe's
// area 1 to 3 and back, 5 to 35 frames ahead each time), as MHXX's +0x23a8 (xx_online.cpp)
constexpr u32 HUNTER_MOVE_FLAGS = 0x23c, MOVE_AREA_EXIT = 0x10000;
constexpr double LEAVE_HOLD_S = 1.0;
constexpr u32 STATE_AREA = 0x09;
constexpr double STABLE_S = 0.7, CLAIM_STALE_S = 2.5;
constexpr std::uint8_t MESSAGE_VERSION = 1;
constexpr double SEND_EVERY_S = 2.0;

struct Settings {
    std::array<float, 4> hp{1.0f, 1.0f, 1.0f, 1.0f};
    float village = 2.0f;
    bool operator==(const Settings& o) const { return hp == o.hp && village == o.village; }
};

struct State {
    Settings own;
    Settings host;           // the hall's host's, while this console is its guest
    bool have_host = false;
    int trace = 0;           // online_trace: 1 the lines, 2 also the quest start's dumps (research)
    // (tests, one game alone: online_test_state 1 marks the area's small monsters as their master would, 2 as a follower
    // would, offline and with no other hunter there; online_test_old 1 as 1.0.2.6 did: every small monster of the slots,
    // kept until the areas settle, no cut when this hunter's area changes)
    int test_state = 0;
    bool test_old = false;
    Platform* platform = nullptr;
    void (*log)(const std::string&) = nullptr;
    // the table as the port left it
    u32 table = 0;
    std::vector<u32> original, written;
    float factor = 1.0f;
    // the quest start's line, once
    u32 said_quest = 0xffffffff;
    float said_factor = -1.0f;
    double last_send = -1e9;
    bool village_in_hub = true;  // village_in_hub: the Caravan's quests loaded into the hall's list too
    bool view_caravan = false;   // the hall's counter shows the Caravan's quests (L / R, or village_view)
    int view_asked = -1;         // (a view to show at the next frame: 0 the hall's, 1 the Caravan's)
    u32 combined_holder = 0;     // the holder whose list this port made of both tables (0: none now)
    int combined_wait = 0;       // frames the combined list's files have been loading (then the categories)
    u32 archive = 0;             // the Caravan's quest archive as the port asked for it in the hall (held until it goes)
    int archive_wait = 0;
    u32 pad_held = 0;            // (sMhPad's held word at the last PadStep)
    std::array<u32, ENEMY_SLOT_COUNT> seen{};  // (trace: the status blocks already described)
    // the small monsters' sync
    bool sync_small = true;
    int area = -1;            // this console's area while it takes part (-1: not)
    bool master = false;      // master of the area's small monsters
    bool claiming = false;    // our claim (kept while we stay in the area)
    int sync_state = -1;      // 0 alone (the game's way), 1 runs them, 2 follows (the last said)
    int master_slot = -1;     // whose small monsters this console's copies follow (sync_state 2)
    double leave_seen = 0;    // (when this hunter's move flags last said it was walking out of its area)
    int me = -1;              // this console's player number then
    double sync_last = 0, claim_sent_at = 0;
    int sent_area = -2, sent_claim = -1;
    struct SlotArea {
        int stable = -1, cand = -1, raw = -1;
        double since = 0;
    };
    std::array<SlotArea, 4> slot_areas{};
    // the small monsters this file marked, each with its own fields from before (put back on unmarking)
    struct Marked {
        u32 monster = 0, info = 0;
        u16 id = 0;
        u32 synced = 0;   // its flag 8
        u8 runs = 1, master = 0;
    };
    std::vector<Marked> marked;
    struct Claim {
        double at = -1e9;
        int area = -1;
        bool claim = false;
    };
    std::array<Claim, 4> claims{};
};
State st;

void Log(const std::string& line) {
    if (st.log != nullptr) st.log(line);
}

double NowS() {
    return st.platform != nullptr ? st.platform->GameSeconds() : 0.0;
}

bool IsOn(const std::string& v) {
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

float AsFloat(u32 v) {
    float f;
    std::memcpy(&f, &v, sizeof f);
    return f;
}

u32 AsWord(float f) {
    u32 v;
    std::memcpy(&v, &f, sizeof v);
    return v;
}

bool HeapPointer(u32 p) {
    return (p & 3) == 0 && ((p >= 0x08000000 && p < 0x10000000) || (p >= 0x14000000 && p < 0x1c000000));
}

bool DataPointer(u32 p) {
    return (p & 3) == 0 && ((p >= 0x00100000 && p < 0x01200000) || (p >= 0x08000000 && p < 0x10000000) ||
                            (p >= 0x14000000 && p < 0x1c000000) || (p >= 0x30000000 && p < 0x38000000));
}

bool SaneFactor(float f) {
    return std::isfinite(f) && f >= FACTOR_MIN && f <= FACTOR_MAX;
}

/// Calls a recompiled game function, the caller's registers kept.
u32 CallGame(RCtx* ctx, u32 function, u32 a0, u32 a1) {
    u32 regs[16];
    std::memcpy(regs, ctx->r, sizeof regs);
    const u32 flags[4] = {ctx->fn, ctx->fz, ctx->fc, ctx->fv};
    const u32 expect_next = ctx->expect_next;
    ctx->expect_next = 0;
    ctx->r[0] = a0, ctx->r[1] = a1;
    ctx->r[14] = function;
    rc_call(ctx, function);
    const u32 result = ctx->r[0];
    std::memcpy(ctx->r, regs, sizeof regs);
    ctx->fn = flags[0], ctx->fz = flags[1], ctx->fc = flags[2], ctx->fv = flags[3];
    ctx->expect_next = expect_next;
    return result;
}

u32 CallGame4(RCtx* ctx, u32 function, u32 a0, u32 a1, u32 a2, u32 a3) {
    u32 regs[16];
    std::memcpy(regs, ctx->r, sizeof regs);
    const u32 flags[4] = {ctx->fn, ctx->fz, ctx->fc, ctx->fv};
    const u32 expect_next = ctx->expect_next;
    ctx->expect_next = 0;
    ctx->r[0] = a0, ctx->r[1] = a1, ctx->r[2] = a2, ctx->r[3] = a3;
    ctx->r[14] = function;
    rc_call(ctx, function);
    const u32 result = ctx->r[0];
    std::memcpy(ctx->r, regs, sizeof regs);
    ctx->fn = flags[0], ctx->fz = flags[1], ctx->fc = flags[2], ctx->fv = flags[3];
    ctx->expect_next = expect_next;
    return result;
}

/// The USA address of the topmost area's vtable, or 0.
u32 TopArea(RCtx* ctx) {
    const u32 area = rd32(ctx, SAREA);
    if (!HeapPointer(area)) return 0;
    const u32 count = rd32(ctx, area + AREA_COUNT);
    if (count == 0 || count > 8) return 0;
    const u32 top = rd32(ctx, area + AREA_TABLE + 4 * (count - 1));
    return HeapPointer(top) ? UsaAddress(rd32(ctx, top)) : 0;
}

/// The settings that apply now: the hall's host's while this console is its guest, else this console's own.
const Settings& Effective() {
    return st.have_host ? st.host : st.own;
}

/// `monster`'s status block if it is a large monster (the game's test, 0x0068882c), else 0.
u32 LargeMonsterInfo(RCtx* ctx, u32 monster) {
    const u32 info = HeapPointer(monster) ? rd32(ctx, monster + EM_INFO) : 0;
    const u32 table = HeapPointer(info) ? rd32(ctx, MONSTER_TABLE) : 0;
    const u32 entry = DataPointer(table) ? rd32(ctx, table + 4 * rd8(ctx, info + INFO_KIND)) : 0;
    const u32 row = DataPointer(entry) ? rd32(ctx, entry) : 0;
    return DataPointer(row) && (rd32(ctx, row) & 1) != 0 ? info : 0;
}

// ── The table

/// The rows of the table at `table`: as long as they read as rows of factors (141 in USA v1.3.0).
std::vector<u32> ReadHealthFloats(RCtx* ctx, u32 table) {
    std::vector<u32> out;
    for (u32 r = 0; r < ROWS_MAX; ++r) {
        // (a row is 8 factors, each from 0 to 100 and the health's and attack's at least 0.01: the data after the table
        // isn't, and a pointer read as a float is a tiny number)
        bool row = true;
        for (u32 c = 0; c < 8 && row; ++c) {
            const float f = AsFloat(rd32(ctx, table + r * ROW_SIZE + 4 * c));
            row = std::isfinite(f) && f >= (c < 2 ? 0.01f : 0.0f) && f <= 100.0f;
        }
        if (!row) break;
        out.push_back(rd32(ctx, table + r * ROW_SIZE));
    }
    return out;
}

/// The table as the game has it, wherever the port scaled it.
void Restore(RCtx* ctx, const char* why) {
    if (st.table == 0 || st.written.empty()) return;
    u32 back = 0;
    for (std::size_t r = 0; r < st.written.size(); ++r) {
        const u32 a = st.table + static_cast<u32>(r) * ROW_SIZE;
        if (rd32(ctx, a) == st.written[r]) {
            wr32(ctx, a, st.original[r]);
            ++back;
        }
    }
    if (st.factor != 1.0f && why != nullptr) {
        Log(fmt::format("monster health: the game's again ({}; {} rows put back)", why, back));
    }
    st.written.clear();
    st.factor = 1.0f;
}

/// Every row's health float times `factor` (from the game's own values). False when the table isn't where it should be.
bool Apply(RCtx* ctx, float factor) {
    const u32 table = rd32(ctx, DIFFICULTY);
    if (!DataPointer(table)) return false;
    if (table != st.table) {
        Restore(ctx, nullptr);
        st.table = table;
        st.original = ReadHealthFloats(ctx, table);
        st.written.clear();
    }
    if (!st.written.empty()) {  // (still scaled: back to the game's first, the same rows)
        Restore(ctx, nullptr);
    } else {
        st.original = ReadHealthFloats(ctx, table);
    }
    if (st.original.empty()) return false;
    if (factor == 1.0f) {
        st.factor = 1.0f;
        return true;
    }
    st.written.resize(st.original.size());
    for (std::size_t r = 0; r < st.original.size(); ++r) {
        st.written[r] = AsWord(AsFloat(st.original[r]) * factor);
        wr32(ctx, table + static_cast<u32>(r) * ROW_SIZE, st.written[r]);
    }
    st.factor = factor;
    return true;
}

// ── The Caravan's quests in the hall (village_in_hub; MHGU's VillageQuestsInHub, runtime/hle/villagehub.c)
// A town's counter shows the quests of the list its holder was made of when the town loaded (0x009febd0: the hall's
// table 0x00efcfcc in the Gathering Hall, else the Caravan's 0x00efce2c): 0x0069b21c(holder, kind) has 0x0069af14 ask
// the resource manager for each number's quest file (rQuestData) and keep those it gets (holder + 0xe608, + 0xe610 their
// number, + 0xe604 the table), then builds the categories the counter's cards read (+ 0xe6e4 one row of 64 numbers per
// category, + 0xf264 their counts: 0x0069ca74 by the quest's stars), leaving out 45000-45002 and the numbers from 20000
// to 44999. The two tables lie one after the other in the code's data: with the Caravan's 0 turned into 45000 for the
// moment of the load, one list holds both. In the hall the port loads that list once (the game's own load, from the
// frame point), then has the categories built of the hall's quests only, or of the Caravan's only (the same function,
// with the list's entries put in order for the moment of the call and put back): the counter shows one set or the other,
// and a quest of either is in the list, so a posted one can be joined and started (startQuest copies its file from the
// list) by every console of the hall that loaded it too.

bool HallTown(RCtx* ctx) {
    const u32 gc = rd32(ctx, GAME_CONTROL);
    const u8 town = HeapPointer(gc) ? rd8(ctx, gc + GC_AREA_TYPE) : 0;
    return town == 1 || town == 0xc || town == 0xe || town == 0xf;
}

/// The quest number of a list entry (a quest file), or 0. (The resources and their contents are in the resource
/// manager's own memory, 0x31xxxxxx: DataPointer's.)
u32 EntryQuest(RCtx* ctx, u32 res) {
    const u32 buffer = DataPointer(res) ? rd32(ctx, res + RES_BUFFER) : 0;
    if (!DataPointer(buffer)) return 0;
    const u32 header = rd32(ctx, buffer);
    return header != 0 && header < 0x10000 ? rd16(ctx, buffer + header + 0x20) : 0;
}

/// The counter's categories made of the Caravan's quests of the list (caravan) or of the others.
void ShowView(RCtx* ctx, u32 holder, bool caravan) {
    const u32 list = rd32(ctx, holder + HOLDER_LIST), count = rd32(ctx, holder + HOLDER_COUNT);
    if (!DataPointer(list) || count == 0 || count > 2048) return;
    std::vector<u32> all(count), shown;
    for (u32 i = 0; i < count; ++i) {
        all[i] = rd32(ctx, list + 4 * i);
        const u32 q = EntryQuest(ctx, all[i]);
        if (q != 0 && (q <= 9999) == caravan) shown.push_back(all[i]);
    }
    for (u32 i = 0; i < shown.size(); ++i) wr32(ctx, list + 4 * i, shown[i]);
    wr32(ctx, holder + HOLDER_COUNT, static_cast<u32>(shown.size()));
    CallGame(ctx, FN_LIST_LOAD, holder, 0);  // (the list is there: only the categories, of these entries)
    for (u32 i = 0; i < count; ++i) wr32(ctx, list + 4 * i, all[i]);
    wr32(ctx, holder + HOLDER_COUNT, count);
    st.view_caravan = caravan;
    Log(fmt::format("Caravan quests in the hall: the counter shows {} ({} of the {} quests)",
                    caravan ? "the Caravan's quests" : "the hall's quests", shown.size(), count));
}

/// The quest files of the list that are loaded (their quest's number readable), and how many of them are the Caravan's.
u32 LoadedEntries(RCtx* ctx, u32 holder, u32* caravan) {
    const u32 list = rd32(ctx, holder + HOLDER_LIST), count = rd32(ctx, holder + HOLDER_COUNT);
    u32 n = 0;
    *caravan = 0;
    for (u32 i = 0; DataPointer(list) && i < count && i < 2048; ++i) {
        const u32 q = EntryQuest(ctx, rd32(ctx, list + 4 * i));
        n += q != 0;
        *caravan += q != 0 && q <= 9999;
    }
    return n;
}

/// The holder's list made of both tables: the new list asked for while the old one still holds its files (so the hall's
/// stay loaded and come back at once), then the old one let go as 0x006bc838 does.
void LoadCombined(RCtx* ctx, u32 holder) {
    const u32 old_list = rd32(ctx, holder + HOLDER_LIST), old_count = rd32(ctx, holder + HOLDER_COUNT);
    wr32(ctx, holder + HOLDER_LIST, 0);
    wr32(ctx, holder + HOLDER_TABLE, 0);
    wr32(ctx, holder + HOLDER_COUNT, 0);
    wr16(ctx, CARAVAN_TABLE_END, GUILD_QUEST);
    CallGame(ctx, FN_LIST_LOAD, holder, 0);
    wr16(ctx, CARAVAN_TABLE_END, 0);
    for (u32 i = 0; DataPointer(old_list) && i < old_count && i < 2048; ++i) {
        const u32 res = rd32(ctx, old_list + 4 * i);
        if (DataPointer(res)) CallGame(ctx, FN_RES_RELEASE, res, 0);
    }
    if (DataPointer(old_list)) CallGame(ctx, FN_FREE, old_list, 0);
    Log(fmt::format("Caravan quests in the hall: the hall's list made of both tables, {} quests (the hall's alone: {})",
                    rd32(ctx, holder + HOLDER_COUNT), old_count));
}

/// The Caravan's quest archive (loc\\data\\quest00): the hall loads only the hall's (quest01), so its quest files are
/// found only with it loaded. Asked for as the quest flow asks (0x00b7e450: getResource(rArchive, the path, 2), loaded
/// once + 0x50 has bit 0), held while the port's list needs it.
void ReleaseArchive(RCtx* ctx) {
    if (DataPointer(st.archive)) CallGame(ctx, FN_RES_RELEASE, st.archive, 0);
    st.archive = 0;
    st.archive_wait = 0;
}

bool ArchiveReady(RCtx* ctx) {
    if (st.archive == 0) {
        const u32 rm = rd32(ctx, RESOURCE_MANAGER);
        const u32 vtable = DataPointer(rm) ? rd32(ctx, rm) : 0;
        const u32 get = DataPointer(vtable) ? rd32(ctx, vtable + 0x38) : 0;
        if (get < 0x00100000 || get >= 0x01200000 || (get & 1) != 0) return false;  // (the code's, ARM)
        st.archive = CallGame4(ctx, get, rm, DTI_ARCHIVE, PATH_QUEST00, 2);
        st.archive_wait = 0;
        Log(fmt::format("Caravan quests in the hall: the Caravan's quest archive asked for ({:08x})", st.archive));
    }
    return DataPointer(st.archive) && (rd32(ctx, st.archive + 0x50) & 1) != 0;
}

/// In the hall, with the option on: the Caravan's archive loaded, then the list made of both tables (once the town made
/// it of the hall's), then the categories made of one set once the files are loaded.
void VillageStep(RCtx* ctx) {
    const u32 holder = rd32(ctx, QUEST_HOLDER);
    if (!HeapPointer(holder) || !HallTown(ctx)) {
        st.combined_holder = 0;
        if (st.archive) ReleaseArchive(ctx);
        return;
    }
    const u32 table = rd32(ctx, holder + HOLDER_TABLE), count = rd32(ctx, holder + HOLDER_COUNT);
    if (st.village_in_hub && table == HALL_TABLE && count > 0) {
        if (ArchiveReady(ctx) || ++st.archive_wait > 900) {
            if (st.archive_wait > 900) Log("Caravan quests in the hall: the Caravan's quest archive didn't load in 15 s");
            LoadCombined(ctx, holder);
            st.combined_holder = holder;
            st.combined_wait = 1;
        }
    } else if (table == CARAVAN_TABLE && count > 0 && st.combined_holder == holder) {
        if (st.combined_wait > 0) {  // (the files coming in: the categories once all are loaded, or after 10 s)
            u32 caravan = 0;
            const u32 loaded = LoadedEntries(ctx, holder, &caravan);
            if (loaded == count || ++st.combined_wait > 600) {
                Log(fmt::format("Caravan quests in the hall: {} of the {} quest files loaded ({} of the Caravan's) after {} "
                                "frames",
                                loaded, count, caravan, st.combined_wait));
                st.combined_wait = 0;
                ShowView(ctx, holder, st.view_caravan);
            }
        } else if (!st.village_in_hub) {
            // (turned off in the hall: the categories of the hall's quests; the list stays as it is until the town goes)
            if (st.view_caravan) ShowView(ctx, holder, false);
        } else if (st.view_asked >= 0 && (st.view_asked == 1) != st.view_caravan) {
            ShowView(ctx, holder, st.view_asked == 1);
        }
    }
    st.view_asked = -1;
}

// ── The hunters of the quest

/// How many hunters set off on the quest about to start (1 to 4): sGameControl + 0x2e08, the quest's members (an entry
/// of 12 bytes each from + 0x2e0c), which the departure's step copies to + 0x308 and the Palicoes' count reads (one
/// hunter, two Palicoes; two, one each; more, none: 0x009f72c8), and startQuest copies to + 0x2d (0x002b56b4). Seen 2
/// at the start of a quest of two consoles (the host and its guest alike), 1 alone.
int Hunters(RCtx* ctx) {
    const u32 gc = rd32(ctx, GAME_CONTROL);
    const u32 n = HeapPointer(gc) ? rd32(ctx, gc + GC_MEMBERS) : 0;
    return n >= 1 && n <= 4 ? static_cast<int>(n) : 1;
}

// ── The host's message: magic, version, the 4 factors and the village one

std::vector<std::uint8_t> Encode(const Settings& s) {
    std::vector<std::uint8_t> m(4 + 4 + 5 * 4, 0);
    std::memcpy(m.data(), &MESSAGE_MAGIC, 4);
    m[4] = MESSAGE_VERSION;
    m[5] = 4;  // (the game: MH4U)
    for (int i = 0; i < 4; ++i) std::memcpy(m.data() + 8 + 4 * i, &s.hp[static_cast<std::size_t>(i)], 4);
    std::memcpy(m.data() + 24, &s.village, 4);
    return m;
}

bool Decode(const std::vector<std::uint8_t>& m, Settings* out) {
    std::uint32_t magic = 0;
    if (m.size() < 28) return false;
    std::memcpy(&magic, m.data(), 4);
    if (magic != MESSAGE_MAGIC || m[4] < 1 || m[5] != 4) return false;
    Settings s;
    for (int i = 0; i < 4; ++i) std::memcpy(&s.hp[static_cast<std::size_t>(i)], m.data() + 8 + 4 * i, 4);
    std::memcpy(&s.village, m.data() + 24, 4);
    for (const float f : s.hp) {
        if (!SaneFactor(f)) return false;  // (a damaged or hostile message: keep to the range the options allow)
    }
    if (!SaneFactor(s.village)) return false;
    *out = s;
    return true;
}

void Messages() {
    if (st.platform == nullptr) return;
    const int role = st.platform->LocalWirelessRole();
    if (role == 1) {
        const double now = NowS();
        if (now - st.last_send >= SEND_EVERY_S || now < st.last_send) {
            st.last_send = now;
            st.platform->SendHostMessage(Encode(st.own));
        }
    }
    std::vector<std::uint8_t> m;
    if (role == 2 && st.platform->TakeHostMessage(&m, MESSAGE_MAGIC)) {
        Settings s;
        if (Decode(m, &s) && (!st.have_host || !(s == st.host))) {
            Log(fmt::format("monster health: the hall's host's values apply: x{:.2f} / {:.2f} / {:.2f} / {:.2f} for 1-4 "
                            "hunters, Caravan quests x{:.2f} first",
                            s.hp[0], s.hp[1], s.hp[2], s.hp[3], s.village));
            st.host = s;
            st.have_host = true;
        }
    }
    if (role != 2 && st.have_host) {
        st.have_host = false;
        Log("monster health: out of the hall: this console's own values again");
    }
}

// ── The small monsters' sync

/// `monster`'s status block if it is a small monster with a network id (10000 and up), else 0.
u32 SmallInfo(RCtx* ctx, u32 monster) {
    const u32 info = HeapPointer(monster) ? rd32(ctx, monster + EM_INFO) : 0;
    if (!HeapPointer(info)) return 0;
    const u32 id = rd16(ctx, info + INFO_NET_ID);
    return id >= ZAKO_FIRST && id != 0xffff ? info : 0;
}

void MarkSmall(RCtx* ctx, u32 info, int state, int master_slot) {
    const u32 flags = rd32(ctx, info + INFO_FLAGS);
    const u32 want = state == 0 ? flags & ~F_SYNCED : flags | F_SYNCED;
    if (want != flags) wr32(ctx, info + INFO_FLAGS, want);
    const u8 runs = state == 2 ? 0 : 1;
    if (rd8(ctx, info + INFO_RUNS_HERE) != runs) wr8(ctx, info + INFO_RUNS_HERE, runs);
    const u8 master = static_cast<u8>(state == 2 ? master_slot : st.me);
    if (rd8(ctx, info + INFO_MASTER) != master) wr8(ctx, info + INFO_MASTER, master);
}

State::Marked* FindMarked(u32 monster, u32 info, u16 id) {
    for (State::Marked& m : st.marked) {
        if (m.monster == monster && m.info == info && m.id == id) return &m;
    }
    return nullptr;
}

/// A marked small monster's own fields back (flag 8, whether this console runs it, its master).
void Unmark(RCtx* ctx, const State::Marked& m) {
    const u32 flags = rd32(ctx, m.info + INFO_FLAGS), want = (flags & ~F_SYNCED) | m.synced;
    if (want != flags) wr32(ctx, m.info + INFO_FLAGS, want);
    if (rd8(ctx, m.info + INFO_RUNS_HERE) != m.runs) wr8(ctx, m.info + INFO_RUNS_HERE, m.runs);
    if (rd8(ctx, m.info + INFO_MASTER) != m.master) wr8(ctx, m.info + INFO_MASTER, m.master);
}

/// Every marked small monster still in sEnemy's slots (the same monster, status block and id) gets its own fields
/// back, and the list is emptied (one gone from the slots is never written again). With `state` > 0, those of
/// `keep_area` stay marked (the caller marks them again). Returns how many got their fields back.
int UnmarkAll(RCtx* ctx, int state = 0, int keep_area = -1) {
    const u32 sen = rd32(ctx, SENEMY);
    std::vector<State::Marked> kept;
    int n = 0;
    for (u32 k = 0; HeapPointer(sen) && k < ENEMY_SLOT_COUNT; ++k) {
        const u32 monster = rd32(ctx, sen + ENEMY_SLOTS + 4 * k), info = SmallInfo(ctx, monster);
        if (info == 0) continue;
        const State::Marked* m = FindMarked(monster, info, static_cast<u16>(rd16(ctx, info + INFO_NET_ID)));
        if (m == nullptr) continue;
        if (state > 0 && keep_area >= 0 && static_cast<int>(rd8(ctx, info + INFO_AREA)) == keep_area) {
            kept.push_back(*m);
            continue;
        }
        Unmark(ctx, *m);
        ++n;
    }
    st.marked.swap(kept);
    return n;
}

/// The small monsters of `area` marked for `state` (1 runs them here, 2 follows `master_slot`), their own fields kept
/// first; the marked ones of any other area get theirs back.
void MarkArea(RCtx* ctx, int state, int area, int master_slot) {
    if (!st.test_old) UnmarkAll(ctx, state, area);
    const u32 sen = rd32(ctx, SENEMY);
    for (u32 k = 0; HeapPointer(sen) && k < ENEMY_SLOT_COUNT; ++k) {
        const u32 monster = rd32(ctx, sen + ENEMY_SLOTS + 4 * k), info = SmallInfo(ctx, monster);
        if (info == 0 || (!st.test_old && static_cast<int>(rd8(ctx, info + INFO_AREA)) != area)) continue;
        const u16 id = static_cast<u16>(rd16(ctx, info + INFO_NET_ID));
        if (FindMarked(monster, info, id) == nullptr) {
            st.marked.push_back({monster, info, id, rd32(ctx, info + INFO_FLAGS) & F_SYNCED,
                                 static_cast<u8>(rd8(ctx, info + INFO_RUNS_HERE)), static_cast<u8>(rd8(ctx, info + INFO_MASTER))});
        }
        MarkSmall(ctx, info, state, master_slot);
    }
}

void ClaimsIn() {
    std::vector<std::pair<std::array<std::uint8_t, 6>, std::vector<std::uint8_t>>> in;
    st.platform->TakePortMessages(&in);
    const std::array<std::uint8_t, 6> host = st.platform->LocalWirelessHost();
    for (const auto& [from, m] : in) {
        std::uint32_t magic = 0;
        if (m.size() < 16) continue;
        std::memcpy(&magic, m.data(), 4);
        // (magic, version, game, the sender's player number, area, claim, its network's host: another group's are left)
        if (magic != CLAIM_MAGIC || m[4] < 1 || m[5] != 4 || m[6] > 3 || std::memcmp(m.data() + 10, host.data(), 6) != 0) {
            continue;
        }
        st.claims[m[6]] = {NowS(), m[7] == 0xff ? -1 : static_cast<int>(m[7]), m[8] != 0};
    }
}

void SendClaim(int me, int area, bool claim) {
    std::vector<std::uint8_t> m(16, 0);
    std::memcpy(m.data(), &CLAIM_MAGIC, 4);
    m[4] = 1, m[5] = 4, m[6] = static_cast<std::uint8_t>(me);
    m[7] = static_cast<std::uint8_t>(area < 0 ? 0xff : area), m[8] = claim ? 1 : 0;
    const std::array<std::uint8_t, 6> host = st.platform->LocalWirelessHost();
    std::memcpy(m.data() + 10, host.data(), 6);
    st.platform->SendHostMessage(m);
}

/// Once a frame (at most every 33 ms): every hunter's area (debounced 0.7 s), who runs this area's small monsters, and
/// their marks: only while this console's hunter stands in an area with another hunter, only on that area's small
/// monsters. At any other moment (alone, the sync off, out of the quest, offline, and at once when this hunter's area
/// changes, before the 0.7 s) every monster marked here gets its own fields back, and no other one is written. (The
/// 1.0.2.6 marks outlived a change of area: the game kept the old area's marked small monster as a synced one past its
/// area's end, its AI tables let go under it: "bad guest memory access" at 0x0eef0d1f in its action set-up, players'
/// logs, lr 0x00946184 / v1.0 0x00945aec.)
void SyncFrame(RCtx* ctx, bool in_quest) {
    const double now = NowS();
    if (now - st.sync_last < 0.033 && now >= st.sync_last) return;
    st.sync_last = now;
    const u32 gc = rd32(ctx, GAME_CONTROL);
    const bool online = st.platform != nullptr && st.platform->LocalWirelessRole() != 0 && HeapPointer(gc) &&
                        rd8(ctx, gc + GC_ONLINE) != 0;
    if (st.platform != nullptr) ClaimsIn();
    const bool testing = st.test_state == 1 || st.test_state == 2;
    if (!st.sync_small || !(online || testing) || !in_quest) {
        if (!st.marked.empty()) {
            const int n = in_quest ? UnmarkAll(ctx) : 0;
            st.marked.clear();
            Log(fmt::format("small monsters: as the game runs them again ({} given their own marks back)", n));
        }
        st.area = -1, st.claiming = st.master = false, st.sync_state = -1, st.master_slot = -1, st.sent_area = -2,
        st.sent_claim = -1;
        return;
    }
    const int me = static_cast<s8>(rd8(ctx, gc + GC_PLAYER));
    const u32 sp = rd32(ctx, SPLAYER);
    if (me < 0 || me > 3 || !HeapPointer(sp)) return;  // (keep the last state: a passing glitch)
    st.me = me;
    for (int i = 0; i < 4; ++i) {
        const u32 unit = rd32(ctx, sp + SPLAYER_UNITS + 4 * static_cast<u32>(i));
        const u32 state = HeapPointer(unit) ? rd32(ctx, unit + HUNTER_STATE) : 0;
        const int v = HeapPointer(state) ? rd8(ctx, state + STATE_AREA) : -1;
        State::SlotArea& a = st.slot_areas[static_cast<std::size_t>(i)];
        a.raw = v;
        if (v == a.stable) {
            a.cand = v;
        } else if (v != a.cand) {
            a.cand = v, a.since = now;
        } else if (now - a.since >= STABLE_S) {
            a.stable = v;
        }
    }
    if (st.trace == 3) {  // (research, online_trace = move: the hunter's words whose only change is bit 16, by frame)
        static std::vector<u32> prev;
        static int prev_raw = -2;
        const u32 unit = rd32(ctx, sp + SPLAYER_UNITS + 4 * static_cast<u32>(me));
        const int raw = st.slot_areas[static_cast<std::size_t>(me)].raw;
        const u32 frame = rd32(ctx, FRAME_COUNTER);
        if (raw != prev_raw) Log(fmt::format("move trace: f{} area byte {} -> {}", frame, prev_raw, raw)), prev_raw = raw;
        {  // (and the game control's area word, and the small monsters in sEnemy's slots: which goes first)
            static u32 prev_gca = 0xffffffff;
            static int prev_small = -1;
            const u32 gca = HeapPointer(gc) ? rd32(ctx, gc + 0xc90) : 0;
            if (gca != prev_gca) Log(fmt::format("move trace: f{} game control area (+0xc90) {:08x} -> {:08x}", frame, prev_gca, gca)), prev_gca = gca;
            const u32 sen = rd32(ctx, SENEMY);
            int small = 0;
            for (u32 k = 0; HeapPointer(sen) && k < ENEMY_SLOT_COUNT; ++k) small += SmallInfo(ctx, rd32(ctx, sen + ENEMY_SLOTS + 4 * k)) != 0;
            if (small != prev_small) Log(fmt::format("move trace: f{} small monsters in the slots {} -> {}", frame, prev_small, small)), prev_small = small;
        }
        if (HeapPointer(unit)) {
            if (prev.size() != 0xC00) prev.assign(0xC00, 0);
            for (u32 k = 0; k < 0xC00; ++k) {
                const u32 v = rd32(ctx, unit + 4 * k);
                if ((v ^ prev[k]) == 0x10000) {
                    Log(fmt::format("move trace: f{} hunter +0x{:x} bit 16 {} ({:08x}, area byte {})", frame, 4 * k,
                                    (v >> 16) & 1, v, raw));
                }
                prev[k] = v;
            }
        }
    }
    const int area = st.slot_areas[static_cast<std::size_t>(me)].stable;
    const bool in_area = area >= 0 && area < 0x40;
    if (area != st.area) st.claiming = false;  // (a new area: claims start over)
    int here = 0, master_slot = -1;
    bool lower_claim = false;
    for (int i = 0; i < 4; ++i) {
        if (!in_area || st.slot_areas[static_cast<std::size_t>(i)].stable != area) continue;
        ++here;
        const State::Claim& c = st.claims[static_cast<std::size_t>(i)];
        if (i != me && c.claim && c.area == area && now - c.at < CLAIM_STALE_S) {
            if (master_slot < 0) master_slot = i;
            if (i < me) lower_claim = true;
        }
    }
    if (st.claiming && lower_claim) st.claiming = false;  // (arrived together: the lower player number keeps it)
    if (!st.claiming && master_slot < 0 && in_area) st.claiming = true;  // nobody runs this area: we do
    if (st.claiming != (st.sent_claim == 1) || area != st.sent_area || now - st.claim_sent_at > 0.5) {
        SendClaim(me, area, st.claiming);
        st.sent_area = area, st.sent_claim = st.claiming, st.claim_sent_at = now;
    }
    st.area = area, st.master = st.claiming;
    // this hunter's area as read now: a change cuts the sync at once (the game lets the old area's monsters go as the
    // new one comes; none of them may be left marked), the claims wait for STABLE_S
    // (1.1: and not on its way out: 4u-native's 1.0.2.7 reports still closed in a hunt as the hunter left an area, a
    // marked small monster's action set-up reading its freed tables, lr 0x00914f74, Discord 1580746600332918955)
    const u32 my_unit = rd32(ctx, sp + SPLAYER_UNITS + 4 * static_cast<u32>(me));
    // (the bit comes and goes while the hunter brushes an area's edge: no marks again until it has been off LEAVE_HOLD_S)
    if (HeapPointer(my_unit) && (rd32(ctx, my_unit + HUNTER_MOVE_FLAGS) & MOVE_AREA_EXIT) != 0) st.leave_seen = now;
    const bool leaving = st.leave_seen > 0 && now - st.leave_seen < LEAVE_HOLD_S && now >= st.leave_seen;
    const bool settled = in_area && (st.test_old || st.slot_areas[static_cast<std::size_t>(me)].raw == area) && !leaving;
    int state = !settled || here <= 1 ? 0 : st.master ? 1 : master_slot >= 0 ? 2 : 0;
    if (testing) state = settled ? st.test_state : 0, master_slot = state == 2 ? (me == 0 ? 1 : 0) : -1;
    st.master_slot = state == 2 ? master_slot : -1;
    if (state != st.sync_state) {
        Log(fmt::format("small monsters: player {}, area {}, {} hunter(s) here: {}", me, area, here,
                        state == 0 ? "local (as the game runs them)"
                        : state == 1 ? "run here, sent to the others"
                                     : fmt::format("follow player {}", master_slot)));
        st.sync_state = state;
    }
    if (state == 0) {
        if (!st.marked.empty()) {
            const int n = UnmarkAll(ctx);
            if (st.trace != 0) {
                Log(fmt::format("small monsters: {} given their own marks back ({})", n,
                                leaving ? "this hunter on its way out of the area"
                                : !settled ? "this hunter's area changing" : "alone in the area"));
            }
        }
        return;
    }
    MarkArea(ctx, state, area, master_slot);
}

// ── Research: the monsters of the quest, a line a second each; the quest start's memory

void Trace(RCtx* ctx) {
    const u32 frame = rd32(ctx, FRAME_COUNTER);
    // (a line a second by the PC's clock, its milliseconds in the line: two consoles' lines of one moment pair up)
    static long long last_s = 0;
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch()).count();
    if (ms / 1000 == last_s) return;
    last_s = ms / 1000;
    const u32 sen = rd32(ctx, SENEMY);
    if (!HeapPointer(sen)) return;
    int players = 0;
    if (const u32 sp = rd32(ctx, SPLAYER); HeapPointer(sp)) {
        for (u32 i = 0; i < 4; ++i) players += HeapPointer(rd32(ctx, sp + SPLAYER_UNITS + 4 * i));
    }
    Log(fmt::format("online_trace t{} f{}: hunters' areas {} {} {} {}, sync state {} (area {}, master {})", ms, frame,
                    st.slot_areas[0].stable, st.slot_areas[1].stable, st.slot_areas[2].stable, st.slot_areas[3].stable,
                    st.sync_state, st.area, st.master));
    for (u32 k = 0; k < ENEMY_SLOT_COUNT; ++k) {
        const u32 monster = rd32(ctx, sen + ENEMY_SLOTS + 4 * k);
        const u32 info = HeapPointer(monster) ? rd32(ctx, monster + EM_INFO) : 0;
        if (!HeapPointer(info)) continue;
        const bool large = LargeMonsterInfo(ctx, monster) != 0;
        // (the game's own numbers for a large one: its base health, [[[[0x00f3a020] + 4 kind]] + 0xb4], and its row's
        // health factor as the game has it, put back from the port's scaling: what 0x00934028 makes of them)
        std::string game;
        if (large) {
            const u32 table = rd32(ctx, MONSTER_TABLE);
            const u32 entry = DataPointer(table) ? rd32(ctx, table + 4 * rd8(ctx, info + INFO_KIND)) : 0;
            const u32 data = DataPointer(entry) ? rd32(ctx, entry) : 0;
            const u32 bases = DataPointer(data) ? rd32(ctx, data + 0xb4) : 0;
            const u32 row = rd8(ctx, info + INFO_HP_ROW);
            const u32 rows = rd32(ctx, DIFFICULTY);
            if (DataPointer(bases) && DataPointer(rows)) {
                const int base = static_cast<std::int32_t>(rd32(ctx, bases));
                float f = AsFloat(rd32(ctx, rows + row * ROW_SIZE));
                if (row < st.written.size() && rd32(ctx, rows + row * ROW_SIZE) == st.written[row]) f = AsFloat(st.original[row]);
                game = fmt::format(" (base {} x row {:.2f} = {} as the game makes it, x{:.2f} = {})", base, f,
                                   static_cast<int>(f * static_cast<float>(base)), st.factor,
                                   static_cast<int>(f * st.factor * static_cast<float>(base)));
            }
        }
        float c[3];
        for (u32 i = 0; i < 3; ++i) c[i] = AsFloat(rd32(ctx, monster + UNIT_CENTER + 4 * i));
        Log(fmt::format("online_trace t{} f{} slot {} {} id {} flags {:08x} runs {} master {} kind {} area {} state {:x} "
                        "health {}/{} row {} at {:.0f} {:.0f} {:.0f} (players {}){}",
                        ms, frame, k, large ? "large" : "small", rd16(ctx, info + INFO_NET_ID), rd32(ctx, info + INFO_FLAGS),
                        rd8(ctx, info + INFO_RUNS_HERE), static_cast<s8>(rd8(ctx, info + INFO_MASTER)),
                        rd8(ctx, info + INFO_KIND), rd8(ctx, info + INFO_AREA),
                        rd8(ctx, info + INFO_STATE), static_cast<std::int32_t>(rd32(ctx, info + INFO_HEALTH)),
                        static_cast<std::int32_t>(rd32(ctx, info + INFO_HEALTH + 4)), rd8(ctx, info + INFO_HP_ROW), c[0],
                        c[1], c[2], players, game));
    }
}

void DumpRegion(RCtx* ctx, const std::string& name, u32 address, u32 size) {
    if (st.platform == nullptr || !DataPointer(address)) return;
    std::vector<char> bytes(size);
    for (u32 i = 0; i < size; i += 4) {
        const u32 v = rd32(ctx, address + i);
        std::memcpy(bytes.data() + i, &v, std::min<u32>(4, size - i));
    }
    const std::string path = st.platform->UserDir() + name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Log(fmt::format("online_trace: {} ({:08x}, {} bytes)", name, address, size));
}

}  // namespace

bool SetOption(const std::string& key, const std::string& value) {
    auto factor = [&](float* to) {
        const float f = std::strtof(value.c_str(), nullptr);
        *to = SaneFactor(f) ? f : std::clamp(std::isfinite(f) ? f : 1.0f, FACTOR_MIN, FACTOR_MAX);
    };
    if (key.size() == 12 && key.compare(0, 11, "monster_hp_") == 0 && key[11] >= '1' && key[11] <= '4') {
        factor(&st.own.hp[static_cast<std::size_t>(key[11] - '1')]);
    } else if (key == "monster_hp_village") {
        factor(&st.own.village);
    } else if (key == "village_in_hub") {
        st.village_in_hub = !(value == "0" || value == "off" || value == "false" || value == "no");
    } else if (key == "village_view") {  // (the counter's set: "caravan" or "hall", at the next frame in the hall)
        st.view_asked = value == "caravan" || value == "village" || IsOn(value) ? 1 : 0;
    } else if (key == "sync_small_monsters") {
        st.sync_small = !(value == "0" || value == "off" || value == "false" || value == "no");
        return true;
    } else if (key == "online_test_state") {
        st.test_state = std::atoi(value.c_str());
        return true;
    } else if (key == "online_test_old") {
        st.test_old = IsOn(value);
        return true;
    } else if (key == "online_trace") {
        st.trace = value == "dump" ? 2 : value == "move" ? 3 : IsOn(value) ? 1 : 0;
    } else {
        return false;
    }
    st.last_send = -1e9;  // (the host says it at once)
    return true;
}

void Reset() {
    Platform* platform = st.platform;
    void (*log)(const std::string&) = st.log;
    st = State{};
    st.platform = platform;
    st.log = log;
}

void Install(Platform* platform, void (*log)(const std::string& line)) {
    st.platform = platform;
    st.log = log;
}

void Describe(std::vector<std::string>& log) {
    const Settings& s = st.own;
    if (!(s == Settings{})) {
        log.push_back(fmt::format("monster health in the hall's quests: x{:.2f} / {:.2f} / {:.2f} / {:.2f} for 1-4 hunters, "
                                  "Caravan quests in the hall x{:.2f} first",
                                  s.hp[0], s.hp[1], s.hp[2], s.hp[3], s.village));
    }
}

void Frame(RCtx* ctx) {
    Messages();
    const u32 top = TopArea(ctx);
    if (top == VT_AVILLAGE && !st.written.empty()) Restore(ctx, "back in town");
    SyncFrame(ctx, top == VT_AQUEST);
    if (st.trace != 0 && top == VT_AQUEST) Trace(ctx);
    if (top == VT_AVILLAGE) VillageStep(ctx);
}

// The per-monster receive (r0 the monster, r2 the message: byte 1 the sender's player number). The game never sends a
// small monster's message (it makes none of them synced): every one comes from a console that syncs them. This console
// takes one only into a copy it marked to follow, in its own area, from the master it follows there; any other (the
// sync off or this console running them, another area, the area changing, a monster not marked here, a sender out of
// range) is dropped, so nothing from the room reaches a small monster the game runs itself.
void EmReceive(RCtx* ctx, RFunc original) {
    if (const u32 info = SmallInfo(ctx, ctx->r[0]); info != 0) {
        const u32 message = ctx->r[2];
        const int sender = message != 0 ? static_cast<int>(rd8(ctx, message + 1)) : -1;
        const bool take = st.sync_state == 2 && sender >= 0 && sender <= 3 && sender == st.master_slot &&
                          st.slot_areas[static_cast<std::size_t>(sender)].stable == st.area &&
                          static_cast<int>(rd8(ctx, info + INFO_AREA)) == st.area &&
                          FindMarked(ctx->r[0], info, static_cast<u16>(rd16(ctx, info + INFO_NET_ID))) != nullptr;
        if (!take) {
            if (st.trace >= 2) {
                Log(fmt::format("small monsters: a message from player {} dropped (state {}, monster {} in area {})", sender,
                                st.sync_state, rd16(ctx, info + INFO_NET_ID), rd8(ctx, info + INFO_AREA)));
            }
            rc_hook_return(ctx);
            return;
        }
    }
    original(ctx);
}

void PadStep(RCtx* ctx, u32 held) {
    const u32 pressed = held & ~st.pad_held;
    st.pad_held = held;
    if (!(pressed & (PAD_L | PAD_R))) return;
    const u32 lobby = rd32(ctx, LOBBY);
    const u8 menu = HeapPointer(lobby) ? rd8(ctx, lobby + LOBBY_MENU) : 0;
    if (st.trace != 0) {
        Log(fmt::format("online_trace: {} pressed f{}: lobby {:08x} menu {} page {} {} {}", (pressed & PAD_L) ? "L" : "R",
                        rd32(ctx, FRAME_COUNTER), lobby, menu, HeapPointer(lobby) ? rd8(ctx, lobby + LOBBY_PAGE) : 0,
                        HeapPointer(lobby) ? rd8(ctx, lobby + LOBBY_PAGE + 1) : 0,
                        HeapPointer(lobby) ? rd8(ctx, lobby + LOBBY_PAGE + 2) : 0));
    }
    // (the counter's cards: a menu has the buttons and the touch screen's page is 0 over the hall's 20, as seen at both
    // Questatrices; walking, menu 0 and page 20; L / R of other menus, the item box's pages, leave it alone)
    const bool cards = menu == 1 && HeapPointer(lobby) && rd8(ctx, lobby + LOBBY_PAGE) == 0 &&
                       rd8(ctx, lobby + LOBBY_PAGE + 1) == 20;
    const u32 holder = rd32(ctx, QUEST_HOLDER);
    if (st.village_in_hub && cards && HeapPointer(holder) && holder == st.combined_holder && st.combined_wait == 0 &&
        HallTown(ctx) && rd32(ctx, holder + HOLDER_TABLE) == CARAVAN_TABLE) {
        ShowView(ctx, holder, !st.view_caravan);
    }
}

void QuestStarting(RCtx* ctx, u32 quest) {
    const u32 gc = rd32(ctx, GAME_CONTROL);
    const u8 town = HeapPointer(gc) ? rd8(ctx, gc + GC_AREA_TYPE) : 0;
    const bool hall = town == 1 || town == 0xc || town == 0xe || town == 0xf;
    const bool village = quest != 0 && quest <= 9999;  // (a Caravan quest: the game's own test, 0x006a22c8)
    const Settings& s = Effective();
    const int n = std::clamp(Hunters(ctx), 1, 4);
    const float f = village && !hall ? 1.0f : s.hp[static_cast<std::size_t>(n - 1)] * (village ? s.village : 1.0f);
    const bool ok = Apply(ctx, f);
    if (quest != st.said_quest || f != st.said_factor) {
        st.said_quest = quest;
        st.said_factor = f;
        if (village && !hall) {
            Log(fmt::format("monster health: quest {} is the caravan's: the game's", quest));
        } else if (!ok) {
            Log(fmt::format("monster health: quest {}: the difficulty table isn't where it should be, the game's", quest));
        } else {
            Log(fmt::format("monster health: quest {}, {} hunter(s): large monsters x{:.2f}{}{} ({} rows)", quest, n, f,
                            village ? " (a Caravan quest in the hall)" : "", st.have_host ? " (the hall's host's values)" : "",
                            st.original.size()));
        }
        if (st.trace != 0) {
            const u32 holder = rd32(ctx, QUEST_HOLDER);
            Log(fmt::format("online_trace: quest start f{}: quest {} (the holder's {}), town kind {}, role {}, holder {:08x}, "
                            "lobby {:08x}",
                            rd32(ctx, FRAME_COUNTER), quest, HeapPointer(holder) ? rd32(ctx, holder + HOLDER_QUEST) : 0, town,
                            st.platform ? st.platform->LocalWirelessRole() : -1, holder, rd32(ctx, LOBBY)));
            if (st.trace == 2) {
                const std::string tag = fmt::format("online_qs_{}_f{}", quest, rd32(ctx, FRAME_COUNTER));
                DumpRegion(ctx, tag + "_holder.bin", holder, 0x10000);
                DumpRegion(ctx, tag + "_lobby.bin", rd32(ctx, LOBBY), 0x1f580);
                DumpRegion(ctx, tag + "_gc.bin", gc, 0x3000);
                DumpRegion(ctx, tag + "_net.bin", rd32(ctx, NETWORK), 0x40640);
            }
        }
    }
}

}  // namespace Port::Online
