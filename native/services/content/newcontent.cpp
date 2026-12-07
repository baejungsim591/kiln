// SPDX-License-Identifier: MIT
// gate: binder definitions (the items and recipes entries' back-end: registry AddLike lowers into nc_define, and NewContent.Register, data packs' and blocks' items and recipes are registry entries too, registry_entries.h)
// kiln.content: new items and recipes (Forge's DeferredRegister) on the server and in the game client.
//
// A definition names a fixed GUID (id = FNV-1a over its 16 bytes, as the game computes ItemId / RecipeId), a base
// entry to clone and what differs (debug name, display texts, field values, recipe lists). It comes from code
// (define) or from a data pack's "add" list. For every world that runs in this process (the server world, and a
// client's own world) the service waits for that world's registries to load, then, on that world's thread:
//  - items:   copies the base ItemInfo (the 2088-byte struct; every BlobArray / BlobString in it is rebased so it
//             still points at the base's blob data), sets id / GUID / name tags / debug name / overrides, and inserts
//             id -> clone into the registry's id map the way ItemRegistryUpdate phase 1 does (linear probing, bitset,
//             count). One clone per base ItemInfo, shared by the worlds that load the same resource.
//  - recipes: builds a RecipeInfo with its own input / output / props arrays (from a base recipe or a station's
//             first recipe), inserts it into the id map and appends it to its workshop's list.
// Client only (features content.loca, content.ui_texture, content.recipe_ui): the loca lookup answers the new name /
// description tags; the UI texture cache looks a new item's icon texture up under its base item's GUID; the
// crafting UI's all-recipes getter returns the resource array plus the new recipes (unlocked_recipes_ui iterates
// that array, not the maps).
// Client worlds get the definitions when their item registry finishes loading (hook on ItemRegistryUpdate, loading
// screen), before any step: the prediction world steps first and reads the client world's registry (docs/re/content.md
// section 9). Ids this game has no definition for are answered in the client world by a placeholder ("Missing mod item",
// hook on ItemRegistryFind): dozens of the game's call sites use the lookup's result unchecked. That hook goes in only
// when it is needed: a client world's registry loads while this game joined a server, or while mods define items.
// Lifecycle: definitions are queued until the registries load (world load, before the save is read: saved stacks of
// the item survive restarts) and inserted again into every new world. A definition whose owner goes away (mod
// unload) stays in the registries until the process ends (Forge's missing mappings: stacks are never deleted);
// its recipes are taken off their workshop lists (no longer craftable or listed). Defining the same GUID again (a
// reload) adopts it. Evidence: docs/re/content.md section 7.
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_set>

#include "barber.h"
#include "bootpack_internal.h"
#include "boot_text_undo.h"
#include "code_frontend.h"  // gate-writes-loops: the menu hook's reads land no Gate write (codefront::Look)
#include "content.h"
#include "menulayout.h"  // kiln.stationmenus: station menu layouts and the own workshops' trees (own_build)
#include "missing_input.h"  // the attack release while the held item is one this client lacks (plain logic)
#include "missing_item_texts.h"  // the null item's ("Missing mod item") texts in every language Kiln ships
#include "nlohmann/json.hpp"
#include "pre_parts.h"
#include "recipe_knowledge.h"  // the recipes a mod registered, for kiln.knowledge's boot build
#include "recipe_water.h"
#include "registry_entries.h"
#include "drop_walk.h"  // G6b: the lists this back-end extends, for the walk
#include "services/kiln_gamedata.h"  // KILN_GD_TEMPLATES: an added station's placed form is a template clone
#include "registry_live.h"
#include "registry/visibility.h"
#include "shown_self.h"  // the game's shown-item swap: a copy of a building tool shows as itself (client hooks below)
#include "text_names.h"  // text_language() / item_name(): the pool's languages and the item-name copy (since 0.2.0-dev.32.17)
#include "refs.h"
#include "services/kiln_assets.h"
#include "services/kiln_caps.h"  // the row content.text
#include "services/kiln_client_game_input.h"  // null-item: released attacks while the held item is one this game lacks
#include "services/kiln_ui.h"  // kiln.craftmenu (the crafting menu extension point, implemented here)
#include "kiln_hook.hpp"

namespace kc {
void set_kitbash_mod(const std::string* mod);  // refs.cpp
void set_kitbash_item(const uint8_t* guid);    // refs.cpp

// The definition being kitbashed: its mod (a model it declares) and its item's GUID (a material pool bound to it).
struct KitbashModScope {
    KitbashModScope(const std::string* mod, const uint8_t* item) { set_kitbash_mod(mod); set_kitbash_item(item); }
    ~KitbashModScope() { set_kitbash_mod(nullptr); set_kitbash_item(nullptr); }
    KitbashModScope(const KitbashModScope&) = delete;
    KitbashModScope& operator=(const KitbashModScope&) = delete;
};

using json = nlohmann::ordered_json;

// kiln.assets (client): PNG icons for items (native/core/abi/services/kiln_assets.h part 1). Looked up once.
const KilnAssetsApi* assets_api() {  // also used by refs.cpp
    static std::atomic<const KilnAssetsApi*> t{nullptr};
    static std::atomic<bool> tried{false};
    static std::atomic<uint64_t> next_try{0};
    if (const KilnAssetsApi* a = t.load(std::memory_order_acquire)) return a;
    if (tried.load(std::memory_order_relaxed) && GetTickCount64() < next_try.load(std::memory_order_relaxed)) return nullptr;
    next_try.store(GetTickCount64() + 2000, std::memory_order_relaxed);  // not there (a server, or not loaded yet): retry
    tried.store(true, std::memory_order_relaxed);
    const auto* a = static_cast<const KilnAssetsApi*>(
        g_api->service(KilnStr{KILN_ASSETS_SERVICE, std::strlen(KILN_ASSETS_SERVICE)}, 1));
    if (a && a->header.size < offsetof(KilnAssetsApi, icon_state) + sizeof(void*)) a = nullptr;
    t.store(a, std::memory_order_release);
    return a;
}


namespace {
std::atomic<std::shared_ptr<const registry::Visibility>> g_visibility{std::make_shared<const registry::Visibility>()};
registry::FilterIo filter_io() { return {&rd, &near_alloc}; }
// New item id -> its root base (the game item at the end of its BaseOn chain), recorded when a clone is built and read by the
// client hooks on the game's shown-item swap (shown_self.h, "shown items" below).
shown::Roots g_shown_roots;

// ============================================================================================= engine ==========
struct NcEngine {
    bool on = false;  // content.new
    int64_t ws_map = 0, ws_stride = 0, ws_count = 0, ws_max = 0;
    bool loca = false, uitex = false, recipe_ui = false;
    uintptr_t loca_fn = 0, uitex_fn = 0, recipe_all_fn = 0;
    int64_t loca_special = 0x18, uitex_type = 0x10, all_array = 8;
    bool ui_refresh = false;
    bool menu = false;  // content.recipe_menu: the crafting menu's per-workshop category lists (client)
    uintptr_t ui_app = 0;
    int64_t app_config = 0, menu_ws = 0, cat_stride = 0x38, cat_subs = 0x30, sub_stride = 0x28, sub_recipes = 0x20;
    int64_t ui_version = 0;  // G38UiPlayData: the knowledge version unlocked_recipes_ui compares (u32)
    bool loot = false;       // content.loot_new: the random-loot candidate getter (LootItems) is hooked
    uintptr_t loot_items_fn = 0;
    int64_t lootreg_data = 0x38, loot_items = 0x14;
    // content.shown_self*: the game's shown-item swap (client): the item view helper, the tooltip, the presentation constructor
    bool shown = false, shown_tooltip = false, shown_presentation = false;
} N;

// Item / recipe layouts (from reflection, built on first use).
struct Layouts {
    bool ok = false;
    std::string why;
    Schema item, recipe;
    std::vector<uint32_t> item_relocs, recipe_relocs;
    uint32_t i_id = 0, i_guid = 4, i_name = 0x48, i_desc = 0x68, i_lore = 0x78, i_dbg = 0x820;
    uint32_t r_guid = 0, r_id = 0x10, r_wguid = 0x14, r_wid = 0x24, r_in = 0x28, r_out = 0x30, r_dur = 0x38,
             r_props = 0x40, r_mask = 0x48, r_know = 0x50, r_done = 0x5c, r_name = 0x68, r_dbg = 0x78;
    uint32_t know_size = 12;
    uint32_t in_stride = 48, in_ref = 0, in_item = 0x10, in_count = 0x14, in_cat_ref = 0x18, in_cat = 0x28,
             in_cat_count = 0x2C;
    uint32_t out_stride = 24, out_ref = 0, out_item = 0x10, out_count = 0x14;
    uint32_t prop_size = 4;
    std::vector<std::string> zero_without_base;  // numeric requirements reset when a station's recipe is the template
} L;

uint32_t special_of(const Schema& s, const char* name, bool* ok) {
    auto it = s.special.find(name);
    if (it == s.special.end()) {
        *ok = false;
        return 0;
    }
    return it->second;
}

bool layouts() {
    static bool tried = false;
    if (tried) return L.ok;
    tried = true;
    std::string err;
    if (!build_schema("keen::ItemInfo", {"itemId", "objectId", "flags"}, &L.item, &err) ||
        !build_schema("keen::RecipeInfo", {"recipeGuid", "recipeId", "workshopGuid", "workshopId", "requiredPropsMask"},
                      &L.recipe, &err) ||
        !self_relative_fields("keen::ItemInfo", &L.item_relocs, &err) ||
        !self_relative_fields("keen::RecipeInfo", &L.recipe_relocs, &err)) {
        L.why = err;
        return false;
    }
    bool ok = true;
    L.i_id = special_of(L.item, "itemId", &ok), L.i_guid = special_of(L.item, "objectId", &ok);
    L.i_name = special_of(L.item, "name", &ok), L.i_desc = special_of(L.item, "description", &ok);
    L.i_lore = special_of(L.item, "lore", &ok), L.i_dbg = special_of(L.item, "debugName", &ok);
    const Schema& R = L.recipe;
    L.r_guid = special_of(R, "recipeGuid", &ok), L.r_id = special_of(R, "recipeId", &ok);
    L.r_wguid = special_of(R, "workshopGuid", &ok), L.r_wid = special_of(R, "workshopId", &ok);
    L.r_in = special_of(R, "input", &ok), L.r_out = special_of(R, "output", &ok);
    L.r_dur = special_of(R, "craftingDuration", &ok), L.r_props = special_of(R, "requiredProps", &ok);
    L.r_mask = special_of(R, "requiredPropsMask", &ok), L.r_know = special_of(R, "knowledgeRequirement", &ok);
    L.r_done = special_of(R, "completionRequirementQuery", &ok), L.r_name = special_of(R, "recipeName", &ok);
    L.r_dbg = special_of(R, "debugName", &ok);
    auto off = [&](const char* t, const char* f) {
        const int64_t o = field_offset(t, f);
        if (o < 0) ok = false;
        return static_cast<uint32_t>(o < 0 ? 0 : o);
    };
    const uint32_t stack = off("keen::RecipeInputResource", "itemStack"),
                   cat = off("keen::RecipeInputResource", "inputItemCategory");
    const uint32_t ref = off("keen::RecipeItemStackResource", "itemRef"), item = off("keen::RecipeItemStackResource", "item"),
                   count = off("keen::RecipeItemStackResource", "count");
    const uint32_t cref = off("keen::RecipeInputCategoryResource", "categoryRef"),
                   ccat = off("keen::RecipeInputCategoryResource", "category"),
                   ccount = off("keen::RecipeInputCategoryResource", "count");
    L.in_stride = type_size("keen::RecipeInputResource");
    L.out_stride = type_size("keen::RecipeItemStackResource");
    L.know_size = type_size("keen::KnowledgeQueryData");
    L.prop_size = type_size("keen::CraftingPropId");
    L.in_ref = stack + ref, L.in_item = stack + item, L.in_count = stack + count;
    L.in_cat_ref = cat + cref, L.in_cat = cat + ccat, L.in_cat_count = cat + ccount;
    L.out_ref = ref, L.out_item = item, L.out_count = count;
    if (!ok || L.item.size < 0x100 || L.recipe.size < 0x80 || L.in_stride < 32 || L.out_stride < 20 ||
        L.know_size == 0 || L.know_size > 32 || L.prop_size == 0 || L.prop_size > 16) {
        L.why = "reflection: an item / recipe field the new-content code needs is missing";
        return false;
    }
    L.zero_without_base = {"level", "comfortLevel", "serverProgressLevel", "requiredHappyNpcCount", "requiredEnergy",
                           "waterAmount", "waterCharges", "isCookingRecipe", "isUpgrade", "requiresSheltered",
                           "showIsImportantLabel"};
    L.ok = true;
    LOGI("new content: keen::ItemInfo %u bytes (%zu blob fields rebased per clone), keen::RecipeInfo %u bytes (%zu), "
         "input %u B, output %u B",
         L.item.size, L.item_relocs.size(), L.recipe.size, L.recipe_relocs.size(), L.in_stride, L.out_stride);
    return true;
}

// ============================================================================================= game maps =======
// The engine's HashMap<u32, V> (bits, capacity, keys, values, count at E.hm_*; values of `vsize` bytes): linear
// probing from key & (cap - 1), stop at the first free slot (docs/re/content.md section 7). All SEH-guarded.
struct MapView {
    uint64_t cap = 0;
    uint32_t count = 0;
    uint64_t* bits = nullptr;
    uint32_t* keys = nullptr;
    uint8_t* values = nullptr;
};
bool map_view(uintptr_t map, MapView* m) {
    uintptr_t b = 0, k = 0, v = 0;
    if (!rdv(map + E.hm_cap, m->cap) || !rdv(map + E.hm_count, m->count) || !rdv(map + E.hm_bits, b) ||
        !rdv(map + E.hm_keys, k) || !rdv(map + E.hm_values, v))
        return false;
    m->bits = reinterpret_cast<uint64_t*>(b), m->keys = reinterpret_cast<uint32_t*>(k), m->values = reinterpret_cast<uint8_t*>(v);
    return m->cap && (m->cap & (m->cap - 1)) == 0 && m->cap <= (1ull << 24) && m->count <= m->cap && b && k && v;
}

// Slot of key, or (not found) the first free slot on its probe path: *found tells which. -1: unreadable / full.
int64_t map_slot(const MapView& m, uint32_t key, bool* found) {
    *found = false;
    __try {
        uint64_t i = key & (m.cap - 1);
        for (uint64_t n = 0; n < m.cap; ++n) {
            if (!((m.bits[i >> 6] >> (i & 63)) & 1)) return static_cast<int64_t>(i);
            if (m.keys[i] == key) {
                *found = true;
                return static_cast<int64_t>(i);
            }
            i = i + 1 < m.cap ? i + 1 : 0;
        }
        return -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool map_write(uintptr_t map, const MapView& m, int64_t slot, uint32_t key, uint64_t value) {
    __try {
        // value, key, then the bit and the count: a reader on another thread sees the slot only when it is complete
        reinterpret_cast<uint64_t*>(m.values)[slot] = value;
        m.keys[slot] = key;
        _InterlockedOr64(reinterpret_cast<volatile long long*>(&m.bits[slot >> 6]), static_cast<long long>(1ull << (slot & 63)));
        *reinterpret_cast<volatile uint32_t*>(map + E.hm_count) = m.count + 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool set_u64(uint64_t* p, uint64_t v) {
    __try {
        *reinterpret_cast<volatile uint64_t*>(p) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool set_u32(uintptr_t p, uint32_t v) {
    __try {
        *reinterpret_cast<volatile uint32_t*>(p) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t map_get(uintptr_t map, uint32_t key) {
    MapView m;
    bool found = false;
    if (!map_view(map, &m)) return 0;
    const int64_t s = map_slot(m, key, &found);
    uint64_t v = 0;
    if (s >= 0 && found) rdv(reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(s) * 8, v);
    return v;
}

// 1 inserted, 2 already this value, 3 the key holds another value (*other), 4 replaced (replace = true), 0 failure
// (*no_room: for good, the map is as full as the game lets it be).
int map_put(uintptr_t map, uint32_t key, uint64_t value, bool replace, uint64_t* other, std::string* why, bool* no_room = nullptr) {
    MapView m;
    if (!map_view(map, &m)) {
        *why = "the map is not readable";
        return 0;
    }
    bool found = false;
    const int64_t s = map_slot(m, key, &found);
    if (s < 0) {
        *why = "the map is full";
        if (no_room) *no_room = true;
        return 0;
    }
    if (found) {
        uint64_t v = 0;
        rdv(reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(s) * 8, v);
        if (v == value) return 2;
        if (other) *other = v;
        if (!replace) return 3;
        return set_u64(reinterpret_cast<uint64_t*>(m.values) + s, value) ? 4 : 0;
    }
    if (static_cast<uint64_t>(m.count) + 1 > m.cap / 2) {  // the game reserves 2 x next_pow2(n): keep its load factor
        *why = "the map has no room left (count " + std::to_string(m.count) + " of " + std::to_string(m.cap) + ")";
        if (no_room) *no_room = true;
        return 0;
    }
    if (!map_write(map, m, s, key, value)) {
        *why = "the map write faulted";
        return 0;
    }
    return 1;
}

// A BlobArray {i32 self-relative offset, u32 count} in game memory.
struct BlobRef {
    uintptr_t data = 0;
    uint32_t count = 0;
};
BlobRef blob_at(uintptr_t field) {
    BlobRef b;
    int32_t off = 0;
    uint32_t n = 0;
    if (!rdv(field, off) || !rdv(field + 4, n) || n > 100000) return b;
    b.count = n;
    b.data = off ? field + static_cast<intptr_t>(off) : 0;
    if (!b.data) b.count = 0;
    return b;
}

// The workshop map (+N.ws_map): values are SmallDynamicArray<RecipeInfo*, ws_max> of ws_stride bytes, u16 count at
// +ws_count. Returns the array of `workshop`, 0 when the workshop has no list.
uintptr_t ws_array(uintptr_t rreg, uint32_t workshop) {
    MapView m;
    bool found = false;
    if (!map_view(rreg + N.ws_map, &m)) return 0;
    const int64_t s = map_slot(m, workshop, &found);
    if (s < 0 || !found) return 0;
    return reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(s) * static_cast<uintptr_t>(N.ws_stride);
}

// The list of a workshop the game's data doesn't know: a new entry of the workshop map. The game reserves it once at load
// (0x923700: 0x40 asked, so 0x80 slots of keys and values, 46 taken) and never inserts after that, so its threshold of half
// the slots doesn't apply here. A quarter stays free so that a lookup, which stops at the first clear bit, stays short.
uintptr_t ws_create(uintptr_t rreg, uint32_t workshop, std::string* why) {
    const uintptr_t map = rreg + N.ws_map;
    MapView m;
    if (!map_view(map, &m)) {
        *why = "the workshop map is not readable";
        return 0;
    }
    bool found = false;
    const int64_t s = map_slot(m, workshop, &found);
    if (s < 0) {
        *why = "the workshop map is full";
        return 0;
    }
    const uintptr_t arr = reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(s) * static_cast<uintptr_t>(N.ws_stride);
    if (found) return arr;
    if (static_cast<uint64_t>(m.count) + 1 > m.cap * 3 / 4) {
        *why = "the game has room for " + std::to_string(m.cap * 3 / 4) + " workshops, and all " + std::to_string(m.count) + " are taken";
        return 0;
    }
    __try {
        // the count, the key, then the bit and the map's count: a reader on another thread sees the slot only when it is complete
        *reinterpret_cast<volatile uint16_t*>(arr + N.ws_count) = 0;
        m.keys[s] = workshop;
        _InterlockedOr64(reinterpret_cast<volatile long long*>(&m.bits[s >> 6]), static_cast<long long>(1ull << (s & 63)));
        *reinterpret_cast<volatile uint32_t*>(map + E.hm_count) = m.count + 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *why = "the workshop map write faulted";
        return 0;
    }
    return arr;
}

// 1 appended, 2 already there, 0 failure
int ws_add(uintptr_t arr, uint64_t ptr, std::string* why) {
    uint16_t n = 0;
    if (!rdv(arr + N.ws_count, n)) {
        *why = "the workshop list is not readable";
        return 0;
    }
    for (uint16_t i = 0; i < n; ++i) {
        uint64_t p = 0;
        if (rdv(arr + i * 8ull, p) && p == ptr) return 2;
    }
    if (n >= N.ws_max) {
        *why = "the workshop list is full (" + std::to_string(n) + ")";
        return 0;
    }
    if (!set_u64(reinterpret_cast<uint64_t*>(arr) + n, ptr)) return 0;
    __try {
        *reinterpret_cast<volatile uint16_t*>(arr + N.ws_count) = static_cast<uint16_t>(n + 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

// Replaces `old_ptr` by `new_ptr` (new_ptr 0: removes it, shifting the rest down). true when it was there.
bool ws_swap(uintptr_t arr, uint64_t old_ptr, uint64_t new_ptr) {
    uint16_t n = 0;
    if (!rdv(arr + N.ws_count, n)) return false;
    for (uint16_t i = 0; i < n; ++i) {
        uint64_t p = 0;
        if (!rdv(arr + i * 8ull, p) || p != old_ptr) continue;
        if (new_ptr) return set_u64(reinterpret_cast<uint64_t*>(arr) + i, new_ptr);
        for (uint16_t j = i; j + 1 < n; ++j) {
            uint64_t q = 0;
            rdv(arr + (j + 1) * 8ull, q);
            set_u64(reinterpret_cast<uint64_t*>(arr) + j, q);
        }
        __try {
            *reinterpret_cast<volatile uint16_t*>(arr + N.ws_count) = static_cast<uint16_t>(n - 1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        set_u64(reinterpret_cast<uint64_t*>(arr) + (n - 1), 0);
        return true;
    }
    return false;
}

// ============================================================================================= texts ===========
// Loca tag id -> text, read by the loca hooks on the UI thread: an immutable map behind an atomic pointer, replaced
// on change (old maps, entries and every string are kept for the life of the process: the UI may hold the views).
// A tag has one text per game language (keen::LanguageId, the LocaPool's current language at +loca.language) and a
// fallback; definitions give texts per language key ("en", "de", "pt-BR", "*" = every language), resolved per game
// language when the texts are set: exact key ("pt-br"), then the primary language ("pt"), then "en", then "*".
struct TextView {
    const char* p;
    uint64_t n;
    const uint8_t* rec;  // a keen::LocaTagResource {id, text BlobString, arguments {0,0}, genericArguments 0} + text
};
struct TextEntry {
    TextView all{};                  // the fallback (no language table, or a language without its own text)
    std::vector<TextView> by_lang;   // index = keen::LanguageId value; p == nullptr: use `all`
};
using TextMap = std::unordered_map<uint32_t, const TextEntry*>;
using TextSet = std::map<std::string, std::string>;  // language key -> text
// Copy on write, so that the hooks read without a lock; in shards, so that a change copies a small map: thousands of definitions each
// set their texts. Old maps are never freed (a reader may hold one).
constexpr size_t kShards = 256;
std::atomic<const TextMap*> g_texts[kShards] = {};
std::atomic<const TextMap*>& text_shard(uint32_t tag) { return g_texts[tag & (kShards - 1)]; }
std::mutex g_text_mu;
std::deque<std::string> g_text_arena;
std::map<KilnOwner, bootpack::TextUndo<const TextEntry*>> g_boot_text_undo;  // g_text_mu; retained until a boot generation cannot abort
thread_local KilnOwner t_boot_text_owner = 0;  // only the private boot helper records definition text writes
// loca hook diagnostics (client)
std::atomic<uint64_t> g_loca_calls{0}, g_loca_hits{0};
std::atomic<bool> g_loca_trace{false};
std::mutex g_trace_mu;
std::vector<uint32_t> g_trace_ids;

// keen::LanguageId value -> our key ("en-us"); from the game's reflection (names like "En_Us", "De_De", "Zh_Cn").
std::vector<std::string> g_lang_keys;
bool g_lang_tried = false;

void load_languages() {
    if (g_lang_tried) return;
    g_lang_tried = true;
    std::vector<std::pair<std::string, int64_t>> vals;
    if (!enum_values("keen::LanguageId", &vals) || vals.empty()) {
        LOGW("new content: keen::LanguageId is not in the game's reflection: every language shows the same text");
        return;
    }
    std::string list;
    for (auto& [name, v] : vals) {
        if (v < 0 || v > 255 || lower(name) == "count") continue;
        if (g_lang_keys.size() <= static_cast<size_t>(v)) g_lang_keys.resize(static_cast<size_t>(v) + 1);
        std::string k = lower(name);
        for (char& c : k)
            if (c == '_') c = '-';
        g_lang_keys[static_cast<size_t>(v)] = k;
        list += " " + std::to_string(v) + "=" + k;
    }
    LOGI("new content: game languages (keen::LanguageId):%s", list.c_str());
}

// Normalizes a language key: "pt_BR" -> "pt-br"; "*" stays.
std::string lang_key(std::string k) {
    k = lower(k);
    for (char& c : k)
        if (c == '_') c = '-';
    return k;
}

bool valid_lang(const std::string& k) {
    if (k == "*") return true;
    if (k.size() < 2 || k.size() > 12) return false;
    for (char c : k)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return k[0] != '-';
}

const std::string* pick_text(const TextSet& t, const std::string& game_key) {
    if (!game_key.empty()) {
        if (auto it = t.find(game_key); it != t.end()) return &it->second;
        const size_t dash = game_key.find('-');
        if (dash != std::string::npos)
            if (auto it = t.find(game_key.substr(0, dash)); it != t.end()) return &it->second;
        // keenglish (Keen's source strings): treated as English
        if (game_key == "keenglish" || game_key == "invalid" || game_key == "none")
            if (auto it = t.find("en"); it != t.end()) return &it->second;
    }
    if (auto it = t.find("en"); it != t.end()) return &it->second;
    if (auto it = t.find("*"); it != t.end()) return &it->second;
    return nullptr;
}

TextView make_view(uint32_t tag, const std::string& text) {
    g_text_arena.push_back(text);
    // the record the UI asks for first (LocaRecord): 24 bytes, the text right behind it (self-relative BlobString)
    auto* rec = static_cast<uint8_t*>(std::calloc(1, 24 + text.size() + 1));
    if (rec) {
        const int32_t off = 24 - 4;
        const uint32_t len = static_cast<uint32_t>(text.size());
        std::memcpy(rec, &tag, 4);
        std::memcpy(rec + 4, &off, 4);
        std::memcpy(rec + 8, &len, 4);
        std::memcpy(rec + 24, text.data(), text.size());
    }
    return TextView{g_text_arena.back().c_str(), g_text_arena.back().size(), rec};
}

bool same_view(const TextView& v, const std::string* s) {
    if (!s) return v.p == nullptr;
    return v.p && v.n == s->size() && std::memcmp(v.p, s->data(), s->size()) == 0;
}

std::atomic<uint64_t> g_text_gen{0};  // +1 per changed tag text (item_name()'s copy is made again: newcontent.cpp, "text languages")

// Sets the texts of one tag (empty set: nothing). Unchanged texts keep their entry. Texts in some languages only, with no "en" or "*" (a German
// description alone): those languages get theirs and the rest are left to the game, which has no text for the tag, so they show none.
void set_texts(uint32_t tag, const TextSet& texts, KilnOwner boot_owner = 0) {
    if (!tag || texts.empty()) return;
    PhaseTimer pt(PH_TEXTS);
    std::lock_guard lock(g_text_mu);
    load_languages();
    const std::string* all = pick_text(texts, "");  // the fallback; null: none
    if (!all && g_lang_keys.empty()) return;        // no language table to put the others in
    std::atomic<const TextMap*>& shard = text_shard(tag);
    const TextMap* cur = shard.load();
    if (cur) {
        auto it = cur->find(tag);
        if (it != cur->end()) {
            const TextEntry& e = *it->second;
            bool same = same_view(e.all, all) && e.by_lang.size() == g_lang_keys.size();
            for (size_t i = 0; same && i < g_lang_keys.size(); ++i) {
                const std::string* s = pick_text(texts, g_lang_keys[i]);
                same = s == all ? e.by_lang[i].p == nullptr : same_view(e.by_lang[i], s);
            }
            if (same) return;
        }
    }
    auto* e = new TextEntry;
    if (all) e->all = make_view(tag, *all);
    e->by_lang.resize(g_lang_keys.size(), TextView{nullptr, 0, nullptr});
    bool any = all != nullptr;
    for (size_t i = 0; i < g_lang_keys.size(); ++i) {
        const std::string* s = pick_text(texts, g_lang_keys[i]);
        if (s && s != all && (!all || *s != *all)) {
            e->by_lang[i] = make_view(tag, *s);
            any = true;
        }
    }
    if (!any) {  // no game language picks any of these keys
        delete e;
        return;
    }
    auto next = std::make_unique<TextMap>(cur ? *cur : TextMap{});
    (*next)[tag] = e;
    if (boot_owner) {
        const auto transaction = g_boot_text_undo.find(boot_owner);
        const auto previous = cur ? cur->find(tag) : TextMap::const_iterator{};
        const TextEntry* before = cur && previous != cur->end() ? previous->second : nullptr;
        if (transaction == g_boot_text_undo.end() || !transaction->second.record(tag, before, e)) {
            delete e;
            throw std::runtime_error("boot text tag " + std::to_string(tag) + " changed outside its owner or its transaction is closed");
        }
    }
    shard.store(next.release());
    g_text_gen.fetch_add(1, std::memory_order_release);
}

void set_text(uint32_t tag, const std::string& text, KilnOwner boot_owner = 0) {
    if (!text.empty()) set_texts(tag, TextSet{{"*", text}}, boot_owner);
}

// The text a hook answers for `tag` in the pool's current language (nullptr: not one of ours).
int64_t g_loca_lang_off = 0;  // LocaPool +0xd8 on 26404966 (content/loca.language), 0 = unknown
const TextView* text_for(uint32_t tag, const void* pool) {
    const TextMap* m = text_shard(tag).load(std::memory_order_acquire);
    if (!m) return nullptr;
    auto it = m->find(tag);
    if (it == m->end()) return nullptr;
    const TextEntry& e = *it->second;
    if (g_loca_lang_off && pool && !e.by_lang.empty()) {
        const uint32_t lang = *reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(pool) + g_loca_lang_off);
        if (lang < e.by_lang.size() && e.by_lang[lang].p) return &e.by_lang[lang];
    }
    return e.all.p ? &e.all : nullptr;  // no text in this language and no fallback: the game's answer (none)
}

// UI texture GUID aliases: new item GUID -> base item GUID (same scheme).
struct GuidKey {
    uint64_t a, b;
    bool operator==(const GuidKey& o) const { return a == o.a && b == o.b; }
};
struct GuidHash {
    size_t operator()(const GuidKey& k) const { return std::hash<uint64_t>()(k.a ^ (k.b * 0x9E3779B97F4A7C15ull)); }
};
using AliasMap = std::unordered_map<GuidKey, GuidKey, GuidHash>;
std::atomic<const AliasMap*> g_alias[kShards] = {};  // as the texts: copy on write, in shards
std::atomic<bool> g_any_alias{false};
std::atomic<const AliasMap*>& alias_shard(const GuidKey& k) { return g_alias[k.a & (kShards - 1)]; }
GuidKey gk(const uint8_t g[16]) {
    GuidKey k;
    std::memcpy(&k.a, g, 8);
    std::memcpy(&k.b, g + 8, 8);
    return k;
}
void set_alias(const uint8_t from[16], const uint8_t to[16]) {
    PhaseTimer pt(PH_TEXTS);
    std::lock_guard lock(g_text_mu);
    std::atomic<const AliasMap*>& shard = alias_shard(gk(from));
    const AliasMap* cur = shard.load();
    if (cur) {
        auto it = cur->find(gk(from));
        if (it != cur->end() && it->second == gk(to)) return;
    }
    auto* next = new AliasMap(cur ? *cur : AliasMap{});
    (*next)[gk(from)] = gk(to);
    shard.store(next);
    g_any_alias.store(true);
}

// A derived GUID for a definition's name / description / lore tag (stable for a GUID, distinct per purpose).
void derive_guid(const uint8_t guid[16], const char* purpose, uint8_t out[16]) {
    std::memcpy(out, guid, 16);
    const uint32_t h = fnv1a(purpose, std::strlen(purpose));
    for (int i = 0; i < 4; ++i) out[i] ^= static_cast<uint8_t>(h >> (8 * i));
    out[15] ^= 0x4B;  // 'K'
}

// ============================================================================================= definitions =====
struct StackSpec {
    std::string item;   // item selector (debug name, 0x id, GUID) or empty for a category
    uint32_t category = 0;
    uint32_t count = 1;
};

// The text slots of an item (ItemInfo LocaTag references; recipes use slot 0 for their recipe name).
constexpr int kTextSlots = 8;
const char* const kTextKeys[kTextSlots] = {"name", "caption", "description", "lore", "acquisitionHint",
                                           "primaryAction", "secondaryAction", "tertiaryAction"};
const char* const kTextPaths[kTextSlots] = {"name", "caption", "description", "lore", "acquisitionHint",
                                            "uiActionHints.primaryAction", "uiActionHints.secondaryAction",
                                            "uiActionHints.tertiaryAction"};
// tag GUID purposes (name / description / lore keep the derivation of the first release)
const char* const kTextPurpose[kTextSlots] = {"kiln.item.name", "kiln.item.caption", "kiln.item.description",
                                              "kiln.item.lore", "kiln.item.acquisitionHint", "kiln.item.primaryAction",
                                              "kiln.item.secondaryAction", "kiln.item.tertiaryAction"};

// "0x<workshop>/<tab GUID>[/<list GUID>]" (Kiln.Content CraftingGroupRef's text form). The tab's GUID is never zero; no list: the first.
bool parse_menu_group(const std::string& s, uint32_t* workshop, uint8_t group[16], uint8_t set[16]) {
    const size_t a = s.find('/');
    if (a == std::string::npos || a < 3 || a > 10 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) return false;
    uint32_t w = 0;
    for (size_t i = 2; i < a; ++i) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
        w = (w << 4) | static_cast<uint32_t>(c <= '9' ? c - '0' : c - 'a' + 10);
    }
    const size_t b = s.find('/', a + 1);
    const std::string tab = s.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
    uint8_t g[16] = {}, t[16] = {};
    if (tab.size() != 36 || !guid_parse(lower(tab), g)) return false;
    static const uint8_t zero[16] = {};
    if (!std::memcmp(g, zero, 16)) return false;
    if (b != std::string::npos) {
        const std::string list = s.substr(b + 1);
        if (list.size() != 36 || !guid_parse(lower(list), t)) return false;
    }
    *workshop = w;
    std::memcpy(group, g, 16);
    std::memcpy(set, t, 16);
    return true;
}

// An item clone and the worlds whose registries have it (store_mutex). A world claims it, with its session, before its
// registry can hand the clone out (sync_world_pass). Kiln writes a published clone again only for a late kitbash
// reference (retry_kitbash), and only on the thread of a world that claimed it in its current session; a clone the server
// world claimed is written on the server world's thread alone (clone_writable).
struct CloneRec {
    uintptr_t at = 0;
    uint32_t shown_root = 0;  // saved with the clone: a pack rollback may republish it without rebuilding
    uint32_t claim[KILN_WORLD_KINDS] = {};  // per world kind: the session whose registry has it (0: none)
    size_t problems = 0;                    // its kitbash problems left (each clone resolves on its own)
    bool retry = false;                     // one of them may resolve later ("the game has loaded")
};

// World `kind`, in session `session`, is about to put the clone into its registry. Only that world's own registration
// sets its claim, and nothing but the server world's end (server_claim_live) retires a server world's claim: a client
// registration never takes one away, whatever its snapshot of the session said.
void claim_clone(CloneRec& c, uint32_t kind, uint32_t session) {
    c.claim[kind] = session ? session : UINT32_MAX;  // the session is unknown: claimed all the same, and written by no world
}

// The newest server world stop kiln.content saw (on_world, on the server world's thread): its session in the high half,
// the core's client session count at that moment in the low half. STOPPING comes while that world is still intact: the
// core delivers it, clears its world pointer and only then calls the game's destructor, and its jobs may not be drained
// yet. Nothing tells kiln.content when the destructor returned, so the stop only counts for a client world set up after
// it: the game sets up a game's worlds after the last game's are destroyed (docs/re/client.md: leaving destroys the
// client world, then the server world; hosting creates the server world, then the client world).
std::atomic<uint64_t> g_server_stop{0};

// Whether a server claim of session `s` still holds for a retry in client session `client`: its server world may still
// hand the clone out, or read it. It ends when a newer server session began (the core starts one only for a new server
// world, and that world claims the clone again before its registry has it), or when that world's STOPPING was seen and
// `client` began after it (the client world of the same game, should one step on through the server world's teardown,
// leaves the clone for the rest of its session). `server_now`: the core's server session count, read before the check
// (a stale, lower count only keeps the claim). Without the destroy hook no STOPPING comes, and the core's "no step for
// 3 s" is not evidence: a hosted server world stalled by a load or a save would look gone while it still hands the
// clone out. Such a claim holds until a newer server session begins.
bool server_claim_live(uint32_t s, uint32_t server_now, uint32_t client) {
    if (!s) return false;
    if (s == UINT32_MAX) return true;
    if (s < server_now) return false;
    const uint64_t stop = g_server_stop.load(std::memory_order_acquire);
    return !(s <= static_cast<uint32_t>(stop >> 32) && client > static_cast<uint32_t>(stop));
}

// Whether the thread of world `kind`, in session `session`, may write the clone: that world claimed it in this session,
// and a client world never writes one a server world's live claim holds. Hosting, both worlds' registries usually hold
// the same clone (docs/re/content.md section 7), and the server world reads it on the GameServer thread while the main
// thread steps the client world: no lock of Kiln's orders the two, so its writes belong to the server world's own step.
bool clone_writable(const CloneRec& c, uint32_t kind, uint32_t session, uint32_t server_now) {
    if (!session || session == UINT32_MAX || kind >= KILN_WORLD_KINDS || c.claim[kind] != session) return false;
    return kind == KILN_WORLD_SERVER || !server_claim_live(c.claim[KILN_WORLD_SERVER], server_now, session);
}

bool any_retry(const std::unordered_map<uintptr_t, CloneRec>& clones) {
    return std::any_of(clones.begin(), clones.end(), [](const auto& kv) { return kv.second.retry; });
}

struct Def {
    uint32_t kind = 0;  // KILN_CONTENT_ITEMS / RECIPES
    uint8_t guid[16] = {};
    uint32_t id = 0;
    std::string guid_s, name, base, station;
    uint32_t menu_workshop = 0;  // recipes: "menu": the workshop whose crafting menu lists it, when that is not its own
    std::string station_item;    // recipes at a workshop of a mod's own: "stationItem", the item that places its station (its name titles the workshop)
    // recipes: "menuGroup" (since 0.2.0-dev.30.5), a tab of a crafting menu the game has and a list in it: "0x<workshop>/<tab GUID>[/<list GUID>]"
    bool has_group = false;
    uint32_t group_workshop = 0;
    uint8_t group_id[16] = {}, group_set[16] = {};  // the set all zero: the tab's first list
    std::string group_text;
    bool track_crafted = false;  // recipes: "trackCrafted" (since 0.2.0-dev.30.5): the game's "crafted once" query on the recipe's own id, not cleared
    std::string display;  // recipes: the recipe name; items: texts["*"].name
    TextSet texts[kTextSlots];  // items: per slot, language key -> text ("*" = displayName / description / lore)
    json fields = json::object();
    std::string registry_id;               // Kiln-internal stable entry identity, retained by sync/placeholders
    json registry_fields = json::object(); // Kiln fields, translated before publishing each private clone
    std::vector<std::string> registry_dependencies; // stable identities that must register before this definition
    json kitbash = json::object();  // items: reference keys (model, icon, perks, weaponType, refs, ...): refs.cpp
    json distribution = json::object();  // items: loot / drops / knowledge (distribution.cpp)
    std::vector<StackSpec> inputs, outputs;
    double duration = -1;  // recipes: seconds, < 0 = the template's
    int64_t water = -1;    // recipes: "water", RecipeInfo.waterCharges (charges per craft, recipe_water.h), < 0 = the template's
    std::vector<std::pair<uint32_t, int>> props;  // recipes: "props": crafting props that must be near, {id, place (the bit of requiredPropsMask)}, besides the base recipe's
    bool unlock_base = false;
    KilnOwner owner = 0;
    std::string owner_label, source, text;  // text: the normalized definition (to see whether a redefinition changes it)
    std::string mod;                        // the owning mod's id ("mod <id>" / "pack <id>" owners)
    json body = json::object();             // the normalized definition (sync to Kiln clients, placeholder records)
    bool pack = false, seen = true, orphan = false;
    bool placeholder = false;  // "[Missing: mod:item]": keeps saved stacks of an item whose mod is gone (A4)
    bool internal = false;     // Kiln's own null item ("Missing mod item", kNullItemId): in every world's registry, in no list a mod, the sync or a selector sees
    std::string lab_refuse;    // labs only (kiln.json boot.testFault): every world refuses it at registration, with this reason
    uint64_t version = 0;
    uint64_t export_version = ~0ull, export_body = 0;  // body hash cached by version; versions themselves are not export inputs
    uint8_t tag_guid[kTextSlots][16] = {};
    uint32_t tags[kTextSlots] = {};
    // items: clones per base ItemInfo (built for this version); recipes: the built RecipeInfo
    std::unordered_map<uintptr_t, CloneRec> clones;
    uintptr_t info = 0;
    uint64_t info_version = ~0ull;
    uintptr_t loot_entry = 0;           // its LootableItemInfo (a copy of `like`'s), in the loot map and the rolls
    uint64_t loot_version = ~0ull;
    uint8_t base_guid[16] = {};
    uint8_t icon_guid[16] = {};  // the GUID the UI's icon texture is looked up under (base, or "icon")
    std::string icon_file;       // "icon": "<file>.png": registered with kiln.assets (client) under the item's GUID
    std::string icon_problem;
    std::string error;           // the last failure (one per version and world is logged)
    std::vector<std::string> warnings;  // parts of the definition that were skipped (kitbash problems, ...)
    std::vector<std::string> gear_notes;  // the definition's own choices that break what the recipe tooltip promises
    bool rolled = false;                  // items: "rolledLoot": keeps the base's generateRarity and level range
    bool kitbash_retry = false;         // a clone's reference was not loaded yet: tried again (kiln.assets may serve it later)
    bool no_description = false;  // "description": "": none, rather than the base's
    size_t at = 0;                // its place in g_defs
    std::string listed;           // its entry in definitions(), as of listed_as (a fingerprint of what the entry shows)
    uint64_t listed_as = 0;
    bool has_text(int slot) const { return !texts[slot].empty(); }
};
using DefPtr = std::shared_ptr<Def>;

// The mod a definition is of: its owner's ("mod <id>", "pack <id>", a boot pack's: mod_of_label), or, for a definition Kiln.Blocks
// made under its own owner for a mod's data files ("blocks:<id>", Kiln.Blocks BlockJson.cs / BootLowering.cs), that mod. Its
// `mod` stays as it is (the registry's front-end list reads it); this is for what follows the mod's own folder: a model its
// assets.json declares (a dedicated server that did not cook) and the record of its recipes. Empty: no mod (a placeholder's
// and an orphan's are left out by their callers). A kind plan's owner is "blocks:<id>:kind:<plan>" (Kinds/KindApply.cs): what
// the plan generated for that mod is the mod's too.
std::string def_mod(const Def& d) {
    if (!d.mod.empty()) return d.mod;
    static constexpr size_t kFrom = sizeof "blocks:" - 1;
    if (d.owner_label.rfind("blocks:", 0) != 0) return {};
    return d.owner_label.substr(kFrom, d.owner_label.find(':', kFrom) - kFrom);
}

bool initialize_registry(Def& d, uintptr_t address, const Schema& schema, std::string* why) {
    if (d.registry_id.empty()) return true;
    Entry entry; entry.id = d.id; entry.name = d.name; entry.addr = address;
    std::memcpy(entry.guid, d.guid, 16);
    return registry_live_initialize_entry(d.kind, entry, d.registry_id, d.registry_fields, why, &schema);
}

// Definitions and clones share store_mutex(). A lock of their own deadlocked: the client world's setup held it and waited
// for the store, while a job thread's first drop table held the store and waited for it.
std::vector<DefPtr> g_defs;         // in definition order
uint64_t g_export_changes = 0;     // store_mutex: real mutations remain visible even after an A -> B -> A change
std::atomic<uint64_t> g_version{1};  // +1 per change of the definitions

// The definitions by GUID, name and id (under store_mutex), so that a lookup costs the same however many there are: registering
// thousands looks up each one's base and stacks. g_defs only grows, and a definition keeps its kind, GUID and place; a
// redefinition may change its name.
struct DefIndex {
    std::unordered_map<std::string, DefPtr> guid;                    // kind + GUID bytes
    std::unordered_map<std::string, DefPtr> guid_text;               // items: the GUID as text
    std::unordered_map<std::string, std::vector<DefPtr>> name;       // kind + lower-case name, oldest first
    std::unordered_map<uint64_t, std::vector<DefPtr>> id;            // kind << 32 | id, oldest first
    static std::string key(uint32_t kind, const std::string& s) { return static_cast<char>('0' + kind) + s; }
    static std::string key(uint32_t kind, const uint8_t g[16]) { return key(kind, std::string(reinterpret_cast<const char*>(g), 16)); }
    void add_name(const DefPtr& d) {
        auto& v = name[key(d->kind, lower(d->name))];
        v.insert(std::upper_bound(v.begin(), v.end(), d, [](const DefPtr& a, const DefPtr& b) { return a->at < b->at; }), d);
    }
    void add(const DefPtr& d) {
        guid[key(d->kind, d->guid)] = d;
        if (d->kind == KILN_CONTENT_ITEMS) guid_text.emplace(d->guid_s, d);
        add_name(d);
        id[(uint64_t(d->kind) << 32) | d->id].push_back(d);
    }
    void rename(const DefPtr& d, const std::string& from) {
        if (lower(from) == lower(d->name)) return;
        if (auto it = name.find(key(d->kind, lower(from))); it != name.end()) {
            std::erase(it->second, d);
            if (it->second.empty()) name.erase(it);
        }
        add_name(d);
    }
    const std::vector<DefPtr>* named(uint32_t kind, const std::string& n) const {
        auto it = name.find(key(kind, lower(n)));
        return it == name.end() ? nullptr : &it->second;
    }
    const std::vector<DefPtr>* with_id(uint32_t kind, uint32_t i) const {
        auto it = id.find((uint64_t(kind) << 32) | i);
        return it == id.end() ? nullptr : &it->second;
    }
} g_index;

DefPtr find_def(uint32_t kind, const uint8_t guid[16]) {
    auto it = g_index.guid.find(DefIndex::key(kind, guid));
    return it == g_index.guid.end() ? nullptr : it->second;
}

// ============================================================================================= per world =======
struct NameRec {
    uint32_t id;
    uint8_t guid[16];
    uintptr_t info;
};
struct WorldState {
    uintptr_t world = 0;
    uint32_t session = 0;
    uint64_t done = 0;  // the definition version fully handled in this world
    uintptr_t ireg = 0, rreg = 0;
    bool names_built = false;
    std::unordered_map<std::string, NameRec> names;   // lower-case debug name -> item
    uint64_t names_gen = 0;                           // +1 per change of names
    std::vector<uintptr_t> all;                       // world_items() as of all_gen
    uint64_t all_gen = ~0ull;
    std::unordered_map<uint32_t, uintptr_t> items;    // id -> the ItemInfo we put into this world's map
    std::unordered_map<uint32_t, uintptr_t> recipes;  // id -> RecipeInfo in the map
    std::unordered_map<uint32_t, uintptr_t> listed;   // id -> RecipeInfo in its workshop list
    std::unordered_map<uint32_t, uint32_t> recipe_ws; // id -> workshop of the listed RecipeInfo
    std::unordered_map<uint32_t, std::vector<uint8_t>> categories;  // input category id -> GUID
    std::set<std::string> logged;                     // failures logged for this world
    std::set<uint32_t> wr_done;                       // workshops of mods' own put into this world's workshop registry
    uint64_t steps = 0;
    bool early = false;          // bound while the game set the world up; session = the one its first step will start
    uint64_t bound_ms = 0;       // when (GetTickCount64)
    uint64_t registered_ms = 0;  // when every definition was first in (0: not yet)
    bool find_decided = false;   // the client world's line on the item lookup hook is out (itemfind_hooked)
    bool find_late_said = false; // ... and the one for an item defined while this world runs
    size_t find_items = 0;       // items mods defined when that line went out
};
bool registry_dependencies_ready(const Def& definition, const WorldState& world, std::string* why) {
    std::lock_guard lock(store_mutex());
    for (const auto& dependency : definition.registry_dependencies) {
        const auto bar = dependency.find('|');
        if (bar == std::string::npos) return *why = "a registry dependency is malformed", false;
        const uint32_t kind = dependency.substr(0, bar) == "items" ? KILN_CONTENT_ITEMS : KILN_CONTENT_RECIPES;
        const auto found = std::find_if(g_defs.begin(), g_defs.end(), [&](const auto& candidate) {
            return candidate->kind == kind && candidate->registry_id == dependency.substr(bar + 1);
        });
        if (found == g_defs.end()) return *why = "dependency " + dependency + " is not defined", false;
        const auto& parent = **found;
        const bool registered = kind == KILN_CONTENT_ITEMS ? world.items.count(parent.id) != 0 : world.recipes.count(parent.id) != 0;
        if (!registered || !parent.error.empty()) {
            const auto reason = parent.error.empty() ? "not registered in this world" : parent.error;
            *why = "dependency " + dependency + " refused: " + reason.substr(0, 700);
            return false;
        }
    }
    return true;
}
WorldState g_ws[KILN_WORLD_KINDS];
std::mutex g_ui_mu;  // the recipe-UI hook reads the client / server state from the UI thread

const char* wname(uint32_t k) { return k == KILN_WORLD_CLIENT ? "client" : k == KILN_WORLD_SERVER ? "server" : "prediction"; }

// Kiln's universal null item ("Missing mod item", debug name Kiln_Unknown_Item since dev.29): defined on every side before any mod's
// content (define_null_item), in every world's registry, and in no list: no name, GUID or id selector, no reference of a definition
// and no catalog finds it, so neither the game nor Kiln ever creates one. Its id is FNV-1a of the GUID's 16 bytes in the game's order
// (guid_parse); tests/itemfind_test.cpp pins the two together, and Kiln.Items' MissingItem.Id is the same number.
constexpr char kNullItemGuid[] = "c7d9a1e4-52b6-4f08-93ad-6e1f0b7c24d8";
constexpr uint32_t kNullItemId = 0x851DDCEB;
constexpr char kNullItemName[] = "Kiln_Unknown_Item";
bool g_no_answers = false;  // <kiln>/data/content/no-unknown-items: an unknown id is not answered (the item is still defined)
// The null item's texts per language (define_null_item, read once): the per-id descriptions of its copies are built from them.
std::map<std::string, missing::Texts> g_missing_langs;
// The client world's copies and lacking set (the "ids this game does not know" section below): states other code reads.
std::atomic<bool> g_prepare_wanted{false};  // the lacking set or a copy may have changed: the client world's Pre does missing_prepare_step

void reset_ws(uint32_t kind, uintptr_t world, uint32_t session) {
    std::lock_guard store_lock(store_mutex());  // nc_export_fingerprint / nc_definitions_json may read membership on any thread
    std::lock_guard lock(g_ui_mu);
    if (!g_ws[kind].items.empty() || !g_ws[kind].recipes.empty()) ++g_export_changes;
    g_ws[kind] = WorldState{};
    g_ws[kind].world = world;
    g_ws[kind].session = session;
}

bool items_loaded(uintptr_t ireg) {
    uint8_t loading = 1, started = 0;
    if (!rdv(ireg + E.items_loading, loading) || !rdv(ireg + E.items_started, started)) return false;
    return !loading && started && map_count(ireg + E.items_map) > 0;
}

bool recipes_loaded(uintptr_t rreg) {
    uintptr_t res = 0;
    return rdv(rreg + E.recipes_resource, res) && res && map_count(rreg + E.recipes_map) > 0;
}

void build_names(WorldState& ws) {
    if (ws.names_built) return;
    std::vector<uint32_t> keys;
    std::vector<uint64_t> vals;
    if (!map_read(ws.ireg + E.items_map, &keys, &vals)) return;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == kNullItemId) continue;  // the null item is in no name map
        NameRec r{keys[i], {}, static_cast<uintptr_t>(vals[i])};
        if (!r.info || !rd(r.info + L.i_guid, r.guid, 16)) continue;
        const std::string n = read_blob_string(r.info + L.i_dbg);
        if (!n.empty()) ws.names.emplace(lower(n), r);
    }
    ws.names_built = true;
    ++ws.names_gen;
}

// An item selector -> id / GUID / ItemInfo in this world: a definition's name or GUID, a debug name, "0x" id, GUID.
bool resolve_item(WorldState& ws, const std::string& sel, NameRec* out) {
    PhaseTimer pt(PH_RESOLVE_ITEM);
    uint8_t g[16];
    {
        // the oldest definition with that name or GUID
        std::lock_guard lock(store_mutex());
        const std::string low = lower(sel);
        DefPtr d;
        if (const auto* v = g_index.named(KILN_CONTENT_ITEMS, low)) d = v->front();
        if (auto it = g_index.guid_text.find(low); it != g_index.guid_text.end() && (!d || it->second->at < d->at)) d = it->second;
        if (d) {
            if (d->internal) return false;  // Kiln's own item (the null item): no selector reaches it
            out->id = d->id;
            std::memcpy(out->guid, d->guid, 16);
            out->info = static_cast<uintptr_t>(map_get(ws.ireg + E.items_map, d->id));
            return true;
        }
    }
    build_names(ws);
    if (auto it = ws.names.find(lower(sel)); it != ws.names.end()) {
        if (it->second.id == kNullItemId) return false;
        *out = it->second;
        return true;
    }
    uint32_t id = 0;
    if (sel.size() == 36 && guid_parse(sel, g)) id = fnv1a(g, 16);
    else if (sel.size() > 2 && sel[0] == '0' && (sel[1] == 'x' || sel[1] == 'X')) id = static_cast<uint32_t>(std::strtoul(sel.c_str() + 2, nullptr, 16));
    if (!id || id == kNullItemId) return false;
    const uintptr_t info = static_cast<uintptr_t>(map_get(ws.ireg + E.items_map, id));
    if (!info || !rd(info + L.i_guid, out->guid, 16)) return false;
    out->id = id;
    out->info = info;
    return true;
}

// A recipe selector -> RecipeInfo* in this world: debug name (scan), "0x" id, GUID.
uintptr_t resolve_recipe(WorldState& ws, const std::string& sel) {
    uint8_t g[16];
    uint32_t id = 0;
    if (sel.size() == 36 && guid_parse(sel, g)) id = fnv1a(g, 16);
    else if (sel.size() > 2 && sel[0] == '0' && (sel[1] == 'x' || sel[1] == 'X')) id = static_cast<uint32_t>(std::strtoul(sel.c_str() + 2, nullptr, 16));
    if (id) return static_cast<uintptr_t>(map_get(ws.rreg + E.recipes_map, id));
    std::vector<uint32_t> keys;
    std::vector<uint64_t> vals;
    if (!map_read(ws.rreg + E.recipes_map, &keys, &vals)) return 0;
    const std::string want = lower(sel);
    for (size_t i = 0; i < keys.size(); ++i)
        if (lower(read_blob_string(static_cast<uintptr_t>(vals[i]) + L.r_dbg)) == want) return static_cast<uintptr_t>(vals[i]);
    return 0;
}

// A recipe of workshop `wid` (the first one listed), for a template.
uintptr_t first_recipe_of(WorldState& ws, uint32_t wid) {
    const uintptr_t arr = ws_array(ws.rreg, wid);
    uint16_t n = 0;
    uint64_t p = 0;
    if (!arr || !rdv(arr + N.ws_count, n) || n == 0 || !rdv(arr, p)) return 0;
    return static_cast<uintptr_t>(p);
}

const std::vector<uint8_t>* category_guid(WorldState& ws, uint32_t cat) {
    if (ws.categories.empty()) {
        std::vector<uint32_t> keys;
        std::vector<uint64_t> vals;
        if (map_read(ws.rreg + E.recipes_map, &keys, &vals))
            for (uint64_t v : vals) {
                int32_t off = 0;
                uint32_t n = 0;
                const uintptr_t f = static_cast<uintptr_t>(v) + L.r_in;
                if (!rdv(f, off) || !rdv(f + 4, n) || !off || n > 64) continue;
                for (uint32_t j = 0; j < n; ++j) {
                    const uintptr_t s = f + off + static_cast<uintptr_t>(j) * L.in_stride;
                    uint32_t c = 0;
                    uint8_t g[16];
                    if (rdv(s + L.in_cat, c) && c && rd(s + L.in_cat_ref, g, 16)) ws.categories.emplace(c, std::vector<uint8_t>(g, g + 16));
                }
            }
    }
    auto it = ws.categories.find(cat);
    return it == ws.categories.end() ? nullptr : &it->second;
}

// ============================================================================================= values ==========
bool json_value(const Field& f, const json& j, KilnContentValue* v, std::string* err) {
    *v = KilnContentValue{};
    v->type = f.vt;
    auto enum_of = [&](const std::string& s, int64_t* x) {
        if (!f.en) return false;
        for (auto& [n, val] : f.en->values)
            if (lower(n) == lower(s)) {
                *x = val;
                return true;
            }
        return false;
    };
    if (j.is_boolean()) {
        v->type = KILN_CV_BOOL, v->i = j.get<bool>(), v->f = static_cast<double>(v->i);
        return true;
    }
    if (j.is_number_integer() && f.vt != KILN_CV_FLOAT && f.vt != KILN_CV_TIME) {
        v->type = KILN_CV_INT;
        v->i = j.is_number_unsigned() ? static_cast<int64_t>(j.get<uint64_t>()) : j.get<int64_t>();
        v->f = static_cast<double>(v->i);
        return true;
    }
    if (j.is_number()) {
        v->type = f.vt == KILN_CV_TIME ? KILN_CV_TIME : KILN_CV_FLOAT;
        v->f = j.get<double>();
        return true;
    }
    if (j.is_string()) {
        int64_t x = 0;
        const std::string s = j.get<std::string>();
        if (f.enum_kind != KILN_CONTENT_PLAIN && enum_of(s, &x)) {
            v->type = KILN_CV_INT, v->i = f.enum_kind == KILN_CONTENT_FLAGS ? (1ll << x) : x;
            return true;
        }
        *err = f.path + ": unknown value \"" + s + "\"";
        return false;
    }
    if (j.is_array() && f.enum_kind == KILN_CONTENT_FLAGS) {
        int64_t bits = 0;
        for (const json& e : j) {
            int64_t x = 0;
            if (e.is_string() && enum_of(e.get<std::string>(), &x)) bits |= 1ll << x;
            else if (e.is_number_integer()) bits |= 1ll << e.get<int64_t>();
            else {
                *err = f.path + ": flag names expected";
                return false;
            }
        }
        v->type = KILN_CV_INT, v->i = bits;
        return true;
    }
    *err = f.path + ": unsupported value " + j.dump();
    return false;
}

bool apply_fields(const Schema& s, const json& fields, uint8_t* base, const char* what, std::string* err) {
    for (auto& [path, val] : fields.items()) {
        const Field* f = s.find(path);
        if (!f) {
            *err = std::string(what) + ": no field " + path;
            return false;
        }
        KilnContentValue v;
        if (!json_value(*f, val, &v, err)) return false;
        uint8_t b[16] = {};
        if (!encode(*f, v, b, err)) return false;
        std::memcpy(base + f->offset, b, f->bytes);
    }
    return true;
}

// Rebases the i32 self-relative offset at `field` (now at dst + o, originally at src + o).
bool rebase(uint8_t* dst, uintptr_t src, uint32_t o) {
    int32_t off = 0;
    std::memcpy(&off, dst + o, 4);
    if (off == 0) return true;
    const int64_t target = static_cast<int64_t>(src + o) + off;
    const int64_t n = target - static_cast<int64_t>(reinterpret_cast<uintptr_t>(dst) + o);
    if (n < INT32_MIN || n > INT32_MAX) return false;
    const int32_t v = static_cast<int32_t>(n);
    std::memcpy(dst + o, &v, 4);
    return true;
}

void set_blob(uint8_t* base, uint32_t field, const void* data, uint32_t count) {
    const int32_t off = data ? static_cast<int32_t>(reinterpret_cast<intptr_t>(data) - reinterpret_cast<intptr_t>(base + field)) : 0;
    std::memcpy(base + field, &off, 4);
    std::memcpy(base + field + 4, &count, 4);
}

// ============================================================================================= items ===========
// Every ItemInfo of a world (the pools that validate kitbash GUIDs come from them).
// Kept between calls: registering many items asks after each one, and sync_world adds each new one to it.
const std::vector<uintptr_t>& world_items(WorldState& ws) {
    PhaseTimer pt(PH_WORLD_ITEMS);
    build_names(ws);
    if (ws.all_gen == ws.names_gen) return ws.all;
    ws.all.clear();
    ws.all.reserve(ws.names.size());
    for (auto& [n, r] : ws.names)
        if (r.info) ws.all.push_back(r.info);
    std::sort(ws.all.begin(), ws.all.end());
    ws.all_gen = ws.names_gen;
    return ws.all;
}

// ---- gear: an item is what its recipe tooltip promises (docs/re/items.md section 10) ----
// The tooltip (client 0xb1fa70) shows ItemInfo.rarity, level and damage at itemLevelRange.minLevel, rarity + 1 perk levels.
// createPide (crafting and a Give without Gear pass no level and no rarity) makes: rarity = generateRarity ? the lowest rarity
// disableRarityGeneration allows : rarity; level = a random roll in the range; perks only with perkReferences[rarity].
// So the promise holds with generateRarity off and a one-level range, as on the game's crafted gear. Loot weapons, the usual
// bases of new swords, are the opposite (generateRarity on, levels 1..55): the loot roll passes both. So a new item takes the
// crafted-gear form unless its definition opts in to the base's ("rolledLoot") or names the field itself.
void gear_note(Def& d, const std::string& w) {
    if (std::find(d.gear_notes.begin(), d.gear_notes.end(), w) != d.gear_notes.end()) return;
    d.gear_notes.push_back(w);
    LOGW("new content: item %s: %s", d.name.c_str(), w.c_str());
}

bool has_item_entity(const uint8_t* p) {
    const Field* f = L.item.find("flags");
    uint32_t flags = 0;
    if (f) std::memcpy(&flags, p + f->offset, std::min<size_t>(f->bytes, 4));
    return (flags & 2u) != 0;  // ItemFlag HasPIDE
}

const char* const kRarityNames[5] = {"Common", "Uncommon", "Rare", "Epic", "Legendary"};

// Every new item with an item entity, when its clone is built.
void settle_gear(Def& d, uint8_t* p) {
    d.gear_notes.clear();
    const Field* gen = L.item.find("generateRarity");
    const Field* rar = L.item.find("rarity");
    const Field* lo = L.item.find("itemLevelRange.minLevel");
    const Field* hi = L.item.find("itemLevelRange.maxLevel");
    if (!gen || !rar || !lo || !hi || !has_item_entity(p)) return;
    uint32_t a = 0, b = 0;
    std::memcpy(&a, p + lo->offset, 4);
    std::memcpy(&b, p + hi->offset, 4);
    const int rarity = p[rar->offset];
    const bool own_gen = d.fields.contains(gen->path), own_hi = d.fields.contains(hi->path);
    if (!d.rolled && (p[gen->offset] || (a != 0 && a != b)) && (!own_gen || !own_hi)) {
        std::string what;
        if (!own_gen && p[gen->offset]) what = "generateRarity off";
        if (!own_hi && a != 0 && a != b) what += (what.empty() ? "" : ", ") + ("levels " + std::to_string(a) + ".." + std::to_string(b) + " -> " + std::to_string(a));
        if (!own_gen) p[gen->offset] = 0;
        if (!own_hi && a != 0) std::memcpy(p + hi->offset, &a, 4);
        if (!what.empty())
            LOGI("new content: item %s (%s, level %u): %s, so it is made as its tooltip shows (base %s; \"rolledLoot\" keeps the base's)",
                 d.name.c_str(), rarity < 5 ? kRarityNames[rarity] : "?", a, what.c_str(), d.base.c_str());
    } else if (d.rolled && b < a && !own_hi) {
        std::memcpy(p + hi->offset, &a, 4);  // a level above the base's range: an empty range makes no Level at all
    }
    // perk slots: the tooltip and the item's level ladder read slots 0..rarity. An instance's rarity is availablePerks - 1:
    // without slot [rarity] createPide gives no perks and rebalance_perks_and_level grants the slots up to the last filled one
    bool any = false, have[5] = {};
    for (int i = 0; i < 5; ++i) {
        const Field* f = L.item.find("perkReferences[" + std::to_string(i) + "]");
        if (!f || f->bytes != 16) return;
        for (int k = 0; k < 16; ++k) have[i] = have[i] || p[f->offset + k] != 0;
        any = any || have[i];
    }
    if (!any || rarity > 4) return;
    for (int i = 0; i <= rarity; ++i)
        if (!have[i]) {
            int filled = rarity;
            while (filled > 0 && !have[filled]) --filled;
            char m[192];
            std::snprintf(m, sizeof m, "%s reads perk slots 0..%d but perk slot %d is empty: %s%s", kRarityNames[rarity], rarity, i,
                          i == rarity ? "the game makes the item " : "the item's enhancements have a gap",
                          i == rarity ? kRarityNames[filled] : "");
            gear_note(d, m);
        }
}

// A recipe makes this item, and its definition opted out of the crafted-gear form: say what the player will see.
void note_crafted(Def& d, const std::string& recipe) {
    const Field* gen = L.item.find("generateRarity");
    const Field* rar = L.item.find("rarity");
    const Field* mask = L.item.find("disableRarityGeneration");
    const Field* lo = L.item.find("itemLevelRange.minLevel");
    const Field* hi = L.item.find("itemLevelRange.maxLevel");
    if (!gen || !rar || !mask || !lo || !hi) return;
    for (auto& [base, c] : d.clones) {  // reads only
        const auto* p = reinterpret_cast<const uint8_t*>(c.at);
        if (!has_item_entity(p)) continue;
        const int rarity = p[rar->offset];
        if (p[gen->offset] && rarity < 5) {
            const int allowed = ~p[mask->offset] & 0x1f;
            int lowest = 0;
            while (lowest < 5 && !(allowed >> lowest & 1)) ++lowest;
            if (lowest != rarity)
                gear_note(d, "generateRarity is on and recipe " + recipe + " makes it: the game makes it " +
                                 (lowest < 5 ? kRarityNames[lowest] : "no rarity") + " while the tooltip shows " + kRarityNames[rarity]);
        }
        uint32_t a = 0, b = 0;
        std::memcpy(&a, p + lo->offset, 4);
        std::memcpy(&b, p + hi->offset, 4);
        if (a != 0 && a != b)
            gear_note(d, "recipe " + recipe + " makes it with the level range " + std::to_string(a) + ".." + std::to_string(b) +
                             ": the game rolls a level in it for each craft while the tooltip shows " + std::to_string(a));
    }
}

// The kitbash problems a later retry may resolve: a reference that is not loaded yet (kiln.assets may serve it later).
bool late_problems(const std::vector<std::string>& problems) {
    return std::any_of(problems.begin(), problems.end(),
                       [](const std::string& w) { return w.find("the game has loaded") != std::string::npos; });
}

// *retry: this clone has a reference that may resolve later (late_problems).
uintptr_t build_clone(Def& d, uintptr_t base, WorldState& ws, bool* retry, uint32_t* shown_root, std::string* why) {
    PhaseTimer pt(PH_BUILD_CLONE);
    *retry = false;
    const uint32_t size = L.item.size;
    const size_t total = size + d.name.size() + 1;
    auto* p = static_cast<uint8_t*>(near_alloc(base, total));
    if (!p) {
        *why = "no memory near the base item";
        return 0;
    }
    if (!rd(base, p, size)) {
        *why = "the base item is not readable";
        return 0;
    }
    // From a game item: as the game has it, whatever rules other mods have on it. From a clone: as that clone is.
    uint32_t base_id = 0;
    std::memcpy(&base_id, p + L.i_id, 4);
    const bool game_base = !nc_is_new(KILN_CONTENT_ITEMS, base_id);
    if (game_base) store_originals(base, size, p);
    for (uint32_t o : L.item_relocs)
        if (!rebase(p, base, o)) {
            *why = "a blob field of the base item is out of reach";
            return 0;
        }
    std::memcpy(p + L.i_id, &d.id, 4);
    std::memcpy(p + L.i_guid, d.guid, 16);
    for (int s = 0; s < kTextSlots; ++s)
        if (d.has_text(s))
            if (const Field* f = L.item.find(kTextPaths[s]); f && f->bytes == 16) std::memcpy(p + f->offset, d.tag_guid[s], 16);
    // Where the base is found is not where this item is: its hint is its own or there is none, as on most of the game's items.
    const auto no_text = [&](int slot) {
        if (const Field* f = L.item.find(kTextPaths[slot]); f && f->bytes == 16 && !d.has_text(slot)) std::memset(p + f->offset, 0, 16);
    };
    no_text(4);
    if (d.no_description) no_text(2);
    char* name = reinterpret_cast<char*>(p + size);
    std::memcpy(name, d.name.data(), d.name.size());
    name[d.name.size()] = 0;
    set_blob(p, L.i_dbg, name, static_cast<uint32_t>(d.name.size()));
    if (!apply_fields(L.item, d.fields, p, d.name.c_str(), why)) return 0;
    rd(base + L.i_guid, d.base_guid, 16);
    std::memcpy(d.icon_guid, d.base_guid, 16);
    // kitbash: references to resources the game already loaded (refs.cpp), checked against this world's items
    d.warnings.clear();
    if (!d.kitbash.empty()) {
        PhaseTimer kt(PH_KITBASH);
        const std::vector<uintptr_t> all = world_items(ws);
        const ItemFind find = [&](const std::string& sel) -> uintptr_t {
            NameRec r{};
            if (lower(sel) == lower(d.name) || lower(sel) == d.guid_s) return reinterpret_cast<uintptr_t>(p);
            return resolve_item(ws, sel, &r) ? r.info : 0;
        };
        KitbashOut ko;
        {
            const std::string own = d.placeholder || d.orphan ? std::string() : def_mod(d);
            const KitbashModScope mod(own.empty() ? nullptr : &own, d.guid);  // a model this mod declares (a server that did not cook)
            for (auto& [key, val] : d.kitbash.items()) kitbash(L.item, key, val, find, all, &ko, reinterpret_cast<uintptr_t>(p));
        }
        // inert: a program only its gone mod served (a gem's trigger program) is none, not the base's (gem wave)
        if (d.placeholder)
            if (const size_t n = placeholder_clear_programs(&ko))
                LOGI("new content: placeholder %s: %zu program reference(s) nothing serves now: it runs no program (not its base's)",
                     d.name.c_str(), n);
        for (const RefWrite& w : ko.writes) std::memcpy(p + w.f->offset, w.bytes, w.f->bytes);
        for (const BlobWrite& b : ko.blobs)
            if (!b.data) set_blob(p, b.offset, nullptr, 0);
            else if (const int64_t rel = static_cast<int64_t>(b.data) - static_cast<int64_t>(reinterpret_cast<uintptr_t>(p) + b.offset);
                     rel >= INT32_MIN && rel <= INT32_MAX)
                set_blob(p, b.offset, reinterpret_cast<const void*>(b.data), b.count);
            else
                ko.problems.push_back(b.path + ": the other item's list is out of reach");
        if (ko.icon) std::memcpy(d.icon_guid, ko.icon_guid, 16);
        d.warnings = ko.problems;
        *retry = late_problems(ko.problems);
        if (d.placeholder && !ko.problems.empty()) {
            // A placeholder keeps a missing mod's saved stacks: its references name that mod's own resources, which nothing
            // serves while it isn't loaded. Expected, so one line at Info (the missing-content summary says which mods). The
            // base's values stay, but for a program reference: none (placeholder_clear_programs above).
            std::string fields;
            for (const std::string& w : ko.problems) fields += (fields.empty() ? "" : ", ") + w.substr(0, w.find(": "));
            LOGI("new content: placeholder %s: %zu reference(s) to its mod's resources stay unresolved while the mod is not loaded "
                 "(the base's values stay; a program: none): %s", d.name.c_str(), ko.problems.size(), fields.c_str());
        } else {
            for (const std::string& w : ko.problems)
                LOGW("new content: item %s: %s (skipped; the base's value stays)", d.name.c_str(), w.c_str());
        }
        if (!ko.writes.empty() || !ko.blobs.empty())
            LOGI("new content: item %s: %zu reference / visual field(s) and %zu list(s) from kitbash%s", d.name.c_str(),
                 ko.writes.size(), ko.blobs.size(), ko.icon ? ", icon of another item" : "");
    }
#if KC_GAMEDATA
    // its lists become its own: a change to one of them must not change the base and every other clone of it
    // Refused rather than kept: a rule on a shared list would change the base item and every other clone of it.
    PhaseTimer ot(PH_OWN_LISTS);
    if (std::string own; !gd_own_lists(reinterpret_cast<uintptr_t>(p), game_base, &own)) {
        *why = "its lists cannot be its own: " + own;
        return 0;
    }
#endif
    settle_gear(d, p);
    if (!initialize_registry(d, reinterpret_cast<uintptr_t>(p), L.item, why)) return 0;
    const uint32_t base_root = g_shown_roots.root_of(base_id);  // only accepted clones: a refused definition may share a game item's id
    *shown_root = shown::root_base(base_id, base_root != 0, base_root);
    return reinterpret_cast<uintptr_t>(p);
}

// ============================================================================================= recipes =========
// The game's "crafted once" completion query of a recipe (since 0.2.0-dev.30.5), as its own recipes have it: the player's knowledge object
// of the recipe id has flag 2 (keen::KnowledgeQueryData {knowledgeOrQueryId = recipe id, compareValue 2, compareOperator Equals, type
// SimpleFlag, isExplicitPlayerKnowledgeQuery}; the object itself, Flags with expectedFlags 3, comes from kiln-quests' boot build of a
// knowledge block). Offsets and enum values from the game's reflection.
bool crafted_query(uint8_t* q, uint32_t size, uint32_t recipe, std::string* why) {
    static const int64_t at_id = field_offset("keen::KnowledgeQueryData", "knowledgeOrQueryId");
    static const int64_t at_value = field_offset("keen::KnowledgeQueryData", "compareValue");
    static const int64_t at_op = field_offset("keen::KnowledgeQueryData", "compareOperator");
    static const int64_t at_type = field_offset("keen::KnowledgeQueryData", "type");
    static const int64_t at_explicit = field_offset("keen::KnowledgeQueryData", "isExplicitPlayerKnowledgeQuery");
    const auto value_of = [](const char* type, const char* name) -> int64_t {
        std::vector<std::pair<std::string, int64_t>> values;
        if (enum_values(type, &values))
            for (const auto& [n, v] : values)
                if (n == name) return v;
        return -1;
    };
    static const int64_t equals = value_of("keen::CompareOperator", "Equals");
    static const int64_t simple_flag = value_of("keen::KnowledgeQueryDataType", "SimpleFlag");
    if (at_id < 0 || at_value < 0 || at_op < 0 || at_type < 0 || at_explicit < 0 || equals < 0 || simple_flag < 0 || at_value + 4 > size ||
        at_id + 4 > size || at_op >= size || at_type >= size || at_explicit >= size) {
        *why = "the game's reflection does not describe keen::KnowledgeQueryData as Kiln knows it";
        return false;
    }
    const uint32_t flag = 2;
    std::memcpy(q + at_id, &recipe, 4);
    std::memcpy(q + at_value, &flag, 4);
    q[at_op] = static_cast<uint8_t>(equals);
    q[at_type] = static_cast<uint8_t>(simple_flag);
    q[at_explicit] = 1;
    return true;
}

uintptr_t build_recipe(Def& d, WorldState& ws, std::string* why) {
    PhaseTimer pt(PH_BUILD_RECIPE);
    uintptr_t tmpl = 0;
    bool from_station = false;
    if (!d.base.empty()) {
        tmpl = resolve_recipe(ws, d.base);
        if (!tmpl) {
            *why = "base recipe " + d.base + " not found";
            return 0;
        }
    }
    uint8_t wguid[16] = {};
    uint32_t wid = 0;
    bool own_workshop = false;
    if (!d.station.empty()) {
        // a recipe selector (its station), a workshop id, or "workshop:<guid>": a workshop of its own, new if nothing has it yet
        uintptr_t s = 0;
        if (d.station.rfind("workshop:", 0) == 0) {
            if (!guid_parse(lower(d.station.substr(9)), wguid)) {
                *why = "\"" + d.station + "\": a workshop of its own is \"workshop:<guid>\"";
                return 0;
            }
            own_workshop = true;
            wid = fnv1a(wguid, 16);
            s = first_recipe_of(ws, wid);
            if (!s) s = first_recipe_of(ws, 0);  // no recipes there yet: only the shape of a recipe, what it asks is cleared below
            if (!s) {
                *why = "no recipe to take the shape of a recipe from";
                return 0;
            }
        } else if (d.station.size() > 2 && d.station[0] == '0' && (d.station[1] == 'x' || d.station[1] == 'X')) {
            wid = static_cast<uint32_t>(std::strtoul(d.station.c_str() + 2, nullptr, 16));
            s = first_recipe_of(ws, wid);
            if (!s && wid != 0) {
                *why = "workshop " + d.station + " has no recipes (a workshop of its own is \"workshop:<guid>\")";
                return 0;
            }
        } else if (lower(d.station) == "hand" || lower(d.station) == "player") {
            wid = 0;
            s = first_recipe_of(ws, 0);
        } else {
            s = resolve_recipe(ws, d.station);
            if (!s) {
                *why = "station recipe " + d.station + " not found";
                return 0;
            }
            rdv(s + L.r_wid, wid);
        }
        if (s && !own_workshop) rd(s + L.r_wguid, wguid, 16);
        if (!tmpl) {
            tmpl = s;
            from_station = true;
        }
    }
    if (!tmpl) {
        *why = "a recipe needs \"base\" (a recipe to copy) or \"station\"";
        return 0;
    }
    // inputs / outputs
    struct In {
        NameRec item{};
        const std::vector<uint8_t>* cat = nullptr;
        uint32_t category = 0, count = 0;
    };
    std::vector<In> ins;
    std::vector<In> outs;
    for (const StackSpec& s : d.inputs) {
        In x;
        x.count = s.count;
        if (s.category) {
            x.category = s.category;
            x.cat = category_guid(ws, s.category);
            if (!x.cat) {
                char b[48];
                std::snprintf(b, sizeof b, "input category 0x%08x unknown", s.category);
                *why = b;
                return 0;
            }
        } else if (!resolve_item(ws, s.item, &x.item)) {
            *why = "input item " + s.item + " not found";
            return 0;
        }
        ins.push_back(x);
    }
    for (const StackSpec& s : d.outputs) {
        In x;
        x.count = s.count;
        if (!resolve_item(ws, s.item, &x.item)) {
            *why = "output item " + s.item + " not found";
            return 0;
        }
        outs.push_back(x);
    }
    // requiredProps of the template (copied unless the template is just "a recipe of that station")
    int32_t poff = 0;
    uint32_t pn = 0;
    if (!from_station) {
        rdv(tmpl + L.r_props, poff);
        rdv(tmpl + L.r_props + 4, pn);
        if (!poff || pn > 64) pn = 0;
    }
    // the definition's own props: each a CraftingPropId after the base's, and its place a bit of the mask
    if (!d.props.empty() && L.prop_size != 4) {
        *why = "keen::CraftingPropId isn't 4 bytes on this build: a recipe can't ask for props";
        return 0;
    }
    const uint32_t en = static_cast<uint32_t>(d.props.size());
    const size_t size = L.recipe.size, in_at = (size + 15) & ~size_t(15), out_at = in_at + ins.size() * L.in_stride,
                 props_at = out_at + outs.size() * L.out_stride, name_at = props_at + (pn + en) * L.prop_size,
                 total = name_at + d.name.size() + 1;
    auto* p = static_cast<uint8_t*>(near_alloc(tmpl, total));
    if (!p) {
        *why = "no memory near the recipe data";
        return 0;
    }
    std::memset(p, 0, total);
    if (!rd(tmpl, p, size) || (pn && !rd(tmpl + L.r_props + poff, p + props_at, pn * L.prop_size))) {
        *why = "the template recipe is not readable";
        return 0;
    }
    std::memcpy(p + L.r_guid, d.guid, 16);
    std::memcpy(p + L.r_id, &d.id, 4);
    if (!d.station.empty()) {
        std::memcpy(p + L.r_wguid, wguid, 16);
        std::memcpy(p + L.r_wid, &wid, 4);
    }
    for (size_t i = 0; i < ins.size(); ++i) {
        uint8_t* e = p + in_at + i * L.in_stride;
        if (ins[i].category) {
            std::memcpy(e + L.in_cat_ref, ins[i].cat->data(), 16);
            std::memcpy(e + L.in_cat, &ins[i].category, 4);
            std::memcpy(e + L.in_cat_count, &ins[i].count, 4);
        } else {
            std::memcpy(e + L.in_ref, ins[i].item.guid, 16);
            std::memcpy(e + L.in_item, &ins[i].item.id, 4);
            std::memcpy(e + L.in_count, &ins[i].count, 4);
        }
    }
    for (size_t i = 0; i < outs.size(); ++i) {
        uint8_t* e = p + out_at + i * L.out_stride;
        std::memcpy(e + L.out_ref, outs[i].item.guid, 16);
        std::memcpy(e + L.out_item, &outs[i].item.id, 4);
        std::memcpy(e + L.out_count, &outs[i].count, 4);
    }
    set_blob(p, L.r_in, ins.empty() ? nullptr : p + in_at, static_cast<uint32_t>(ins.size()));
    set_blob(p, L.r_out, outs.empty() ? nullptr : p + out_at, static_cast<uint32_t>(outs.size()));
    for (uint32_t i = 0; i < en; ++i) std::memcpy(p + props_at + (pn + i) * L.prop_size, &d.props[i].first, 4);
    set_blob(p, L.r_props, pn + en ? p + props_at : nullptr, pn + en);
    if (from_station) {
        std::memset(p + L.r_mask, 0, 8);
        for (const std::string& f : L.zero_without_base)
            if (const Field* x = L.recipe.find(f)) std::memset(p + x->offset, 0, x->bytes);
    }
    if (en) {
        uint64_t mask = 0;
        std::memcpy(&mask, p + L.r_mask, 8);
        for (const auto& pr : d.props) mask |= uint64_t{1} << pr.second;
        std::memcpy(p + L.r_mask, &mask, 8);
    }
    if (d.duration >= 0) {
        const int64_t ns = static_cast<int64_t>(d.duration * 1e9);
        std::memcpy(p + L.r_dur, &ns, 8);
    }
    // "water": after the station template's requirements were cleared (zero_without_base), so a recipe without a base can ask it
    {
        const Field* wf = L.recipe.find("waterCharges");
        if (!recipe_water::write(p, d.water, wf ? static_cast<int64_t>(wf->offset) : -1, wf ? wf->bytes : 0, why)) return 0;
    }
    if (!d.unlock_base) std::memset(p + L.r_know, 0, L.know_size);  // no knowledge needed (docs: "Unlock")
    std::memset(p + L.r_done, 0, L.know_size);                       // no "crafted once" tracking, unless asked for:
    if (d.track_crafted) {
        std::string w;
        if (!crafted_query(p + L.r_done, L.know_size, d.id, &w)) {
            const std::string text = "trackCrafted: " + w + "; the recipe is not tracked";
            if (std::find(d.warnings.begin(), d.warnings.end(), text) == d.warnings.end()) d.warnings.push_back(text);
        }
    }
    if (!d.display.empty()) std::memcpy(p + L.r_name, d.tag_guid[0], 16);
    else std::memset(p + L.r_name, 0, 16);
    char* name = reinterpret_cast<char*>(p + name_at);
    std::memcpy(name, d.name.data(), d.name.size());
    set_blob(p, L.r_dbg, name, static_cast<uint32_t>(d.name.size()));
    if (!apply_fields(L.recipe, d.fields, p, d.name.c_str(), why)) return 0;
    if (!initialize_registry(d, reinterpret_cast<uintptr_t>(p), L.recipe, why)) return 0;
    return reinterpret_cast<uintptr_t>(p);
}

// ============================================================================================= sync ============
// ---- the recipes a mod registered, for the game's knowledge table (since 0.2.0-dev.32.3; recipe_knowledge.h) ----
// The game's crafting menus mark a recipe "new" until the player's knowledge has flag 0 on its id; the server keeps that
// only for ids in the knowledge table it built at start (docs/re/quests.md "The crafting menu's new mark"). Every recipe a
// mod registers in a world is written down here; kiln.knowledge's boot build gives it the game's recipe object from the
// next start. The file only grows (what an earlier start wrote stays).
bool valid_name(const std::string& s);  // below
std::mutex g_recipe_record_mu;
std::map<std::string, std::set<uint32_t>> g_recipe_record;  // mod -> ids registered in this process
std::set<std::string> g_recipe_record_dirty;                 // mods with an id the file may not have yet

void record_recipe(const Def& d) {
    if (d.kind != KILN_CONTENT_RECIPES || d.placeholder || d.orphan || d.internal || !d.id) return;
    const std::string mod = def_mod(d);
    if (mod.empty() || !valid_name(mod)) return;
    std::lock_guard lock(g_recipe_record_mu);
    if (g_recipe_record[mod].insert(d.id).second) g_recipe_record_dirty.insert(mod);
}

std::map<std::string, int> g_recipe_record_failures;         // mod -> writes that failed in a row (under g_recipe_record_mu)
constexpr int kRecipeRecordTries = 4;                         // then the mod's file is left alone until the next start
std::atomic<bool> g_recipe_record_writing{false};             // a writer thread runs (flush_recipe_record_soon)

// Writes the files of the mods with new ids: a few small files, rarely (flush_recipe_record_soon runs it on a thread of its
// own; tests call it directly). One mod's file: read (bounded), merged, written to a temporary file renamed over it. A
// write that fails is tried again from a later Pre, at most kRecipeRecordTries times. Never throws.
void flush_recipe_record() {
    namespace fs = std::filesystem;
    namespace rk = ::kiln::recipe_knowledge;
    std::map<std::string, std::set<uint32_t>> todo;
    {
        std::lock_guard lock(g_recipe_record_mu);
        if (g_recipe_record_dirty.empty()) return;
        for (const std::string& mod : g_recipe_record_dirty) todo[mod] = g_recipe_record[mod];
        g_recipe_record_dirty.clear();
    }
    std::string root;
    try { root = data_dir(); } catch (...) {}
    if (root.empty()) return;
    for (auto& [mod, ids] : todo) {
        bool ok = false, wrote = false;
        size_t total = 0, fresh = 0;
        try {
            const auto u8 = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
            const fs::path dir = u8(root) / "kiln-quests" / "native";
            const fs::path file = dir / u8(rk::file_name(mod));
            std::set<uint32_t> had;  // a missing, damaged or oversized file: none (this write repairs it)
            std::string text;
            if (rk::read(file, &text)) rk::parse(text, &had);
            for (const uint32_t id : ids) fresh += !had.count(id);
            if (!fresh) {
                ok = true;
            } else {
                // this process's ids first, then what earlier starts wrote, at most kMaxPerMod (the reader's bound)
                std::set<uint32_t> all;
                for (const uint32_t id : ids) if (all.size() < rk::kMaxPerMod) all.insert(id);
                for (const uint32_t id : had) if (all.size() < rk::kMaxPerMod) all.insert(id);
                total = all.size();
                std::error_code ec;
                fs::create_directories(dir, ec);
                const fs::path tmp = fs::path(file).concat(".tmp");
                {
                    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                    const std::string body = rk::serialize(all);
                    out.write(body.data(), static_cast<std::streamsize>(body.size()));
                    out.close();  // the bytes are on disk (or failed) before the rename
                    ok = !out.fail();
                }
                if (ok) {
                    fs::rename(tmp, file, ec);  // replaces the older file
                    ok = !ec;
                }
                if (!ok) fs::remove(tmp, ec);
                wrote = ok;
            }
        } catch (...) {
            ok = false;
        }
        int failures = 0;
        {
            std::lock_guard lock(g_recipe_record_mu);
            if (ok) {
                g_recipe_record_failures.erase(mod);
            } else {
                failures = ++g_recipe_record_failures[mod];
                if (failures < kRecipeRecordTries) g_recipe_record_dirty.insert(mod);
            }
        }
        if (!ok && (failures == 1 || failures == kRecipeRecordTries))
            LOGW("new content: the recipes of %s cannot be written down for the game's knowledge table (kiln-quests/native/%s)%s",
                 mod.c_str(), rk::file_name(mod).c_str(),
                 failures < kRecipeRecordTries ? ": tried again in a few seconds"
                                               : ": given up until the next start; its new recipes keep the crafting menu's \"new\" mark");
        if (wrote)
            LOGI("new content: %zu recipe(s) of %s written down for the game's knowledge table (%zu new): from the next start the crafting menu's \"new\" mark "
                 "clears on them as on the game's own (kiln-quests/native/%s)", total, mod.c_str(), fresh, rk::file_name(mod).c_str());
    }
}

// From a world's Pre: when a mod has new ids, flush_recipe_record runs on a thread of its own, never on the world's step (file
// I/O can stall: a slow disk, a virus scanner). One writer at a time, so a hosted game's two worlds never write the same file
// at once. No thread now: the next call tries again.
void flush_recipe_record_soon() {
    {
        std::lock_guard lock(g_recipe_record_mu);
        if (g_recipe_record_dirty.empty()) return;
    }
    if (g_recipe_record_writing.exchange(true)) return;
    try {
        std::thread([] {
            try { flush_recipe_record(); } catch (...) {}  // nothing may leave a thread of its own
            g_recipe_record_writing.store(false);
        }).detach();
    } catch (...) {
        g_recipe_record_writing.store(false);
    }
}

void add_kc_entry(uint32_t kind, const Def& d, uintptr_t addr) {
    PhaseTimer pt(PH_KC_ENTRY);
    std::lock_guard lock(store_mutex());
    Registry& r = reg(kind);
    if (r.entries.empty()) return;  // no snapshot yet: build_registries will read the game's map
#if KC_GAMEDATA
    if (kind == KILN_CONTENT_ITEMS) gd_item_registered(d.id, d.name, d.guid, addr);
#endif
    if (const Entry* e = r.get(d.id)) {
        if (e->addr != addr) {  // redefined: the entry follows the new clone
            const uint32_t i = r.by_id[d.id];
            r.by_addr.erase(r.entries[i].addr);
            r.entries[i].addr = addr;
            r.by_addr[addr] = i;
        }
        return;
    }
    Entry e;
    e.id = d.id;
    e.name = d.name;
    e.addr = addr;
    std::memcpy(e.guid, d.guid, 16);
    r.add(std::move(e));
}

void fail_once(WorldState& ws, uint32_t kind, const Def& d, const std::string& why) {
    const std::string key = std::to_string(d.version) + ":" + d.guid_s + ":" + why;
    if (!ws.logged.insert(key).second) return;
    LOGW("new content: %s %s (%s) not registered in the %s world: %s", d.kind == KILN_CONTENT_ITEMS ? "item" : "recipe",
         d.name.c_str(), d.guid_s.c_str(), wname(kind), why.c_str());
    std::lock_guard lock(store_mutex());
    const_cast<Def&>(d).error = why;
}

uint32_t loot_sync(WorldState& ws, uintptr_t world);  // distribution (below)
void drops_sync();
void note_registered(uint32_t kind, uintptr_t world, WorldState& ws);  // early registration (below)
void unknown_enable(WorldState& ws);
void missing_prepare_step();
uint32_t g_early_kind = KILN_WORLD_CLIENT;  // the kind registered at registry load (<kiln>/data/content/early-test: server)

// ---- the workshop registry: a workshop of a mod's own, by name ----
// workshop::WorkshopRegistry holds one of the game's hash maps at +0x40 (the recipe registry's layout: bits +8, capacity +0x10, keys
// +0x28, values +0x40, count +0x54) whose values are keen::WorkshopResource records, inline: isNpc, ignoreInJournalUi, workshopGuid,
// workshopId, name, item, itemRef, upgrade masks. The game fills it from WorkshopRegistryResource at load (client 0x95f5b0) and reads it
// by workshop id (0xe89c90). A workshop it doesn't know has no title over a station's recipe picker (0xbb46e0 shows "[INVALID UI STRING]")
// and no list of unlocked recipes (unlocked_recipes_ui, 0x31b730, skips its recipes), so a station's screen offers the first recipe of the
// workshop whose menu it opens instead of its own. A copy of that workshop's record with the station's workshop id and GUID, named after
// the item that places the station, makes it one the UI knows (docs/re/content.md 7). Client world; <kiln>/data/content/workshops-on-server
// does the same on a server world (lab check).
constexpr int64_t kWrMap = 0x40;
struct WrLayout {
    bool tried = false, ok = false;
    int64_t npc = -1, journal = -1, guid = -1, id = -1, name = -1, item = -1, item_ref = -1;
    uint32_t size = 0;
} WR;

void wr_layout() {
    if (WR.tried) return;
    WR.tried = true;
    const char* t = "keen::WorkshopResource";
    WR.npc = field_offset(t, "isNpc"), WR.journal = field_offset(t, "ignoreInJournalUi"), WR.guid = field_offset(t, "workshopGuid");
    WR.id = field_offset(t, "workshopId"), WR.name = field_offset(t, "name"), WR.item = field_offset(t, "item");
    WR.item_ref = field_offset(t, "itemRef");
    WR.size = type_size(t);
    WR.ok = WR.size >= 0x20 && WR.size <= 0x100 && WR.npc >= 0 && WR.journal >= 0 && WR.guid >= 0 && WR.id >= 0 && WR.name >= 0 &&
            WR.item >= 0 && WR.item_ref >= 0 && type_size("keen::ItemReference") == 16;
    if (!WR.ok) LOGW("new content: keen::WorkshopResource is not as expected (%u B): workshops of mods' own get no title", WR.size);
}

// The registry's map, when it reads as one: every record says the id it is filed under.
bool wr_view(uintptr_t reg, MapView* m) {
    if (!reg || !map_view(reg + kWrMap, m) || !m->count) return false;
    uint32_t seen = 0;
    __try {
        for (uint64_t i = 0; i < m->cap; ++i) {
            if (!((m->bits[i >> 6] >> (i & 63)) & 1)) continue;
            uint32_t id = 0;
            std::memcpy(&id, m->values + i * WR.size + WR.id, 4);
            if (id != m->keys[i]) return false;
            ++seen;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return seen == m->count;
}

bool wr_write(uintptr_t map, const MapView& m, int64_t slot, uint32_t key, const uint8_t* rec, uint32_t size) {
    __try {
        // the record, the key, then the bit and the count: a reader sees the slot only when it is complete
        std::memcpy(m.values + slot * size, rec, size);
        m.keys[slot] = key;
        _InterlockedOr64(reinterpret_cast<volatile long long*>(&m.bits[slot >> 6]), static_cast<long long>(1ull << (slot & 63)));
        *reinterpret_cast<volatile uint32_t*>(map + E.hm_count) = m.count + 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Puts workshop `wid` of recipe `d` ("workshop:<guid>", with "menu") into `world`'s workshop registry. Once per workshop and world session.
void wr_add(WorldState& ws, uint32_t kind, uintptr_t world, uint32_t wid, const Def& d) {
    static const bool on_server = path_exists(data_dir() + "\\content\\workshops-on-server");
    if (kind != KILN_WORLD_CLIENT && !(kind == KILN_WORLD_SERVER && on_server)) return;
    if (!wid || !d.menu_workshop || !ws.wr_done.insert(wid).second) return;
    wr_layout();
    if (!WR.ok) return;
    const uintptr_t reg = g_api->singleton(world, KilnStr{"workshop::WorkshopRegistry", 26});
    MapView m;
    if (!reg || !map_count(reg + kWrMap)) {
        ws.wr_done.erase(wid);  // not loaded yet: the next listing tries again
        return;
    }
    if (!wr_view(reg, &m)) {
        if (ws.logged.insert("workshop registry").second)
            LOGW("new content: the %s world's workshop registry (%p) is not as expected: workshops of mods' own get no title", wname(kind),
                 reinterpret_cast<void*>(reg));
        return;
    }
    bool found = false, menu_found = false;
    const int64_t s = map_slot(m, wid, &found);
    const int64_t ms = map_slot(m, d.menu_workshop, &menu_found);
    if (s < 0 || found) return;  // the map is full, or the workshop is the game's
    if (ms < 0 || !menu_found) {
        LOGW("new content: workshop 0x%08x (%s): its menu's workshop 0x%08x is not in the %s world's workshop registry: no title", wid,
             d.station.c_str() + 9, d.menu_workshop, wname(kind));
        return;
    }
    // reserved once at load, never grown: an eighth stays free so that a lookup, which stops at the first clear bit, stays short
    if (static_cast<uint64_t>(m.count) + 1 > m.cap - m.cap / 8) {
        LOGW("new content: workshop 0x%08x (%s): the %s world's workshop registry holds %u of %llu: no title", wid, d.station.c_str() + 9,
             wname(kind), m.count, static_cast<unsigned long long>(m.cap));
        return;
    }
    uint8_t rec[0x100] = {};
    uint8_t g[16];
    if (!rd(reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(ms) * WR.size, rec, WR.size) ||
        !guid_parse(lower(d.station.substr(9)), g))
        return;
    std::memcpy(rec + WR.guid, g, 16);
    std::memcpy(rec + WR.id, &wid, 4);
    rec[WR.npc] = 0;
    rec[WR.journal] = 1;  // the journal's pages are the game's workshops
    std::string named = "its menu's workshop";
    NameRec item{};
    if (!d.station_item.empty() && resolve_item(ws, d.station_item, &item) && item.info) {
        uint8_t tag[16] = {}, zero[16] = {};
        if (rd(item.info + L.i_name, tag, 16) && std::memcmp(tag, zero, 16) != 0) {
            const uint32_t name = fnv1a(tag, 16);
            std::memcpy(rec + WR.name, &name, 4);
            named = d.station_item;
        }
        std::memcpy(rec + WR.item, &item.id, 4);
        std::memcpy(rec + WR.item_ref, item.guid, 16);
    }
    if (!wr_write(reg + kWrMap, m, s, wid, rec, WR.size)) {
        LOGW("new content: workshop 0x%08x: the %s world's workshop registry write faulted", wid, wname(kind));
        return;
    }
    LOGI("new content: workshop 0x%08x (%s) is new in the %s world's workshop registry (%u of %llu), named after %s", wid,
         d.station.c_str() + 9, wname(kind), m.count + 1, static_cast<unsigned long long>(m.cap), named.c_str());
}

bool sync_world_pass(uint32_t kind, uintptr_t world);
// Inserts every definition into `world`'s registries (its thread). Returns true when everything is settled. A required boot mod's
// definition that did not register stops the start afterwards (boot_late_check).
bool sync_world(uint32_t kind, uintptr_t world) {
    const bool settled = sync_world_pass(kind, world);
    boot_late_check();
    return settled;
}

bool sync_world_pass(uint32_t kind, uintptr_t world) {
    if (!N.on || !world || kind >= KILN_WORLD_KINDS || kind == KILN_WORLD_PREDICTION) return false;
    PhaseTimer pt(PH_SYNC);
    KilnSessionInfo si{};
    si.size = sizeof si;
    g_api->session(&si);
    WorldState& ws = g_ws[kind];
    // bound at set-up (early_bind): its session is the one its first step is about to start
    const bool waiting = ws.early && ws.world == world && ws.session == si.sessions[kind] + 1;
    if (!waiting && (ws.world != world || ws.session != si.sessions[kind])) reset_ws(kind, world, si.sessions[kind]);
    const uint64_t version = g_version.load();
    if (ws.done == version) return true;
    if (!layouts()) {
        static bool said = false;
        if (!said) LOGW("new content unavailable: %s", L.why.c_str());
        said = true;
        ws.done = version;
        return true;
    }
    ws.ireg = g_api->singleton(world, KilnStr{"g38_items::ItemRegistry", 23});
    ws.rreg = E.recipes ? g_api->singleton(world, KilnStr{"g38_items::RecipeRegistry", 25}) : 0;
    if (!ws.ireg || !items_loaded(ws.ireg)) return false;
    std::vector<DefPtr> defs;
    {
        std::lock_guard lock(store_mutex());
        defs = g_defs;
    }
    if (defs.empty()) {
        ws.done = version;
        note_registered(kind, world, ws);
        return true;
    }
    // Missing-mod definitions can be the only registry user on a warm start. Resolve their stable references before
    // construction takes the store lock; a recursive caller defers to the next ordinary world-thread sync pass.
    for (const DefPtr& dp : defs) {
        std::string why;
        if (!registry_live_prepare_entry_identities(dp->registry_fields, &why)) return false;
    }
    const bool active = active_world() == world;
    bool settled = true;
    uint32_t added_items = 0, added_recipes = 0, listed = 0, unlisted = 0;
    // ---- items ----
    std::optional<PhaseTimer> items_timer(std::in_place, PH_SYNC_ITEMS);
    for (const DefPtr& dp : defs) {
        Def& d = *dp;
        if (d.kind != KILN_CONTENT_ITEMS) continue;  // an internal definition (the null item) goes into every world's registry
        if (!d.lab_refuse.empty()) {
            fail_once(ws, kind, d, d.lab_refuse);
            continue;
        }
        std::string dependency;
        if (!registry_dependencies_ready(d, ws, &dependency)) { fail_once(ws, kind, d, dependency); continue; }
        uintptr_t clone = 0;
        uint32_t shown_root = 0;
        {
            std::lock_guard lock(store_mutex());
            NameRec base{};
            if (!resolve_item(ws, d.base, &base) || !base.info || base.id == d.id) {
                fail_once(ws, kind, d, "base item " + d.base + " not found");
                continue;
            }
            auto it = d.clones.find(base.info);
            if (it == d.clones.end()) {
                std::string why;
                CloneRec c;
                c.at = build_clone(d, base.info, ws, &c.retry, &c.shown_root, &why);
                if (!c.at) {
                    fail_once(ws, kind, d, why);
                    continue;
                }
                c.problems = d.warnings.size();
                it = d.clones.emplace(base.info, c).first;
                d.error.clear();
                set_alias(d.guid, d.icon_guid);  // the UI's icon texture: the base item's, or "icon"'s
            }
            clone = it->second.at;
            shown_root = it->second.shown_root;
            // before this world's registry can hand it out: from here on only this world's thread writes it (and,
            // claimed by the server world, the server world's thread alone)
            claim_clone(it->second, kind, ws.session);
            d.kitbash_retry = any_retry(d.clones);
        }
        auto had = ws.items.find(d.id);
        if (had != ws.items.end() && had->second == clone) continue;
        build_names(ws);
        if (auto nm = ws.names.find(lower(d.name)); nm != ws.names.end() && nm->second.id != d.id) {
            fail_once(ws, kind, d, "the name " + d.name + " is a game item's");
            continue;
        }
        uint64_t other = 0;
        std::string why;
        // a redefinition swaps the map's value (the old clone stays valid); a foreign item under the id is a collision
        const bool ours = had != ws.items.end();
        int rc = 0;
        bool no_room = false;
        {
            PhaseTimer mt(PH_MAP_PUT);
            rc = map_put(ws.ireg + E.items_map, d.id, clone, ours, &other, &why, &no_room);
        }
        if (rc == 3) {
            char b[96];
            std::snprintf(b, sizeof b, "id 0x%08x is taken by another item (%s)", d.id,
                          read_blob_string(static_cast<uintptr_t>(other) + L.i_dbg).c_str());
            fail_once(ws, kind, d, b);
            continue;
        }
        if (!rc) {
            fail_once(ws, kind, d, why);
            if (!no_room) settled = false;  // a full map stays full: trying again each step only costs time
            continue;
        }
        {
            std::lock_guard store_lock(store_mutex());
            ws.items[d.id] = clone;
            ++g_export_changes;
        }
        // Publish only after the registry accepts the clone (a collision must not affect the foreign item). The root belongs
        // to this clone, so republishing a saved clone after pack rollback restores its root as well as its ItemInfo.
        g_shown_roots.set(d.id, shown_root);
        d.error.clear();
        build_names(ws);
        if (!d.internal) {  // the null item is in no name map and no item list (resolve_item, world_items)
            ws.names[lower(d.name)] = NameRec{d.id, {}, clone};
            std::memcpy(ws.names[lower(d.name)].guid, d.guid, 16);
            if (ws.all_gen == ws.names_gen++) {  // world_items() stays current: the new item at its end
                ws.all.push_back(clone);
                ws.all_gen = ws.names_gen;
            }
        }
        if (active && !d.internal) add_kc_entry(KILN_CONTENT_ITEMS, d, clone);
        ++added_items;
        LOGI("new content: item %s (0x%08x, %s) %s the %s world's registry (clone of %s at %p)", d.name.c_str(), d.id,
             d.guid_s.c_str(), rc == 4 ? "replaced in" : "added to", wname(kind), d.base.c_str(), reinterpret_cast<void*>(clone));
    }
    items_timer.reset();
    if (kind == g_early_kind) {
        unknown_enable(ws);  // the registry is complete: from here a miss is an unknown id
        if (added_items) g_prepare_wanted.store(true, std::memory_order_relaxed);  // the client world's registry got items: some ids are no longer lacking
    }
    // ---- recipes ----
    std::optional<PhaseTimer> recipes_timer(std::in_place, PH_SYNC_RECIPES);
    if (!ws.rreg || !recipes_loaded(ws.rreg)) {
        for (const DefPtr& dp : defs)
            if (dp->kind == KILN_CONTENT_RECIPES) settled = false;
    } else {
        for (const DefPtr& dp : defs) {
            Def& d = *dp;
            if (d.kind != KILN_CONTENT_RECIPES) continue;
            if (!d.lab_refuse.empty()) {
                fail_once(ws, kind, d, d.lab_refuse);
                continue;
            }
            std::string dependency;
            if (!registry_dependencies_ready(d, ws, &dependency)) { fail_once(ws, kind, d, dependency); continue; }
            uintptr_t info = 0;
            {
                std::lock_guard lock(store_mutex());
                if (d.info && d.info_version == d.version) info = d.info;
                else {
                    std::string why;
                    info = build_recipe(d, ws, &why);
                    if (!info) {
                        fail_once(ws, kind, d, why);
                        continue;
                    }
                    d.info = info, d.info_version = d.version, d.error.clear();
                }
            }
            uint32_t wid = 0;
            rdv(info + L.r_wid, wid);
            auto had = ws.recipes.find(d.id);
            if (had == ws.recipes.end() || had->second != info) {
                uint64_t other = 0;
                std::string why;
                int rc = 0;
                {
                    PhaseTimer mt(PH_MAP_PUT);
                    rc = map_put(ws.rreg + E.recipes_map, d.id, info, had != ws.recipes.end(), &other, &why);
                }
                if (rc == 3) {
                    char b[96];
                    std::snprintf(b, sizeof b, "id 0x%08x is taken by recipe %s", d.id,
                                  read_blob_string(static_cast<uintptr_t>(other) + L.r_dbg).c_str());
                    fail_once(ws, kind, d, b);
                    continue;
                }
                if (!rc) {
                    fail_once(ws, kind, d, why);
                    continue;
                }
                std::lock_guard store_lock(store_mutex());
                std::lock_guard lock(g_ui_mu);
                ws.recipes[d.id] = info;
                ++g_export_changes;
                d.error.clear();
                if (active) add_kc_entry(KILN_CONTENT_RECIPES, d, info);
                record_recipe(d);
                ++added_recipes;
            }
            // the workshop list: listed while the definition's owner is there
            auto lit = ws.listed.find(d.id);
            const bool want = !d.orphan; // registry visibility owns list layers; never mutate its compacted view here
            if (lit != ws.listed.end() && (!want || lit->second != info || ws.recipe_ws[d.id] != wid)) {
                if (const uintptr_t arr = ws_array(ws.rreg, ws.recipe_ws[d.id])) ws_swap(arr, lit->second, 0);
                std::lock_guard lock(g_ui_mu);
                ws.listed.erase(lit);
                ++unlisted;
            }
            if (want && !ws.listed.count(d.id)) {
                std::string why;
                uintptr_t arr = ws_array(ws.rreg, wid);
                if (!arr && d.station.rfind("workshop:", 0) == 0) {
                    arr = ws_create(ws.rreg, wid, &why);
                    if (!arr) {
                        fail_once(ws, kind, d, why);
                        continue;
                    }
                    LOGI("new content: workshop 0x%08x (%s) is new in the %s world's recipe registry", wid, d.station.c_str() + 9, wname(kind));
                }
                if (!arr) {
                    char b[64];
                    std::snprintf(b, sizeof b, "workshop 0x%08x has no recipe list", wid);
                    fail_once(ws, kind, d, b);
                    continue;
                }
                if (d.station.rfind("workshop:", 0) == 0) wr_add(ws, kind, world, wid, d);
                bool added = false;
                {
                    PhaseTimer wt(PH_WS_ADD);
                    added = ws_add(arr, info, &why);
                }
                if (!added) {
                    fail_once(ws, kind, d, why);
                    continue;
                }
                std::lock_guard lock(g_ui_mu);
                ws.listed[d.id] = info;
                ws.recipe_ws[d.id] = wid;
                ++listed;
            }
        }
    }
    recipes_timer.reset();
    // an item that opted out and that a new recipe makes: its warnings
    {
        PhaseTimer ct(PH_CRAFTED);
        std::lock_guard lock(store_mutex());
        for (const DefPtr& r : defs) {
            if (r->kind != KILN_CONTENT_RECIPES || r->orphan) continue;
            for (const StackSpec& o : r->outputs) {
                NameRec out{};
                if (o.item.empty() || !resolve_item(ws, o.item, &out)) continue;
                if (const auto* made = g_index.with_id(KILN_CONTENT_ITEMS, out.id))
                    for (const DefPtr& i : *made) note_crafted(*i, r->name);
            }
        }
    }
    if (kind == KILN_WORLD_SERVER && added_items + listed + unlisted + added_recipes >= 0) {
        loot_sync(ws, world);  // random loot of new items (server world only)
        drops_sync();          // drop tables seen so far
    }
    if (kind == KILN_WORLD_CLIENT) {
        // new hair styles and beards in the barber's lists (barber.cpp): each new item that starts from a listed style
        std::vector<BarberItem> barber;
        for (const DefPtr& dp : defs)
            if (dp->kind == KILN_CONTENT_ITEMS && !dp->internal && !dp->placeholder) {
                BarberItem b{};
                std::memcpy(b.guid, dp->guid, 16);
                std::memcpy(b.base, dp->base_guid, 16);
                std::memcpy(b.icon, dp->icon_guid, 16);
                barber.push_back(b);
            }
        barber_sync(barber);
    }
    if ((listed || unlisted) && kind == KILN_WORLD_CLIENT && N.ui_refresh) {
        // the crafting UI rebuilds its recipe lists only when the player's knowledge changes: make it rebuild now
        if (const uintptr_t ui = g_api->singleton(world, KilnStr{"G38UiPlayData", 13})) set_u32(ui + N.ui_version, 0xFFFFFFFFu);
    }
    if (added_items || added_recipes || listed || unlisted)
        LOGI("new content: %s world: %u item(s), %u recipe(s) added, %u recipe(s) listed at their station, %u taken off "
             "(definition version %llu)",
             wname(kind), added_items, added_recipes, listed, unlisted, static_cast<unsigned long long>(version));
    if (settled) {
        ws.done = version;
        note_registered(kind, world, ws);
    }
    return settled;
}

// ============================================================================================= distribution ====
// Random loot (docs/re/content.md 8.4): every roll builds its candidate list from LootableItemsResource.items, read
// through LootItems (lootRegistry +data -> +items); a candidate needs non-empty label groups that match the
// container's tags, a rarity, and LootFind(itemId) for its stack sizes. A new item with "loot" gets a copy of its
// `like` item's LootableItemInfo (labels, rarities, shufflebag type: it drops where that item drops), inserted into
// the loot map, and the getter hook appends those copies to the array it returns. Server world only (the client
// never rolls; a hosting client's server world does).
struct LootLayout {
    bool ok = false, tried = false;
    Schema schema;
    std::vector<uint32_t> relocs;
    uint32_t size = 36, id = 0;
} LL;

bool loot_layout() {
    if (LL.tried) return LL.ok;
    LL.tried = true;
    std::string err;
    if (!build_schema("keen::LootableItemInfo", {"itemId"}, &LL.schema, &err) ||
        !self_relative_fields("keen::LootableItemInfo", &LL.relocs, &err)) {
        LOGW("new content: no random loot for new items: %s", err.c_str());
        return false;
    }
    LL.size = LL.schema.size;
    bool ok = true;
    LL.id = special_of(LL.schema, "itemId", &ok);
    LL.ok = ok && LL.size >= 16 && LL.size <= 256;
    return LL.ok;
}

std::mutex g_loot_mu;
std::vector<uintptr_t> g_loot_extra;  // the entries the getter appends (server world), in definition order
uintptr_t g_loot_reg = 0;             // the loot registry they belong to
uint64_t g_loot_gen = 0;              // +1 per change of g_loot_extra

void loot_world_reset() {
    std::lock_guard lock(g_loot_mu);
    g_loot_extra.clear();
    g_loot_reg = 0;
    ++g_loot_gen;
}

uintptr_t loot_registry(uintptr_t world) {
    if (!E.loot) return 0;
    const uintptr_t lg = g_api->singleton(world, KilnStr{"g38_loot::LootGenerationSystem", 30});
    uintptr_t lreg = 0;
    if (!lg || !rdv(lg + E.lootgen_lootreg, lreg) || !lreg) return 0;
    uintptr_t res = 0;
    return rdv(lreg + N.lootreg_data, res) && res ? lreg : 0;  // the LootableItemsResource is in
}

// Builds / inserts the loot entry of every definition with "loot" (server world thread). Returns how many are in.
uint32_t loot_sync(WorldState& ws, uintptr_t world) {
    if (!N.loot || !loot_layout()) return 0;
    PhaseTimer pt(PH_LOOT);
    const uintptr_t lreg = loot_registry(world);
    if (!lreg) return 0;
    std::vector<DefPtr> defs;
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (d->kind == KILN_CONTENT_ITEMS && d->distribution.contains("loot") && !d->placeholder && ws.items.count(d->id))
                defs.push_back(d);
    }
    std::vector<uintptr_t> extra;
    for (const DefPtr& dp : defs) {
        Def& d = *dp;
        const json& lj = d.distribution["loot"];
        if (lj.is_boolean() && !lj.get<bool>()) continue;
        if (d.orphan) continue;  // its mod is gone: no new drops (saved stacks stay valid)
        if (!d.loot_entry || d.loot_version != d.version) {
            const std::string like = lj.is_object() && lj.contains("like") && lj["like"].is_string() ? lj["like"].get<std::string>() : d.base;
            NameRec li{};
            uintptr_t src = 0;
            if (resolve_item(ws, like, &li)) src = static_cast<uintptr_t>(map_get(lreg + E.lootreg_map, li.id));
            if (!src) {
                fail_once(ws, KILN_WORLD_SERVER, d, "loot: " + like + " has no random-loot entry (choose \"like\": an item that drops)");
                continue;
            }
            auto* p = static_cast<uint8_t*>(near_alloc(src, LL.size));
            if (!p || !rd(src, p, LL.size)) continue;
            bool ok = true;
            for (uint32_t o : LL.relocs) ok = ok && rebase(p, src, o);
            if (!ok) continue;
            std::memcpy(p + LL.id, &d.id, 4);
            json f = lj.is_object() && lj.contains("fields") && lj["fields"].is_object() ? lj["fields"] : json::object();
            if (lj.is_object())
                for (const char* k : {"stackSizeMin", "stackSizeMax", "stackSizeMaxScaled"})
                    if (lj.contains(k)) f[k] = lj[k];
            std::string why;
            if (!apply_fields(LL.schema, f, p, d.name.c_str(), &why)) {
                fail_once(ws, KILN_WORLD_SERVER, d, "loot: " + why);
                continue;
            }
            d.loot_entry = reinterpret_cast<uintptr_t>(p);
            d.loot_version = d.version;
        }
        uint64_t other = 0;
        std::string why;
        const int rc = map_put(lreg + E.lootreg_map, d.id, d.loot_entry, true, &other, &why);
        if (!rc) {
            fail_once(ws, KILN_WORLD_SERVER, d, "loot: " + why);
            continue;
        }
        if (rc == 1 || rc == 4) {
            LOGI("new content: item %s drops as random loot like %s", d.name.c_str(),
                 (lj.is_object() && lj.contains("like") ? lj["like"].get<std::string>() : d.base).c_str());
            if (active_world() == world) {
                std::lock_guard lock(store_mutex());
                Registry& R = reg(KILN_CONTENT_LOOT);
                if (!R.entries.empty() && !R.get(d.id)) {
                    Entry e;
                    e.id = d.id, e.name = d.name, e.addr = d.loot_entry;
                    std::memcpy(e.guid, d.guid, 16);
                    R.add(std::move(e));
                }
            }
        }
        extra.push_back(d.loot_entry);
    }
    std::lock_guard lock(g_loot_mu);
    if (extra != g_loot_extra || g_loot_reg != lreg) {
        g_loot_extra = extra;
        g_loot_reg = lreg;
        ++g_loot_gen;
    }
    return static_cast<uint32_t>(extra.size());
}

// LootItems(out, lootRegistry) -> {data, count}: the resource's array plus the new items' entries (an immutable copy,
// each entry's label BlobArrays rebased; rebuilt when the source or the set changes, old copies never freed). Job threads.
struct LootSpan {
    uintptr_t data;
    uint64_t count;
};
kiln::RawHook g_lootitems_hook;
struct LootCache {
    uintptr_t src = 0;
    uint64_t count = 0, gen = ~0ull;
    uintptr_t ext = 0;
    uint64_t ext_count = 0;
    uint64_t visibility = 0;
} g_loot_cache;

std::atomic<uint64_t> g_loot_calls{0}, g_loot_extended{0};  // rolls that read the candidates / got the new items

LootSpan* __fastcall hk_lootitems(LootSpan* out, uintptr_t lreg) {
    LootSpan* r = g_lootitems_hook.call<LootSpan*>(out, lreg);
    g_loot_calls.fetch_add(1, std::memory_order_relaxed);
    if (!r || !r->data || !r->count || !LL.ok) return r;
    std::lock_guard lock(g_loot_mu);
    const auto visibility = g_visibility.load();
    const std::vector<uintptr_t> extra = lreg == g_loot_reg ? g_loot_extra : std::vector<uintptr_t>{};
    if (extra.empty() && visibility->loot.empty()) return r;
    g_loot_extended.fetch_add(1, std::memory_order_relaxed);
    LootCache& c = g_loot_cache;
    if (c.src != r->data || c.count != r->count || c.gen != g_loot_gen || c.visibility != visibility->generation || (!c.ext && c.ext_count)) {
        std::string why;
        const auto filtered = registry::filter_array(r->data, r->count, LL.size, LL.id, extra, LL.relocs, visibility->loot, filter_io(), &why);
        if (!filtered) {
            static bool said = false;
            if (!said) LOGW("registry: random loot view refused: %s; returning no candidates", why.c_str());
            said = true; r->data = 0; r->count = 0; return r;
        }
        c = LootCache{r->data, r->count, g_loot_gen, filtered->data, filtered->count, visibility->generation};
        LOGI("new content: random loot rolls see %zu item(s) after registry visibility", filtered->count);
    }
    r->data = c.ext;
    r->count = c.ext_count;
    return r;
}

// Drop tables (DefaultInventoryResource, docs/re/content.md 8.4): the stack applier resolves `item` by id, so a new
// stack needs only the new id. "drops": [{table: GUID | glob | "like:<item>", countMin, countMax, chance, weight}]: a
// table (its root group), or every group that drops <item>. A plain group gets one more child group holding the new
// stacks (each rolls its own chance; the group's own stacks are untouched, so drop rules keep working on them); a
// selector group (one stack picked by weight) gets its stack list copied with the new stacks appended (at most 64
// entries, the game's limit). The header is a layer of kiln.content's own owner (rebuilt when definitions change).
// G6b (drop-stack add, registry_entries.h): the drops registry's appended stacks go in the table's root group the same way, after
// the game's elements and the new items' stacks, inert (no count, chance or weight; the registry's layers give their values). Each
// list this extends is recorded for the walk (drop_walk.h: the game's stacks keep their places, Kiln's come after them).
struct DropAdd {
    uint32_t id;
    uint8_t guid[16];
    std::string table;  // selector
    uint32_t cmin, cmax;
    float chance, weight;
    bool registry = false;  // G6b: one of the drops registry's appended stacks
};
std::map<uint32_t, DropAppendState> g_reg_drops;  // G6b: table id -> what its registry appends got (under store_mutex)
struct GroupLayout {
    bool ok = false, tried = false;
    uint32_t selector = 0, stacks = 4, groups = 0xC, size = 36, stack_size = 40, s_ref = 0;
    std::vector<uint32_t> relocs;
} GL;

bool group_layout() {
    if (GL.tried) return GL.ok;
    GL.tried = true;
    const int64_t sel = field_offset("keen::ecs::DefaultInventoryGroupResource", "isSelector");
    const int64_t ref = field_offset("keen::ecs::ItemStackInfoResource", "itemRef");
    std::string err;
    std::vector<uint32_t> srel;
    if (sel < 0 || ref < 0 || !self_relative_fields("keen::ecs::DefaultInventoryGroupResource", &GL.relocs, &err) ||
        !self_relative_fields("keen::ecs::ItemStackInfoResource", &srel, &err) || !srel.empty()) {
        LOGW("new content: no drop-table entries for new items (%s)", err.empty() ? "layout" : err.c_str());
        return false;
    }
    GL.selector = static_cast<uint32_t>(sel), GL.s_ref = static_cast<uint32_t>(ref);
    GL.stacks = DL.group_stacks, GL.groups = DL.group_groups, GL.size = DL.group_size, GL.stack_size = DL.stack_size;
    GL.ok = GL.size >= 16 && GL.stack_size >= 0x24;
    return GL.ok;
}

bool glob_match(const char* p, const char* s) {
    const char *star = nullptr, *ss = nullptr;
    auto lo = [](char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; };
    while (*s) {
        if (*p == '*') star = p++, ss = s;
        else if (*p == '?' || (*p && lo(*p) == lo(*s))) ++p, ++s;
        else if (star) p = star + 1, s = ++ss;
        else return false;
    }
    while (*p == '*') ++p;
    return *p == 0;
}

std::vector<DropAdd> drop_adds() {
    std::vector<DropAdd> out;
    std::lock_guard lock(store_mutex());
    for (const DefPtr& d : g_defs) {
        if (d->kind != KILN_CONTENT_ITEMS || d->orphan || d->placeholder || !d->distribution.contains("drops")) continue;
        if (!g_ws[KILN_WORLD_SERVER].items.count(d->id)) continue;
        for (const json& x : d->distribution["drops"]) {
            if (!x.is_object() || !x.contains("table") || !x["table"].is_string()) continue;
            DropAdd a{};
            a.id = d->id;
            std::memcpy(a.guid, d->guid, 16);
            a.table = x["table"].get<std::string>();
            a.cmin = static_cast<uint32_t>(std::clamp<int64_t>(x.value("countMin", int64_t(1)), 1, 100000));
            a.cmax = static_cast<uint32_t>(std::clamp<int64_t>(x.value("countMax", int64_t(a.cmin)), a.cmin, 100000));
            a.chance = static_cast<float>(std::clamp(x.value("chance", 1.0), 0.0, 1.0));
            a.weight = static_cast<float>(std::max(0.0, x.value("weight", 1.0)));
            out.push_back(a);
        }
    }
    return out;
}

struct GroupRef {
    uintptr_t addr;
    uint32_t depth;
};
void walk_groups(uintptr_t g, uint32_t depth, std::vector<GroupRef>* out) {
    if (depth > 8 || out->size() > 1024) return;
    out->push_back(GroupRef{g, depth});
    const BlobRef gr = blob_at(g + GL.groups);
    for (uint32_t i = 0; i < gr.count && i < 256; ++i) walk_groups(gr.data + i * static_cast<uintptr_t>(GL.size), depth + 1, out);
}

std::map<uintptr_t, uint64_t> g_drop_done;  // group header -> signature of what was added (under store_mutex)

// G6b: the drops registry's appends to this table now (registry_live.cpp), as inert stacks of the table's root group
std::vector<DropAppendItem> registry_appends(const Entry& table) {
    std::vector<DropAppendItem> items;
    if (registry_live_drop_appends && !registry_live_drop_appends(table, &items)) items.clear();
    return items;
}
void registry_drops_state(const Entry& table, uint64_t sig, bool ok, const std::string& why, std::vector<uintptr_t> stacks) {
    std::vector<uintptr_t> gone;
    if (auto it = g_reg_drops.find(table.id); it != g_reg_drops.end()) gone = it->second.stacks;
    if (!sig) {
        g_reg_drops.erase(table.id);
        drop_registry_stacks(gone, {});
        return;
    }
    if (!ok) LOGW("new content: drop table %s: the registry's %s not made: %s", table.name.c_str(), "appended stacks were", why.c_str());
    drop_registry_stacks(gone, stacks);
    g_reg_drops[table.id] = DropAppendState{sig, ok, why, std::move(stacks)};
}

uint32_t drops_for_table(const Entry& table, const std::vector<DropAdd>& adds) {
    const std::vector<DropAppendItem> reg_items = registry_appends(table);
    const uint64_t reg_sig = drop_appends_sig(reg_items);
    if (!group_layout()) {
        if (reg_sig) registry_drops_state(table, reg_sig, false, "this game build's drop groups are not known to Kiln", {});
        return 0;
    }
    std::vector<DropAdd> reg_adds;
    for (const DropAppendItem& x : reg_items) {
        DropAdd a{};  // no count, chance or weight: the registry's layers give them
        a.id = x.item;
        std::memcpy(a.guid, x.guid, 16);
        a.registry = true;
        reg_adds.push_back(a);
    }
    bool reg_done = false;  // the root group's list was built (or found built) with the registry's appends, or refused
    bool reg_left_out = false;  // review-gate-g6b: refused before the root's list was built (past 64 entries): what follows is not theirs
    auto reg_state = [&](bool ok, const std::string& why, std::vector<uintptr_t> stacks) {
        if (!reg_sig || reg_left_out) return;
        reg_done = true;
        registry_drops_state(table, reg_sig, ok, why, std::move(stacks));
    };
    std::vector<GroupRef> groups;
    walk_groups(table.addr, 0, &groups);
    // the original groups only: a group we added has no table GUID match and holds only new ids
    std::map<uintptr_t, std::vector<const DropAdd*>> want;
    for (const DropAdd& a : adds) {
        if (a.table.rfind("like:", 0) == 0) {
            const Entry* like = reg(KILN_CONTENT_ITEMS).lookup(a.table.substr(5));
            if (!like) continue;
            for (const GroupRef& g : groups) {
                const BlobRef st = blob_at(g.addr + GL.stacks);
                for (uint32_t i = 0; i < st.count && i < 1024; ++i) {
                    uint32_t item = 0;
                    if (rdv(st.data + i * static_cast<uintptr_t>(GL.stack_size) + DL.s_item, item) && item == like->id) {
                        want[g.addr].push_back(&a);
                        break;
                    }
                }
            }
        } else if (glob_match(lower(a.table).c_str(), table.name.c_str())) {
            want[table.addr].push_back(&a);
        }
    }
    for (const DropAdd& a : reg_adds) want[table.addr].push_back(&a);  // G6b: last, in the order the registry appends them
    // review-gate-g6b: the registry's appends that would take a selector root past the game's 64 entries are refused alone; the new
    // items' stacks an older mod's "drops" puts there are made as they are without them (an old mod keeps its numbers, decision 5)
    if (uint8_t root_sel = 0; !reg_adds.empty() && rdv(table.addr + GL.selector, root_sel) && root_sel) {
        std::vector<const DropAdd*>& list = want[table.addr];
        uint8_t ob[8];
        uint32_t ocnt = 0;
        if (store_original(table.addr + GL.stacks, 8, ob) || rd(table.addr + GL.stacks, ob, 8)) {
            int32_t ooff = 0;
            std::memcpy(&ooff, ob, 4), std::memcpy(&ocnt, ob + 4, 4);
            if (!ooff) ocnt = 0;
        }
        const size_t now = ocnt + blob_at(table.addr + GL.groups).count + (list.size() - reg_adds.size());
        if (now + reg_adds.size() > 64 && now <= 64) {
            reg_state(false, "the table picks one of its entries and holds at most 64 (" + std::to_string(now) + " now, " +
                                 std::to_string(reg_adds.size()) + " more asked for)", {});
            list.resize(list.size() - reg_adds.size());
            if (list.empty()) want.erase(table.addr);  // the root's list as without the registry (an earlier one comes off below)
            reg_left_out = true;
        }
    }
    // review-gate-g6b: parents before their child groups. A plain group gets its child groups copied (one more child group holds
    // the new stacks), and the game reads the copies after this: the jobs of those child groups (new items' stacks "like:" an item)
    // move onto the copies, which take the game's own headers (before G6b they stayed on the groups the game no longer reads, and
    // a registry append to a plain root made that happen to every such table)
    std::map<uintptr_t, uint32_t> depth_of;
    for (const GroupRef& g : groups) depth_of.emplace(g.addr, g.depth);
    auto depth = [&](uintptr_t a) {
        const auto it = depth_of.find(a);
        return it == depth_of.end() ? 0u : it->second;
    };
    std::vector<std::pair<uintptr_t, std::vector<const DropAdd*>>> jobs(want.begin(), want.end());
    std::stable_sort(jobs.begin(), jobs.end(), [&](const auto& x, const auto& y) { return depth(x.first) < depth(y.first); });
    std::map<uintptr_t, uintptr_t> moved;  // a child group as walked (or as the game has it) -> its copy made now
    // a plain group whose child groups Kiln copied before and that has no job now gets the game's list back (below): its child
    // groups' jobs go back onto the game's groups
    for (const GroupRef& g : groups) {
        const uintptr_t h = g.addr + GL.groups;
        uint8_t ob[8];
        if (!g_drop_done.count(h) || want.count(g.addr) || !store_original(h, 8, ob)) continue;
        int32_t ooff = 0;
        uint32_t ocnt = 0;
        std::memcpy(&ooff, ob, 4), std::memcpy(&ocnt, ob + 4, 4);
        const uintptr_t odata = ooff && ocnt ? h + static_cast<intptr_t>(ooff) : 0;
        const BlobRef cur = blob_at(h);
        for (uint32_t i = 0; odata && cur.data && i < ocnt && i < cur.count; ++i)
            moved[cur.data + i * static_cast<uintptr_t>(GL.size)] = odata + i * static_cast<uintptr_t>(GL.size);
    }
    uint32_t n = 0;
    for (auto& job : jobs) {
        if (const auto m = moved.find(job.first); m != moved.end()) job.first = m->second;
        const uintptr_t gaddr = job.first;
        const std::vector<const DropAdd*>& list = job.second;
        const bool root = gaddr == table.addr;
        uint8_t sel = 0;
        rdv(gaddr + GL.selector, sel);
        uint64_t sig = 1469598103934665603ull;
        for (const DropAdd* a : list)
            sig = (sig ^ a->id ^ (uint64_t(a->cmin) << 32) ^ a->cmax ^ uint64_t(a->chance * 1e6) ^ (uint64_t(a->weight * 1e3) << 20) ^
                   (a->registry ? 0x5bd1e9955bd1e995ull : 0)) * 1099511628211ull;
        const uintptr_t header = gaddr + (sel ? GL.stacks : GL.groups);
        if (g_drop_done.count(header) && g_drop_done[header] == sig) {
            n += static_cast<uint32_t>(list.size());
            if (root && reg_sig) reg_done = true;  // built before as asked: its state stays
            continue;
        }
        // the list as the game has it (the original header if we changed it before)
        uint8_t hb[8];
        if (!store_original(header, 8, hb) && !rd(header, hb, 8)) {
            if (root) reg_state(false, "the table's root group is not readable", {});
            continue;
        }
        int32_t off = 0;
        uint32_t cnt = 0;
        std::memcpy(&off, hb, 4);
        std::memcpy(&cnt, hb + 4, 4);
        const uintptr_t odata = off && cnt ? header + static_cast<intptr_t>(off) : 0;
        if (!odata) cnt = 0;
        auto stack_bytes = [&](const DropAdd& a, uint8_t* p) {
            std::memset(p, 0, GL.stack_size);
            std::memcpy(p + GL.s_ref, a.guid, 16);
            std::memcpy(p + DL.s_item, &a.id, 4);
            std::memcpy(p + DL.s_min, &a.cmin, 4);
            std::memcpy(p + DL.s_max, &a.cmax, 4);
            std::memcpy(p + DL.s_chance, &a.chance, 4);
            std::memcpy(p + DL.s_weight, &a.weight, 4);
        };
        uintptr_t ndata = 0;
        uint32_t ncount = 0;
        std::vector<std::pair<uintptr_t, uintptr_t>> moves;  // the child groups this list copies, once it is in place
        if (sel) {  // selector: the stacks copied (from the game's bytes) + the new ones
            const BlobRef og = blob_at(gaddr + GL.groups);
            if (cnt + list.size() + og.count > 64) {
                LOGW("new content: drop table %s: a selector group holds at most 64 entries; %zu new stack(s) left out",
                     table.name.c_str(), list.size());
                if (root) reg_state(false, "the table picks one of its entries and holds at most 64 (" + std::to_string(cnt + og.count) +
                                               " now, " + std::to_string(list.size()) + " more asked for)", {});
                continue;
            }
            ncount = cnt + static_cast<uint32_t>(list.size());
            auto* p = static_cast<uint8_t*>(near_alloc(header, ncount * size_t(GL.stack_size)));
            if (!p) {
                if (root) reg_state(false, "no memory near the table for its new stacks", {});
                continue;
            }
            for (uint32_t i = 0; i < cnt; ++i) {
                const uintptr_t sa = odata + i * static_cast<uintptr_t>(GL.stack_size);
                rd(sa, p + i * GL.stack_size, GL.stack_size);
                // the game's own values, not the drop rules' (the rules are applied again to the copy), nor a replayed package's
                // stand-in (J3c's open point, G6): that follows the copy as a layer below, so its withdrawal takes it off the copy too
                for (uint32_t fo : {DL.s_min, DL.s_max, DL.s_chance, DL.s_weight}) store_game_original(sa + fo, 4, p + i * GL.stack_size + fo);
            }
            for (size_t i = 0; i < list.size(); ++i) stack_bytes(*list[i], p + (cnt + i) * GL.stack_size);
            ndata = reinterpret_cast<uintptr_t>(p);
            for (uint32_t i = 0; i < cnt; ++i)
                for (uint32_t fo : {DL.s_min, DL.s_max, DL.s_chance, DL.s_weight})
                    store_follow_stand_ins(odata + i * static_cast<uintptr_t>(GL.stack_size) + fo, ndata + i * static_cast<uintptr_t>(GL.stack_size) + fo, 4);
        } else {  // plain group: its child groups copied (headers rebased) + one group with the new stacks
            ncount = cnt + 1;
            const size_t gbytes = ncount * size_t(GL.size), sbytes = list.size() * size_t(GL.stack_size);
            auto* p = static_cast<uint8_t*>(near_alloc(header, gbytes + sbytes));
            if (!p) {
                if (root) reg_state(false, "no memory near the table for its new stacks", {});
                continue;
            }
            std::memset(p, 0, gbytes + sbytes);
            bool ok = true;
            const BlobRef walked = blob_at(header);  // the child groups as the walk found them (an earlier copy, or the game's)
            for (uint32_t i = 0; i < cnt && ok; ++i) {
                const uintptr_t ga = odata + i * static_cast<uintptr_t>(GL.size);
                ok = rd(ga, p + i * GL.size, GL.size);
                // review-gate-g6b: a header Kiln extended there before gets the game's bytes (its job moves onto the copy)
                for (uint32_t o : GL.relocs)
                    if (uint8_t orig[8]; store_original(ga + o, 8, orig)) std::memcpy(p + i * GL.size + o, orig, 8);
                for (uint32_t o : GL.relocs) ok = ok && rebase(p + i * GL.size, ga, o);
                const uintptr_t copy = reinterpret_cast<uintptr_t>(p) + i * static_cast<uintptr_t>(GL.size);
                moves.emplace_back(ga, copy);
                if (walked.data && i < walked.count) moves.emplace_back(walked.data + i * static_cast<uintptr_t>(GL.size), copy);
            }
            if (!ok) {
                if (root) reg_state(false, "the table's groups are not readable", {});
                continue;
            }
            uint8_t* ng = p + cnt * GL.size;  // isSelector 0, no child groups, no labels
            uint8_t* ns = p + gbytes;
            for (size_t i = 0; i < list.size(); ++i) stack_bytes(*list[i], ns + i * GL.stack_size);
            set_blob(ng, GL.stacks, ns, static_cast<uint32_t>(list.size()));
            ndata = reinterpret_cast<uintptr_t>(p);
        }
        const int64_t rel = static_cast<int64_t>(ndata) - static_cast<int64_t>(header);
        if (rel < INT32_MIN || rel > INT32_MAX) {
            if (root) reg_state(false, "no memory near the table for its new stacks", {});
            continue;
        }
        uint8_t nb[8];
        const int32_t o32 = static_cast<int32_t>(rel);
        std::memcpy(nb, &o32, 4);
        std::memcpy(nb + 4, &ncount, 4);
        if (!store_put(g_owner, next_code_seq(), KILN_CONTENT_DROPS, table.id, -1, kSubBlob, header, 8, nb, "new content: drops")) {
            if (root) reg_state(false, "the table's stack list is not writable", {});
            continue;
        }
        g_drop_done[header] = sig;
        drop_extended_set(header, cnt);  // G6b: the game's elements first, for the walk
        for (const auto& [from, to] : moves) moved[from] = to;
        if (root && reg_sig && !reg_left_out) {  // where the registry's appended stacks are: the list's last ones
            std::vector<uintptr_t> at;
            const size_t first = list.size() - reg_adds.size();
            for (size_t i = first; i < list.size(); ++i)
                at.push_back(sel ? ndata + (cnt + i) * static_cast<uintptr_t>(GL.stack_size)
                                 : ndata + ncount * static_cast<uintptr_t>(GL.size) + i * static_cast<uintptr_t>(GL.stack_size));
            reg_state(true, "", std::move(at));
        }
        n += static_cast<uint32_t>(list.size());
        LOGI("new content: drop table %s: %zu new stack(s) in a %s group (depth %u)", table.name.c_str(), list.size(),
             sel ? "selector" : "plain", 0u);
    }
    // groups that had additions and no longer do (or whose additions moved onto a copy): the original header back
    std::set<uintptr_t> built;
    for (const auto& job : jobs) built.insert(job.first);
    for (auto it = g_drop_done.begin(); it != g_drop_done.end();) {
        bool mine = false;
        for (const GroupRef& g : groups) mine = mine || it->first == g.addr + GL.stacks || it->first == g.addr + GL.groups;
        const bool still = mine && (built.count(it->first - GL.stacks) || built.count(it->first - GL.groups));
        if (mine && !still) {
            store_drop(g_owner, it->first);
            drop_extended_clear(it->first);
            it = g_drop_done.erase(it);
        } else {
            ++it;
        }
    }
    if (reg_sig && !reg_done) reg_state(false, "the table's root group is not readable", {});
    if (!reg_sig) registry_drops_state(table, 0, true, "", {});  // nothing appended (any more)
    return n;
}

}  // namespace

// content.cpp's DefaultInventoryAcquire hook (job thread, store_mutex held): a table seen for the first time.
void nc_drops_table(const Entry& table) {
    if (!N.on) return;
    const std::vector<DropAdd> adds = drop_adds();
    if (adds.empty() && g_drop_done.empty() && registry_appends(table).empty()) return;
    if (drops_for_table(table, adds)) {
        std::string err;
        store_flush(&err);          // the new headers in memory first: the rules walk the live tree
        drops_apply_rules(table);   // so the new stacks (and selector copies) get the drop rules too
    }
}

namespace {

// After definitions change (server world thread): every table seen so far.
uint64_t g_drops_version = 0;
void drops_sync() {
    const uint64_t v = g_version.load();
    if (v == g_drops_version) return;
    PhaseTimer pt(PH_DROPS);
    g_drops_version = v;
    const std::vector<DropAdd> adds = drop_adds();
    std::lock_guard lock(store_mutex());
    if (adds.empty() && g_drop_done.empty()) return;
    const Registry& D = reg(KILN_CONTENT_DROPS);
    uint32_t n = 0;
    for (const Entry& t : D.entries) {
        const uint32_t k = drops_for_table(t, adds);
        if (k) {
            std::string ferr;
            store_flush(&ferr);
            drops_apply_rules(t);
        }
        n += k;
    }
    std::string err;
    store_flush(&err);
    if (!err.empty()) LOGW("new content: drops: %s", err.c_str());
}

void drops_world_reset() {
    std::lock_guard lock(store_mutex());
    g_drop_done.clear();
    g_reg_drops.clear();
    drop_extended_reset();
    g_drops_version = 0;
}

// G6b (registry_entries.h): what the drops registry's appends to a table got, and the table built again with them now
bool drop_appends_state(uint32_t table, DropAppendState* out) {
    std::lock_guard lock(store_mutex());
    const auto it = g_reg_drops.find(table);
    if (it == g_reg_drops.end()) return false;
    *out = it->second;
    return true;
}
void drop_appends_rebuild(const Entry& table) {
    std::lock_guard lock(store_mutex());
    if (!N.on) {
        const uint64_t sig = drop_appends_sig(registry_appends(table));
        if (sig) registry_drops_state(table, sig, false, "new content is not available on this game build", {});
        return;
    }
    drops_for_table(table, drop_adds());
    std::string err;
    store_flush(&err);         // the new list in memory first: the old rules walk the live tree
    drops_apply_rules(table);  // the old rules on its copies, and the registry's layers over the stacks the game reads now
    if (!err.empty()) LOGW("new content: drops: %s", err.c_str());
}
[[maybe_unused]] const bool g_drop_appends_hooked = (nc_drop_appends = &drop_appends_state, nc_drop_appends_refresh = &drop_appends_rebuild, true);

// ============================================================================================= owners ==========
void KILN_CALL noop(void*) {}

void probe_owners(uint32_t kind) {
    std::vector<DefPtr> gone;
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (!d->orphan && !d->pack && d->owner && g_api->post_world(d->owner, kind, &noop, nullptr) == KILN_ERR_REVOKED)
                gone.push_back(d);
        for (const DefPtr& d : gone) d->orphan = true;
        if (!gone.empty()) ++g_export_changes;
    }
    if (gone.empty()) return;
    for (const DefPtr& d : gone) {
        bool in = false;
        for (const WorldState& ws : g_ws) in = in || ws.items.count(d->id) || ws.recipes.count(d->id);
        if (!in)
            LOGI("new content: %s went away; %s %s was not registered (%s)", d->owner_label.c_str(),
                 d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d->name.c_str(), d->error.empty() ? "pending" : d->error.c_str());
        else
            LOGI("new content: %s went away; %s %s stays registered until the server restarts%s", d->owner_label.c_str(),
                 d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d->name.c_str(),
                 d->kind == KILN_CONTENT_RECIPES ? " (taken off its station: no longer craftable)" : " (saved stacks are kept)");
    }
    g_version.fetch_add(1);
}

uint64_t g_tick_count[KILN_WORLD_KINDS] = {};

// References that were not loaded when a clone was built (a mod's resource that kiln.assets registers later): every
// ~2 s the definition's kitbash is applied again to the clones world `kind` may write (clone_writable); what resolves
// now is written. On that world's thread, from its Pre. Hosting, a clone the server world claimed (usually the one clone
// both worlds have) is the server world's to write: the client world's retry leaves it, and the server world's resolves
// the references in its own world (in one process both worlds see the same items, and refs.cpp's other sources are
// process-wide; only an item that failed to register in one world resolves in the other alone, and then the server
// world's clone keeps what the server world can resolve). Nothing is handed from one world's thread to the other's:
// each world finds, checks and writes in one store_mutex hold, against the definition's current clones, so a clone of
// an older version or an earlier session is never written.
void retry_kitbash(uint32_t kind, WorldState& ws) {
    if (!assets_api()) return;
    KilnSessionInfo si{};
    si.size = sizeof si;
    const uint32_t server_now = g_api->session(&si) == KILN_OK ? si.sessions[KILN_WORLD_SERVER] : 0;  // 0: claims hold
    std::vector<DefPtr> todo;
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (d->kind == KILN_CONTENT_ITEMS && d->kitbash_retry && !d->clones.empty()) todo.push_back(d);
    }
    if (todo.empty()) return;
    const std::vector<uintptr_t> all = world_items(ws);
    for (const DefPtr& dp : todo) {
        Def& d = *dp;
        std::lock_guard lock(store_mutex());
        for (auto& [base, c] : d.clones) {
            if (!c.retry || !clone_writable(c, kind, ws.session, server_now)) continue;
            const uintptr_t clone = c.at;
            auto* p = reinterpret_cast<uint8_t*>(clone);
            const ItemFind find = [&](const std::string& sel) -> uintptr_t {
                NameRec r{};
                if (lower(sel) == lower(d.name) || lower(sel) == d.guid_s) return clone;
                return resolve_item(ws, sel, &r) ? r.info : 0;
            };
            KitbashOut ko;
            {
                const std::string own = d.placeholder || d.orphan ? std::string() : def_mod(d);
                const KitbashModScope mod(own.empty() ? nullptr : &own, d.guid);
                for (auto& [key, val] : d.kitbash.items()) kitbash(L.item, key, val, find, all, &ko, clone);
            }
            if (ko.problems.size() >= c.problems) continue;
            if (d.placeholder) placeholder_clear_programs(&ko);  // still unresolved: still none (build_item)
            for (const RefWrite& w : ko.writes) std::memcpy(p + w.f->offset, w.bytes, w.f->bytes);
            for (const BlobWrite& b : ko.blobs)
                if (const int64_t rel = static_cast<int64_t>(b.data) - static_cast<int64_t>(clone + b.offset);
                    !b.data || (rel >= INT32_MIN && rel <= INT32_MAX))
                    set_blob(p, b.offset, reinterpret_cast<const void*>(b.data), b.data ? b.count : 0);
            LOGI("new content: item %s: %zu reference(s) resolved late (served through kiln.assets) in the %s world's clone; %zu "
                 "problem(s) left",
                 d.name.c_str(), c.problems - ko.problems.size(), wname(kind), ko.problems.size());
            c.problems = ko.problems.size();
            c.retry = late_problems(ko.problems);
            d.warnings = ko.problems;
        }
        d.kitbash_retry = any_retry(d.clones);
    }
}

// A template clone went into a world's table since this kind of world last looked: what named it can resolve now.
bool templates_changed(uint32_t kind) {
#if KC_GAMEDATA
    static std::atomic<uint64_t> seen[KILN_WORLD_KINDS] = {};
    const uint64_t g = gd_template_generation();
    return seen[kind].exchange(g, std::memory_order_relaxed) != g;
#else
    (void)kind;
    return false;
#endif
}

// Every step until the definitions are in (a registry becomes usable inside a step; the sooner the insert, the less
// can run before it), then a cheap version check.
// Its parts are timed (pre_parts.h, 0.2.0-dev.32.25): a slow one goes to tick-stats.jsonl and, from 250 ms, kiln.log.
pre_parts::Part g_part_sync{"kiln.content: new content world sync"}, g_part_owners{"kiln.content: new content owner probe"},
    g_part_kitbash{"kiln.content: kitbash retry"}, g_part_recipes{"kiln.content: recipe record"};
void world_tick(uint32_t kind, uintptr_t world, uint64_t step) {
    if (!world) return;
    pre_parts::Laps laps;
    sync_world(kind, world);
    laps.lap(g_part_sync);
    if (step % 25 == 0) probe_owners(kind);
    laps.lap(g_part_owners);
    const bool fresh = templates_changed(kind);
    if ((fresh || step % 50 == 7) && g_ws[kind].world == world && g_ws[kind].ireg) retry_kitbash(kind, g_ws[kind]);
    laps.lap(g_part_kitbash);
}

void KILN_CALL on_server_pre(const KilnTickInfo* t, void*) {
    world_tick(KILN_WORLD_SERVER, g_api->server_world(), t->step);
    if (t->step % 256 == 31) {
        pre_parts::Laps laps;
        flush_recipe_record_soon();
        laps.lap(g_part_recipes);
    }
}
// Diagnostics on a client, only with <kiln>/data/content/debug-ui (every ~10 s while a client world runs): loca hook
// traffic, the crafting UI's hand list (G38UiPlayData offsets of build 26404966: debugging aid only) and, with
// <kiln>/data/content/loca-trace too, every distinct tag id the game looks up.
// ---- the crafting menu (client): it lists only recipes named in its UI configuration ----
// Per workshop id a list of categories, each with subcategories holding a BlobArray of recipe ids (docs/re/content.md
// section 7). A new recipe goes into the subcategory that holds its base recipe; else the one that lists the game's
// recipe for the item its result was cloned from (a new chair beside the chair it started from); else, for a result
// that places a thing, the first subcategory in the menu's order that lists placed things of the same item category
// (building tools are blocks and placed things alike: by category alone, a new station went to the stone blocks);
// else one whose recipes make the most items of the same item category; else the workshop's last subcategory. The
// subcategory's 8-byte BlobArray
// header (read-only resource memory) is pointed at a copy with the new ids appended; the original comes back when no
// new recipe is left in it. Main thread (client-world Pre).
struct MenuSub {
    uintptr_t header = 0;
    int32_t orig_off = 0;
    uint32_t orig_count = 0;
    std::vector<uint32_t> orig;
    std::vector<uint32_t> added;  // what the header shows now (beyond orig)
};
std::map<uintptr_t, MenuSub> g_menu;
uint64_t g_menu_done = 0;


uint32_t output_item(uintptr_t recipe) {
    const BlobRef out = blob_at(recipe + L.r_out);
    uint32_t item = 0;
    if (!out.count || !rdv(out.data + L.out_item, item)) return 0;
    return item;
}

uint8_t output_category(uintptr_t ireg, uintptr_t recipe, uint32_t cat_off) {
    const uint32_t item = output_item(recipe);
    if (!item) return 0xFF;
    const uintptr_t info = static_cast<uintptr_t>(map_get(ireg + E.items_map, item));
    uint8_t c = 0xFF;
    if (info) rdv(info + cat_off, c);
    return c;
}

// An item a player places with the build cursor (a prop, a station, furniture): its slot is the build tool's, it names
// a template, and it isn't a building block. (A spell or an arrow names a template too: what it fires.)
bool places_thing(uintptr_t info) {
    static int64_t placed = -1, voxel = -1, slot = -1, build_tool = -1;  // looked up once the schema has them
    if (placed < 0)
        if (const Field* f = L.item.find("equipment.placedEntity")) placed = f->offset;
    if (voxel < 0)
        if (const Field* f = L.item.find("equipment.voxelData.isBuildingVoxel")) voxel = f->offset;
    if (slot < 0)
        if (const Field* f = L.item.find("equipment.slot")) slot = f->offset;
    static bool asked = false;
    if (build_tool < 0 && !asked) {
        asked = true;
        std::vector<std::pair<std::string, int64_t>> values;
        if (enum_values("keen::EquipmentSlotType", &values))
            for (const auto& [name, value] : values)
                if (name == "BuildTool") build_tool = value;
    }
    if (!info || placed < 0 || slot < 0 || build_tool < 0) return false;
    uint8_t s = 0xFF, block = 0;
    uint64_t g[2] = {};
    if (!rdv(info + static_cast<uintptr_t>(slot), s) || s != build_tool) return false;
    if (!rd(info + static_cast<uintptr_t>(placed), g, 16) || !(g[0] | g[1])) return false;
    return !(voxel >= 0 && rdv(info + static_cast<uintptr_t>(voxel), block) && block);
}


// kiln.craftmenu (below): the entries-header addresses of Kiln's own subcategories and the recipes they list; the
// automatic placement of new recipes leaves both alone.
std::mutex g_cm_mu;
std::set<uintptr_t> g_cm_headers;     // entries headers of Kiln subcategories (in Kiln's copies)
std::set<uintptr_t> g_cm_groups;      // Kiln tabs (addresses in Kiln's copies)
std::set<uint32_t> g_cm_recipes;      // recipe ids some Kiln subcategory lists

// A station's own workshop in the crafting menu (own_build, below): its recipes, at the places the automatic placement found for them in
// the menu whose tabs it takes.
struct OwnPlace {
    uint32_t tab = 0, sub = 0;  // in that menu's tree
    uint32_t id = 0;            // the recipe
    uintptr_t fallback = 0;     // that subcategory's entries header: where the recipe is listed when the station's own menu can't be made
};
struct OwnMenu {
    uint32_t menu = 0;  // the workshop whose tabs it takes (the recipes' "menu")
    std::vector<OwnPlace> places;
};
bool own_build(uintptr_t cfg, const std::map<uint32_t, OwnMenu>& menus);

// The workshop of a mod's own a recipe is crafted at, when its definition names the menu to take tabs from; else 0.
uint32_t own_workshop(const Def& d) {
    if (!d.menu_workshop || d.station.rfind("workshop:", 0) != 0) return 0;
    uint8_t g[16];
    return guid_parse(lower(d.station.substr(9)), g) ? fnv1a(g, 16) : 0;
}

// A definition's "menuGroup" that the menu it shows in does not have: said once per definition version, in its warnings and the log; the
// recipe is listed where the rules above put it.
void menu_group_missing(const DefPtr& def, uint32_t wid, bool layout) {
    std::string why;
    if (!layout) why = "the game's reflection has no crafting menu tab ids here";
    else if (def->group_workshop != wid) {
        char b[160];
        std::snprintf(b, sizeof b, "it is a tab of workshop 0x%08x's menu, and the recipe shows in 0x%08x's", def->group_workshop, wid);
        why = b;
    } else {
        why = "that menu has no such tab or list";
    }
    const std::string text = "menuGroup " + def->group_text + ": " + why + "; listed where Kiln's own rules put it";
    {
        const codefront::Look look;  // review-gate-loops (F5): the menu hook's (menu_sync) lock lands no Gate write
        std::lock_guard lock(store_mutex());
        if (std::find(def->warnings.begin(), def->warnings.end(), text) != def->warnings.end()) return;
        def->warnings.push_back(text);
    }
    LOGW("new content: recipe %s: %s", def->name.c_str(), text.c_str());
}

void menu_sync(const WorldState& ws) {
    if (!N.menu || !ws.rreg || !ws.ireg) return;
    const uint64_t version = g_version.load();
    std::vector<std::pair<uint32_t, uintptr_t>> listed;
    {
        std::lock_guard lock(g_ui_mu);
        for (auto& [id, info] : ws.listed) listed.emplace_back(id, info);
    }
    const uint64_t key = version ^ (static_cast<uint64_t>(listed.size()) << 48) ^ ws.rreg ^ (ml::version() * 0x9E3779B97F4A7C15ull);
    if (key == g_menu_done) return;
    uintptr_t app = 0, cfg = 0;
    if (!rdv(N.ui_app, app) || !app || !rdv(app + N.app_config, cfg) || !cfg) return;  // UI not up yet: retry later
    const BlobRef wss = blob_at(cfg + N.menu_ws);
    const BlobRef cats = blob_at(cfg + N.menu_ws + 8);
    static int said = 0;
    if (said < 3) {
        ++said;
        std::string ids;
        for (uint32_t i = 0; i < wss.count && i < 64; ++i) {
            uint32_t w = 0;
            rdv(wss.data + i * 4ull, w);
            char b[16];
            std::snprintf(b, sizeof b, " %x", w);
            ids += b;
        }
        LOGD("new content: crafting menu config %p: %u workshop(s), %u category list(s); workshops:%s", reinterpret_cast<void*>(cfg),
             wss.count, cats.count, ids.c_str());
    }
    if (!wss.count || cats.count < wss.count) return;
    const Field* catf = L.item.find("category");
    std::map<uintptr_t, std::vector<uint32_t>> want;  // subcategory header -> new ids
    std::map<uint32_t, OwnMenu> own_menus;            // a station's own workshop -> its recipes and where they go
    std::set<uintptr_t> kiln_headers, kiln_groups;
    std::set<uint32_t> kiln_recipes;
    {
        std::lock_guard lock(g_cm_mu);
        kiln_headers = g_cm_headers;
        kiln_groups = g_cm_groups;
        kiln_recipes = g_cm_recipes;
    }
    for (auto& [id, info] : listed) {
        if (kiln_recipes.count(id)) continue;  // a Kiln subcategory lists it (kiln.craftmenu)
        DefPtr def;
        {
            const codefront::Look look;  // gate-writes-loops (F5): the menu hook reads definitions only; Post lands what waits
            std::lock_guard lock(store_mutex());
            for (const DefPtr& d : g_defs)
                if (d->kind == KILN_CONTENT_RECIPES && d->id == id) def = d;
        }
        // the menu it shows in: its own workshop's, or the one its definition names (a workshop of its own that opens another's menu)
        uint32_t wid = 0;
        rdv(info + L.r_wid, wid);
        if (def && def->menu_workshop) wid = def->menu_workshop;
        uint32_t wi = UINT32_MAX;
        for (uint32_t i = 0; i < wss.count; ++i) {
            uint32_t w = 0;
            if (rdv(wss.data + i * 4ull, w) && w == wid) wi = i;
        }
        if (wi == UINT32_MAX) {
            static int miss = 0;
            if (miss++ < 4) LOGI("new content: the crafting menu has no categories for workshop 0x%08x", wid);
            continue;
        }
        const BlobRef cl = blob_at(cats.data + wi * 8ull);
        uintptr_t by_base = 0, by_cat = 0, last = 0;
        uint32_t best = 0;
        uint32_t base_id = 0;
        if (def && !def->base.empty()) {
            uint8_t g[16];
            if (def->base.size() == 36 && guid_parse(lower(def->base), g)) base_id = fnv1a(g, 16);
            else if (const uintptr_t b = resolve_recipe(const_cast<WorldState&>(ws), def->base)) rdv(b + L.r_id, base_id);
        }
        const uint8_t my_cat = catf ? output_category(ws.ireg, info, catf->offset) : 0xFF;
        // the item its result was cloned from, when that is a definition of ours: the game's recipes for it show where it belongs
        const uint32_t my_item = output_item(info);
        uint32_t like_id = 0;
        {
            const codefront::Look look;  // gate-writes-loops (F5); review-gate-loops: resolve_item's store lock as well
            std::string like;
            {
                std::lock_guard lock(store_mutex());
                for (const DefPtr& d : g_defs)
                    if (d->kind == KILN_CONTENT_ITEMS && d->id == my_item) like = d->base;
            }
            NameRec r{};
            if (!like.empty() && resolve_item(const_cast<WorldState&>(ws), like, &r)) like_id = r.id;
        }
        const bool my_placed = places_thing(static_cast<uintptr_t>(map_get(ws.ireg + E.items_map, my_item)));
        uintptr_t by_like = 0, by_placed = 0;
        // "menuGroup" (since 0.2.0-dev.30.5): the tab (FbUiCraftingRecipeGroup.groupId) and its list (FbUiCraftingRecipeSet.recipeSetId, zero:
        // the tab's first) the definition names, in the menu it shows in; the offsets come from the game's reflection
        static const int64_t g_id_at = field_offset("keen::FbUiCraftingRecipeGroup", "groupId");
        static const int64_t s_id_at = field_offset("keen::FbUiCraftingRecipeSet", "recipeSetId");
        const bool want_group = def && def->has_group && def->group_workshop == wid && g_id_at >= 0 && s_id_at >= 0;
        uintptr_t by_group = 0;
        std::map<uintptr_t, std::pair<uint32_t, uint32_t>> where;  // subcategory header -> tab, subcategory
        for (uint32_t c = 0; c < cl.count && c < 256; ++c) {
            const uintptr_t cat = cl.data + c * static_cast<uintptr_t>(N.cat_stride);
            if (kiln_groups.count(cat)) continue;
            uint8_t tab_id[16] = {};
            const bool group_tab = want_group && rd(cat + static_cast<uintptr_t>(g_id_at), tab_id, 16) && !std::memcmp(tab_id, def->group_id, 16);
            const BlobRef subs = blob_at(cat + N.cat_subs);
            for (uint32_t k = 0; k < subs.count && k < 256; ++k) {
                const uintptr_t sub = subs.data + k * static_cast<uintptr_t>(N.sub_stride);
                const uintptr_t hdr = sub + N.sub_recipes;
                if (kiln_headers.count(hdr)) continue;
                last = hdr;
                where[hdr] = {c, k};
                uint8_t set_id[16] = {};
                if (group_tab && !by_group && rd(sub + static_cast<uintptr_t>(s_id_at), set_id, 16) && !std::memcmp(set_id, def->group_set, 16)) by_group = hdr;
                auto it = g_menu.find(hdr);
                const BlobRef ids = it != g_menu.end() ? BlobRef{it->second.orig_off ? hdr + it->second.orig_off : 0, it->second.orig_count}
                                                       : blob_at(hdr);
                uint32_t same = 0;
                for (uint32_t r = 0; r < ids.count && r < 1024; ++r) {
                    uint32_t rid = 0;
                    if (!rdv(ids.data + r * 4ull, rid) || !rid) continue;
                    if (base_id && rid == base_id) by_base = hdr;
                    if ((like_id && !by_like) || (my_cat != 0xFF && catf)) {
                        const uintptr_t ri = static_cast<uintptr_t>(map_get(ws.rreg + E.recipes_map, rid));
                        if (!ri) continue;
                        const uint32_t made = output_item(ri);
                        if (like_id && !by_like && made == like_id) by_like = hdr;
                        if (my_cat != 0xFF && catf && output_category(ws.ireg, ri, catf->offset) == my_cat) {
                            ++same;
                            if (my_placed && !by_placed && places_thing(static_cast<uintptr_t>(map_get(ws.ireg + E.items_map, made)))) by_placed = hdr;
                        }
                    }
                }
                if (same > best) best = same, by_cat = hdr;
            }
        }
        if (def && def->has_group && !by_group) menu_group_missing(def, wid, g_id_at >= 0 && s_id_at >= 0);
        const uintptr_t target = by_group ? by_group : by_base ? by_base : by_like ? by_like : by_placed ? by_placed : by_cat ? by_cat : last;
        // a station's own workshop: its own menu lists it, in this place of the menu it takes its tabs from, and that menu doesn't
        const uint32_t own = def ? own_workshop(*def) : 0;
        if (own && target) {
            OwnMenu& om = own_menus[own];
            om.menu = wid;
            om.places.push_back(OwnPlace{where[target].first, where[target].second, id, target});
        } else if (target) {
            want[target].push_back(id);
        }
        LOGD("new content: menu placement of 0x%08x (workshop %x, index %u, own %x): base %p, like %p, placed %p, category %p, last %p", id, wid,
             wi, own, reinterpret_cast<void*>(by_base), reinterpret_cast<void*>(by_like), reinterpret_cast<void*>(by_placed),
             reinterpret_cast<void*>(by_cat), reinterpret_cast<void*>(last));
    }
    // the stations' own menus; when they can't be made, their recipes are listed in the menus they take their tabs from, as before
    if (!own_build(cfg, own_menus))
        for (auto& [w, om] : own_menus)
            for (const OwnPlace& p : om.places) want[p.fallback].push_back(p.id);
    // headers that had new ids but no longer do: back to the original
    for (auto& [hdr, m] : g_menu)
        if (!want.count(hdr)) want[hdr];
    std::vector<Write> writes;
    uint32_t placed = 0;
    for (auto& [hdr, ids] : want) {
        auto [it, fresh] = g_menu.try_emplace(hdr);
        MenuSub& m = it->second;
        if (fresh) {
            m.header = hdr;
            rdv(hdr, m.orig_off);
            rdv(hdr + 4, m.orig_count);
            const BlobRef o = blob_at(hdr);
            for (uint32_t r = 0; r < o.count && r < 1024; ++r) {
                uint32_t rid = 0;
                rdv(o.data + r * 4ull, rid);
                m.orig.push_back(rid);
            }
        }
        std::vector<uint32_t> add;
        for (uint32_t id : ids)
            if (std::find(m.orig.begin(), m.orig.end(), id) == m.orig.end() && std::find(add.begin(), add.end(), id) == add.end())
                add.push_back(id);
        if (add == m.added) continue;
        Write w{hdr, 8, {}};
        if (add.empty()) {
            std::memcpy(w.bytes, &m.orig_off, 4);
            std::memcpy(w.bytes + 4, &m.orig_count, 4);
        } else {
            const size_t n = m.orig.size() + add.size();
            auto* arr = static_cast<uint32_t*>(near_alloc(hdr, n * 4));
            if (!arr) continue;
            std::memcpy(arr, m.orig.data(), m.orig.size() * 4);
            std::memcpy(arr + m.orig.size(), add.data(), add.size() * 4);
            const int64_t off = static_cast<int64_t>(reinterpret_cast<uintptr_t>(arr)) - static_cast<int64_t>(hdr);
            if (off < INT32_MIN || off > INT32_MAX) continue;
            const int32_t o32 = static_cast<int32_t>(off);
            const uint32_t c32 = static_cast<uint32_t>(n);
            std::memcpy(w.bytes, &o32, 4);
            std::memcpy(w.bytes + 4, &c32, 4);
        }
        writes.push_back(w);
        m.added = add;
        placed += static_cast<uint32_t>(add.size());
    }
    if (!writes.empty()) {
        uintptr_t failed = 0;
        const size_t done = write_batch(writes, &failed);
        LOGI("new content: the crafting menu lists %u new recipe(s) (%zu of %zu subcategory list(s) rewritten)%s", placed,
             done, writes.size(), failed ? " (a write failed)" : "");
    }
    g_menu_done = key;
}

// ---- kiln.craftmenu: Kiln tabs and subcategories in the crafting menu (kiln.ui's extension point) ----
// The menu's configuration (keen::FbUiCraftingRecipeCollection at cfg + menu_ws): workshops (u32 BlobArray), trees
// (per workshop a BlobArray of keen::FbUiCraftingRecipeGroup = tabs), maxRecipeGroupCount / maxRecipeSetCount (the
// game sizes its menu by these). A workshop that gets Kiln tabs or subcategories has its tree header (8 bytes,
// read-only resource memory, write_batch) pointed at a copy of its tabs in near memory: the game's tabs (their
// subcategory arrays copied too when Kiln adds a subcategory to them, each BlobArray offset rebased) followed by
// Kiln's. Labels are new LocaTagReference GUIDs whose tag ids (FNV-1a of the GUID) the loca hooks answer (set_texts).
// Rebuilt from the original data whenever the set of additions changes; before that, the automatic placements of new
// recipes (g_menu) are put back so that they are redone on the new layout. UI thread (the lookup hook).
struct CmAdd {
    KilnHandle handle;
    KilnOwner owner;
    bool tab;            // a new tab (true) or a subcategory in tab `tab_index`
    uint32_t workshop;
    int32_t tab_index;   // set: target tab (-1 = last); tab: icon source (-1 = last)
    uint8_t label[16];   // LocaTagReference GUID (zero for a new tab's single subcategory)
    uint8_t id[16];      // groupId / recipeSetId
    std::vector<uint32_t> recipes;
    std::string label_json;
};
struct CmSub {
    KilnHandle handle;
    KilnOwner owner;
    KilnCraftMenuFn fn;
    void* user;
};
std::vector<CmAdd> g_cm_adds;
std::vector<CmSub> g_cm_subs;
std::atomic<uint64_t> g_cm_version{0};
uint64_t g_cm_built = 0;
std::atomic<KilnHandle> g_cm_next{1};
std::map<uint32_t, std::pair<uintptr_t, uint64_t>> g_cm_trees;  // workshop -> (tree header, original 8 bytes)
struct CmLayout {
    bool ok = false;
    int64_t max_groups = -1, max_sets = -1;  // offsets in the collection
    int64_t g_label = -1, g_id = -1, s_label = -1, s_id = -1;
    uint32_t gsize = 0, ssize = 0;
} CL;

// The menu's layout from the game's reflection (read-only: any thread; kiln.stationmenus' render check reads it too).
CmLayout cm_read_layout() {
    CmLayout c;
    c.max_groups = field_offset("keen::FbUiCraftingRecipeCollection", "maxRecipeGroupCount");
    c.max_sets = field_offset("keen::FbUiCraftingRecipeCollection", "maxRecipeSetCount");
    c.g_label = field_offset("keen::FbUiCraftingRecipeGroup", "label");
    c.g_id = field_offset("keen::FbUiCraftingRecipeGroup", "groupId");
    c.s_label = field_offset("keen::FbUiCraftingRecipeSet", "label");
    c.s_id = field_offset("keen::FbUiCraftingRecipeSet", "recipeSetId");
    c.gsize = type_size("keen::FbUiCraftingRecipeGroup");
    c.ssize = type_size("keen::FbUiCraftingRecipeSet");
    c.ok = c.max_groups >= 0 && c.max_sets >= 0 && c.g_label >= 0 && c.g_id >= 0 && c.s_label >= 0 && c.s_id >= 0 &&
           c.gsize == static_cast<uint32_t>(N.cat_stride) && c.ssize == static_cast<uint32_t>(N.sub_stride);
    return c;
}

void cm_layout() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    CL = cm_read_layout();
    LOGI("kiln.craftmenu: layout %s (tab %u B, subcategory %u B, labels +0x%llx / +0x%llx)", CL.ok ? "ok" : "MISMATCH: additions off",
         CL.gsize, CL.ssize, (unsigned long long)CL.g_label, (unsigned long long)CL.s_label);
}

// "text" or {"en": "...", "de": "..."} -> TextSet
TextSet cm_texts(const std::string& s) {
    TextSet t;
    if (!s.empty() && s.front() == '{') {
        try {
            const json j = json::parse(s);
            for (auto it = j.begin(); it != j.end(); ++it)
                if (it.value().is_string()) {
                    const std::string k = lang_key(it.key());
                    if (valid_lang(k)) t[k] = it.value().get<std::string>();
                }
            return t;
        } catch (...) {
        }
    }
    if (!s.empty()) t["*"] = s;
    return t;
}

void cm_guid(const std::string& key, uint8_t out[16]) {
    uint64_t a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    for (unsigned char c : key) {
        a = (a ^ c) * 0x100000001b3ull;
        b = (b ^ (c + 0x5bu)) * 0x100000001b3ull;
    }
    std::memcpy(out, &a, 8);
    std::memcpy(out + 8, &b, 8);
    out[7] = static_cast<uint8_t>((out[7] & 0x0F) | 0x40);  // a v4-shaped GUID, never a game GUID by chance
}

bool cm_rebase(uintptr_t from_field, uintptr_t to_field, uint8_t* to_bytes) {
    // the BlobArray header copied to to_field keeps pointing at what from_field pointed at
    int32_t off = 0;
    uint32_t n = 0;
    if (!rdv(from_field, off) || !rdv(from_field + 4, n)) return false;
    int32_t o2 = 0;
    if (off) {
        const int64_t target = static_cast<int64_t>(from_field) + off;
        const int64_t d = target - static_cast<int64_t>(to_field);
        if (d < INT32_MIN || d > INT32_MAX) return false;
        o2 = static_cast<int32_t>(d);
    }
    std::memcpy(to_bytes, &o2, 4);
    std::memcpy(to_bytes + 4, &n, 4);
    return true;
}

bool cm_point(uint8_t* field_bytes, uintptr_t field_addr, uintptr_t data, uint32_t count) {
    const int64_t d = data ? static_cast<int64_t>(data) - static_cast<int64_t>(field_addr) : 0;
    if (d < INT32_MIN || d > INT32_MAX) return false;
    const int32_t o = static_cast<int32_t>(d);
    std::memcpy(field_bytes, &o, 4);
    std::memcpy(field_bytes + 4, &count, 4);
    return true;
}

// Puts content's subcategory rewrites back (their headers may move with Kiln's copies) so that menu_sync redoes them.
void cm_reset_placements() {
    std::vector<Write> writes;
    for (auto& [hdr, m] : g_menu) {
        if (m.added.empty()) continue;
        Write w{hdr, 8, {}};
        std::memcpy(w.bytes, &m.orig_off, 4);
        std::memcpy(w.bytes + 4, &m.orig_count, 4);
        writes.push_back(w);
    }
    if (!writes.empty()) {
        uintptr_t failed = 0;
        write_batch(writes, &failed);
    }
    g_menu.clear();
    g_menu_done = 0;
}

// (Re)builds Kiln's tabs and subcategories from the original configuration. UI thread, UI pointer valid.
void cm_build(uintptr_t cfg) {
    cm_layout();
    std::vector<CmAdd> adds;
    {
        std::lock_guard lock(g_cm_mu);
        adds = g_cm_adds;
    }
    cm_reset_placements();
    std::vector<Write> writes;
    // every tree header back to the original first
    for (auto& [wid, tr] : g_cm_trees) {
        Write w{tr.first, 8, {}};
        std::memcpy(w.bytes, &tr.second, 8);
        writes.push_back(w);
    }
    std::set<uintptr_t> kh, kg;
    std::set<uint32_t> kr;
    const uintptr_t coll = cfg + N.menu_ws;
    const BlobRef wss = blob_at(coll);
    uint32_t max_groups = 0, max_sets = 0;
    if (CL.ok) {
        rdv(coll + CL.max_groups, max_groups);
        rdv(coll + CL.max_sets, max_sets);
    }
    std::map<uint32_t, std::vector<const CmAdd*>> by_ws;
    for (const CmAdd& a : adds) by_ws[a.workshop].push_back(&a);
    uint32_t placed_tabs = 0, placed_sets = 0;
    for (auto& [wid, list] : by_ws) {
        if (!CL.ok) break;
        uint32_t wi = UINT32_MAX;
        for (uint32_t i = 0; i < wss.count; ++i) {
            uint32_t w = 0;
            if (rdv(wss.data + i * 4ull, w) && w == wid) wi = i;
        }
        if (wi == UINT32_MAX) {
            LOGW("kiln.craftmenu: the crafting menu has no workshop 0x%08x: %zu addition(s) not shown", wid, list.size());
            continue;
        }
        const uintptr_t tree = blob_at(coll + 8).data + wi * 8ull;
        auto known = g_cm_trees.find(wid);
        uint64_t orig = 0;
        // (a header of another trees array, which a station's own menus replaced (own_build): this one holds the game's tree, rebased)
        if (known != g_cm_trees.end() && known->second.first == tree) orig = known->second.second;
        else if (!rdv(tree, orig)) continue;
        g_cm_trees[wid] = {tree, orig};
        // the original tabs (read through the original header: the tree header may still show Kiln's copy until the
        // batch below is written)
        int32_t ooff = 0;
        uint32_t ocount = 0;
        std::memcpy(&ooff, &orig, 4);
        std::memcpy(&ocount, reinterpret_cast<const uint8_t*>(&orig) + 4, 4);
        const uintptr_t ogroups = ooff ? tree + static_cast<intptr_t>(ooff) : 0;
        if (!ogroups || !ocount || ocount > 256) continue;
        const uint32_t gs = CL.gsize, ss = CL.ssize;
        // per original tab: Kiln subcategories added to it
        std::vector<std::vector<const CmAdd*>> sets_for(ocount);
        std::vector<const CmAdd*> tabs;
        for (const CmAdd* a : list) {
            if (a->tab) {
                if (ocount + tabs.size() + 1 > max_groups) {
                    LOGW("kiln.craftmenu: workshop 0x%08x already has %u tab(s); the game's menu holds %u: tab refused", wid,
                         static_cast<unsigned>(ocount + tabs.size()), max_groups);
                    continue;
                }
                tabs.push_back(a);
            } else {
                const uint32_t ti = a->tab_index < 0 || static_cast<uint32_t>(a->tab_index) >= ocount ? ocount - 1 : static_cast<uint32_t>(a->tab_index);
                const BlobRef os = blob_at(ogroups + ti * static_cast<uintptr_t>(gs) + N.cat_subs);
                if (os.count + sets_for[ti].size() + 1 > max_sets) {
                    LOGW("kiln.craftmenu: tab %u of workshop 0x%08x already has %u subcategories; the game's menu holds %u: refused", ti,
                         wid, static_cast<unsigned>(os.count + sets_for[ti].size()), max_sets);
                    continue;
                }
                sets_for[ti].push_back(a);
            }
        }
        const uint32_t ng = ocount + static_cast<uint32_t>(tabs.size());
        auto* groups = static_cast<uint8_t*>(near_alloc(tree, size_t(ng) * gs));
        if (!groups) {
            LOGW("kiln.craftmenu: no memory near the menu configuration");
            continue;
        }
        const uintptr_t G = reinterpret_cast<uintptr_t>(groups);
        bool ok = true;
        for (uint32_t i = 0; i < ocount && ok; ++i) {
            const uintptr_t src = ogroups + i * static_cast<uintptr_t>(gs);
            uint8_t* dst = groups + size_t(i) * gs;
            for (uint32_t b = 0; b < gs; ++b) rdv(src + b, dst[b]);
            if (sets_for[i].empty()) {
                ok = cm_rebase(src + N.cat_subs, G + i * uintptr_t(gs) + N.cat_subs, dst + N.cat_subs);
                continue;
            }
            const BlobRef os = blob_at(src + N.cat_subs);
            const uint32_t ns = os.count + static_cast<uint32_t>(sets_for[i].size());
            auto* sets = static_cast<uint8_t*>(near_alloc(tree, size_t(ns) * ss));
            if (!sets) {
                ok = false;
                break;
            }
            const uintptr_t S = reinterpret_cast<uintptr_t>(sets);
            for (uint32_t k = 0; k < os.count && ok; ++k) {
                const uintptr_t s0 = os.data + k * uintptr_t(ss);
                for (uint32_t b = 0; b < ss; ++b) rdv(s0 + b, sets[size_t(k) * ss + b]);
                ok = cm_rebase(s0 + N.sub_recipes, S + k * uintptr_t(ss) + N.sub_recipes, sets + size_t(k) * ss + N.sub_recipes);
            }
            for (size_t j = 0; j < sets_for[i].size() && ok; ++j) {
                const CmAdd* a = sets_for[i][j];
                const uint32_t k = os.count + static_cast<uint32_t>(j);
                uint8_t* s = sets + size_t(k) * ss;
                std::memset(s, 0, ss);
                std::memcpy(s + CL.s_label, a->label, 16);
                std::memcpy(s + CL.s_id, a->id, 16);
                auto* ids = static_cast<uint32_t*>(near_alloc(tree, std::max<size_t>(4, a->recipes.size() * 4)));
                if (!ids) {
                    ok = false;
                    break;
                }
                std::memcpy(ids, a->recipes.data(), a->recipes.size() * 4);
                ok = cm_point(s + N.sub_recipes, S + k * uintptr_t(ss) + N.sub_recipes, reinterpret_cast<uintptr_t>(ids),
                              static_cast<uint32_t>(a->recipes.size()));
                kh.insert(S + k * uintptr_t(ss) + N.sub_recipes);
                for (uint32_t r : a->recipes) kr.insert(r);
                ++placed_sets;
            }
            if (ok) ok = cm_point(dst + N.cat_subs, G + i * uintptr_t(gs) + N.cat_subs, S, ns);
        }
        for (size_t j = 0; j < tabs.size() && ok; ++j) {
            const CmAdd* a = tabs[j];
            const uint32_t i = ocount + static_cast<uint32_t>(j);
            const uint32_t from = a->tab_index < 0 || static_cast<uint32_t>(a->tab_index) >= ocount ? ocount - 1 : static_cast<uint32_t>(a->tab_index);
            uint8_t* dst = groups + size_t(i) * gs;
            std::memcpy(dst, groups + size_t(from) * gs, gs);  // the icon (and anything else) of tab `from`
            std::memcpy(dst + CL.g_id, a->id, 16);
            std::memcpy(dst + CL.g_label, a->label, 16);
            auto* set = static_cast<uint8_t*>(near_alloc(tree, ss));
            auto* ids = static_cast<uint32_t*>(near_alloc(tree, std::max<size_t>(4, a->recipes.size() * 4)));
            if (!set || !ids) {
                ok = false;
                break;
            }
            std::memset(set, 0, ss);  // one unnamed subcategory, like the first one of the game's tabs
            std::memcpy(ids, a->recipes.data(), a->recipes.size() * 4);
            const uintptr_t S = reinterpret_cast<uintptr_t>(set);
            ok = cm_point(set + N.sub_recipes, S + N.sub_recipes, reinterpret_cast<uintptr_t>(ids), static_cast<uint32_t>(a->recipes.size())) &&
                 cm_point(dst + N.cat_subs, G + i * uintptr_t(gs) + N.cat_subs, S, 1);
            kh.insert(S + N.sub_recipes);
            kg.insert(G + i * uintptr_t(gs));
            for (uint32_t r : a->recipes) kr.insert(r);
            ++placed_tabs;
        }
        if (!ok) {
            LOGW("kiln.craftmenu: workshop 0x%08x: copy out of reach; additions not shown", wid);
            continue;
        }
        Write w{tree, 8, {}};
        if (!cm_point(w.bytes, tree, G, ng)) continue;
        // replace the "back to original" write of this tree queued above
        std::erase_if(writes, [&](const Write& x) { return x.addr == tree; });
        writes.push_back(w);
    }
    uintptr_t failed = 0;
    const size_t done = writes.empty() ? 0 : write_batch(writes, &failed);
    {
        std::lock_guard lock(g_cm_mu);
        g_cm_headers = kh;
        g_cm_groups = kg;
        g_cm_recipes = kr;
    }
    LOGI("kiln.craftmenu: %u tab(s) and %u subcategor%s in the crafting menu (%zu of %zu header(s) written%s; limits %u tabs, %u per tab)",
         placed_tabs, placed_sets, placed_sets == 1 ? "y" : "ies", done, writes.size(), failed ? ", a write failed" : "", max_groups, max_sets);
}

// ---- a station's own workshop in the crafting menu ----
// CraftMenuCategories (client 0xd5aec0) finds a workshop's index in the collection's workshops (u32 BlobArray at +0) and walks the tree at
// that index (8-byte BlobArray headers at +8). A station's screens ask it for the station's own workshop: its recipe picker ("Change
// recipe", 0xbb46e0) and a bench's menu. A workshop of a mod's own is in neither array, so both headers point at copies with one more entry
// per such workshop: a tree of the tabs and subcategories of the menu its recipes name (copied, with ids of their own), each listing only
// the station's recipes placed there; or, for a workshop with a layout of its own (kiln.stationmenus), the tree that layout lays out.
// The game's entries are its own data, rebased. Rebuilt when the stations' lists or the layouts change; UI thread. The building and the
// header switch are menulayout.cpp's own_publish (host-tested); this side gives it game memory, near memory and the loca texts.
uintptr_t g_own_cfg = 0;
ml::OwnState g_own;                 // the collection's original headers and trees, the pair Kiln shows, the layouts' trees
std::string g_own_sig;              // what the copies list
bool g_own_ok = true;

struct OwnIo final : ml::MenuIo {
    // write_batch, set by own_build: named only there, so that the host tests compiling this file without game.cpp still link (a
    // sanitized build keeps this class's vtable even when own_build is dropped)
    size_t (*batch)(std::vector<Write>&, uintptr_t*) = nullptr;
    bool read(uintptr_t address, void* out, size_t n) override { return rd(address, out, n); }
    void* alloc(uintptr_t anchor, size_t n) override { return near_alloc(anchor, n); }
    size_t write(std::vector<Write>& writes, uintptr_t* failed) override { return batch ? batch(writes, failed) : 0; }
    void guid(const std::string& key, uint8_t out[16]) override { cm_guid(key, out); }
    void texts(uint32_t tag, const ml::TextMap& texts) override { set_texts(tag, texts); }
};

bool own_build(uintptr_t cfg, const std::map<uint32_t, OwnMenu>& menus) {
    const uintptr_t coll = cfg + N.menu_ws;
    if (cfg != g_own_cfg) {
        // the game's data, before any of Kiln's: Kiln's own tabs (kiln.craftmenu) may have pointed a tree at a copy already
        g_own_cfg = cfg, g_own_ok = true;
        g_own_sig.clear();
        g_own.new_config();
        const BlobRef wss = blob_at(coll), trs = blob_at(coll + 8);
        if (!rdv(coll, g_own.orig[0]) || !rdv(coll + 8, g_own.orig[1]) || !wss.count || trs.count < wss.count) {
            g_own_cfg = 0;
            return false;
        }
        for (uint32_t i = 0; i < trs.count; ++i) {
            uint64_t v = 0;
            uint32_t w = 0;
            rdv(trs.data + i * 8ull, v);
            if (i < wss.count) rdv(wss.data + i * 4ull, w);
            if (auto it = g_cm_trees.find(w); it != g_cm_trees.end() && it->second.first == trs.data + i * 8ull) v = it->second.second;
            g_own.trees.push_back(v);
        }
    }
    const std::vector<ml::Effective> layouts = ml::effective();  // kiln.stationmenus: workshops with a layout of their own
    std::string sig;
    for (const auto& [w, om] : menus) {
        char b[48];
        std::snprintf(b, sizeof b, "%x<%x:", w, om.menu);
        sig += b;
        for (const OwnPlace& p : om.places) {
            std::snprintf(b, sizeof b, "%u.%u.%x,", p.tab, p.sub, p.id);
            sig += b;
        }
        sig += ';';
    }
    for (const ml::Effective& e : layouts) {
        char b[80];
        std::snprintf(b, sizeof b, "L%x:%llx:%llx:%d;", e.workshop, static_cast<unsigned long long>(e.rec->hash),
                      static_cast<unsigned long long>(e.generation), e.from_server ? 1 : 0);
        sig += b;
    }
    if (sig == g_own_sig) return g_own_ok;
    g_own_sig = sig;
    cm_layout();
    std::map<uint32_t, ml::OwnWorkshop> in;
    for (const auto& [w, om] : menus) {
        ml::OwnWorkshop& o = in[w];
        o.workshop = w;
        o.menu = om.menu;
        for (const OwnPlace& p : om.places) o.places.push_back(ml::OwnPlace{p.tab, p.sub, p.id});
    }
    for (const ml::Effective& e : layouts) {
        in[e.workshop].workshop = e.workshop;
        in[e.workshop].layout = e;
    }
    std::vector<ml::OwnWorkshop> list;
    for (auto& [w, o] : in) list.push_back(std::move(o));
    ml::Geometry geo;
    geo.gs = static_cast<uint32_t>(N.cat_stride), geo.ss = static_cast<uint32_t>(N.sub_stride);
    geo.cat_subs = static_cast<uint32_t>(N.cat_subs), geo.sub_recipes = static_cast<uint32_t>(N.sub_recipes);
    if (CL.ok) geo.g_id = CL.g_id, geo.g_label = CL.g_label, geo.s_id = CL.s_id, geo.s_label = CL.s_label;
    OwnIo io;
    io.batch = &write_batch;
    const bool was_on = g_own.on;
    const ml::OwnResult r = ml::own_publish(coll, list, geo, io, g_own);
    for (const auto& [warn, line] : r.notes) {
        if (warn) LOGW("new content: %s", line.c_str());
        else LOGI("new content: %s", line.c_str());
    }
    if ((r.published || was_on != g_own.on) && !g_cm_trees.empty()) g_cm_version.fetch_add(1);  // Kiln's own tabs move with the trees
    if (r.published) LOGI("new content: the crafting menu has %u workshop(s) of stations' own: %s", r.own, r.said.c_str());
    else if (r.failed)
        LOGW("new content: the crafting menu's workshop list could not be written (%p): stations show their recipes in the menus they open",
             reinterpret_cast<void*>(r.failed));
    return g_own_ok = r.ok;
}

void cm_sync(int32_t workshop) {
    uintptr_t app = 0, cfg = 0;
    if (!rdv(N.ui_app, app) || !app || !rdv(app + N.app_config, cfg) || !cfg) return;
    const uint64_t v = g_cm_version.load();
    if (v != g_cm_built) {
        g_cm_built = v;
        cm_build(cfg);
    }
    std::vector<CmSub> subs;
    {
        std::lock_guard lock(g_cm_mu);
        subs = g_cm_subs;
    }
    if (subs.empty()) return;
    cm_layout();
    KilnCraftMenuInfo info{sizeof info, static_cast<uint32_t>(workshop), 0, 0, 0, 0};
    const uintptr_t coll = cfg + N.menu_ws;
    if (CL.ok) {
        rdv(coll + CL.max_groups, info.max_tabs);
        rdv(coll + CL.max_sets, info.max_sets);
    }
    const BlobRef wss = blob_at(coll);
    for (uint32_t i = 0; i < wss.count; ++i) {
        uint32_t w = 0;
        if (rdv(wss.data + i * 4ull, w) && w == static_cast<uint32_t>(workshop)) info.tabs = blob_at(blob_at(coll + 8).data + i * 8ull).count;
    }
    for (const CmSub& s : subs) s.fn(&info, s.user);
}

KilnResult KILN_CALL cm_subscribe(KilnOwner owner, KilnCraftMenuFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_cm_mu);
    const KilnHandle h = g_cm_next.fetch_add(1);
    g_cm_subs.push_back({h, owner, fn, user});
    if (out) *out = h;
    return KILN_OK;
}

KilnResult cm_add(KilnOwner owner, bool tab, uint32_t workshop, int32_t index, KilnStr label, const uint32_t* recipes, uint32_t count,
                  KilnHandle* out) {
    if (!N.menu) return KILN_ERR_UNAVAILABLE;
    if (count > 1024 || (count && !recipes)) return KILN_ERR_INVALID_ARGUMENT;
    CmAdd a;
    a.owner = owner;
    a.tab = tab;
    a.workshop = workshop;
    a.tab_index = index;
    a.label_json.assign(label.ptr ? label.ptr : "", label.ptr ? label.len : 0);
    a.recipes.assign(recipes, recipes + count);
    const std::string key = std::string(tab ? "tab:" : "set:") + std::to_string(workshop) + ":" + std::to_string(index) + ":" + a.label_json;
    cm_guid(key + ":label", a.label);
    cm_guid(key + ":id", a.id);
    if (tab) {
        // the tab shows the label; its single subcategory has none
    }
    const TextSet texts = cm_texts(a.label_json);
    if (texts.empty()) return KILN_ERR_INVALID_ARGUMENT;
    set_texts(fnv1a(a.label, 16), texts);
    {
        std::lock_guard lock(g_cm_mu);
        if (g_cm_adds.size() >= 256) return KILN_ERR_UNAVAILABLE;
        a.handle = g_cm_next.fetch_add(1);
        g_cm_adds.push_back(a);
    }
    g_cm_version.fetch_add(1);
    if (out) *out = a.handle;
    LOGI("kiln.craftmenu: %s '%s' for workshop 0x%08x (%s %d, %u recipe(s)); shown when the crafting menu rebuilds", tab ? "tab" : "subcategory",
         a.label_json.c_str(), workshop, tab ? "icon of tab" : "in tab", index, count);
    return KILN_OK;
}

KilnResult KILN_CALL cm_set_add(KilnOwner owner, uint32_t workshop, int32_t tab, KilnStr label, const uint32_t* recipes, uint32_t count,
                                KilnHandle* out) {
    return cm_add(owner, false, workshop, tab, label, recipes, count, out);
}
KilnResult KILN_CALL cm_tab_add(KilnOwner owner, uint32_t workshop, int32_t icon_from, KilnStr label, const uint32_t* recipes,
                                uint32_t count, KilnHandle* out) {
    return cm_add(owner, true, workshop, icon_from, label, recipes, count, out);
}
KilnResult KILN_CALL cm_remove(KilnHandle h) {
    bool hit = false;
    {
        std::lock_guard lock(g_cm_mu);
        const size_t n = g_cm_adds.size();
        std::erase_if(g_cm_adds, [&](const CmAdd& a) { return a.handle == h; });
        hit = g_cm_adds.size() != n;
        const size_t m = g_cm_subs.size();
        std::erase_if(g_cm_subs, [&](const CmSub& s) { return s.handle == h; });
        if (g_cm_subs.size() != m) return KILN_OK;
    }
    if (!hit) return KILN_ERR_NOT_FOUND;
    g_cm_version.fetch_add(1);
    return KILN_OK;
}
KilnResult KILN_CALL cm_describe(uint32_t workshop, char* buf, size_t cap, size_t* out_len) {
    json j;
    j["menu"] = N.menu;
    {
        std::lock_guard lock(g_cm_mu);
        json adds = json::array();
        for (const CmAdd& a : g_cm_adds) {
            if (workshop && a.workshop != workshop) continue;
            char wb[16];
            std::snprintf(wb, sizeof wb, "0x%08x", a.workshop);
            adds.push_back({{"kind", a.tab ? "tab" : "subcategory"}, {"workshop", wb}, {"index", a.tab_index}, {"label", a.label_json},
                            {"labelTag", fnv1a(a.label, 16)}, {"recipes", a.recipes.size()}});
        }
        j["additions"] = adds;
        j["kilnSubcategories"] = g_cm_headers.size();
        j["kilnTabs"] = g_cm_groups.size();
    }
    const std::string s = j.dump();
    if (out_len) *out_len = s.size();
    if (!buf || cap <= s.size()) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, s.c_str(), s.size() + 1);
    return KILN_OK;
}
const KilnCraftMenuApi kCraftMenu = {{sizeof(KilnCraftMenuApi), KILN_CRAFTMENU_VERSION}, &cm_subscribe, &cm_set_add, &cm_tab_add,
                                     &cm_remove, &cm_describe};

// A station's own workshop ("workshop:<guid>" recipes) is in the crafting menu's lists once own_build has given it a menu of its own. Until
// then, or when that fails, the game's screens that ask for it, such as a running station's recipe picker ("Change recipe", client
// 0xbb46e0), would list nothing, and that empty list can't be left: they get the lists of the menu its recipes name instead (the station's
// kind's, where those recipes are placed then). UI thread, the UI pointer valid.
int32_t shown_workshop(int32_t workshop, bool say) {
    if (!workshop || !N.menu) return workshop;
    uintptr_t app = 0, cfg = 0;
    if (!rdv(N.ui_app, app) || !app || !rdv(app + N.app_config, cfg) || !cfg) return workshop;
    const BlobRef wss = blob_at(cfg + N.menu_ws);
    for (uint32_t i = 0; i < wss.count && i < 256; ++i) {
        uint32_t w = 0;
        if (rdv(wss.data + i * 4ull, w) && w == static_cast<uint32_t>(workshop)) return workshop;  // the menu has it
    }
    const codefront::Look look;  // gate-writes-loops (F5): the menu hook reads definitions only; Post lands what waits
    std::lock_guard lock(store_mutex());
    for (const DefPtr& d : g_defs) {
        if (d->kind != KILN_CONTENT_RECIPES || !d->menu_workshop || d->station.rfind("workshop:", 0) != 0) continue;
        uint8_t g[16];
        if (guid_parse(lower(d->station.substr(9)), g) && fnv1a(g, 16) == static_cast<uint32_t>(workshop)) {
            static std::set<int32_t> said;
            if (say && said.insert(workshop).second)
                LOGI("new content: the game's menu has no lists for workshop 0x%08x (a station's own): its screens show workshop 0x%08x's",
                     static_cast<uint32_t>(workshop), d->menu_workshop);
            return static_cast<int32_t>(d->menu_workshop);
        }
    }
    return workshop;
}

// The menu's category lookup (UI thread = main thread, while the crafting menu builds): the UI pointer is valid here.
kiln::RawHook g_menu_hook;
// kiln.stationmenus' pending hold: while a joined game waits for the server's menus (set_pending(1)), a mod's own workshop lists
// nothing: the lookup is asked for a workshop id the menu's live list proves absent. The game's own workshops are not held.
uint32_t menu_hold(int32_t workshop) {
    if (!workshop || !ml::pending()) return 0;
    uintptr_t app = 0, cfg = 0;
    if (!rdv(N.ui_app, app) || !app || !rdv(app + N.app_config, cfg) || !cfg) return 0;
    const auto list = [](uintptr_t data, uint32_t count, std::vector<uint32_t>* out) {
        if (count > 4096) return false;
        out->resize(count);
        return !count || (data && rd(data, out->data(), size_t(count) * 4));
    };
    std::vector<uint32_t> live, game;
    const BlobRef l = blob_at(cfg + N.menu_ws);
    if (!list(l.data, l.count, &live)) return 0;
    if (cfg == g_own_cfg && g_own.orig[0]) {  // the game's own list, before Kiln's copies
        int32_t off = 0;
        std::memcpy(&off, &g_own.orig[0], 4);
        if (!list(off ? cfg + N.menu_ws + static_cast<intptr_t>(off) : 0, static_cast<uint32_t>(g_own.orig[0] >> 32), &game)) game.clear();
    } else {
        game = live;  // a configuration own_build has not touched: its list is the game's
    }
    return ml::hold_workshop(static_cast<uint32_t>(workshop), game, live, shown_workshop(workshop, false) != workshop);
}

uint64_t __fastcall hk_menu(void* lists, void* p2, int32_t workshop, uint8_t p4) {
    cm_sync(shown_workshop(workshop, false));  // kiln.craftmenu: Kiln tabs / subcategories first, then the placement of new recipes
    menu_sync(g_ws[KILN_WORLD_CLIENT]);        // and the stations' own menus
    if (const uint32_t none = menu_hold(workshop)) return g_menu_hook.call<uint64_t>(lists, p2, static_cast<int32_t>(none), p4);
    return g_menu_hook.call<uint64_t>(lists, p2, shown_workshop(workshop, true), p4);
}

void client_diag(uintptr_t world) {
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(10)) return;
    last = now;
    const std::string dflag = data_dir() + "\\content\\debug-ui";
    if (!path_exists(dflag)) {
        g_loca_trace.store(false);
        return;
    }
    const std::string flag = data_dir() + "\\content\\loca-trace";
    const bool trace = path_exists(flag);
    std::vector<uint32_t> ids;
    {
        std::lock_guard lock(g_trace_mu);
        ids.swap(g_trace_ids);
    }
    g_loca_trace.store(trace);
    std::string ours;
    for (const auto& shard : g_texts)
        if (const TextMap* m = shard.load())
            for (auto& [tag, v] : *m) {
                char b[16];
                std::snprintf(b, sizeof b, " %08x", tag);
                ours += b;
            }
    LOGI("new content (client diag): loca hook %llu lookup(s), %llu answered with new texts; our tags:%s; trace %s",
         (unsigned long long)g_loca_calls.load(), (unsigned long long)g_loca_hits.load(), ours.c_str(), trace ? "on" : "off");
    if (!ids.empty()) {
        std::string line;
        for (size_t i = 0; i < ids.size(); ++i) {
            char b[16];
            std::snprintf(b, sizeof b, "%08x ", ids[i]);
            line += b;
            if (line.size() > 900 || i + 1 == ids.size()) {
                LOGI("new content (loca trace): %s", line.c_str());
                line.clear();
            }
        }
    }
    // the crafting UI's hand list (G38UiPlayData + 0x21e0 + 0x110: u32 ids, u16 count at +0x800; build 26404966)
    if (const uintptr_t ui = g_api->singleton(world, KilnStr{"G38UiPlayData", 13})) {
        uint16_t n = 0;
        rdv(ui + 0x21e0 + 0x110 + 0x800, n);
        std::string have;
        for (uint16_t i = 0; i < n && i < 512; ++i) {
            uint32_t id = 0;
            rdv(ui + 0x21e0 + 0x110 + i * 4ull, id);
            std::lock_guard lock(store_mutex());
            for (const DefPtr& d : g_defs)
                if (d->kind == KILN_CONTENT_RECIPES && d->id == id) have += " " + d->name;
        }
        // recipe state flags (G38UiPlayData + 0x21e0: HashMap<RecipeId, u8>) of the listed recipes
        std::string flags;
        for (uint16_t i = 0; i < n && i < 16; ++i) {
            uint32_t id = 0;
            rdv(ui + 0x21e0 + 0x110 + i * 4ull, id);
            MapView m;
            uint8_t st = 0xEE;
            bool found = false;
            if (map_view(ui + 0x21e0, &m)) {
                const int64_t sl = map_slot(m, id, &found);
                if (sl >= 0 && found) rdv(reinterpret_cast<uintptr_t>(m.values) + static_cast<uintptr_t>(sl), st);
            }
            char bb[32];
            std::snprintf(bb, sizeof bb, " %08x:%02x", id, st);
            flags += bb;
        }
        LOGI("new content (client diag): hand list state flags:%s", flags.c_str());
        uint32_t va = 0, vb = 0;
        rdv(ui + N.ui_version, va);
        rdv(ui + N.ui_version + 4, vb);
        LOGI("new content (client diag): crafting UI hand list %u recipe(s), new ones:%s; ui versions %08x %08x", n,
             have.empty() ? " none" : have.c_str(), va, vb);
    }
}

void KILN_CALL on_client_pre(const KilnTickInfo* t, void*) {
    // probing owners belongs to the server tick while a server world runs here
    const uintptr_t w = g_api->world(KILN_WORLD_CLIENT);
    if (!w) return;
    client_diag(w);
    sync_world(KILN_WORLD_CLIENT, w);
    item_names_step(w);  // item_name()'s copy (since 0.2.0-dev.32.17): only when the items, the language or a table changed
    missing_prepare_step();  // the lacking set and the null item's copies (once a second, when the index or the registry changed)
    const bool fresh = templates_changed(KILN_WORLD_CLIENT);
    // its own clones only: a clone the hosted server world has is written in the server world's Pre (retry_kitbash)
    if ((fresh || t->step % 50 == 7) && g_ws[KILN_WORLD_CLIENT].world == w && g_ws[KILN_WORLD_CLIENT].ireg)
        retry_kitbash(KILN_WORLD_CLIENT, g_ws[KILN_WORLD_CLIENT]);
    if (t->step % 25 == 0 && !g_api->world(KILN_WORLD_SERVER)) probe_owners(KILN_WORLD_CLIENT);
    if (t->step % 256 == 31 && !g_api->world(KILN_WORLD_SERVER)) flush_recipe_record_soon();  // hosting: the server world's Pre starts it
}

// ============================================================================================= early registration
// A client world's frame (0xa1fae0 on 26430625) steps the prediction world first, then the client world, and the
// prediction world reads the client world's singletons. Registering in the client world's Pre leaves the prediction
// world's first step without the new items, and its programs use ItemRegistryFind's result unchecked
// (apply_armor: docs/re/content.md section 9). So a client world gets the definitions when its item registry finishes
// loading, on the loading screen, whatever world came before it in this process. Each world has its own registry; the
// binding comes from the game's own RegisterSingleton call, so a world at a reused address starts clean.
kiln::RawHook g_regsingleton_hook, g_itemupdate_hook, g_itemfind_hook;
// The continuations, called directly (a plain function pointer). ItemRegistryFind's handler calls through its hook
// object instead (g_itemfind_hook.call): that hook goes in while the game runs, and install() publishes the continuation
// before the detour is reachable, while a global assigned after install() returns would still be null for a job thread
// that enters at once.
using FourArgFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
FourArgFn g_itemupdate_orig = nullptr, g_regsingleton_orig = nullptr;
int64_t g_kind_off = -1;                  // world + world.storage + storage.kind
std::atomic<uintptr_t> g_early_world{0};  // the world being set up or running, of kind g_early_kind
std::atomic<uintptr_t> g_early_ireg{0};   // its item registry
bool g_early_test = false;                // <kiln>/data/content/early-test: the same path on a server world (labs)
uint64_t g_first_step_ms[KILN_WORLD_KINDS] = {};

// ---- ids this game does not know (client world only) ----
// The server sends item ids, not definitions. A client that lacks a mod (or has not received a server's definitions
// yet: they come after the handshake, later than the first steps) gets NULL from the lookup, and the game derefs that.
// A miss in the client world's registry answers a copy of Kiln_Unknown_Item carrying the asked id. Copies are never
// freed (the game keeps the pointers); a definition that arrives later wins, because the registry map is asked first.
// The game's own items outside its registry are not unknown: see g_game_items.
using UnknownMap = std::unordered_map<uint32_t, uintptr_t>;
std::atomic<const UnknownMap*> g_unknown{nullptr};  // immutable, swapped; lookups come from job threads
std::mutex g_unknown_mu;
std::atomic<uintptr_t> g_unknown_reg{0};   // the registry whose misses are answered
std::atomic<uintptr_t> g_unknown_tmpl{0};  // the clone copied per id
uint32_t g_unknown_id = 0;                 // Kiln_Unknown_Item's own id
uintptr_t g_itemfind_fn = 0;
bool g_itemfind_tried = false;             // installed (it stays until the process ends), or failed for good; a checked refusal is tried again
constexpr uint32_t kUnknownProbe = 0x4B494C4E;  // the self-check's id ("KILN"), asked once per world; the null item's own id is kNullItemId

// The game's data holds more keen::ItemInfo resources than its registry lists (test and deprecated items: Armor_Tint_TEST
// 0x4ef84410 and 54 more on client 26430625), and the game asks for some of them. It gets NULL and copes, so these ids get
// NULL here too. Only an id that is no ItemInfo of the game's data is a mod's (a mod this game lacks, a server's
// definitions that have not arrived) and gets the placeholder. Built once: the game's data does not change in a process.
using IdSet = std::unordered_set<uint32_t>;
std::atomic<const IdSet*> g_game_items{nullptr};  // never freed: job threads read it without a lock

bool is_game_item(uint32_t id) {
    const IdSet* s = g_game_items.load(std::memory_order_acquire);
    return s && s->count(id);
}

// The ids of the game's ItemInfo resources, without those a mod serves through kiln.assets. false: not listable (yet).
bool build_game_items(std::string* why) {
    if (g_game_items.load(std::memory_order_acquire)) return true;
    const KilnAssetsApi* a = assets_api();
    if (!a || a->header.size < offsetof(KilnAssetsApi, resource_is_new) + sizeof(void*) || !a->resource_list || !a->resource_is_new) {
        *why = "kiln.assets cannot list the game's resources";
        return false;
    }
    size_t n = 0;
    a->resource_list(KILN_ASSET_TYPE_ITEM_INFO, nullptr, 0, &n);
    std::vector<KilnAssetKey> keys(n);
    if (!n || a->resource_list(KILN_ASSET_TYPE_ITEM_INFO, keys.data(), keys.size(), &n) != KILN_OK) {
        *why = "the game's resource list has no keen::ItemInfo";
        return false;
    }
    auto set = std::make_unique<IdSet>();
    for (const KilnAssetKey& k : keys)
        if (k.part == 0 && !a->resource_is_new(&k)) set->insert(fnv1a(k.guid, 16));
    if (set->empty()) {
        *why = "the game's resource list has no keen::ItemInfo";
        return false;
    }
    const IdSet* expected = nullptr;
    if (g_game_items.compare_exchange_strong(expected, set.get(), std::memory_order_acq_rel)) set.release();
    // answers made before the list was there (an earlier world that could not list it) stop for the game's own ids
    std::lock_guard lock(g_unknown_mu);
    if (const UnknownMap* cur = g_unknown.load(std::memory_order_acquire)) {
        auto* next = new UnknownMap();
        for (const auto& [id, p] : *cur)
            if (!is_game_item(id)) next->emplace(id, p);
        g_unknown.store(next, std::memory_order_release);  // the old map stays: a reader may still hold it
    }
    return true;
}

// ---- the server's item index, the answers' kinds, and the lacking set (null-item) ----
// With its definitions the server sends an index of the items it defines ("@kilnItems": id, mod, display name, and the id of the
// root game item the item is built on). A copy of the null item for an id this registry lacks is then built on that root, so a
// chest piece stays a chest piece on the character and a bow stays a bow, and its description names the item and its mod. Without
// a row (an old server, an item of another loader, an index not yet received) the copy is the template's: a sword, as since dev.29.
struct IndexEntry {
    std::string mod_id, mod_name, item;
    uint32_t root = 0;  // the root game base's id; 0: unknown
    bool operator==(const IndexEntry&) const = default;
};
using IndexMap = std::unordered_map<uint32_t, IndexEntry>;
std::atomic<const IndexMap*> g_missing_index{nullptr};  // immutable, swapped, never freed: job threads read it
constexpr uint32_t kToolNpcFlags = 0x178;  // ItemFlag bits 3 IsBlueprint, 4/5/6 the building tools, 8 IsNpc: the game would use such a base as one
constexpr size_t kMaxIndexRows = 20000, kMaxLacking = 2048, kMaxCopies = 8192;

std::atomic<bool> g_answering{false};  // unknown ids of the client world's registry are answered (the probe passed): the report's Answering flag
std::atomic<bool> g_lacking_overflow{false};
std::atomic<const std::vector<uint32_t>*> g_lacking{nullptr};  // immutable, sorted, never freed: the ids this client lacks (<= kMaxLacking)
std::atomic<uint32_t> g_lacking_gen{0};  // +1 per change of the set or the overflow bit, and at the first set made since answering began (so 0: not made yet)
std::atomic<bool> g_lacking_made{false};
// The set was made in a game that hosts the world (a server world in this process): its own server allows what its client world
// lacks (MissingItemsGate gates only clients that report, and a host never reports), so no input is held back there.
std::atomic<bool> g_lacking_hosted{false};
std::mutex g_prep_mu;                                // the step's own state (below) and the publishing of the set
std::unordered_map<uint32_t, std::string> g_prep_key;  // per id: what its published copy was built from (item, mod, root)
uint64_t g_prep_last = 0;

const IndexEntry* index_entry(uint32_t id) {
    const IndexMap* m = g_missing_index.load(std::memory_order_acquire);
    if (!m) return nullptr;
    const auto it = m->find(id);
    return it == m->end() ? nullptr : &it->second;
}

// The record a copy for `id` is built on: the real item's root game base from the index, else the template. A base that is a
// building tool, a blueprint or an NPC (kToolNpcFlags) is not used: the game would show and use the copy as one.
uintptr_t copy_source(uint32_t id, uintptr_t tmpl) {
    const IndexEntry* e = index_entry(id);
    const Field* flags = L.item.find("flags");
    const uintptr_t reg = g_unknown_reg.load(std::memory_order_relaxed);
    if (!e || !e->root || !flags || !reg) return tmpl;
    const uintptr_t base = g_itemfind_hook.call<uintptr_t>(e->root, reg);
    uint32_t bits = 0;
    if (!base || !rd(base + flags->offset, &bits, std::min<size_t>(flags->bytes, 4)) || (bits & kToolNpcFlags)) return tmpl;
    return base;
}

// A complete record that answers `id`: `source`'s own record (rebased as every clone is) with the null item's id-independent parts
// laid over it: Kiln's icon (the template's objectId), its name tag, its perks (inert) and stack size; the id; the description tag
// (`desc_tag`, or the template's when null); and no caption, lore, hints (the base's texts would mislead). nullptr: no memory near
// `source`, or a blob field out of reach. The caller keeps the pointer for ever: the game keeps its own.
uint8_t* make_copy(uint32_t id, uintptr_t source, const uint8_t* desc_tag) {
    const uintptr_t tmpl = g_unknown_tmpl.load(std::memory_order_acquire);
    if (!tmpl || !source) return nullptr;
    std::vector<uint8_t> t(L.item.size);
    if (!rd(tmpl, t.data(), t.size())) return nullptr;
    auto* p = static_cast<uint8_t*>(near_alloc(source, L.item.size));
    if (!p || !rd(source, p, L.item.size)) return nullptr;
    for (uint32_t o : L.item_relocs)
        if (!rebase(p, source, o)) return nullptr;
    std::memcpy(p + L.i_id, &id, 4);
    std::memcpy(p + L.i_guid, t.data() + L.i_guid, 16);
    const auto from_template = [&](const Field* f) {
        if (f && f->bytes && f->offset + f->bytes <= L.item.size) std::memcpy(p + f->offset, t.data() + f->offset, f->bytes);
    };
    for (int s = 0; s < kTextSlots; ++s) {
        const Field* f = L.item.find(kTextPaths[s]);
        if (!f || f->bytes != 16 || f->offset + 16 > L.item.size) continue;
        if (s == 0) from_template(f);                                                    // name: "Missing mod item"
        else if (s == 2) desc_tag ? static_cast<void>(std::memcpy(p + f->offset, desc_tag, 16)) : from_template(f);  // description
        else std::memset(p + f->offset, 0, 16);                                          // caption, lore, acquisitionHint, the 3 hints
    }
    for (int i = 0; i < 5; ++i) {
        from_template(L.item.find("perkReferences[" + std::to_string(i) + "]"));
        from_template(L.item.find("perkIds[" + std::to_string(i) + "]"));
    }
    from_template(L.item.find("maxStackSize"));  // 65535: the template's definition (define_null_item)
    return p;
}

uintptr_t unknown_make(uint32_t id) {
    const uintptr_t tmpl = g_unknown_tmpl.load(std::memory_order_acquire);
    if (!tmpl) return 0;
    std::lock_guard lock(g_unknown_mu);
    const UnknownMap* cur = g_unknown.load(std::memory_order_acquire);
    if (cur)
        if (auto it = cur->find(id); it != cur->end()) return it->second;
    // Never NULL for an id this hook takes: a copy that cannot be made answers the template's own record (another id, but a
    // complete, inert record), and the next lookup tries again.
    static std::atomic<bool> said{false};
    const auto fallback = [&](const char* why) {
        if (!said.exchange(true)) LOGW("new content: no copy of the null item for 0x%08x (%s): the template's record answers instead", id, why);
        return tmpl;
    };
    if (cur && cur->size() >= kMaxCopies) return fallback("8192 copies exist already");
    const uintptr_t source = copy_source(id, tmpl);
    uint8_t* p = make_copy(id, source, nullptr);
    if (!p && source != tmpl) p = make_copy(id, tmpl, nullptr);
    if (!p) return fallback("no memory near it, or a field out of reach");
    auto* next = cur ? new UnknownMap(*cur) : new UnknownMap();  // the old map stays: a reader may still hold it
    next->emplace(id, reinterpret_cast<uintptr_t>(p));
    g_unknown.store(next, std::memory_order_release);
    if (id != kUnknownProbe)
        LOGW("new content: the game asked the client world's registry for item 0x%08x, which has no definition here (a mod this "
             "game does not have, or a server's definitions that have not arrived): it shows as Missing mod item until then", id);
    return reinterpret_cast<uintptr_t>(p);
}

// Publishes the lacking set (g_prep_mu held); the generation moves when the set or the overflow bit changed, and at the first set
// the step makes (`step`) even when it is empty: the client's report waits for a generation above 0, so it never says "nothing lacks"
// before the set was made.
bool lacking_publish(std::vector<uint32_t> ids, bool overflow, bool step) {
    const std::vector<uint32_t>* cur = g_lacking.load(std::memory_order_acquire);
    const bool same = cur ? *cur == ids : ids.empty();
    const bool was = g_lacking_overflow.exchange(overflow, std::memory_order_acq_rel);
    const bool first = step && !g_lacking_made.exchange(true, std::memory_order_acq_rel);
    if (same && was == overflow && !first) return false;
    if (!same) g_lacking.store(new std::vector<uint32_t>(std::move(ids)), std::memory_order_release);  // the old one stays: a reader may hold it
    g_lacking_gen.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

// The client world's registry is being replaced or is gone: nothing is answered (until unknown_enable's probe passes again) and
// nothing is lacking. `world_gone`: the client world stopped, so the server's index is the last server's and goes too (the next
// server sends its own); a new registry alone keeps it: the server's document may have arrived before the world was set up.
void missing_reset(bool world_gone) {
    std::lock_guard lock(g_prep_mu);
    static const IndexMap none;
    g_answering.store(false, std::memory_order_release);
    lacking_publish({}, false, false);
    g_lacking_made.store(false, std::memory_order_release);
    g_lacking_hosted.store(false, std::memory_order_release);
    g_prep_key.clear();
    g_prepare_wanted.store(false, std::memory_order_relaxed);
    if (world_gone) g_missing_index.store(&none, std::memory_order_release);
}

// ---- the client's input release (null-item Part 6) ----
// While the lacking set is not empty this client holds the game's input at the sample for the attack actions of an item it lacks: the
// server refuses them (Kiln.Gameplay's MissingItemsGate), so there is no swing, draw or shot to correct. kiln.client.game_input asks the
// handler at each sample of an open gate (the HUD, in play, Kiln's UI closed); without that service, or when its hooks cannot go in,
// nothing is subscribed and the server's refusal alone holds. A game that hosts the world holds nothing back: its own server refuses
// its own client nothing (g_lacking_hosted). Subscribed and unsubscribed on the main thread (the client world's Pre, the world's stop),
// which is also the handler's thread; the handler reads the immutable set and calls nothing.
std::mutex g_input_mu;
std::atomic<KilnHandle> g_input_sub{0};

const KilnClientGameInputApi* input_api() {
    static std::atomic<const KilnClientGameInputApi*> t{nullptr};
    static std::atomic<uint64_t> next_try{0};
    if (const KilnClientGameInputApi* a = t.load(std::memory_order_acquire)) return a;
    if (GetTickCount64() < next_try.load(std::memory_order_relaxed)) return nullptr;
    next_try.store(GetTickCount64() + 2000, std::memory_order_relaxed);
    const auto* a = static_cast<const KilnClientGameInputApi*>(
        g_api->service(KilnStr{KILN_CLIENT_GAME_INPUT_SERVICE, std::strlen(KILN_CLIENT_GAME_INPUT_SERVICE)}, KILN_CLIENT_GAME_INPUT_VERSION));
    if (a && (a->header.size < offsetof(KilnClientGameInputApi, unsubscribe) + sizeof(void*) || !a->subscribe || !a->unsubscribe)) a = nullptr;
    t.store(a, std::memory_order_release);
    return a;
}

static_assert(missing::kAttackActions == ((1u << KILN_GAME_ACTION_PRIMARY_ATTACK) | (1u << KILN_GAME_ACTION_SECONDARY_ATTACK)),
              "missing_input.h's attack bits are the game input's primary and secondary attack");

void KILN_CALL input_release(KilnGameInputSample* s, void*) {
    s->release |= missing::attack_release(g_lacking.load(std::memory_order_acquire), s->held_item);
}

void input_sync() {
    const std::vector<uint32_t>* set = g_lacking.load(std::memory_order_acquire);
    const bool want = set && !set->empty() && !g_lacking_hosted.load(std::memory_order_acquire);
    if (want == (g_input_sub.load(std::memory_order_acquire) != 0)) return;
    std::lock_guard lock(g_input_mu);
    const KilnClientGameInputApi* api = input_api();
    if (want) {
        KilnHandle h = 0;
        if (api && api->subscribe(g_owner, &input_release, nullptr, &h) == KILN_OK) {
            g_input_sub.store(h, std::memory_order_release);
            static std::atomic<bool> said{false};
            if (!said.exchange(true))
                LOGI("new content: this game lacks items of the server's: the attack and shoot inputs are released while one is in hand "
                     "(the server refuses them anyway)");
        } else {
            static std::atomic<bool> said{false};
            if (!said.exchange(true))
                LOGW("new content: the game's input service is not available here: an attack with an item this game lacks is refused by the "
                     "server alone (there may be one swing to correct)");
        }
    } else if (const KilnHandle h = g_input_sub.exchange(0, std::memory_order_acq_rel)) {
        if (api) api->unsubscribe(h);
    }
}

// Once a second at most, on the client world's Pre (g_answering and a wish): the lacking set (ids the index names and this registry
// lacks, ids the game asked for that nothing here has), a per-id description for each and a copy built on its root game base
// (copy_source), swapped into g_unknown in one step; then the set is published and its generation moves when it changed.
void missing_prepare_body() {
    if (!g_answering.load(std::memory_order_acquire) || !g_prepare_wanted.load(std::memory_order_relaxed)) return;
    std::lock_guard prep(g_prep_mu);
    const uint64_t now = GetTickCount64();
    if (g_prep_last && now - g_prep_last < 1000) return;
    g_prep_last = now;
    g_prepare_wanted.store(false, std::memory_order_relaxed);
    const uintptr_t reg = g_unknown_reg.load(std::memory_order_acquire), tmpl = g_unknown_tmpl.load(std::memory_order_acquire);
    if (!reg || !tmpl || !g_itemfind_hook) return;
    PhaseTimer pt(PH_MISSING);
    const IndexMap* index = g_missing_index.load(std::memory_order_acquire);
    const UnknownMap* asked = g_unknown.load(std::memory_order_acquire);
    // 1. the lacking set: an id of the index or one the game asked for, that this registry (asked as the game does) lacks
    std::vector<uint32_t> ids;
    const auto consider = [&](uint32_t id) {
        if (id && id != kUnknownProbe && id != kNullItemId && !is_game_item(id) && !g_itemfind_hook.call<uintptr_t>(id, reg)) ids.push_back(id);
    };
    if (index)
        for (const auto& [id, e] : *index) consider(id);
    if (asked)
        for (const auto& [id, p] : *asked) consider(id);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    const bool overflow = ids.size() > kMaxLacking;
    if (overflow) {
        ids.resize(kMaxLacking);
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            LOGW("new content: this game lacks more than %zu of the server's items: the server is told, and it hides them from this client as for a game without Kiln", kMaxLacking);
    }
    // 2. texts and a copy for each id whose item, mod or root changed (or that has no copy yet)
    uint8_t null_guid[16];
    guid_parse(kNullItemGuid, null_guid);
    std::vector<std::pair<uint32_t, uintptr_t>> made;
    size_t existing = asked ? asked->size() : 0;
    for (uint32_t id : ids) {
        const IndexEntry* e = index_entry(id);
        const std::string mod = e ? (e->mod_name.empty() ? e->mod_id : e->mod_name) : std::string();
        const bool known = e && !mod.empty();
        const std::string key = known ? e->item + '\x1f' + mod + '\x1f' + std::to_string(e->root) : (e ? std::to_string(e->root) : std::string("?"));
        const auto prev = g_prep_key.find(id);
        const bool has_copy = asked && asked->count(id);
        if (prev != g_prep_key.end() && prev->second == key && has_copy) continue;
        if (!has_copy && existing + made.size() >= kMaxCopies) continue;
        char purpose[32];
        std::snprintf(purpose, sizeof purpose, "kiln.missing.%08x", id);
        uint8_t tag[16];
        derive_guid(null_guid, purpose, tag);
        TextSet set;
        for (const auto& [lang, tx] : g_missing_langs)
            if (valid_lang(lang)) set[lang] = known ? missing::format(tx.from, e->item, mod, id) : missing::format(tx.from_unknown, "", "", id);
        set_texts(fnv1a(tag, 16), set);
        const uintptr_t source = copy_source(id, tmpl);
        uint8_t* p = make_copy(id, source, tag);
        if (!p && source != tmpl) p = make_copy(id, tmpl, tag);
        if (!p) continue;  // the game's own lookup answers the template's record meanwhile (unknown_make's fallback)
        made.emplace_back(id, reinterpret_cast<uintptr_t>(p));
        g_prep_key[id] = key;
    }
    if (!made.empty()) {
        std::lock_guard lock(g_unknown_mu);  // the latest map: an answer made meanwhile stays
        const UnknownMap* cur = g_unknown.load(std::memory_order_acquire);
        auto* next = cur ? new UnknownMap(*cur) : new UnknownMap();
        for (const auto& [id, p] : made) (*next)[id] = p;
        g_unknown.store(next, std::memory_order_release);
    }
    // 3. the set (and whether this game hosts the world: then no input is held back, input_sync)
    KilnSessionInfo si{};
    si.size = sizeof si;
    g_lacking_hosted.store(g_api->session(&si) == KILN_OK && si.worlds[KILN_WORLD_SERVER] != 0, std::memory_order_release);
    const size_t n = ids.size();
    if (lacking_publish(std::move(ids), overflow, true) || !made.empty())
        LOGI("new content: this game lacks %zu item id(s) of the server's (server index %s): %zu answer(s) built or refreshed", n,
             index ? "received" : "not received", made.size());
}

void missing_prepare_step() {
    missing_prepare_body();
    input_sync();  // after the set: it follows the set's being empty or not
}

uintptr_t __fastcall hk_itemfind(uint32_t id, uintptr_t reg) {
    // the hook object's continuation, published before the detour is reachable (a job thread may enter while install() runs)
    const uintptr_t r = g_itemfind_hook.call<uintptr_t>(id, reg);
    if (r || !id || reg != g_unknown_reg.load(std::memory_order_relaxed)) return r;
    if (const UnknownMap* m = g_unknown.load(std::memory_order_acquire))
        if (auto it = m->find(id); it != m->end()) return it->second;
    if (is_game_item(id)) return 0;  // the game's own item outside its registry: NULL, as without Kiln
    return unknown_make(id);
}

// ---- the item lookup hook, on first need (GitHub issue 39) ----
// ItemRegistryFind is among the game's hottest functions (478 call sites, job threads), and other loaders' mods hook it
// too (Quick Deposit). Only an id that the client world's registry lacks needs Kiln there, and only two things bring one:
// this game joined someone else's server (no server world here: the server may send items of mods this game does not
// have, and its definitions arrive after the first steps), or mods here define items (one defined while the world runs
// can reach the client world before its registry has it). So the hook goes in when a client world's item registry
// finishes loading, on the loading screen where the install's short stop of the other threads is not seen, and only
// when one of the two holds; a host without item mods never hooks it. Once in, it stays until the process ends.
// How it is installed follows the gameplay hooks' rule (kiln.hooks' typed_install_ready: no live world of any kind):
//  - no world runs in the process (a join: no server world, and its client world is still loading; the prediction
//    world only steps inside the client world's frame): the plain installer, as dev.28 installed this hook at boot.
//    The checked one refuses on PCs where Kiln cannot open every thread, and a refusal would cost the placeholder on
//    the join that needs it.
//  - a world runs (a host: the server world's job threads call the lookup; or the client world already steps when the
//    early registration is off): the checked installer, as quests/roster.cpp uses it: kiln.hooks' mid2_checked places
//    the physical detour, refusing before any byte is written while a thread cannot be shown to be outside the bytes
//    it replaces, and the raw link joins that target without writing. Refused: no hook and no placeholder in this
//    world; the next world's registry load tries again.
size_t mod_items() {
    std::lock_guard lock(store_mutex());
    size_t n = 0;
    for (const DefPtr& d : g_defs) n += d->kind == KILN_CONTENT_ITEMS && !d->internal;
    return n;
}

void itemfind_place(KilnRegisters&) {}  // the checked placer's mid link: it only places the detour, then goes

enum class FindInstall { ok, unchecked, failed };  // unchecked: the checked install was refused, nothing was written

FindInstall itemfind_install(bool world_runs, std::string* why) {
    static const char kLabel[] = "content/ItemRegistryFind";
    const auto raw = [&] {
        if (g_itemfind_hook.install(g_api, g_owner, g_itemfind_fn, reinterpret_cast<void*>(&hk_itemfind), kLabel)) return true;
        *why = g_itemfind_hook.error() ? g_itemfind_hook.error() : "kiln.hooks refused the hook";
        return false;
    };
    if (!world_runs) return raw() ? FindInstall::ok : FindInstall::failed;
    kiln::MidHook2 placer;
    if (!placer.install_checked(g_api, g_owner, g_itemfind_fn, &itemfind_place, kLabel)) {
        *why = placer.error() ? placer.error() : "the checked installation was refused";
        return FindInstall::unchecked;
    }
    const bool ok = raw();  // the target has its detour now: the link joins its chain without writing a game byte
    placer.revoke();
    return ok ? FindInstall::ok : FindInstall::failed;
}

// The client world's registry is complete (unknown_enable): whether the lookup is hooked for it, installing it on first
// need. One kiln.log line per world says which and why.
bool itemfind_hooked(WorldState& ws) {
    if (g_no_answers) return false;  // <kiln>/data/content/no-unknown-items: the null item stays defined, nothing answers with it
    const char* w = wname(g_early_kind);
    if (ws.find_decided) {
        if (!g_itemfind_hook && !ws.find_late_said && mod_items() > ws.find_items) {
            ws.find_late_said = true;
            LOGI("new content: %s world: an item was defined while this world runs and the game's item lookup is not hooked: "
                 "its Missing mod item placeholder starts with the next world", w);
        }
        return static_cast<bool>(g_itemfind_hook);
    }
    ws.find_decided = true;
    const size_t items = ws.find_items = mod_items();
    if (g_itemfind_hook) {
        LOGI("new content: %s world: the game's item lookup is hooked (%s)", w,
             g_early_test ? "at boot: <kiln>/data/content/early-test" : "since an earlier world of this game");
        return true;
    }
    if (g_itemfind_tried) {
        LOGI("new content: %s world: the game's item lookup is not hooked (it could not be hooked earlier); an unknown item id stays NULL", w);
        return false;
    }
    KilnSessionInfo si{};
    si.size = sizeof si;
    const bool known = g_api->session(&si) == KILN_OK;
    const bool hosts = si.worlds[KILN_WORLD_SERVER] != 0;
    bool world_runs = !known;  // without the session's answer, as if a world ran: the checked installer
    for (uintptr_t x : si.worlds) world_runs |= x != 0;
    if (hosts && !items) {
        LOGI("new content: %s world: the game's item lookup is not hooked (this game hosts its world and no mod defines items, so "
             "no unknown item id can reach it)", w);
        return false;
    }
    std::string why;
    const FindInstall rc = itemfind_install(world_runs, &why);
    if (rc == FindInstall::unchecked) {  // nothing written: the next world's registry load tries again
        LOGW("new content: %s world: the Missing mod item placeholder is off for this world: the game's item lookup could not be "
             "hooked because the install could not be checked while a world runs (%s); the next world's registry load tries again",
             w, why.c_str());
        return false;
    }
    g_itemfind_tried = true;
    if (rc == FindInstall::failed) {
        LOGW("new content: %s world: the game's item lookup could not be hooked (%s); an unknown item id stays NULL", w, why.c_str());
        return false;
    }
    const char* how = world_runs ? "checked install: a world runs" : "no world runs yet";
    if (!hosts)
        LOGI("new content: %s world: the game's item lookup is hooked now (this game joined a server, which may send items of "
             "mods this game does not have: they show as Missing mod item; %s)", w, how);
    else
        LOGI("new content: %s world: the game's item lookup is hooked now (mods here define %zu item(s): one this world's "
             "registry does not have yet shows as Missing mod item; %s)", w, items, how);
    return true;
}

// The registry is complete here: every item of the game's registry is in it, so a miss is an item outside it.
void unknown_enable(WorldState& ws) {
    if (g_no_answers || !g_unknown_id || !g_itemfind_fn) return;  // no answers: no-unknown-items, no symbol, or the template was refused
    const auto it = ws.items.find(g_unknown_id);
    if (it == ws.items.end()) return;
    if (!itemfind_hooked(ws) || g_unknown_reg.load() == ws.ireg) return;
    std::string why;
    const bool listed = build_game_items(&why);  // before the first answer in this registry
    if (g_unknown_tmpl.exchange(it->second) != it->second) {  // the base item moved: copies of the old clone go out of use
        std::lock_guard lock(g_unknown_mu);
        g_unknown.store(nullptr, std::memory_order_release);
    }
    g_unknown_reg.store(ws.ireg);
    const auto find = reinterpret_cast<uintptr_t(__fastcall*)(uint32_t, uintptr_t)>(g_itemfind_fn);  // the hooked entry
    uint32_t back = 0;
    const uintptr_t got = find(kUnknownProbe, ws.ireg);
    if (got) rdv(got + L.i_id, back);
    if (back != kUnknownProbe) {
        LOGW("new content: the self-check of unknown item ids failed (lookup = %p); an unknown id stays NULL", reinterpret_cast<void*>(got));
        return;
    }
    LOGI("new content: unknown item ids are answered in this registry (%p; self-check through the game's lookup: ok)", reinterpret_cast<void*>(ws.ireg));
    g_answering.store(true, std::memory_order_release);  // the client's report says so; the lacking set is made in the next Pre (missing_prepare_step)
    g_prepare_wanted.store(true, std::memory_order_relaxed);
    if (!listed) {
        LOGI("new content: the game's own items outside its registry are not known (%s): such an id would answer the null item too", why.c_str());
        return;
    }
    // The game's items this registry lacks, and one of them through the game's lookup: NULL, as without Kiln.
    const IdSet& game = *g_game_items.load(std::memory_order_acquire);
    size_t outside = 0;
    uint32_t sample = 0;
    for (uint32_t id : game)
        if (!g_itemfind_hook.call<uintptr_t>(id, ws.ireg) && (++outside, !sample || id < sample)) sample = id;
    if (!outside)
        LOGI("new content: all %zu keen::ItemInfo resources of the game are in this registry", game.size());
    else if (const uintptr_t r = find(sample, ws.ireg); !r)
        LOGI("new content: %zu of the game's %zu keen::ItemInfo resources are not in this registry; they stay NULL as in the game "
             "(self-check with 0x%08x: ok)", outside, game.size(), sample);
    else
        LOGW("new content: the game's item 0x%08x is not in this registry and its lookup answered %p, not NULL as in the game",
             sample, reinterpret_cast<void*>(r));
}

bool g_in_update_hook = false;  // early_sync is on the stack (the registry's thread)

// One line per world: when the definitions went in, relative to that world's first step.
void note_registered(uint32_t kind, uintptr_t world, WorldState& ws) {
    if (ws.registered_ms) return;
    ws.registered_ms = GetTickCount64();
    const size_t items = ws.items.size() - (g_unknown_id && ws.items.count(g_unknown_id) ? 1 : 0);
    if (g_api->world(kind) != world)
        LOGI("new content: %s world %p: definitions registered BEFORE its first step, when its item registry finished loading "
             "(%llu ms after the world was set up): %zu item(s), %zu recipe(s)",
             wname(kind), reinterpret_cast<void*>(world), static_cast<unsigned long long>(ws.registered_ms - ws.bound_ms), items, ws.recipes.size());
    else if (kind == KILN_WORLD_SERVER)
        LOGI("new content: server world %p: definitions registered %llu ms after its first step (it loads its registries while it "
             "steps, before the save is read; %s): %zu item(s), %zu recipe(s)",
             reinterpret_cast<void*>(world), static_cast<unsigned long long>(g_first_step_ms[kind] ? ws.registered_ms - g_first_step_ms[kind] : 0),
             g_in_update_hook ? "at registry load" : "in its Pre", items, ws.recipes.size());
    else
        LOGW("new content: %s world %p: definitions registered %llu ms AFTER its first step (the early hook did not run): %zu item(s), %zu recipe(s)",
             wname(kind), reinterpret_cast<void*>(world), static_cast<unsigned long long>(g_first_step_ms[kind] ? ws.registered_ms - g_first_step_ms[kind] : 0), items, ws.recipes.size());
    LOGI("near memory: %s", near_alloc_report().c_str());
}

// The game registered the item registry of a new world (RegisterSingleton, in its world set-up).
void early_bind(uintptr_t world, uintptr_t ireg) {
    KilnSessionInfo si{};
    si.size = sizeof si;
    g_api->session(&si);
    g_unknown_reg.store(0);  // the next registry is still empty: its misses are not unknown ids yet
    missing_reset(false);
    g_early_ireg.store(0);
    g_early_world.store(world);
    reset_ws(g_early_kind, world, si.sessions[g_early_kind] + 1);
    g_ws[g_early_kind].early = true;
    g_ws[g_early_kind].bound_ms = GetTickCount64();
    g_early_ireg.store(ireg);
    LOGI("new content: %s world %p is being set up (session %u next): its item registry is %p; definitions go in when it finishes loading",
         wname(g_early_kind), reinterpret_cast<void*>(world), si.sessions[g_early_kind] + 1, reinterpret_cast<void*>(ireg));
}

uintptr_t __fastcall hk_regsingleton(uintptr_t world, uintptr_t name, uintptr_t object, uintptr_t options) {
    const uintptr_t r = g_regsingleton_orig(world, name, object, options);
    if (!(r & 0xFF) || !world || !object) return r;
    struct GameStr {
        const char* ptr;
        uint64_t len;
    } s{};
    static const char kItem[] = "g38_items::ItemRegistry";
    char text[sizeof kItem] = {};
    if (!rd(name, &s, sizeof s) || s.len != sizeof kItem - 1 || !rd(reinterpret_cast<uintptr_t>(s.ptr), text, sizeof kItem - 1) ||
        std::memcmp(text, kItem, sizeof kItem - 1) != 0)
        return r;
    // Any world's new registry: at the old client registry's address (the allocator reuses it, a hosted server world first
    // of all) its misses are not ours to answer.
    uintptr_t expected = object;
    if (g_unknown_reg.compare_exchange_strong(expected, 0)) missing_reset(false);
    uint8_t kind = 0xFF;
    if (rdv(world + g_kind_off, kind) && kind == g_early_kind) early_bind(world, object);
    return r;
}

void early_sync() {
    try {
        const uintptr_t w = g_early_world.load();
        if (!w) return;
        if (!g_early_test && g_api->world(g_early_kind) == w) return;  // it runs: its Pre takes over
        const WorldState& ws = g_ws[g_early_kind];
        if (ws.world == w && ws.done == g_version.load()) return;
        g_in_update_hook = true;
        sync_world(g_early_kind, w);
        g_in_update_hook = false;
    } catch (...) {
        g_in_update_hook = false;
        // /EHa also routes hardware faults here: match the outer SEH guard and stop frame-by-frame retries.
        if (g_early_ireg.exchange(0))
            LOGE("new content: exception in the early registration; early registration disabled; the world's first Pre tries again");
    }
}

void early_sync_guarded() {
    __try {
        early_sync();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_early_ireg.store(0);
        LOGE("new content: the early registration faulted (0x%08lx); the world's first Pre tries again", GetExceptionCode());
    }
}

// Every frame of every registry (the client world's, the hosted server world's, the game's menu one): one compare.
uintptr_t __fastcall hk_itemupdate(uintptr_t ireg, uintptr_t a, uintptr_t b, uintptr_t c) {
    const uintptr_t r = g_itemupdate_orig(ireg, a, b, c);
    if (ireg == g_early_ireg.load(std::memory_order_relaxed)) early_sync_guarded();
    return r;
}

// A world's first step, before its first Pre. Last chance for the prediction world's first step, and the log line.
void world_started(const KilnWorldEvent& ev) {
    {
        std::lock_guard lock(g_text_mu);
        // The private helper refuses every operation once a world has run: no boot generation can abort now.
        // Only the undo records go; published text entries/maps and content definitions keep their existing lifetimes.
        g_boot_text_undo.clear();
    }
    g_first_step_ms[ev.kind] = GetTickCount64();
    if (ev.kind == KILN_WORLD_SERVER || g_api->side() != KILN_SIDE_CLIENT) return;
    const uintptr_t cw = ev.kind == KILN_WORLD_CLIENT ? ev.world : g_early_world.load();
    if (cw) sync_world(KILN_WORLD_CLIENT, cw);
    const WorldState& ws = g_ws[KILN_WORLD_CLIENT];
    const size_t items = ws.items.size() - (g_unknown_id && ws.items.count(g_unknown_id) ? 1 : 0);
    if (cw && ws.world == cw && ws.registered_ms)
        LOGI("new content: %s world %p first step (session %u): the client world's registry got the definitions %llu ms before it: %zu item(s), %zu recipe(s)",
             wname(ev.kind), reinterpret_cast<void*>(ev.world), ev.session, static_cast<unsigned long long>(g_first_step_ms[ev.kind] - ws.registered_ms), items, ws.recipes.size());
    else
        LOGW("new content: %s world %p first step (session %u): the definitions are NOT in the client world's registry yet; unknown ids answer Missing mod item if the template is in",
             wname(ev.kind), reinterpret_cast<void*>(ev.world), ev.session);
}

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (!ev || ev->kind >= KILN_WORLD_KINDS) return;
    if (ev->event == KILN_WORLD_STARTED) {
        world_started(*ev);
        return;
    }
    if (ev->event == KILN_WORLD_STOPPING && g_ws[ev->kind].world == ev->world) {
        LOGI("new content: the %s world stops: its registries go with it (definitions are kept for the next world)", wname(ev->kind));
        if (ev->kind == g_early_kind) {
            // the world is still intact and its teardown may ask: unknown ids stay answered until a new registry appears
            // (hk_regsingleton); without that hook nothing would ever stop answering at this address
            if (!g_regsingleton_hook) g_unknown_reg.store(0);
            missing_reset(true);  // nothing is lacking in a world that is gone, and its server's index goes with it
            input_sync();         // and nothing is held back in the input
            g_early_ireg.store(0);
            g_early_world.store(0);
        }
        reset_ws(ev->kind, 0, 0);
    }
    if (ev->event == KILN_WORLD_STOPPING && ev->kind == KILN_WORLD_CLIENT) item_names_world_stops(ev->world);
    if (ev->event == KILN_WORLD_STOPPING && ev->kind == KILN_WORLD_SERVER) {
        // its claims on clones end for client worlds set up after this (server_claim_live)
        KilnSessionInfo si{};
        si.size = sizeof si;
        const uint32_t client = g_api->session(&si) == KILN_OK ? si.sessions[KILN_WORLD_CLIENT] : UINT32_MAX;  // unknown: none
        const uint64_t mine = (static_cast<uint64_t>(ev->session) << 32) | client;
        uint64_t cur = g_server_stop.load(std::memory_order_relaxed);
        while (ev->session > static_cast<uint32_t>(cur >> 32) &&
               !g_server_stop.compare_exchange_weak(cur, mine, std::memory_order_acq_rel)) {
        }
    }
    if (ev->event == KILN_WORLD_STOPPING) g_first_step_ms[ev->kind] = 0;
}

// ============================================================================================= client hooks ====
kiln::RawHook g_loca_hook, g_locarec_hook, g_uitex_hook, g_all_hook;

struct LocaRecResult {  // the game's Result<const LocaTagResource*>
    uint8_t error;
    uint8_t pad[3];
    uint32_t zero;
    const uint8_t* rec;
};

void note_pool(void* pool);  // game texts (below): the LocaPool the game looks its texts up in
void lang_pool_seen(const void* pool);  // text languages (below): the row content.text_language once the pool is seen

LocaRecResult* __fastcall hk_locarec(LocaRecResult* out, void* pool, uint32_t id) {
    note_pool(pool);
    if (id)
        if (const TextView* t = text_for(id, pool); t && t->rec) {
            g_loca_hits.fetch_add(1, std::memory_order_relaxed);
            out->error = 0;
            out->zero = 0;
            out->rec = t->rec;
            return out;
        }
    return g_locarec_hook.call<LocaRecResult*>(out, pool, id);
}

struct LocaResult {  // the game's Result<StringView>
    uint8_t error;
    uint8_t pad[3];
    uint32_t zero;
    const char* text;
    uint64_t len;
};

LocaResult* __fastcall hk_loca(LocaResult* out, void* pool, uint32_t id) {
    g_loca_calls.fetch_add(1, std::memory_order_relaxed);
    note_pool(pool);
    if (g_loca_trace.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_trace_mu);
        if (g_trace_ids.size() < 4096 && std::find(g_trace_ids.begin(), g_trace_ids.end(), id) == g_trace_ids.end())
            g_trace_ids.push_back(id);
    }
    if (id)
        if (const TextView* t = text_for(id, pool)) {
            g_loca_hits.fetch_add(1, std::memory_order_relaxed);
            out->error = 0;
            out->zero = 0;
            out->text = t->p;
            out->len = t->n;
            return out;
        }
    return g_loca_hook.call<LocaResult*>(out, pool, id);
}

// ============================================================================================= shown items =====
// The game's shown-item swap (shown_self.h; docs/re/building.md "In an inventory"): the client names and draws an item with a
// building-tool flag as the tool the flag stands for, from the tool's id written into the code, in three places. A new item the
// game would show as its root base (a copy of the Construction Hammer) is shown as itself there. Only the game's UI thread runs
// these; g_shown_roots is read without a lock.
kiln::RawHook g_shown_hook;
kiln::MidHook2 g_shown_tooltip_hook, g_shown_presentation_hook;
std::atomic<uint64_t> g_shown_fixed{0};  // answers changed (diagnostics: content's status line)

bool shown_read_id(uint64_t p, uint32_t* out) { return rd(static_cast<uintptr_t>(p), out, 4); }

// content/ItemShown (the item view helper, `{item, name tag, description tag, present}* (out, ItemInfo*)`), after the game's
// answer: a swap of a new item to its root base becomes no swap, and the callers name, describe and draw the item itself.
void item_shown_after(shown::Identity* out, const uint8_t* item) {
    if (!out || !item || !out->present || g_shown_roots.empty()) return;
    uint32_t id = 0;
    if (!rd(reinterpret_cast<uintptr_t>(item) + L.i_id, &id, 4)) return;
    if (shown::fix_identity(g_shown_roots, id, out)) g_shown_fixed.fetch_add(1, std::memory_order_relaxed);
}

shown::Identity* __fastcall hk_item_shown(shown::Identity* out, const uint8_t* item) {
    shown::Identity* r = g_shown_hook.call<shown::Identity*>(out, item);
    item_shown_after(r, item);
    return r;
}

// content/ItemShownTooltip: the tooltip after its tool lookup, at the store before `test rsi, rsi`: rsi the ItemInfo looked up
// for the tool (or null), r14 the item's (sigdb's pattern pins both, and the site's own id compare at +0).
void hk_shown_tooltip(KilnRegisters& r) {
    const uint64_t to = shown::fix_shown(g_shown_roots, r.rsi, r.r14, &shown_read_id);
    if (to != r.rsi) g_shown_fixed.fetch_add(1, std::memory_order_relaxed);
    r.rsi = static_cast<uintptr_t>(to);
}

// content/ItemShownPresentation: the item presentation constructor (tools/MaterialPreview) after its tool lookup, at the store
// before `test rdi, rdi`: rdi the ItemInfo looked up for the tool (or null), rsi the item's.
void hk_shown_presentation(KilnRegisters& r) {
    const uint64_t to = shown::fix_shown(g_shown_roots, r.rdi, r.rsi, &shown_read_id);
    if (to != r.rdi) g_shown_fixed.fetch_add(1, std::memory_order_relaxed);
    r.rdi = static_cast<uintptr_t>(to);
}

// ============================================================================================= game texts ======
// text() / text_info(): the game's own text of a loca tag id, in the language the game shows now (the row content.text).
// The game has one LocaPool (made once at app start, docs/re/content.md section 8.1); the loca hooks above see it on
// every lookup and keep it here. text() calls the lookup the way the UI does: the hook's answer for Kiln's own tags
// first, then the game's function (the continuation of the hook). Thread: the game client's main thread only. The game
// switches the pool's language there (0x1216b60 from the settings, which reloads the language table), and its own UI
// looks texts up there every frame; another thread could read a table while it is replaced. Nothing is cached: each
// call reads the pool's language and asks the game, so a language change applies at the next call.
std::atomic<void*> g_loca_pool{nullptr};
std::atomic<uint32_t> g_main_tid{0};      // the game client's main thread, once seen
std::atomic<bool> g_text_announced{false};  // the row says available
uint32_t g_text_reason = KILN_CAP_REASON_SERVICE_MISSING;  // why text() is off (set at boot; kiln_plugin_main's thread)
std::string g_text_off = "kiln.content's registries are not available on this build";
bool g_text_on = false;                    // the loca hooks are in: text() can work once the pool is seen
constexpr size_t kMaxText = 1u << 20;      // a longer "text" is not one (a broken result)

const char* const kTextRow = "content.text";
const char* const kTextWaiting = "waits for the game's first text lookup (its UI starts right after boot)";
const char* const kTextOn = "the game's texts in the player's language (game client, main thread)";

void text_row(uint32_t state, uint32_t reason, const std::string& text) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    if (caps && caps->report)
        caps->report(g_owner, KilnStr{kTextRow, std::strlen(kTextRow)}, state, reason, KilnStr{text.data(), text.size()});
}

void note_pool(void* pool) {
    if (!pool || g_loca_pool.load(std::memory_order_relaxed) == pool) return;
    g_loca_pool.store(pool, std::memory_order_release);
    // once per process: the row goes from pending to available (kiln.caps takes a report from any thread)
    if (g_text_on && !g_text_announced.exchange(true)) text_row(KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, kTextOn);
    lang_pool_seen(pool);  // content.text_language (since 0.2.0-dev.32.17), once
}

// kiln.ui (client), only for its UI thread id (screen(), any thread): the main thread in the main menu, where no
// client world steps yet. Looked up again every 2 s while it is missing.
const KilnUiApi* ui_api() {
    static std::atomic<const KilnUiApi*> t{nullptr};
    static std::atomic<uint64_t> next_try{0};
    if (const KilnUiApi* a = t.load(std::memory_order_acquire)) return a;
    if (GetTickCount64() < next_try.load(std::memory_order_relaxed)) return nullptr;
    next_try.store(GetTickCount64() + 2000, std::memory_order_relaxed);
    const auto* a = static_cast<const KilnUiApi*>(g_api->service(KilnStr{KILN_UI_SERVICE, std::strlen(KILN_UI_SERVICE)}, 1));
    if (a && (a->header.size < offsetof(KilnUiApi, screen) + sizeof(void*) || !a->screen)) a = nullptr;
    t.store(a, std::memory_order_release);
    return a;
}

// The calling thread is the game client's main thread: the client world's thread, or kiln.ui's UI thread.
bool on_main_thread() {
    const uint32_t tid = static_cast<uint32_t>(GetCurrentThreadId());
    if (const uint32_t known = g_main_tid.load(std::memory_order_relaxed)) return known == tid;
    bool yes = g_api->on_world_thread(KILN_WORLD_CLIENT);
    if (!yes)
        if (const KilnUiApi* ui = ui_api()) {
            KilnUiScreen sc{};
            sc.size = sizeof sc;
            yes = ui->screen(&sc) == KILN_OK && sc.ui_thread != 0 && sc.ui_thread == tid;
        }
    if (yes) g_main_tid.store(tid, std::memory_order_relaxed);
    return yes;
}

uint32_t pool_language(const void* pool) {
    uint32_t lang = 0;
    if (pool && g_loca_lang_off) rd(reinterpret_cast<uintptr_t>(pool) + static_cast<uintptr_t>(g_loca_lang_off), &lang, 4);
    return lang;
}

// The game's lookup, guarded (no C++ objects in this frame: SEH).
bool call_lookup(void* pool, uint32_t id, LocaResult* r) {
    __try {
        g_loca_hook.call<LocaResult*>(r, pool, id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Boot (kiln_plugin_main, after nc_boot): the row, before any mod loads.
void text_boot() {
    if (g_api->side() != KILN_SIDE_CLIENT) {
        g_text_on = false;
        g_text_reason = KILN_CAP_REASON_WRONG_SIDE;
        g_text_off = "game client only: a dedicated server has no texts and no text lookup";
    }
    if (!g_text_on) {
        text_row(KILN_CAP_UNAVAILABLE, g_text_reason, g_text_off);
        return;
    }
    if (g_loca_pool.load(std::memory_order_acquire) && !g_text_announced.exchange(true)) {
        text_row(KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, kTextOn);
        return;
    }
    if (!g_text_announced.load()) text_row(KILN_CAP_PENDING, KILN_CAP_REASON_SESSION, kTextWaiting);
}

}  // namespace

// ---- kiln.internal.registry v7's members (null-item): outside the anonymous namespace, the registry service calls them ----
uint64_t missing_state() {
    return (g_answering.load(std::memory_order_acquire) ? 1ull : 0ull) | (g_lacking_overflow.load(std::memory_order_acquire) ? 2ull : 0ull) |
           (static_cast<uint64_t>(g_lacking_gen.load(std::memory_order_acquire)) << 32);
}

KilnResult missing_prepare_ask() {
    g_prepare_wanted.store(true, std::memory_order_relaxed);
    return KILN_OK;
}

KilnResult missing_list_ids(uint32_t* ids, uint32_t cap, uint32_t* count) {
    if (!count || (!ids && cap)) return KILN_ERR_INVALID_ARGUMENT;
    const std::vector<uint32_t>* v = g_lacking.load(std::memory_order_acquire);
    const uint32_t n = v ? static_cast<uint32_t>(v->size()) : 0;
    *count = n;
    if (n > cap) return KILN_ERR_BUFFER_TOO_SMALL;
    if (n) std::memcpy(ids, v->data(), n * sizeof(uint32_t));
    return KILN_OK;
}

// The server's "@kilnItems" (format 1): {"mods": [{"id", "name"}], "items": [[id, mod index or -1, display name, root id]]}. A row
// that is not that is ignored; names are cut to 64 bytes. An identical index publishes nothing (a content resend sends it again).
KilnResult missing_index_set(const char* text, size_t len) {
    if (!text && len) return KILN_ERR_INVALID_ARGUMENT;
    try {
        const json doc = json::parse(text, text + len, nullptr, false);
        if (doc.is_discarded() || !doc.is_object()) return KILN_ERR_INVALID_ARGUMENT;
        const auto fmt = doc.find("format");
        if (fmt == doc.end() || !fmt->is_number_integer() || fmt->get<int64_t>() != 1) return KILN_ERR_INVALID_ARGUMENT;
        const auto str = [](const json& o, const char* key) {
            const auto it = o.is_object() ? o.find(key) : o.end();
            return o.is_object() && it != o.end() && it->is_string() ? missing::clean(it->get<std::string>()) : std::string();
        };
        std::vector<std::pair<std::string, std::string>> mods;  // id, name
        if (const auto it = doc.find("mods"); it != doc.end() && it->is_array())
            for (const json& m : *it) {
                std::string id = str(m, "id"), name = str(m, "name");
                mods.emplace_back(id, name.empty() ? id : name);
            }
        auto next = std::make_unique<IndexMap>();
        if (const auto it = doc.find("items"); it != doc.end() && it->is_array())
            for (const json& r : *it) {
                if (next->size() >= kMaxIndexRows) break;
                if (!r.is_array() || r.size() != 4 || !r[0].is_number_unsigned() || !r[1].is_number_integer() || !r[2].is_string() ||
                    !r[3].is_number_unsigned())
                    continue;
                const uint64_t id = r[0].get<uint64_t>(), root = r[3].get<uint64_t>();
                if (!id || id > UINT32_MAX || root > UINT32_MAX || id == kNullItemId) continue;
                IndexEntry e;
                e.item = missing::clean(r[2].get<std::string>());
                e.root = static_cast<uint32_t>(root);
                if (const int64_t mi = r[1].get<int64_t>(); mi >= 0 && static_cast<size_t>(mi) < mods.size())
                    e.mod_id = mods[static_cast<size_t>(mi)].first, e.mod_name = mods[static_cast<size_t>(mi)].second;
                next->emplace(static_cast<uint32_t>(id), std::move(e));
            }
        const IndexMap* cur = g_missing_index.load(std::memory_order_acquire);
        if (cur ? *cur == *next : next->empty()) return KILN_OK;
        const size_t rows = next->size();
        g_missing_index.store(next.release(), std::memory_order_release);  // the old map stays: a reader may still hold it
        g_prepare_wanted.store(true, std::memory_order_relaxed);
        LOGI("new content: the server's item index: %zu item(s) it defines", rows);
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INVALID_ARGUMENT;
    }
}

KilnResult nc_text(uint32_t id, std::string* out) {
    out->clear();
    if (!g_text_on) return KILN_ERR_UNAVAILABLE;
    void* pool = g_loca_pool.load(std::memory_order_acquire);
    if (!pool) return KILN_ERR_UNAVAILABLE;
    if (!on_main_thread()) return KILN_ERR_WRONG_THREAD;
    if (!id) return KILN_ERR_NOT_FOUND;
    if (const TextView* t = text_for(id, pool)) {  // Kiln's own tags, in the pool's language (as hk_loca answers them)
        out->assign(t->p, static_cast<size_t>(t->n));
        return KILN_OK;
    }
    LocaResult r{};
    if (!call_lookup(pool, id, &r)) return KILN_ERR_INTERNAL;
    if (r.error == 3) return KILN_ERR_UNAVAILABLE;  // "Loading": the English table is not loaded yet
    if (r.error) return KILN_ERR_NOT_FOUND;         // 0x1f "Unknown Tag Id", 0x12 id 0
    if (!r.len) return KILN_OK;
    if (!r.text || r.len > kMaxText) return KILN_ERR_INTERNAL;
    std::string s(static_cast<size_t>(r.len), '\0');
    if (!rd(reinterpret_cast<uintptr_t>(r.text), s.data(), s.size())) return KILN_ERR_INTERNAL;
    *out = std::move(s);
    return KILN_OK;
}

void nc_text_info(KilnContentTextInfo* out) {
    void* pool = g_loca_pool.load(std::memory_order_acquire);
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    std::string detail;
    if (!g_text_on) {
        out->state = KILN_CAP_UNAVAILABLE;
        out->reason = g_text_reason;
        detail = g_text_off;
    } else if (!pool) {
        out->state = KILN_CAP_PENDING;
        out->reason = KILN_CAP_REASON_SESSION;
        detail = kTextWaiting;
    } else {
        out->state = KILN_CAP_AVAILABLE;
        detail = kTextOn;
        out->language = pool_language(pool);
        std::lock_guard lock(g_text_mu);
        load_languages();
        if (out->language < g_lang_keys.size()) {
            const std::string& k = g_lang_keys[out->language];
            std::memcpy(out->language_key, k.data(), std::min(k.size(), sizeof out->language_key - 1));
        }
    }
    std::memcpy(out->detail, detail.data(), std::min(detail.size(), sizeof out->detail - 1));
}

void nc_text_boot() {
    text_boot();
    text_language_boot();  // content.text_language and content.item_names (since 0.2.0-dev.32.17)
}

KilnResult KILN_CALL nc_text_api(uint32_t id, char* buf, size_t cap, size_t* len) {
    if (len) *len = 0;
    std::string text;
    if (KilnResult rc = nc_text(id, &text)) return rc;
    if (len) *len = text.size();
    if (buf && cap) {
        const size_t n = std::min(text.size(), cap - 1);
        std::memcpy(buf, text.data(), n);
        buf[n] = 0;
    }
    return buf && cap > text.size() ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL nc_text_info_api(KilnContentTextInfo* out) {
    if (!out || out->size < sizeof(KilnContentTextInfo)) return KILN_ERR_INVALID_ARGUMENT;
    nc_text_info(out);
    return KILN_OK;
}

// ============================================================================================= text languages ==
// text_language() / item_name() (since 0.2.0-dev.32.17; the rows content.text_language and content.item_names). The pool's
// selected language and its slot, the fallback language (En_Us, written when the game makes the pool) and its slot, and
// the slots' table pointer (null while that language has no table) come from sigdb per build (content.loca_tables,
// docs/re/content.md section 8.1) and are read under SEH from any thread. item_name() answers from a copy kiln.content
// makes on the game client's main thread, the client world's Pre: the game frees and loads its tables there (a language
// change), so no other thread ever calls the game's lookups. The copy holds the raw text (the game's markup kept, as
// text()); what a caller makes of it is the caller's.
namespace {

struct LocaView {  // the game's StringView: what the per-slot search (content/LocaSlotFind) writes
    const char* text;
    uint64_t len;
};
using SlotFindFn = bool(__fastcall*)(LocaView* out, void* slot, uint32_t tag);

struct LocaTables {
    bool on = false;   // content.loca_tables resolved and the hooks of content.loca are in
    int64_t language = 0, fallback_language = 0, selected_slot = 0, fallback_slot = 0, slot_table = 0;
    uintptr_t slot_find = 0;
    uint32_t reason = KILN_CAP_REASON_SYMBOL_MISSING;
    std::string why = "needs content.loca_tables: the game's text pool layout did not resolve on this build";
} LT;

const char* const kLangRow = "content.text_language";
const char* const kNamesRow = "content.item_names";
const char* const kLangOn = "the game's selected, effective and fallback text languages (game client, any thread)";
const char* const kNamesWaiting = "waits for a client world: item names are copied in its Pre";
const char* const kNamesOn = "item names in the language shown and the fallback one, from a copy made in the client world's Pre (any thread)";
constexpr size_t kNamesPerStep = 512;    // items copied in one client-world step
constexpr size_t kMaxName = 4096;        // a longer "name" is not one

std::atomic<bool> g_lang_announced{false}, g_names_announced{false};
std::mutex g_names_mu;                                   // the published copy and the generation's key
std::shared_ptr<const textnames::NameCopy> g_names;      // g_names_mu
textnames::TableKey g_gen_key;                           // g_names_mu
uint64_t g_gen = 0;                                      // g_names_mu
std::atomic<uintptr_t> g_names_world{0};                 // the client world the copies are for now (0: none)

void row(const char* name, uint32_t state, uint32_t reason, const std::string& text) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    if (caps && caps->report) caps->report(g_owner, KilnStr{name, std::strlen(name)}, state, reason, KilnStr{text.data(), text.size()});
}

// The pool's languages and slots (any thread; SEH reads).
textnames::PoolRead read_pool(const void* pool) {
    textnames::PoolRead r;
    const auto p = reinterpret_cast<uintptr_t>(pool);
    if (!p || !LT.on) return r;
    r.ok = rd(p + static_cast<uintptr_t>(LT.language), &r.selected, 4) &&
           rd(p + static_cast<uintptr_t>(LT.fallback_language), &r.fallback, 4) &&
           rd(p + static_cast<uintptr_t>(LT.selected_slot + LT.slot_table), &r.selected_table, 8) &&
           rd(p + static_cast<uintptr_t>(LT.fallback_slot + LT.slot_table), &r.fallback_table, 8);
    return r;
}

size_t language_count() {
    std::lock_guard lock(g_text_mu);
    load_languages();
    return g_lang_keys.size();
}

std::string language_key_of(uint32_t lang) {
    std::lock_guard lock(g_text_mu);
    load_languages();
    return lang < g_lang_keys.size() ? g_lang_keys[lang] : std::string();
}

// +1 whenever any caller sees other tables than the last one did.
uint64_t generation_for(const textnames::TableKey& k) {
    std::lock_guard lock(g_names_mu);
    if (!g_gen || !(k == g_gen_key)) {
        g_gen_key = k;
        ++g_gen;
    }
    return g_gen;
}

std::shared_ptr<const textnames::NameCopy> current_names() {
    std::lock_guard lock(g_names_mu);
    return g_names;
}

// The copy that answers for these tables now, or null (none made yet, being made again, another world's).
std::shared_ptr<const textnames::NameCopy> names_for(const textnames::PoolRead& r) {
    auto c = current_names();
    if (!c || !(c->key == textnames::key_of(r)) || c->world != g_names_world.load(std::memory_order_acquire)) return nullptr;
    return c;
}

// Why text_language() is off, or "" when it can answer (pool known and sane).
bool lang_state(const void* pool, const textnames::PoolRead& r, uint32_t* state, uint32_t* reason, std::string* why) {
    if (!g_text_on) {
        *state = KILN_CAP_UNAVAILABLE, *reason = g_text_reason, *why = g_text_off;
    } else if (!LT.on) {
        *state = KILN_CAP_UNAVAILABLE, *reason = LT.reason, *why = LT.why;
    } else if (!pool) {
        *state = KILN_CAP_PENDING, *reason = KILN_CAP_REASON_SESSION, *why = kTextWaiting;
    } else if (!textnames::sane(r, language_count())) {
        char b[160];
        std::snprintf(b, sizeof b, "the game's text pool does not read as sigdb says (languages %u / %u): nothing is answered", r.selected,
                      r.fallback);
        *state = KILN_CAP_UNAVAILABLE, *reason = KILN_CAP_REASON_FAULTED, *why = b;
    } else {
        *state = KILN_CAP_AVAILABLE, *reason = KILN_CAP_REASON_NONE, *why = kLangOn;
        return true;
    }
    return false;
}

// The pool was seen (note_pool, the game's first text lookup): the row content.text_language says what it reads.
void lang_pool_seen(const void* pool) {
    if (!g_text_on || !LT.on || g_lang_announced.exchange(true)) return;
    uint32_t state = 0, reason = 0;
    std::string why;
    lang_state(pool, read_pool(pool), &state, &reason, &why);
    row(kLangRow, state, reason, why);
    if (state != KILN_CAP_AVAILABLE) LOGW("new content: %s", why.c_str());
}

// Guarded calls into the game (no C++ objects in these frames: SEH).
bool call_slot_find(uintptr_t fn, void* slot, uint32_t tag, LocaView* out, bool* found) {
    __try {
        *found = reinterpret_cast<SlotFindFn>(fn)(out, slot, tag);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copy_text(const char* p, uint64_t n, std::string* out) {
    if (!p || !n || n > kMaxName) return false;
    std::string s(static_cast<size_t>(n), '\0');
    if (!rd(reinterpret_cast<uintptr_t>(p), s.data(), s.size())) return false;
    *out = std::move(s);
    return true;
}

// Kiln's own text of a tag in one language (a definition's name), as hk_loca would answer it in that language.
const TextView* own_text(uint32_t tag, uint32_t lang) {
    const TextMap* m = text_shard(tag).load(std::memory_order_acquire);
    if (!m) return nullptr;
    auto it = m->find(tag);
    if (it == m->end()) return nullptr;
    const TextEntry& e = *it->second;
    if (g_loca_lang_off && lang < e.by_lang.size() && e.by_lang[lang].p) return &e.by_lang[lang];
    return e.all.p ? &e.all : nullptr;
}

// A tag's text as the game's UI gets it now (Kiln's own first, then the game's lookup): 1 found, 0 none, -1 the game's
// table is still loading (no copy is made from it).
int shown_text(void* pool, uint32_t tag, std::string* out) {
    if (const TextView* t = text_for(tag, pool)) return copy_text(t->p, t->n, out) ? 1 : 0;
    LocaResult r{};
    if (!call_lookup(pool, tag, &r)) return 0;
    if (r.error == 3) return -1;  // "Loading" (as text())
    if (r.error) return 0;
    return copy_text(r.text, r.len, out) ? 1 : 0;
}

// A tag's text in the fallback language: Kiln's own in that language, else the game's search of the fallback slot alone.
bool fallback_text(void* pool, const textnames::PoolRead& pr, uint32_t tag, std::string* out) {
    if (const TextView* t = own_text(tag, pr.fallback)) return copy_text(t->p, t->n, out);
    if (!pr.fallback_table || !LT.slot_find) return false;
    LocaView v{};
    bool found = false;
    void* slot = static_cast<uint8_t*>(pool) + LT.fallback_slot;
    return call_slot_find(LT.slot_find, slot, tag, &v, &found) && found && copy_text(v.text, v.len, out);
}

// The copy being made (the client world's thread only).
struct NameBuild {
    bool active = false;
    textnames::TableKey key;
    uintptr_t world = 0;
    uint32_t session = 0, count = 0;
    uint64_t version = 0, texts = 0;  // g_version, g_text_gen when it began
    std::vector<std::pair<uint32_t, uintptr_t>> items;  // id, ItemInfo
    size_t next = 0;
    std::shared_ptr<textnames::NameCopy> copy;
    // what the published copy was made from
    bool done = false;
    textnames::TableKey done_key;
    uintptr_t done_world = 0;
    uint32_t done_session = 0, done_count = 0;
    uint64_t done_version = 0, done_texts = 0;
} g_nb;

}  // namespace

void item_names_world_stops(uintptr_t world) {
    uintptr_t w = world;
    g_names_world.compare_exchange_strong(w, 0, std::memory_order_acq_rel);
    // its copy goes too: a later client world at the same address (another session, other items) must not be answered from
    // it while its own is made
    std::lock_guard lock(g_names_mu);
    if (g_names && g_names->world == world) g_names.reset();
}

// The client world's Pre: makes the copy item_name() answers from, a few hundred items a step, whenever the client world's
// items, the selected language, a table or one of Kiln's texts changed. Nothing is answered from a copy of other tables
// or of another client world meanwhile (a text change alone keeps the last copy answering).
void item_names_step(uintptr_t world) {
    if (!g_text_on || !LT.on || !world) return;
    void* pool = g_loca_pool.load(std::memory_order_acquire);
    if (!pool) return;
    g_names_world.store(world, std::memory_order_release);
    const textnames::PoolRead pr = read_pool(pool);
    if (!textnames::sane(pr, language_count())) return;
    const WorldState& ws = g_ws[KILN_WORLD_CLIENT];
    if (ws.world != world || !ws.ireg || !items_loaded(ws.ireg)) return;
    const textnames::TableKey key = textnames::key_of(pr);
    const uint32_t count = map_count(ws.ireg + E.items_map);
    const uint64_t version = g_version.load();
    const uint64_t texts = g_text_gen.load(std::memory_order_acquire);  // a tag's text changed (a pack, a boot text)
    NameBuild& b = g_nb;
    if (b.done && b.done_key == key && b.done_world == world && b.done_session == ws.session && b.done_count == count &&
        b.done_version == version && b.done_texts == texts)
        return;  // the copy is current
    if (!b.active || !(b.key == key) || b.world != world || b.session != ws.session || b.count != count || b.version != version ||
        b.texts != texts) {
        std::vector<uint32_t> ids;
        std::vector<uint64_t> infos;
        if (!map_read(ws.ireg + E.items_map, &ids, &infos)) return;
        b.active = true, b.key = key, b.world = world, b.session = ws.session, b.count = count, b.version = version, b.texts = texts;
        b.items.clear();
        for (size_t i = 0; i < ids.size() && i < infos.size(); ++i) b.items.emplace_back(ids[i], static_cast<uintptr_t>(infos[i]));
        b.next = 0;
        b.copy = std::make_shared<textnames::NameCopy>();
        b.copy->key = key;
        b.copy->world = world;
    }
    const bool own_fallback = textnames::wants_fallback_text(pr);
    const size_t end = std::min(b.items.size(), b.next + kNamesPerStep);
    for (; b.next < end; ++b.next) {
        const auto [id, info] = b.items[b.next];
        uint8_t guid[16] = {}, zero[16] = {};
        if (!info || !rd(info + L.i_name, guid, 16) || std::memcmp(guid, zero, 16) == 0) continue;
        const uint32_t tag = fnv1a(guid, 16);
        textnames::NameEntry e;
        const int got = shown_text(pool, tag, &e.shown);
        if (got < 0) return;  // the game's table is loading: this step stops here, the item is asked again next step
        e.has_shown = got > 0;
        if (own_fallback) e.has_fallback = fallback_text(pool, pr, tag, &e.fallback);
        else if (e.has_shown) e.fallback = e.shown, e.has_fallback = true;
        if (!e.has_shown && !e.has_fallback) continue;
        b.copy->named += e.has_shown;
        b.copy->names.emplace(id, std::move(e));
    }
    if (b.next < b.items.size()) return;
    const std::shared_ptr<const textnames::NameCopy> made = b.copy;
    {
        std::lock_guard lock(g_names_mu);
        g_names = made;
    }
    b.active = false;
    b.done = true, b.done_key = key, b.done_world = world, b.done_session = ws.session, b.done_count = count, b.done_version = version;
    b.done_texts = texts;
    b.copy.reset();
    b.items.clear();
    if (!g_names_announced.exchange(true)) {
        row(kNamesRow, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, kNamesOn);
        LOGI("new content: item names copied for item_name(): %zu of %zu items named (language %u, effective %u)", made->named,
             static_cast<size_t>(count), pr.selected, textnames::effective(pr));
    }
}

void text_language_boot() {
    if (g_api->side() != KILN_SIDE_CLIENT || !g_text_on) {
        row(kLangRow, KILN_CAP_UNAVAILABLE, g_text_reason, g_text_off);
        row(kNamesRow, KILN_CAP_UNAVAILABLE, g_text_reason, g_text_off);
        return;
    }
    if (!LT.on) {
        row(kLangRow, KILN_CAP_UNAVAILABLE, LT.reason, LT.why);
        row(kNamesRow, KILN_CAP_UNAVAILABLE, LT.reason, LT.why);
        return;
    }
    if (void* pool = g_loca_pool.load(std::memory_order_acquire)) lang_pool_seen(pool);
    else row(kLangRow, KILN_CAP_PENDING, KILN_CAP_REASON_SESSION, kTextWaiting);
    if (!g_names_announced.load()) row(kNamesRow, KILN_CAP_PENDING, KILN_CAP_REASON_SESSION, kNamesWaiting);
}

KilnResult KILN_CALL nc_text_language_api(KilnContentTextLanguage* out) {
    if (!out || out->size < sizeof(KilnContentTextLanguage)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    void* pool = g_loca_pool.load(std::memory_order_acquire);
    const textnames::PoolRead r = read_pool(pool);
    std::string why;
    if (lang_state(pool, r, &out->state, &out->reason, &why)) {
        out->selected = r.selected;
        out->fallback = r.fallback;
        out->effective = textnames::effective(r);
        out->flags = textnames::flags_of(r);
        out->generation = generation_for(textnames::key_of(r));
        if (auto c = names_for(r)) {
            out->flags |= KILN_CONTENT_TEXT_ITEM_NAMES;
            out->items = static_cast<uint32_t>(c->named);
        }
        textnames::put_key(out->selected_key, language_key_of(out->selected));
        textnames::put_key(out->effective_key, language_key_of(out->effective));
        textnames::put_key(out->fallback_key, language_key_of(out->fallback));
    }
    textnames::put_key(out->detail, why);
    return KILN_OK;
}

KilnResult KILN_CALL nc_item_name_api(uint32_t item_id, uint32_t flags, char* buffer, size_t cap, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (buffer && cap) buffer[0] = 0;
    if (flags & ~static_cast<uint32_t>(KILN_CONTENT_ITEM_NAME_FALLBACK)) return KILN_ERR_INVALID_ARGUMENT;
    void* pool = g_loca_pool.load(std::memory_order_acquire);
    const textnames::PoolRead r = read_pool(pool);
    uint32_t state = 0, reason = 0;
    std::string why;
    if (!lang_state(pool, r, &state, &reason, &why)) return KILN_ERR_UNAVAILABLE;
    const auto c = names_for(r);
    if (!c) return KILN_ERR_UNAVAILABLE;
    std::string text;
    if (const KilnResult rc = textnames::answer(*c, item_id, flags, &text)) return rc;
    return textnames::copy_out(text, buffer, cap, out_len);
}

namespace {

void* __fastcall hk_uitex(void* cache, const uint8_t* key, uint8_t flag) {
    if (key && g_any_alias.load(std::memory_order_acquire)) {
        uint8_t g[16];
        const AliasMap* m = nullptr;
        if (rd(reinterpret_cast<uintptr_t>(key), g, 16) && (m = alias_shard(gk(g)).load(std::memory_order_acquire))) {
            // a PNG icon kiln.assets serves under the item's own GUID: look it up unchanged (the cache knows it);
            // in every other state (none, pending, failed) the alias stays (an unknown key stops the game)
            if (const KilnAssetsApi* a = assets_api(); a && a->icon_state && a->icon_state(g) == KILN_ICON_SERVED)
                return g_uitex_hook.call<void*>(cache, key, flag);
            auto it = m->find(gk(g));
            if (it != m->end()) {
                alignas(16) uint8_t k[32];
                std::memcpy(k, key, 32);  // {guid, type, part, ...}: the callers build 32 bytes
                std::memcpy(k, &it->second.a, 8);
                std::memcpy(k + 8, &it->second.b, 8);
                return g_uitex_hook.call<void*>(cache, k, flag);
            }
        }
    }
    return g_uitex_hook.call<void*>(cache, key, flag);
}

// RecipeRegistry -> {resource recipes, count}. With new recipes listed in that registry: the same array copied
// (blob fields rebased) plus the new RecipeInfos, cached until something changes.
struct Span {
    uintptr_t data;
    uint64_t count;
};
struct ExtCache {
    uintptr_t reg = 0, src = 0;
    uint64_t count = 0;
    std::vector<uintptr_t> added;
    uintptr_t ext = 0;
    uint64_t ext_count = 0;
    uint64_t visibility = 0;
};
ExtCache g_ext[2];

Span* __fastcall hk_all(Span* out, uintptr_t rreg) {
    Span* r = g_all_hook.call<Span*>(out, rreg);
    if (!r || !r->data || !r->count || !L.ok) return r;
    std::vector<uintptr_t> added;
    {
        std::lock_guard lock(g_ui_mu);
        for (uint32_t k : {uint32_t(KILN_WORLD_CLIENT), uint32_t(KILN_WORLD_SERVER)}) {
            const WorldState& ws = g_ws[k];
            if (ws.rreg != rreg) continue;
            for (auto& [id, info] : ws.listed) added.push_back(info);
        }
    }
    const auto visibility = g_visibility.load();
    if (added.empty() && visibility->recipes.empty()) return r;
    std::sort(added.begin(), added.end());
    ExtCache& c = g_ext[g_ws[KILN_WORLD_CLIENT].rreg == rreg ? 0 : 1];
    if (c.reg != rreg || c.src != r->data || c.count != r->count || c.added != added || c.visibility != visibility->generation || (!c.ext && c.ext_count)) {
        std::string why;
        const auto filtered = registry::filter_array(r->data, r->count, L.recipe.size, L.r_id, added, L.recipe_relocs, visibility->recipes, filter_io(), &why);
        if (!filtered) {
            LOGW("registry: crafting recipe view refused: %s; returning no recipes", why.c_str());
            r->data = 0; r->count = 0; return r;
        }
        c = ExtCache{rreg, r->data, r->count, added, filtered->data, filtered->count, visibility->generation};
        LOGI("new content: the crafting UI sees %zu recipe(s) after registry visibility", filtered->count);
    }
    r->data = c.ext;
    r->count = c.ext_count;
    return r;
}

// ============================================================================================= definitions =====
bool parse_stack(const json& j, StackSpec* s, std::string* err) {
    if (j.is_string()) {
        s->item = j.get<std::string>();
        return true;
    }
    if (!j.is_object()) {
        *err = "a stack must be {\"item\": name, \"count\": n} or {\"category\": \"0x...\", \"count\": n}";
        return false;
    }
    if (j.contains("count")) {
        if (!j["count"].is_number_integer() || j["count"].get<int64_t>() < 1 || j["count"].get<int64_t>() > 65535) {
            *err = "count must be 1..65535";
            return false;
        }
        s->count = static_cast<uint32_t>(j["count"].get<int64_t>());
    }
    if (j.contains("item") && j["item"].is_string()) s->item = j["item"].get<std::string>();
    else if (j.contains("category") && j["category"].is_string()) {
        const std::string c = j["category"].get<std::string>();
        s->category = static_cast<uint32_t>(std::strtoul(c.c_str() + (c.rfind("0x", 0) == 0 ? 2 : 0), nullptr, 16));
        if (!s->category) {
            *err = "category must be a \"0x...\" input category id";
            return false;
        }
    } else {
        *err = "a stack needs \"item\" or \"category\"";
        return false;
    }
    return true;
}

std::string str_of(const json& j, const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); }

// "mod newitems" / "pack newitems" -> "newitems"
std::string mod_of_label(const std::string& label) {
    for (const char* p : {"mod ", "pack ", "boot:", "bootpack:"})  // process owners retain native definitions until restart
        if (label.rfind(p, 0) == 0) return label.substr(std::strlen(p));
    return {};
}

bool valid_name(const std::string& s) {
    if (s.empty() || s.size() > 200) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

}  // namespace

// Texts for a loca tag id (FNV-1a of a LocaTagReference GUID) from kiln.gamedata's perk / buff clones
// (gamedata_clones.cpp): "text" or {"en": "...", "de": "..."} ("*" = every language). Any thread. C linkage: gamedata
// links to it weakly (/alternatename), so either file builds without the other.
extern "C" __declspec(dllexport) void kc_nc_set_texts(uint32_t tag, const char* json, size_t len) {
    if (tag && json && len) set_texts(tag, cm_texts(std::string(json, len)));
}

bool nc_registry_registered(uint32_t kind, const std::string& id, std::string* why) {
    std::lock_guard lock(store_mutex());
    const uint32_t world = active_kind();
    if (world >= KILN_WORLD_KINDS || !active_world()) return *why = "entry registration waits for a world", false;
    for (const auto& definition : g_defs) {
        if (definition->kind != kind || definition->registry_id != id) continue;
        const auto& registered = kind == KILN_CONTENT_ITEMS ? g_ws[world].items : g_ws[world].recipes;
        if (definition->error.empty() && registered.count(definition->id)) return true;
        return *why = definition->error.empty() ? "entry did not register in this world" : definition->error, false;
    }
    return *why = "entry has no queued content definition", false;
}

void nc_registry_record(uint32_t kind, const std::string& id, const std::string& fields_json) {
    std::lock_guard lock(store_mutex());
    const auto fields = json::parse(fields_json, nullptr, false);
    if (!fields.is_object()) return;
    for (const auto& definition : g_defs) {
        if (definition->kind != kind || definition->registry_id != id) continue;
        if (definition->body["registryFields"] == fields) continue;
        // The constructor's registry_fields stays the GameStart baseline. Only the exported/save record follows live values.
        definition->body["registryFields"] = fields;
        definition->listed.clear();
    }
}

// J3c's open point (G6): a clone of a game item whose values a replayed package stands in for inherits them, as layers that follow
// the package (its withdrawal takes them off the clone too); a value the clone's own definition set stays its own. The live
// back-end calls it once its stand-ins are put (a world's begin, after the clones were built at its ready). store_mutex held.
void nc_follow_stand_ins() {
    std::lock_guard lock(store_mutex());
    size_t put = 0;
    for (const DefPtr& d : g_defs) {
        if (d->kind != KILN_CONTENT_ITEMS || d->placeholder || d->internal) continue;
        for (const auto& [base, c] : d->clones) {
            if (!c.at || !base) continue;
            uint32_t base_id = 0;
            if (!rd(base + L.i_id, &base_id, 4) || nc_is_new(KILN_CONTENT_ITEMS, base_id)) continue;  // a clone of a clone: as that clone is
            for (const Field& f : L.item.fields)
                if (f.bytes && f.bytes <= kSlotBytes && f.offset != L.i_id) put += store_follow_stand_ins(base + f.offset, c.at + f.offset, static_cast<uint8_t>(f.bytes), &d->id);
        }
    }
    if (put) {
        std::string err;
        store_flush(&err);
        LOGI("new content: %zu value(s) a replayed package stands in for follow the items cloned from them%s%s", put, err.empty() ? "" : ": ", err.c_str());
    }
}

namespace {
[[maybe_unused]] const bool g_follow_hooked = (registry_live_after_stand_ins = &nc_follow_stand_ins, true);
}

// An adopted entry (registry_entries.h): an older front-end's item or recipe, found by its GUID.
bool nc_registered_guid(uint32_t kind, const std::string& guid, std::string* why) {
    std::lock_guard lock(store_mutex());
    const uint32_t world = active_kind();
    if (world >= KILN_WORLD_KINDS || !active_world()) return *why = "entry registration waits for a world", false;
    for (const auto& definition : g_defs) {
        if (definition->kind != kind || definition->guid_s != guid) continue;
        const auto& registered = kind == KILN_CONTENT_ITEMS ? g_ws[world].items : g_ws[world].recipes;
        if (definition->error.empty() && registered.count(definition->id)) return true;
        return *why = definition->error.empty() ? "entry did not register in this world" : definition->error, false;
    }
    return *why = "kiln.content has no definition of it", false;
}

// The items and recipes older front-ends defined (NewContent.Register, a data pack's items/recipes, Kiln.Blocks' items): each is a
// registry entry too (registry_entries.h adopts it at each world's begin). Not the registry's own, Kiln's own, a
// placeholder or a server's sync.
std::vector<FrontEndEntry> nc_front_end_entries() {
    std::vector<FrontEndEntry> out;
    std::lock_guard lock(store_mutex());
    for (const DefPtr& d : g_defs) {
        if (d->orphan || d->placeholder || d->internal || !d->registry_id.empty() || d->mod.empty() || d->owner_label == "server sync") continue;
        if (d->kind != KILN_CONTENT_ITEMS && d->kind != KILN_CONTENT_RECIPES) continue;
        out.push_back({false, d->kind, d->guid_s, d->name, d->base, d->mod, d->pack ? "a data pack's definition" : "NewContent.Register"});
    }
    return out;
}

bool nc_registry_supports(const std::string& registry, bool add, std::string* why) {
    const bool client = g_api && g_api->side() == KILN_SIDE_CLIENT;
    if (add) {  // dev.32 round 3 (G6): every registry with an entry back-end (registry_entries.h)
        uint32_t kind = 0;
        switch (registry_entry_backend(registry, &kind)) {
        case EntryBackend::GameData: return clones_section_available(kind, why);
        case EntryBackend::Skills: {
            const auto* s = g_api ? g_api->service(KilnStr{"kiln.skills", 11}, 1) : nullptr;
            return s ? true : (*why = "kiln.skills is not loaded: an added skill node has no tree to go in", false);
        }
        case EntryBackend::Loot:
            if (!N.on || !layouts()) return *why = "content definitions are unavailable on this build", false;
            return N.loot ? true : (*why = "random loot of new items is off on this build (content.loot_new)", false);
        case EntryBackend::Station:
            if (!N.on || !layouts() || !E.recipes) return *why = "recipes of a workshop of a mod's own are unavailable on this build", false;
            return clones_section_available(KILN_GD_TEMPLATES, why);  // what a player places: a template clone of its own
        case EntryBackend::DropTable: {  // kiln#198: a table of the mod's own, served by kiln.assets, registered by the drop-table hook
            const KilnAssetsApi* a = assets_api();
            if (!E.drops) return *why = "drop tables are off on this build (content.drops)", false;
            if (!a || a->header.size < offsetof(KilnAssetsApi, resource_is_new) + sizeof(void*) || !a->resource_put || !a->resource_read ||
                !a->resource_remove || !a->resource_is_new)
                return *why = "kiln.assets cannot serve a new resource on this build: an added drop table has nowhere to live", false;
            return true;
        }
        default: break;
        }
    }
    if (!N.on || !layouts()) return *why = "content definitions are unavailable on this build", false;
    if (add && (registry == "items" || (registry == "recipes" && E.recipes))) return true;
    if (!add && registry == "loot" && N.loot) return true;
    if (!add && registry == "recipes" && E.recipes && (!client || N.recipe_ui)) return true;
    if (!add && registry == "items" && N.loot && E.recipes && E.drops && (!client || N.recipe_ui)) return true;
    return *why = registry + (add ? " add" : " remove") + " has no complete visibility backend on this build", false;
}

namespace {
KilnOwner g_visibility_owner = 0;
std::shared_ptr<const registry::Visibility> g_pending_visibility;
std::set<uintptr_t> g_visibility_slots;
uintptr_t g_visibility_world = 0;
uint32_t g_visibility_session = 0;
}
void nc_registry_visibility(std::shared_ptr<const registry::Visibility> visibility) {
    std::lock_guard lock(store_mutex());
    // A private desired view: hooks keep the last verified view until every workshop write lands.
    // Rebuild the layers over their original values, not an already compacted list.
    if (g_visibility_owner) store_drop_owner(g_visibility_owner);
    const auto before = g_visibility.load();
    const bool same = before->items == visibility->items && before->recipes == visibility->recipes && before->loot == visibility->loot;
    g_pending_visibility = same ? before : std::move(visibility); // unrelated field commits must not invalidate immutable hook arrays
}

void nc_registry_publish_visibility() {
    std::lock_guard lock(store_mutex());
    if (!g_pending_visibility) return;
    g_visibility.store(std::move(g_pending_visibility)); // hook caches key the visibility generation
}

std::string nc_registry_verify_visibility(const std::vector<uintptr_t>& unwritten) {
    std::lock_guard lock(store_mutex());
    if (!g_pending_visibility || g_pending_visibility->recipes.empty()) return {};
    for (const auto address : g_visibility_slots) {
        Slot slot;
        if (!store_slot_copy(address, &slot)) continue;
        if (std::find(unwritten.begin(), unwritten.end(), address) != unwritten.end()) return "recipe visibility write failed; removal was not applied";
        uint8_t now[kSlotBytes]{};
        if (slot.foreign || !rd(address, now, slot.n) || std::memcmp(now, slot.current, slot.n) != 0)
            return "another writer changed a recipe visibility slot; removal was not applied";
    }
    return {};
}

bool nc_registry_apply_visibility(std::string* why) {
    std::lock_guard lock(store_mutex());
    const auto visibility = g_pending_visibility ? g_pending_visibility : g_visibility.load();
    if (visibility->recipes.empty()) return true;
    const uint32_t kind = active_kind();
    if (kind >= KILN_WORLD_KINDS || !active_world()) return *why = "recipe visibility waits for a world", false;
    const auto& ws = g_ws[kind];
    if (g_visibility_world != ws.world || g_visibility_session != ws.session) {
        g_visibility_slots.clear(); g_visibility_world = ws.world; g_visibility_session = ws.session;
    }
    if (!ws.rreg || !recipes_loaded(ws.rreg)) return *why = "recipe visibility waits for the world's recipe lists", false;
    std::set<uintptr_t> lists;
    for (const auto id : visibility->recipes) {
        const auto recipe = map_get(ws.rreg + E.recipes_map, id);
        uint32_t workshop = 0;
        if (!recipe || !rdv(recipe + L.r_wid, workshop)) return *why = "a hidden recipe is not registered in this world", false;
        if (const auto list = ws_array(ws.rreg, workshop)) lists.insert(list);
    }
    if (!g_visibility_owner) {
        static constexpr char label[] = "registry:visibility";
        g_visibility_owner = g_api->owner_create({label, sizeof label - 1});
        if (!g_visibility_owner) return *why = "recipe visibility owner could not be created", false;
        set_owner_label(g_visibility_owner, "registry visibility");
    }
    uint32_t ordinal = 0;
    for (const auto list : lists) {
        uint16_t count = 0;
        if (!store_effective(list + N.ws_count, 2, reinterpret_cast<uint8_t*>(&count)) || count > N.ws_max) return *why = "recipe visibility list is unreadable", false;
        std::vector<uint64_t> before(count);
        for (size_t i = 0; i < count; ++i)
            if (!store_effective(list + i * 8, 8, reinterpret_cast<uint8_t*>(&before[i]))) return *why = "recipe visibility list is unreadable", false;
        std::map<uintptr_t, uint32_t> ids;
        for (const auto recipe : before) {
            uint32_t id = 0;
            if (!recipe || !rdv(recipe + L.r_id, id)) return *why = "recipe visibility list has an unreadable entry", false;
            ids[recipe] = id;
        }
        auto after = registry::visible_recipes(before, visibility->recipes, [&](uintptr_t p) { return std::optional<uint32_t>(ids.at(p)); });
        if (after.size() == before.size()) continue;
        const uint16_t remaining = static_cast<uint16_t>(after.size());
        after.resize(count, 0);
        for (size_t i = 0; i < count; ++i) {
            if (after[i] == before[i]) continue;
            uint8_t bytes[8]; std::memcpy(bytes, &after[i], 8);
            g_visibility_slots.insert(list + i * 8);
            if (!store_put(g_visibility_owner, registry_seq(0xFFF00000u + ++ordinal), KILN_CONTENT_RECIPES, 0, -1, -1,
                           list + i * 8, 8, bytes, "registry hidden recipes")) return *why = "recipe visibility list could not be layered", false;
        }
        uint8_t bytes[2]; std::memcpy(bytes, &remaining, 2);
        g_visibility_slots.insert(list + N.ws_count);
        if (!store_put(g_visibility_owner, registry_seq(0xFFF00000u + ++ordinal), KILN_CONTENT_RECIPES, 0, -1, -1,
                       list + N.ws_count, 2, bytes, "registry hidden recipes")) return *why = "recipe visibility count could not be layered", false;
    }
    return true;
}

namespace {
// One mod's pack application (nc_pack_mark .. nc_pack_unmark, content.h): each definition the owner's packs added or
// changed since the mark, in the order of its first change. packs.cpp marks every mod at every application (world load,
// each pack reload), so this runs for every definition a pack applies again, not only when a pack throws: membership is
// a hash lookup, and a redefinition that leaves the definition's text as it was (the same pack applying again) keeps only
// what it changes (owner, label, source, pack, mod, seen, orphan), never a copy of the definition (registry-fixes item 4:
// before, a copy of each and a scan of what the journal held, quadratic per mod). Under store_mutex; apply_all_packs holds
// it for the whole application, so no other definition comes between.
struct PackTouch {
    DefPtr def;
    bool added = false;                // the packs added it
    std::shared_ptr<const Def> was;    // its definition as at the mark, copied at the first change of its text; null: none
    KilnOwner owner = 0;               // what a redefinition changes besides the text, as at the mark
    std::string owner_label, source, mod;
    bool pack = false, seen = false, orphan = false;
};
struct PackJournal {
    KilnOwner owner = 0;
    std::vector<PackTouch> touched;
    std::unordered_map<const Def*, size_t> at;  // touched by definition
    size_t copies = 0;                          // definitions copied (tests)
} g_journal;

PackTouch& journal_touch(const DefPtr& d, bool added) {
    const auto [it, fresh] = g_journal.at.try_emplace(d.get(), g_journal.touched.size());
    if (fresh) {
        PackTouch t;
        t.def = d, t.added = added;
        t.owner = d->owner, t.owner_label = d->owner_label, t.source = d->source, t.mod = d->mod;
        t.pack = d->pack, t.seen = d->seen, t.orphan = d->orphan;
        g_journal.touched.push_back(std::move(t));
    }
    return g_journal.touched[it->second];
}

// Before a pack of the marked owner changes `d` (store_mutex held): the first change records what it was; `text`: this change
// replaces the definition's text (a new version), so a copy of the definition is kept, once.
void journal_change(const DefPtr& d, KilnOwner owner, bool pack, bool text = true) {
    if (!pack || !owner || owner != g_journal.owner) return;
    PackTouch& t = journal_touch(d, false);
    if (text && !t.added && !t.was) {
        t.was = std::make_shared<const Def>(*d);
        ++g_journal.copies;
    }
}
void journal_added(const DefPtr& d, KilnOwner owner, bool pack) {
    if (!pack || !owner || owner != g_journal.owner || g_journal.at.count(d.get())) return;
    journal_touch(d, true);
}
}  // namespace

void nc_pack_mark(KilnOwner owner) {
    std::lock_guard lock(store_mutex());
    g_journal = PackJournal{};
    g_journal.owner = owner;
}

void nc_pack_unmark() {
    std::lock_guard lock(store_mutex());
    g_journal = PackJournal{};
}

size_t nc_pack_journal_copies() {
    std::lock_guard lock(store_mutex());
    return g_journal.copies;
}

uint32_t nc_pack_rollback(KilnOwner owner) {
    std::vector<DefPtr> rebuilt;  // their definition changed back: its texts and icon again
    uint32_t n = 0;
    {
        std::lock_guard lock(store_mutex());
        if (!owner || owner != g_journal.owner) return 0;
        for (auto it = g_journal.touched.rbegin(); it != g_journal.touched.rend(); ++it) {
            const DefPtr& d = it->def;
            const Def* was = it->was.get();
            ++n;
            if (it->added) {
                // added by the packs: off as a removed pack's definition is (its id stays registered until the server
                // restarts, so nothing that holds it breaks; a recipe leaves its station). Its packs from before define it
                // again when they have it.
                d->seen = false;
                d->orphan = true;
                LOGI("new content: %s %s (%s) comes off: the pack that added it threw while it applied",
                     d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d->name.c_str(), d->guid_s.c_str());
                continue;
            }
            if (was && (d->version != was->version || d->text != was->text || d->placeholder != was->placeholder)) {
                // its definition as at the mark, as a new version (as a redefinition), with the clones, the recipe and the
                // random-loot entry the game had then (their memory stays valid, as the memory of the version that threw
                // does): the next sync points the game's maps at them again. A layer is an address in them, so the layers
                // other packs put on the definition's fields (an earlier mod's rule that matches the item, its own pack's
                // rules for one taken over) reach the game again; clones built anew would have none of them until the next
                // application.
                const std::string now_name = d->name;
                Def back = *was;
                back.version = d->version + 1;
                back.at = d->at;
                back.info_version = was->info && was->info_version == was->version ? back.version : ~0ull;
                back.loot_version = was->loot_entry && was->loot_version == was->version ? back.version : ~0ull;
                back.listed.clear();
                back.listed_as = 0;
                *d = std::move(back);
                g_index.rename(d, now_name);
                rebuilt.push_back(d);
            }
            // what a redefinition changes besides the text, as at the mark (a copy taken at a later change of the text holds
            // what an earlier redefinition of the same application set)
            d->owner = it->owner, d->owner_label = it->owner_label, d->source = it->source, d->pack = it->pack;
            d->mod = it->mod;
            d->seen = it->seen;
            d->orphan = it->orphan;
            LOGI("new content: %s %s (%s) is back as it was before the pack that threw (%s)", d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe",
                 d->name.c_str(), d->guid_s.c_str(), d->owner_label.c_str());
        }
        g_journal.touched.clear();  // the mark stays: what applies next in its place is journaled from here
        g_journal.at.clear();
        if (n) ++g_export_changes;
    }
    for (const DefPtr& d : rebuilt) {
        if (d->kind == KILN_CONTENT_ITEMS) {
            for (int i = 0; i < kTextSlots; ++i) set_texts(d->tags[i], d->texts[i]);
            if (!d->icon_file.empty())  // its own icon file again, as nc_define registers it
                if (const KilnAssetsApi* a = assets_api(); a && a->icon_register_file)
                    a->icon_register_file(d->owner, d->guid, KilnStr{d->icon_file.data(), d->icon_file.size()});
        } else if (!d->display.empty()) {
            set_text(d->tags[0], d->display);
        }
    }
    if (n) {
        g_version.fetch_add(1);
        const uintptr_t aw = active_world();
        if (aw && g_api->on_world_thread(active_kind())) sync_world(active_kind(), aw);
    }
    return n;
}

KilnResult nc_define(KilnOwner owner, uint32_t kind, const std::string& text, bool pack, const std::string& source,
                     std::string* report) {
    PhaseTimer pt(PH_DEFINE);
    json out = json::object();
    auto fail = [&](const std::string& why) {
        out["ok"] = false;
        out["error"] = why;
        *report = out.dump();
        return KILN_ERR_INVALID_ARGUMENT;
    };
    if (!N.on) return fail("new content is not available on this game build"), KILN_ERR_UNAVAILABLE;
    if (kind != KILN_CONTENT_ITEMS && kind != KILN_CONTENT_RECIPES) return fail("only items and recipes can be added");
    json j = json::parse(text, nullptr, false, true);
    if (j.is_discarded() || !j.is_object()) return fail("the definition is not a JSON object");
    auto d = std::make_shared<Def>();
    d->kind = kind;
    const std::string g = lower(str_of(j, "guid"));
    if (g.size() != 36 || !guid_parse(g, d->guid)) return fail("\"guid\" must be a fixed GUID (xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx)");
    d->guid_s = g;
    static const uint8_t zero[16] = {};
    if (std::memcmp(d->guid, zero, 16) == 0) return fail("the zero GUID is not an item (the game maps it to id 0)");
    d->id = fnv1a(d->guid, 16);
    if (!d->id) return fail("this GUID hashes to id 0");
    d->name = str_of(j, "name");
    if (!valid_name(d->name)) return fail("\"name\" (the debug name) must be 1..200 of A-Z a-z 0-9 _ - .");
    d->base = str_of(j, "base");
    d->display = str_of(j, "displayName");
    if (j.contains("fields")) {
        if (!j["fields"].is_object()) return fail("\"fields\" must be an object { \"<field path>\": value }");
        d->fields = j["fields"];
    }
    if (kind == KILN_CONTENT_ITEMS) {
        if (d->base.empty()) return fail("an item needs \"base\": the item it is cloned from");
        // texts: displayName / description / lore = every language ("*"); "texts" per language key
        if (!d->display.empty()) d->texts[0]["*"] = d->display;
        if (!str_of(j, "description").empty()) d->texts[2]["*"] = str_of(j, "description");
        else d->no_description = j.contains("description");
        if (!str_of(j, "lore").empty()) d->texts[3]["*"] = str_of(j, "lore");
        if (!str_of(j, "source").empty()) d->texts[4]["*"] = str_of(j, "source");
        if (j.contains("texts")) {
            const json& t = j["texts"];
            if (!t.is_object()) return fail("\"texts\" must be { \"<language>\": { \"name\", \"description\", \"lore\", ... } }");
            for (auto& [lang, slots] : t.items()) {
                const std::string k = lang_key(lang);
                if (!valid_lang(k)) return fail("texts: \"" + lang + "\" is not a language key (\"en\", \"de\", \"pt-BR\", \"*\")");
                if (!slots.is_object()) return fail("texts." + lang + " must be an object of texts");
                for (auto& [slot, text] : slots.items()) {
                    int s = -1;
                    for (int i = 0; i < kTextSlots; ++i)
                        if (slot == kTextKeys[i] || (i == 0 && slot == "displayName")) s = i;
                    if (s < 0) return fail("texts." + lang + "." + slot + ": unknown text (name, caption, description, lore, acquisitionHint, primaryAction, secondaryAction, tertiaryAction)");
                    if (!text.is_string()) return fail("texts." + lang + "." + slot + " must be a string");
                    if (!text.get<std::string>().empty()) d->texts[s][k] = text.get<std::string>();
                }
            }
        }
        // kitbash: references to loaded resources (refs.cpp); checked when the clone is built
        for (const char* k : {"model", "visual", "icon", "perks", "weaponType", "impact", "program", "animation",
                              "collectionModel", "iconModel", "refs", "visualModels"})
            if (j.contains(k)) d->kitbash[k] = j[k];
        // "icon": "<file>.png": a PNG icon of its own (kiln.assets, client); relative paths: the mod's folder (packs)
        // or <game>/kiln (the managed API passes absolute paths)
        if (j.contains("icon") && j["icon"].is_string()) {
            const std::string ic = j["icon"].get<std::string>();
            if (ic.size() > 4 && lower(ic.substr(ic.size() - 4)) == ".png") {
                d->kitbash.erase("icon");
                d->icon_file = ic;
                const bool abs = (ic.size() > 2 && ic[1] == ':') || ic[0] == '/' || ic[0] == '\\';
                if (!abs && pack && !current_pack_dir().empty()) d->icon_file = current_pack_dir() + "\\" + ic;
            }
        }
        // distribution: random loot, drop tables (the "distribution" section below). Item knowledge needs nothing: an
        // item without an ItemKnowledge record counts as known (docs/re/content.md 8.4)
        for (const char* k : {"loot", "drops"})
            if (j.contains(k)) d->distribution[k] = j[k];
        if (j.contains("drops") && !j["drops"].is_array()) return fail("\"drops\" must be a list of {\"table\", \"countMin\", \"countMax\", \"chance\", \"weight\"}");
        if (j.contains("loot") && !j["loot"].is_object() && !j["loot"].is_boolean()) return fail("\"loot\" must be true or {\"like\", \"stackSizeMin\", \"stackSizeMax\", \"fields\"}");
        if (j.contains("placeholder")) {
            if (!j["placeholder"].is_object()) return fail("\"placeholder\" is Kiln's (missing content)");
            d->placeholder = true;
        }
        if (j.contains("rolledLoot")) {
            if (!j["rolledLoot"].is_boolean()) return fail("\"rolledLoot\" must be true or false");
            d->rolled = j["rolledLoot"].get<bool>();
        }
    } else {
        d->station = str_of(j, "station");
        if (d->base.empty() && d->station.empty()) return fail("a recipe needs \"base\" (a recipe to copy) or \"station\"");
        if (const std::string menu = str_of(j, "menu"); !menu.empty()) {
            if (menu.size() <= 2 || menu[0] != '0' || (menu[1] != 'x' && menu[1] != 'X'))
                return fail("\"menu\" must be a workshop id (\"0x...\"): the workshop whose crafting menu lists the recipe");
            d->menu_workshop = static_cast<uint32_t>(std::strtoul(menu.c_str() + 2, nullptr, 16));
        }
        d->station_item = str_of(j, "stationItem");
        if (!d->station_item.empty() && d->station.rfind("workshop:", 0) != 0)
            return fail("\"stationItem\" names the item that places a workshop of a mod's own: the recipe's \"station\" is \"workshop:<guid>\"");
        if (j.contains("trackCrafted")) {
            if (!j["trackCrafted"].is_boolean()) return fail("\"trackCrafted\" must be true or false");
            d->track_crafted = j["trackCrafted"].get<bool>();
        }
        if (j.contains("menuGroup")) {
            const std::string g = str_of(j, "menuGroup");
            if (!parse_menu_group(g, &d->group_workshop, d->group_id, d->group_set))
                return fail("\"menuGroup\" must be \"0x<workshop>/<tab GUID>\" or \"0x<workshop>/<tab GUID>/<subcategory GUID>\": a tab of a crafting menu the game has");
            d->has_group = true;
            d->group_text = g;
        }
        std::string err;
        for (const char* k : {"inputs", "outputs"}) {
            if (!j.contains(k) || !j[k].is_array() || j[k].empty() || j[k].size() > 32)
                return fail(std::string("\"") + k + "\" must be a list of 1..32 stacks");
            for (const json& s : j[k]) {
                StackSpec x;
                if (!parse_stack(s, &x, &err)) return fail(std::string(k) + ": " + err);
                if (k[0] == 'o' && x.category) return fail("outputs cannot be categories");
                (k[0] == 'i' ? d->inputs : d->outputs).push_back(x);
            }
        }
        if (j.contains("duration")) {
            if (!j["duration"].is_number() || j["duration"].get<double>() < 0 || j["duration"].get<double>() > 1e6)
                return fail("\"duration\" must be seconds (0..1e6)");
            d->duration = j["duration"].get<double>();
        }
        if (std::string werr; !recipe_water::parse(j, &d->water, &werr)) return fail(werr);
        const std::string u = lower(str_of(j, "unlock"));
        if (!u.empty() && u != "always" && u != "base") return fail("\"unlock\" must be \"always\" or \"base\"");
        d->unlock_base = u == "base";
        if (j.contains("props")) {
            if (!j["props"].is_array() || j["props"].size() > 8) return fail("\"props\" must be a list of at most 8 crafting props: {\"id\", \"index\"}");
            for (const json& x : j["props"]) {
                if (!x.is_object() || !x.contains("id") || !x["id"].is_number_unsigned() || x["id"].get<uint64_t>() > 0xFFFFFFFFull || !x.contains("index") || !x["index"].is_number_integer() ||
                    x["index"].get<int64_t>() < 0 || x["index"].get<int64_t>() > 63)
                    return fail("\"props\": each is {\"id\": a CraftingPropId, \"index\": its place 0..63 in the mask}");
                d->props.emplace_back(static_cast<uint32_t>(x["id"].get<uint64_t>()), static_cast<int>(x["index"].get<int64_t>()));
            }
        }
    }
    if (kind == KILN_CONTENT_ITEMS) {
        for (int i = 0; i < kTextSlots; ++i) derive_guid(d->guid, kTextPurpose[i], d->tag_guid[i]);
    } else {
        derive_guid(d->guid, "kiln.recipe.name", d->tag_guid[0]);
    }
    for (int i = 0; i < kTextSlots; ++i) d->tags[i] = fnv1a(d->tag_guid[i], 16);
    d->owner = owner;
    d->owner_label = owner_label(owner);
    d->mod = mod_of_label(d->owner_label);
    if (d->placeholder && j["placeholder"].contains("mod") && j["placeholder"]["mod"].is_string())
        d->mod = j["placeholder"]["mod"].get<std::string>();
    if (j.contains("registryFields")) {
        if (!j["registryFields"].is_object() || !j.contains("registryId") || !j["registryId"].is_string())
            return fail("registryFields requires a stable registryId and an object of Kiln fields");
        d->registry_id = j["registryId"].get<std::string>();
        const std::string mod = d->registry_id.substr(0, d->registry_id.find(':'));
        if (d->registry_id.find(':') == std::string::npos || (!d->mod.empty() && d->mod != mod))
            return fail("registryId does not belong to the definition's mod");
        d->registry_fields = j["registryFields"];
        if (j.contains("registryDependencies")) {
            if (!j["registryDependencies"].is_array() || j["registryDependencies"].size() > 4096) return fail("registryDependencies is a bounded list of stable identities");
            for (const auto& dependency : j["registryDependencies"]) {
                if (!dependency.is_string()) return fail("registryDependencies contains a non-identity");
                d->registry_dependencies.push_back(dependency.get<std::string>());
            }
        }
    }
    d->source = source;
    d->pack = pack;
    j.erase("comment");
    d->text = j.dump();
    d->body = j;
    out["guid"] = d->guid_s;
    char idb[16];
    std::snprintf(idb, sizeof idb, "0x%08x", d->id);
    out["id"] = idb;
    out["name"] = d->name;
    bool changed = false;
    {
        PhaseTimer lt(PH_DEFINE_LOCKED);
        std::lock_guard lock(store_mutex());
        DefPtr cur = find_def(kind, d->guid);
        if (t_boot_text_owner == owner && cur && cur->owner != owner)
            return fail("a native boot pack cannot take another owner's definition " + d->guid_s);
        if (const auto* same_name = g_index.named(kind, d->name))
            for (const DefPtr& x : *same_name)
                if (x != cur && !(x->placeholder || d->placeholder))
                    return fail("the name " + d->name + " is already used by " + x->guid_s + " (" + x->owner_label + ")");
        if (cur && d->placeholder && !cur->placeholder && !cur->orphan) {
            // the item is defined (its mod is back): no placeholder needed
            out["ok"] = true;
            out["state"] = "unchanged";
            out["warning"] = "defined by " + cur->owner_label + ": no placeholder needed";
            *report = out.dump();
            return KILN_OK;
        }
        if (cur) {
            // the same mod again (a reload: the old instance's owner may not be probed yet), a gone owner, a pack, or a
            // placeholder (missing content: the returning mod takes its item back, same GUID, same id)
            const bool same_mod = !cur->owner_label.empty() && cur->owner_label == d->owner_label;
            const bool gone = cur->owner && cur->owner != owner &&
                              g_api->post_world(cur->owner, active_kind(), &noop, nullptr) == KILN_ERR_REVOKED;
            if (!cur->orphan && cur->owner != owner && !(cur->pack && pack) && !same_mod && !gone && !cur->placeholder)
                return fail("GUID " + d->guid_s + " is already defined by " + cur->owner_label);
            const bool same = cur->text == d->text;
            const bool adopt = cur->orphan || cur->owner != owner;
            const bool takeover = cur->placeholder && !d->placeholder;
            journal_change(cur, owner, pack, !same);  // a pack of a marked owner: as it was, for its rollback (a copy only for a new text)
            if (cur->owner != owner) ++g_export_changes;  // a hot reload can change managed mod eligibility
            cur->owner = owner, cur->owner_label = d->owner_label, cur->source = source, cur->pack = pack;
            cur->seen = true;
            if (cur->orphan) {
                cur->orphan = false;
                ++g_export_changes;
                changed = true;
            }
            if (!same) {
                // a new version: clones and the recipe are rebuilt, the maps re-pointed (the old memory stays valid)
                d->version = cur->version + 1;
                ++g_export_changes;
                d->owner = owner;
                const std::string was = cur->name;
                d->at = cur->at;
                *cur = std::move(*d);
                g_index.rename(cur, was);
                cur->clones.clear();
                cur->info = 0;
                changed = true;
            }
            out["state"] = takeover ? "restored" : same ? (adopt ? "adopted" : "unchanged") : "redefined";
            if (takeover)
                LOGI("new content: %s %s is back (%s): it takes its id 0x%08x back from the placeholder", cur->name.c_str(),
                     cur->guid_s.c_str(), cur->owner_label.c_str(), cur->id);
            d = cur;
        } else {
            d->at = g_defs.size();
            g_defs.push_back(d);
            ++g_export_changes;
            g_index.add(d);
            journal_added(d, owner, pack);
            changed = true;
            out["state"] = d->placeholder ? "placeholder" : "defined";
        }
    }
    for (int i = 0; i < (kind == KILN_CONTENT_ITEMS ? kTextSlots : 0); ++i)
        set_texts(d->tags[i], d->texts[i], t_boot_text_owner == owner ? owner : 0);
    if (kind == KILN_CONTENT_ITEMS && !d->icon_file.empty())
        if (const KilnAssetsApi* a = assets_api(); a && a->icon_register_file) {
            const KilnResult irc = a->icon_register_file(owner, d->guid, KilnStr{d->icon_file.data(), d->icon_file.size()});
            if (irc == KILN_OK) LOGI("new content: item %s: icon %s registered with kiln.assets", d->name.c_str(), d->icon_file.c_str());
            else if (irc != KILN_ERR_UNAVAILABLE) {
                LOGW("new content: item %s: icon %s refused by kiln.assets (%d); the base item's icon stays", d->name.c_str(),
                     d->icon_file.c_str(), irc);
                std::lock_guard lock(store_mutex());
                d->icon_problem = "icon " + d->icon_file + " refused by kiln.assets (" + std::to_string(irc) + ")";
            }
        }
    if (kind == KILN_CONTENT_RECIPES && !d->display.empty())
        set_text(d->tags[0], d->display, t_boot_text_owner == owner ? owner : 0);
    if (changed) {
        g_version.fetch_add(1);
        LOGI("new content: %s %s %s (%s, id %s) by %s%s", kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d->name.c_str(),
             out["state"].get<std::string>().c_str(), d->guid_s.c_str(), idb, d->owner_label.c_str(),
             source.empty() ? "" : (" from " + source).c_str());
    }
    // On the active world's thread with its registries loaded: in now, so the caller (a pack, OnReady) can use it.
    const uintptr_t aw = active_world();
    if (aw && g_api->on_world_thread(active_kind())) sync_world(active_kind(), aw);
    out["ok"] = true;
    {
        std::lock_guard lock(store_mutex());
        if (!d->error.empty()) out["warning"] = d->error;
        if (!d->warnings.empty()) out["warnings"] = d->warnings;
    }
    *report = out.dump();
    return KILN_OK;
}

void nc_pack_add(KilnOwner owner, uint32_t kind, const std::string& list_json, const std::string& source, ApplyResult* out) {
    json list = json::parse(list_json, nullptr, false, true);
    const char* sec = kind == KILN_CONTENT_ITEMS ? "items" : "recipes";
    if (list.is_discarded() || !list.is_array()) {
        out->errors.push_back(std::string(sec) + " add: must be a list of definitions");
        return;
    }
    for (const json& e : list) {
        std::string rep;
        const KilnResult rc = nc_define(owner, kind, e.dump(), true, source, &rep);
        json r = json::parse(rep, nullptr, false);
        const std::string name = e.is_object() && e.contains("name") && e["name"].is_string() ? e["name"].get<std::string>() : "?";
        if (rc != KILN_OK) out->errors.push_back(std::string(sec) + " add " + name + ": " + (r.is_object() && r.contains("error") ? r["error"].get<std::string>() : rep));
        else {
            ++out->applied;
            if (r.is_object() && r.contains("warning")) out->warnings.push_back(std::string(sec) + " add " + name + ": " + r["warning"].get<std::string>());
        }
    }
}

void nc_packs_begin() {
    std::lock_guard lock(store_mutex());
    for (const DefPtr& d : g_defs)
        if (d->pack) d->seen = false;
}

void nc_packs_end() {
    bool changed = false;
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (d->pack && !d->seen && !d->orphan) {
                d->orphan = true;
                ++g_export_changes;
                changed = true;
                LOGI("new content: %s %s is no longer in any data pack; it stays registered until the server restarts%s",
                     d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d->name.c_str(),
                     d->kind == KILN_CONTENT_RECIPES ? " (taken off its station)" : "");
            }
    }
    if (changed) {
        g_version.fetch_add(1);
        const uintptr_t aw = active_world();
        if (aw && g_api->on_world_thread(active_kind())) sync_world(active_kind(), aw);
    }
}

void nc_world_ready(uintptr_t world, uint32_t kind) {
    if (!N.on) return;
    sync_world(kind, world);
}

void nc_world_stopping(uintptr_t world) {
    for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k)
        if (g_ws[k].world == world) {
            if (k == KILN_WORLD_SERVER) loot_world_reset(), drops_world_reset();
            reset_ws(k, 0, 0);
        }
}

namespace {
// FNV-1a over what a listing entry shows (nc_definitions_json).
struct Fingerprint {
    uint64_t h = 1469598103934665603ull;
    void add(const void* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 1099511628211ull;
    }
    template <class T>
    void add(const T& v) { add(&v, sizeof v); }
    void add(const std::string& s) {
        add(s.size());
        add(s.data(), s.size());
    }
    void add(const std::vector<std::string>& v) {
        add(v.size());
        for (const std::string& s : v) add(s);
    }
};
}  // namespace

uint64_t nc_export_fingerprint() {
    std::lock_guard lock(store_mutex());
    Fingerprint f;
    f.add(g_defs.size());
    for (const DefPtr& d : g_defs) {
        if (d->export_body == 0 || d->export_version != d->version) {
            Fingerprint body;
            body.add(d->text);  // the normalized body, not its version (a pack undo may restore the exact same content)
            d->export_body = body.h;
            d->export_version = d->version;
        }
        f.add(d->kind), f.add(d->guid), f.add(d->export_body), f.add(d->orphan), f.add(d->placeholder), f.add(d->internal), f.add(d->mod);
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            const WorldState& ws = g_ws[k];
            const bool in = ws.world && (d->kind == KILN_CONTENT_ITEMS ? ws.items.count(d->id) != 0 : ws.recipes.count(d->id) != 0);
            f.add(in);
        }
    }
    return f.h;
}

uint64_t nc_export_changes() { std::lock_guard lock(store_mutex()); return g_export_changes; }

std::string nc_definitions_json() {
    PhaseTimer pt(PH_LISTING);
    std::lock_guard lock(store_mutex());
    // Each entry's text is kept with its fingerprint (what it shows) and made again only when that changed: tools ask for the listing
    // every second, and making all of it costs a fraction of a millisecond per definition, under the store lock.
    const KilnAssetsApi* icons = assets_api();
    std::string out = "[";
    for (const DefPtr& d : g_defs) {
        if (d->internal) continue;
        uint8_t in_world[KILN_WORLD_KINDS] = {};
        bool listed = false;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            const WorldState& ws = g_ws[k];
            listed = listed || ws.listed.count(d->id);
            if (ws.world) in_world[k] = d->kind == KILN_CONTENT_ITEMS ? ws.items.count(d->id) != 0 : ws.recipes.count(d->id) != 0;
        }
        const int32_t icon = !d->icon_file.empty() && icons && icons->icon_state ? icons->icon_state(d->guid) : -2;
        Fingerprint f;
        f.add(in_world), f.add(listed), f.add(icon), f.add(d->version), f.add(d->orphan), f.add(d->placeholder);
        f.add(d->error), f.add(d->warnings), f.add(d->gear_notes), f.add(d->icon_problem), f.add(d->owner_label), f.add(d->source), f.add(d->mod);
        const uint32_t root = d->kind == KILN_CONTENT_ITEMS ? g_shown_roots.root_of(d->id) : 0;
        f.add(d->icon_guid), f.add(d->base_guid), f.add(root);
        if (f.h != d->listed_as || d->listed.empty()) {
            char idb[16];
            std::snprintf(idb, sizeof idb, "0x%08x", d->id);
            json w = json::array();
            for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k)
                if (in_world[k]) w.push_back(wname(k));
            json e = {{"kind", d->kind == KILN_CONTENT_ITEMS ? "item" : "recipe"}, {"guid", d->guid_s}, {"id", idb},
                      {"name", d->name}, {"base", d->base}, {"owner", d->owner_label}, {"source", d->source},
                      {"state", d->orphan ? "orphaned" : (w.empty() ? (d->error.empty() ? "pending" : "error") : "registered")},
                      {"worlds", w}, {"version", d->version}, {"mod", d->mod}};
            if (d->placeholder) e["placeholder"] = true;
            if (!d->error.empty()) e["error"] = d->error;
            if (!d->display.empty()) e["displayName"] = d->display;
            json warn = json::array();
            for (const std::string& x : d->warnings) warn.push_back(x);
            for (const std::string& x : d->gear_notes) warn.push_back(x);
            if (!d->icon_problem.empty()) warn.push_back(d->icon_problem);
            if (!warn.empty()) e["warnings"] = warn;
            if (d->kind == KILN_CONTENT_ITEMS) {
                json langs = json::array();
                std::set<std::string> ls;
                for (const TextSet& t : d->texts)
                    for (auto& [k, v] : t) ls.insert(k);
                for (const std::string& k : ls) langs.push_back(k);
                if (!langs.empty()) e["languages"] = langs;
                // the UI texture the game draws for this item while kiln.assets serves no icon under its own GUID (the base
                // item's, or "icon"'s): Kiln.Ui's Ui.ItemImage draws the same (0.2.0-dev.29.15)
                e["iconGuid"] = guid_text(d->icon_guid);
                e["baseGuid"] = guid_text(d->base_guid);  // the item it was cloned from (its name when the definition gives none)
                if (root) {  // the game item at the end of its BaseOn chain: the client hooks on the game's shown-item swap decide by it
                    char rb[16];
                    std::snprintf(rb, sizeof rb, "0x%08x", root);
                    e["rootBase"] = rb;
                }
                if (!d->icon_file.empty()) {
                    e["iconFile"] = d->icon_file;
                    if (icon != -2) {
                        static const char* const st[] = {"none", "pending", "served", "failed"};
                        e["iconState"] = icon >= 0 && icon <= 3 ? st[icon] : "?";
                    }
                }
            }
            e["definition"] = d->body;
            if (d->kind == KILN_CONTENT_RECIPES) e["listed"] = listed;
            d->listed = e.dump();
            d->listed_as = f.h;
        }
        if (out.size() > 1) out += ',';
        out += d->listed;
    }
    out += ']';
    return out;
}

std::string nc_info_json(const std::string& refs_json) {
    json j = json::object();
    json langs = json::array();
    {
        std::lock_guard lock(g_text_mu);
        load_languages();
        for (const std::string& k : g_lang_keys) langs.push_back(k);  // index = keen::LanguageId
    }
    j["languages"] = langs;
    j["textLanguage"] = g_loca_lang_off != 0;
    j["loca"] = N.loca;
    j["icons"] = N.uitex;
    j["assets"] = assets_api() != nullptr;
    json ph = json::array();
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (d->placeholder && !d->orphan) {
                char idb[16];
                std::snprintf(idb, sizeof idb, "0x%08x", d->id);
                ph.push_back({{"guid", d->guid_s}, {"id", idb}, {"name", d->name}, {"mod", d->mod}});
            }
    }
    j["placeholders"] = ph;
    j["loot"] = {{"on", N.loot}, {"rolls", g_loot_calls.load()}, {"extended", g_loot_extended.load()}};
    std::vector<uintptr_t> extra;
    uintptr_t lreg = 0;
    {
        std::lock_guard lock(g_loot_mu);
        extra = g_loot_extra;
        lreg = g_loot_reg;
    }
    j["loot"]["items"] = extra.size();
    // self-check (server world thread): the roll's own getter (through the hook) returns the game's entries followed
    // by the new ones, and LootFind's map has them
    if (N.loot && lreg && g_api->on_world_thread(KILN_WORLD_SERVER)) {
        LootSpan sp{};
        reinterpret_cast<LootSpan*(__fastcall*)(LootSpan*, uintptr_t)>(N.loot_items_fn)(&sp, lreg);
        uint32_t tail_ok = 0, find_ok = 0;
        for (size_t i = 0; i < extra.size() && sp.count >= extra.size(); ++i) {
            uint32_t want = 0, got = 0;
            rdv(extra[i] + LL.id, want);
            rdv(sp.data + (sp.count - extra.size() + i) * LL.size + LL.id, got);
            tail_ok += want && want == got;
            find_ok += map_get(lreg + E.lootreg_map, want) == extra[i];
        }
        j["loot"]["getter"] = {{"count", sp.count}, {"newAtTheEnd", tail_ok}, {"lootFind", find_ok}};
    }
    j["refs"] = json::parse(refs_json, nullptr, false);
    return j.dump();
}

bool nc_is_new(uint32_t kind, uint32_t id) {
    PhaseTimer pt(PH_IS_NEW);
    std::lock_guard lock(store_mutex());
    return g_index.with_id(kind, id) != nullptr;
}

// A UI texture key looked up as another until kiln.assets serves an icon under it (hk_uitex): a block's PNG icon on a
// status or a perk, whose key the UI cache only knows once the icon is SERVED. Stays for the session, as an item's.
bool nc_icon_alias(const uint8_t from[16], const uint8_t to[16]) {
    if (!N.uitex) return false;
    set_alias(from, to);
    return true;
}

// A boot generation's prepared definitions that are not published (chapter 08): taken out whole while no world has bound (before the
// game's entry point nothing has); once one has, they are only set aside as nc_undefine_owner does.
bool nc_lab_refuse(const std::string& guid, const std::string& why) {
    std::lock_guard lock(store_mutex());
    for (const DefPtr& dp : g_defs)
        if (dp && lower(dp->guid_s) == lower(guid)) {
            dp->lab_refuse = why;
            return true;
        }
    return false;
}

void nc_boot_failed(std::vector<BootFailed>* out) {
    for (const DefPtr& dp : g_defs)
        if (dp && !dp->error.empty() && (dp->owner_label.rfind("boot:", 0) == 0 || dp->owner_label.rfind("bootpack:", 0) == 0))
            out->push_back({dp->mod, dp->name, std::string(dp->kind == KILN_CONTENT_ITEMS ? "item " : "recipe ") + dp->name + " (" + dp->guid_s +
                                                   ") was not registered when a world loaded its registries: " + dp->error});
}

uint32_t nc_forget_unbound(KilnOwner owner) {
    uint32_t n = 0;
    {
        std::lock_guard lock(store_mutex());
        bool bound = false;
        for (const WorldState& ws : g_ws) bound |= ws.world != 0;
        if (!bound) {
            std::vector<DefPtr> gone;
            for (const DefPtr& d : g_defs)
                if (d->owner == owner) gone.push_back(d);
            for (const DefPtr& d : gone) {
                if (auto it = g_index.guid.find(DefIndex::key(d->kind, d->guid)); it != g_index.guid.end() && it->second == d) g_index.guid.erase(it);
                if (d->kind == KILN_CONTENT_ITEMS)
                    if (auto it = g_index.guid_text.find(d->guid_s); it != g_index.guid_text.end() && it->second == d) g_index.guid_text.erase(it);
                if (auto it = g_index.name.find(DefIndex::key(d->kind, lower(d->name))); it != g_index.name.end()) {
                    std::erase(it->second, d);
                    if (it->second.empty()) g_index.name.erase(it);
                }
                if (auto it = g_index.id.find((uint64_t(d->kind) << 32) | d->id); it != g_index.id.end()) {
                    std::erase(it->second, d);
                    if (it->second.empty()) g_index.id.erase(it);
                }
            }
            std::erase_if(g_defs, [&](const DefPtr& d) { return d->owner == owner; });
            n = static_cast<uint32_t>(gone.size());
            if (n) ++g_export_changes;
        }
    }
    if (n) {
        g_version.fetch_add(1);
        LOGI("new content: %u unpublished definition(s) of %s taken out (no world had them)", n, owner_label(owner).c_str());
        return n;
    }
    return nc_undefine_owner(owner);
}

// A private boot-only protocol. The public kiln.content table is unchanged. The caller uses a unique process owner,
// and may abort even a finished pack while the enclosing OnBoot generation has not passed its entry barrier.
extern "C" __declspec(dllexport) KilnResult KILN_CALL kc_nc_boot_pack_v1(
    uint32_t operation, KilnOwner owner, uint32_t kind, const char* document, size_t length,
    char* report, size_t capacity, size_t* written) {
    const auto reply = [&](KilnResult result, const std::string& text) {
        if (written) *written = text.size();
        if (report && capacity) {
            const size_t count = std::min(capacity - 1, text.size());
            std::memcpy(report, text.data(), count);
            report[count] = 0;
        }
        return result;
    };
    try {
        if (!owner || (!document && length) || length > (16u << 20))
            return reply(KILN_ERR_INVALID_ARGUMENT, "invalid native boot pack request");
        KilnSessionInfo session{};
        session.size = sizeof session;
        if (!g_api->session || g_api->session(&session) != KILN_OK)
            return reply(KILN_ERR_UNAVAILABLE, "cannot verify the before-world native boot boundary");
        for (uint32_t world = 0; world < KILN_WORLD_KINDS; ++world)
            if (session.worlds[world] || session.sessions[world])
                return reply(KILN_ERR_UNAVAILABLE, "a world already ran; native boot content requires a restart");
        {
            std::lock_guard lock(store_mutex());
            for (const auto& world : g_ws)
                if (world.world) return reply(KILN_ERR_UNAVAILABLE, "a content registry is bound to a world");
        }
        const std::string text(document ? document : "", length);
        if (operation == bootpack::Begin) {
            const json input = json::parse(text, nullptr, false, true);
            if (!input.is_object() || !input.contains("mod") || !input["mod"].is_string() ||
                !valid_name(input["mod"].get<std::string>()))
                return reply(KILN_ERR_INVALID_ARGUMENT, "native boot pack needs its mod id");
            {
                std::lock_guard lock(store_mutex());
                for (const auto& definition : g_defs)
                    if (definition->owner == owner)
                        return reply(KILN_ERR_INVALID_ARGUMENT, "native boot owner already has definitions");
            }
            set_owner_label(owner, "bootpack:" + input["mod"].get<std::string>());
            {
                std::lock_guard lock(g_text_mu);
                if (!g_boot_text_undo.try_emplace(owner).second)
                    return reply(KILN_ERR_INVALID_ARGUMENT, "native boot owner already has a transaction");
            }
            return reply(KILN_OK, "prepared");
        }
        if (operation == bootpack::Abort) {
            std::array<std::unique_ptr<TextMap>, kShards> next;
            {
                std::lock_guard lock(g_text_mu);
                const auto transaction = g_boot_text_undo.find(owner);
                if (transaction == g_boot_text_undo.end()) return reply(KILN_OK, "already withdrawn");
                std::string why;
                for (const auto& [tag, change] : transaction->second.changes) {
                    const size_t shard = tag & (kShards - 1);
                    if (next[shard]) continue;
                    next[shard] = std::make_unique<TextMap>();
                    const auto* current = g_texts[shard].load();
                    if (!transaction->second.restore(current ? *current : TextMap{}, next[shard].get(),
                            [&](uint32_t key) { return (key & (kShards - 1)) == shard; }, &why))
                        return reply(KILN_ERR_INTERNAL, "text rollback invariant: " + why);
                }
                // All tags were checked and every replacement allocated before the first shard is changed.
                for (size_t shard = 0; shard < kShards; ++shard)
                    if (next[shard]) g_texts[shard].store(next[shard].release());
                g_text_gen.fetch_add(1, std::memory_order_release);
            }
            nc_forget_unbound(owner);
            {
                std::lock_guard lock(store_mutex());
                for (const auto& definition : g_defs)
                    if (definition->owner == owner)
                        return reply(KILN_ERR_INTERNAL, "definition rollback invariant: owner still has a definition");
            }
            {
                std::lock_guard lock(g_text_mu);
                g_boot_text_undo.erase(owner);
            }
            return reply(KILN_OK, "withdrawn");
        }
        {
            std::lock_guard lock(g_text_mu);
            const auto transaction = g_boot_text_undo.find(owner);
            if (transaction == g_boot_text_undo.end() || !transaction->second.recording)
                return reply(KILN_ERR_UNAVAILABLE, "native boot transaction is absent or finished");
            if (operation == bootpack::Finish) {
                transaction->second.recording = false;
                return reply(KILN_OK, "committed");
            }
        }
        if (operation == bootpack::Define) {
            struct Scope {
                KilnOwner previous;
                explicit Scope(KilnOwner value) : previous(t_boot_text_owner) { t_boot_text_owner = value; }
                ~Scope() { t_boot_text_owner = previous; }
            } scope(owner);
            std::string result;
            const KilnResult status = nc_define(owner, kind, text, false, "native boot pack", &result);
            return reply(status, result);
        }
        if (operation == bootpack::Text) {
            const json input = json::parse(text, nullptr, false, true);
            if (!input.is_object() || !input.contains("tag") || !input["tag"].is_number_unsigned() || !input.contains("texts"))
                return reply(KILN_ERR_INVALID_ARGUMENT, "native boot text needs tag and texts");
            set_texts(input["tag"].get<uint32_t>(), cm_texts(input["texts"].dump()), owner);
            return reply(KILN_OK, "text staged");
        }
        return reply(KILN_ERR_INVALID_ARGUMENT, "unknown native boot operation");
    } catch (const std::exception& error) {
        return reply(KILN_ERR_INTERNAL, std::string("native boot content: ") + error.what());
    } catch (...) {
        return reply(KILN_ERR_INTERNAL, "native boot content raised an unknown exception");
    }
}

uint32_t nc_undefine_owner(KilnOwner owner) {
    uint32_t n = 0;
    {
        std::lock_guard lock(store_mutex());
        for (const DefPtr& d : g_defs)
            if (d->owner == owner && !d->orphan) d->orphan = true, ++g_export_changes, ++n;
    }
    if (n) {
        g_version.fetch_add(1);
        LOGI("new content: %u definition(s) of %s set aside (items stay registered until the process ends; recipes leave their station)",
             n, owner_label(owner).c_str());
        const uintptr_t aw = active_world();
        if (aw && g_api->on_world_thread(active_kind())) sync_world(active_kind(), aw);
    }
    return n;
}

// <game>/kiln, from the host (empty: not known)
std::string kiln_dir() {
    char b[1024];
    size_t n = 0;
    if (!g_api->path || g_api->path(KILN_PATH_KILN, b, sizeof b, &n) != KILN_OK || !n || n >= sizeof b) return {};
    return std::string(b, n);
}

// Kiln's universal null item: the first definition on every side (a client, a dedicated server, a hosted game's both worlds), before
// any mod's content, so nothing a mod loads or fails to load can affect it. A sword's record is complete for every reader (hand,
// armour slot, UI); the item is inert (no perks) and no stack is ever cut in the client's own simulation. Its name and description
// are in every language Kiln ships (Kiln's own locale files, the game's language picks); its icon is Kiln's, on a client with the file.
// It is internal: in every world's registry, in no list a mod, the sync or a selector sees (kNullItemId). On a dedicated server it
// only reserves its id. A refusal leaves g_unknown_id 0: everything built on it stays off.
void define_null_item() {
    const std::string kiln = kiln_dir();
    std::vector<std::string> skipped;
    std::map<std::string, missing::Texts> langs;
    if (kiln.empty()) {
        langs["en"] = langs["*"] = missing::english();
    } else {
        langs = missing::load_locales(std::filesystem::path(std::u8string(kiln.begin(), kiln.end())) / "locales", &skipped);
        for (const std::string& why : skipped) LOGW("new content: the null item's texts: locale file %s", why.c_str());
    }
    const missing::Texts& en = missing::english();
    g_missing_langs = langs;
    json texts = json::object();
    for (const auto& [lang, t] : langs)
        if (lang != "*" && valid_lang(lang_key(lang))) texts[lang_key(lang)] = {{"name", t.name}, {"description", t.description}};
    json def = {{"guid", kNullItemGuid}, {"name", kNullItemName}, {"base", "Weapon_T1_1H_SwordEpic_01"},
                {"displayName", en.name}, {"description", en.description}, {"texts", texts},
                {"perks", json::array({"none", "none", "none", "none", "none"})},
                {"fields", {{"maxStackSize", 65535}}}};
    if (g_api->side() == KILN_SIDE_CLIENT && !kiln.empty())
        if (const std::string icon = kiln + "\\assets\\missing-mod-item.png"; path_exists(icon)) def["icon"] = icon;
    std::string rep;
    const KilnResult rc = nc_define(g_owner, KILN_CONTENT_ITEMS, def.dump(), false, "kiln (null item)", &rep);
    uint8_t g[16];
    guid_parse(kNullItemGuid, g);
    std::lock_guard lock(store_mutex());
    if (const DefPtr d = find_def(KILN_CONTENT_ITEMS, g); rc == KILN_OK && d && d->id == kNullItemId) {
        d->internal = true;
        g_unknown_id = d->id;
    } else {
        LOGW("new content: the null item (Missing mod item) was refused (%d): %s", rc, rep.c_str());
    }
}

// Client worlds: registration at registry load, and answers for unknown ids. Everything here fails soft: without a
// hook the definitions go in at the first Pre as before and a miss stays NULL (kiln.log says so).
void early_boot() {
    const auto file = [](const char* n) { return path_exists(data_dir() + "\\content\\" + n); };
    g_early_test = file("early-test");
    g_no_answers = file("no-unknown-items");
    define_null_item();  // every side, before the side test below: the item reserves its id on a dedicated server too
    if (g_api->side() != KILN_SIDE_CLIENT && !g_early_test) return;
    if (g_early_test) {
        g_early_kind = KILN_WORLD_SERVER;
        LOGW("new content: <kiln>/data/content/early-test: the client worlds' early registration runs on the server world (lab check)");
    }
    const auto sym = [](const char* n, uintptr_t* out) { return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out; };
    int64_t storage = 0, kind = 0;
    uintptr_t reg_fn = 0, upd_fn = 0;
    bool early = !file("no-early-registration") && sym("RegisterSingleton", &reg_fn) && sym("content/ItemRegistryUpdate", &upd_fn) &&
                 g_api->constant(KilnStr{"world.storage", 13}, &storage) == KILN_OK && g_api->constant(KilnStr{"storage.kind", 12}, &kind) == KILN_OK;
    if (early) {
        g_kind_off = storage + kind;
        g_regsingleton_hook.install(g_api, g_owner, reg_fn, reinterpret_cast<void*>(&hk_regsingleton), "RegisterSingleton");
        g_itemupdate_hook.install(g_api, g_owner, upd_fn, reinterpret_cast<void*>(&hk_itemupdate), "content/ItemRegistryUpdate");
        early = static_cast<bool>(g_regsingleton_hook) && static_cast<bool>(g_itemupdate_hook);
        if (g_regsingleton_hook) g_regsingleton_orig = g_regsingleton_hook.original<FourArgFn>();
        if (g_itemupdate_hook) g_itemupdate_orig = g_itemupdate_hook.original<FourArgFn>();
    }
    // The item lookup is hooked on first need (itemfind_hooked), not here; the lab's early-test file hooks it at boot.
    bool unknown = !g_no_answers && g_unknown_id && sym("content/ItemRegistryFind", &g_itemfind_fn);
    if (unknown && g_early_test) {
        g_itemfind_tried = true;
        unknown = g_itemfind_hook.install(g_api, g_owner, g_itemfind_fn, reinterpret_cast<void*>(&hk_itemfind),
                                          "content/ItemRegistryFind");
    }
    LOGI("new content: client worlds: registration at registry load %s, unknown item ids %s", early ? "on" : "OFF (at the first Pre)",
         !unknown         ? "NOT answered (a miss stays NULL)"
         : g_itemfind_hook ? "answered by a placeholder (the game's item lookup is hooked at boot: early-test)"
                           : "answered by a placeholder when needed (the game's item lookup is hooked when a client world's item "
                             "registry loads, and only if this game joined a server or mods define items)");
}

namespace {
bool g_menu_wanted = false;  // content.recipe_menu resolved (N.menu then says whether its hook went in)
}  // namespace

// kiln.stationmenus' row stationmenus.render (menulayout.h): a game client with the crafting-menu hook and the menu's layout as Kiln
// knows it (tab and set sizes, their labels and ids, from the game's reflection; read once it is there). Any thread.
bool nc_menu_render(uint32_t* reason, std::string* detail) {
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT) {
        *reason = KILN_CAP_REASON_WRONG_SIDE;
        *detail = "a dedicated server stores and sends station menus; it draws none";
        return false;
    }
    if (!N.menu) {
        *reason = g_menu_wanted ? KILN_CAP_REASON_FAULTED : KILN_CAP_REASON_SYMBOL_MISSING;
        *detail = g_menu_wanted ? "the hook on the crafting menu's lookup (content/CraftMenuCategories) could not be installed"
                                : "needs content.recipe_menu: the crafting menu's lookup or its layout did not resolve on this build";
        return false;
    }
    static std::mutex mu;
    static int state = 0;  // 0 not readable yet, 1 as Kiln knows it, 2 different
    static CmLayout seen;
    std::lock_guard lock(mu);
    if (state == 0) {
        const CmLayout c = cm_read_layout();
        if (c.gsize || c.ssize) seen = c, state = c.ok ? 1 : 2;
    }
    if (state == 0) {
        *reason = KILN_CAP_REASON_SESSION;
        *detail = "waits for the crafting menu's types in the game's reflection";
        return false;
    }
    if (state == 2) {
        char b[160];
        std::snprintf(b, sizeof b, "the crafting menu's layout differs on this build (tab %u B, set %u B; Kiln knows 0x%llx / 0x%llx)", seen.gsize,
                      seen.ssize, static_cast<unsigned long long>(N.cat_stride), static_cast<unsigned long long>(N.sub_stride));
        *reason = KILN_CAP_REASON_SYMBOL_MISSING;
        *detail = b;
        return false;
    }
    *reason = KILN_CAP_REASON_NONE;
    *detail = "draws station menu layouts in the crafting menu (content.recipe_menu)";
    return true;
}

void nc_boot() {
    auto sym = [](const char* n, uintptr_t* out) {
        return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out;
    };
    auto cst = [](const char* n, int64_t* out) { return g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; };
    auto feat = [](const char* n) { return g_api->feature(KilnStr{n, std::strlen(n)}); };
    int64_t map2 = 0, all_res = 0;
    N.on = E.items && E.reflection && feat("content.new") && cst("content/items.map2", &map2) && map2 == E.items_map &&
           cst("content/recipes.workshops", &N.ws_map) && cst("content/recipes.ws_stride", &N.ws_stride) &&
           cst("content/recipes.ws_count", &N.ws_count) && cst("content/recipes.ws_max", &N.ws_max) &&
           N.ws_stride >= N.ws_count + 2 && N.ws_count >= N.ws_max * 8 && N.ws_max > 0 && N.ws_max <= 4096;
    if (!N.on) {
        LOGW("new content off on this build (content.new %s)", feat("content.new") ? "inconsistent" : "missing");
        g_text_reason = KILN_CAP_REASON_SYMBOL_MISSING;
        g_text_off = "needs content.new: kiln.content's client hooks (the text lookup among them) are off on this build";
        return;
    }
    // client only: names, icons, the crafting UI
    uintptr_t locarec = 0;
    N.loca = feat("content.loca") && sym("content/LocaLookup", &N.loca_fn) && sym("content/LocaRecord", &locarec) &&
             cst("content/loca.special", &N.loca_special);
    // the LocaPool's current language (keen::LanguageId), read by the loca hooks to pick a definition's text
    int64_t lang_off = 0;
    if (N.loca && feat("content.loca_language") && cst("content/loca.language", &lang_off) && lang_off > 0x20 && lang_off < 0x400)
        g_loca_lang_off = lang_off;
    N.uitex = feat("content.ui_texture") && sym("content/UiTextureGet", &N.uitex_fn);
    uintptr_t menu_fn = 0;
    N.menu = feat("content.recipe_menu") && sym("content/CraftMenuCategories", &menu_fn) && sym("content/UiApp", &N.ui_app) &&
             cst("content/ui.app_config", &N.app_config) &&
             cst("content/ui.menu_workshops", &N.menu_ws) && cst("content/ui.menu_category_stride", &N.cat_stride) &&
             cst("content/ui.menu_category_subs", &N.cat_subs) && cst("content/ui.menu_sub_stride", &N.sub_stride) &&
             cst("content/ui.menu_sub_recipes", &N.sub_recipes);
    int64_t vb = 0;
    N.ui_refresh = feat("content.recipe_ui_refresh") && cst("content/ui.version_a", &N.ui_version) &&
                   cst("content/ui.version_b", &vb) && vb == N.ui_version + 4 && N.ui_version > 0 && N.ui_version < 0x100000;
    N.recipe_ui = feat("content.recipe_ui") && sym("content/RecipeAll", &N.recipe_all_fn) &&
                  cst("content/recipes.all_array", &N.all_array) && cst("content/recipes.resource", &all_res) &&
                  all_res == E.recipes_resource;
    const bool loca_wanted = N.loca;
    if (N.loca) {
        g_loca_hook.install(g_api, g_owner, N.loca_fn, reinterpret_cast<void*>(&hk_loca), "content/LocaLookup");
        g_locarec_hook.install(g_api, g_owner, locarec, reinterpret_cast<void*>(&hk_locarec), "content/LocaRecord");
        N.loca = static_cast<bool>(g_loca_hook) && static_cast<bool>(g_locarec_hook);
    }
    // text_language() / item_name() (since 0.2.0-dev.32.17): the pool's languages, its two slots and the per-slot search
    if (N.loca && g_loca_lang_off && feat("content.loca_tables") && cst("content/loca.language", &LT.language) &&
        cst("content/loca.fallback_language", &LT.fallback_language) && cst("content/loca.active_slot", &LT.selected_slot) &&
        cst("content/loca.fallback_slot", &LT.fallback_slot) && cst("content/loca.slot_table", &LT.slot_table) &&
        sym("content/LocaSlotFind", &LT.slot_find) && LT.language == g_loca_lang_off && LT.fallback_language > 0 &&
        LT.selected_slot > 0 && LT.fallback_slot > 0 && LT.slot_table > 0 && LT.selected_slot != LT.fallback_slot) {
        LT.on = true;
    } else if (N.loca) {
        if (feat("content.loca_tables")) {  // resolved, but not a layout the readers can use: nothing is guessed
            char b[200];
            std::snprintf(b, sizeof b, "content.loca_tables is inconsistent on this build (language +%#llx / +%#llx, fallback +%#llx, "
                          "slots +%#llx / +%#llx, table +%#llx)", static_cast<unsigned long long>(LT.language),
                          static_cast<unsigned long long>(g_loca_lang_off), static_cast<unsigned long long>(LT.fallback_language),
                          static_cast<unsigned long long>(LT.selected_slot), static_cast<unsigned long long>(LT.fallback_slot),
                          static_cast<unsigned long long>(LT.slot_table));
            LT.why = b;
            LT.reason = KILN_CAP_REASON_FAULTED;
        } else {
            LT.why = "needs content.loca_tables: the game's text pool layout did not resolve on this build";
        }
        LOGW("new content: text_language() and item_name() off: %s", LT.why.c_str());
    } else {
        LT.why = "needs content.loca: the game's text lookup did not resolve on this build";
    }
    // text(): the game's texts (the row content.text, reported by nc_text_boot)
    g_text_on = N.loca;
    g_text_reason = loca_wanted ? KILN_CAP_REASON_FAULTED : KILN_CAP_REASON_SYMBOL_MISSING;
    g_text_off = loca_wanted ? "the hook on the game's text lookup (content/LocaLookup) could not be installed"
                             : "needs content.loca: the game's text lookup did not resolve on this build";
    if (N.uitex) {
        N.uitex = g_uitex_hook.install(g_api, g_owner, N.uitex_fn, reinterpret_cast<void*>(&hk_uitex), "content/UiTextureGet");
    }
    // the game's shown-item swap (shown_self.h): a new item the game would show as its root base shows as itself; each of the
    // three places on its own (a build without one names such a copy after its base there only)
    uintptr_t shown_fn = 0, shown_tip = 0, shown_pres = 0;
    int64_t shown_name = -1, shown_description = -1, shown_present = -1;
    if (feat("content.shown_self") && sym("content/ItemShown", &shown_fn)) {
        if (cst("content/shown.name", &shown_name) && cst("content/shown.description", &shown_description) &&
            cst("content/shown.present", &shown_present) && shown::identity_layout(shown_name, shown_description, shown_present))
            N.shown = g_shown_hook.install(g_api, g_owner, shown_fn, reinterpret_cast<void*>(&hk_item_shown), "content/ItemShown");
        else
            LOGW("new content: item view shown-self hook off: the build's answer layout differs from Kiln's Identity");
    }
    if (feat("content.shown_self_tooltip") && sym("content/ItemShownTooltip", &shown_tip))
        N.shown_tooltip = g_shown_tooltip_hook.install(g_api, g_owner, shown_tip, &hk_shown_tooltip, "content/ItemShownTooltip");
    if (feat("content.shown_self_presentation") && sym("content/ItemShownPresentation", &shown_pres))
        N.shown_presentation =
            g_shown_presentation_hook.install(g_api, g_owner, shown_pres, &hk_shown_presentation, "content/ItemShownPresentation");
    g_menu_wanted = N.menu;
    if (N.menu) {
        N.menu = g_menu_hook.install(g_api, g_owner, menu_fn, reinterpret_cast<void*>(&hk_menu), "content/CraftMenuCategories");
    }
    if (N.menu)  // kiln.craftmenu: kiln.ui's crafting-menu extension point (tabs, subcategories, which workshop)
        g_api->register_service(g_owner, KilnStr{KILN_CRAFTMENU_SERVICE, std::strlen(KILN_CRAFTMENU_SERVICE)}, &kCraftMenu);
    if (N.recipe_ui) {
        N.recipe_ui = g_all_hook.install(g_api, g_owner, N.recipe_all_fn, reinterpret_cast<void*>(&hk_all), "content/RecipeAll");
    }
    // random loot of new items: the candidate getter (server world; on a client it serves a hosted world)
    N.loot = E.loot && feat("content.loot_new") && sym("content/LootItems", &N.loot_items_fn) &&
             cst("content/lootreg.data", &N.lootreg_data) && cst("content/loot.items", &N.loot_items) &&
             N.lootreg_data > 0 && N.lootreg_data < 0x100 && N.loot_items == 0x14;
    if (N.loot && path_exists(data_dir() + "\\content\\no-loot-hook")) {
        LOGW("new content: <kiln>/data/content/no-loot-hook: random loot of new items off");
        N.loot = false;
    }
    if (N.loot) {
        g_lootitems_hook.install(g_api, g_owner, N.loot_items_fn, reinterpret_cast<void*>(&hk_lootitems), "content/LootItems");
        N.loot = static_cast<bool>(g_lootitems_hook) && loot_layout();
    }
    KilnHandle h = 0;
    g_api->subscribe_tick(g_owner, KILN_TICK_PRE, &on_server_pre, nullptr, &h);
    g_api->subscribe_world(g_owner, &on_world, nullptr, &h);
    if (g_api->side() == KILN_SIDE_CLIENT)
        g_api->subscribe_world_tick(g_owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &h);
    LOGI("new content on (workshop lists +0x%llx, %lld x %lld B); client parts: loca %s%s, item icons %s, crafting UI %s%s",
         (unsigned long long)N.ws_map, (long long)N.ws_max, (long long)N.ws_stride, N.loca ? "on" : "off",
         g_loca_lang_off ? " (per language)" : "", N.uitex ? "on" : "off", N.recipe_ui ? "on" : "off",
         N.ui_refresh ? " (+ refresh)" : "");
    {
        std::lock_guard lock(g_text_mu);
        load_languages();
    }
    LOGI("new content: random loot of new items %s, drop tables %s", N.loot ? "on" : "off", E.drops ? "on" : "off");
    if (g_api->side() == KILN_SIDE_CLIENT)
        LOGI("new content: a copy of a building tool shows as itself in the item view %s, the tooltip %s, the item presentation %s",
             N.shown ? "on" : "off", N.shown_tooltip ? "on" : "off", N.shown_presentation ? "on" : "off");
    if (N.menu) LOGI("new content: crafting menu lists on (app %p +0x%llx, workshops +0x%llx)", reinterpret_cast<void*>(N.ui_app),
                     (unsigned long long)N.app_config, (unsigned long long)N.menu_ws);
    early_boot();
}

}  // namespace kc
