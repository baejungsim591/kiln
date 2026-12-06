// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.hostility, from 31.33: Before attachments on the game's faction natives, behaviour hooks D7; the hostile pairs are Kiln.PlayerHostility's own values, not game data a mod writes)
// kiln.combat.hostility (mod API 0.2.30): player-vs-player hits for declared hostile groups, through Before attachments
// on the impact natives that pick an attack's targets by faction. Contract: native/core/abi/services/
// kiln_combat_hostility.h; the decisions: hostility_core.h; the game's sites: sigdb/symbols/server.d/combat-pvp.json;
// evidence: docs/re/admin-protect.md section 1.
//
// The game's helpers below are called only from inside a wrapped native's own call, on the thread and with the NativeCtx
// the game gave that call, exactly as the native itself calls them; kiln.abilities' thunk guard runs the game's native
// if anything here faults before it ran.
#ifdef _WIN32
#include <windows.h>
#endif

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "hostility_core.h"
#include "../owner_retire.h"
#include "kiln_api.h"
#include "services/kiln_abilities.h"
#include "services/kiln_combat_hostility.h"
#include "services/kiln_players.h"

namespace kc::hostility {
void boot(const KilnApi* api, KilnOwner owner);
void on_ready();
}  // namespace kc::hostility

namespace {
using namespace kc::hostility;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnAbilitiesApi* g_ab = nullptr;
const KilnPlayersApi* g_players = nullptr;

void logf(int32_t level, const char* fmt, ...) {
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}
#define LOGW(...) logf(KILN_LOG_WARN, "hostility: " __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, "hostility: " __VA_ARGS__)

constexpr uint32_t kHash[NativeCount] = {0x79b5a97bu, 0xac31b17du, 0xd6bb2b78u, 0xf56c44f1u, 0x695e7565u};
constexpr const char* kName[NativeCount] = {"isEnemy", "isFriend", "filterFriends", "filterFaction", "hasFaction"};

// ---- the game's helpers (combat-pvp.json) ----
using IterSelfFn = uint32_t*(__fastcall*)(void* iter, uint32_t* out);
using FactionOfFn = uint8_t(__fastcall*)(void* ctx, uint32_t entity);
using LeafFn = bool(__fastcall*)(uint8_t a, uint8_t b);
using ListCountFn = uint32_t(__fastcall*)(void* store, uint32_t impact, uint64_t list);
using ListElementFn = uint32_t(__fastcall*)(void* ctx, uint64_t list, uint32_t index, uint32_t self);
using ListRemoveFn = void(__fastcall*)(void* store, uint32_t impact, uint64_t list, uint32_t index);
using StorageFn = void*(__fastcall*)(void* x);
struct ReadOut {
    void* component;
    uint64_t extra;
};
using ReadFn = ReadOut*(__fastcall*)(ReadOut* out, void* storage, void* accessor, uint32_t entity);

struct Fns {
    IterSelfFn iter_self = nullptr;
    FactionOfFn faction_of = nullptr;
    LeafFn is_enemy = nullptr, is_friend = nullptr;
    ListCountFn count = nullptr;
    ListElementFn element = nullptr;
    ListRemoveFn remove = nullptr;
    StorageFn storage = nullptr;
    ReadFn read = nullptr;
    int64_t list_store = 0x110, ctx_impact = 0x40, acc_hierarchy = 0x168, root_field = 4;
    int64_t var_offset = -1;  // ImpactVariable.offsetInBytes (sigdb combat/pvp.var_offset, since 0.2.0-dev.32.16)
};
Fns F;
constexpr int64_t kCtxIter = 0x30;  // NativeCtx.iter_ctx: pinned by the combat-pvp patterns (mov rcx, [r8 + 0x30])

bool g_natives = false, g_masks = false;
uint16_t g_enemy_mask = kExpectedEnemyMask;
std::string g_reason;

// One call's view of the game: the NativeCtx the game passed and the iterator in it.
struct Game {
    uint8_t* ctx;
    const KilnNativeCall* call;
    uint8_t* iter() const { return *reinterpret_cast<uint8_t**>(ctx + kCtxIter); }
    uint32_t self() {
        uint32_t e = 0;
        uint32_t* p = F.iter_self(*reinterpret_cast<void**>(iter()), &e);
        return p ? *p : 0;
    }
    uint32_t program() const { return call->program_id; }
    uint32_t site() const { return call->site; }
    uint32_t root(uint32_t e) {
        void* acc = *reinterpret_cast<void**>(iter() + F.acc_hierarchy);
        if (!acc) return 0;
        void* storage = F.storage(**reinterpret_cast<void***>(iter()));
        ReadOut out{};
        ReadOut* r = F.read(&out, storage, acc, e);
        if (!r || !r->component) return 0;
        uint32_t root = 0;
        std::memcpy(&root, static_cast<uint8_t*>(r->component) + F.root_field, 4);
        return root;
    }
    uint8_t faction(uint32_t e) { return F.faction_of(ctx, e); }
    bool is_enemy_faction(uint8_t a, uint8_t b) { return F.is_enemy(a, b); }
    bool is_friend_faction(uint8_t a, uint8_t b) { return F.is_friend(a, b); }
    void* store() const { return *reinterpret_cast<void**>(iter() + F.list_store); }
    uint32_t impact() const {
        uint32_t id = 0;
        std::memcpy(&id, ctx + F.ctx_impact, 4);
        return id;
    }
    uint32_t list_count(uint64_t l) { return F.count(store(), impact(), l); }
    uint32_t list_element(uint64_t l, uint32_t i, uint32_t self) { return F.element(ctx, l, i, self); }
    void list_remove(uint64_t l, uint32_t i) { F.remove(store(), impact(), l, i); }
};

// ---- state ----
Registry g_reg;                         // tick thread
// The snapshot the attachments read inside the step (no lock), any-thread readers under its lock, the retired ones
// freed in Post (hostility_core.h). The handles and g_attached (written by the tick thread) are read by status under
// the same lock.
SnapStore& g_snaps = *new SnapStore;  // never destroyed: an impact thread may still look at it while the process ends
Census g_census;
std::atomic<uint64_t> g_calls{0}, g_hits{0};
KilnHandle g_attach[NativeCount] = {};
bool g_attached = false;
bool g_detach_retry = false;            // tick thread: a detach kiln.abilities refused is tried again in Post
std::mutex g_status_mu;                 // the reason text: status() from any thread

bool tick_ok() { return !g_api->on_tick_thread || g_api->on_tick_thread(); }

// Lab switch <data>/kiln.combat/hostility-census (as kiln.combat's watch-all): the census runs from the start and its
// rows go to kiln.log every 300 steps while they change, and when the attachments go (docs/re/admin-protect.md 1.2).
bool g_census_lab = false;
uint64_t g_posts = 0, g_census_logged = ~0ull;

void log_census(const char* when) {
    const auto rows = g_census.rows();
    uint64_t calls = 0;
    for (const auto& r : rows) calls += r.calls;
    if (calls == g_census_logged) return;
    g_census_logged = calls;
    LOGI("census (%s): %zu row(s); attachment calls %llu, answers changed %llu", when, rows.size(),
         static_cast<unsigned long long>(g_calls.load()), static_cast<unsigned long long>(g_hits.load()));
    for (const auto& r : rows)
        LOGI("census %s program 0x%08x site 0x%08x: %u call(s), %u with a player among the tested entities",
             kName[r.native < NativeCount ? r.native : 0], r.program, r.site, r.calls, r.players);
}

void KILN_CALL on_call(KilnNativeCall* c, void* user) {
    const auto native = static_cast<Native>(reinterpret_cast<uintptr_t>(user));
    g_calls.fetch_add(1, std::memory_order_relaxed);
    const Snap* s = g_snaps.step_view();  // inside the step: nothing is freed until Post
    if (!s->any() || !c || !c->engine[2]) return;
    Game g{static_cast<uint8_t*>(c->engine[2]), c};
    const Vars v{c->args, c->argc, static_cast<const uint8_t*>(c->layout), c->layout_count, c->data, c->data_size, F.var_offset};
    Census* census = g_census.on() ? &g_census : nullptr;
    Answer a;
    switch (native) {
        case IsEnemy:
        case IsFriend: a = decide_pair(*s, v, g, native, census); break;
        case FilterFriends: a = decide_filter_friends(*s, v, g, census); break;
        case FilterFaction: a = decide_filter_faction(*s, v, g, g_enemy_mask, census); break;
        case HasFaction: a = decide_has_faction(*s, v, g, g_enemy_mask, census); break;
        default: return;
    }
    if (!a.decided) return;  // the game's native runs
    c->out_error = a.error;
    c->out_value = a.value;
    if (a.hit) g_hits.fetch_add(1, std::memory_order_relaxed);
}

void attach_all() {
    if (g_attached || !g_ab || !g_natives) return;
    if (g_ab->header.size < offsetof(KilnAbilitiesApi, native_detach) + sizeof(void*) || !g_ab->native_attach) return;
    KilnHandle got[NativeCount] = {};
    for (uint32_t i = 0; i < NativeCount; ++i) {
        if (g_attach[i] || (i >= FilterFaction && !g_masks)) continue;  // one a failed detach left stays in
        uint32_t refusal = 0;
        // Before, high priority: a hostile pair is answered before any mod's Before on these natives
        const KilnResult rc = g_ab->native_attach(g_owner, kHash[i], nullptr, KILN_NATIVE_BEFORE, 1000, &on_call,
                                                  reinterpret_cast<void*>(static_cast<uintptr_t>(i)), &got[i], &refusal);
        if (rc != KILN_OK) {
            got[i] = 0;
            LOGW("%s: kiln.abilities refused the attachment (%d, refusal %u)", kName[i], rc, refusal);
        }
    }
    {
        std::lock_guard lock(g_snaps.lock());
        for (uint32_t i = 0; i < NativeCount; ++i)
            if (got[i]) g_attach[i] = got[i];
        g_attached = true;
    }
    LOGI("attached to isEnemy, isFriend, filterFriends%s: a hostile pair is declared", g_masks ? ", filterFaction, hasFaction" : "");
}

void detach_all() {
    if (!g_attached) return;
    if (g_census_lab) log_census("detach");
    KilnHandle left[NativeCount] = {};
    bool any_left = false;
    for (uint32_t i = 0; i < NativeCount; ++i) {
        const KilnHandle h = g_attach[i];
        if (!h) continue;
        const KilnResult rc = g_ab->native_detach(h);
        if (rc != KILN_OK && rc != KILN_ERR_NOT_FOUND) {  // kept, and tried again in the next Post
            left[i] = h;
            any_left = true;
            static bool said = false;
            if (!said) LOGW("%s: kiln.abilities did not detach (%d); it answers from an empty table until it does", kName[i], rc);
            said = true;
        }
    }
    {
        std::lock_guard lock(g_snaps.lock());
        for (uint32_t i = 0; i < NativeCount; ++i) g_attach[i] = left[i];
        g_attached = any_left;
    }
    g_detach_retry = any_left;
    if (!any_left) LOGI("detached: no hostile pair is declared");
}

void publish() {
    g_snaps.publish(g_reg.build());
    if (g_snaps.step_view()->any()) attach_all();
    else detach_all();
}

void KILN_CALL on_post(const KilnTickInfo*, void*) {
    g_snaps.reclaim();  // an any-thread reader may hold one of them: freed under its lock
    if (g_detach_retry && !g_snaps.step_view()->any()) detach_all();  // a detach a change could not do
    if (g_census_lab && ++g_posts % 300 == 0) log_census("every 300 steps");
}

// The server world goes (a hosted game ends; on the world's own thread, its jobs drained): its player entities mean
// nothing in the next world, so every owner's groups go (its pairs stay), and the attachments with them.
void KILN_CALL on_world(const KilnWorldEvent* e, void*) {
    if (!e || e->kind != KILN_WORLD_SERVER || e->event != KILN_WORLD_STOPPING) return;
    if (g_reg.clear_groups()) {
        LOGI("the server world stops: every player's groups are cleared");
        publish();
    }
}

void KILN_CALL on_player(const KilnPlayerEvent* e, void*) {
    if (!e || !is_player(e->player.entity)) return;
    // a player's groups end when they leave; a join clears whatever an earlier holder of the entity left
    if (g_reg.clear_player(e->player.entity)) {
        LOGI("player entity %u %s: its groups are cleared", e->player.entity, e->kind == KILN_PLAYER_LEFT ? "left" : "joined");
        publish();
    }
}

// ---- the table ----
// A call that changes nothing publishes nothing (a mod may re-apply its groups every few steps).
KilnResult KILN_CALL t_set_group(KilnOwner owner, KilnEntity player, uint32_t group) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retiring)
    if (!is_player(player) || group > kMaxGroup) return KILN_ERR_INVALID_ARGUMENT;
    if (g_reg.group_of(owner, player) == group) return KILN_OK;
    if (g_reg.set_group(owner, player, group) != Registry::Ok) return KILN_ERR_INVALID_ARGUMENT;
    publish();
    return KILN_OK;
}
KilnResult KILN_CALL t_set_hostile(KilnOwner owner, uint32_t a, uint32_t b, bool hostile) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retiring)
    if (a < 1 || a > kMaxGroup || b < 1 || b > kMaxGroup) return KILN_ERR_INVALID_ARGUMENT;
    if (g_reg.has_pair(owner, a, b) == hostile) return KILN_OK;
    if (g_reg.set_hostile(owner, a, b, hostile) != Registry::Ok) return KILN_ERR_INVALID_ARGUMENT;
    publish();
    return KILN_OK;
}
KilnResult KILN_CALL t_clear_owner(KilnOwner owner) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    if (g_reg.clear_owner(owner)) publish();
    return KILN_OK;
}
// bugs-1206 (services/owner_retire.h): a revoked owner's groups and pairs go as on clear_owner, on the tick thread
void owner_retired(KilnOwner owner) { t_clear_owner(owner); }
void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    kiln::retire::on_tick<&owner_retired>(g_api, g_owner, owner);
}
bool KILN_CALL t_is_hostile(KilnEntity a, KilnEntity b) {
    if (!is_player(a) || !is_player(b)) return false;
    return g_snaps.read([a, b](const Snap& sn) { return sn.hostile(a, b); });
}
uint32_t KILN_CALL t_group_of(KilnOwner owner, KilnEntity player) { return tick_ok() ? g_reg.group_of(owner, player) : 0; }

KilnResult KILN_CALL t_status(KilnHostilityStatus* out) {
    if (!out || out->size < offsetof(KilnHostilityStatus, reason)) return KILN_ERR_INVALID_ARGUMENT;
    KilnHostilityStatus s{};
    s.size = sizeof s;
    s.natives = g_natives;
    s.masks = g_masks;
    s.area_queries = 0;
    KilnHandle handles[NativeCount] = {};
    {
        std::lock_guard lock(g_snaps.lock());
        s.attached = g_attached;
        std::memcpy(handles, g_attach, sizeof handles);
        const Snap* sn = g_snaps.step_view();  // the lock is held: Post cannot free it now
        s.hostile_pairs = sn->pairs;
        s.grouped = sn->grouped;
        s.owners = sn->owner_count;
    }
    s.hits_made = g_hits.load(std::memory_order_relaxed);
    s.calls = g_calls.load(std::memory_order_relaxed);
    // any thread; a handle detached since answers GONE
    if (g_ab && g_ab->header.size >= offsetof(KilnAbilitiesApi, native_attach_state) + sizeof(void*) && g_ab->native_attach_state)
        for (uint32_t i = 0; i < NativeCount; ++i)
            if (handles[i]) g_ab->native_attach_state(handles[i], &s.attach_state[i]);
    s.enemy_mask = g_enemy_mask;
    {
        std::lock_guard lock(g_status_mu);
        std::snprintf(s.reason, sizeof s.reason, "%s", g_reason.c_str());
    }
    const uint32_t want = out->size;
    std::memcpy(out, &s, want < sizeof s ? want : sizeof s);
    out->size = want < sizeof s ? want : static_cast<uint32_t>(sizeof s);
    return KILN_OK;
}

KilnResult KILN_CALL t_census(uint32_t on) {
    if (on) g_census.start();
    else g_census.stop();
    return KILN_OK;
}
KilnResult KILN_CALL t_census_rows(KilnHostilityCensusRow* out, uint32_t cap, uint32_t* n) {
    const auto rows = g_census.rows();
    if (n) *n = static_cast<uint32_t>(rows.size());
    if (!out && cap) return KILN_ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < cap && i < rows.size(); ++i)
        out[i] = KilnHostilityCensusRow{rows[i].native, rows[i].program, rows[i].site, rows[i].calls, rows[i].players, 0};
    return rows.size() > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

const KilnCombatHostilityApi kTable = {
    {sizeof(KilnCombatHostilityApi), KILN_COMBAT_HOSTILITY_VERSION},
    &t_set_group, &t_set_hostile, &t_clear_owner, &t_is_hostile, &t_status, &t_group_of, &t_census, &t_census_rows,
};

bool sym(const char* name, uintptr_t* out) {
    *out = 0;
    return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out != 0;
}
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }
template <typename T>
bool fn(const char* name, T* out) {
    uintptr_t a = 0;
    if (!sym(name, &a)) return false;
    *out = reinterpret_cast<T>(a);
    return true;
}

void set_reason(const std::string& r) {
    std::lock_guard lock(g_status_mu);
    g_reason = r;
}

}  // namespace

namespace kc::hostility {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    const bool helpers = fn("combat/pvp.IterSelf", &F.iter_self) && fn("combat/pvp.FactionOf", &F.faction_of) &&
                         fn("combat/pvp.ListCount", &F.count) && fn("combat/pvp.ListElement", &F.element) &&
                         fn("combat/pvp.ListRemove", &F.remove) && fn("combat/pvp.Storage", &F.storage) &&
                         fn("combat/pvp.Read", &F.read) && cst("combat/pvp.list_mgr", &F.list_store) &&
                         cst("combat/pvp.ctx_impact", &F.ctx_impact) && cst("combat/pvp.acc_hierarchy", &F.acc_hierarchy) &&
                         cst("combat/pvp.root_field", &F.root_field) && cst("combat/pvp.var_offset", &F.var_offset) &&
                         F.var_offset >= 0 && F.var_offset <= 24 - 2 && F.ctx_impact == 0x40 && F.root_field == 4 &&
                         F.list_store > 0 && F.list_store < 0x1000 && F.acc_hierarchy > 0 && F.acc_hierarchy < 0x1000;
    const bool leaves = fn("combat/pvp.IsEnemyFaction", &F.is_enemy) && fn("combat/pvp.IsFriendFaction", &F.is_friend);
    std::string why;
    // The leaves are pure functions of two faction bytes: ask them once (the cross-check of the RE).
    if (leaves) {
        const uint16_t mask = enemy_mask_from([](uint8_t a, uint8_t b) { return F.is_enemy(a, b); });
        const bool friends = F.is_friend(7, 7) && !F.is_enemy(7, 7) && F.is_friend(7, 8) && !F.is_friend(7, 3);
        if (mask != kExpectedEnemyMask || !friends) {
            LOGW("the faction leaves answer differently on this build (players' enemies 0x%04x, expected 0x%04x; players "
                 "friends %s): player-against-player hits stay off", mask, kExpectedEnemyMask, friends ? "yes" : "NO");
            why = "the game's faction leaves differ from docs/re/admin-protect.md 1.1 on this build";
        } else {
            g_enemy_mask = mask;
        }
    }
    g_natives = why.empty() && feat("combat.pvp") && helpers && leaves;
    g_masks = g_natives && feat("combat.pvp.masks");
    if (why.empty() && !g_natives) why = "sigdb feature combat.pvp did not resolve on this game build";
    else if (why.empty() && !g_masks) why = "sigdb feature combat.pvp.masks did not resolve on this game build";
    set_reason(why);
    LOGI("isEnemy/isFriend/filterFriends %s, filterFaction/hasFaction %s; players' enemy mask 0x%04x%s%s",
         g_natives ? "ready" : "OFF", g_masks ? "ready" : "OFF", g_enemy_mask, why.empty() ? "" : ": ", why.c_str());
    g_snaps.publish(g_reg.build());
    KilnHandle h = 0;
    api->subscribe_tick(owner, KILN_TICK_POST, &on_post, nullptr, &h);
    KilnHandle wh = 0;
    if (api->size >= offsetof(KilnApi, subscribe_world) + sizeof(void*) && api->subscribe_world)
        api->subscribe_world(owner, &on_world, nullptr, &wh);
    if (!kiln::retire::attach(api, owner, &owner_retiring)) LOGW("kiln.hooks has no owner cleanup: a revoked owner's groups stay");
    api->register_service(owner, KilnStr{KILN_COMBAT_HOSTILITY_SERVICE, std::strlen(KILN_COMBAT_HOSTILITY_SERVICE)}, &kTable);
}

void on_ready() {
#ifdef _WIN32
    char path[1024] = {};
    size_t len = 0;
    if (g_api->path && g_api->path(KILN_PATH_DATA, path, sizeof path - 40, &len) == KILN_OK) {
        std::string p(path, len);
        p += "\\kiln.combat\\hostility-census";
        std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), w.data(), static_cast<int>(w.size()));
        g_census_lab = GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (g_census_lab) {
            g_census.start();
            LOGI("lab switch hostility-census: the census of the wrapped natives' callers runs and is logged");
        }
    }
#endif
    g_ab = static_cast<const KilnAbilitiesApi*>(g_api->service(KilnStr{KILN_ABILITIES_SERVICE, std::strlen(KILN_ABILITIES_SERVICE)}, 1));
    if (g_ab && (g_ab->header.size < offsetof(KilnAbilitiesApi, native_attach_state) + sizeof(void*) || !g_ab->native_attach))
        g_ab = nullptr;
    if (!g_ab && g_natives) {
        g_natives = g_masks = false;
        set_reason("kiln.abilities with native attachments is not here (update Kiln)");
        LOGW("kiln.abilities with attachments is missing: player-against-player hits stay off");
    }
    g_players = static_cast<const KilnPlayersApi*>(g_api->service(KilnStr{KILN_PLAYERS_SERVICE, std::strlen(KILN_PLAYERS_SERVICE)}, 1));
    KilnHandle h = 0;
    if (!g_players || g_players->subscribe(g_owner, &on_player, nullptr, &h) != KILN_OK)
        LOGW("kiln.players is not here: a player's groups are not cleared when they leave (mods clear them at Players.Left)");
}

}  // namespace kc::hostility
