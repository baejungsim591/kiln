// SPDX-License-Identifier: MIT
// World ticks: a detour on the engine's sim step, which every world (server, prediction, client) goes through.
//   Server world (kind 0; the dedicated server's, or the host's own in a client):
//     Pre : drain posted tasks, run Pre subscribers. No job of the world is running.
//     step: the original sim step.
//     Post: wait for the world's jobs (the server's step returns with grid/range-query jobs still running), then run
//           Post subscribers. Skipped entirely when nobody subscribed to Post.
//   Client and prediction worlds (kinds 2 and 1, client only, the game's main thread): the same Pre / step / Post,
//     with their own subscribers (subscribe_world) and task queues; their steps finish their own jobs.
// World lifecycle: a world "starts" at its first step (a new world pointer of that kind) and "stops" when the game
// destroys it (hook on WorldDestroy, feature "world.lifecycle"). Leaving a hosted game and hosting another gives the
// same kind a new world: services see a new session number and a new world() pointer. Before a STOPPING the core runs
// the game's WaitWorldJobs on the server world and (since 0.2.0-dev.29) the client world; the prediction world stops
// with the client world, after it (tick_drain.h, capability rows world.stop_drain.<kind>).
#pragma once
#include "common.h"
#include "tick_drain.h"
#include "tickstats_internal.h"

namespace kiln::tick {

bool install();  // needs feature "tick"; "tick.wait_jobs" for a safe Post; "world.lifecycle" for stops
bool installed();
bool lifecycle();         // world stops are seen
bool typed_install_pre(); // current thread is in authoritative (or joined client) Pre
bool on_tick_thread();    // the server world's thread
bool on_world_thread(uint32_t kind);
KilnResult last(KilnTickInfo* out);  // last server-world step
void write_stats_if_due();  // called from Post on the tick thread

// Client-side world kinds (1, 2) and world events. Handles carry kHandleTag so KilnApi.unsubscribe can route them.
inline constexpr KilnHandle kHandleTag = 1ull << 62;
KilnResult subscribe_world_tick(KilnOwner owner, uint32_t kind, int32_t phase, KilnTickFn fn, void* user,
                                KilnHandle* out);
KilnResult post_world(KilnOwner owner, uint32_t kind, KilnTaskFn fn, void* user);
// KilnApi.run_idle (since 0.2.0-dev.32.24, tick_idle.h): fn now, on this thread, while no world is live; a world's first
// step waits for it. Any thread.
KilnResult run_idle(KilnOwner owner, KilnTaskFn fn, void* user);
KilnResult subscribe_world(KilnOwner owner, KilnWorldEventFn fn, void* user, KilnHandle* out);
KilnResult remove(KilnHandle handle);
KilnResult session(KilnSessionInfo* out);
// What the core guarantees about a world kind's jobs at its STOPPING in this process (tick_drain.h); the capability rows
// world.stop_drain.<kind> say it. Any thread.
StopDrain stop_drain(uint32_t kind);
bool waits_jobs();  // WaitWorldJobs resolved (tick.wait_jobs)
// kiln.internal.tickstats (tickstats_internal.h): the core's table through which Kiln's services add sections to the
// server world's tick-stats.jsonl line. api.cpp serves it to the services' KilnApi only.
const KilnTickStatsInternalApi* tickstats_internal_table();
// kiln.internal.tickstats.host (tickstats_internal.h, since 0.2.0-dev.32.17): Kiln.Host names its slowest handler of
// a step for that world's worst step (worst.hostSlow), and kiln.content a slow part of its Pre (since 0.2.0-dev.32.25).
// api.cpp serves it to the managed host's KilnApi and the services', never the plugins'.
const KilnTickStatsHostApi* tickstats_host_table();

}  // namespace kiln::tick
