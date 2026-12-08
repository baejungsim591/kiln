// SPDX-License-Identifier: MIT
// What the two halves of kiln.queries share (queries.cpp: the ray, entities and the service; path.cpp: paths).
#ifndef KILN_QUERIES_INTERNAL_H
#define KILN_QUERIES_INTERNAL_H
#include <atomic>
#include <cstddef>

#include "kiln_api.h"
#include "services/kiln_caps.h"
#include "services/kiln_queries.h"
#include "services/kiln_world.h"

#include "grid.h"

namespace kq {

extern const KilnApi* g_api;
extern KilnOwner g_owner;
extern const KilnWorldApi* g_world;
extern const KilnCapsApi* g_caps;
extern GridLayout g_layout;          // the voxel grid's layout, when g_grid_ok
extern std::atomic<bool> g_grid_ok;  // the grid layout resolved and nothing showed it wrong

void logf(int32_t level, const char* fmt, ...);

// kiln.world's in_program (appended to its table since 0.2.0-dev.28): this thread runs a Kiln world program's update,
// a wrap stage on a game program's slice or a kiln.types system_hook callback. The world is mid-step there, also on its
// own thread, where engine jobs may use the realm's voxel scratch: a ray and a path submit refuse KILN_ERR_WRONG_THREAD,
// reason "InsideProgram". A kiln.world without the member (an older one, or none yet) answers false: the calls behave
// as before it existed.
inline bool in_program() {
    const KilnWorldApi* w = g_world;
    return w && w->header.size >= offsetof(KilnWorldApi, in_program) + sizeof w->in_program && w->in_program &&
           w->in_program() != 0;
}
inline constexpr char kInsideProgram[] = "InsideProgram";

struct Clock {
    uint32_t session = 0;
    uint64_t step = 0;
    bool world = false;
};
Clock now();
bool world_ready(const Clock& c);  // tick thread

// queries.cpp: the asking mod's frame-read budget (kiln.internal.gate); false: over its strict budget
bool frame_charge(KilnOwner owner, uint32_t reads);

// water.cpp (since 0.2.0-dev.32.14; the writes since 0.2.0-dev.32.17)
void water_resolve();       // kiln_plugin_main: sigdb
void water_ready();         // on_ready: the server update's hook
void water_world_closed();  // any thread: the server world stops
KilnResult KILN_CALL t_water(KilnOwner owner, const KilnQueryWaterRequest* request, KilnQueryWaterResult* out);
// water.cpp: the water writes (since 0.2.0-dev.32.17)
KilnResult KILN_CALL t_water_add(KilnOwner owner, const KilnQueryWaterWriteRequest* request, KilnQueryWaterWriteResult* out);
KilnResult KILN_CALL t_water_remove(KilnOwner owner, const KilnQueryWaterWriteRequest* request, KilnQueryWaterWriteResult* out);
KilnResult KILN_CALL t_water_clear_box(KilnOwner owner, const KilnQueryWaterBoxRequest* request, KilnQueryWaterWriteResult* out);

// ground.cpp: the playable area and the shroud (kiln#142 G2)
void ground_resolve();       // kiln_plugin_main: sigdb
void ground_ready();         // on_ready: kiln.types and the reset-box setter's hook
void ground_world_closed();  // any thread: the server world stops
KilnResult KILN_CALL t_playable_bounds(KilnQueryPlayableBounds* out);
KilnResult KILN_CALL t_shroud_sample(KilnOwner owner, const KilnQueryShroudRequest* request, KilnQueryShroudResult* out);

KilnResult KILN_CALL t_path_submit_ex(KilnOwner, const KilnQueryPathRequestEx*, KilnQueryPathAdmissionEx*);
KilnResult KILN_CALL t_path_poll_ex(KilnOwner, KilnQueryPathUpdate*, KilnQueryPathPlan*, KilnQueryPathStep*, uint32_t, uint32_t*);

// doors.cpp: reflected directional doors and owner/world-qualified persisted holds.
void doors_ready();
void doors_closed();
void doors_shutdown();
KilnResult KILN_CALL t_door_bind(KilnOwner, KilnStr);
KilnResult KILN_CALL t_door_state(KilnEntity, KilnQueryDoor*);
KilnResult KILN_CALL t_door_set(KilnOwner, KilnEntity, uint32_t, uint32_t);
KilnResult KILN_CALL t_door_lock(KilnOwner, KilnEntity, uint32_t);
KilnResult KILN_CALL t_door_release_owner(KilnOwner);

// path.cpp
void path_resolve();                       // kiln_plugin_main: sigdb
void path_ready();                         // on_ready: the world program
void path_world_closed(uint32_t session);  // any thread
KilnResult KILN_CALL t_path_submit(KilnOwner owner, const KilnQueryPathRequest* request, KilnQueryPathAdmission* out);
KilnResult KILN_CALL t_path_cancel(KilnOwner owner, uint64_t request);
KilnResult KILN_CALL t_path_poll(KilnOwner owner, KilnQueryPathUpdate* update, KilnQueryPathPoint* points, uint32_t capacity, uint32_t* needed);
KilnResult KILN_CALL t_path_retire(KilnOwner owner);

}  // namespace kq
#endif
