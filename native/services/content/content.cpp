// SPDX-License-Identifier: MIT
// gate: binder definitions (Content.* code band of mods built before the Gate, as before; a mod built for the Gate's one-to-one writes are its registry edits, code_frontend.cpp)
// kiln.content: Forge-style registries and data packs for Enshrouded's server.
//
// At boot the service resolves its symbols (sigdb/symbols/server.d/content.json) and hooks the default-inventory
// resource acquire (drop tables). The registries are the server world's, else (a game client joined to another
// machine's game) the client world's own; when that world stops, every layer comes off and the service waits for the
// next one. In Pre (of that world) it waits until the world's registries have loaded (item registry not
// loading, recipe resource present), snapshots them with layouts from the game's reflection, applies every mod's
// content/*.json in mod-folder order, then calls the ready subscribers (Kiln.Content raises ContentReadyEvent there).
// Afterwards it watches the pack files (~2 s), and reverts the layers of owners that went away (~1 s).
// See native/core/abi/services/kiln_content.h and docs/re/content.md.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <unordered_set>

#include "code_frontend.h"
#include "content.h"
#include "drop_walk.h"
#include "localtexts.h"
#include "loot_roll.h"
#include "menulayout.h"  // kiln.stationmenus (registered next to kiln.content)
#include "pre_parts.h"
#include "registry/altar_ui_guard.h"
#include "registry/report_writer.h"
#include "registry/stage.h"
#include "registry_live.h"
#include "refs.h"
#if KC_GAMEDATA
#include "gamedata.h"
#endif
#include "../../core/src/tickstats_internal.h"  // kiln.internal.tickstats.host: a slow Pre part for tick-stats
#include "kiln_boot_collector.hpp"
#include "kiln_hook.hpp"

using namespace kc;

static_assert(sizeof(KilnContentValue) == 40 && offsetof(KilnContentValue, guid) == 24);
static_assert(sizeof(KilnContentField) == 56 && offsetof(KilnContentField, enum_count) == 52);
static_assert(sizeof(KilnContentEntry) == 56 && offsetof(KilnContentEntry, guid) == 40);
static_assert(sizeof(KilnContentStack) == 32);
static_assert(sizeof(KilnContentStatus) == 208 && offsetof(KilnContentStatus, detail) == 48);
static_assert(sizeof(KilnContentTextInfo) == 192 && offsetof(KilnContentTextInfo, language_key) == 16 && offsetof(KilnContentTextInfo, detail) == 32);
static_assert(offsetof(KilnContentApi, text) == offsetof(KilnContentApi, txn_end) + sizeof(void*) && offsetof(KilnContentApi, text_info) == offsetof(KilnContentApi, text) + sizeof(void*));
static_assert(offsetof(KilnContentApi, pack_mod_reloaded) == offsetof(KilnContentApi, text_info) + sizeof(void*));
static_assert(offsetof(KilnContentApi, text_language) == offsetof(KilnContentApi, pack_mod_reloaded) + sizeof(void*) &&
              offsetof(KilnContentApi, item_name) == offsetof(KilnContentApi, text_language) + sizeof(void*) &&
              sizeof(KilnContentApi) == offsetof(KilnContentApi, item_name) + sizeof(void*));
static_assert(sizeof(KilnContentTextLanguage) == 248 && offsetof(KilnContentTextLanguage, generation) == 32 &&
              offsetof(KilnContentTextLanguage, selected_key) == 40 && offsetof(KilnContentTextLanguage, detail) == 88);
// kiln.stationmenus v1 (kiln_station_menus.h; managed mirror: Kiln.Content/StationMenuNative.cs)
static_assert(sizeof(KilnStationMenusInfo) == 216 && offsetof(KilnStationMenusInfo, generation) == 16 &&
              offsetof(KilnStationMenusInfo, remote_generation) == 24 && offsetof(KilnStationMenusInfo, layers) == 32 &&
              offsetof(KilnStationMenusInfo, effective) == 36 && offsetof(KilnStationMenusInfo, remote) == 40 &&
              offsetof(KilnStationMenusInfo, pending) == 44 && offsetof(KilnStationMenusInfo, materialized) == 48 &&
              offsetof(KilnStationMenusInfo, detail) == 56);
static_assert(sizeof(KilnServiceHeader) == 8 && offsetof(KilnStationMenusApi, info) == 8 &&
              offsetof(KilnStationMenusApi, define) == 8 + 1 * sizeof(void*) && offsetof(KilnStationMenusApi, remove) == 8 + 2 * sizeof(void*) &&
              offsetof(KilnStationMenusApi, export_layouts) == 8 + 3 * sizeof(void*) &&
              offsetof(KilnStationMenusApi, remote_replace) == 8 + 4 * sizeof(void*) &&
              offsetof(KilnStationMenusApi, remote_clear) == 8 + 5 * sizeof(void*) &&
              offsetof(KilnStationMenusApi, set_pending) == 8 + 6 * sizeof(void*) &&
              offsetof(KilnStationMenusApi, drain_applied) == 8 + 7 * sizeof(void*) && sizeof(KilnStationMenusApi) == 8 + 8 * sizeof(void*));

namespace kc {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;

void logf(int level, const char* fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (g_api && n > 0) g_api->log(g_owner, level, KilnStr{b, static_cast<size_t>(std::min(n, int(sizeof b) - 1))});
}
}  // namespace kc

namespace {

constexpr const char* kName = "kiln.content";

std::atomic<bool> g_ready{false};
std::atomic<uint64_t> g_step{0};
std::atomic<uint64_t> g_generation{0};
uint64_t g_first_step = 0;
std::chrono::steady_clock::time_point g_first_time;
uint32_t g_last_item_count = 0, g_stable = 0;
uint64_t g_wait_since = 0;
std::string g_pack_sig;
std::string g_report = "{}";
uint32_t g_pack_count = 0, g_pack_errors = 0, g_conflicts = 0;
std::mutex g_detail_mu;
char g_detail[160] = "waiting for a world";

// The world whose registries the table works on (docs: kiln_content.h "Which world"): the server world, else, in a
// client joined to another machine's game, the client world. Its thread is the only one the table accepts.
std::atomic<uint32_t> g_kind{KILN_WORLD_SERVER};
std::atomic<uintptr_t> g_world{0};  // set when the registries are ready, 0 after a reset
const char* kind_name(uint32_t k) { return k == KILN_WORLD_CLIENT ? "client" : "server"; }
}  // namespace
uintptr_t kc::active_world() { return g_world.load(); }
uint32_t kc::active_kind() { return g_kind.load(); }
namespace {

void set_detail(const char* s) {
    std::lock_guard lock(g_detail_mu);
    std::snprintf(g_detail, sizeof g_detail, "%s", s);
}

// ---- ready subscribers ----
struct ReadySub {
    KilnHandle handle;
    KilnOwner owner;
    KilnContentReadyFn fn;
    void* user;
    bool pending;
};
std::mutex g_sub_mu;
std::vector<ReadySub> g_subs;
std::atomic<uint64_t> g_next_handle{1};
uint32_t g_pending_reason = KILN_CONTENT_WORLD_LOADED;

bool call_ready(KilnContentReadyFn fn, uint64_t gen, uint32_t reason, void* user, unsigned long* code) {
    __try {
        fn(gen, reason, user);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void deliver_ready() {
    std::vector<ReadySub> todo;
    {
        std::lock_guard lock(g_sub_mu);
        for (ReadySub& s : g_subs)
            if (s.pending) {
                todo.push_back(s);
                s.pending = false;
            }
    }
    for (const ReadySub& s : todo) {
        unsigned long code = 0;
        if (!call_ready(s.fn, g_generation.load(), g_pending_reason, s.user, &code)) {
            LOGE("a ready callback (%s) faulted (0x%08lx); removed", owner_label(s.owner).c_str(), code);
            std::lock_guard lock(g_sub_mu);
            std::erase_if(g_subs, [&](const ReadySub& x) { return x.handle == s.handle; });
        }
    }
}

void mark_all_pending(uint32_t reason) {
    std::lock_guard lock(g_sub_mu);
    g_pending_reason = reason;
    for (ReadySub& s : g_subs) s.pending = true;
}

// ---- modified entries (for KilnContentEntry.flags) ----
std::unordered_set<uint64_t> g_modified;
bool g_modified_stale = true;
void refresh_modified() {
    static uint64_t generation = ~0ull;
    // Registry transactions write through the shared store, not Content's table setters.
    if (!g_modified_stale && generation == store_generation()) return;
    generation = store_generation();
    g_modified.clear();
    store_for_each([](uintptr_t, const Slot& s) {
        if (std::memcmp(s.current, s.original, s.n) != 0) g_modified.insert((uint64_t(s.kind) << 32) | s.id);
    });
    g_modified_stale = false;
}

// ---- packs ----
void log_report(const PacksReport& rep, double ms, bool reload) {
    uint32_t applied = 0, errors = 0;
    for (auto& [rel, r] : rep.files) {
        applied += r.applied;
        errors += static_cast<uint32_t>(r.errors.size());
        LOGI("pack %s: %u change(s), %zu error(s), %zu warning(s)", rel.c_str(), r.applied, r.errors.size(), r.warnings.size());
        for (size_t i = 0; i < r.errors.size() && i < 12; ++i) LOGW("pack %s: %s", rel.c_str(), r.errors[i].c_str());
        for (size_t i = 0; i < r.warnings.size() && i < 6; ++i) LOGI("pack %s: %s", rel.c_str(), r.warnings[i].c_str());
    }
    for (size_t i = 0; i < rep.conflicts.size() && i < 20; ++i) {
        const Conflict& c = rep.conflicts[i];
        LOGW("conflict: %s: %s sets %s, %s sets %s (the later one wins: %s)", c.what.c_str(), c.loser.c_str(),
             c.loser_value.c_str(), c.winner.c_str(), c.winner_value.c_str(), c.winner.c_str());
    }
    if (rep.conflicts.size() > 20) LOGW("conflict: ... and %zu more (see report())", rep.conflicts.size() - 20);
    g_pack_count = static_cast<uint32_t>(rep.files.size());
    g_pack_errors = errors;
    g_conflicts = static_cast<uint32_t>(rep.conflicts.size());
    const WriteStats ws = write_stats();
    LOGI("data packs %s: %zu file(s), %u change(s), %u error(s), %zu conflict(s), %u field(s) differ from the game's "
         "data, stack guard %s, level guard %s, in %.1f ms (generation %llu); writes since boot: %llu to writable memory, %llu to "
         "read-only resource pages (%llu VirtualProtect pairs), %llu refused",
         reload ? "re-applied" : "applied", rep.files.size(), applied, errors, rep.conflicts.size(), store_changed(),
         guard_on() ? "on" : "off", level_guard_on() ? "on" : "off", ms,
         static_cast<unsigned long long>(rep.generation), (unsigned long long)ws.direct,
         (unsigned long long)ws.unprotected, (unsigned long long)ws.protect_calls, (unsigned long long)ws.refused);
}

// pack_mods: the loaded mods in load order (Kiln.Content), or none = folder order.
std::mutex g_filter_mu;
bool g_have_filter = false;
std::vector<std::string> g_filter;
std::atomic<bool> g_filter_changed{false};
// pack_mod_reloaded: mods of the list that were loaded again (a reload, or an unload and a load between two pack_mods),
// with the reason Kiln.Content gives; their packs come off and apply again at the next Pre. g_filter_mu.
struct Reloaded {
    std::string mod, reason;
};
std::vector<Reloaded> g_reloaded;
std::unordered_set<std::string> g_applied_mods;  // the mods whose packs the last application applied (g_filter_mu: world_reset may run on the destroying thread)

// A timing report in lines of a length the log keeps whole.
void log_timing(const char* what, const std::string& text) {
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.size();
        if (end - at > 900) end = text.rfind(", ", at + 900);
        if (end == std::string::npos || end <= at) end = std::min(text.size(), at + 900);
        LOGI("%s: %s", what, text.substr(at, end - at).c_str());
        at = end < text.size() && text.compare(end, 2, ", ") == 0 ? end + 2 : end;
    }
}

std::atomic<uint64_t> g_apply_epoch{0};  // one more at each apply_packs (the 2-s scan's results of an older one are dropped)

void apply_packs(bool reload) {
    PhaseTimer pt(PH_APPLY_PACKS);
    const auto t0 = std::chrono::steady_clock::now();
    g_apply_epoch.fetch_add(1);
    std::vector<PackFile> files = discover_packs(&g_pack_sig);
    std::vector<std::string> skipped;
    {
        std::lock_guard lock(g_filter_mu);
        if (g_have_filter) files = order_packs(files, g_filter, &skipped);
    }
    nc_packs_begin();  // new content: pack definitions not seen again in this application are orphaned
#if KC_GAMEDATA
    gd_packs_begin();
#endif
    PacksReport rep = apply_all_packs(files);
    nc_packs_end();
#if KC_GAMEDATA
    gd_packs_end();
#endif
    rep.skipped = skipped;
    {
        std::lock_guard lock(g_filter_mu);
        g_applied_mods.clear();
        for (const PackFile& f : files) g_applied_mods.insert(f.mod);
    }
    for (const std::string& m : skipped)
        LOGW("data packs of %s skipped: Kiln.Host did not load the mod (its \"mod ... not loaded\" / \"skipped\" line above and kiln/logs/mods.txt say why)", m.c_str());
    g_report = report_json(rep);
    g_generation.store(rep.generation);
    g_modified_stale = true;
    log_report(rep, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), reload);
    mark_all_pending(reload ? KILN_CONTENT_PACKS_RELOADED : KILN_CONTENT_WORLD_LOADED);
}

// ---- readiness ----
void try_ready(uint64_t step, uint32_t kind, uintptr_t world) {
    if (!world) return;
    g_kind.store(kind);
    if (!g_first_step) {
        log_timing("load timing, definitions before the world", timing_report(true));
        LOGI("store lock before the world: %s", lock_report(true).c_str());
        g_first_step = step;
        g_first_time = std::chrono::steady_clock::now();
        g_wait_since = step;
    }
    const uintptr_t ireg = g_api->singleton(world, KilnStr{"g38_items::ItemRegistry", 23});
    if (!ireg) return set_detail("waiting for g38_items::ItemRegistry");
    uint8_t loading = 1, started = 0;
    rdv(ireg + E.items_loading, loading);
    rdv(ireg + E.items_started, started);
    const uint32_t n = map_count(ireg + E.items_map);
    if (loading || n == 0) {
        g_stable = 0;
        return set_detail("the item registry is loading");
    }
    if (n != g_last_item_count) {
        g_last_item_count = n;
        g_stable = 0;
        return;
    }
    if (++g_stable < 2) return;
    if (E.recipes) {
        const uintptr_t rreg = g_api->singleton(world, KilnStr{"g38_items::RecipeRegistry", 25});
        uintptr_t res = 0;
        if (!rreg || !rdv(rreg + E.recipes_resource, res) || !res || map_count(rreg + E.recipes_map) == 0) {
            if (std::chrono::steady_clock::now() - g_first_time < std::chrono::seconds(30))
                return set_detail("waiting for the recipe registry");
            LOGW("the recipe registry did not load within 30 s; recipes off");
            E.recipes = false;
        }
    }
    if (!E.reflection) {
        set_detail("the game's reflection is not available on this build");
        return;
    }
    std::string why;
    const auto t0 = std::chrono::steady_clock::now();
    bool built = false;
    {
        PhaseTimer bt(PH_BUILD_REGISTRIES);
        built = build_registries(world, &why);
    }
    if (!built) {
        set_detail(why.c_str());
        static std::string last;
        if (why != last) LOGW("not ready: %s", why.c_str());
        last = why;
        return;
    }
    const double ms_build = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const double since = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_first_time).count();
    g_world.store(world);
    nc_world_ready(world, kind);  // new items / recipes into this world's maps (and the snapshot), before the packs
#if KC_GAMEDATA
    gd_world_ready(world, kind);
#endif
    LOGI("registries ready at step %llu (%.0f ms after the %s world's first step): %zu items, %zu recipes (%zu input "
         "categories), %zu random-loot items, drop tables %s, loot rules %s, %zu random loot tables; snapshot in %.1f ms",
         static_cast<unsigned long long>(step), since, kind_name(kind), reg(KILN_CONTENT_ITEMS).entries.size(),
         reg(KILN_CONTENT_RECIPES).entries.size(), g_category_guid.size(), reg(KILN_CONTENT_LOOT).entries.size(),
         reg(KILN_CONTENT_DROPS).available ? "on (filled as the game loads them)" : "off",
         reg(KILN_CONTENT_LOOT_RULES).available ? "on" : "off", reg(KILN_CONTENT_RANDOM_LOOT).entries.size(), ms_build);
    // Where the data lives (evidence for docs/re/content.md): protection, type and size of each registry's region.
    for (uint32_t k = KILN_CONTENT_ITEMS; k <= KILN_CONTENT_LOOT; ++k) {
        const Registry& r = reg(k);
        if (r.entries.empty()) continue;
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<void*>(r.entries.front().addr), &mbi, sizeof mbi))
            LOGI("memory: %s data at %p: protect 0x%lx, %s, region %p + %.1f MB (allocation %p)", r.label,
                 reinterpret_cast<void*>(r.entries.front().addr), mbi.Protect,
                 mbi.Type == MEM_PRIVATE ? "MEM_PRIVATE" : mbi.Type == MEM_IMAGE ? "MEM_IMAGE" : "MEM_MAPPED", mbi.BaseAddress,
                 mbi.RegionSize / 1048576.0, mbi.AllocationBase);
    }
    registry_live_world_begin(kind);
    apply_packs(false);
    g_ready.store(true);
    set_detail("ready");
    log_timing("load timing, world load", timing_report(true));
    LOGI("store lock at world load: %s", lock_report(true).c_str());
    // <kiln>/data/content/dump-on-start: write the registries once the packs are applied (for modders).
    const std::string marker = data_dir() + "\\content\\dump-on-start";
    if (path_exists(marker)) {
        const std::string p = data_dir() + "\\content\\dump.json";
        std::string err;
        const auto t1 = std::chrono::steady_clock::now();
        if (dump_all(p, &err))
            LOGI("dump: wrote %s in %.0f ms (dump-on-start)", p.c_str(),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
        else
            LOGE("dump: %s", err.c_str());
    }
}

// ---- owners that went away ----
void KILN_CALL noop(void*) {}
std::unordered_set<KilnOwner> g_pack_owner_set;
void probe_owners() {
    ml::probe_owners();  // kiln.stationmenus: the layers of revoked owners go
    std::vector<KilnOwner> owners = store_owners();
    {
        std::lock_guard lock(g_sub_mu);
        for (const ReadySub& s : g_subs) owners.push_back(s.owner);
    }
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    for (KilnOwner o : owners) {
        if (o == 0 || o == g_owner || owner_label(o).rfind("pack ", 0) == 0) continue;
        if (g_api->post_world(o, g_kind.load(), &noop, nullptr) != KILN_ERR_REVOKED) continue;
        uint32_t n = 0;
        {
            std::lock_guard lock(store_mutex());
            n = store_drop_owner(o);
            drops_drop_owner(o);
#if KC_GAMEDATA
            gd_owner_gone(o);
            gd_owner_revoked(o);
#endif
            std::string err;
            store_flush(&err);
            g_modified_stale = true;
        }
        {
            std::lock_guard lock(g_sub_mu);
            std::erase_if(g_subs, [&](const ReadySub& s) { return s.owner == o; });
        }
        if (n) LOGI("%s went away: %u field(s) put back", owner_label(o).c_str(), n);
    }
}

// ---- the world goes away ----
std::mutex g_seen_mu;
std::unordered_set<uintptr_t> g_seen;

// Takes every layer off (revert: writes the originals back; only while the world is intact) and forgets the snapshot,
// so the next world (a new hosted session, a join) is read and patched from scratch. Ready subscribers run again then.
void world_reset(bool revert, const char* why) {
    uintptr_t w;
    bool was_ready;
    {
        std::lock_guard lock(store_mutex());
        // Fence live accesses before clearing the core world. An off-thread caller can never observe
        // core "no world" while the backend still admits writes to that world's slots.
        registry_live_world_stop();
        w = g_world.exchange(0);
        was_ready = g_ready.exchange(false);
    }
    nc_world_stopping(w);
    refs_reset();
    uint32_t n = 0;
    std::string err;
    {
        std::lock_guard lock(store_mutex());
        n = store_reset(revert, &err);
        drops_clear_rules();
        Registry& D = reg(KILN_CONTENT_DROPS);
        D.entries.clear(), D.by_id.clear(), D.by_name.clear(), D.by_lower.clear(), D.by_addr.clear();
        g_modified.clear();
        g_modified_stale = true;
    }
#if KC_GAMEDATA
    gd_world_reset();
#endif
    packs_forget_kept();
    {
        std::lock_guard lock(g_filter_mu);
        g_reloaded.clear();  // the next world's load applies every current file
        g_applied_mods.clear();
    }
    {
        std::lock_guard lock(g_seen_mu);
        g_seen.clear();
    }
    g_first_step = 0, g_last_item_count = 0, g_stable = 0, g_wait_since = 0;
    set_detail("waiting for a world");
    if (was_ready || n)
        LOGI("%s world %p %s: %u changed field(s) %s; waiting for the next world%s%s", kind_name(g_kind.load()),
             reinterpret_cast<void*>(w), why, n, revert ? "put back" : "dropped (not written: the world is gone)",
             err.empty() ? "" : "; ", err.c_str());
}

void KILN_CALL on_world_event(const KilnWorldEvent* ev, void*) {
    if (!ev || ev->event != KILN_WORLD_STOPPING || ev->kind != g_kind.load()) return;
    const uintptr_t w = g_world.load();
    if (w && ev->world == w) world_reset(true, "is stopping");
    else if (!w && g_first_step) world_reset(false, "stopped before its registries were ready");
}

// The pack-file change scan stats every mod folder and pack file and reads each kiln.mod.json (file system and, under
// Wine, wineserver work): every 2 s by the clock (as 50 steps were on a dedicated server), not by step count, which
// ran it 2.5x as often on a 60 Hz hosted or joined world.
bool pack_scan_due() {
    static std::atomic<uint64_t> next{0};
    const uint64_t now = GetTickCount64();
    uint64_t due = next.load(std::memory_order_relaxed);
    return now >= due && next.compare_exchange_strong(due, now + 2000, std::memory_order_relaxed);
}

// The scan runs on a thread of its own (0.2.0-dev.32.25, HTR's hosted world: kiln-content's server Pre stalled for
// seconds, and this scan was its one file-system work there; on a slow or busy drive one file call can take that long).
// The Pre only compares the signature the thread published with the one the last application read (g_pack_sig) and
// re-applies when they differ. A scan posted before an application is dropped (its epoch is older): it may have read
// older files than that application did. The scan only reads: the mods' Gate generations, which an application reads
// file by file, are recorded by the application's own discover_packs on the world's thread, never by this thread in the
// middle of one (review-content-hitch); a change of one is in the signature, so the Pre re-applies. The thread is never
// destroyed, like the registry's report writer (registry/report_writer.h): a DLL detach at process exit never waits for
// a thread.
struct PackScan {
    std::mutex mu;
    std::string sig;     // the last finished scan's signature
    uint64_t epoch = 0;  // the application epoch it was posted in
    bool fresh = false;  // finished, not compared yet
};
PackScan& g_scan = *new PackScan;  // never destroyed either: the thread may still hold its lock at exit
// A scan that keeps failing (it runs every 2 s) says so at most once a minute, as a slow part of the Pre does (pre_parts.h).
registry::ReportWriter& pack_scanner() {
    static std::atomic<int64_t> warned_us{INT64_MIN};
    static registry::ReportWriter& w = *new registry::ReportWriter([](const char* what) {
        const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (kc::pre_parts::warn_due(warned_us, now)) LOGW("data pack scan: %s", what);
    });
    return w;
}
void post_pack_scan() {
    const uint64_t epoch = g_apply_epoch.load();
    pack_scanner().post([epoch] {  // a scan still waiting to run is replaced by this one (ReportWriter::post)
        std::string sig;
        discover_packs(&sig, false);  // records no Gate generation (above)
        std::lock_guard lock(g_scan.mu);
        g_scan.sig = std::move(sig), g_scan.epoch = epoch, g_scan.fresh = true;
    });
}
// The Pre: a finished scan, posted since the last application, saw other files than that application read.
bool pack_scan_changed() {
    std::lock_guard lock(g_scan.mu);
    if (!g_scan.fresh) return false;
    g_scan.fresh = false;
    return g_scan.epoch == g_apply_epoch.load() && g_scan.sig != g_pack_sig;
}
[[maybe_unused]] void pack_scan_wait() { pack_scanner().wait_idle(); }  // host tests

// ---- the Pre, timed part by part (pre_parts.h) ----
int64_t pre_now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// The core's kiln.internal.tickstats.host (the services' view resolves it since 0.2.0-dev.32.25), found at the first
// slow part. The core keeps the step's slowest note, Kiln.Host's or this one.
void pre_note(const char* name, size_t len, float ms) {
    static const KilnTickStatsHostApi* const table = [] {
        const auto* t = static_cast<const KilnTickStatsHostApi*>(g_api->service(
            KilnStr{KILN_TICKSTATS_HOST_SERVICE, std::strlen(KILN_TICKSTATS_HOST_SERVICE)}, KILN_TICKSTATS_HOST_VERSION));
        return t && t->header.size >= sizeof(KilnTickStatsHostApi) && t->note_slow ? t : nullptr;
    }();
    if (table) table->note_slow(name, len, ms);
}
void pre_warn(const char* name, double ms, double wait_ms) {
    LOGW("%s took %.0f ms in the world's Pre (%.0f ms of it waiting for kiln.content's store lock)", name, ms, wait_ms);
}
const kc::pre_parts::Hooks kPreHooks{&pre_now_us, &pre_note, &pre_warn};
kc::pre_parts::Part g_part_world{"kiln.content: world change"}, g_part_ready{"kiln.content: registries ready check"},
    g_part_callbacks{"kiln.content: content-ready callbacks"}, g_part_probe{"kiln.content: owner probe"},
    g_part_reload{"kiln.content: mod reload check"}, g_part_packs{"kiln.content: data packs"},
    g_part_publish{"kiln.content: registry publish"}, g_part_hooks{"kiln.content: limits hooks"},
    g_part_gate{"kiln.content: Gate mods' waiting Content writes"};
#if KC_GAMEDATA
kc::pre_parts::Part g_part_gamedata{"kiln.content: kiln.gamedata step"};
#endif

void pre(const KilnTickInfo* tick, uint32_t kind, uintptr_t world) {
    kc::pre_parts::Laps laps;
    // review-gate-writes: what a Gate mod wrote since the last Post (a Post handler after kiln.content's, an event) lands first, a
    // part of its own: never inside the first part of this Pre that takes the store's lock (whose time would then name that part)
    codefront::settle();
    laps.lap(g_part_gate);
    g_step.store(tick->step);
    if (g_ready.load() && (g_kind.load() != kind || g_world.load() != world)) {
        LOGW("a new %s world without a stop of the last one (no world.lifecycle?): starting over", kind_name(kind));
        world_reset(false, "was replaced");
    }
    laps.lap(g_part_world);
    if (!g_ready.load()) {
        if ((tick->step & 3) == 0) try_ready(tick->step, kind, world);
        laps.lap(g_part_ready);
        if (g_ready.load()) deliver_ready();
        laps.lap(g_part_callbacks);
        return;
    }
    if (tick->step % 25 == 0) probe_owners();
    if (tick->step % 250 == 0) {
        const std::string t = timing_report(true);
        if (!t.empty()) {
            LOGD("timing, the last 250 steps: %s", t.c_str());
            LOGD("store lock, the last 250 steps: %s", lock_report(true).c_str());
        }
    }
    laps.lap(g_part_probe);
    std::vector<Reloaded> reloaded;
    {
        std::lock_guard lock(g_filter_mu);
        reloaded.swap(g_reloaded);
    }
    const bool set_changed = g_filter_changed.exchange(false);
    bool reapply = set_changed;
    if (!reloaded.empty()) {
        // a mod's packs follow its load: a mod loaded again re-applies when it has packs now or had them in the last application
        std::string sig;
        std::vector<PackFile> now = discover_packs(&sig);
        std::unordered_set<std::string> applied;
        {
            std::lock_guard lock(g_filter_mu);
            std::vector<std::string> skipped;
            if (g_have_filter) now = order_packs(now, g_filter, &skipped);
            applied = g_applied_mods;
        }
        for (const Reloaded& r : reloaded) {
            const bool has = applied.count(r.mod) ||
                             std::any_of(now.begin(), now.end(), [&](const PackFile& f) { return f.mod == r.mod; });
            if (!has) continue;
            LOGI("mod %s %s: re-applying data packs (its old layer comes off, its current files apply)", r.mod.c_str(), r.reason.c_str());
            reapply = true;
        }
    }
    laps.lap(g_part_reload);
    if (reapply) {
        if (set_changed) LOGI("the set of loaded mods changed: re-applying data packs");
        apply_packs(true);
    } else if (pack_scan_changed()) {
        LOGI("data pack files changed: re-applying");
        apply_packs(true);
    }
    if (pack_scan_due()) post_pack_scan();  // the next one, on its thread
    laps.lap(g_part_packs);
#if KC_GAMEDATA
    gd_tick(tick->step);
    laps.lap(g_part_gamedata);
#endif
    registry_live_publish();  // drop tables acquired since the last application, outside the acquire hook
    laps.lap(g_part_publish);
    registry::stage::hooks_tick();  // another mod's own hook of a function a limits value answers through (dev.32)
    laps.lap(g_part_hooks);
    deliver_ready();
    laps.lap(g_part_callbacks);
}

void KILN_CALL on_pre(const KilnTickInfo* tick, void*) { pre(tick, KILN_WORLD_SERVER, g_api->server_world()); }

// A client's own world: drives the service only while no server world runs here (a joined game, not hosting).
void KILN_CALL on_client_pre(const KilnTickInfo* tick, void*) {
    if (g_api->world(KILN_WORLD_SERVER)) return;
    pre(tick, KILN_WORLD_CLIENT, g_api->world(KILN_WORLD_CLIENT));
}

// gate-writes-loops: the store's lock for a Content read, which lands no Gate write that waits (code_frontend.h Look): the read
// lands what it can see itself (codefront::settle_read). The drop-table hook (F5) lands nothing: the next Post or Pre does.
std::unique_lock<StoreMutex> read_lock() {
    const codefront::Look look;
    return std::unique_lock<StoreMutex>(store_mutex());
}
// The registry of the Gate a Content kind's entries are (code_frontend.h); nullptr: none
const char* gate_registry(uint32_t kind) {
    return kind == KILN_CONTENT_ITEMS ? "items" : kind == KILN_CONTENT_RECIPES ? "recipes" : kind == KILN_CONTENT_LOOT ? "loot" : nullptr;
}

// ---- drop tables: the game's DefaultInventoryResource acquire ----
kiln::RawHook g_acquire_hook;

// A table the game has just loaded, on the thread that acquired it, before that caller walks it: registered and patched
// (pack rules, new items' stacks) once. A table counts as seen only once its patch is in memory: a second caller of a
// table another thread is still patching (two job threads rolling it in one step; in a hosted game also the main thread,
// whose prediction world acquires drop tables) waits for the store lock instead of walking a half-written table.
// gate-writes-loops (F5): on the world thread mid-step, with the world's job threads running, its lock lands no Gate write that
// waits (a registry turn and the store's flush there would hold every job thread's acquire and write items they read); the table's
// patch reads none of them (its rules and new items' stacks); Post lands them, as any write after the step's last lock.
void note_table(const uint8_t guid[16], uintptr_t data) {
    {
        std::lock_guard lock(g_seen_mu);
        if (g_seen.count(data)) return;
    }
    const bool job = !g_api->on_world_thread(g_kind.load());
    timing_mark_job_thread(job);
    PhaseTimer pt(PH_DROP_TABLE);
    const auto lock = read_lock();
    timing_mark_job_thread(false);
    if (!g_ready.load()) return;  // the world went away while this caller waited (world_reset): nothing to patch or mark
    const auto seen = [&] {
        std::lock_guard l(g_seen_mu);
        g_seen.insert(data);
    };
    Registry& D = reg(KILN_CONTENT_DROPS);
    Entry e;
    std::memcpy(e.guid, guid, 16);
    e.id = fnv1a(guid, 16);
    e.addr = data;
    e.name = guid_text(guid);
    if (D.get(e.id)) return seen();
    D.add(e);
    drops_table_loaded(D.entries.back());  // old packs' drop rules, new items' stacks, the registry's layers (registry_live.cpp)
    std::string err;
    store_flush(&err);
    g_modified_stale = true;
    seen();  // after the flush: a caller that finds the table seen walks the patched table
    if (!err.empty()) LOGW("drop table %s: %s", e.name.c_str(), err.c_str());
}

void* __fastcall hk_acquire(uint8_t* out, void* rs, const uint8_t* key) {
    uint8_t g[16];
    const bool have = key && rd(reinterpret_cast<uintptr_t>(key), g, 16);
    void* r = g_acquire_hook.call<void*>(out, rs, key);
    uintptr_t data = 0;
    if (have && g_ready.load(std::memory_order_relaxed) && rdv(reinterpret_cast<uintptr_t>(out) + 8, data) && data)
        note_table(g, data);
    return r;
}

// ============================================================================================= the table ======

bool tick() { return g_api->on_world_thread(g_kind.load()); }
std::string str(KilnStr s) { return s.ptr && s.len ? std::string(s.ptr, s.len) : std::string(); }

KilnResult common(uint32_t kind) {
    if (!valid_kind(kind)) return KILN_ERR_INVALID_ARGUMENT;
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load() || !reg(kind).available) return KILN_ERR_UNAVAILABLE;
    return KILN_OK;
}

void fill_entry(const Registry& r, const Entry& e, KilnContentEntry* out) {
    refresh_modified();
    out->size = sizeof *out;
    out->kind = r.kind;
    out->id = e.id;
    out->flags = g_modified.count((uint64_t(r.kind) << 32) | e.id) ? KILN_CONTENT_MODIFIED : 0;
    out->name = KilnStr{e.name.data(), e.name.size()};
    out->address = e.addr;
    std::memcpy(out->guid, e.guid, 16);
}

KilnResult KILN_CALL t_status(KilnContentStatus* out) {
    PhaseTimer pt(PH_STATUS);
    if (!out || out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->ready = g_ready.load();
    if (out->ready) {
        std::lock_guard lock(store_mutex());
        out->registries = (reg(1).available ? KILN_CONTENT_HAS_ITEMS : 0) | (reg(2).available ? KILN_CONTENT_HAS_RECIPES : 0) |
                          (reg(3).available ? KILN_CONTENT_HAS_LOOT : 0) | (reg(4).available ? KILN_CONTENT_HAS_DROPS : 0) |
                          (reg(KILN_CONTENT_LOOT_RULES).available ? KILN_CONTENT_HAS_LOOT_RULES : 0) |
                          (reg(KILN_CONTENT_RANDOM_LOOT).available ? KILN_CONTENT_HAS_RANDOM_LOOT : 0);
        out->items = static_cast<uint32_t>(reg(1).entries.size());
        out->recipes = static_cast<uint32_t>(reg(2).entries.size());
        out->loot = static_cast<uint32_t>(reg(3).entries.size());
        out->drops = static_cast<uint32_t>(reg(4).entries.size());
        // both walk the whole store: counted again only after it changed (mods ask often)
        static uint64_t gen = ~0ull;
        static uint32_t changed = 0, conflicts = 0;
        if (store_generation() != gen) {
            gen = store_generation();
            changed = store_changed();
            conflicts = static_cast<uint32_t>(store_conflicts().size());
        }
        out->changed = changed;
        out->conflicts = conflicts;
    }
    out->stack_guard = guard_on();
    {
        std::lock_guard lock(g_filter_mu);
        out->reload_pending = g_filter_changed.load() || !g_reloaded.empty();
    }
    out->packs = g_pack_count;
    out->pack_errors = g_pack_errors;
    out->generation = g_generation.load();
    std::lock_guard lock(g_detail_mu);
    std::snprintf(out->detail, sizeof out->detail, "%s", g_detail);
    return KILN_OK;
}

uint32_t KILN_CALL t_count(uint32_t kind) {
    if (common(kind) != KILN_OK) return 0;
    const auto lock = read_lock();  // gate-writes-loops: no Gate write adds or takes an entry
    return static_cast<uint32_t>(reg(kind).entries.size());
}

KilnResult KILN_CALL t_entry_at(uint32_t kind, uint32_t index, KilnContentEntry* out) {
    if (!out || out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    const auto lock = read_lock();
    const Registry& r = reg(kind);
    if (index >= r.entries.size()) return KILN_ERR_NOT_FOUND;
    // gate-writes-loops: the entry's waiting writes land first (its MODIFIED flag)
    if (codefront::settle_read(gate_registry(kind), r.entries[index].name) && index >= r.entries.size()) return KILN_ERR_NOT_FOUND;
    fill_entry(r, r.entries[index], out);
    return KILN_OK;
}

KilnResult KILN_CALL t_find(uint32_t kind, KilnStr key, KilnContentEntry* out) {
    if (!out || out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    const auto lock = read_lock();
    const Registry& r = reg(kind);
    const Entry* e = r.lookup(str(key));
    if (!e) return KILN_ERR_NOT_FOUND;
    if (codefront::settle_read(gate_registry(kind), e->name) && !(e = r.lookup(str(key)))) return KILN_ERR_NOT_FOUND;  // gate-writes-loops
    fill_entry(r, *e, out);
    return KILN_OK;
}

uint32_t KILN_CALL t_field_count(uint32_t kind) {
    if (!valid_kind(kind) || !g_ready.load()) return 0;
    return static_cast<uint32_t>(reg(kind).schema.fields.size());
}

void fill_field(const Field& f, uint32_t index, KilnContentField* out) {
    out->size = sizeof *out;
    out->index = index;
    out->path = KilnStr{f.path.data(), f.path.size()};
    out->type_name = KilnStr{f.type_name.data(), f.type_name.size()};
    out->offset = f.offset;
    out->bytes = f.bytes;
    out->value_type = f.vt;
    out->is_signed = f.is_signed;
    out->writable = f.writable;
    out->enum_kind = f.enum_kind;
    out->reserved[0] = f.ref ? KILN_CONTENT_FIELD_REF : 0;
    out->enum_count = f.en ? static_cast<uint32_t>(f.en->values.size()) : 0;
}

KilnResult KILN_CALL t_field_at(uint32_t kind, uint32_t index, KilnContentField* out) {
    if (!out || out->size < sizeof *out || !valid_kind(kind)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    const Schema& s = reg(kind).schema;
    if (index >= s.fields.size()) return KILN_ERR_NOT_FOUND;
    fill_field(s.fields[index], index, out);
    return KILN_OK;
}

KilnResult KILN_CALL t_field_find(uint32_t kind, KilnStr path, KilnContentField* out) {
    if (!out || out->size < sizeof *out || !valid_kind(kind)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    const Schema& s = reg(kind).schema;
    const Field* f = s.find(str(path));
    if (!f) return KILN_ERR_NOT_FOUND;
    fill_field(*f, static_cast<uint32_t>(f - s.fields.data()), out);
    return KILN_OK;
}

KilnResult KILN_CALL t_enum_name(uint32_t kind, uint32_t field, uint32_t index, KilnStr* name, int64_t* value) {
    if (!valid_kind(kind) || !g_ready.load()) return KILN_ERR_UNAVAILABLE;
    const Schema& s = reg(kind).schema;
    if (field >= s.fields.size()) return KILN_ERR_NOT_FOUND;
    const Field& f = s.fields[field];
    if (!f.en || index >= f.en->values.size()) return KILN_ERR_NOT_FOUND;
    if (name) *name = KilnStr{f.en->values[index].first.data(), f.en->values[index].first.size()};
    if (value) *value = f.en->values[index].second;
    return KILN_OK;
}

// Resolves (kind, id, path) to an address-bearing pseudo entry + field. Drops: "[i].field" addresses stack i.
KilnResult locate(uint32_t kind, uint32_t id, const std::string& path, Entry* e, const Field** f, int32_t* sub) {
    const Registry& r = reg(kind);
    const Entry* en = r.get(id);
    if (!en) return KILN_ERR_NOT_FOUND;
    *e = *en;
    *sub = -1;
    std::string p = path;
    if (kind == KILN_CONTENT_DROPS) {
        unsigned idx = 0;
        int used = 0;
        if (std::sscanf(p.c_str(), "[%u].%n", &idx, &used) != 1 || used == 0) return KILN_ERR_INVALID_ARGUMENT;
        std::vector<DropStackRef> refs;
        drop_walk_legacy(en->addr, &refs);
        if (idx >= refs.size()) return KILN_ERR_NOT_FOUND;
        e->addr = refs[idx].addr;
        *sub = static_cast<int32_t>(idx);
        p = p.substr(static_cast<size_t>(used));
    }
    *f = r.schema.find(p);
    return *f ? KILN_OK : KILN_ERR_NOT_FOUND;
}

// ---- the Gate (lane G4, code_frontend.h): a mod built for the Gate's code writes of a one-to-one path are its registry edits ----
// A content value as a data pack writes it (an enum's game name; a set of flags has no registry form here: null)
nlohmann::ordered_json gate_value(const Field& f, const KilnContentValue& v) {
    if (f.enum_kind == KILN_CONTENT_ENUM && f.en)
        for (const auto& [n, x] : f.en->values)
            if (x == v.i) return n;
    if (f.enum_kind != KILN_CONTENT_PLAIN) return nullptr;
    if (v.type == KILN_CV_BOOL) return v.i != 0;
    if (v.type == KILN_CV_INT) return v.i;
    if (v.type == KILN_CV_FLOAT || v.type == KILN_CV_TIME) return v.f;
    return nullptr;
}
// GearStats' typed gear keys (review of G4): "@gear.power", "@gear.socket", "@gear.armor.<kind>" as the items registry's Kiln field
// (*field); false: no such key. A mod built before the Gate never writes through them (t_set answers NOT_FOUND, as for any path
// with no field, and GearStats writes the members as before).
bool gear_key_field(const std::string& key, std::string* field) {
    static const char* const armor[] = {"physical", "magical", "cut", "pierce", "blunt", "fire", "ice", "shroud", "lightning"};
    if (key == "power" || key == "socket") return *field = key, true;
    if (key.rfind("armor.", 0) == 0)
        for (const char* a : armor)
            if (key.compare(6, std::string::npos, a) == 0) return *field = key, true;
    return false;
}
const char* const kGearKeyFields[] = {"power", "socket", "armor.physical", "armor.magical", "armor.cut", "armor.pierce", "armor.blunt",
                                      "armor.fire", "armor.ice", "armor.shroud", "armor.lightning"};

// A path of a Gate mod that stays the code band: kiln.log says so once per mod and path
void gate_kept(const std::string& mod, const std::string& what, const std::string& why) {
    static std::set<std::string> said;  // under store_mutex
    if (said.insert(mod + "|" + what).second)
        LOGI("content: %s (built for the Gate): %s stays a Content code write, below its registry edits' band (%s)", mod.c_str(), what.c_str(), why.c_str());
}

// fix-gate-writes: a Gate mod's deferred write the registry refused at its owner's turn (codefront::defer): the code band, as t_set
// writes a refused one (the store's lock held; codefront flushes the store after). t_set checked the code band takes the value.
void gate_fallback(KilnOwner owner, uint32_t kind, uint32_t id, const std::string& p, const KilnContentValue& v, const std::string& mod,
                   const std::string& gwhy) {
    Entry e;
    const Field* f = nullptr;
    int32_t sub = -1;
    std::string why = "the entry or field is gone";
    if (locate(kind, id, p, &e, &f, &sub) == KILN_OK) {
        gate_kept(mod, std::string(gate_registry(kind)) + " " + e.name + "." + p, gwhy);
        const std::string src = owner_label(owner) + ": " + reg(kind).label + " " + e.name + "." + p;
        if (set_field(owner, next_code_seq(), kind, e, *f, v, src, &why, sub) == KILN_OK) return void(g_modified_stale = true);
        LOGD("set %s.%s refused: %s", e.name.c_str(), p.c_str(), why.c_str());
    }
    LOGW("content: %s (built for the Gate): %s %08x.%s did not land (%s; the registry: %s); its write had returned OK, waiting for the "
         "registry's turn", mod.c_str(), reg(kind).label, id, p.c_str(), why.c_str(), gwhy.c_str());
}
// fix-gate-writes: the end of a step: what still waits lands (a write after the store's last lock in it; the next step's Pre would)
void KILN_CALL on_post_settle(const KilnTickInfo*, void*) { codefront::settle(); }

KilnResult KILN_CALL t_get(uint32_t kind, uint32_t id, KilnStr path, KilnContentValue* cur, KilnContentValue* orig) {
    if (KilnResult rc = common(kind)) return rc;
    const auto lock = read_lock();
    Entry e;
    const Field* f = nullptr;
    int32_t sub = -1;
    if (KilnResult rc = locate(kind, id, str(path), &e, &f, &sub)) return rc;
    // gate-writes-loops: the waiting writes to these bytes of the entry land first (a drop table's: no Gate write waits there)
    if (codefront::settle_read(sub < 0 ? gate_registry(kind) : nullptr, e.name, f->offset, f->bytes))
        if (KilnResult rc = locate(kind, id, str(path), &e, &f, &sub)) return rc;
    if (cur) *cur = current_value(e, *f);
    if (orig) *orig = original_value(e, *f);
    return KILN_OK;
}

KilnResult KILN_CALL t_set(KilnOwner owner, uint32_t kind, uint32_t id, KilnStr path, const KilnContentValue* v) {
    if (!v) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    const codefront::Burst burst(owner);  // fix-gate-writes: its own deferred writes keep waiting at the lock (code_frontend.h)
    if (gate_registry(kind)) codefront::ready(owner);  // the Gate: a base that waits for a first use, prepared before the lock (NS1)
    std::lock_guard lock(store_mutex());
    Entry e;
    const Field* f = nullptr;
    int32_t sub = -1;
    const std::string p = str(path);
    // the Gate (review of G4): GearStats' typed keys are a mod built for the Gate's items registry edits of those fields (power,
    // armor, socket: formulas or members Kiln reads another way); any other owner has no such path, as before
    if (kind == KILN_CONTENT_ITEMS && p.rfind("@gear.", 0) == 0) {
        std::string mod, field, gwhy;
        const auto* en = reg(kind).get(id);
        if (!en || !gear_key_field(p.substr(6), &field) || !codefront::gate_owner(owner, &mod)) return KILN_ERR_NOT_FOUND;
        const nlohmann::ordered_json value = v->type == KILN_CV_BOOL ? nlohmann::ordered_json(v->i != 0)
                                           : v->type == KILN_CV_INT  ? nlohmann::ordered_json(v->i)
                                                                     : nlohmann::ordered_json(v->f);
        if (codefront::set_field(owner, mod, "items", en->name, field, value, &gwhy)) {  // (its deferred writes land first)
            g_modified_stale = true;
            return KILN_OK;
        }
        gate_kept(mod, "items " + en->name + "." + field, gwhy);  // GearStats writes the members then, in the code band
        return KILN_ERR_NOT_FOUND;
    }
    if (KilnResult rc = locate(kind, id, p, &e, &f, &sub)) return rc;
    std::string why;
    // the Gate: a mod built for it writes its registry edit of the Kiln field the path is one to one (else the code band, said)
    if (std::string mod; gate_registry(kind) && sub < 0 && codefront::gate_owner(owner, &mod)) {
        const auto value = gate_value(*f, *v);
        std::string gwhy = "a value with no registry form here";
        // fix-gate-writes: the registry edit waits for the owner's turn, with its other writes (codefront::defer), when the code band
        // could take the value should the registry refuse it then; a value it cannot take is its own turn now, as before
        uint8_t bytes[8];
        std::string ewhy;
        if (!value.is_null() && f->bytes <= 8 && encode(*f, *v, bytes, &ewhy)) {
            const KilnContentValue cv = *v;
            auto fallback = [owner, kind, id, p, cv, mod](const std::string& why) { gate_fallback(owner, kind, id, p, cv, mod, why); };
            // (gate-writes-loops: nothing in the store changed; its turn's flush moves the store's generation, MODIFIED follows it)
            if (codefront::defer(owner, mod, gate_registry(kind), e.name, p, value, codefront::Spot{f->offset, f->bytes}, std::move(fallback), &gwhy))
                return KILN_OK;
        } else if (!value.is_null() && codefront::set(owner, mod, gate_registry(kind), e.name, p, value, &gwhy)) {
            g_modified_stale = true;
            return KILN_OK;
        }
        gate_kept(mod, std::string(gate_registry(kind)) + " " + e.name + "." + p, gwhy);
    }
    codefront::flush(owner);  // fix-gate-writes: an owner's code write lands after its deferred ones (nothing waits: nothing)
    const KilnResult rc = set_field(owner, next_code_seq(), kind, e, *f, *v,
                                    owner_label(owner) + ": " + reg(kind).label + " " + reg(kind).get(id)->name + "." + p, &why, sub);
    if (rc != KILN_OK) {
        LOGD("set %s.%s refused: %s", reg(kind).get(id)->name.c_str(), p.c_str(), why.c_str());
        return rc;
    }
    std::string err;
    store_flush(&err);
    if (!err.empty()) LOGW("set %s.%s: %s", reg(kind).get(id)->name.c_str(), p.c_str(), err.c_str());
    g_modified_stale = true;
    return KILN_OK;
}

KilnResult KILN_CALL t_reset(KilnOwner owner, uint32_t kind, uint32_t id, KilnStr path) {
    if (KilnResult rc = common(kind)) return rc;
    std::lock_guard lock(store_mutex());
    Entry e;
    const Field* f = nullptr;
    int32_t sub = -1;
    // the Gate (review of G4): GearStats' Reset takes a Gate mod's edits of its typed keys off ("@gear": every one of them)
    if (kind == KILN_CONTENT_ITEMS && str(path) == "@gear") {
        std::string mod;
        const auto* en = reg(kind).get(id);
        if (!en || !codefront::gate_owner(owner, &mod)) return KILN_ERR_NOT_FOUND;
        const size_t n = codefront::reset_fields(owner, "items", en->name, std::vector<std::string>(std::begin(kGearKeyFields), std::end(kGearKeyFields)));
        g_modified_stale = true;
        return n ? KILN_OK : KILN_ERR_NOT_FOUND;
    }
    if (KilnResult rc = locate(kind, id, str(path), &e, &f, &sub)) return rc;
    // the Gate: a mod built for it takes its registry edit of the path off (and any code-band layer it has there)
    bool gate_had = false;
    if (std::string mod; gate_registry(kind) && codefront::gate_owner(owner, &mod)) gate_had = codefront::reset(owner, gate_registry(kind), e.name, str(path));
    const bool had = store_drop(owner, e.addr + f->offset) || gate_had;
    std::string err;
    store_flush(&err);
    g_modified_stale = true;
    return had ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL t_stacks(uint32_t kind, uint32_t id, uint32_t which, KilnContentStack* out, uint32_t cap,
                              uint32_t* out_count) {
    if (out_count) *out_count = 0;
    if (cap && !out) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    const auto lock = read_lock();
    const Entry* e = reg(kind).get(id);
    if (!e) return KILN_ERR_NOT_FOUND;
    if (codefront::settle_read(gate_registry(kind), e->name) && !(e = reg(kind).get(id))) return KILN_ERR_NOT_FOUND;  // gate-writes-loops
    std::vector<KilnContentStack> st;
    if (kind == KILN_CONTENT_RECIPES && which <= KILN_CONTENT_OUTPUTS) {
        if (!read_recipe_stacks(*e, which, &st)) return KILN_ERR_INTERNAL;
    } else if (kind == KILN_CONTENT_DROPS && which == KILN_CONTENT_DROP_STACKS) {
        std::vector<DropStackRef> refs;
        drop_walk_legacy(e->addr, &refs);
        st.resize(refs.size());
        for (size_t i = 0; i < refs.size(); ++i) read_drop_stack(refs[i].addr, refs[i].group, &st[i]);
    } else {
        return KILN_ERR_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < st.size() && i < cap; ++i) out[i] = st[i];
    if (out_count) *out_count = static_cast<uint32_t>(st.size());
    return st.size() > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnResult KILN_CALL t_set_stacks(KilnOwner owner, uint32_t kind, uint32_t id, uint32_t which, const KilnContentStack* s,
                                  uint32_t n) {
    if (n && !s) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    std::lock_guard lock(store_mutex());
    const Entry* e = reg(kind).get(id);
    if (!e) return KILN_ERR_NOT_FOUND;
    std::vector<KilnContentStack> v(s, s + n);
    std::string why;
    KilnResult rc;
    const std::string src = owner_label(owner) + ": " + reg(kind).label + " " + e->name;
    if (kind == KILN_CONTENT_RECIPES && which <= KILN_CONTENT_OUTPUTS)
        rc = set_recipe_stacks(owner, next_code_seq(), *e, which, v, src + (which ? ".outputs" : ".inputs"), &why);
    else if (kind == KILN_CONTENT_DROPS && which == KILN_CONTENT_DROP_STACKS)
        rc = set_drop_stacks(owner, next_code_seq(), *e, v, src + ".stacks", &why);
    else
        return KILN_ERR_INVALID_ARGUMENT;
    if (rc != KILN_OK) {
        LOGD("set_stacks %s refused: %s", e->name.c_str(), why.c_str());
        return rc;
    }
    std::string err;
    store_flush(&err);
    g_modified_stale = true;
    return err.empty() ? KILN_OK : KILN_ERR_INTERNAL;
}

void copy_out(const std::string& s, char* buf, size_t cap, size_t* out_len) {
    if (out_len) *out_len = s.size();
    if (!buf || !cap) return;
    const size_t n = std::min(s.size(), cap - 1);
    std::memcpy(buf, s.data(), n);
    buf[n] = 0;
}

KilnResult KILN_CALL t_apply_json(KilnOwner owner, KilnStr text, KilnStr source, char* report, size_t cap, size_t* len) {
    PhaseTimer pt(PH_APPLY_JSON);
    if (!text.ptr) return KILN_ERR_INVALID_ARGUMENT;
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    // this application's own cost for its line (the "since boot" counters are the whole process's; EMBER #3)
    const auto t0 = std::chrono::steady_clock::now();
    const WriteStats w0 = write_stats();
    const uint64_t f0 = store_flush_count();
    ApplyResult r;
    std::string src = str(source);
    if (src.empty()) src = owner_label(owner);
    bool ok;
    codefront::ready(owner);  // the Gate: a base that waits for a first use, prepared before the lock (NS1)
    {
        std::lock_guard lock(store_mutex());
        // the Gate: a mod built for it applies its document's one-to-one values as its registry edits, the rest as Content code
        std::string mod;
        if (codefront::gate_owner(owner, &mod)) {
            const auto doc = nlohmann::ordered_json::parse(str(text), nullptr, false, true);
            nlohmann::ordered_json rest;
            size_t edits = 0;
            std::vector<std::string> kept;
            if (!doc.is_discarded() && doc.is_object()) {
                codefront::apply(owner, mod, doc, &rest, &edits, &kept);
                for (const std::string& k : kept) gate_kept(mod, src, k);
                if (edits) LOGI("%s: %zu value(s) are %s's registry edits (built for the Gate)", src.c_str(), edits, mod.c_str());
                r.applied += static_cast<uint32_t>(edits);
                ok = apply_pack(owner, 0, rest.dump(), src, &r);
            } else {
                ok = apply_pack(owner, 0, str(text), src, &r);
            }
        } else {
            ok = apply_pack(owner, 0, str(text), src, &r);
        }
        g_modified_stale = true;
    }
    copy_out(apply_result_json(r), report, cap, len);
    if (!ok) return KILN_ERR_INVALID_ARGUMENT;
    const WriteStats ws = write_stats();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    LOGI("%s: %u change(s), %zu error(s) in %.1f ms: %llu write batch(es), %llu VirtualProtect pair(s) (writes since boot: %llu writable, "
         "%llu read-only pages, %llu VirtualProtect pairs)",
         src.c_str(), r.applied, r.errors.size(), ms, (unsigned long long)(store_flush_count() - f0),
         (unsigned long long)(ws.protect_calls - w0.protect_calls), (unsigned long long)ws.direct, (unsigned long long)ws.unprotected,
         (unsigned long long)ws.protect_calls);
    for (size_t i = 0; i < r.errors.size() && i < 8; ++i) LOGW("%s: %s", src.c_str(), r.errors[i].c_str());
    return KILN_OK;
}

uint32_t revert_owner_locked(KilnOwner owner) {
    codefront::forget(owner);  // the Gate: its registry change goes with its owner (registry_live_owner_gone)
    const uint32_t n = store_drop_owner(owner);
    drops_drop_owner(owner);
#if KC_GAMEDATA
    gd_owner_gone(owner);
#endif
    std::string err;
    store_flush(&err);
    g_modified_stale = true;
    return n;
}

uint32_t KILN_CALL t_revert_owner(KilnOwner owner) {
    if (!tick() || owner == 0) return 0;
    std::lock_guard lock(store_mutex());
    const uint32_t n = revert_owner_locked(owner);
    if (n) LOGI("%s reverted: %u field(s) put back", owner_label(owner).c_str(), n);
    return n;
}

KilnResult KILN_CALL t_txn_begin(KilnOwner owner, uint64_t* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    *out = 0;
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lock(store_mutex());
    return store_txn_begin(owner, out) ? KILN_OK : KILN_ERR_INVALID_ARGUMENT;
}

KilnResult KILN_CALL t_txn_end(uint64_t txn, uint32_t rollback, char* report, size_t cap, size_t* len) {
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    nlohmann::ordered_json r;
    KilnResult rc = KILN_OK;
    {
        std::lock_guard lock(store_mutex());
        if (!rollback) {
            const bool known = store_txn_commit(txn);
            r["outcome"] = known ? "committed" : "cancelled";
            rc = known ? KILN_OK : KILN_ERR_NOT_FOUND;
        } else {
            uint32_t fields = 0;
            KilnOwner owner = 0;
            std::string why;
            const TxnOutcome o = store_txn_rollback(txn, [] {
#if KC_GAMEDATA
                gd::after_changes();
#endif
            }, &owner, &fields, &why);
            g_modified_stale = true;
            r["fields"] = fields;
            if (o == TxnOutcome::Restored) {
                r["outcome"] = "restored";
            } else if (o == TxnOutcome::Cancelled) {
                r["outcome"] = "cancelled";
                rc = KILN_ERR_NOT_FOUND;
            } else {
                // fail closed: what the owner's layers hold cannot be told, so none of them stays
                const uint32_t n = revert_owner_locked(owner);
                r["outcome"] = "revoked";
                r["error"] = why + "; every layer of " + owner_label(owner) + " was taken off (" + std::to_string(n) + " field(s))";
                rc = KILN_ERR_REVOKED;
            }
        }
    }
    if (rc == KILN_ERR_REVOKED) LOGW("content transaction %llu: %s", (unsigned long long)txn, r["error"].get<std::string>().c_str());
    copy_out(r.dump(), report, cap, len);
    return rc;
}

KilnResult KILN_CALL t_dump(KilnStr path, char* written, size_t cap, size_t* len) {
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    std::string p = str(path);
    if (p.empty()) p = data_dir() + "\\content\\dump.json";
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    if (!dump_all(p, &err)) {
        LOGE("dump: %s", err.c_str());
        return KILN_ERR_INTERNAL;
    }
    LOGI("dump: wrote %s in %.0f ms", p.c_str(),
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    copy_out(p, written, cap, len);
    return KILN_OK;
}

KilnResult KILN_CALL t_reload_packs() {
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    apply_packs(true);
    return KILN_OK;
}

KilnResult KILN_CALL t_report(char* buf, size_t cap, size_t* len) {
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    copy_out(g_report, buf, cap, len);
    return KILN_OK;
}

KilnResult KILN_CALL t_subscribe_ready(KilnOwner owner, KilnContentReadyFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_sub_mu);
    const KilnHandle h = g_next_handle.fetch_add(1);
    g_subs.push_back(ReadySub{h, owner, fn, user, g_ready.load()});
    if (out) *out = h;
    return KILN_OK;
}

KilnResult KILN_CALL t_unsubscribe_ready(KilnHandle h) {
    std::lock_guard lock(g_sub_mu);
    const size_t before = g_subs.size();
    std::erase_if(g_subs, [&](const ReadySub& s) { return s.handle == h; });
    return g_subs.size() != before ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL t_stack_guard(int32_t mode, uint8_t* out_on) {
    store_settle_now();  // gate-writes-loops: a raised max stack that waits turns the guard on when it lands (store.cpp guard_maybe)
    if (mode >= 0) {
        if (!tick()) return KILN_ERR_WRONG_THREAD;
        std::string why;
        if (!guard_set(mode != 0, &why)) {
            if (out_on) *out_on = guard_on();
            return KILN_ERR_UNAVAILABLE;
        }
    }
    if (out_on) *out_on = guard_on();
    return E.guard ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

KilnResult KILN_CALL t_pack_mods(KilnStr text) {
    const std::string s = str(text);
    std::vector<std::string> ids;
    bool have = false;
    if (!s.empty() && s != "null") {
        have = true;
        size_t i = 0;
        // a flat JSON array of strings: ["a","b"] (ids match ^[a-z0-9][a-z0-9._-]*$, no escapes needed)
        while ((i = s.find('"', i)) != std::string::npos) {
            const size_t j = s.find('"', i + 1);
            if (j == std::string::npos) return KILN_ERR_INVALID_ARGUMENT;
            ids.push_back(s.substr(i + 1, j - i - 1));
            i = j + 1;
        }
        if (s.find('[') == std::string::npos) return KILN_ERR_INVALID_ARGUMENT;
    }
    {
        std::lock_guard lock(g_filter_mu);
        if (have == g_have_filter && ids == g_filter) return KILN_OK;
        g_have_filter = have;
        g_filter = ids;
        if (g_ready.load()) g_filter_changed.store(true);
    }
#if KC_GAMEDATA
    if (have) gd::pending_mods_changed(ids);
#endif
    return KILN_OK;
}

KilnResult KILN_CALL t_pack_mod_reloaded(KilnStr mod, KilnStr reason) {
    std::string id = str(mod), why = str(reason);
    if (id.empty()) return KILN_ERR_INVALID_ARGUMENT;
    if (why.empty()) why = "was loaded again";
    std::lock_guard lock(g_filter_mu);
    // before the world's registries are ready the world load applies the current files anyway
    if (!g_ready.load()) return KILN_OK;
    if (g_have_filter && std::find(g_filter.begin(), g_filter.end(), id) == g_filter.end()) return KILN_OK;  // not loaded: its packs are off
    std::erase_if(g_reloaded, [&](const Reloaded& r) { return r.mod == id; });
    g_reloaded.push_back(Reloaded{std::move(id), std::move(why)});
    return KILN_OK;
}

KilnResult KILN_CALL t_export_changes(uint32_t kinds, char* buf, size_t cap, size_t* len) {
    if (len) *len = 0;
    if (!tick()) return KILN_ERR_WRONG_THREAD;
    if (!g_ready.load()) return KILN_ERR_UNAVAILABLE;
    if (kinds & ~((1u << KILN_CONTENT_ITEMS) | (1u << KILN_CONTENT_RECIPES) | (1u << KILN_CONTENT_LOOT) | KILN_CONTENT_EXPORT_GAMEDATA))
        return KILN_ERR_INVALID_ARGUMENT;
    uint32_t fields = 0;
    const std::string doc = export_changes_json(kinds, &fields);
    copy_out(doc, buf, cap, len);
    return cap > doc.size() ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

// ---- v3: new content ----
KilnResult KILN_CALL t_define(KilnOwner owner, uint32_t kind, KilnStr text, char* report, size_t cap, size_t* len) {
    if (len) *len = 0;
    if (!text.ptr || !text.len) return KILN_ERR_INVALID_ARGUMENT;
    std::string rep;
    const KilnResult rc = nc_define(owner, kind, str(text), false, "", &rep);
    copy_out(rep, report, cap, len);
    return rc;
}

KilnResult KILN_CALL t_definitions(char* buf, size_t cap, size_t* len) {
    if (len) *len = 0;
    const std::string doc = nc_definitions_json();
    copy_out(doc, buf, cap, len);
    return cap > doc.size() ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL t_label_owner(KilnOwner owner, KilnStr label) {
    if (!label.ptr || !label.len) return KILN_ERR_INVALID_ARGUMENT;
    const std::string name = str(label);
    set_owner_label(owner, name);
#if KC_GAMEDATA
    if (name.rfind("mod ", 0) == 0) gd::pending_owner_loaded(owner, name.substr(4));
#endif
    return KILN_OK;
}

// ---- v4: kitbash references, info ----
KilnResult KILN_CALL t_set_ref(KilnOwner owner, uint32_t kind, uint32_t id, KilnStr key, KilnStr value, uint32_t flags,
                               char* report, size_t cap, size_t* len) {
    if (len) *len = 0;
    if (kind != KILN_CONTENT_ITEMS || !key.ptr || !key.len || !value.ptr) return KILN_ERR_INVALID_ARGUMENT;
    if (KilnResult rc = common(kind)) return rc;
    const nlohmann::ordered_json v = nlohmann::ordered_json::parse(str(value), nullptr, false);
    std::vector<std::string> problems;
    KilnResult rc = KILN_ERR_INVALID_ARGUMENT;
    if (v.is_discarded()) problems.push_back("the value is not JSON (a string needs quotes: \"item:Name\")");
    else {
        std::lock_guard lock(store_mutex());
        const Entry* e = reg(kind).get(id);
        if (!e) return KILN_ERR_NOT_FOUND;
        const std::string k = str(key);
        rc = apply_kitbash(owner, next_code_seq(), *e, k, v, (flags & KILN_CONTENT_REF_ALLOW_GAME) != 0,
                           owner_label(owner) + ": items " + e->name + "." + k, &problems);
        std::string err;
        store_flush(&err);
        if (!err.empty()) problems.push_back(err);
        g_modified_stale = true;
    }
    nlohmann::ordered_json r = {{"ok", rc == KILN_OK}, {"problems", problems}};
    copy_out(r.dump(), report, cap, len);
    return rc;
}

uint32_t KILN_CALL t_undefine_owner(KilnOwner owner) { return owner ? nc_undefine_owner(owner) : 0; }

KilnResult KILN_CALL t_info(char* buf, size_t cap, size_t* len) {
    if (len) *len = 0;
    std::string refs = "null";
    if (g_ready.load() && tick()) {
        std::lock_guard lock(store_mutex());
        refs = refs_info_json(reg(KILN_CONTENT_ITEMS).schema, registry_items());
    }
    const std::string doc = nc_info_json(refs);
    copy_out(doc, buf, cap, len);
    return cap > doc.size() ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL t_icon_alias(const uint8_t from[16], const uint8_t to[16]) {
    if (!from || !to) return KILN_ERR_INVALID_ARGUMENT;
    return nc_icon_alias(from, to) ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

const KilnContentApi kTable = {
    {sizeof(KilnContentApi), KILN_CONTENT_VERSION},
    &t_status, &t_count, &t_entry_at, &t_find, &t_field_count, &t_field_at, &t_field_find, &t_enum_name,
    &t_get, &t_set, &t_reset, &t_stacks, &t_set_stacks, &t_apply_json, &t_revert_owner, &t_dump, &t_reload_packs,
    &t_report, &t_subscribe_ready, &t_unsubscribe_ready, &t_stack_guard, &t_label_owner, &t_pack_mods,
    /* v2 */ &t_export_changes,
    /* v3 */ &t_define, &t_definitions,
    /* v4 */ &t_set_ref, &t_undefine_owner, &t_info,
    /* appended to v4 */ &t_icon_alias,
    /* appended to v4, since 0.2.0-dev.28 */ &t_txn_begin, &t_txn_end,
    /* appended to v4, since 0.2.0-dev.29.18 */ &nc_text_api, &nc_text_info_api,
    /* appended to v4, since 0.2.0-dev.31.13 */ &t_pack_mod_reloaded,
    /* appended to v4, since 0.2.0-dev.32.17 */ &nc_text_language_api, &nc_item_name_api,
};

// ============================================================================================= boot ============

template <typename F>
bool sym(const char* name, F* out) {
    uintptr_t a = 0;
    if (g_api->symbol(KilnStr{name, std::strlen(name)}, &a) != KILN_OK || !a) return false;
    *out = reinterpret_cast<F>(a);
    return true;
}
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

// Where this build keeps keen::ItemInfo.itemLevelRange (the game's reflection), -1 when it cannot say. The host test
// replaces it (no game reflection there).
int64_t reflected_level_range() { return E.reflection ? kc::field_offset("keen::ItemInfo", "itemLevelRange") : -1; }
int64_t (*g_level_range_at)() = &reflected_level_range;

void resolve() {
    E.reflection = feat("content.reflection") && sym("content/TypeByHash", &E.type_by_hash) &&
                   cst("content/type.hash", &E.type_hash) && cst("content/type.qname", &E.type_qname) &&
                   cst("content/type.inner", &E.type_inner) && cst("content/type.size", &E.type_size) &&
                   cst("content/type.count", &E.type_count) && cst("content/type.kind", &E.type_kind) &&
                   cst("content/type.fields", &E.type_fields) && cst("content/type.enum_values", &E.type_enums) &&
                   cst("content/field.stride", &E.field_stride) && cst("content/field.type", &E.field_type) &&
                   cst("content/field.offset", &E.field_offset) && cst("content/enum.stride", &E.enum_stride) &&
                   cst("content/enum.value", &E.enum_value);
    const bool hm = cst("content/hmap.bits", &E.hm_bits) && cst("content/hmap.capacity", &E.hm_cap) &&
                    cst("content/hmap.keys", &E.hm_keys) && cst("content/hmap.values", &E.hm_values) &&
                    cst("content/hmap.count", &E.hm_count);
    E.items = hm && feat("content.items") && cst("content/items.map", &E.items_map) &&
              cst("content/items.loading", &E.items_loading) && cst("content/items.started", &E.items_started);
    // Maps of the same engine type: every captured member must sit at the same distance from its map.
    int64_t rc = 0, rcap = 0, rb = 0, rk = 0, rv = 0;
    E.recipes = hm && feat("content.recipes") && cst("content/recipes.map", &E.recipes_map) &&
                cst("content/recipes.resource", &E.recipes_resource) && cst("content/recipes.count", &rc) &&
                cst("content/recipes.cap", &rcap) && cst("content/recipes.bits", &rb) && cst("content/recipes.keys", &rk) &&
                cst("content/recipes.values", &rv) && rc - E.recipes_map == E.hm_count &&
                rcap - E.recipes_map == E.hm_cap && rb - E.recipes_map == E.hm_bits && rk - E.recipes_map == E.hm_keys &&
                rv - E.recipes_map == E.hm_values;
    int64_t lc = 0, lcap = 0, lb = 0, lk = 0, lv = 0;
    E.loot = hm && feat("content.loot") && cst("content/lootgen.lootreg", &E.lootgen_lootreg) &&
             cst("content/lootreg.count", &lc) && cst("content/lootreg.cap", &lcap) && cst("content/lootreg.bits", &lb) &&
             cst("content/lootreg.keys", &lk) && cst("content/lootreg.values", &lv);
    if (E.loot) {
        E.lootreg_map = lc - E.hm_count;
        E.loot = lcap - E.lootreg_map == E.hm_cap && lb - E.lootreg_map == E.hm_bits && lk - E.lootreg_map == E.hm_keys &&
                 lv - E.lootreg_map == E.hm_values;
    }
    E.drops = feat("content.drops") && sym("content/DefaultInventoryAcquire", &E.default_inventory_acquire);
    int64_t clamp_stack = 0;
    E.guard = feat("content.stack_guard") && sym("content/StackClamp", &E.stack_clamp) &&
              cst("content/clamp.max_stack", &clamp_stack) && clamp_stack == 0x14;
    if (E.guard) {
        uint8_t b = 0;
        E.guard = rdv(E.stack_clamp, b) && b == 0x76;
    }
    // The clamp reads ItemInfo.itemLevelRange {minLevel, maxLevel} (+0x674 on server 26430253 / client 26430625, +0x678 on
    // server 27054986, whose ItemInfo grew by 4 before it): both captures must be that field of this build.
    int64_t clamp_min_level = 0, clamp_max_level = 0;
    const int64_t level_range = g_level_range_at();
    E.level_guard = feat("content.level_guard") && sym("content/LevelClamp", &E.level_clamp) && level_range > 0 &&
                    cst("content/clamp.min_level", &clamp_min_level) && clamp_min_level == level_range &&
                    cst("content/clamp.max_level", &clamp_max_level) && clamp_max_level == level_range + 4;
    if (E.level_guard) {
        uint8_t b = 0;
        E.level_guard = rdv(E.level_clamp, b) && b == 0xC8;
    }
    if (E.drops) {
        if (!g_acquire_hook.install(g_api, g_owner, E.default_inventory_acquire, reinterpret_cast<void*>(&hk_acquire),
                                    "content/DefaultInventoryAcquire")) {
            LOGE("hooking DefaultInventoryAcquire failed; drop tables off");
            E.drops = false;
        }
    }
    LOGI("resolved: reflection %s, items %s (map +0x%llx, loading flag +0x%llx), recipes %s (map +0x%llx), random loot %s "
         "(registry +0x%llx, map +0x%llx), drop tables %s, stack guard %s, level guard %s",
         E.reflection ? "on" : "OFF (content.reflection)", E.items ? "on" : "OFF (content.items)",
         (unsigned long long)E.items_map, (unsigned long long)E.items_loading,
         E.recipes ? "on" : "OFF (content.recipes)", (unsigned long long)E.recipes_map,
         E.loot ? "on" : "OFF (content.loot)", (unsigned long long)E.lootgen_lootreg, (unsigned long long)E.lootreg_map,
         E.drops ? "on" : "OFF (content.drops)", E.guard ? "available" : "OFF (content.stack_guard)",
         E.level_guard ? "available" : "OFF (content.level_guard)");
}

}  // namespace

// ---- the boot generation's content collector (chapter 08) ----
// kiln.content reads no definition files at boot: its definitions come from code (Kiln.Blocks) and from data packs at world ready. A boot
// generation's content documents are what Kiln.Blocks would have sent from OnLoad, prepared here before the game's entry point so the
// worlds have them from their first load (they register at registry load as any definition does):
//   {"op": "define", "kind": "items" | "recipes" | <KILN_CONTENT_*>, "definition": {...}}   kiln.content's define()
//   {"op": "clone", "section": "templates" | "sequences" | "perks" | "buffs" | <KILN_GD_*>, "definition": {...}}   kiln.gamedata's define()
// each under the mod's process owner "boot:<mod>". A refused definition refuses its mod (dropped from the generation, or the start stops when
// its content is required). destroy takes the prepared definitions out again (no world has bound before the entry point).
namespace {
struct BootPlan {
    std::vector<KilnOwner> owners;
    size_t defined = 0, cloned = 0;
};
// The generation's required participants (prepare): a definition of theirs that a world does not register stops the start.
std::mutex g_late_mu;
kiln::boot::LateFaults g_late;  // g_late_mu
}  // namespace

// After a registration pass (newcontent's sync_world, gamedata's world-ready pass), with no lock of kiln.content held. Definitions
// register when a world loads its registries, after the game's entry point, so this is kiln.boot's activation_fault (not a refusal).
void kc::boot_late_check() {
    {
        std::lock_guard l(g_late_mu);
        if (g_late.required.empty()) return;
    }
    std::vector<BootFailed> failed;
    {
        std::lock_guard lock(store_mutex());
        nc_boot_failed(&failed);
#if KC_GAMEDATA
        gd::clones_boot_failed(&failed);
#endif
    }
    std::vector<BootFailed> report;
    {
        std::lock_guard l(g_late_mu);
        for (BootFailed& f : failed)
            if (g_late.take(f.mod)) report.push_back(std::move(f));
    }
    for (const BootFailed& f : report)  // a required mod: the call does not return (the start stops, at a world's load)
        kiln::boot::activation_fault(g_api, g_owner, f.mod, "content", f.key, "kiln.content, while a world loaded (the stop comes at world load): " + f.why);
}

namespace {
void KILN_CALL destroy_boot(const void* p) {
    const auto* plan = static_cast<const BootPlan*>(p);
    {
        std::lock_guard l(g_late_mu);
        g_late.reset();
    }
    for (const KilnOwner o : plan->owners) {
        nc_forget_unbound(o);
#if KC_GAMEDATA
        gd::clones_forget_unbound(o);
#endif
    }
    delete plan;
}
uint32_t kind_of(const nlohmann::json& k) {
    if (k.is_number_unsigned()) return k.get<uint32_t>();
    const std::string n = k.is_string() ? k.get<std::string>() : std::string();
    return n == "items" ? KILN_CONTENT_ITEMS : n == "recipes" ? KILN_CONTENT_RECIPES : 0;
}
uint32_t section_of_name(const nlohmann::json& k) {
    if (k.is_number_unsigned()) return k.get<uint32_t>();
    const std::string n = k.is_string() ? k.get<std::string>() : std::string();
    return n == "templates" ? KILN_GD_TEMPLATES : n == "sequences" ? KILN_GD_SEQUENCES : n == "perks" ? KILN_GD_PERKS : n == "buffs" ? KILN_GD_BUFFS : 0;
}
KilnResult KILN_CALL prepare_boot(void*, const KilnBootPrepareInputV1* in, KilnBootPreparedV1* out, KilnBootIssueV1* issue) {
    const kiln::boot::Input input = kiln::boot::parse(in);
    if (!input.ok) return kiln::boot::refuse(out, issue, "", "", "", "kiln.content: the boot envelope is not JSON");
    auto* plan = new BootPlan;
    {
        std::lock_guard l(g_late_mu);
        g_late.reset(input.required);
    }
    std::set<std::string> lab_faulted;
    for (const auto& d : input.docs("content")) {
        const auto o = input.owner.find(d.owner);
        const KilnOwner owner = o != input.owner.end() ? o->second : 0;
        auto refused = [&](const std::string& why) {
            destroy_boot(plan);
            return kiln::boot::refuse(out, issue, d.owner, "content", d.key, why);
        };
        if (!owner) return refused("kiln.content: no process owner for " + d.owner);
        if (std::find(plan->owners.begin(), plan->owners.end(), owner) == plan->owners.end()) {
            plan->owners.push_back(owner);
            set_owner_label(owner, "boot:" + d.owner);  // its definitions are listed with their mod (mod_of_label)
        }
        const nlohmann::json& doc = d.document;
        const std::string op = doc.is_object() ? doc.value("op", std::string()) : std::string();
        if (!doc.is_object() || !doc.contains("definition") || !doc["definition"].is_object())
            return refused("a content document is {\"op\", \"definition\": {...}}");
        const std::string text = doc["definition"].dump();
        const std::string source = "boot:" + d.owner + "/" + d.key;
        std::string report;
        if (op == "define") {
            const uint32_t kind = kind_of(doc.value("kind", nlohmann::json()));
            if (kind != KILN_CONTENT_ITEMS && kind != KILN_CONTENT_RECIPES) return refused("\"kind\": items or recipes");
            if (nc_define(owner, kind, text, false, source, &report) != KILN_OK) return refused("kiln.content refused it: " + report);
            ++plan->defined;
            // the lab switch boot.testFault (policy any): the mod's first boot item or recipe is refused by every world at registration
            const auto fault = input.test_fault.find(d.owner);
            if (fault != input.test_fault.end() && fault->second == "content" && !lab_faulted.count(d.owner) &&
                doc["definition"].contains("guid") && doc["definition"]["guid"].is_string() &&
                nc_lab_refuse(doc["definition"]["guid"].get<std::string>(), "lab switch boot.testFault: the world refuses this definition at registration")) {
                lab_faulted.insert(d.owner);
                LOGW("boot: lab switch boot.testFault: %s's %s %s is refused by every world at registration", d.owner.c_str(),
                     kind == KILN_CONTENT_ITEMS ? "item" : "recipe", d.key.c_str());
            }
        } else if (op == "clone") {
#if KC_GAMEDATA
            const uint32_t section = section_of_name(doc.value("section", nlohmann::json()));
            if (gd::clones_define(owner, section, text, false, source, &report) != KILN_OK) return refused("kiln.gamedata refused it: " + report);
            ++plan->cloned;
#else
            return refused("clones are not in this build of kiln.content");
#endif
        } else {
            return refused("unknown content document \"op\": \"" + op + "\" (define, clone)");
        }
    }
    LOGI("boot generation %llu prepared: %zu definition(s), %zu clone(s)", static_cast<unsigned long long>(input.generation), plan->defined,
         plan->cloned);
    return kiln::boot::prepared(out, plan, &destroy_boot);
}
#if KC_GAMEDATA
// Kiln's own exit step (KilnPluginInfo.on_unload): a live registry report its writer thread has not written yet reaches
// state/registry.json before the process ends (the thread is never joined; Windows ends it at exit).
void KILN_CALL registry_exit_step(void*) { registry::stage::flush_reports(); }
void KILN_CALL registry_ready(void*) {
    registry::altar_ui::arm(g_api, g_owner);
    gd_boot_patches_ready();
    gd_impactlife_bind();  // its resources-ready write remains above the ordinary patches
}
#endif
}  // namespace

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < sizeof(KilnApi)) return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    info->id = KilnStr{kName, std::strlen(kName)};
    info->version = KilnStr{"4", 1};
    near_alloc_boot();
    resolve();
    kiln::loot::main(api, owner);  // independent service; its status explains unavailable signatures/context/owner cleanup
    if (E.items && E.reflection) nc_boot();
    nc_text_boot();  // the row content.text (also where nc_boot did not run: unavailable, with why)
    localtexts::attach();  // the Gate's localTexts: the game client's text tables (dev.32 G3b; every side, a server's to be refused)
#if KC_GAMEDATA
    gd_boot();  // registers kiln.gamedata (available or not)
#endif
    // bind of a boot generation's content part (no definitions are read here either way); kiln.content without its registries takes none
    // kiln.stationmenus (menulayout.cpp): station menu layouts, stored on every side (a dedicated server too), drawn by a client's menu hook
    ml::set_owner_probe([](KilnOwner o) { return g_api->post(o, &noop, nullptr) == KILN_ERR_REVOKED; });
    ml::set_render_probe(&nc_menu_render);
    if (KilnResult rc = api->register_service(owner, KilnStr{KILN_STATION_MENUS_SERVICE, std::strlen(KILN_STATION_MENUS_SERVICE)}, ml::table());
        rc != KILN_OK)
        LOGW("kiln.stationmenus could not be registered (rc %d)", rc);
    if (E.items && E.reflection && kiln::boot::collect(api, owner, "content", &prepare_boot, nullptr))
        LOGI("boot profile: the boot generation's content definitions are prepared before the game's entry point");
#if KC_GAMEDATA
    gd_boot_patches_bind();  // the seventh collector: fields of game resources, written when the resource service is up
    registry::stage::bind_service();  // kiln.registry and kiln.internal.registry; the stage runs in the patches' resources-ready apply
    info->on_ready = &registry_ready;
    if (info->size >= offsetof(KilnPluginInfo, on_unload) + sizeof(info->on_unload)) info->on_unload = &registry_exit_step;
#endif
    if (!E.items || !E.reflection) {
        set_detail("the item registry or the game's reflection is not available on this build");
        LOGW("kiln.content unavailable on this build (items %s, reflection %s)", E.items ? "on" : "off",
             E.reflection ? "on" : "off");
        return api->register_service(owner, KilnStr{KILN_CONTENT_SERVICE, std::strlen(KILN_CONTENT_SERVICE)}, &kTable);
    }
    kc::pre_parts::install(&kPreHooks);  // the Pres (this file's and newcontent.cpp's) time their parts from here on
    KilnHandle h = 0;
    if (KilnResult rc = api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &h); rc != KILN_OK) return rc;
    // World stops (a client's sessions; a dedicated server only with world.lifecycle) and, on a client, its own world.
    KilnHandle wh = 0, ch = 0;
    const KilnResult wrc = api->subscribe_world(owner, &on_world_event, nullptr, &wh);
    KilnResult crc = KILN_OK;
    if (api->side() == KILN_SIDE_CLIENT)
        crc = api->subscribe_world_tick(owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &ch);
    if (wrc != KILN_OK || crc != KILN_OK) LOGW("world events rc %d, client world tick rc %d", wrc, crc);
    // fix-gate-writes: a Gate mod's deferred Content writes land by the end of the step that made them (code_frontend.h)
    KilnHandle ph = 0, cph = 0;
    const KilnResult prc = api->subscribe_tick(owner, KILN_TICK_POST, &on_post_settle, nullptr, &ph);
    const KilnResult cprc = api->side() == KILN_SIDE_CLIENT
                                ? api->subscribe_world_tick(owner, KILN_WORLD_CLIENT, KILN_TICK_POST, &on_post_settle, nullptr, &cph) : KILN_OK;
    if (prc != KILN_OK || cprc != KILN_OK) LOGW("Post tick rc %d, client world Post rc %d: deferred Gate writes land at the next Pre", prc, cprc);
    if (api->side() == KILN_SIDE_CLIENT)
        LOGI("on a client: the registries of the hosted server world, else (a joined game) the client world's own");
    return api->register_service(owner, KilnStr{KILN_CONTENT_SERVICE, std::strlen(KILN_CONTENT_SERVICE)}, &kTable);
}
