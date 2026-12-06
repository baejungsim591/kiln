// SPDX-License-Identifier: MIT
// gate: binder event (kiln.abilities: event:ImpactStarting through the Gate's event writer; the Impact VM's engine access is the binder's)
// kiln.abilities: the impact pool watch (since 0.2.0-dev.29.19; inbox 116). Read-only: it never writes game memory,
// hooks nothing of its own and calls no game function but the getters kiln.abilities already uses (GetComponent,
// getProgram). Pure parts and their reasons: impact_watch.h. Layout and evidence: docs/re/impact.md "The impact memory
// pool". What players and support read: docs/kiln/services/abilities.md "Impact memory watch".
// Since 0.2.0-dev.31.33 (kiln#116, Fuzen777): the server world's new instances are looked at in the next Pre (what made
// them: the hit entity's template, its hierarchy root and that one's template, its position, how long after the world's
// load and the last teleport), and each world counts its orphaned instances (the game never ends them: docs/re/impact.md
// "How an instance ends") once a minute and at each warning, by program and maker. With kiln.json "impacts":
// {"orphanCleanup": true} (off by default) the server world's count runs every 10 s and ends each instance whose impact
// entity has been gone for orphanCleanupAfter seconds through impact/ScheduleEnd, the call the game's own Impact destroy
// callback makes: the game ends it in its next impact_simulation (shutdown code, memory, slot). The only game function
// the watch calls; in the server world's Pre, when none of its jobs run.
//
// Threads: on_created runs on the game's job threads inside createImpactInstance (kiln.abilities' hk_create): two
// relaxed loads, one GetTickCount64, one lock-free table write and (server world) one wait-free ring push; no lock, no
// allocation. Everything else runs in a
// world's Pre on that world's thread (the server world: the tick thread; a client's own world: its main thread), when
// none of that world's jobs run. Per-world state is touched only by its own world's thread.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "engine.h"
#include "impact_settings.h"
#include "impact_watch.h"
#include "kiln_api.h"
#include "services/kiln_gameplay.h"
#include "services/kiln_spawn.h"

namespace kab::iw {
namespace {

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
VanillaFn g_is_vanilla = nullptr;
const KilnSpawnApi* g_spawn = nullptr;
bool g_spawn_looked = false;

// sigdb (sigdb/symbols/server.d/impact-pool.json, feature impact.pool)
int64_t c_used = -1, c_cap = -1, c_pool = -1, c_blocks = -1, c_block_count = -1, c_pool_blocks = -1, c_live = -1,
        c_peak = -1, c_block_slots = -1, c_block_cap = -1, c_block_live = -1, c_slot_program = -1;
int64_t c_world_storage = -1, c_storage_clock = -1, c_storage_period = -1;  // the ECS clock (LifeTime's end)
int64_t c_comp_instance = -1;  // impact/comp.instance (feature impact.end): Impact.impactId; -1: no orphan counts
constexpr uint64_t kBlockStride = 0x40, kSlotSize = 0x200;  // the reporter's shl 6 / shl 9 (in the patterns)
constexpr uint32_t kLifeTime = 0xf22c253cu;                  // keen::ecs::LifeTime {lifeTime, endOfLife, enforce, prevent, triggered}
constexpr uint64_t kMaxBlocks = 256, kMaxSlotsPerBlock = 1u << 16, kMaxVisits = 1u << 18;

std::atomic<bool> g_on{false};       // the hot path records creation times
std::atomic<bool> g_faulted{false};  // a read faulted: off for the process
std::atomic<bool> g_ctl_off{false};  // kiln/control/impacts says "off"
std::atomic<uintptr_t> g_sys[2] = {};  // the server world's and the client world's ImpactSystem (table index 1, 2)
std::atomic<uint32_t> g_dump_gen{0};
std::atomic<uint64_t> g_next_control{0};
std::wstring g_control_file;

AgeTable<16384, 64> g_ages;  // 256 KiB, constant-initialised

// since 0.2.0-dev.31.33 (kiln#116): the server world's creations, looked at in its next Pre (sampled: kLookBudget a Pre)
constexpr size_t kMadeRing = 8192;
constexpr uint32_t kLookBudget = 32;           // creations looked at per Pre at most (kiln.spawn reads, 3 GetComponent)
constexpr uint32_t kScanChecks = 8192;         // instances an orphan count looks at (one GetComponent each) at most
constexpr uint32_t kScanEveryMs = 60 * 1000;   // the per-minute orphan count
constexpr uint32_t kEarlyMs = 60 * 1000;       // "within a minute of the world's load or a teleport"
MadeRing<kMadeRing> g_made;                    // 160 KiB; writers: job threads (on_created), reader: the server world
MadeReader<kMadeRing> g_made_rd;
MakerSet<256> g_makers;                        // the server world's thread
InfoTable<8192, 32> g_info;                    // 384 KiB, the server world's thread
AgainList<kLookBudget> g_again;                // the second look: last Pre's owned instances (the server world's thread)
std::atomic<uint32_t> g_teleport_ms{kNever};   // the last teleport kiln.gameplay reported (server world, Post)
bool g_gameplay_looked = false;
void subscribe_teleports();

// the orphan cleanup (slice 3): off unless kiln.json says "orphanCleanup": true, and only with feature impact.end
using ScheduleEndFn = void(__fastcall*)(uintptr_t system, uint32_t impact_id);
ScheduleEndFn g_schedule_end = nullptr;
ImpactSettings g_settings;
bool g_cleanup = false;                       // on for the server world
Suspects<8192, 32> g_suspects;                // 160 KiB, the server world's thread
constexpr uint32_t kCleanupEveryMs = 10 * 1000;  // the server world's count with the cleanup on
constexpr uint32_t kEndsPerCount = 256;          // instances one count ends at most

// One orphan count of a world's pool (the counts by program and maker are World's).
struct Scan {
    uint32_t live = 0, checked = 0, owned = 0, ending = 0, replaced = 0, gone = 0, unchecked = 0, known = 0, early = 0;
    uint32_t ended = 0, refused = 0;  // the cleanup: put on the game's end list / the game did not take it
    bool ok = false;
};
struct World {
    uintptr_t world = 0, sys = 0;
    uint32_t session = 0;  // KilnWorldEvent.session of the world this state is for (0: no start seen)
    bool announced = false, layout_bad = false, oldest_done = false;
    Thresholds th;
    uint64_t next_ms = 0;
    uint32_t dump_seen = 0;
    // since 0.2.0-dev.31.33
    uint32_t start_ms = 0, next_scan_ms = 0, next_log_ms = 0;
    uint32_t last_orphans = 0, count_gen = 0;  // count_gen: the Suspects generation of the world's counts
    uint32_t ended = 0, refused = 0;           // the cleanup's ends since the last line
    PairCounts<256> ended_by;                  // and by (program, maker)
    bool counted = false;                      // an orphan count was logged this session
    uint64_t looked = 0, unsampled = 0, ended_unseen = 0;  // the server world's creations since the last count
    uint32_t first[4] = {};                    // their Fate at the first look, since the last count
    uint32_t unmarked = 0;                     // owned at the first look, but no ImpactInitialized on the entity yet
    uint32_t second[4] = {}, second_ended = 0, reinit_unmarked = 0;  // the second look, one step later
    PairCounts<256> reinit_by, vanished_by;    // replaced / gone at the second look, by (program, maker)
    PairCounts<1024> orphans, early;           // the last count's orphans by (program, maker); those made early
};
World g_world[KILN_WORLD_KINDS];
std::atomic<uint32_t> g_session[KILN_WORLD_KINDS] = {};  // each kind's last KilnWorldEvent.session at its start

ProgramCounts<2048> g_counts;  // tick-thread work areas (one dump at a time: see g_dump_busy)
OldestK<20> g_oldest;
std::atomic<bool> g_dump_busy{false};

void logv(int level, const char* fmt, va_list ap) {
    char buf[4096];  // an orphan count's line with five makers runs past 1,400 (review of kiln#116)
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    if (n < 0) return;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(std::min(n, static_cast<int>(sizeof buf) - 1))});
}
void logi(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv(KILN_LOG_INFO, fmt, ap);
    va_end(ap);
}
void logw(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv(KILN_LOG_WARN, fmt, ap);
    va_end(ap);
}

const char* kind_name(uint32_t kind) { return kind == KILN_WORLD_SERVER ? "server" : kind == KILN_WORLD_CLIENT ? "client" : "prediction"; }
uint32_t index_of(uint32_t kind) { return kind == KILN_WORLD_SERVER ? 1 : 2; }
uint32_t now_ms() { return static_cast<uint32_t>(GetTickCount64()); }

void fault(const char* what) {
    if (g_faulted.exchange(true)) return;
    g_on.store(false);
    logw("kiln.abilities: impact pool watch: reading %s faulted; the watch is off until the game restarts (the game is "
         "not affected)", what);
}

template <class T>
bool rd(uintptr_t p, T* out) {
    return p && read_bytes(reinterpret_cast<const void*>(p), out, sizeof(T));
}

bool read_pool(uintptr_t sys, Reading* r) {
    uintptr_t alloc = 0;
    uint64_t up[2] = {};
    if (!rd(sys, &alloc) || !alloc || !read_bytes(reinterpret_cast<const void*>(alloc + c_used), up, sizeof up) ||
        !rd(alloc + c_cap, &r->capacity) || !rd(sys + c_pool + c_live, &r->live) || !rd(sys + c_pool + c_peak, &r->live_peak))
        return false;
    r->used = up[0];
    r->peak = up[1];  // 8 bytes after "used": the reporter's stats copy (16-byte moves) and its Peak
    return true;
}

// Calls fn(slot) for every live slot of the instance pool, as the game's own report walks it. False on a fault.
template <class Fn>
bool walk(uintptr_t sys, Fn&& fn, uint64_t* visited) {
    uintptr_t blocks = 0;
    uint64_t count = 0;
    *visited = 0;
    if (!rd(sys + c_blocks, &blocks) || !rd(sys + c_block_count, &count)) return false;
    if (!blocks) return true;
    count = std::min<uint64_t>(count, kMaxBlocks);
    for (uint64_t b = 0; b < count; ++b) {
        const uintptr_t block = blocks + b * kBlockStride;
        uint64_t live = 0, cap = 0;
        uintptr_t base = 0;
        if (!rd(block + c_block_live, &live) || !rd(block + c_block_cap, &cap) || !rd(block + c_block_slots, &base)) return false;
        if (!live || !base) continue;
        cap = std::min<uint64_t>(cap, kMaxSlotsPerBlock);
        for (uint64_t s = 0; s < cap; ++s) {
            const uintptr_t slot = base + s * kSlotSize;
            uint32_t hdr = 0;
            if (!rd(slot, &hdr)) return false;
            if (hdr >> 31) continue;  // free
            fn(slot);
            if (++*visited >= kMaxVisits) return true;
        }
    }
    return true;
}

std::string guid_of(uintptr_t sys, uint32_t program) {
    uintptr_t reg = 0;
    uint8_t b[16];
    const uint8_t* p = rd(sys + E.system_registry, &reg) ? get_program(reg, program) : nullptr;
    char s[48];
    if (!p || !read_bytes(p + 4, b, 16)) {
        std::snprintf(s, sizeof s, "program 0x%08x", program);
        return s;
    }
    std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[3], b[2], b[1],
                  b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return s;
}

std::string label_of(const std::string& guid, uint32_t program) {
    if (guid == "0c3a7176-9336-47a3-ae98-d9433ac5ffbb") return " (the game's generic melee hit: weapons, tools, most enemies)";
    bool known = false;
    const bool vanilla = g_is_vanilla && g_is_vanilla(program, &known);
    return known && !vanilla ? " (not in the game's list: a mod's program)" : "";
}

int64_t ecs_now(uintptr_t world) {
    if (!world || c_world_storage < 0 || c_storage_clock < 0 || c_storage_period < 0) return 0;
    const uintptr_t s = world + static_cast<uintptr_t>(c_world_storage);
    int64_t period = 0;
    uint32_t tick = 0;
    if (!rd(s + c_storage_period, &period) || !rd(s + c_storage_clock, &tick)) return 0;
    return period * static_cast<int64_t>(tick);
}

// <game>/kiln/kiln.json's text ("" when it cannot be read).
std::string read_kiln_json() {
    char b[1024];
    size_t n = 0;
    if (g_api->path(KILN_PATH_KILN, b, sizeof b, &n) != KILN_OK || !n || n >= sizeof b) return {};
    try {
        const HANDLE h = CreateFileW((std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(b), n)) / L"kiln.json").c_str(),
                                     GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return {};
        std::string text;
        char buf[4096];
        DWORD got = 0;
        while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got && text.size() < (1u << 20)) text.append(buf, got);
        CloseHandle(h);
        return text;
    } catch (...) {
        return {};
    }
}

const KilnSpawnApi* spawn() {
    if (!g_spawn_looked) {
        g_spawn_looked = true;
        g_spawn = static_cast<const KilnSpawnApi*>(g_api->service(KilnStr{KILN_SPAWN_SERVICE, sizeof KILN_SPAWN_SERVICE - 1}, 1));
    }
    return g_spawn;
}

// "50123 (exists, Enemy_Vukah_Brawler)" on the server world; client world entities: the id.
std::string entity_text(uint32_t kind, uint32_t entity) {
    char b[200];
    if (!entity) return "none";
    const KilnSpawnApi* sp = kind == KILN_WORLD_SERVER ? spawn() : nullptr;
    if (!sp) {
        std::snprintf(b, sizeof b, "%u", entity);
        return b;
    }
    KilnEntitySnapshot snap{};
    snap.size = sizeof snap;
    if (sp->entity_info(entity, &snap) != KILN_OK) {
        std::snprintf(b, sizeof b, "%u (gone)", entity);
        return b;
    }
    KilnTemplateInfo t{};
    t.size = sizeof t;
    const bool named = snap.has_template && sp->template_get(&snap.template_guid, &t) == KILN_OK && t.name[0];
    std::snprintf(b, sizeof b, "%u (exists%s%s)", entity, named ? ", " : ", no template", named ? t.name : "");
    return b;
}

// ---- since 0.2.0-dev.31.33 (kiln#116): makers and orphans ----
bool zero16(const uint8_t* g) {
    for (int i = 0; i < 16; ++i)
        if (g[i]) return false;
    return true;
}
// A template's name ("Enemy_Vukah_Brawler"), else its GUID; "none" for an all-zero GUID.
std::string template_name(const uint8_t g[16]) {
    if (zero16(g)) return "none";
    KilnTemplateInfo t{};
    t.size = sizeof t;
    KilnGuid kg{};
    std::memcpy(kg.b, g, 16);
    if (const KilnSpawnApi* sp = spawn(); sp && sp->template_get(&kg, &t) == KILN_OK && t.name[0]) return t.name;
    char s[48];
    std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2], g[1], g[0], g[5],
                  g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return s;
}
// "made by <hit template> (root <root template>)", or why no maker is known.
std::string maker_text(uint16_t maker) {
    if (!maker) return "maker not recorded";
    return "made by " + template_name(g_makers.hit(maker)) + " (root " + template_name(g_makers.root(maker)) + ")";
}

// The template of an entity of the server world into g (all zero: none, or gone); its position into pos.
bool entity_template(uint32_t entity, uint8_t g[16], float pos[3]) {
    std::memset(g, 0, 16);
    const KilnSpawnApi* sp = spawn();
    if (!entity || !sp) return false;
    KilnEntitySnapshot snap{};
    snap.size = sizeof snap;
    if (sp->entity_info(entity, &snap) != KILN_OK) return false;
    if (snap.has_template) std::memcpy(g, snap.template_guid.b, 16);
    if (pos) pos[0] = snap.position.x, pos[1] = snap.position.y, pos[2] = snap.position.z;
    return true;
}

// The Impact component of an entity: whether there is one and the instance it holds.
bool impact_of(uintptr_t world, uint32_t entity, uint32_t* impact_id) {
    uint64_t size = 0;
    const auto* c = static_cast<const uint8_t*>(component(world, kImpactComponent, entity, &size));
    *impact_id = 0;
    return c && size >= static_cast<uint64_t>(c_comp_instance) + 4 && read_bytes(c + c_comp_instance, impact_id, 4);
}

// The server world's Pre: the creations since the last one, kLookBudget of them looked at (an even sample beyond that).
void look_at_new(World& w) {
    // the second look: the instances the last Pre found owned by their entity, one step later
    uint32_t na = 0;
    const Again* again = g_again.swap(&na);
    for (uint32_t i = 0; i < na; ++i) {
        const Again& a = again[i];
        uint8_t* inst = instance(w.sys, a.id);
        uint8_t flags = 0;
        if (!inst || !read_bytes(inst + E.inst_flags, &flags, 1)) {
            ++w.second_ended;
            continue;
        }
        uint32_t iid = 0;
        const bool have = impact_of(w.world, a.entity, &iid);
        const Fate f = fate_of(flags, have, iid, a.id);
        ++w.second[static_cast<int>(f)];
        if (f == Fate::Replaced) {
            w.reinit_by.add(a.program, a.maker);
            w.reinit_unmarked += a.marked == 0;
        } else if (f == Fate::Gone) {
            w.vanished_by.add(a.program, a.maker);
        }
    }
    const uint64_t queued = g_made.head.load(std::memory_order_acquire) - g_made_rd.tail;
    Made m{};
    for (uint64_t i = 0; i < kMadeRing && g_made_rd.pop(g_made, &m); ++i) {
        if (!sample(i, queued, kLookBudget)) {
            ++w.unsampled;
            continue;
        }
        uint8_t* inst = instance(w.sys, m.id);
        uint8_t flags = 0;
        if (!inst || !read_bytes(inst + E.inst_flags, &flags, 1)) {
            ++w.ended_unseen;  // ended (and maybe its slot reused) before this Pre: nothing to record
            continue;
        }
        uint32_t iid = 0;
        const bool have = impact_of(w.world, m.entity, &iid);
        MadeInfo v;
        v.first = static_cast<uint8_t>(fate_of(flags, have, iid, m.id));
        uint8_t hit[16], root_t[16] = {};
        v.has_pos = entity_template(m.entity, hit, v.pos) ? 1 : 0;
        uint64_t size = 0;
        if (const auto* h = static_cast<const uint8_t*>(component(w.world, kImpactHierarchy, m.entity, &size)); h && size >= 8)
            read_bytes(h + 4, &v.root, 4);
        if (v.root && v.root != m.entity) entity_template(v.root, root_t, nullptr);
        v.maker = g_makers.intern(hit, root_t);
        v.after_load = since(m.ms, w.start_ms);
        v.after_teleport = since(m.ms, g_teleport_ms.load(std::memory_order_relaxed));
        g_info.put(key_of(1, m.id), m.id, v);
        ++w.looked;
        ++w.first[v.first & 3];
        if (static_cast<Fate>(v.first) == Fate::Owned) {
            const bool marked = component(w.world, kImpactInitialized, m.entity) != nullptr;
            w.unmarked += !marked;
            g_again.push(Again{m.id, m.entity, m.program, v.maker, static_cast<uint8_t>(marked)});
        }
    }
}

// impact/ScheduleEnd(system, id) under SEH; true when the instance is then on the game's end list (its flag says so).
bool schedule_end(uintptr_t system, uint32_t id, uint8_t* inst) {
    if (!g_schedule_end) return false;
    __try {
        g_schedule_end(system, id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    uint8_t flags = 0;
    return read_bytes(inst + E.inst_flags, &flags, 1) && (flags & kShutdownScheduled);
}
bool entity_exists(uint32_t entity) {
    const KilnSpawnApi* sp = spawn();
    KilnEntitySnapshot snap{};
    snap.size = sizeof snap;
    return !sp || sp->entity_info(entity, &snap) != KILN_ERR_NOT_FOUND;  // without kiln.spawn: assume it exists (end none)
}

// One orphan count of the world's pool into w.orphans / w.early and *out (every live instance, at most kScanChecks of
// them looked at). False on a fault (the watch is off then).
// With clean (the server world, kiln.json orphanCleanup), orphans whose impact entity has been gone for the configured
// time are put on the game's end list (at most kEndsPerCount a count).
bool count_orphans(uint32_t kind, World& w, Scan* out, bool clean = false) {
    static_assert(sizeof(World::count_gen) == 4, "the count's generation");
    *out = Scan{};
    w.orphans.clear();
    w.early.clear();
    if (c_comp_instance < 0) return false;
    uint64_t visited = 0;
    const bool server = kind == KILN_WORLD_SERVER;
    bool bad = false;
    const uint32_t now = now_ms(), gen = ++w.count_gen, after = g_settings.cleanup_after_s * 1000u;
    if (!walk(w.sys, [&](uintptr_t slot) {
            ++out->live;
            if (out->checked >= kScanChecks) return void(++out->unchecked);
            const uintptr_t inst = slot + static_cast<uintptr_t>(c_slot_program - E.inst_program);
            uint32_t id = 0, program = 0, entity = 0;
            uint8_t flags = 0;
            if (!rd(inst, &id) || !rd(inst + E.inst_program, &program) || !rd(inst + E.inst_entity, &entity) ||
                !rd(inst + E.inst_flags, &flags))
                return void(bad = true);
            ++out->checked;
            uint32_t iid = 0;
            const bool have = impact_of(w.world, entity, &iid);
            const Fate f = fate_of(flags, have, iid, id);
            if (f == Fate::Owned) return void(++out->owned);
            if (f == Fate::Ending) return void(++out->ending);
            ++(f == Fate::Gone ? out->gone : out->replaced);
            const MadeInfo* v = server ? g_info.get(key_of(1, id), id) : nullptr;
            const uint16_t maker = v ? v->maker : 0;
            if (clean && f == Fate::Gone) {
                const uint64_t key = key_of(1, id);
                const uint32_t for_ms = g_suspects.seen(key, id, now, gen);
                if (out->ended + out->refused < kEndsPerCount &&
                    cleanup_ends(f, flags, for_ms, after, [&] { return !entity_exists(entity); })) {
                    if (schedule_end(w.sys, id, reinterpret_cast<uint8_t*>(inst))) {
                        ++out->ended;
                        w.ended_by.add(program, maker);
                        g_suspects.forget(key);
                    } else {
                        ++out->refused;
                    }
                }
            }
            out->known += v != nullptr;
            w.orphans.add(program, maker);
            if (v && (v->after_load < kEarlyMs || v->after_teleport < kEarlyMs)) {
                w.early.add(program, maker);
                ++out->early;
            }
        }, &visited) || bad) {
        fault("the instance pool");
        return false;
    }
    if (clean) g_suspects.prune(gen);
    out->ok = true;
    return true;
}

// "843 x 0c3a7176-... (the game's generic melee hit: ...) made by X (root Y), 612 within a minute of a load or teleport;
// ..." for the top 5 (program, maker) pairs of the last count.
std::string orphan_list(const World& w) {
    PairTop top[5], early[64];
    const size_t n = w.orphans.top(top, 5), ne = w.early.top(early, 64);
    std::string list;
    for (size_t i = 0; i < n; ++i) {
        const std::string g = guid_of(w.sys, top[i].program);
        uint32_t e = 0;
        for (size_t k = 0; k < ne; ++k)
            if (early[k].program == top[i].program && early[k].maker == top[i].maker) e = early[k].count;
        char b[96];
        std::snprintf(b, sizeof b, "%s%u x ", i ? "; " : "", top[i].count);
        list += b + g + label_of(g, top[i].program) + " " + maker_text(top[i].maker);
        if (e) {
            std::snprintf(b, sizeof b, ", %u of them made within a minute of the world's load or a teleport", e);
            list += b;
        }
    }
    return n ? list : "none";
}

// The orphan count's line: at a warning (why = "75% warning") or once a minute while there are orphans (why = nullptr).
void log_orphans(uint32_t kind, const World& w, const Scan& c, const char* why) {
    const uint32_t orphans = c.gone + c.replaced;
    char head[400];
    if (why)
        std::snprintf(head, sizeof head, "kiln.abilities: impact pool (%s world, %s): %u of %u live impact instances are orphaned", kind_name(kind),
                      why, orphans, c.live);
    else
        std::snprintf(head, sizeof head, "kiln.abilities: impact pool (%s world): %u of %u live impact instances are orphaned (%+lld in the last "
                      "minute)", kind_name(kind), orphans, c.live,
                      static_cast<long long>(orphans) - static_cast<long long>(w.last_orphans));
    char body[600];
    std::snprintf(body, sizeof body, ": the game never ends these (%u with their impact entity gone, %u whose impact entity runs another "
                  "instance; %u more are on the game's end list)%s", c.gone, c.replaced, c.ending,
                  c.unchecked ? " (the count looked at the first 8192 instances only)" : "");
    std::string line = std::string(head) + body;
    if (orphans) {
        char k[160];
        std::snprintf(k, sizeof k, "; by program and maker (the maker is known for %u of them, %u made within a minute of the world's load "
                      "or a teleport): ", c.known, c.early);
        line += (kind == KILN_WORLD_SERVER ? std::string(k) : std::string("; by program: ")) + orphan_list(w);
    }
    if (orphans) logw("%s", line.c_str());
    else logi("%s", line.c_str());
    if (!why && kind == KILN_WORLD_SERVER && (w.looked || w.unsampled)) {
        const uint32_t gone = w.first[static_cast<int>(Fate::Gone)], replaced = w.first[static_cast<int>(Fate::Replaced)];
        const uint32_t again = w.second[0] + w.second[1] + w.second[2] + w.second[3];
        const uint32_t reinit = w.second[static_cast<int>(Fate::Replaced)], vanished = w.second[static_cast<int>(Fate::Gone)];
        (gone || replaced || reinit || vanished ? logw : logi)(
            "kiln.abilities: impact pool (server world): new instances since the last line: %llu looked at in the step after their "
            "creation (%llu more not sampled, %llu ended before Kiln looked); at that first look %u had their impact entity gone, %u "
            "had an impact entity that already ran another instance, and %u of the rest had no ImpactInitialized yet. One step "
            "later %u were looked at again (%u had ended): %u had an impact entity running another instance (the impact entity is "
            "running another instance, so this instance is orphaned; %u of them had had no ImpactInitialized), %u had their impact "
            "entity gone without being ended", static_cast<unsigned long long>(w.looked), static_cast<unsigned long long>(w.unsampled),
            static_cast<unsigned long long>(w.ended_unseen), gone, replaced, w.unmarked, again + w.second_ended, w.second_ended, reinit,
            w.reinit_unmarked, vanished);
        for (const auto* pc : {&w.reinit_by, &w.vanished_by}) {
            PairTop top[3];
            const size_t n = pc->top(top, 3);
            if (!n) continue;
            std::string list;
            char e[64];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(e, sizeof e, "%s%u x ", i ? "; " : "", top[i].count);
                list += e + guid_of(w.sys, top[i].program) + label_of(guid_of(w.sys, top[i].program), top[i].program) + " " +
                        maker_text(top[i].maker);
            }
            logw("kiln.abilities: impact pool (server world): %s one step after their creation: %s",
                 pc == &w.reinit_by ? "instances whose impact entity ran another instance" : "instances whose impact entity was gone",
                 list.c_str());
        }
    }
    if (!why && (w.ended || w.refused)) {
        PairTop top[3];
        const size_t n = w.ended_by.top(top, 3);
        std::string list;
        char e[64];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(e, sizeof e, "%s%u x ", i ? "; " : "", top[i].count);
            list += e + guid_of(w.sys, top[i].program) + " " + maker_text(top[i].maker);
        }
        logi("kiln.abilities: impact orphan cleanup (%s world): %u orphaned instances put on the game's end list since the last line "
             "(%s)%s", kind_name(kind), w.ended, n ? list.c_str() : "", w.refused ? "; some could not be put there (see the next line)" : "");
        if (w.refused)
            logw("kiln.abilities: impact orphan cleanup (%s world): %u orphaned instances could not be put on the game's end list (it did "
                 "not take them); they stay", kind_name(kind), w.refused);
    }
}

void log_instance(uint32_t kind, uintptr_t world, size_t n, uintptr_t slot, int64_t t, uint32_t now) {
    const uintptr_t inst = slot + static_cast<uintptr_t>(c_slot_program - E.inst_program);
    uint32_t id = 0, entity = 0;
    uint8_t flags = 0;
    if (!rd(inst, &id) || !rd(inst + E.inst_entity, &entity) || !rd(inst + E.inst_flags, &flags)) return fault("an impact instance");
    // since 0.2.0-dev.31.33: what the game can still do with it, and what made it (looked at in the step after its creation)
    std::string made;
    if (c_comp_instance >= 0) {
        uint32_t iid = 0;
        const bool have = impact_of(world, entity, &iid);
        made = std::string("; ") + fate_text(fate_of(flags, have, iid, id));
    }
    if (const MadeInfo* v = kind == KILN_WORLD_SERVER ? g_info.get(key_of(1, id), id) : nullptr) {
        char b[240];
        int k = std::snprintf(b, sizeof b, "; %s", maker_text(v->maker).c_str());
        if (k > 0 && v->has_pos && k < static_cast<int>(sizeof b))
            k += std::snprintf(b + k, sizeof b - k, " at (%.1f, %.1f, %.1f)", v->pos[0], v->pos[1], v->pos[2]);
        if (k > 0 && v->after_load != kNever && k < static_cast<int>(sizeof b))
            k += std::snprintf(b + k, sizeof b - k, ", %.1f s after the world's load", v->after_load / 1000.0);
        if (k > 0 && v->after_teleport != kNever && k < static_cast<int>(sizeof b))
            k += std::snprintf(b + k, sizeof b - k, ", %.1f s after a teleport", v->after_teleport / 1000.0);
        if (k > 0 && k < static_cast<int>(sizeof b))
            std::snprintf(b + k, sizeof b - k, "; at the first look: %s", fate_text(static_cast<Fate>(v->first & 3)));
        made += b;
    }
    char age[48] = "age unknown";
    if (t != kUnknownAge) std::snprintf(age, sizeof age, "age %.1f s", static_cast<double>(-t) / 1000.0);
    // LifeTime of the hit entity (the countdown that should have ended it) and ImpactHierarchy's root (the attacker)
    char life[160] = "no LifeTime";
    uint64_t size = 0;
    if (const auto* lt = static_cast<const uint8_t*>(component(world, kLifeTime, entity, &size)); lt && size >= 19) {
        int64_t v[2] = {};
        uint8_t f[3] = {};
        if (read_bytes(lt, v, sizeof v) && read_bytes(lt + 16, f, 3)) {
            const int64_t now_t = ecs_now(world);
            if (now_t)
                std::snprintf(life, sizeof life, "LifeTime %.2f s, ends in %.2f s (enforce %u, prevent %u, triggered %u)",
                              static_cast<double>(v[0]) / 1e9, static_cast<double>(v[1] - now_t) / 1e9, f[0], f[1], f[2]);
            else
                std::snprintf(life, sizeof life, "LifeTime %.2f s (enforce %u, prevent %u, triggered %u)", static_cast<double>(v[0]) / 1e9,
                              f[0], f[1], f[2]);
        }
    }
    uint32_t root = 0;
    if (const auto* h = static_cast<const uint8_t*>(component(world, kImpactHierarchy, entity, &size)); h && size >= 8)
        read_bytes(h + 4, &root, 4);
    logi("kiln.abilities: impact pool (%s world): [%zu] impact 0x%08x, %s; hit entity %s, %s; attacker/owner %s%s", kind_name(kind),
         n, id, age, entity_text(kind, entity).c_str(), life, entity_text(kind, root).c_str(), made.c_str());
    (void)now;
}

// The top programs by live instances (and, with oldest, up to 20 of the top program's oldest instances).
bool dump(uint32_t kind, World& w, const Reading& r, const char* why, bool oldest) {
    if (g_dump_busy.exchange(true)) return false;  // the other world's thread is dumping: next reading
    struct Release {
        ~Release() { g_dump_busy.store(false); }
    } release;
    g_counts.clear();
    uint64_t visited = 0;
    if (!walk(w.sys, [&](uintptr_t slot) {
            uint32_t program = 0;
            if (rd(slot + c_slot_program, &program)) g_counts.add(program);
        }, &visited)) {
        fault("the instance pool");
        return true;
    }
    Top top[5];
    const size_t n = g_counts.top(top, 5);
    std::string list;
    for (size_t i = 0; i < n; ++i) {
        const std::string g = guid_of(w.sys, top[i].id);
        char b[64];
        std::snprintf(b, sizeof b, "%s%u x ", i ? "; " : "", top[i].count);
        list += b + g + label_of(g, top[i].id);
    }
    logi("kiln.abilities: impact pool (%s world, %s): %.1f%% of %.0f MiB used, %llu live instances; top programs by live "
         "instances: %s (walked %llu instances, %zu programs%s)", kind_name(kind), why, used_pct(r),
         static_cast<double>(r.capacity) / (1024.0 * 1024.0), static_cast<unsigned long long>(r.live),
         n ? list.c_str() : "none", static_cast<unsigned long long>(visited), g_counts.distinct(),
         g_counts.overflow() ? ", more than the list holds" : "");
    if (Scan c; count_orphans(kind, w, &c)) log_orphans(kind, w, c, why);
    if (!oldest || !n) return true;
    g_oldest.clear();
    const uint32_t now = now_ms(), want = top[0].id, idx = index_of(kind);
    if (!walk(w.sys, [&](uintptr_t slot) {
            uint32_t program = 0, id = 0;
            if (!rd(slot + c_slot_program, &program) || program != want) return;
            int64_t t = kUnknownAge;
            if (rd(slot + static_cast<uintptr_t>(c_slot_program - E.inst_program), &id))
                if (const auto* e = g_ages.find(key_of(idx, id))) {
                    const uint64_t s = e->stamp.load(std::memory_order_acquire);
                    if (stamp_id(s) == id) t = -static_cast<int64_t>(age_ms(stamp_ms(s), now));
                }
            g_oldest.offer(slot, t);
        }, &visited)) {
        fault("the instance pool");
        return true;
    }
    logi("kiln.abilities: impact pool (%s world): the %zu oldest live instances of %s (%u live; creation times tracked for "
         "%zu instances, %llu not tracked because the table was full):", kind_name(kind), g_oldest.size(),
         guid_of(w.sys, want).c_str(), top[0].count, g_ages.used(), static_cast<unsigned long long>(g_ages.full()));
    for (size_t i = 0; i < g_oldest.size(); ++i) log_instance(kind, w.world, i + 1, static_cast<uintptr_t>(g_oldest.at(i).key), g_oldest.at(i).t, now);
    return true;
}

void check_control() {
    const uint64_t t = GetTickCount64();
    uint64_t due = g_next_control.load();
    if (t < due || !g_next_control.compare_exchange_strong(due, t + 2000)) return;  // one thread, every 2 s
    if (g_control_file.empty()) return;
    char buf[64] = {};
    DWORD got = 0;
    const HANDLE h = CreateFileW(g_control_file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Control c = Control::None;
    if (h != INVALID_HANDLE_VALUE) {
        if (ReadFile(h, buf, sizeof buf - 1, &got, nullptr)) c = parse_control(std::string_view(buf, got));
        CloseHandle(h);
    }
    if (c == Control::Dump) {
        DeleteFileW(g_control_file.c_str());
        g_dump_gen.fetch_add(1);
        logi("kiln.abilities: impact pool watch: dump requested (kiln/control/impacts)");
    }
    const bool off = c == Control::Off;
    if (off != g_ctl_off.load()) {
        g_ctl_off.store(off);
        logi(off ? "kiln.abilities: impact pool watch: off (kiln/control/impacts says off)"
                 : "kiln.abilities: impact pool watch: on again (kiln/control/impacts no longer says off)");
    }
    g_on.store(!off && !g_faulted.load());
}

void step(uint32_t kind) {
    if (g_faulted.load(std::memory_order_relaxed)) return;
    check_control();
    if (g_ctl_off.load(std::memory_order_relaxed)) return;
    World& w = g_world[kind];
    const uintptr_t world = g_api->world(kind);
    if (!world) return;
    // a new session of this world kind: by its session number, as a new world can sit at the old one's address (#108)
    const uint32_t session = g_session[kind].load(std::memory_order_relaxed);
    if (world != w.world || session != w.session) {
        const uint32_t idx = index_of(kind);
        g_sys[idx - 1].store(0);
        g_ages.clear_system(idx);
        w = World{};
        w.world = world;
        w.session = session;
        w.dump_seen = g_dump_gen.load();
        w.start_ms = now_ms();
        w.next_log_ms = w.start_ms + kScanEveryMs;
        w.next_scan_ms = w.start_ms + (kind == KILN_WORLD_SERVER && g_cleanup ? kCleanupEveryMs : kScanEveryMs);
        if (kind == KILN_WORLD_SERVER) {  // nothing of the last world's makers: its creations are skipped, not looked at
            g_made_rd.tail = g_made.head.load(std::memory_order_acquire);
            g_info.clear();
            g_makers.clear();
            g_again.clear();
            g_suspects.clear();
        }
    }
    if (w.layout_bad) return;
    const uint32_t now = now_ms();
    if (kind == KILN_WORLD_SERVER && w.sys && w.announced && c_comp_instance >= 0) {
        if (!g_gameplay_looked) subscribe_teleports();
        look_at_new(w);  // every Pre: a melee hit's entity lives a few steps
    }
    const bool dump_asked = w.dump_seen != g_dump_gen.load();
    if (!dump_asked && static_cast<int32_t>(now - static_cast<uint32_t>(w.next_ms)) < 0) return;
    w.next_ms = now + 500;
    if (!w.sys) {
        const char* n = "impact::ImpactSystem";
        w.sys = g_api->singleton(world, KilnStr{n, std::strlen(n)});
        if (!w.sys) return;
    }
    Reading r{};
    if (!read_pool(w.sys, &r)) return fault("the impact pool's counters");
    if (!w.announced) {
        w.announced = true;
        const Layout l = check_layout(r);
        if (l != Layout::Ok) {
            w.layout_bad = true;
            logw("kiln.abilities: impact pool watch off for the %s world: the pool's layout check failed (%s: used %llu, peak "
                 "%llu, capacity %llu, live %llu, peak live %llu); this game build may differ", kind_name(kind), layout_text(l),
                 static_cast<unsigned long long>(r.used), static_cast<unsigned long long>(r.peak),
                 static_cast<unsigned long long>(r.capacity), static_cast<unsigned long long>(r.live),
                 static_cast<unsigned long long>(r.live_peak));
            return;
        }
        g_sys[index_of(kind) - 1].store(w.sys);
        logi("kiln.abilities: impact pool watch on for the %s world: %.0f MiB, %.1f%% used (peak %.1f%%), %llu live impact "
             "instances (peak %llu); kiln.log warns at 50/75/90%%", kind_name(kind), static_cast<double>(r.capacity) / (1024.0 * 1024.0),
             used_pct(r), peak_pct(r), static_cast<unsigned long long>(r.live), static_cast<unsigned long long>(r.live_peak));
    }
    const double pct = used_pct(r);
    const uint32_t ev = w.th.step(pct);
    if (ev & (kWarn50 | kWarn75 | kWarn90)) {
        logw("kiln.abilities: the %s world's impact memory is %d%% full (%.1f%%: %.1f of %.0f MiB, peak %.1f%%; %llu live impact "
             "instances, peak %llu). When it is full the game drops new hits and attacks (\"could not allocate impact\" in its "
             "log), the world slows down and the game can crash", kind_name(kind), highest(ev), pct,
             static_cast<double>(r.used) / (1024.0 * 1024.0), static_cast<double>(r.capacity) / (1024.0 * 1024.0), peak_pct(r),
             static_cast<unsigned long long>(r.live), static_cast<unsigned long long>(r.live_peak));
        const bool oldest = (ev & (kWarn75 | kWarn90)) && !w.oldest_done;
        char why[32];
        std::snprintf(why, sizeof why, "%d%% warning", highest(ev));
        if (dump(kind, w, r, why, oldest) && oldest) w.oldest_done = true;
    }
    if (ev & kRecovered)
        logi("kiln.abilities: the %s world's impact memory is back under 40%% (%.1f%%; %llu live impact instances)", kind_name(kind),
             pct, static_cast<unsigned long long>(r.live));
    if (dump_asked && !g_faulted.load()) {
        const uint32_t gen = g_dump_gen.load();
        if (dump(kind, w, r, "requested", true)) w.dump_seen = gen;
    }
    // since 0.2.0-dev.31.33: the orphan count, once a minute (every 10 s on the server world with the cleanup on); a line
    // once a minute while there are orphans (and one when they are gone), with what the cleanup ended
    if (c_comp_instance >= 0 && !g_faulted.load() && static_cast<int32_t>(now - w.next_scan_ms) >= 0) {
        const bool clean = kind == KILN_WORLD_SERVER && g_cleanup;
        w.next_scan_ms = now + (clean ? kCleanupEveryMs : kScanEveryMs);
        Scan c;
        if (count_orphans(kind, w, &c, clean)) {
            w.ended += c.ended;
            w.refused += c.refused;
            if (static_cast<int32_t>(now - w.next_log_ms) >= 0) {
                w.next_log_ms = now + kScanEveryMs;
                const uint32_t orphans = c.gone + c.replaced;
                if (orphans || w.ended || w.refused || (w.counted && w.last_orphans)) {
                    log_orphans(kind, w, c, nullptr);
                    w.counted = true;
                }
                w.last_orphans = orphans;
                w.looked = w.unsampled = w.ended_unseen = 0;
                w.ended = w.refused = 0;
                w.ended_by.clear();
                std::fill(std::begin(w.first), std::end(w.first), 0u);
                std::fill(std::begin(w.second), std::end(w.second), 0u);
                w.unmarked = w.second_ended = w.reinit_unmarked = 0;
                w.reinit_by.clear();
                w.vanished_by.clear();
            }
        }
    }
}

uint32_t KILN_CALL on_gameplay(KilnGameplayEvent* ev, void*) {
    if (ev && ev->kind == KILN_GAMEPLAY_TELEPORTED) g_teleport_ms.store(now_ms(), std::memory_order_relaxed);
    return KILN_GAMEPLAY_KEEP;
}
// Once, from the server world's first Pre with the watch on: "after a teleport" in the makers needs kiln.gameplay.
void subscribe_teleports() {
    g_gameplay_looked = true;
    const auto* gp = static_cast<const KilnGameplayApi*>(g_api->service(KilnStr{KILN_GAMEPLAY_SERVICE, sizeof KILN_GAMEPLAY_SERVICE - 1}, 1));
    KilnHandle h = 0;
    if (!gp || !gp->subscribe || gp->subscribe(g_owner, 1u << KILN_GAMEPLAY_TELEPORTED, &on_gameplay, nullptr, &h) != KILN_OK)
        logi("kiln.abilities: impact pool watch: kiln.gameplay is not there; the makers of new instances leave out the time since a teleport");
}

void KILN_CALL on_pre(const KilnTickInfo* tick, void*) { step(tick && tick->size >= 8 ? tick->world_kind : KILN_WORLD_SERVER); }

int64_t cst(const char* name) {
    int64_t v = -1;
    return g_api->constant(KilnStr{name, std::strlen(name)}, &v) == KILN_OK ? v : -1;
}

// World starts (on that world's thread, before its first Pre): the session step() keys its per-world state by.
void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (ev && ev->event == KILN_WORLD_STARTED && ev->kind < KILN_WORLD_KINDS)
        g_session[ev->kind].store(ev->session, std::memory_order_relaxed);
}

}  // namespace

void init(const KilnApi* api, KilnOwner owner, VanillaFn is_vanilla) {
    g_api = api;
    g_owner = owner;
    g_is_vanilla = is_vanilla;
    if (!api->feature(KilnStr{"impact.pool", 11}) || !E.get_component) {
        logi("kiln.abilities: impact pool watch unavailable on this build (sigdb feature impact.pool)");
        return;
    }
    c_used = cst("impact/alloc.used");
    c_cap = cst("impact/alloc.capacity");
    c_pool = cst("impact/sys.pool");
    c_blocks = cst("impact/sys.blocks");
    c_block_count = cst("impact/sys.block_count");
    c_pool_blocks = cst("impact/pool.blocks");
    c_live = cst("impact/pool.live");
    c_peak = cst("impact/pool.peak");
    c_block_slots = cst("impact/block.slots");
    c_block_cap = cst("impact/block.capacity");
    c_block_live = cst("impact/block.live");
    c_slot_program = cst("impact/slot.program");
    c_world_storage = cst("world.storage");
    c_storage_clock = cst("storage.clock");
    c_storage_period = cst("storage.clock_period");
    // since 0.2.0-dev.31.33 (kiln#116): the game's end path (feature impact.end): without it no makers and no orphan counts
    if (api->feature(KilnStr{"impact.end", 10})) c_comp_instance = cst("impact/comp.instance");
    if (c_comp_instance != 0x14 && c_comp_instance >= 0) c_comp_instance = -1;  // keen::ecs::Impact.impactId on every build seen
    g_settings = impact_settings(read_kiln_json());
    if (!g_settings.note.empty()) logw("kiln.abilities: kiln.json: %s", g_settings.note.c_str());
    if (g_settings.orphan_cleanup) {
        uintptr_t a = 0;
        const char* n = "impact/ScheduleEnd";
        if (c_comp_instance >= 0 && api->symbol(KilnStr{n, std::strlen(n)}, &a) == KILN_OK && a) {
            g_schedule_end = reinterpret_cast<ScheduleEndFn>(a);
            g_cleanup = true;
            logi("kiln.abilities: impact orphan cleanup on (kiln.json impacts.orphanCleanup): on the server world, an impact instance "
                 "whose impact entity has been gone for %u s is put on the game's own end list (checked every 10 s)",
                 g_settings.cleanup_after_s);
        } else {
            logw("kiln.abilities: impact orphan cleanup: kiln.json switches it on, but this game build lacks the game's end path "
                 "(sigdb feature impact.end); it stays off");
        }
    }
    // the walk's two sources must agree: the report's blocks/count (ImpactSystem-relative) and PoolAlloc's (pool-relative)
    if (c_used < 0 || c_cap < 0 || c_pool <= 0 || c_live < 0 || c_peak < 0 || c_blocks != c_pool + c_pool_blocks ||
        c_block_count != c_blocks + 8 || c_block_slots < 0 || c_block_cap < 0 || c_block_live < 0 ||
        c_slot_program != E.inst_program + 8) {
        logw("kiln.abilities: impact pool watch off: its sigdb offsets disagree (pool 0x%llx, blocks 0x%llx/0x%llx, slot "
             "program 0x%llx)", static_cast<unsigned long long>(c_pool), static_cast<unsigned long long>(c_blocks),
             static_cast<unsigned long long>(c_pool_blocks), static_cast<unsigned long long>(c_slot_program));
        return;
    }
    char path[1024];
    size_t n = 0;
    if (api->path(KILN_PATH_CONTROL, path, sizeof path, &n) == KILN_OK && n < sizeof path)
        g_control_file = (std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path), n)) / L"impacts").wstring();
    KilnHandle h = 0;
    api->subscribe_world(owner, &on_world, nullptr, &h);
    api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &h);
    if (api->size >= offsetof(KilnApi, subscribe_world_tick) + sizeof(void*) && api->subscribe_world_tick)
        api->subscribe_world_tick(owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_pre, nullptr, &h);
    g_on.store(true);
}

void on_created(uintptr_t system, uint32_t id, uint32_t program, uint32_t entity) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const uint32_t idx = system == g_sys[0].load(std::memory_order_relaxed) ? 1 : system == g_sys[1].load(std::memory_order_relaxed) ? 2 : 0;
    if (!idx) return;
    const uint32_t ms = now_ms();
    g_ages.insert_id(key_of(idx, id), id, ms);
    if (idx == 1) g_made.push(id, program, entity, ms);  // the server world: who made it, looked at in its next Pre
}

}  // namespace kab::iw
