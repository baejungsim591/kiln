// SPDX-License-Identifier: MIT
// kiln.content: mod-made entries through the registry (dev.32 round 3, the Gate lane G6; DESIGN 8.1 rows newcontent.cpp and
// gamedata_clones.cpp, 8.4 rows 6 and 7).
//
// One definition path. A registry entry add (`AddLike`, a data pack's `"entry": "add"`) lowers into the definition function
// of the entry's back-end, and every older front-end ends in the same one:
//   items, recipes            nc_define (newcontent.cpp): NewContent.Register, Kiln.Blocks' items and recipes, packs' items/recipes
//   creatures, impacts        kiln.gamedata template clones   (clones_define, gamedata_clones.cpp)
//   buffs, perks              kiln.gamedata buff / perk clones (Kiln.Blocks' status and perk blocks, GameDataRegistry.Define)
//   abilities                 kiln.gamedata sequence clones
//   skills                    kiln.skills node definitions (a node like another, its links built into the tree at boot)
//   loot                      the added item's own random-loot entry (its definition's "loot", like another item)
//   stations                  a workshop of the mod's own (the recipes naming the station build it, newcontent's workshops)
//   drops                     a drop table of the mod's own: a copy of the like game table served by kiln.assets as a new
//                             DefaultInventoryResource under the entry's GUID (kiln#198; drop_table_put below)
// An entry made by an older front-end keeps its own path and timing (same GUID, bytes and values; owner decision D6) and is a
// registry entry too: at each world's begin (after the mods' OnLoad and the world's ready) it is adopted under a Kiln id of its mod, with its base as
// `like`, so registry.json lists it as added and other mods' registry edits reach it through the live back-end.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "registry_live.h"

namespace kc {

enum class EntryBackend : uint8_t { None, Content, GameData, Skills, Loot, Station, DropTable };
// The back-end that defines an added entry of `registry`; kind: the content kind (KILN_CONTENT_*) or the gamedata section
// (KILN_GD_*) it lands in. None: the registry has no entry add.
EntryBackend registry_entry_backend(const std::string& registry, uint32_t* kind = nullptr);

// The batch source of an adopted entry: "front-end:<what>". Such a definition is never defined again by the registry.
inline constexpr char kFrontEndSource[] = "front-end:";
inline bool front_end_definition(const registry::EntryDefinition& d) { return d.source.rfind(kFrontEndSource, 0) == 0; }

// A definition an older front-end made (kiln.gamedata define, NewContent.Register, a pack's add list, a block).
struct FrontEndEntry {
    bool gamedata = false;  // section is a KILN_GD_* section; else kind is KILN_CONTENT_ITEMS / RECIPES
    uint32_t section = 0;
    std::string guid;   // lower-case GUID text
    std::string name;   // its debug name
    std::string base;   // as the definition named it: a GUID, "0x<id>", or a name
    std::string mod;    // the owner's mod id
    std::string what;   // "kiln.gamedata define", "NewContent.Register", ...
};
// The definitions older front-ends made in this process that a registry entry can stand for (not Kiln's own, not
// placeholders, not a server's sync, not the registry's own). Native: gamedata_clones.cpp and newcontent.cpp.
std::vector<FrontEndEntry> clones_front_end_entries();
std::vector<FrontEndEntry> nc_front_end_entries();

// Adopts `defs` into `in` (a world's begin, or a deferred base's install): one add per entry and registry under its
// mod, with `like` its base where the base is an entry there, then the composition again. Returns how many entries; notes:
// why one was left out (kiln.log).
size_t registry_entries_adopt(RegistryLive* in, const std::vector<FrontEndEntry>& defs, std::vector<std::string>* notes);
// registry_entries_adopt over this process's definitions (clones_front_end_entries, nc_front_end_entries), with the adopted
// clones marked for the live back-end and the notes in kiln.log. RegistryLive::adopt (stage_service.cpp wires it; registry_live.cpp calls it at each world's begin and at install_live_base).
size_t registry_entries_adopt_native(RegistryLive* in);
// The Kiln id an adopted definition gets in `registry`: <mod>:<its name without the "<mod>." prefix>, lower case, every
// character outside a-z 0-9 . _ - as '_'; empty when no id fits.
std::string front_end_id(const std::string& mod, const std::string& name);

// The native back-ends (stage_service.cpp wires them into RegistryLive): whether an added or adopted entry registered in this
// world, and the copied effective values a placeholder keeps (items, recipes; the others keep their definition).
bool registry_entry_registered_native(const registry::EntryRef& ref, std::string* why);
void registry_entry_record_native(const registry::EntryRef& ref, const registry::json& fields);
// Every added and adopted entry the live back-end may find in kiln.gamedata's sections (a clone is no entry of a registry
// otherwise: the registries name the game's entries). gamedata_clones.cpp.
void clones_registry_mark(const uint8_t guid[16]);
bool clones_registry_known(const uint8_t guid[16]);
// Whether kiln.gamedata defines clones of `section` on this build (templates: the game's template registration resolved).
bool clones_section_available(uint32_t section, std::string* why);
// The state kiln.gamedata gives a clone ("registered", "defined", "pending", "error", ...); empty for none.
std::string clones_state(const uint8_t guid[16], std::string* problem);

// G6b: the links a start adds between nodes of the game's skill tree (skills.links of a game node: the nodes its composed value
// names that its base does not), by the mod of the field's last registry row, as kiln.skills link definitions {"from": "0x<the
// named node>", "to": "0x<the node>"} (the tree kiln.skills builds at the start has them; a link taken away is the live back-end's,
// registry_live.cpp). Only game nodes on both ends: an added node's links are its definition's.
std::map<std::string, registry::json> registry_skill_links(const RegistryLive& in);
// kiln.skills: each mod's links under an owner of its own, never cached ({"mod", "cache": false, "links": [...]}); a mod no longer
// named has its links taken back.
void registry_skill_links_native(const std::map<std::string, registry::json>& by_mod);

// The kiln.skills define document of an added skill node (registry_entry_define_native): {"mod", "cache": false, "nodes": [the node]}.
// The node is its mod's (kiln.skills orders the native slots by mod, so one mod's nodes never move for another's) and stays out of
// kiln.skills' cache of code definitions: the registry defines it again at every start, and a node its mod no longer adds is gone.
registry::json registry_skills_document(const registry::json& body);

// drops (kiln#198): a mod's own drop table. The game finds a table by its GUID through its resource system (DefaultInventoryAcquire,
// docs/re/content.md 3), so a copy of the like table's resource (keen::ecs::DefaultInventoryResource, self-relative inside) served
// by kiln.assets as a new resource under the entry's GUID is a table the game loads like its own; kiln.content registers it when
// the game first loads it, and the registry's rows on the added entry bind to it there. body: {"guid", "base"} (the like table's
// GUID). Puts nothing when the bytes it served before are the same (a later start of the process). false + *why: refused.
inline constexpr uint32_t kDropTableResourceType = 0x3eb1bc48u;  // FNV-1a("keen::ecs::DefaultInventoryResource")
bool drop_table_put(const KilnAssetsApi* assets, KilnOwner owner, const registry::json& body, std::string* why);
// Whether kiln.assets serves the added table (body "guid"): its registration in this process.
bool drop_table_served(const KilnAssetsApi* assets, const std::string& guid, std::string* why);
// The registry's base lists the game's drop tables: one kiln.assets serves as new is a mod's (an added entry), never a game entry.
bool drop_table_listed(const KilnAssetsApi* assets, const KilnAssetKey& key);
// The entry is not added in this start (registry_entry_forget_native): what its owner put comes off.
void drop_table_take_back(const KilnAssetsApi* assets, KilnOwner owner);

// J3c's open point (G6): newcontent's item clones follow a replayed package's stand-ins once they are put; registry_live.cpp calls
// it after put_stand_ins, newcontent.cpp installs nc_follow_stand_ins (unset in a build or a test without newcontent).
inline void (*registry_live_after_stand_ins)() = nullptr;
void nc_follow_stand_ins();

// G6b (drop-stack add): the drops registry appends stacks to a table (entries past the game's stacks, `list.append`) through
// kiln.content's new-content back-end, the one that gives new items' stacks to drop tables (a definition's "drops"):
// registry_live.cpp says which items it appends (registry_live_drop_appends, in order), newcontent.cpp puts them in the table's
// root group after the game's elements and its own new items' stacks, inert (no count, chance or weight: nothing of them drops
// until the registry's layers give their values), records them for the walk (drop_walk.h) and says where they are
// (nc_drop_appends). Either side unset (a build or a test without the other): nothing is appended, and the registry says so.
struct DropAppendItem {
    uint32_t item = 0;  // the item's 32-bit id
    uint8_t guid[16] = {};
};
struct DropAppendState {
    uint64_t sig = 0;               // drop_appends_sig of the items it was asked for
    bool ok = false;                // built as asked
    std::string why;                // when not
    std::vector<uintptr_t> stacks;  // the appended stacks, in the order asked
};
inline uint64_t drop_appends_sig(const std::vector<DropAppendItem>& items) {
    if (items.empty()) return 0;
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    };
    for (const DropAppendItem& x : items) {
        const uint8_t id[4] = {static_cast<uint8_t>(x.item), static_cast<uint8_t>(x.item >> 8), static_cast<uint8_t>(x.item >> 16), static_cast<uint8_t>(x.item >> 24)};
        mix(id, 4), mix(x.guid, 16);
    }
    return h ? h : 1;
}
// registry_live.cpp: the items the registry appends to the table now; false: none (or none it can name). Store lock held.
inline bool (*registry_live_drop_appends)(const Entry& table, std::vector<DropAppendItem>* out) = nullptr;
// newcontent.cpp: what it built for the table's registry appends (false: nothing asked of it), and the table built again now
// (the registry's appends as registry_live_drop_appends says them, the store flushed, the old drop rules and the registry's layers
// put again over the stacks the game reads now: drops_apply_rules). Store lock held, world thread.
inline bool (*nc_drop_appends)(uint32_t table, DropAppendState* out) = nullptr;
inline void (*nc_drop_appends_refresh)(const Entry& table) = nullptr;

}  // namespace kc
