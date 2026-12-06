// SPDX-License-Identifier: MIT
// kiln.content, gamedata part: the game's ability / creature data as data-pack sections and the kiln.gamedata table.
//
//   gamedata_types.cpp  the game's reflection as a type graph (struct bases, blob arrays, variants, enums)
//   gamedata_walk.cpp   paths over live game memory: resolve, enumerate, read, parse values, config aliases
//   gamedata_res.cpp    resource sections (templates, arsenals, sequences, buffs, perks, skills, items) and the
//                       balance section (8): the resident BalancingTable of the world's BalancingRegistry, store kind 24
//   gamedata_packs.cpp  pack sections, item config paths, layers in kiln.content's store, tooltips, event order,
//                       config adds, export (content sync), external sections (other services' pack sections)
//   gamedata_api.cpp    boot, world hooks, the kiln.gamedata C table, dump
//
// Every change is a layer in kiln.content's store (store_put / store_drop_owner / store_flush), so revert on unload,
// pack reload, owner probing and world reset work as for items. Store kinds: GD_KIND_BASE + section.
// Docs: docs/kiln/services/gamedata.md (modder guide), docs/re/gamedata.md (evidence).
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "content.h"
#include "nlohmann/json.hpp"
#include "services/kiln_gamedata.h"
#include "services/kiln_types.h"

namespace kc {

using gjson = nlohmann::ordered_json;

constexpr uint32_t GD_KIND_BASE = 16;  // store slot kinds >= this are gamedata's (kind = GD_KIND_BASE + section)

// ---- hooks called by kiln.content (content.cpp, packs.cpp, store.cpp) ------------------------------------------
void gd_boot();
void gd_boot_patches_ready();  // subscribe after every module main, including progression widening
void gd_boot_patches_bind();  // the boot generation's resource patches (gamedata_bootpatch.cpp): collector "patches"
void gd_impactlife_bind();     // the stamina impact templates' LifeTime (gamedata_impactlife.cpp, kiln#116)
void gd_world_ready(uintptr_t world, uint32_t kind);
void gd_world_reset();
void gd_tick(uint64_t step);
void gd_packs_begin();
void gd_packs_end();
// One mod's pack application (apply_all_packs, store_mutex held; as nc_pack_mark in content.h): a pack
// that throws partway leaves nothing of the owner's packs behind. gd_pack_rollback(owner) puts the clones the owner's
// packs added or changed since the mark back as they were (one it added is orphaned, as a removed pack's is), forgets
// the config adds of its layers (store_drop_owner takes the layers off; what it added must not join the array again)
// and takes off what its packs applied in other services' sections (revert, every source of the owner; those waiting
// for their service are forgotten). Returns how many things came off. The packs that apply again in its place are
// journaled from there.
void gd_pack_mark(KilnOwner owner);
uint32_t gd_pack_rollback(KilnOwner owner);
void gd_pack_unmark();
void gd_owner_gone(KilnOwner owner);
void gd_owner_revoked(KilnOwner owner);  // the owner is revoked (not merely reverted): since 0.2.0-dev.29
void gd_pack_sections(KilnOwner owner, uint64_t seq_base, const gjson& doc, const std::string& source, ApplyResult* out);
// The "add" lists of the sections, before kiln.content's own sections (items may point at clones of the same pack).
void gd_pack_adds(KilnOwner owner, uint64_t seq_base, const gjson& doc, const std::string& source, ApplyResult* out);
bool gd_is_section(const std::string& k);
int gd_item_path(KilnOwner owner, uint64_t seq, const Entry& e, const std::string& path, const gjson& val,
                 const std::string& source, std::string* err);
uint32_t gd_export(gjson& doc, uint32_t kinds);
std::string gd_slot_what(const Slot& s, std::string* field_out);
std::string gd_layer_value(const Slot& s, const uint8_t* bytes);

namespace gd {

// ============================================================================================= types =============
enum : uint32_t {
    K_BOOL = 1, K_U8, K_S8, K_U16, K_S16, K_U32, K_S32, K_U64, K_S64, K_F32, K_F64,
    K_ENUM = 0x0C, K_BM8 = 0x0D, K_BM64 = 0x10, K_TYPEDEF = 0x11, K_STRUCT = 0x12, K_ARRAY = 0x13,
    K_BLOBARRAY = 0x18, K_BLOBSTRING = 0x19, K_BLOBOPT = 0x1A, K_BLOBVAR = 0x1B, K_REF = 0x1C, K_GUID = 0x1D,
};

struct TType;
struct TField {
    std::string name;
    uintptr_t type_rec = 0;
    uint32_t offset = 0;
    const TType* type() const;
};
struct TType {
    uintptr_t rec = 0;
    std::string name;   // qualified ("keen::ecs::LifeTime")
    std::string brief;  // without namespaces ("LifeTime")
    uint32_t hash = 0, size = 0, count = 0, kind = 0;
    uintptr_t inner_rec = 0;
    std::vector<TField> fields;     // structs: the base chain's fields first
    std::shared_ptr<EnumInfo> en;   // enums; bitmasks: their flag enum
    const TType* inner() const;     // typedef target, array / blob element, enum underlying, struct base
    const TType* resolved() const;  // through typedefs
    const TField* field(const std::string& n) const;  // exact, then ignoring case
};
const TType* type_at(uintptr_t rec);
const TType* type_hash(uint32_t hash);
const TType* type_named(const std::string& qname);

// ============================================================================================= walking ===========
struct Node {
    const TType* t = nullptr;  // resolved (never a typedef)
    uintptr_t addr = 0;
};
// A leaf the store can hold (<= 16 bytes): bool, integers, floats, enums, flag sets, keen::Time, single-scalar
// structs (keen::HashKey32), GUIDs and references. false: not a leaf.
bool leaf_of(const TType* t, Field* f);
// Reads a BlobArray / BlobVariant / BlobOptional / BlobString at addr.
bool blob_array(uintptr_t addr, uintptr_t* data, uint32_t* count);
bool blob_variant(uintptr_t addr, uint32_t* hash, uintptr_t* data, uint32_t* size);
std::string blob_string(uintptr_t addr);

enum class Root : uint8_t { Plain, Template, };
struct Resolved {
    Node node;                    // the leaf (or a struct node)
    std::string path;             // canonical path ("ImpactConfiguration.configValues.0xa19409b2")
    uintptr_t uivalues_owner = 0; // the struct that holds both the configurations and a uiValues array (tooltips)
    const TType* uivalues_type = nullptr;
    uintptr_t config = 0;         // the config entry (keen::impact::*Config) when the path named one
    const TType* config_type = nullptr;
    // config absent (an "add"): the Configurations node, the config id; node.t == nullptr
    uintptr_t add_configs = 0;
    uint32_t add_id = 0;
    std::string add_rest;         // the path below the config ("scaleFactor"), empty = its value
};
// Resolves a path below `root` (a struct node). `[*]` fans out (several results; none over an empty list: true with *out
// and *err empty). false + *err: no such path.
// *first_missing: the path's first segment did not exist at all (items: not ours).
bool identity_field(const std::string& name);  // ids, GUIDs of things: read-only
bool resolve(Root kind, Node root, const std::string& path, std::vector<Resolved>* out, std::string* err,
             bool* first_missing = nullptr);
// fix-views-perf: one member of a struct node, as resolve steps through a field (through typedefs, a variant's value, an optional's):
// *out the member's node, not yet dereferenced. false: the node holds no struct, or the struct has no such member.
bool member_node(const Node& at, const std::string& name, Node* out);
// Every leaf below a node, as (path, node) pairs, depth- and count-limited; `prefix` is prepended.
void enumerate(Root kind, Node root, const std::string& prefix, size_t limit,
               const std::function<void(const std::string&, const Node&, const Field&)>& fn);
// A node as JSON (structs as objects, arrays as lists, variants as {"$type", ...}); depth-limited.
gjson node_json(const Node& n, int depth = 8);
gjson leaf_json(const Field& f, const uint8_t* bytes, bool raw = false);  // raw: enums/flags as numbers (export)

// ---- config vocabulary (aliases) --------------------------------------------------------------------------------
std::vector<uint32_t> config_ids(const std::string& alias);  // alias / 0x id -> ids (several: ambiguous)
// The ids of the configs below a keen::impact::Configurations node whose type is one of briefs (by its name without namespaces:
// "Sint32ImpactConfig"), simple then scaled, in order (registry perks.value: a perk's one whole or fractional value).
std::vector<uint32_t> configs_of_types(const Node& configs, const std::vector<std::string>& briefs);
// Every config below a keen::impact::Configurations node, simple then scaled, in order (dev.32 R2d: the registry's raw map,
// buffs.configs): its id, its type's name without namespaces ("TimeImpactConfig"), whether it is a scaled one, and its node.
struct ConfigAt {
    uint32_t id = 0;
    std::string brief;
    bool scaled = false;
    Node node;
};
std::vector<ConfigAt> configs_at(const Node& configs);
std::string config_name(uint32_t id);                         // the best alias, else "0x%08x"
gjson configs_json();
void configs_build();                                         // program variables + the C++-read table (once)
// An existing entry with this config id somewhere in the game data (for adds): variant hash, size, bytes.
struct Exemplar {
    uint32_t hash = 0, size = 0;
    bool scaled = false;  // found in a `scaled` array
    std::vector<uint8_t> bytes;
};
bool config_exemplar(uint32_t id, Exemplar* out, std::string* err);
void configs_reset_exemplars();
// Walks every config list of the game data once per world (the exemplar scan); also notes the GUIDs of buffs that
// the game data references (BuffType configs, ApplyBuffEvent.buffTypeOverride, BuffType.onTimeout.followUp).
void configs_scan();

// ---- values -----------------------------------------------------------------------------------------------------
// Parses a JSON value for a leaf (numbers, bools, enum / flag names, GUID text, names of templates / sequences for
// references, {"mul","add","min","max","raiseOnly","lowerOnly","set"} ops on the original). *reset: {"reset": true}.
bool parse_leaf(const Field& f, const gjson& v, const uint8_t* original, uint8_t* out, bool* reset, std::string* err);

// ---- structural edits of a boot resource patch (gamedata_bootstruct.cpp) -----------------------------------------
// Made in the copy of a resource before its field writes, in this order: remove, add, copy (components), clear, remove,
// replace, append (lists); the copy only grows (a moved list or a new component's data goes behind its own bytes).
// *removed / *added / *appended: how many entries changed (0: nothing to do, still true).
bool boot_remove_components(const TType* type, const std::vector<std::string>& names, std::vector<uint8_t>* bytes, size_t* removed,
                            std::string* err);
bool boot_add_components(const TType* type, const std::vector<std::string>& names, std::vector<uint8_t>* bytes, size_t* added,
                         std::string* err);
// *first (when given): the index of the first value appended (the list's length before it).
bool boot_append(Root kind, const TType* root, const std::string& path, const std::vector<gjson>& values, bool above_last,
                 std::vector<uint8_t>* bytes, size_t* appended, std::string* err, size_t* first = nullptr);
// "clear": the list at `path` (any element type) made empty. *cleared: how many elements it had.
bool boot_clear(Root kind, const TType* root, const std::string& path, std::vector<uint8_t>* bytes, size_t* cleared, std::string* err);
// "replace": the list of scalars at `path` holds exactly `values` (a new list behind the copy). *written: values.size().
bool boot_replace(Root kind, const TType* root, const std::string& path, const std::vector<gjson>& values, std::vector<uint8_t>* bytes,
                  size_t* written, std::string* err);
// "remove" (EMBER #22): the elements of the list at `path` that match taken out of it: a list of structs or variants by the
// values of their members (`where`: {"<member>": <value>, ...}, "a.b" through a struct, "$type" a variant's type by its last
// name), a list of numbers, bools or enum members by value (`values`: any of them). The kept elements, in their order, go
// into a new list behind the copy, each list, string, optional and variant inside them still pointing at its own data.
// *removed: how many matched (0: none, the bytes as they were, still true).
bool boot_remove(Root kind, const TType* root, const std::string& path, const gjson& where, const std::vector<gjson>& values,
                 std::vector<uint8_t>* bytes, size_t* removed, std::string* err);
// "copyComponents": each component (by its type name) copied whole from another template's bytes, its lists, strings,
// optionals and variants with it (laid out behind the copy, offsets made relative to their new place): added when the
// template has none of that type, the first of that type replaced when it has. `from` names the source in messages.
struct CopySource {
    std::string brief, from;
    const uint8_t* data = nullptr;  // the source template's bytes (nullptr: not in this game build, or `why`)
    size_t len = 0;
    std::string why;                // why it was not read, when that is not a missing resource
};
// `max_bytes`: what the copy may grow to in all, every component's data and padding counted before it is allocated (the
// patched resource's cap).
bool boot_copy_components(const TType* type, const std::vector<CopySource>& copies, std::vector<uint8_t>* bytes, size_t* copied,
                          std::string* err, size_t max_bytes = 64u << 20);

// "$mergeColliders" (villager combat bodies, villagercombat.hpp; an edit only that expansion makes, never a mod's own key):
// the shapes of the source template's ColliderResourceComponent whose collider flags (isA) include one of `flags` are added
// to the same collider-mode entry (colliders[i]) of this template's own, beside its shapes, with their Jolt objects
// (shapeIndexList re-indexed) and the entry's combined flags. An entry that had no shape takes the source's physics setup
// and attachment slot; one whose attachment slot differs from the source entry's keeps its shapes alone (*skipped counts
// them). A shape the entry holds already, byte for byte, is not added again, so the merge made twice adds nothing. The
// layout is read by name from the game's reflection; a member it does not find refuses the merge. *added: shapes added.
struct MergeSource {
    std::string from;
    const uint8_t* data = nullptr;  // the source template's bytes, as the game has them (nullptr: not read, `why`)
    size_t len = 0;
    std::string why;
    std::vector<std::string> flags;  // keen::ecs::ColliderFlag names ("Combat", "Solid", "BlockCamera")
};
bool boot_merge_colliders(const TType* type, const MergeSource& src, std::vector<uint8_t>* bytes, size_t* added, std::string* err,
                          size_t max_bytes = 64u << 20, size_t* skipped = nullptr);

// A component type a template can hold, by its name without "keen::ecs::" ("PickupItemZone"): a struct that derives
// from keen::ecs::Component and is not that base, and, when kiln.types has the game's list of ECS components (read from
// the exe), one on that list (an intermediate base below Component is not). nullptr + *why otherwise. Boot resource
// patches (prepare and apply) and clones' addComponents ask it.
inline const TType* component_type(const std::string& brief, std::string* why) {
    const TType* t = brief.empty() || brief.find(':') != std::string::npos ? nullptr : type_named("keen::ecs::" + brief);
    const TType* r = t ? t->resolved() : nullptr;
    const TType* b = r;
    for (int depth = 0; b && b->name != "keen::ecs::Component" && depth < 32; ++depth) b = b->inner();
    if (!r || !b || b->name != "keen::ecs::Component" || r == b || r->kind != K_STRUCT)
        return *why = "\"" + brief + "\" is not a component type of this game build", nullptr;
    const auto* T = g_api ? static_cast<const KilnTypesApi*>(g_api->service(KilnStr{KILN_TYPES_SERVICE, sizeof(KILN_TYPES_SERVICE) - 1}, 1))
                          : nullptr;
    const uint32_t n = T && T->header.size >= offsetof(KilnTypesApi, component_type_at) + sizeof(void*) && T->type_info && T->component_type_count &&
                               T->component_type_at
                           ? T->component_type_count()
                           : 0;
    if (!n) return r;  // no list to ask: the base class says it
    for (uint32_t i = 0; i < n && i < 65536; ++i) {
        KilnTypeInfo info{};
        info.size = sizeof info;
        if (T->type_info(T->component_type_at(i), &info) == KILN_OK && info.hash == r->hash) return r;
    }
    return *why = "\"" + brief + "\" is not one of the game's ECS components (a base type, or a type no entity holds)", nullptr;
}

// ============================================================================================= resources ========
bool res_ready();
const char* res_via();
uintptr_t res_data(const uint8_t guid[16], uint32_t type, uint64_t* size = nullptr);
bool res_list(uint32_t type, std::vector<std::array<uint8_t, 16>>* guids);
// Whether kiln.assets has a resource of that key, loaded or not: the game's (its archive) or one it serves (kiln#198: a drop table
// loads on demand, so a reference to one is checked here, not by res_data). gamedata_res.cpp sets it; unset: nothing is known.
inline bool (*res_exists)(const uint8_t guid[16], uint32_t type) = nullptr;
// kiln#198: a drop-table reference (keen::ecs::DefaultInventoryReference = ObjectReference<keen::ecs::DefaultInventorySetup>:
// DefaultInventory.defaultInventory, TransformToLoot.defaultInventory). A template clone takes one (a game table or a mod's added
// table, by GUID or drops id); a game template keeps its table (apply_value refuses it there; the drops registry edits the table).
inline bool drop_table_ref(const Field& f) {
    return f.vt == KILN_CV_GUID && f.ref &&
           (f.type_name == "keen::ecs::DefaultInventoryReference" || f.type_name == "keen::ObjectReference<keen::ecs::DefaultInventorySetup>");
}
// Why a value of that leaf is refused on that entry (apply_value): a drop table set on a game template (only a clone takes one; going
// back to the game's value, {"reset": true} or {"mul": 1}, stays allowed). Empty: not refused here.
inline std::string drop_table_refusal(const Field& f, uint32_t section, bool clone, const gjson& value) {
    if (!drop_table_ref(f) || section != KILN_GD_TEMPLATES || clone) return {};
    if (value.is_object() && ((value.contains("reset") && value["reset"] == true) || value.contains("mul"))) return {};
    return "a drop table is set on a template clone of a mod's own; a game template keeps its table (edit the table itself through the "
           "drops registry, or clone the template and point the clone at a table of the mod's own)";
}

// ============================================================================================= registries =======
struct GEntry {
    uint32_t id = 0;
    std::string name;
    uintptr_t addr = 0;
    uint8_t guid[16] = {};
    int32_t sub = -1;       // sequences: sub-sequence index
    bool clone = false;
};
struct GRegistry {
    uint32_t section = 0;
    const char* label = "";
    const char* qtype = "";  // the root struct
    const TType* type = nullptr;
    Root root = Root::Plain;
    bool available = false;
    std::vector<GEntry> entries;
    std::unordered_map<uint32_t, uint32_t> by_id;
    std::unordered_map<std::string, uint32_t> by_name, by_lower;
    void clear();
    void add(GEntry e);
    void rename(uint32_t id, const std::string& name);  // the index follows; a name another entry has stays that entry's (as in add)
    const GEntry* get(uint32_t id) const;
    const GEntry* lookup(const std::string& key) const;          // name, ci name, 0x id, GUID ("guid#k" for subs)
    std::vector<const GEntry*> select(const std::string& sel) const;  // + globs; a GUID selects every sub of it
};
GRegistry& greg(uint32_t section);  // KILN_GD_TEMPLATES .. KILN_GD_BALANCE
bool valid_section(uint32_t section);
const char* section_name(uint32_t section);
uint32_t section_of(const std::string& name);  // 0 = not a gamedata section
bool build_sections(uintptr_t world, std::string* why);
// items come from kiln.content's item registry (refreshed at world ready)
void refresh_items();
std::string entry_key(uint32_t section, const GEntry& e);  // export key: GUID ("guid#k"), else "0x%08x"
Node root_of(uint32_t section, const GEntry& e);
// Joined clients keep the base template's drop table: remove only those server-only leaves from a copied definition's fields.
void sync_template_fields(const GEntry& e, gjson& fields, const std::string& prefix = {});
// Arsenal entries by template ("template:<name>"), skill nodes by unlocked item ("item:<name>").
const GEntry* lookup_alias(uint32_t section, const std::string& key);
// A sequence clone's sub-sequences (n of them, `stride` bytes apart from `subs`) as clone entries "<name>", "<name>#k"
// (ids FNV-1a(guid), ^ k * 0x9E3779B1 for k > 0). Entries the registry already has are renamed: in a later world of the
// process kiln.assets still serves the clone, so build_sections listed it with the game's sequences under its GUID.
void sequence_clone_entries(GRegistry& S, const uint8_t guid[16], const std::string& name, uintptr_t subs, uint32_t n, size_t stride);

// ============================================================================================= changes ==========
// Applies one value (any JSON for a path) as owner's layer; fans out over [*] and struct objects. Returns the number
// of leaves changed; *err collects problems.
void forget_added(KilnOwner owner, uintptr_t header);  // a config list goes back to what the game has: this owner's added elements are not kept for it
uint32_t apply_value(KilnOwner owner, uint64_t seq, uint32_t section, const GEntry& e, const std::string& path,
                     const gjson& value, const std::string& source, std::vector<std::string>* errs);
bool where_ok(uint32_t section, const GEntry& e, const gjson& where, std::string* err);
void gd_pack_add(KilnOwner owner, uint32_t section, const gjson& list, const std::string& source, ApplyResult* out);
void ext_world_reset();
void changes_world_reset();
void changes_tick();
void changes_boot();
bool reset_path(KilnOwner owner, uint32_t section, const GEntry& e, const std::string& path);
void after_changes();  // flush, re-sort touched sequences, flush again (store_mutex held)
uint32_t changed_entries(uint32_t section, std::vector<uint32_t>* ids);
bool entry_modified(uint32_t section, uint32_t id);
std::string slot_path(int32_t field);
KilnOwner internal_owner();

// external sections (other services' pack sections, e.g. "creatures")
struct External {
    std::string name;
    KilnOwner owner = 0;
    KilnGdSectionFn apply = nullptr;
    KilnGdRevertFn revert = nullptr;
    void* user = nullptr;
};
KilnResult register_external(const External& x);
KilnResult unregister_external(const std::string& name);
std::string externals_json();
std::string waiting_json();  // sections kept for services that have not registered yet

// clones (gamedata_clones.cpp): "add" lists / define(). Templates, sequences, perks, buffs.
//  - perks: a copy of the base Perk resource served by kiln.assets (NEW) + one insert into the world's PerkRegistry
//    id map (FNV-1a(GUID) -> Perk*), the map PerkRegistryFind reads;
//  - buffs: the game finds a BuffType through BuffRegistry+0x20 (the collection: a static hash map id -> index and
//    the buffs array, getBuffType server 0x933700), with no runtime map. Kiln serves the collection from its own
//    copy: the game's records mirrored (kept in step with the game's records, where every layer stays: buffs_sync),
//    then the clones, and a rebuilt map; the registries' pointer is swapped to it.
void clones_boot();
void clones_world_ready(uintptr_t world, uint32_t kind);
void clones_world_reset();
void clones_tick(uint64_t step);
uint32_t clones_forget_unbound(KilnOwner owner);  // a boot generation not published (chapter 08): owner's unregistered clones out
void clones_boot_failed(std::vector<BootFailed>* out);  // a boot generation's clones ("boot:<mod>") a world refused (store_mutex held)
KilnResult clones_define(KilnOwner owner, uint32_t section, const std::string& json, bool pack, const std::string& source,
                         std::string* report);
std::string clones_json();
gjson clones_status();  // {"buffCopy": {...}, "perkMaps": n, "texts": bool} for status_json
gjson clones_export(uint32_t section);  // registered definitions (the content sync's "add" list)
// host10s: a fingerprint of what clones_export gives (each definition's section, body, state, data flag and GUID): another value
// when any of it changed. O(definitions), takes store_mutex and then g_mu.
uint64_t clones_export_fingerprint();
uint64_t clones_export_changes();  // progress across changes that return to the same fingerprint
void clones_packs_begin();
void clones_packs_end();
void clones_pack_mark(KilnOwner owner);         // gd_pack_mark's part for the clones
uint32_t clones_pack_rollback(KilnOwner owner);  // gd_pack_rollback's part for the clones
size_t clones_pack_journal_copies();               // clones the journal copied since the mark (only for a definition that changes one)
void clones_pack_unmark();
// The buff mirror follows the game's buff records (their layers); store_mutex held. Cheap when nothing changed.
void buffs_sync();
// Buff clones that answer (kiln_gamedata.h define_buff_result, buff_registration, buff_budget; since 0.2.0-dev.29).
KilnResult define_buff_result(KilnOwner owner, const std::string& json, uint32_t timing, KilnDefinitionReply* out, std::string* report);
KilnResult buff_receipt(const uint8_t registration_id[16], KilnDefinitionReply* out, std::string* report);
void buff_budget(KilnCapacityInfo* out);  // out->size checked by the caller
void clones_owner_revoked(KilnOwner owner);  // kiln.content found the owner revoked: its clones' records are reserved
void pending_mods_changed(const std::vector<std::string>& mods);
void pending_owner_loaded(KilnOwner owner, const std::string& mod);
void pending_replay();   // clones_boot: the buff definitions mods stored for this start
void pending_settle();   // after a world's load: stored definitions that settled lose their file (clone lock held)
bool gd_ready();         // kiln.gamedata's registries are built for the current world
// A buff's GUID (buffTypeId = FNV-1a of it): a clone's, or one the game data references. false: not known.
bool buff_guid(uint32_t id, uint8_t out[16]);
void buff_guid_note(const uint8_t g[16]);  // a BuffTypeReference seen in the game data (configs_scan)

// ---- status / misc ----------------------------------------------------------------------------------------------
std::string status_json();
bool dump_section(uint32_t section, const std::string& key, const std::string& path, std::string* written,
                  std::string* err);
uint64_t generation();

}  // namespace gd
}  // namespace kc
