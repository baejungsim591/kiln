// SPDX-License-Identifier: MIT
// kiln.repl internals shared by its source files (not an ABI).
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

#include "guard.h"
#include "kiln_api.h"
#include "layout.h"
#include "services/kiln_repl.h"

namespace repl {

extern const KilnApi* g_api;
extern KilnOwner g_owner;

void logf(int level, const char* fmt, ...);
// A captured layout failed validation; report a readable refusal through kiln.caps as well as the log.
void report_layout_off(const char* feature);

// Layout values from sigdb (-1 = unresolved).
struct Offsets {
    int64_t world_objects = -1;   // repl/world.objects: World -> replication objects (+8: their count)
    int64_t obj_stride = -1;      // repl/obj.stride
    int64_t obj_client_ctx = -1;  // repl/obj.client_ctx
    int64_t obj_pred_ctx = -1;    // repl/obj.pred_ctx
    int64_t obj_count = -1;       // repl/obj.count (17)
    int64_t world_slot_mask = -1; // repl/world.slot_mask: u16 of player slots being replicated
    int64_t world_tick = -1;      // repl/world.tick
    int64_t ctx_heap = -1;        // repl/ctx.heap
    int64_t gs_machines = -1;     // net/gs.machines: GameServer -> 17 machine slots
    int64_t world_storage = -1;   // world.storage: *(world + it) = the component registry
    int64_t reg_template_map = -1;  // spawn/registry.template_map (cap +0x10, values +0x40)
    int64_t reg_replicated = -1;  // world/registry.replicated (the registry's replication bits), when it resolves
};
extern Offsets L;

// Game functions (absolute addresses; 0 = unresolved).
struct Functions {
    uintptr_t send_step = 0, send_callback = 0, entity_writer = 0, delta_writer = 0, state_index = 0, ack_receive = 0,
              ecs_reset = 0, prepare = 0, reset_machine = 0, relevance_driver = 0, relevance_step = 0, ack_process = 0,
              record_sent = 0, template_state = 0, decode = 0;
};
extern Functions F;

// The server world and the GameServer as the last frame saw them (0 = none). Set on the tick thread (world) and in the
// send step (gs); read anywhere.
extern std::atomic<uintptr_t> g_world;
extern std::atomic<uintptr_t> g_gs;
// Host tests: how messages.cpp reads a dispatch site's first bytes after kiln.hooks hooked it (null: the game's memory).
extern bool (*t_read_site)(uintptr_t site, void* out, size_t n);

// One component of the registry of the world kiln.repl last read (built in its first Pre).
struct ComponentFacts {
    uint32_t hash = 0;
    uint16_t size = 0;
    uint8_t usage = 0;
    uint32_t flags = 0;   // KILN_REPL_COMPONENT_*
};
// The registry of the current world: facts by registry index, its address, and its component count. Tick thread
// (written there in Pre; readers off the tick thread take component_info's lock).
struct Registry {
    uintptr_t address = 0;
    uint32_t count = 0;
    ComponentFacts at[kMaxComponents];
    std::string names[kMaxComponents];
};
const Registry* registry();  // tick thread; nullptr until a world's registry was read
// The registry facts of any world (the client world's too); allocates, so never inside a hook. nullptr when unreadable.
Registry* build_registry(uintptr_t world);
// The same for the game's job threads during the send step (no lock: the registry is replaced only on the tick thread,
// in Pre, while no replication job runs).
const Registry* registry_hot();

// Guarded copies of game memory (false on a bad address).
bool read_mem(uintptr_t address, void* out, size_t n);
template <class T>
inline T read(uintptr_t address, T fallback = T{}) {
    T v{};
    return read_mem(address, &v, sizeof v) ? v : fallback;
}

// "enshrouded_server.exe+0x64bd12" / "kiln-repl.dll+0x2f10" / "0x1".
void describe(uintptr_t where, char* out, size_t cap);

// Calls the game's StateIndex into `index` (kIndexBytes, zeroed here first). False when it faulted.
bool state_index(uint8_t* index, const uint8_t* state, uintptr_t registry_address);

// A guard the tick thread's flush must look at (at the service's start: the list is fixed after it).
void add_guard(Guard* g);

// The peer of machine m as the last Pre saw it (kiln_repl.h "Machines and peers"); flags KILN_REPL_PEER_*.
uint32_t peer_of(uint32_t machine, uint8_t* flags);
// The peer a record stamped with slot handle `raw` belongs to: peer_of(), unless the slot had another peer when the hook
// ran (taken over within the frame): then `raw` itself, without flags.
uint32_t peer_at(uint32_t machine, uint32_t raw, uint8_t* flags);

uint32_t side();      // KILN_SIDE_* of this process
bool observe_on();    // repl.observe resolved and the send step is hooked

// The machine and channel (pred: 0 client, 1 prediction) of a replication context of `world`, or -1. Reads the world's
// object table: call it inside a guard.
int machine_of_ctx(uintptr_t world, uintptr_t ctx, uint8_t* pred);

// ---- per-peer stats (stats.cpp) ----
extern std::atomic<bool> g_measure;           // lab servers: time the hooks' own code (lab_hook_cost)
extern std::atomic<uint64_t> g_observer_allocs; // allocations made inside observer code
void stats_init();                            // kiln_plugin_main, after repl.observe resolved
void retiring_init();                         // kiln_plugin_main, always: revoked owners lose their holds and watches
void stats_pre();                             // tick thread, every Pre: an owner that went off the tick thread
void stats_peer_changed(uint32_t machine);    // tick thread: machine's slot has another peer
void snapshot_peers();                        // tick thread: which peer stands behind each machine, now
void stats_world_stopping();
void note_send_step(uint64_t start_tsc, uint64_t end_tsc);  // tick thread, lab: one send step
bool stats_apply_hooks();                     // tick thread: the hooks follow the stats' owners and the watches; false
                                              // when a wanted hook could not be installed
bool stats_send_hooked();                     // the SendCallback and EntityWriter hooks are in
KilnResult KILN_CALL t_stats_enable(KilnOwner owner, bool on);
KilnResult KILN_CALL t_peer_stats(KilnReplPeerStats* out, uint32_t cap, uint32_t* count);
KilnResult KILN_CALL lab_hook_cost(KilnReplHookCost* out, bool reset);

// ---- the send watch and the capture (watch.cpp) ----
struct WatchCost {
    uint64_t delta_calls = 0, delta_cycles = 0, records = 0, dropped = 0;
};
void watch_init();                            // kiln_plugin_main
bool watch_active();                          // any thread: a watch or a capture needs the writer and callback hooks
// The EntityWriter and SendCallback hooks' watch part (stats.cpp, inside their guards); watch_writer_done after every
// writer call, outside the guard.
void watch_writer_before(const uint8_t* args, uintptr_t ctx, int32_t machine, uint8_t pred);
void watch_writer_after(const WriterOut* out, uint64_t result);
void watch_writer_done();
void watch_callback(const Batch* b, uintptr_t gs);  // gs: the GameServer (the slot's handle is stamped)
void watch_deliver();                         // tick thread, every Pre: the last frame's records to watches and capture
void watch_apply();                           // tick thread: hot list, rings and the delta hook follow the watches
void watch_peer_changed(uint32_t machine, uint32_t old_peer);  // tick thread
void watch_world_stopping();                  // tick thread
void watch_owner_retiring(KilnOwner owner);   // any thread
uint64_t watch_dropped(uint32_t machine, uint32_t ch);
void watch_clear_dropped();                   // tick thread, no producer running
void watch_cost(WatchCost* out);
void watch_cost_reset();
KilnResult KILN_CALL t_watch(KilnOwner owner, KilnEntity e, uint32_t peer_or_all, uint32_t direction, KilnReplWatchFn fn,
                             void* user, KilnHandle* out);
KilnResult KILN_CALL t_remove(KilnHandle h);
KilnResult KILN_CALL t_capture(KilnOwner owner, uint32_t peer, uint32_t seconds, KilnStr path);
// ---- a client's receive side (client.cpp: KILN_REPL_RECEIVE watches) ----
bool client_init();                           // kiln_plugin_main on a game client: repl.client's symbols, the client Pre
bool client_on();                             // repl.client resolved here
KilnResult client_watch(KilnOwner owner, KilnEntity e, KilnReplWatchFn fn, void* user, KilnHandle* out);
KilnResult client_remove(KilnHandle h);
void client_owner_retiring(KilnOwner owner);  // any thread
// The client's own receive counters: stats_enable / peer_stats called on a game client's main thread (the client world's
// thread, not the server world's) count what this client receives instead of what a server sends.
bool client_stats_thread();
KilnResult client_stats_enable(KilnOwner owner, bool on);
KilnResult client_peer_stats(KilnReplPeerStats* out, uint32_t cap, uint32_t* count);

// ---- the loopback harness (loopback.cpp) ----
bool lab_init();                    // kiln_plugin_main, after the features resolved: what the harness needs
void lab_ready(uint32_t side);      // on_ready: may the lab functions answer (policy "any" + kiln.net's lab port)
bool lab_allowed();
extern std::atomic<bool> g_lab_force_blank;  // lab servers: kiln/config/repl-lab.json forceBlank (recheck F; lab_pre reads it)
void lab_pre(uintptr_t world);      // tick thread, every Pre: the fakes' last frame decoded, compared, acknowledged
void lab_world_stopping();          // the server world goes: the fakes and Kiln's states with it
uint32_t lab_fake_mask();           // bit per machine
uint32_t lab_peer_of(uint32_t machine, uint8_t* flags);  // a fake's peer (kiln_repl.h "Machines and peers")
KilnResult KILN_CALL lab_add_fakes(uint32_t count, KilnReplFake* out, uint32_t cap, uint32_t* added);
KilnResult KILN_CALL lab_force_relevant(uint32_t machine, KilnEntity entity);
KilnResult KILN_CALL lab_remove_fakes();
KilnResult KILN_CALL lab_stats(KilnReplLoopbackStats* out);
KilnResult KILN_CALL lab_decoded(uint32_t machine, KilnEntity entity, uint32_t hash, uint8_t* out, uint32_t cap, uint32_t* len,
                                 uint32_t* tick);
KilnResult KILN_CALL lab_payload(uint32_t machine, KilnEntity entity, uint32_t kind, uint8_t* out, uint32_t cap, uint32_t* len,
                                 uint32_t* tick);

// ---- kiln.repl.net (since 0.2.0-dev.31; kiln_repl.h): what mods add to replication (the dossier's chapter 15) ----
// net.cpp: the table, handle routing by tag, and the lifecycle fan-out to the parts:
//   track.cpp     sidecar tracking: client-channel creates and destroy lists per peer (SendCallback, stats.cpp's
//                 want-set) and on a game client (ClientStore, client.cpp); peer_entities
//   filter.cpp    the per-peer snapshot filters (raw detour on repl/Snapshot) and the remap step's place in them
//   touch.cpp     the touch program (kiln.world's write_other on carrier components) and invalidation touches
//   remap.cpp     the item remap (fails closed)
//   messages.cpp  message hooks at the receive dispatch sites and on the session's send, inject
//   schema.cpp    the game's message codec
// Handles carry a tag in their top 16 bits: the part that owns them.
constexpr uint64_t kTagMask = 0xffffull << 48;
constexpr uint64_t kTrackTag = 0x544bull << 48;    // "TK"
constexpr uint64_t kFilterTag = 0x464cull << 48;   // "FL"
constexpr uint64_t kMessageTag = 0x4d48ull << 48;  // "MH"

void net_start();                                  // kiln_plugin_main, after observe and client resolved
void net_ready();                                  // on_ready
void net_pre(uintptr_t world);                     // tick thread, every Pre with a server world, after watch_deliver
void net_peer_changed(uint32_t machine, uint32_t old_peer);  // tick thread (snapshot_peers)
void net_peers_settled();                          // tick thread (snapshot_peers, after its changes): the filters and the remap follow the peers now
void net_world_stopping();                         // the server world goes
void net_owner_retiring(KilnOwner owner);          // any thread
uint32_t net_capabilities();                       // KILN_REPL_NET_CAP_*
extern const KilnReplNetApi kNetTable;

// track.cpp
void track_start();
uint32_t track_caps();
bool track_active();                               // any thread: SendCallback serves the track part
void track_callback(const Batch* b);               // stats.cpp's SendCallback hook, inside its guard (job thread)
void track_pre();
void track_peer_changed(uint32_t machine, uint32_t old_peer);
void track_world_stopping();
void track_owner_retiring(KilnOwner owner);
KilnResult track_remove(KilnHandle h);
KilnResult KILN_CALL t_track(KilnOwner owner, uint32_t direction, KilnReplTrackFn fn, void* user, KilnHandle* out);
KilnResult KILN_CALL t_peer_entities(uint32_t peer, KilnReplPeerEntity* out, uint32_t cap, uint32_t* count);
// track.cpp's receive side, fed by client.cpp (the game's main thread): the ClientStore hook (inside its guard) hands each
// client-channel message to track_client_store while track_client_active(); the client world's Pre delivers
// (track_client_pre) and its stop ends them (track_client_world_stopping). client_apply (client.cpp) puts the store
// hook in or takes it out after the receive watches and the receive tracks; true when it is in.
bool track_client_active();
void track_client_store(const uint8_t* msg, uint64_t size);
void track_client_pre();
void track_client_world_stopping();
bool client_apply();

// filter.cpp, touch.cpp, remap.cpp
void filter_start();
void filter_ready();
uint32_t filter_caps();
void filter_pre(uintptr_t world);
void filter_peer_changed(uint32_t machine, uint32_t old_peer);
void filter_peers_settled();                   // tick thread: the filters' and the remap's machines follow the peers now
void filter_apply_now();                       // tick thread: the hot set follows what changed (the remap's peers), before the next send step
void filter_world_stopping();
void filter_owner_retiring(KilnOwner owner);
KilnResult filter_remove(KilnHandle h);
KilnResult KILN_CALL t_filter_add(KilnOwner owner, uint32_t component_hash, const uint32_t* peers, uint32_t peer_count,
                                  uint32_t channels, int32_t priority, const uint32_t* sources, uint32_t source_count,
                                  KilnReplFilterFn fn, void* user, KilnHandle* out);
KilnResult KILN_CALL t_filter_set_peers(KilnHandle filter, const uint32_t* peers, uint32_t peer_count);
KilnResult KILN_CALL t_touch(KilnEntity e, uint32_t* out_status);
KilnResult KILN_CALL t_remap_set(const KilnReplItemSite* sites, uint32_t site_count, const uint32_t* game_ids,
                                 uint32_t game_id_count, const KilnReplItemMap* map, uint32_t map_count);
KilnResult KILN_CALL t_remap_peers(const uint32_t* peers, uint32_t peer_count);
KilnResult KILN_CALL t_remap_stats(KilnReplRemapStats* out);

// messages.cpp, schema.cpp
void messages_start();
uint32_t messages_caps();
void messages_pre();
void messages_owner_retiring(KilnOwner owner);
KilnResult messages_remove(KilnHandle h);
KilnResult KILN_CALL t_message_hook(KilnOwner owner, uint8_t channel, uint32_t directions, KilnReplMessageFn fn, void* user,
                                    KilnHandle* out);
KilnResult KILN_CALL t_message_inject(uint32_t peer, uint8_t channel, const void* data, uint32_t length);
// The Gate (lane G10): message_inject recorded as an action of repl[world].inject for kiln.repl (the old member) or the
// caller (message_inject_by); repl.cpp
KilnResult KILN_CALL t_message_inject_old(uint32_t peer, uint8_t channel, const void* data, uint32_t length);
KilnResult KILN_CALL t_message_inject_by(KilnOwner owner, uint32_t peer, uint8_t channel, const void* data, uint32_t length);
void schema_start();
uint32_t schema_caps();
// Whether bytes decode as the named message schema with the game's own decoder (review should 7: bytes Kiln lets a mod
// send or rewrite go out only when they do). false also when the schema is not known. Tick or main thread (allocates).
bool schema_check(const char* name, const uint8_t* data, uint32_t length);
KilnResult KILN_CALL t_schema_find(KilnStr name, uint32_t* out_size, uint64_t* out_schema);
KilnResult KILN_CALL t_schema_fields(uint64_t schema, KilnReplSchemaField* out, uint32_t cap, uint32_t* count);
KilnResult KILN_CALL t_schema_decode(uint64_t schema, const void* bytes, uint32_t length, void* out, uint32_t out_size);
KilnResult KILN_CALL t_schema_encode(uint64_t schema, const void* msg, uint32_t msg_size, void* out, uint32_t cap,
                                     uint32_t* out_length);

}  // namespace repl
