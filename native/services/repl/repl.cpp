// SPDX-License-Identifier: MIT
// gate: binder event (kiln.repl: event:ReplMessage hook answers through the Gate's event writer; filters and tracking are behaviour hooks, D7)
// kiln.repl (native/core/abi/services/kiln_repl.h): the game's ECS replication, read only. This file: the service's
// start (features, symbols, layout), the send-step hook that gives the GameServer, the per-Pre snapshot of which peer
// stands behind each machine, the registry's component facts, and the table. Engine facts: docs/re/network.md (the
// dev.28 replication notes) and the dossier's chapter 11.
#include <windows.h>

#include <intrin.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "../../core/src/gate_actions.h"
#include "../../core/src/gate_events.h"
#include "msgcore.h"
#include "kiln_hook.hpp"
#include "repl.h"
#include "services/kiln_caps.h"
#include "services/kiln_repl.h"

namespace repl {

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
Offsets L;
Functions F;
std::atomic<uintptr_t> g_world{0};
std::atomic<uintptr_t> g_gs{0};

void logf(int level, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0 || !g_api) return;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(std::min(n, static_cast<int>(sizeof buf) - 1))});
}

bool read_mem(uintptr_t address, void* out, size_t n) {
    if (address < 0x10000 || address > UINTPTR_MAX - n) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool state_index(uint8_t* index, const uint8_t* state, uintptr_t registry_address) {
    std::memset(index, 0, kIndexBytes);  // StateIndex ORs mask bits and leaves absent components alone (§2.7)
    if (!F.state_index || !state || !registry_address) return false;
    using StateIndexFn = void (*)(uint8_t* index, const uint8_t* state, uintptr_t registry);
    __try {
        reinterpret_cast<StateIndexFn>(F.state_index)(index, state, registry_address);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void describe(uintptr_t where, char* out, size_t cap) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = {};
    if (where > 0xffff &&
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(where), &m) &&
        m && GetModuleFileNameA(m, path, sizeof path)) {
        const char* base = std::strrchr(path, '\\');
        std::snprintf(out, cap, "%s+0x%llx", base ? base + 1 : path,
                      static_cast<unsigned long long>(where - reinterpret_cast<uintptr_t>(m)));
        return;
    }
    std::snprintf(out, cap, "0x%llx", static_cast<unsigned long long>(where));
}

namespace {

uint32_t g_side = KILN_SIDE_SERVER;
bool g_observe = false;   // repl.observe resolved and its send-step hook is in
const KilnCapsApi* g_caps = nullptr;

// ---- guards the tick thread flushes: a fixed list (added at the start), read in every Pre without a copy ----
constexpr size_t kMaxGuards = 32;
std::mutex g_guards_mu;
Guard* g_guards[kMaxGuards];
std::atomic<size_t> g_guard_n{0};

// ---- the send step: the GameServer of this frame ----
Guard g_send_step_guard{"send-step"};
kiln::RawHook g_send_step;
using SendStepFn = void (*)(uintptr_t gs);
struct SendStepCall {
    uintptr_t gs;
    uint64_t start;  // lab: rdtsc before the game's send step (lab_hook_cost's yardstick)
};
void send_step_before(void* p) { g_gs.store(static_cast<SendStepCall*>(p)->gs, std::memory_order_relaxed); }
void send_step_after(void* p) { note_send_step(static_cast<SendStepCall*>(p)->start, __rdtsc()); }
void d_send_step(uintptr_t gs) {
    SendStepCall c{gs, g_measure.load(std::memory_order_relaxed) ? __rdtsc() : 0};
    detour(g_send_step_guard, &c, &send_step_before, c.start ? &send_step_after : nullptr, g_send_step.original<SendStepFn>(), gs);
}

// ---- machine -> peer, snapshot each Pre ----
struct MachinePeer {
    uint32_t peer = 0;
    uint8_t flags = 0;
};
// The records a hook stamps with the slot's handle: a handle other than the snapshot's (not a fake's) is a peer that took
// the machine's slot within the frame; it is that peer's, without the snapshot's flags.
MachinePeer g_peers[KILN_REPL_MACHINES];  // tick thread

}  // namespace

// A machine whose slot has another peer than at the last Pre starts over (its counters, its rings, its watches). Every
// Pre, and at once when the harness adds or removes fakes (so the fakes' first frame is counted for their new peer).
void snapshot_peers() {
    const uintptr_t gs = g_gs.load(std::memory_order_relaxed);
    const uint32_t fakes = lab_fake_mask();
    bool any_changed = false;
    for (uint32_t m = 0; m < KILN_REPL_MACHINES; ++m) {
        MachinePeer p{};
        if ((fakes >> m) & 1)
            p.peer = lab_peer_of(m, &p.flags);
        else if (gs && L.gs_machines >= 0)
            p.peer = read<uint32_t>(gs + static_cast<uintptr_t>(L.gs_machines) + m * kMachineSlotStride);
        if (m == 0 && g_side == KILN_SIDE_CLIENT) p.flags |= KILN_REPL_PEER_LOCAL;  // a hosted world's own client
        const uint32_t old = g_peers[m].peer;
        const bool changed = p.peer != old;
        g_peers[m] = p;
        if (changed) {
            any_changed = true;
            stats_peer_changed(m);
            watch_peer_changed(m, old);
            net_peer_changed(m, old);
        }
    }
    // a peer that just took a machine: the remap has it before the next send step, not a Pre later (fail closed)
    if (any_changed) net_peers_settled();
}

namespace {

// ---- the registry's component facts ----
std::mutex g_registry_mu;            // component_info off the tick thread
Registry* g_registry = nullptr;      // read on the tick thread, published under g_registry_mu
std::atomic<const Registry*> g_registry_hot{nullptr};  // the same, for the job threads (registry_hot)
uintptr_t g_registry_world = 0;      // the world it was read from

struct RawRegistry {
    uintptr_t address;
    uint64_t count;
    uintptr_t descriptors, sizes, codecs;
    uint64_t replicated[10], versioned[10];
};

// Copies what one pass needs; no allocation, guarded.
bool read_registry_raw(uintptr_t world, RawRegistry* r) {
    if (!world || L.world_storage <= 0) return false;
    __try {
        r->address = *reinterpret_cast<const uintptr_t*>(world + static_cast<uintptr_t>(L.world_storage));
        if (r->address < 0x10000) return false;
        r->count = *reinterpret_cast<const uint64_t*>(r->address + kRegCount);
        r->descriptors = *reinterpret_cast<const uintptr_t*>(r->address + kRegDescriptors);
        r->sizes = *reinterpret_cast<const uintptr_t*>(r->address + kRegSizes);
        r->codecs = *reinterpret_cast<const uintptr_t*>(r->address + kRegCodecs);
        const uintptr_t rep = r->address + static_cast<uintptr_t>(L.reg_replicated >= 0 ? L.reg_replicated : kRegReplicated);
        std::memcpy(r->replicated, reinterpret_cast<const void*>(rep), sizeof r->replicated);
        std::memcpy(r->versioned, reinterpret_cast<const void*>(r->address + kRegVersioned), sizeof r->versioned);
        return r->count > 0 && r->count <= kMaxComponents && r->descriptors > 0xffff && r->sizes > 0xffff;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct RawComponent {
    uint32_t hash;
    uint16_t size;
    uint8_t usage;
    uint8_t custom;
    const char* name;
    uint64_t name_len;
};

bool read_component_raw(const RawRegistry& r, uint32_t i, RawComponent* c) {
    __try {
        const uintptr_t d = r.descriptors + i * kDescStride;
        c->hash = *reinterpret_cast<const uint32_t*>(d + kDescHash);
        c->usage = *reinterpret_cast<const uint8_t*>(d + kDescUsage);
        c->name = *reinterpret_cast<const char* const*>(d + kDescName);
        c->name_len = *reinterpret_cast<const uint64_t*>(d + kDescNameLen);
        c->size = *reinterpret_cast<const uint16_t*>(r.sizes + i * 2);
        c->custom = 0;
        if (r.codecs > 0xffff) {
            const uintptr_t* fns = reinterpret_cast<const uintptr_t*>(r.codecs + i * kCodecStride);
            c->custom = (fns[0] || fns[1] || fns[2] || fns[3]) ? 1 : 0;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace

// The registry facts of `world` (any world: the client world's too), or nullptr. Allocates: never inside a hook.
Registry* build_registry(uintptr_t world) {
    RawRegistry raw{};
    if (!read_registry_raw(world, &raw)) return nullptr;
    auto* reg = new Registry;
    reg->address = raw.address;
    reg->count = static_cast<uint32_t>(raw.count);
    for (uint32_t i = 0; i < reg->count; ++i) {
        RawComponent c{};
        if (!read_component_raw(raw, i, &c)) {
            delete reg;
            return nullptr;
        }
        ComponentFacts& f = reg->at[i];
        f.hash = c.hash;
        f.size = c.size;
        f.usage = c.usage;
        const bool replicated = (raw.replicated[i >> 6] >> (i & 63)) & 1;
        const bool versioned = (raw.versioned[i >> 6] >> (i & 63)) & 1;
        f.flags = (replicated ? KILN_REPL_COMPONENT_REPLICATED : 0u) | (versioned ? KILN_REPL_COMPONENT_VERSIONED : 0u) |
                  (c.custom ? KILN_REPL_COMPONENT_CUSTOM_CODEC : 0u) | ((c.usage & 7) ? KILN_REPL_COMPONENT_CLIENT : 0u) |
                  ((c.usage & 0x38) ? KILN_REPL_COMPONENT_PREDICTION : 0u);
        char name[128] = {};
        if (c.name && c.name_len > 0 && c.name_len < sizeof name && read_mem(reinterpret_cast<uintptr_t>(c.name), name, c.name_len))
            reg->names[i].assign(name, c.name_len);
        else
            reg->names[i] = "#" + std::to_string(i);
    }
    return reg;
}

namespace {

void read_registry(uintptr_t world) {
    Registry* reg = build_registry(world);
    if (!reg) return;
    Registry* old = nullptr;
    {
        std::lock_guard lock(g_registry_mu);
        old = g_registry;
        g_registry = reg;
        g_registry_world = world;
    }
    g_registry_hot.store(reg, std::memory_order_release);  // Pre: no replication job runs now
    delete old;
    uint32_t replicated = 0, custom = 0;
    for (uint32_t i = 0; i < reg->count; ++i) {
        replicated += (reg->at[i].flags & KILN_REPL_COMPONENT_REPLICATED) != 0;
        custom += (reg->at[i].flags & KILN_REPL_COMPONENT_CUSTOM_CODEC) != 0;
    }
    logf(KILN_LOG_INFO, "repl: registry of world 0x%llx: %u components, %u with the replication bit, %u with a codec of their own",
         static_cast<unsigned long long>(world), reg->count, replicated, custom);
}

// Every Pre: no copy, no allocation (a line is formatted on the stack only when a guard faulted).
void flush_guards() {
    flush_faults(g_guards, g_guard_n.load(std::memory_order_acquire),
                 [](uintptr_t where, char* out, size_t cap) { describe(where, out, cap); },
                 [](const char* line) { logf(KILN_LOG_WARN, "%s", line); });
}

void KILN_CALL on_pre(const KilnTickInfo*, void*) {
    const uintptr_t world = g_api->server_world();
    const uintptr_t was = g_world.exchange(world, std::memory_order_relaxed);
    if (world && (world != was || world != g_registry_world)) read_registry(world);
    flush_guards();
    stats_pre();
    if (world) {
        lab_pre(world);
        watch_deliver();   // the last frame's records, under the peers that frame had
        net_pre(world);    // kiln.repl.net: the same for its parts (tracking), then filters, touches, hooks
        snapshot_peers();
    }
}

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (!ev || ev->kind != KILN_WORLD_SERVER || ev->event != KILN_WORLD_STOPPING) return;
    lab_world_stopping();
    watch_world_stopping();
    net_world_stopping();
    stats_world_stopping();
    for (MachinePeer& p : g_peers) p = MachinePeer{};
    g_world.store(0, std::memory_order_relaxed);
    g_gs.store(0, std::memory_order_relaxed);
}

// ---- the table ----
uint32_t KILN_CALL t_capabilities() {
    return (g_observe ? KILN_REPL_CAP_OBSERVE : 0u) | (client_on() ? KILN_REPL_CAP_CLIENT : 0u) |
           (lab_allowed() ? KILN_REPL_CAP_LOOPBACK : 0u);
}


KilnResult KILN_CALL t_component_info(uint32_t hash, KilnReplComponentInfo* out) {
    if (!out || out->size < sizeof(KilnReplComponentInfo)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_registry_mu);
    if (!g_registry) return KILN_ERR_UNAVAILABLE;
    for (uint32_t i = 0; i < g_registry->count; ++i) {
        const ComponentFacts& f = g_registry->at[i];
        if (f.hash != hash) continue;
        out->hash = hash;
        out->index = static_cast<uint16_t>(i);
        out->data_size = f.size;
        out->flags = f.flags;
        return KILN_OK;
    }
    return KILN_ERR_NOT_FOUND;
}

const KilnReplApi kTable = {{sizeof(KilnReplApi), KILN_REPL_VERSION}, &t_capabilities, &t_stats_enable, &t_peer_stats,
                            &t_watch, &t_remove, &t_component_info, &t_capture,
                            // lab (loopback.cpp)
                            &lab_add_fakes, &lab_force_relevant, &lab_remove_fakes, &lab_stats, &lab_decoded};
// kiln.repl.lab (since 0.2.0-dev.31): the harness's later functions, in a table of their own
const KilnReplLabApi kLabTable = {{sizeof(KilnReplLabApi), KILN_REPL_LAB_VERSION}, &lab_payload, &lab_hook_cost};

// The Gate's event writer of replication messages (lane G10, D4): a message hook's drop or rewrite is its mod's write of
// one message, counted per (field, mod) by the Gate (event:ReplMessage[event].drop / .rewrite); the hook chain applies it
// as before.
kiln::gate::events::Kind g_gate_message("event:ReplMessage", {{"drop", KILN_REGISTRY_TYPE_BOOL}, {"rewrite", KILN_REGISTRY_TYPE_INT}});
// one message is one cast: its bytes (the same buffer for every hook of the chain, rewritten in place) inside the chain's
// dispatch number (the next message may reuse the buffer: another number)
void on_message_answer(KilnOwner owner, int32_t answer, const KilnReplMessage& m, uint64_t chain) {
    KilnContentValue v{};
    v.type = answer == KILN_REPL_DROP ? KILN_CV_BOOL : KILN_CV_INT;
    v.i = answer == KILN_REPL_DROP ? 1 : static_cast<int64_t>(m.length);
    v.f = static_cast<double>(v.i);
    const void* cast = m.data ? static_cast<const void*>(m.data) : static_cast<const void*>(&m);
    kiln::gate::events::Dispatch scope(g_gate_message, cast, m.data && m.length ? m.length : 1, chain);
    g_gate_message.write(owner, answer == KILN_REPL_DROP ? 0 : 1, v, cast);
}

// ---- the Gate (lane G10's review): an inject is an action of the "repl" kind, owned and recorded (D4, server) ----
// repl[world].inject {peer, channel, bytes (hex)}: a Gate action runs message_inject at the turn (the tick thread, Pre);
// message_inject itself runs at once as before and is recorded as a noted call of kiln.repl, message_inject_by of its caller.
constexpr uint32_t kReplInject = 0;
const KilnGateActionArg kInjectArgs[] = {
    {{"peer", 4}, KILN_GATE_ARG_INT, KILN_GATE_ARG_REQUIRED, 1, 4294967295.0, {nullptr, 0}, {"the connected game peer's handle", 32}},
    {{"channel", 7}, KILN_GATE_ARG_INT, KILN_GATE_ARG_REQUIRED, 0, 255, {nullptr, 0}, {"the game channel (1, 15, 19, 20)", 32}},
    {{"bytes", 5}, KILN_GATE_ARG_JSON, KILN_GATE_ARG_REQUIRED, 1, 0, {nullptr, 0}, {"the message's bytes as a hex string (1..16384 bytes)", 52}},
};
const KilnGateActionDesc kReplActions[] = {
    {sizeof(KilnGateActionDesc), kReplInject, {"inject", 6},
     {"Sends a game message to one peer on a schema channel (bytes the game's own decoder takes)", 89}, {nullptr, 0}, kInjectArgs, 3, 0},
};
KilnGateFieldDesc repl_field(const char* name) {
    KilnGateFieldDesc d{};
    d.name = KilnStr{name, std::strlen(name)};
    d.type = KILN_REGISTRY_TYPE_INT;
    d.applies = KILN_REGISTRY_APPLIES_NOW;
    d.flags = KILN_GATE_F_ACTION;
    d.save = KILN_GATE_SAVE_SESSION;
    d.min = 1, d.max = 0;
    return d;
}
const KilnGateFieldDesc kReplFieldDescs[] = {repl_field("inject")};
kiln::gate::actions::Table g_repl_actions{kReplActions, 1};
KilnGateKindDesc g_repl_kind{};
const KilnGateKey kReplWorld{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0};

std::string inject_args(uint32_t peer, uint8_t channel, const void* data, uint32_t length) {
    static const char* d = "0123456789abcdef";
    std::string hex;
    const auto* p = static_cast<const uint8_t*>(data);
    for (uint32_t i = 0; p && i < length && i < 128; ++i) hex += d[p[i] >> 4], hex += d[p[i] & 15];  // the first 128 bytes
    char head[64];
    std::snprintf(head, sizeof head, R"({"peer":%u,"channel":%u,"bytes":")", peer, static_cast<unsigned>(channel));
    return head + hex + "\"}";
}

}  // namespace

KilnResult KILN_CALL t_message_inject_by(KilnOwner owner, uint32_t peer, uint8_t channel, const void* data, uint32_t length) {
    const KilnResult rc = t_message_inject(peer, channel, data, length);
    if (rc != KILN_ERR_WRONG_THREAD)  // every call made where it may be made, sent or refused
        g_repl_actions.noted(owner ? owner : g_owner, kReplInject, kReplWorld, 0, inject_args(peer, channel, data, length), {},
                             owner ? "Replication.Inject" : "message_inject", rc == KILN_OK ? KILN_GATE_APPLIED : KILN_GATE_REFUSED,
                             rc == KILN_OK ? std::string_view() : std::string_view("gate:refused: kiln.repl.net refused the message"));
    return rc;
}
KilnResult KILN_CALL t_message_inject_old(uint32_t peer, uint8_t channel, const void* data, uint32_t length) {
    return t_message_inject_by(0, peer, channel, data, length);
}

namespace {

void run_inject(void*, kiln::gate::actions::Call& c) {
    const auto& j = c.args.json("bytes");
    if (!j.is_string()) return c.refuse("gate:range: inject: \"bytes\" is a hex string");
    const std::string hex = j.get<std::string>();
    if (hex.empty() || hex.size() % 2 || hex.size() > 2 * 16384) return c.refuse("gate:range: inject: \"bytes\" is hex of 1..16384 bytes");
    std::vector<uint8_t> bytes(hex.size() / 2);
    auto v = [](char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1; };
    for (size_t i = 0; i < bytes.size(); ++i) {
        const int hi = v(hex[2 * i]), lo = v(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return c.refuse("gate:range: inject: \"bytes\" is hex");
        bytes[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
    const KilnResult rc = t_message_inject(static_cast<uint32_t>(c.args.integer("peer")), static_cast<uint8_t>(c.args.integer("channel")),
                                           bytes.data(), static_cast<uint32_t>(bytes.size()));
    if (rc == KILN_ERR_NOT_FOUND) return c.drop("gate:no_key: inject: not a connected game peer");
    if (rc == KILN_ERR_INVALID_ARGUMENT) return c.refuse("gate:range: inject: another channel, or bytes the game's decoder does not take");
    if (rc != KILN_OK) c.refuse("gate:refused: inject: kiln.repl.net refused it (rc " + std::to_string(rc) + ")");
}
KilnResult KILN_CALL repl_action(void*, const KilnGateKey* k, const KilnGateBindWrite* w, KilnGateResult* out) {
    return g_repl_actions.dispatch(k, w, out);
}
void gate_inject_ready(const KilnGateInternalApi* gi) {
    const auto* ga = static_cast<const KilnGateActionsInternalApi*>(g_api->service(
        KilnStr{KILN_GATE_ACTIONS_INTERNAL_SERVICE, sizeof KILN_GATE_ACTIONS_INTERNAL_SERVICE - 1}, KILN_GATE_ACTIONS_INTERNAL_VERSION));
    if (!gi || gi->kind_desc_size != sizeof(KilnGateKindDesc) || gi->bind_write_size != sizeof(KilnGateBindWrite))
        return;
    g_repl_kind.size = sizeof g_repl_kind;
    g_repl_kind.space = KILN_GATE_SPACE_INST;
    g_repl_kind.registry = KilnStr{"repl", 4};
    g_repl_kind.fields = kReplFieldDescs;
    g_repl_kind.field_count = 1;
    g_repl_kind.key_kind = KILN_GATE_KEY_WORLD;
    g_repl_kind.world_kind = KILN_WORLD_SERVER;
    g_repl_kind.side = KILN_SIDE_SERVER;
    g_repl_kind.flags = KILN_GATE_KIND_NO_SAVE;
    g_repl_kind.resolve_key = [](void*, KilnStr t, KilnGateKey* out) -> KilnResult {
        if (std::string_view(t.ptr ? t.ptr : "", t.len) != "world") return KILN_ERR_NOT_FOUND;
        *out = kReplWorld;
        return KILN_OK;
    };
    g_repl_kind.key_alive = [](void*, const KilnGateKey*) -> int32_t { return 1; };
    g_repl_kind.read = [](void*, const KilnGateKey*, uint32_t, KilnContentValue*) -> KilnResult { return KILN_ERR_UNAVAILABLE; };
    g_repl_kind.action = &repl_action;
    g_repl_actions.on(kReplInject, &run_inject, nullptr);
    uint32_t kind = 0, first = 0;
    if (gi->register_kind(g_owner, &g_repl_kind, &kind, &first) != KILN_OK) return;
    g_repl_actions.attach(ga, g_owner, g_repl_kind, first);
}

void KILN_CALL on_ready(void*) {
    {
        const auto* gi = static_cast<const KilnGateInternalApi*>(
            g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof KILN_GATE_INTERNAL_SERVICE - 1}, KILN_GATE_INTERNAL_VERSION));
        const auto* gate = static_cast<const KilnGateApi*>(g_api->service(KilnStr{KILN_GATE_SERVICE, sizeof KILN_GATE_SERVICE - 1}, KILN_GATE_VERSION));
        if (gi && gate && g_gate_message.attach(gi, gate, g_owner)) msg::g_on_answer = &on_message_answer;
        gate_inject_ready(gi);  // repl[world].inject (lane G10's review)
    }
    if (g_side == KILN_SIDE_SERVER) lab_ready(g_side);
    net_ready();
    g_measure.store(lab_allowed(), std::memory_order_relaxed);  // lab servers time the hooks' own code
    logf(KILN_LOG_INFO, "repl: capabilities() = 0x%x, kiln.repl.net 0x%x", t_capabilities(), net_capabilities());
}

// ---- start ----
bool sym(const char* name, uintptr_t* out) { return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feature(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

// Why a capability row is off, in its own words (kiln.caps), or `fallback`.
std::string row_text(const char* name, const char* fallback) {
    if (g_caps) {
        KilnCapRow row{};
        row.size = sizeof row;
        if (g_caps->find(KilnStr{name, std::strlen(name)}, &row) == KILN_OK && row.state != KILN_CAP_AVAILABLE && row.text.len)
            return std::string(row.text.ptr, row.text.len);
    }
    return fallback;
}

void report_off(const char* name, uint32_t reason, const std::string& text) {
    if (g_caps)
        g_caps->report(g_owner, KilnStr{name, std::strlen(name)}, KILN_CAP_UNAVAILABLE, reason, KilnStr{text.data(), text.size()});
}

bool resolve_observe() {
    if (!feature("repl.observe")) return false;
    // The EntityWriter detour's and the state index's captures (both in functions this feature hooks or calls). The
    // state map and the record's template are not: they turn off only what reads them (kiln_plugin_main).
    if (!resolve_read_layout(cst, &g_read_layout) ||
        !resolve_index_layout(cst, kIndexBytes, kMaxComponents, &g_index_layout)) {
        report_layout_off("repl.observe");
        return false;
    }
    return sym("repl/SendStep", &F.send_step) && sym("repl/SendCallback", &F.send_callback) &&
           sym("repl/EntityWriter", &F.entity_writer) && sym("repl/DeltaWriter", &F.delta_writer) &&
           sym("repl/StateIndex", &F.state_index) && sym("repl/AckReceive", &F.ack_receive) &&
           sym("repl/EcsReset", &F.ecs_reset) && cst("repl/world.objects", &L.world_objects) &&
           cst("repl/obj.stride", &L.obj_stride) && cst("repl/obj.client_ctx", &L.obj_client_ctx) &&
           cst("repl/obj.pred_ctx", &L.obj_pred_ctx) && cst("repl/world.tick", &L.world_tick) &&
           cst("repl/obj.count", &L.obj_count) && cst("net/gs.machines", &L.gs_machines) && L.obj_count == KILN_REPL_MACHINES;
}

}  // namespace

void add_guard(Guard* g) {
    std::lock_guard lock(g_guards_mu);
    const size_t n = g_guard_n.load(std::memory_order_relaxed);
    if (std::find(g_guards, g_guards + n, g) != g_guards + n) return;
    if (n >= kMaxGuards) {
        logf(KILN_LOG_WARN, "repl: guard %s not listed (%zu guards): its fault line will not be written", g->name, n);
        return;
    }
    g_guards[n] = g;
    g_guard_n.store(n + 1, std::memory_order_release);
}

uint32_t side() { return g_side; }
bool observe_on() { return g_observe; }

void report_layout_off(const char* feature) {
    const char* why = "a required replication layout capture is missing or out of range";
    logf(KILN_LOG_WARN, "repl: %s off (%s)", feature, why);
    report_off(feature, KILN_CAP_REASON_SYMBOL_MISSING, why);
}

int machine_of_ctx(uintptr_t world, uintptr_t ctx, uint8_t* pred) {
    if (!world || L.world_objects < 0 || L.obj_stride <= 0) return -1;
    const uintptr_t base = *reinterpret_cast<const uintptr_t*>(world + static_cast<uintptr_t>(L.world_objects));
    if (!base || ctx < base) return -1;
    const uintptr_t d = ctx - base, stride = static_cast<uintptr_t>(L.obj_stride);
    const uintptr_t m = d / stride, r = d % stride;
    if (m >= KILN_REPL_MACHINES) return -1;
    if (r == static_cast<uintptr_t>(L.obj_client_ctx)) *pred = 0;
    else if (r == static_cast<uintptr_t>(L.obj_pred_ctx)) *pred = 1;
    else return -1;
    return static_cast<int>(m);
}

const Registry* registry_hot() { return g_registry_hot.load(std::memory_order_acquire); }

const Registry* registry() {
    std::lock_guard lock(g_registry_mu);
    return g_registry;
}

uint32_t peer_at(uint32_t machine, uint32_t raw, uint8_t* flags) {
    if (machine < KILN_REPL_MACHINES && raw && !(g_peers[machine].flags & KILN_REPL_PEER_FAKE) && raw != g_peers[machine].peer) {
        if (flags) *flags = 0;
        return raw;
    }
    return peer_of(machine, flags);
}

uint32_t peer_of(uint32_t machine, uint8_t* flags) {
    if (flags) *flags = 0;
    if (machine >= KILN_REPL_MACHINES) return 0;
    if (flags) *flags = g_peers[machine].flags;
    return g_peers[machine].peer;
}

}  // namespace repl

using namespace repl;

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, session) + sizeof(api->session))
        return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    info->id = KilnStr{KILN_REPL_SERVICE, sizeof(KILN_REPL_SERVICE) - 1};
    info->version = KilnStr{"1", 1};
    g_side = api->side();
    g_caps = static_cast<const KilnCapsApi*>(api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    cst("world.storage", &L.world_storage);
    cst("world/registry.replicated", &L.reg_replicated);
    // 0.2.0-dev.32.15 (captured_layout.h): captures read by one part only; a missing one turns off that part alone
    g_map_ok = resolve_map_layout(cst, &g_map_layout);
    g_template_ok = resolve_record_template(cst, &g_record_template);
    add_guard(&g_send_step_guard);
    retiring_init();  // whatever repl.observe is: a receive watch's owner may go too

    // repl.observe: the send step's hook gives the GameServer (machine slots, per-Pre peer snapshot); the stats and
    // watch hooks install on demand.
    if (!resolve_observe()) {
        logf(KILN_LOG_INFO, "repl: observe off (%s)", row_text("repl.observe", "feature repl.observe is off on this build").c_str());
    } else if (!g_send_step.install(api, owner, F.send_step, reinterpret_cast<void*>(&d_send_step), "repl/SendStep")) {
        logf(KILN_LOG_WARN, "repl: observe off (the send step could not be hooked: %s)", g_send_step.error());
        report_off("repl.observe", KILN_CAP_REASON_FAULTED, std::string("the send step could not be hooked: ") + g_send_step.error());
    } else {
        g_observe = true;
        stats_init();
        watch_init();
        logf(KILN_LOG_INFO, "repl: observe on (send step hooked; per-peer stats and watches install their hooks when asked)");
        if (!g_template_ok)
            logf(KILN_LOG_WARN, "repl: send watches and captures off (spawn/record.template did not resolve or is out of "
                                "range on this build); per-peer stats and tracking stay on");
        if (!g_map_ok)
            logf(KILN_LOG_WARN, "repl: peer_entities off (the state map captures repl/ctx.state_map and repl/map.* did not "
                                "resolve or are out of range on this build); tracking stays on");
    }
    // repl.client: a Kiln client's receive side.
    if (g_side == KILN_SIDE_CLIENT) {
        if (client_init())
            logf(KILN_LOG_INFO, "repl: client on (receive watches install their hooks when asked)");
        else
            logf(KILN_LOG_INFO, "repl: client off (%s)", row_text("repl.client", "feature repl.client is off on this build").c_str());
    } else {
        logf(KILN_LOG_INFO, "repl: client off (a game client's receive side; this is a server)");
    }

    // repl.loopback: the lab harness; on_ready decides whether its functions may answer (policy, kiln.net's lab port)
    if (g_side == KILN_SIDE_SERVER) lab_init();
    else logf(KILN_LOG_INFO, "repl: loopback off (the harness runs on lab servers)");
    // kiln.repl.net (since 0.2.0-dev.31): tracking, filters, touch, remap, message hooks, the codec
    net_start();
    info->on_ready = &on_ready;

    KilnHandle h = 0;
    if (KilnResult rc = api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &h); rc != KILN_OK) return rc;
    api->subscribe_world(owner, &on_world, nullptr, &h);
    if (KilnResult rc = api->register_service(owner, KilnStr{KILN_REPL_SERVICE, sizeof(KILN_REPL_SERVICE) - 1}, &kTable); rc != KILN_OK)
        return rc;
    if (g_side == KILN_SIDE_SERVER &&
        api->register_service(owner, KilnStr{KILN_REPL_LAB_SERVICE, sizeof(KILN_REPL_LAB_SERVICE) - 1}, &kLabTable) != KILN_OK)
        logf(KILN_LOG_WARN, "repl: %s could not be published", KILN_REPL_LAB_SERVICE);
    if (api->register_service(owner, KilnStr{KILN_REPL_NET_SERVICE, sizeof(KILN_REPL_NET_SERVICE) - 1}, &kNetTable) != KILN_OK)
        logf(KILN_LOG_WARN, "repl: %s could not be published", KILN_REPL_NET_SERVICE);
    return KILN_OK;
}
