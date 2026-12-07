// SPDX-License-Identifier: MIT
// gate: binder playerState (rules.*: creative rules applied where the game decides them)
// kiln.rules' creative hooks (docs/re/creative-mode-146.md, "Part 3 research"; docs/kiln/services/rules.md):
//
//  - map reveal (client): the fog of war's per-frame discover call (FogDiscover, its only caller the fog_of_war
//    system) is called with a wider range (MAP_RADIUS), or, once per FogOfWar object (MAP_WHOLE), with a grid of
//    circles over the map, a few per frame, so no frame marks every fog tile dirty. The game saves what is uncovered.
//  - free crafting (server world): the recipe function pays through the inventory payment (rules.cpp hooks it for the
//    storage upgrade and asks pay_free for every other call) or, for recipes with flag 0x40, through a second payer
//    with the same arguments (its only caller is the recipe function; hooked here). Answering 0 is the payment's "paid":
//    nothing goes into the transaction, the recipe's output still does, all in the game's own transaction. Only when
//    the transaction's operator crafts from its own inventory (operator == owner) and has FREE_CRAFTING.
//  - craft buttons (client): every crafting menu (the inventory, a crafting station, an NPC crafter, the altar) enables
//    Craft and Craft x10 only for the cached status 1 of its own dry run (RecipeApply on a transaction it always rolls
//    back; docs/re/stations.md §10.2). kiln-items' scoped dry run (stations.cpp) asks kiln_rules_free_crafting_preview
//    below and, for the local player's FREE_CRAFTING, answers that dry run's material payment "paid", as the server's
//    payment answers the real craft; the game's own eligibility, water and output-space checks still decide. Nothing of
//    the menu is hooked here: the status cache (UiCraftableAmount) holds statuses, not counts, so its old hook, which
//    raised the value to the amount asked, could not enable a refused Craft and turned a ready Craft x10 into 10.
//  - kept consumables (server world): the spawn path's `consume` and PayUsageCost's `consume` (arrows, thrown items,
//    spell ammunition) and ApplyBuffEvent's `consume` in actor_apply_buff (food, drinks, potions, bandages: the item
//    goes, then the buff applies) each remove the used item with InventoryRemoveItems(out, tx, actor, item, slot, 1)
//    and commit only on {error 0, missing 0}. For those calls (return addresses) and an actor with KEEP_CONSUMABLES the
//    removal answers {0, 0} without queueing anything (the buff still applies: it runs after a successful removal).
//
// Every hook body runs under a structured-exception guard; a fault counts, and the game's own path runs.
// None of them is installed while Creative Mode (the Flame mod "creative", kiln.flame) runs: it hooks the same functions.
// A Creative Mode that kiln.flame says has no symbols for this game build (it switched its game features off) does not
// count (flame_creative).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "creative.h"
#include "creative_math.h"
#include "kiln_flame.h"
#include "kiln_call_site.hpp"
#include "kiln_hook.hpp"

namespace kiln_rules_creative {
namespace {

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;

void logf(int level, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) kiln_rules_bridge::log(level, b);
}

template <typename F>
bool sym(const char* name, F* out) {
    uintptr_t a = 0;
    if (g_api->symbol(KilnStr{name, std::strlen(name)}, &a) != KILN_OK || !a) return false;
    *out = reinterpret_cast<F>(a);
    return true;
}
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }
uintptr_t rva(uintptr_t a) { return a - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); }

// A resolved return address must follow a direct call (E8 rel32) to `target`: a stale symbol only turns a waiver off.
bool call_returns_to(uintptr_t ret, uintptr_t target) {
    __try {
        if (!ret || !target) return false;
        const auto* p = reinterpret_cast<const uint8_t*>(ret);
        int32_t rel = 0;
        std::memcpy(&rel, p - 4, 4);
        return p[-5] == 0xe8 && ret + static_cast<intptr_t>(rel) == target;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

struct Stats {
    // craft_ui: crafting-menu dry runs whose material payment free crafting answered "paid"
    // (kiln_rules_free_crafting_preview, below)
    std::atomic<uint64_t> map{0}, crafts{0}, craft_ui{0}, consumes{0}, faults{0};
    std::atomic<uint32_t> revealed{0};
} S;
std::atomic<uint32_t> g_hooks{0};

// =========================================================================================== map reveal ========

using FogDiscoverFn = void(__fastcall*)(void* fow, const float* pos, float range);
kiln::RawHook h_fog;
std::atomic<uint32_t> g_map_mode{KILN_RULES_MAP_DEFAULT};
std::atomic<float> g_map_radius{400.0f};
// the sweep (only the fog_of_war system calls FogDiscover, once a frame, so one thread at a time; the mutex is a guard)
std::mutex g_sweep_mu;
void* g_sweep_fow = nullptr;  // the FogOfWar being swept
void* g_done_fow = nullptr;   // the FogOfWar swept to the end
int g_sweep_next = 0;
creative_math::Sweep g_sweep;

bool read_map(void* fow, float* sx, float* sy) {
    __try {
        const auto* f = static_cast<const float*>(fow);
        *sx = f[0];
        *sy = f[1];
        return creative_math::map_ok(*sx, *sy);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool call_fog(void* fow, const float* pos, float range) {
    __try {
        h_fog.call<void>(fow, pos, range);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void sweep_step(void* fow) {
    std::unique_lock lock(g_sweep_mu, std::try_to_lock);
    if (!lock.owns_lock() || fow == g_done_fow) return;
    if (fow != g_sweep_fow) {
        float sx = 0, sy = 0;
        if (!read_map(fow, &sx, &sy)) {
            g_done_fow = fow;  // not a map this hook understands: leave it to the game
            S.faults.fetch_add(1, std::memory_order_relaxed);
            logf(KILN_LOG_WARN, "map reveal: the fog of war's map size is not sane; the whole-map reveal is off for this world");
            return;
        }
        g_sweep_fow = fow;
        g_sweep_next = 0;
        g_sweep = creative_math::sweep_for(sx, sy);
        logf(KILN_LOG_INFO, "map reveal: uncovering the whole map (%.0f x %.0f m, %d circles of %.0f m, %d a frame)", sx, sy,
             g_sweep.count(), creative_math::kSweepRadius, creative_math::kSweepPerFrame);
    }
    for (int k = 0; k < creative_math::kSweepPerFrame && g_sweep_next < g_sweep.count(); ++k, ++g_sweep_next) {
        float c[2];
        creative_math::sweep_center(g_sweep, g_sweep_next, &c[0], &c[1]);
        if (!call_fog(fow, c, 2.0f * creative_math::kSweepRadius)) {
            S.faults.fetch_add(1, std::memory_order_relaxed);
            g_done_fow = fow;
            return;
        }
        S.map.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_sweep_next >= g_sweep.count()) {
        g_done_fow = fow;
        S.revealed.fetch_add(1, std::memory_order_relaxed);
        logf(KILN_LOG_INFO, "map reveal: the whole map is uncovered");
    }
}

void __fastcall hk_fog(void* fow, const float* pos, float range) {
    if (idle()) { h_fog.call<void>(fow, pos, range); return; }
    const uint32_t mode = g_map_mode.load(std::memory_order_relaxed);
    const float r = creative_math::fog_range(mode, g_map_radius.load(std::memory_order_relaxed), range);
    if (r != range) S.map.fetch_add(1, std::memory_order_relaxed);
    if (r != range) {
        if (!call_fog(fow, pos, r)) {
            S.faults.fetch_add(1, std::memory_order_relaxed);
            h_fog.call<void>(fow, pos, range);
            return;
        }
    } else h_fog.call<void>(fow, pos, range);
    if (mode == KILN_RULES_MAP_WHOLE && fow) sweep_step(fow);
}

// ============================================================================================ free crafting ======

using PayFn = uint32_t(__fastcall*)(void* tx, int64_t* costs, uint32_t owner, uint32_t multiplier, void* extra);
kiln::RawHook h_alt;
uintptr_t g_recipe_ret = 0;  // the recipe function's call to the inventory payment returns here
int64_t g_tx_operator = 0;

bool read_operator(void* tx, uint32_t* out) {
    __try {
        *out = *reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(tx) + g_tx_operator);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The operator crafts from its own inventory and has FREE_CRAFTING.
bool craft_free(void* tx, uint32_t owner) {
    if (idle()) return false;
    uint32_t op = 0;
    if (!tx || g_tx_operator <= 0 || !read_operator(tx, &op)) return false;
    if (!op || op != owner) return false;
    KilnRulesPlayer r{};
    return kiln_rules_bridge::rules_of(op, &r) && (r.flags & KILN_RULES_FREE_CRAFTING) != 0;
}

uint32_t __fastcall hk_alt(void* tx, int64_t* costs, uint32_t owner, uint32_t multiplier, void* extra) {
    // This payer must be scoped just as tightly as InventoryPay: other callers must still pay.
    if (g_recipe_ret && h_alt.caller() == g_recipe_ret + 7 && craft_free(tx, owner)) {
        S.crafts.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    return h_alt.call<uint32_t>(tx, costs, owner, multiplier, extra);
}

// ============================================================================================ craft buttons ======

// Free crafting's craft buttons are on when kiln-items has the crafting menus' dry run (stations.cpp: its exact client
// call of RecipeApply, feature stations.craft_ui) with the bridge kiln.rules' payment hook already calls
// (kiln_stations_craft_preview).
bool menu_dry_run() {
    if (!feat("stations.craft_ui")) return false;
    const HMODULE items = GetModuleHandleW(L"kiln-items.dll");
    return items && GetProcAddress(items, "kiln_stations_craft_preview");
}

// ============================================================================================ consumables ========

struct Result12 {  // InventoryRemoveItems' result: {u8 error; pad; u32 zero; u32 still missing}
    uint8_t error;
    uint8_t pad[3];
    uint32_t zero;
    uint32_t value;
};
static_assert(sizeof(Result12) == 12);
using RemoveFn = Result12*(__fastcall*)(Result12* out, void* tx, uint32_t owner, uint32_t item, uint64_t slot, uint32_t count);
kiln::RawHook h_remove;
uintptr_t g_ammo_ret = 0, g_cost_ret = 0, g_buff_ret = 0, g_remove_at = 0;
const KilnHooksApi* g_remove_hooks = nullptr;  // kiln.hooks (its read_original), looked up once at install: never on a call

bool keep_removal(Result12* out, uintptr_t ret, uint32_t owner, uint32_t count) {
    if (idle()) return false;
    __try {
        if (!out || !ret || (ret != g_ammo_ret && ret != g_cost_ret && ret != g_buff_ret) || count != 1) return false;
        KilnRulesPlayer r{};
        if (owner && kiln_rules_bridge::rules_of(owner, &r) && (r.flags & KILN_RULES_KEEP_CONSUMABLES) != 0) {
            std::memset(out, 0, sizeof *out);
            S.consumes.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        S.faults.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
}

// The game's call that entered the removal: caller() is the game's own whatever other link of Kiln's chain runs before this one
// (a Greeneye mod's included). Behind another module's detour over the function's entry that calls its trampoline, the game's
// call is found on this thread's stack (kiln_call_site.hpp), never guessed. Only for a call that could be one of the three.
uintptr_t removal_site(uintptr_t ret, uint32_t count) {
    if (idle() || count != 1 || ret == g_ammo_ret || ret == g_cost_ret || ret == g_buff_ret) return ret;
    return kiln::game_caller(g_remove_hooks, ret, g_remove_at);  // ret in the game's code (the common case): ret, no walk
}

Result12* __fastcall hk_remove(Result12* out, void* tx, uint32_t owner, uint32_t item, uint64_t slot, uint32_t count) {
    const uintptr_t ret = h_remove.caller();  // the game's call site, read before the original
    if (tx && item && keep_removal(out, removal_site(ret, count), owner, count)) return out;
    return h_remove.call<Result12*>(out, tx, owner, item, slot, count);
}

bool inline_hook(kiln::RawHook& h, uintptr_t target, void* detour, const char* what, const char* label) {
    h.install(g_api, g_owner, target, detour, label);
    if (!h) logf(KILN_LOG_ERROR, "hooking %s failed", what);
    return static_cast<bool>(h);
}

std::atomic<bool> g_flame{false};  // Creative Mode seen running (it stays: an entered mod keeps its hooks)
std::atomic<bool> g_flame_off{false};  // seen started without symbols for this build (logged once)

}  // namespace

bool idle() { return g_flame.load(std::memory_order_relaxed); }

bool flame_creative() {
    if (g_flame.load()) return true;
    if (!g_api) return false;
    const auto* f = static_cast<const KilnFlameApi*>(
        g_api->service(KilnStr{KILN_FLAME_SERVICE, sizeof(KILN_FLAME_SERVICE) - 1}, KILN_FLAME_VERSION));
    // running() is in the table of every kiln-flame; symbols() only from 1.1.0 (its header.size says so)
    if (!f || f->header.size < offsetof(KilnFlameApi, symbols) || !f->running || !f->running(KilnStr{"creative", 8})) return false;
    // A Creative Mode whose folder (<game>\mods\creative, where it reads its own files) has neither a symbol file for
    // this game build nor recipes switches its game features off by its own rule (it has nothing to find the game's
    // functions with): Kiln's creative hooks stay on for it. One that may resolve the build from its recipes counts as running.
    if (f->header.size >= offsetof(KilnFlameApi, symbols) + sizeof(f->symbols) && f->symbols) {
        KilnStr file{};
        if (f->symbols(KilnStr{"creative", 8}, &file) == KILN_FLAME_SYMBOLS_NONE) {
            if (!g_flame_off.exchange(true))
                // said from the files, before the mod has run: nothing here observes the mod itself
                logf(KILN_LOG_INFO, "Creative Mode (the Flame mod \"creative\") is in the profile, but it has no symbol "
                                    "file for this game build (%.*s) and no recipes: by its own rule it switches its game "
                                    "features off, so Kiln's creative hooks stay on", static_cast<int>(file.len),
                     file.ptr ? file.ptr : "");
            return false;
        }
    }
    if (!g_flame.exchange(true))
        logf(KILN_LOG_INFO, "Creative Mode (the Flame mod \"creative\") runs in this game: Kiln's creative hooks stay off "
                            "(free crafting, kept consumables, storage upgrade, map reveal, craft buttons, character flight)");
    return true;
}

bool pay_free(uintptr_t ret, void* tx, uint32_t owner) {
    if (!g_recipe_ret || ret != g_recipe_ret) return false;
    if (!craft_free(tx, owner)) return false;
    S.crafts.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void pay_hook_failed() {
    g_recipe_ret = 0;
    h_alt = {};
    g_hooks &= ~KILN_RULES_HOOK_CRAFT;
}

uint32_t install(const KilnApi* api, KilnOwner owner, std::string& off) {
    g_api = api;
    g_owner = owner;
    auto note = [&off](const char* s) { off += off.empty() ? s : std::string(", ") + s; };
    const bool client = api->side() == KILN_SIDE_CLIENT;
    uint32_t hooks = 0;
    if (flame_creative()) {
        note(client ? "free crafting, kept consumables, map reveal, craft buttons (Creative Mode runs)"
                    : "free crafting, kept consumables (Creative Mode runs)");
        return 0;
    }

    // free crafting: both payers, or neither (a recipe of either kind must not stay paid while the other is free)
    uintptr_t pay = 0, alt = 0, recipe_ret = 0;
    if (feat("rules.craft") && cst("items/tx.operator", &g_tx_operator) && sym("rules/InventoryPay", &pay) &&
        sym("rules/RecipePaid", &recipe_ret) && sym("rules/RecipePayAlt", &alt) && call_returns_to(recipe_ret, pay) &&
        call_returns_to(recipe_ret + 7, alt) && inline_hook(h_alt, alt, reinterpret_cast<void*>(&hk_alt), "the second recipe payer", "rules/RecipePayAlt")) {
        g_recipe_ret = recipe_ret;
        hooks |= KILN_RULES_HOOK_CRAFT;
        logf(KILN_LOG_INFO, "free crafting: the recipe's payments (rva 0x%llx returns to 0x%llx; second payer 0x%llx)",
             (unsigned long long)rva(pay), (unsigned long long)rva(recipe_ret), (unsigned long long)rva(alt));
    } else {
        note("free crafting (rules.craft)");
    }

    // kept consumables: the ammunition removals (spawn path, cost payer) and the buff item's (food, potions), each on its
    // own feature; one hook on the removal serves both
    uintptr_t remove = 0, ammo = 0, cost = 0, buff = 0;
    const bool have_remove = sym("items/InventoryRemoveItems", &remove);
    const bool ammo_ok = have_remove && feat("rules.consume") && sym("rules/AmmoConsumed", &ammo) &&
                         sym("rules/CostConsumed", &cost) && call_returns_to(ammo, remove) && call_returns_to(cost, remove);
    const bool buff_ok = have_remove && feat("rules.consume_buff") && sym("rules/BuffConsumed", &buff) && call_returns_to(buff, remove);
    g_remove_at = remove;
    g_remove_hooks = kiln::hooks_v2(api);
    if ((ammo_ok || buff_ok) && inline_hook(h_remove, remove, reinterpret_cast<void*>(&hk_remove), "the inventory removal", "items/InventoryRemoveItems")) {
        if (ammo_ok) {
            g_ammo_ret = ammo;
            g_cost_ret = cost;
            hooks |= KILN_RULES_HOOK_CONSUME;
        }
        if (buff_ok) {
            g_buff_ret = buff;
            hooks |= KILN_RULES_HOOK_CONSUME_BUFF;
        }
        logf(KILN_LOG_INFO, "kept consumables: the consume removals (rva 0x%llx; ammunition calls return to 0x%llx and 0x%llx, "
             "food and potions to 0x%llx)", (unsigned long long)rva(remove), (unsigned long long)(ammo ? rva(ammo) : 0),
             (unsigned long long)(cost ? rva(cost) : 0), (unsigned long long)(buff ? rva(buff) : 0));
    }
    if (!(hooks & KILN_RULES_HOOK_CONSUME)) note("kept ammunition (rules.consume)");
    if (!(hooks & KILN_RULES_HOOK_CONSUME_BUFF)) note("kept food and potions (rules.consume_buff)");

    if (client) {
        uintptr_t fog = 0;
        if (feat("rules.map_reveal") && sym("rules/client.FogDiscover", &fog) &&
            inline_hook(h_fog, fog, reinterpret_cast<void*>(&hk_fog), "the fog of war's discover call", "rules/client.FogDiscover"))
            hooks |= KILN_RULES_HOOK_MAP;
        else note("map reveal (rules.map_reveal)");
        // Free crafting's craft buttons: the menus' own dry run, through kiln-items (nothing hooked here; see the top).
        if (menu_dry_run()) hooks |= KILN_RULES_HOOK_CRAFT_UI;
        else note("craft buttons (stations.craft_ui)");
    }
    logf(KILN_LOG_INFO, "creative hooks: free crafting %s, kept ammunition %s, kept food and potions %s%s%s%s",
         (hooks & KILN_RULES_HOOK_CRAFT) ? "on" : "OFF", (hooks & KILN_RULES_HOOK_CONSUME) ? "on" : "OFF",
         (hooks & KILN_RULES_HOOK_CONSUME_BUFF) ? "on" : "OFF",
         client ? ", map reveal " : "", client ? ((hooks & KILN_RULES_HOOK_MAP) ? "on" : "OFF") : "",
         client ? ((hooks & KILN_RULES_HOOK_CRAFT_UI) ? ", craft buttons on" : ", craft buttons OFF") : "");
    g_hooks = hooks;
    return hooks;
}

KilnResult KILN_CALL map_reveal(uint32_t mode, float radius) {
    if (mode > KILN_RULES_MAP_WHOLE) return KILN_ERR_INVALID_ARGUMENT;
    if (mode == KILN_RULES_MAP_RADIUS && !(radius >= creative_math::kMinRadius && radius <= creative_math::kMaxRadius))
        return KILN_ERR_INVALID_ARGUMENT;
    if (!(g_hooks.load() & KILN_RULES_HOOK_MAP)) return KILN_ERR_UNAVAILABLE;
    if (mode == KILN_RULES_MAP_RADIUS) g_map_radius = radius;
    const uint32_t was = g_map_mode.exchange(mode);
    if (mode == KILN_RULES_MAP_WHOLE && was != KILN_RULES_MAP_WHOLE) {
        std::lock_guard lock(g_sweep_mu);
        g_done_fow = g_sweep_fow = nullptr;  // asked again: sweep again (the game keeps what is already uncovered)
    }
    if (was != mode) logf(KILN_LOG_INFO, "map reveal: %s", mode == KILN_RULES_MAP_WHOLE ? "the whole map" : mode == KILN_RULES_MAP_RADIUS ? "a wider circle" : "the game's range");
    return KILN_OK;
}

void reset_map() {
    std::lock_guard lock(g_sweep_mu);
    g_map_mode = KILN_RULES_MAP_DEFAULT;
    g_done_fow = g_sweep_fow = nullptr;
    g_sweep_next = 0;
}

KilnResult KILN_CALL creative_status(KilnRulesCreative* out) {
    if (!out || out->size < 8) return KILN_ERR_INVALID_ARGUMENT;
    KilnRulesCreative v{};
    v.size = sizeof v;
    v.map_mode = g_map_mode.load();
    v.map_radius = g_map_radius.load();
    v.map_revealed = S.revealed.load();
    v.map_calls = S.map.load();
    v.crafts_free = S.crafts.load();
    v.craft_ui = S.craft_ui.load();
    v.consumes_kept = S.consumes.load();
    v.faults = S.faults.load();
    uint64_t flight_faults = 0;
    kiln_rules_flight::counters(&v.flight_takeoffs, &v.flight_landings, &v.flight_ends, &flight_faults);
    v.faults += flight_faults;
    const uint32_t n = std::min<uint32_t>(out->size, sizeof v);
    v.size = n;
    std::memcpy(out, &v, n);
    return KILN_OK;
}

}  // namespace kiln_rules_creative

// kiln-items.dll's crafting-menu dry run (stations.cpp: hk_preview_apply, craft_preview_impl), on the thread that runs the
// menu's query, and its client world's Pre: 1 while the local player crafts free (FREE_CRAFTING in its client rules: sent
// by the server over kiln:rules, or set by the hosting game itself) and Kiln's creative hooks are not standing aside for
// Creative Mode; 0 otherwise. A server player's rules never count here (the menu is the local player's). `answered` 1:
// kiln-items answered one dry run's material payment "paid", counted (KilnRulesCreative.craft_ui) when this returns 1.
// Private (not a service ABI), as kiln_stations_craft_preview is the other way round.
extern "C" KILN_EXPORT int KILN_CALL kiln_rules_free_crafting_preview(int answered) {
    if (kiln_rules_creative::idle()) return 0;
    KilnRulesPlayer r{};
    if (!kiln_rules_bridge::local_rules(&r) || (r.flags & KILN_RULES_FREE_CRAFTING) == 0) return 0;
    if (answered) kiln_rules_creative::S.craft_ui.fetch_add(1, std::memory_order_relaxed);
    return 1;
}
