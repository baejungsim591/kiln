// SPDX-License-Identifier: MIT
// Host-test support for the Gate's core (src/services/gate_core.cpp): a fake core (owners, world threads, side, clock,
// log, fault guard), fake binders (creatureState: an entity-keyed instance kind with int/float/bool/list fields, an
// action and an inline field; worldState; items: a LAYERED definitions kind; event: an event kind) and a fake Native-tier
// back-end over three memory regions (game data, game code, Kiln's image). Included by gate_core_test.cpp,
// gate_raw_test.cpp, gate_queue_tsan_test.cpp and gate_perf_test.cpp.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "../src/services/gate_core.h"

namespace gt {

inline int g_fail = 0, g_pass = 0;
inline void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    ok ? ++g_pass : ++g_fail;
}
inline int finish(const char* suite) {
    std::printf("%s: %d passed, %d failed\n", suite, g_pass, g_fail);
    return g_fail ? 1 : 0;
}

inline KilnStr ks(const std::string& s) { return KilnStr{s.data(), s.size()}; }
inline KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }
inline KilnContentValue vi(int64_t i) {
    KilnContentValue v{};
    v.type = KILN_CV_INT, v.i = i, v.f = static_cast<double>(i);
    return v;
}
inline KilnContentValue vf(double f) {
    KilnContentValue v{};
    v.type = KILN_CV_FLOAT, v.f = f;
    return v;
}
inline KilnContentValue vb(bool b) {
    KilnContentValue v{};
    v.type = KILN_CV_BOOL, v.i = b, v.f = b;
    return v;
}

// ---- the fake core ----
struct Core {
    std::mutex mu;
    std::map<KilnOwner, std::string> ids;
    KilnOwner next = 100;
    uint32_t side = KILN_SIDE_SERVER;
    bool worlds[KILN_WORLD_KINDS] = {true, false, false};
    std::thread::id world_thread[KILN_WORLD_KINDS];
    bool any_thread = false;  // tests that do not care which thread runs what
    std::atomic<uint64_t> clock{1000000};
    std::atomic<uint64_t> tick_us{0};  // the clock advances this much per read (budget tests)
    bool real_clock = false;
    std::vector<std::string> log;
    std::mutex log_mu;
    kiln::gate::Gate* gate = nullptr;  // the core's revoke observer forwards to it

    KilnOwner make(const std::string& id) {
        std::lock_guard l(mu);
        const KilnOwner o = ++next;
        ids[o] = id;
        return o;
    }
    void revoke(KilnOwner o) {
        {
            std::lock_guard l(mu);
            if (!ids.erase(o)) return;
        }
        if (gate) gate->owner_revoked(o);
    }
    kiln::gate::Env env() {
        kiln::gate::Env e;
        e.user = this;
        e.owner_id = [](void* u, KilnOwner o) {
            auto* c = static_cast<Core*>(u);
            std::lock_guard l(c->mu);
            auto it = c->ids.find(o);
            return it == c->ids.end() ? std::string() : it->second;
        };
        e.owner_create = [](void* u, std::string_view id) { return static_cast<Core*>(u)->make(std::string(id)); };
        e.owner_revoke = [](void* u, KilnOwner o) { static_cast<Core*>(u)->revoke(o); };
        e.owner_named = [](void* u, std::string_view id) {
            auto* c = static_cast<Core*>(u);
            std::lock_guard l(c->mu);
            KilnOwner best = 0;
            for (const auto& [o, name] : c->ids)
                if (name == id && o > best) best = o;
            return best;
        };
        e.on_world_thread = [](void* u, uint32_t k) {
            auto* c = static_cast<Core*>(u);
            return c->any_thread || std::this_thread::get_id() == c->world_thread[k];
        };
        e.side = [](void* u) { return static_cast<Core*>(u)->side; };
        e.has_world = [](void* u, uint32_t k) { return static_cast<Core*>(u)->worlds[k]; };
        e.now_us = [](void* u) {
            auto* c = static_cast<Core*>(u);
            if (c->real_clock)
                return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count());
            return c->clock.fetch_add(c->tick_us.load()) + c->tick_us.load();
        };
        e.log = [](void* u, int, const char* t) {
            auto* c = static_cast<Core*>(u);
            std::lock_guard l(c->log_mu);
            c->log.emplace_back(t);
        };
        e.guard = [](void*, void (*fn)(void*), void* ctx) {
            try {
                fn(ctx);
                return true;
            } catch (...) {
                return false;
            }
        };
        return e;
    }
    bool logged(const std::string& part) {
        std::lock_guard l(log_mu);
        for (auto& s : log)
            if (s.find(part) != std::string::npos) return true;
        return false;
    }
};

// ---- a fake instance binder: creatureState ----
// fields: 0 health (int 0..10000, pin/min/max/range, step, HOLD_STEP_LIMIT), 1 stamina (float, all holds, step),
// 2 invulnerable (bool, pin, inline), 3 level (int, pin/min/max, change), 4 healthMax (int, read-only),
// 5 buffs (list), 6 heal (action), 7 secret (int, unmapped), 8 speed (float, holds, AFTER_PROGRAMS point? no: kind-wide)
struct Creatures {
    struct Ent {
        uint32_t gen = 1;
        int64_t health = 100, level = 1, health_max = 500;
        double stamina = 50;
        bool invulnerable = false;
        std::string buffs = "[]";
    };
    std::mutex mu;
    std::map<uint64_t, Ent> ents;
    struct Call {
        uint32_t bind, field;
        KilnContentValue value, hi;
        KilnOwner owner;
        uint32_t generation;
        uint64_t a;
        std::string json;    // the bind write's json (list ops, or a saved list)
        uint32_t flags;      // the bind write's flags (KILN_GATE_BIND_F_SAVED)
        std::string source;  // the bind write's source (a removal's: the removed mod, G5b)
    };
    std::vector<Call> calls;
    bool pending = false;       // writes answer PENDING (ECS-like)
    bool record = true;         // keep every call (tests); the perf test turns it off
    bool refuse_writes = false; // the binder refuses every write
    uint64_t refuse_key = 0;    // the binder refuses writes of this entity
    std::set<uint64_t> away;    // entities not here now that come back with their key (a character not in game): key_alive 2
    int64_t health_keep_max = 0;  // INT3: the game keeps health at most this (0: no bound); a write above it is CLAMPED
    bool fault_next = false;    // the next call throws (a fault)
    std::vector<KilnGateFieldDesc> descs;
    KilnGateKindDesc kind{};
    uint32_t kind_id = 0, first = 0;
    std::string registry = "creatureState";
    uint32_t hold_point = KILN_GATE_POINT_PRE;
    uint32_t world_kind = KILN_WORLD_SERVER, side = KILN_SIDE_SERVER;

    static KilnGateFieldDesc fd(const char* name, uint32_t type, uint32_t holds, uint32_t cadence, uint32_t flags,
                                double min = 1, double max = 0, uint32_t mapping = 0) {
        KilnGateFieldDesc d{};
        d.name = KilnStr{name, std::strlen(name)};
        d.type = type, d.applies = 1, d.holds = holds, d.cadence = cadence, d.flags = flags, d.save = 0;
        d.mapping = mapping, d.min = min, d.max = max, d.lock_id = 0;
        d.reason = mapping ? KilnStr{"not proven on this build", 24} : KilnStr{nullptr, 0};
        return d;
    }
    static constexpr uint32_t ALL = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);

    void build() {
        descs = {
            fd("health", 1, ALL, KILN_GATE_CADENCE_STEP, KILN_GATE_F_HOLD_STEP_LIMIT | KILN_GATE_F_GAME_REPLICATES, 0, 10000),
            fd("stamina", 2, ALL, KILN_GATE_CADENCE_STEP, 0),
            fd("invulnerable", 3, 1u << 1, KILN_GATE_CADENCE_INLINE, 0),
            fd("level", 1, (1u << 1) | (1u << 2) | (1u << 3), KILN_GATE_CADENCE_CHANGE, 0),
            fd("healthMax", 1, 0, KILN_GATE_CADENCE_STEP, KILN_GATE_F_READ_ONLY),
            fd("buffs", 6, 0, KILN_GATE_CADENCE_STEP, KILN_GATE_F_LIST),
            fd("heal", 1, 0, KILN_GATE_CADENCE_STEP, KILN_GATE_F_ACTION),
            fd("secret", 1, ALL, KILN_GATE_CADENCE_STEP, 0, 1, 0, 2),
        };
        if (!pending) {
            for (auto& d : descs)
                if (!(d.flags & (KILN_GATE_F_ACTION | KILN_GATE_F_READ_ONLY | KILN_GATE_F_LIST)))
                    d.flags |= KILN_GATE_FIELD_TRANSACTIONAL;
        }
        kind = KilnGateKindDesc{};
        kind.size = sizeof kind;
        kind.space = KILN_GATE_SPACE_INST;
        kind.registry = KilnStr{registry.data(), registry.size()};
        kind.fields = descs.data();
        kind.field_count = static_cast<uint32_t>(descs.size());
        kind.key_kind = KILN_GATE_KEY_ENTITY;
        kind.world_kind = world_kind;
        kind.side = side;
        kind.hold_point = hold_point;
        kind.user = this;
        kind.resolve_key = [](void*, KilnStr t, KilnGateKey* out) -> KilnResult {
            std::string s(t.ptr, t.len);
            unsigned long long a = 0, b = 0;
            if (std::sscanf(s.c_str(), "e:%llu.%llu", &a, &b) != 2) return KILN_ERR_NOT_FOUND;
            *out = KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_ENTITY, a, b};
            return KILN_OK;
        };
        kind.format_key = [](void*, const KilnGateKey* k, char* buf, size_t cap, size_t* len) -> KilnResult {
            const int n = std::snprintf(buf, cap, "e:%llu.%llu", static_cast<unsigned long long>(k->a),
                                        static_cast<unsigned long long>(k->b));
            *len = static_cast<size_t>(n);
            return KILN_OK;
        };
        kind.key_alive = [](void* u, const KilnGateKey* k) -> int32_t {
            auto* c = static_cast<Creatures*>(u);
            std::lock_guard l(c->mu);
            if (c->away.count(k->a)) return 2;
            auto it = c->ents.find(k->a);
            return it != c->ents.end() && it->second.gen == k->b ? 1 : 0;
        };
        kind.read = [](void* u, const KilnGateKey* k, uint32_t f, KilnContentValue* out) -> KilnResult {
            auto* c = static_cast<Creatures*>(u);
            std::lock_guard l(c->mu);
            if (c->fault_next) { c->fault_next = false; throw std::runtime_error("fault"); }
            if (c->away.count(k->a)) return KILN_ERR_NOT_FOUND;
            auto it = c->ents.find(k->a);
            if (it == c->ents.end() || it->second.gen != k->b) return KILN_ERR_NOT_FOUND;
            const Ent& e = it->second;
            switch (f) {
            case 0: *out = vi(e.health); break;
            case 1: *out = vf(e.stamina); break;
            case 2: *out = vb(e.invulnerable); break;
            case 3: *out = vi(e.level); break;
            case 4: *out = vi(e.health_max); break;
            case 7: *out = vi(0); break;
            default: return KILN_ERR_INVALID_ARGUMENT;
            }
            return KILN_OK;
        };
        kind.read_json = [](void* u, const KilnGateKey* k, uint32_t f, char* buf, size_t cap, size_t* len) -> KilnResult {
            auto* c = static_cast<Creatures*>(u);
            std::lock_guard l(c->mu);
            auto it = c->ents.find(k->a);
            if (it == c->ents.end() || f != 5) return KILN_ERR_NOT_FOUND;
            *len = it->second.buffs.size();
            std::snprintf(buf, cap, "%s", it->second.buffs.c_str());
            return KILN_OK;
        };
        kind.write = [](void* u, const KilnGateKey* k, const KilnGateBindWrite* w, KilnGateResult* out) -> KilnResult {
            auto* c = static_cast<Creatures*>(u);
            std::lock_guard l(c->mu);
            if (c->fault_next) { c->fault_next = false; throw std::runtime_error("fault"); }
            if (c->record)
                c->calls.push_back(Call{w->bind, w->field, w->value, w->hi, w->owner, w->generation, k->a,
                                        w->json.len ? std::string(w->json.ptr, w->json.len) : std::string(), w->flags,
                                        w->source.len ? std::string(w->source.ptr, w->source.len) : std::string()});
            if (c->refuse_writes || (c->refuse_key && c->refuse_key == k->a)) {
                out->outcome = KILN_GATE_REFUSED;
                std::snprintf(out->reason, sizeof out->reason, "gate:save_check:test: the binder refused");
                return KILN_OK;
            }
            if (w->bind == KILN_GATE_BIND_ARM || w->bind == KILN_GATE_BIND_DISARM) {
                auto it = c->ents.find(k->a);
                if (it != c->ents.end() && w->field == 2 && w->bind == KILN_GATE_BIND_ARM) it->second.invulnerable = w->value.i != 0;
                if (it != c->ents.end() && w->field == 2 && w->bind == KILN_GATE_BIND_DISARM) it->second.invulnerable = false;
                return KILN_OK;
            }
            auto it = c->ents.find(k->a);
            if (it == c->ents.end()) return KILN_ERR_NOT_FOUND;
            Ent& e = it->second;
            bool kept_other = false;
            switch (w->field) {
            case 0:
                e.health = w->value.i;
                if (c->health_keep_max && e.health > c->health_keep_max) e.health = c->health_keep_max, kept_other = true;
                break;
            case 1: e.stamina = w->value.f; break;
            case 2: e.invulnerable = w->value.i != 0; break;
            case 3: e.level = w->value.i; break;
            case 5:  // a list: the ops as asked; a REVERT puts back what the owner's ops changed (here: the empty list), or
                     // the saved list it names (a removal at load: KILN_GATE_BIND_F_SAVED)
                if (w->bind == KILN_GATE_BIND_REVERT && !((w->flags & KILN_GATE_BIND_F_SAVED) && w->json.len)) e.buffs = "[]";
                else e.buffs.assign(w->json.ptr, w->json.len);
                break;
            default: return KILN_ERR_INVALID_ARGUMENT;
            }
            if (c->pending) out->outcome = KILN_GATE_PENDING;
            else if (kept_other) out->outcome = KILN_GATE_CLAMPED, out->after = vi(e.health);
            return KILN_OK;
        };
        kind.action = [](void* u, const KilnGateKey* k, const KilnGateBindWrite* w, KilnGateResult* out) -> KilnResult {
            auto* c = static_cast<Creatures*>(u);
            std::lock_guard l(c->mu);
            auto it = c->ents.find(k->a);
            if (it == c->ents.end()) return KILN_ERR_NOT_FOUND;
            out->before = vi(it->second.health);
            it->second.health += 10;  // "heal": +10
            out->after = vi(it->second.health);
            c->calls.push_back(Call{KILN_GATE_BIND_ACTION, w->field, w->value, w->hi, w->owner, w->generation, k->a,
                                    w->json.len ? std::string(w->json.ptr, w->json.len) : std::string(), w->flags, std::string()});
            return KILN_OK;
        };
        kind.persist_key = [](void*, const KilnGateKey* k, char* buf, size_t cap, size_t* len) -> KilnResult {
            *len = static_cast<size_t>(std::snprintf(buf, cap, "t:test@%llu", static_cast<unsigned long long>(k->a)));
            return KILN_OK;
        };
        kind.match_key = [](void*, KilnStr s, KilnGateKey* out) -> KilnResult {
            unsigned long long a = 0;
            if (std::sscanf(std::string(s.ptr, s.len).c_str(), "t:test@%llu", &a) != 1) return KILN_ERR_NOT_FOUND;
            *out = KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_ENTITY, a, 1};
            return KILN_OK;
        };
    }
    bool add(kiln::gate::Gate& g, KilnOwner service) {
        build();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
    void spawn(uint64_t id, uint32_t gen = 1) {
        std::lock_guard l(mu);
        ents[id] = Ent{};
        ents[id].gen = gen;
    }
    Ent get(uint64_t id) {
        std::lock_guard l(mu);
        return ents[id];
    }
    void set_health(uint64_t id, int64_t h) {  // the game changes it
        std::lock_guard l(mu);
        ents[id].health = h;
    }
    size_t count(uint32_t bind) {
        std::lock_guard l(mu);
        size_t n = 0;
        for (auto& c : calls) n += c.bind == bind;
        return n;
    }
    uint32_t field(uint32_t i) const { return first + i; }
    static KilnGateKey key(uint64_t id, uint32_t gen = 1) { return KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_ENTITY, id, gen}; }
};

// Synthetic owned scalar: queued calls do not mutate until the receipt is delivered.
struct OwnedEffects : Creatures {
    struct Claim {
        KilnHandle handle;
        KilnOwner owner;
        uint32_t generation, removal;
        KilnContentValue lo, hi;
        std::string mod, source;
    };
    struct Effect {
        uint32_t event, flags, removal;
        uint64_t session, ticket, entity;
        KilnHandle claim;
        KilnOwner owner;
        uint32_t generation;
        KilnContentValue expected, value;
        std::string mod, source;
        std::vector<Claim> holds;
    };
    std::vector<Effect> effects;
    unsigned reads = 0, scalar_writes = 0, memory_effects = 0;
    bool timer = false, fault_effect = false;
    kiln::gate::Gate* complete_inline = nullptr;
    void build_owned() {
        registry = "owned";
        hold_point = KILN_GATE_POINT_AFTER_PROGRAMS;
        build();
        descs.resize(1);
        descs[0].name = ks("ai.target");
        descs[0].flags = KILN_GATE_FIELD_SET_ONLY | KILN_GATE_FIELD_OWNED_EFFECTS | KILN_GATE_F_HOLD_STEP_LIMIT;
        descs[0].holds = 1u << KILN_GATE_PIN;
        descs[0].save = KILN_GATE_SAVE_SESSION;
        kind.field_count = 1;
        kind.flags = KILN_GATE_KIND_NO_SAVE;
        kind.read = [](void* u, const KilnGateKey* k, uint32_t, KilnContentValue* out) -> KilnResult {
            auto& c = *static_cast<OwnedEffects*>(static_cast<Creatures*>(u));
            ++c.reads;
            auto it = c.ents.find(k->a);
            if (it == c.ents.end() || it->second.gen != k->b) return KILN_ERR_NOT_FOUND;
            *out = vi(it->second.health);
            return KILN_OK;
        };
        kind.write = [](void* u, const KilnGateKey* k, const KilnGateBindWrite* w, KilnGateResult*) -> KilnResult {
            auto& c = *static_cast<OwnedEffects*>(static_cast<Creatures*>(u));
            ++c.scalar_writes;
            c.ents[k->a].health = w->value.i;
            return KILN_OK;
        };
        kind.owned_effect = [](void* u, const KilnGateKey* k, const KilnGateBindWrite* w,
                               const KilnGateBindEffect* e, KilnGateResult* out) -> KilnResult {
            auto& c = *static_cast<OwnedEffects*>(static_cast<Creatures*>(u));
            if (c.fault_effect) throw std::runtime_error("effect fault");
            Effect x{e->event, e->flags, w->removal, e->session, w->ticket, k->a, e->claim, w->owner, w->generation,
                     e->expected, w->value, std::string(e->mod.ptr ? e->mod.ptr : "", e->mod.len),
                     std::string(w->source.ptr ? w->source.ptr : "", w->source.len), {}};
            for (uint32_t i = 0; i < e->hold_count; ++i) {
                const auto& h = e->holds[i];
                x.holds.push_back({h.handle, h.owner, h.generation, h.removal, h.lo, h.hi,
                                   std::string(h.mod.ptr, h.mod.len), std::string(h.source.ptr, h.source.len)});
            }
            c.effects.push_back(x);
            if (e->flags & KILN_GATE_EFFECT_F_NO_MEMORY) { c.timer = false; return KILN_OK; }
            ++c.memory_effects;
            if (c.refuse_writes) {
                out->outcome = KILN_GATE_REFUSED;
                std::snprintf(out->reason, sizeof out->reason, "gate:drifted: effect guard changed");
            } else if (c.pending) {
                out->outcome = KILN_GATE_PENDING;
                if (c.complete_inline) {
                    const auto r = c.receipt(c.effects.size() - 1);
                    c.complete_inline->complete(w->ticket, &r);
                }
            } else {
                out->before = vi(c.ents[k->a].health);
                if (e->flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) c.ents[k->a].health = w->value.i;
                out->after = vi(c.ents[k->a].health);
                c.timer = !x.holds.empty();
            }
            return KILN_OK;
        };
        kind.journal_json = [](void*, const KilnGateKey*, uint32_t, char* buf, size_t cap, size_t* len) -> KilnResult {
            const char* text = "{\"owned\":true}";
            *len = std::strlen(text);
            std::snprintf(buf, cap, "%s", text);
            return KILN_OK;
        };
    }
    bool add_owned(kiln::gate::Gate& g, KilnOwner service) {
        build_owned();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
    KilnGateResult receipt(size_t i, uint32_t outcome = KILN_GATE_APPLIED, int64_t before = -1, int64_t after = -1) {
        const auto& e = effects.at(i);
        KilnGateResult r{};
        r.size = sizeof r;
        r.outcome = outcome;
        r.before = before < 0 ? vi(ents[e.entity].health) : vi(before);
        if (outcome == KILN_GATE_APPLIED) {
            if (e.flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) ents[e.entity].health = e.value.i;
            timer = !e.holds.empty();
        }
        r.after = after < 0 ? vi(ents[e.entity].health) : vi(after);
        if (outcome == KILN_GATE_REFUSED) std::snprintf(r.reason, sizeof r.reason, "gate:drifted: effect guard changed");
        return r;
    }
};

// ---- a LAYERED definitions kind: items ----
struct Items {
    std::vector<KilnGateFieldDesc> descs;
    KilnGateKindDesc kind{};
    uint32_t kind_id = 0, first = 0;
    std::mutex mu;
    struct Layer {
        KilnOwner owner;
        uint32_t generation, op;
        double value;
    };
    std::vector<Layer> layers;
    void build() {
        descs = {Creatures::fd("maxStack", 1, 0, KILN_GATE_CADENCE_STEP, 0, 1, 9999)};
        kind = KilnGateKindDesc{};
        kind.size = sizeof kind;
        kind.space = KILN_GATE_SPACE_DEF;
        kind.registry = ks("items");
        kind.fields = descs.data();
        kind.field_count = 1;
        kind.key_kind = KILN_GATE_KEY_ID;
        kind.world_kind = KILN_WORLD_SERVER;
        kind.side = KILN_SIDE_SERVER;
        kind.flags = KILN_GATE_KIND_LAYERED | KILN_GATE_KIND_READ_ANY_THREAD;
        kind.user = this;
        kind.read = [](void*, const KilnGateKey*, uint32_t, KilnContentValue* out) -> KilnResult { *out = vi(250); return KILN_OK; };
        kind.write = [](void* u, const KilnGateKey*, const KilnGateBindWrite* w, KilnGateResult* out) -> KilnResult {
            auto* it = static_cast<Items*>(u);
            std::lock_guard l(it->mu);
            it->layers.push_back(Layer{w->owner, w->generation, w->op, w->value.f});
            out->after = w->value;
            return w->bind == KILN_GATE_BIND_LAYER ? KILN_OK : KILN_ERR_INVALID_ARGUMENT;
        };
        kind.journal_json = [](void*, const KilnGateKey*, uint32_t, char* buf, size_t cap, size_t* len) -> KilnResult {
            const char* t = "{\"store\":\"kiln.content\"}";
            *len = std::strlen(t);
            std::snprintf(buf, cap, "%s", t);
            return KILN_OK;
        };
    }
    bool add(kiln::gate::Gate& g, KilnOwner service) {
        build();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
};

// ---- worldState: a world-keyed instance kind ----
struct WorldState {
    std::vector<KilnGateFieldDesc> descs;
    KilnGateKindDesc kind{};
    uint32_t kind_id = 0, first = 0;
    std::atomic<double> time_of_day{0.0};
    void build() {
        descs = {Creatures::fd("timeOfDay", 2, Creatures::ALL, KILN_GATE_CADENCE_STEP, KILN_GATE_FIELD_TRANSACTIONAL, 0, 86400)};
        kind = KilnGateKindDesc{};
        kind.size = sizeof kind;
        kind.space = KILN_GATE_SPACE_INST;
        kind.registry = ks("worldState");
        kind.fields = descs.data();
        kind.field_count = 1;
        kind.key_kind = KILN_GATE_KEY_WORLD;
        kind.world_kind = KILN_WORLD_SERVER;
        kind.side = KILN_SIDE_SERVER;
        kind.user = this;
        kind.read = [](void* u, const KilnGateKey*, uint32_t, KilnContentValue* out) -> KilnResult {
            *out = vf(static_cast<WorldState*>(u)->time_of_day.load());
            return KILN_OK;
        };
        kind.write = [](void* u, const KilnGateKey*, const KilnGateBindWrite* w, KilnGateResult*) -> KilnResult {
            static_cast<WorldState*>(u)->time_of_day.store(w->value.f);
            return KILN_OK;
        };
    }
    bool add(kiln::gate::Gate& g, KilnOwner service) {
        build();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
};

// ---- a client-owned kind: camera ----
struct Camera {
    std::vector<KilnGateFieldDesc> descs;
    KilnGateKindDesc kind{};
    uint32_t kind_id = 0, first = 0;
    double fov = 70;
    void build() {
        descs = {Creatures::fd("fov", 2, Creatures::ALL, KILN_GATE_CADENCE_STEP, KILN_GATE_F_CLIENT_OWNED | KILN_GATE_FIELD_TRANSACTIONAL)};
        kind = KilnGateKindDesc{};
        kind.size = sizeof kind;
        kind.space = KILN_GATE_SPACE_INST;
        kind.registry = ks("camera");
        kind.fields = descs.data();
        kind.field_count = 1;
        kind.key_kind = KILN_GATE_KEY_WORLD;
        kind.world_kind = KILN_WORLD_CLIENT;
        kind.side = KILN_SIDE_CLIENT;
        kind.user = this;
        kind.read = [](void* u, const KilnGateKey*, uint32_t, KilnContentValue* out) -> KilnResult {
            *out = vf(static_cast<Camera*>(u)->fov);
            return KILN_OK;
        };
        kind.write = [](void* u, const KilnGateKey*, const KilnGateBindWrite* w, KilnGateResult*) -> KilnResult {
            static_cast<Camera*>(u)->fov = w->value.f;
            return KILN_OK;
        };
    }
    bool add(kiln::gate::Gate& g, KilnOwner service) {
        build();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
};

// ---- an event kind: event[ImpactStarting].damage ----
struct Events {
    std::vector<KilnGateFieldDesc> descs;
    KilnGateKindDesc kind{};
    uint32_t kind_id = 0, first = 0;
    const void* current = nullptr;  // the dispatch running now
    double damage = 0;
    void build() {
        descs = {Creatures::fd("damage", 2, 0, KILN_GATE_CADENCE_STEP, 0)};
        kind = KilnGateKindDesc{};
        kind.size = sizeof kind;
        kind.space = KILN_GATE_SPACE_EVENT;
        kind.registry = ks("event:ImpactStarting");
        kind.fields = descs.data();
        kind.field_count = 1;
        kind.key_kind = KILN_GATE_KEY_EVENT;
        kind.world_kind = KILN_WORLD_SERVER;
        kind.side = KILN_SIDE_SERVER;
        kind.user = this;
        kind.read = [](void* u, const KilnGateKey*, uint32_t, KilnContentValue* out) -> KilnResult {
            *out = vf(static_cast<Events*>(u)->damage);
            return KILN_OK;
        };
        kind.write = [](void* u, const KilnGateKey*, const KilnGateBindWrite* w, KilnGateResult*) -> KilnResult {
            auto* e = static_cast<Events*>(u);
            if (w->event_context != e->current) return KILN_ERR_WRONG_THREAD;
            e->damage = w->value.f;
            return KILN_OK;
        };
    }
    bool add(kiln::gate::Gate& g, KilnOwner service) {
        build();
        return g.register_kind(service, &kind, &kind_id, &first) == KILN_OK;
    }
};

// ---- a fake Native tier: game data, game code and Kiln's image, 4 KiB each ----
struct RawMem {
    alignas(16) uint8_t data[4096] = {};
    alignas(16) uint8_t code[4096] = {};
    alignas(16) uint8_t kiln[4096] = {};
    uintptr_t covered_at = 0;  // an address a Kiln field maps ("creatureState.health")
    std::map<KilnHandle, std::pair<uintptr_t, std::string>> patches;  // handle -> (address, original bytes)
    std::map<KilnHandle, KilnOwner> patch_owner;
    KilnHandle next = 1;
    KilnGateRawBackend backend{};
    bool in(const uint8_t* base, uintptr_t a, size_t n) const {
        const auto b = reinterpret_cast<uintptr_t>(base);
        return a >= b && a + n <= b + 4096;
    }
    void build() {
        backend = KilnGateRawBackend{};
        backend.size = sizeof backend;
        backend.user = this;
        backend.classify = [](void* u, uintptr_t a, size_t n) -> uint32_t {
            auto* m = static_cast<RawMem*>(u);
            if (m->in(m->data, a, n)) return KILN_GATE_RAW_GAME_DATA;
            if (m->in(m->code, a, n)) return KILN_GATE_RAW_GAME_CODE;
            if (m->in(m->kiln, a, n)) return KILN_GATE_RAW_KILN_IMAGE;
            return KILN_GATE_RAW_UNMAPPED;
        };
        backend.resolve = [](void* u, KilnStr ref, uintptr_t* a, size_t* n) -> KilnResult {
            auto* m = static_cast<RawMem*>(u);
            const std::string r(ref.ptr, ref.len);
            if (r == "sym:test/counter+0x10:4") { *a = reinterpret_cast<uintptr_t>(m->data) + 0x10; *n = 4; return KILN_OK; }
            if (r == "sym:test/code+0x0:2") { *a = reinterpret_cast<uintptr_t>(m->code); *n = 2; return KILN_OK; }
            return KILN_ERR_NOT_FOUND;
        };
        backend.read = [](void* u, uintptr_t a, void* out, size_t n) -> KilnResult {
            auto* m = static_cast<RawMem*>(u);
            if (!m->in(m->data, a, n) && !m->in(m->code, a, n) && !m->in(m->kiln, a, n)) return KILN_ERR_UNAVAILABLE;
            std::memcpy(out, reinterpret_cast<const void*>(a), n);
            return KILN_OK;
        };
        backend.write = [](void* u, uintptr_t a, const void* b, size_t n) -> KilnResult {
            auto* m = static_cast<RawMem*>(u);
            if (!m->in(m->data, a, n) && !m->in(m->code, a, n)) return KILN_ERR_UNAVAILABLE;
            std::memcpy(reinterpret_cast<void*>(a), b, n);
            return KILN_OK;
        };
        backend.patch = [](void* u, KilnOwner o, uintptr_t a, const void* b, size_t n, KilnHandle* out) -> KilnResult {
            auto* m = static_cast<RawMem*>(u);
            std::string orig(reinterpret_cast<const char*>(a), n);
            std::memcpy(reinterpret_cast<void*>(a), b, n);
            *out = m->next++;
            m->patches[*out] = {a, orig};
            m->patch_owner[*out] = o;
            return KILN_OK;
        };
        backend.unpatch = [](void* u, KilnHandle h) -> KilnResult {
            auto* m = static_cast<RawMem*>(u);
            auto it = m->patches.find(h);
            if (it == m->patches.end()) return KILN_ERR_NOT_FOUND;
            std::memcpy(reinterpret_cast<void*>(it->second.first), it->second.second.data(), it->second.second.size());
            m->patches.erase(it);
            return KILN_OK;
        };
        backend.covered = [](void* u, uintptr_t a, size_t n, char* name, size_t cap) -> uint32_t {
            auto* m = static_cast<RawMem*>(u);
            if (m->covered_at && a < m->covered_at + 4 && a + n > m->covered_at) {
                std::snprintf(name, cap, "creatureState.health");
                return 1;
            }
            return 0;
        };
    }
    // the back-end's own revoke rule (kiln.hooks restores an owner's patches)
    void revoke_patches(KilnOwner o) {
        for (auto it = patch_owner.begin(); it != patch_owner.end();) {
            if (it->second == o) {
                backend.unpatch(this, it->first);
                it = patch_owner.erase(it);
            } else {
                ++it;
            }
        }
    }
};

// write helpers
inline KilnGateWrite wr(uint32_t field, KilnGateKey key, KilnContentValue v, uint32_t op = KILN_GATE_OP_SET,
                        uint32_t kind = KILN_GATE_ONCE) {
    KilnGateWrite w{};
    w.size = sizeof w;
    w.kind = kind;
    w.field = field;
    w.op = op;
    w.key = key;
    w.value = v;
    return w;
}
inline KilnGateHold hd(uint32_t field, KilnGateKey key, uint32_t kind, KilnContentValue lo, KilnContentValue hi = KilnContentValue{}) {
    KilnGateHold h{};
    h.size = sizeof h;
    h.kind = kind;
    h.field = field;
    h.key = key;
    h.lo = lo;
    h.hi = hi;
    return h;
}
inline KilnGateResult res(kiln::gate::Gate& g, uint64_t t) {
    KilnGateResult r{};
    r.size = sizeof r;
    if (g.result(t, &r) != KILN_OK) r.outcome = 99;
    return r;
}
inline std::string report(kiln::gate::Gate& g) {
    size_t len = 0;
    g.report_json(nullptr, 0, &len);
    std::string s(len + 1, '\0');
    g.report_json(s.data(), s.size(), &len);
    s.resize(len);
    return s;
}
inline std::string journal(kiln::gate::Gate& g, const std::string& ref) {
    size_t len = 0;
    if (g.journal_json(ks(ref), nullptr, 0, &len) != KILN_ERR_BUFFER_TOO_SMALL && len == 0) return {};
    std::string s(len + 1, '\0');
    g.journal_json(ks(ref), s.data(), s.size(), &len);
    s.resize(len);
    return s;
}
inline bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

}  // namespace gt
