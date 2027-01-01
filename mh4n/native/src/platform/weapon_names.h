// The weapons' names for the Smithy's weapon tree (1.0.2, port/src/weapon_tree.h), in the language the game shows its
// texts in: read once per language, on a thread of their own, from the game's RomFS as monster_names.h reads the
// monsters' (the update's first, then the game's, with the mods that are on laid over them): one lmd message file a
// class, <language>\msg\<class>Name_<language> (LswordName, SwordName, ... GaxeName: one text per weapon id) in
// <language>/data/core_common.arc. From the same file, the items' names (the recipes' materials: itemName_<language>) and
// the weapons' icons of the game's icon sheet (cmn_icon_GSM_NOMIP), for the tree's panel: the player's own files, read
// as the game runs (none of it is in the app).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mh4n::platform::weapon_names {

// The name of weapon `id` of equipment `type` (7 the great sword ... 20 the charge blade) in the game's `language`
// (UTF-8, trimmed); empty while they are being read, or with none. Any thread.
std::string Name(int language, int type, int id);

// The name of item `id` in the game's `language` (empty while being read, or with none). Any thread.
std::string Item(int language, int id);

// (1.2) The item wheel's (the app's item_wheel_ui.cpp): the game's icon sheet's large icons, all of them (columns x rows
// cells of `cell` pixels side by side, RGBA, grey: the game tints them by the item's colour), and each item's name,
// icon and colour by its id, in the game's `language` (MHXX's own texts: 0), from the player's RomFS. The icon and the
// colour where the game keeps its items' table as a file (MHXX, Generations); MH4U and MH3U have theirs in the game's
// memory, which the hooks read (Port::Hooks::WheelPouch). nullptr while they are being read (it starts that, once a
// language). Any thread.
struct ItemLooks {
    int cell = 0, columns = 0, rows = 0;
    std::vector<std::uint8_t> rgba;
    std::vector<std::string> names;          // by item id (empty: none)
    std::vector<std::uint8_t> icon, colour;  // by item id (empty: from the hooks)
};
std::shared_ptr<const ItemLooks> Looks(int language);

// The weapons' icons in the game's `language`: one cell a class (weapon_tree_panel.h's WeaponClass order), `cell`
// pixels a side, side by side, RGBA; false while being read or with none. Any thread.
bool Icons(int language, std::vector<std::uint8_t>* rgba, int* cell);

// Starts reading the names of `language`, once (nothing for -1 or a language the game has no texts in). Any thread.
void Prepare(int language);

// (tests) the names of every class in `language` read now through the game's RomFS (by type - 7, then by id): false,
// and why, when they could not be.
bool Read(int language, std::vector<std::vector<std::string>>* names, std::string* why);

}  // namespace mh4n::platform::weapon_names
