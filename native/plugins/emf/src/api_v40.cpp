// SPDX-License-Identifier: MIT
// The EmfApi table, v28 to v49 (EMF 0.6.3 to 0.6.22): the 54 functions EMF appended after net_peer.
//
// kiln-emf serves the whole table (1160 bytes): a mod built against any EMF header up to 0.6.22 passes
// the SDK table-size check:
// emf::init in EMF's SDK refuses a host whose table is smaller than the mod's own, whatever the mod then calls (since
// 0.6.10 a mod may pass a lower min_version and check has_vNN(), but the default is the header's whole table: EMF's
// own lua 1.43 keeps it).
// v41 (0.6.10) and v42 (0.6.11) added no function, only fields at the end of two structs: EmfMoveOrder.stuck_seconds
// (and the flag EMF_MOVE_PEACEFUL_ALL) and EmfPathResult.doors. kiln-emf's version (42 since 0.2.0-dev.28) lets a mod
// whose mod.json says "emf": 41 or 42 load. enemy_move is carried since 0.2.0-dev.31.13 (api_orders.cpp: stuck_seconds
// read when the order's size covers it; peaceful flags use synchronous native calm). Extended paths/profiles are
// carried by api_paths.cpp (kiln.queries). v46 villagers use typed native motion and replace/drop commands.
// v43 permissions use kiln.players' snapshot (below). The v44/v45/v47 block family is filled by
// api_terrain.cpp through kiln.build; spawn_facing by api_spawn.cpp through kiln.spawn. The v33 markers and v47's
// marker bar are api_markers.cpp's (kiln.markers, since 0.2.0-dev.31.13).
// v48 (0.6.20) added no function: EmfPathQuery.as_entity (plan as a given creature) and EmfPathResult's used values
// belong to path_find: api_paths.cpp accepts old prefixes and reports the native search's used values.
// v49 (0.6.22) adds no slots: creature calm/Guard planning uses native Ex slots, while enemy_move
// CLEAR uses kiln.build's building-only wall check. Unknown states/flags are never downgraded.
//
// Carried: chat_tell_ex and chat_broadcast_ex (api_game.cpp: kiln.chat's typed lines for flags 0, notices for SYSTEM,
// kiln.ui notes for the local host), world_to_screen (kiln.render's camera, below), on_hit (api_hits.cpp, fill_hits; since 0.2.0-dev.30.3),
// and since 0.2.0-dev.31.13: the seven v32 buff functions (api_buffs.cpp, fill_buffs), v35 player_view (api_view.cpp,
// fill_view), the six v33 marker functions (api_markers.cpp, fill_markers) and the six v39/v40 order functions
// (api_orders.cpp, fill_orders). fill_map (api_map.cpp) replaces the cursor/click and fog/map snapshot fallbacks;
// canvases remain unavailable (map_action: api_actions.cpp; ground_at: api_ground.cpp, kiln#142). Since
// 0.2.0-dev.32.17: v28 on_player (api_players.cpp, fill_players) and v29 item_name and game_language (api_text.cpp,
// fill_text).
//
// Safe prefix defaults (the complete api_table replaces the carried families): each answers as
// EMF's own core answers where a feature is off on a game build, so a mod meets a state it already has to handle: the
// documented failure value, out buffers cleared, `why` filled where the request has one, a request whose `size` is too
// small refused as EMF refuses it, and no callback ever called.
// One log line per mod and function says so, and the status file lists the call (state/emf.json "unsupported").
// A function leaves this file when Kiln carries it: docs/kiln/emf-parity.md has the list.
#include <intrin.h>

#include <cstdio>

#include "emf_internal.h"
#include "services/kiln_render.h"
#include "v26_model.h"

namespace kemf {

namespace {

constexpr const char* kNotYet = "not available on Kiln yet";

// In the API function itself (never in a helper): the return address names the calling mod.
#define KEMF_NOT_YET(fn) unsupported(caller_mod(_ReturnAddress()), fn, kNotYet)

void clear(char* buf, uint32_t size) {
    if (buf && size) buf[0] = 0;
}

template <size_t N>
void say_why(char (&why)[N], const char* text = kNotYet) {
    std::snprintf(why, N, "%s", text);
}

// v28 on_player: api_players.cpp; v29 item_name and game_language: api_text.cpp (since 0.2.0-dev.32.17)
// ---------------------------------------------------------------------------------------------- v30 -------------
bool api_player_character_name(EmfWorld* w, uint32_t player, char* buf, uint32_t size) {
    clear(buf, size);
    if (!w || !player || !buf || size < 2 || !g_api || !g_api->world || !g_api->on_world_thread ||
        reinterpret_cast<uintptr_t>(w) != g_api->world(KILN_WORLD_SERVER) || !g_api->on_world_thread(KILN_WORLD_SERVER)) return false;
    note_call("player_character_name");
    if (!S.players || S.players->header.size < offsetof(KilnPlayersApi, character_name) + sizeof(S.players->character_name) ||
        !S.players->character_name) {
        unsupported(caller_mod(_ReturnAddress()), "player_character_name", "kiln.players character names are not available");
        return false;
    }
    uint32_t length = 0;
    const auto rc = S.players->character_name(player, buf, size, &length);
    if (rc == KILN_OK || rc == KILN_ERR_BUFFER_TOO_SMALL) return true;
    clear(buf, size);
    if (rc == KILN_ERR_UNAVAILABLE)
        unsupported(caller_mod(_ReturnAddress()), "player_character_name", "the game custom-string reader is unavailable");
    return false;  // "false (buf = "") when it is not known"
}

// ---------------------------------------------------------------------------------------------- v31 -------------
// on_hit is carried (api_hits.cpp). Changing a hit before it lands needs a link on the game's applyHitToEntity that
// kiln-emf does not have yet: kiln.combat's hit hold is one listener's (the managed Kiln.Combat) and one step late.
bool api_on_hit_before(EmfHitBeforeCallback, void*) {
    KEMF_NOT_YET("on_hit_before");
    return false;  // "false when the hook is not available on this game build"
}

uint32_t api_hit_rule_add(const EmfHitRule*) {
    KEMF_NOT_YET("hit_rule_add");
    return 0;  // "0 when refused: ... the hook not available on this game build"
}

bool api_hit_rule_remove(uint32_t) {
    KEMF_NOT_YET("hit_rule_remove");
    return false;  // no rule has that id
}

// v32 buffs: api_buffs.cpp (fill_buffs, since 0.2.0-dev.31.13)

// ---------------------------------------------------------------------------------------------- v33 -------------
// marker_set ... marker_unsend: api_markers.cpp (fill_markers, after fill_v40).
// kiln.render, looked up at the first call. A function-local static: concurrent first callers wait for the one lookup
// (world_to_screen may be called from any thread), and the pointer never changes afterwards. Services are published
// before any mod loads, so the first call cannot come too early.
const KilnRenderApi* render_api() {
    static const KilnRenderApi* const render = []() -> const KilnRenderApi* {
        auto* r = static_cast<const KilnRenderApi*>(g_api->service(kstr(KILN_RENDER_SERVICE), 1));
        const bool usable = r && r->header.size >= offsetof(KilnRenderApi, world_to_screen) + sizeof(void*) && r->world_to_screen;
        return usable ? r : nullptr;
    }();
    return render;
}

// A world point in display pixels with the newest camera, through kiln.render (the client; any thread). False when it
// is behind the camera, when no frame is known yet, or without kiln.render (a dedicated server, an older Kiln core);
// px and py are written only for a point on screen.
bool api_world_to_screen(double x, double y, double z, float* px, float* py) {
    const KilnRenderApi* render = render_api();
    if (!render) {
        unsupported(caller_mod(_ReturnAddress()), "world_to_screen",
                    g_side == KILN_SIDE_SERVER ? "a dedicated server draws nothing" : "kiln.render is not available");
        return false;
    }
    const double world[3] = {x, y, z};
    float out[3] = {};
    if (!render->world_to_screen(world, 0.f, 0.f, out)) return false;
    if (px) *px = out[0];
    if (py) *py = out[1];
    return true;
}

// v34: fill_map replaces map_cursor and on_map_click in the complete table, fill_actions map_action and fill_ground
// ground_at (api_ground.cpp: kiln.queries rays and water, kiln.build loading; the shroud is answered unknown).
// ---------------------------------------------------------------------------------------------- v34 -------------
bool api_map_cursor(double*, double*) {
    KEMF_NOT_YET("map_cursor");
    return false;
}

bool api_on_map_click(EmfMapClickCallback, void*) {
    KEMF_NOT_YET("on_map_click");
    return false;
}

bool api_map_action(const char*, const char*, uint32_t, EmfMapActionCallback, void*) {
    KEMF_NOT_YET("map_action");
    return false;
}

bool api_ground_at(EmfWorld*, double, double, EmfGroundCallback, void*) {
    KEMF_NOT_YET("ground_at");
    return false;  // refused at once: `cb` is not called
}

// v35 player_view, fog_at, map_markers, canvas_set, canvas_draw: api_view.cpp (fill_view, since 0.2.0-dev.31.13)

// ---------------------------------------------------------------------------------------------- v36 -------------
// remove_building: api_game.cpp (kiln.build + items/content, rarity-aware kiln.spawn pickups).

// v37-v49 paths: api_paths.cpp (fill_paths), through kiln.queries.

// ---------------------------------------------------------------------------------------------- v38 -------------
uint32_t api_door_state(EmfWorld*, uint32_t) {
    KEMF_NOT_YET("door_state");
    return EMF_DOOR_NONE;
}

bool api_door_set(EmfWorld*, uint32_t, uint32_t, uint32_t) {
    KEMF_NOT_YET("door_set");
    return false;
}

bool api_door_lock(EmfWorld*, uint32_t, uint32_t) {
    KEMF_NOT_YET("door_lock");
    return false;
}

// v39 enemy orders and v40 move orders: api_orders.cpp (fill_orders, since 0.2.0-dev.31.13).

// ---------------------------------------------------------------------------------------------- v43 -------------
// kiln.players owns the reads. Its snapshot is from the last server Pre (at most one step old; EMF reads at the call).
// EMF_PERM_KICK_BAN is "the game's admin": the BasicPlayerInfos admin bit that EMF and the game's own IsAdmin read,
// which kiln.players reports as is_admin. When that bit is known it decides KICK_BAN in both directions (a host's
// admins, and an admin the game no longer treats as one); otherwise the record's CanKickBan. The other five rights
// are the record's user-group bits. EMF's separate chat-admin list is never consulted. A known zero mask succeeds.
bool api_player_permissions(EmfWorld* w, uint32_t player, uint32_t* perms) {
    if (perms) *perms = 0;
    if (!perms || !w || !player || !g_api || !g_api->world || !g_api->on_world_thread ||
        reinterpret_cast<uintptr_t>(w) != g_api->world(KILN_WORLD_SERVER) ||
        !g_api->on_world_thread(KILN_WORLD_SERVER)) return false;
    note_call("player_permissions");
    Mod* m = caller_mod(_ReturnAddress());
    if (!S.players || S.players->header.size < offsetof(KilnPlayersApi, get) + sizeof(S.players->get) || !S.players->get) {
        unsupported(m, "player_permissions", "kiln.players permissions are not available");
        return false;
    }
    KilnPlayer p{};
    p.size = sizeof p;
    const KilnResult rc = S.players->get(player, &p);
    if (rc != KILN_OK) {
        if (rc != KILN_ERR_NOT_FOUND) unsupported(m, "player_permissions", "kiln.players could not read permissions");
        return false;
    }
    if (p.state != KILN_PLAYER_IN_GAME) return false;
    if (!(p.flags & KILN_PLAYER_HAS_PERMISSIONS)) {
        unsupported(m, "player_permissions", "this player's permissions are not known");
        return false;
    }
    const bool admin =
        (p.flags & KILN_PLAYER_HAS_ADMIN) ? p.is_admin != 0 : (p.permissions & KILN_PLAYER_CAN_KICK_BAN) != 0;
    if (admin) *perms |= EMF_PERM_KICK_BAN;
    if (p.permissions & KILN_PLAYER_CAN_ACCESS_INVENTORIES) *perms |= EMF_PERM_ACCESS_INVENTORIES;
    if (p.permissions & KILN_PLAYER_CAN_EDIT_BASE) *perms |= EMF_PERM_EDIT_BASE;
    if (p.permissions & KILN_PLAYER_CAN_EDIT_WORLD) *perms |= EMF_PERM_EDIT_WORLD;
    if (p.permissions & KILN_PLAYER_CAN_EXTEND_BASE) *perms |= EMF_PERM_EXTEND_BASE;
    if (p.permissions & KILN_PLAYER_CAN_RECEIVE_EXP) *perms |= EMF_PERM_RECEIVE_EXP;
    return true;
}

// v46 villagers: api_villagers.cpp, typed kiln.creatures facts and withdrawable GoTo commands.

}  // namespace

// chat_tell_ex and chat_broadcast_ex are filled by fill_game (api_game.cpp), on_hit by fill_hits (api_hits.cpp), the
// six marker functions by fill_markers (api_markers.cpp), on_player by fill_players (api_players.cpp), item_name and
// game_language by fill_text (api_text.cpp).
void fill_v40(EmfApi* t) {
    // on_player, item_name, game_language: fill_players and fill_text, called after this
    t->player_character_name = &api_player_character_name;
    // on_hit: fill_hits (api_hits.cpp), called after this
    t->on_hit_before = &api_on_hit_before;
    t->hit_rule_add = &api_hit_rule_add;
    t->hit_rule_remove = &api_hit_rule_remove;
    // v32 buffs: fill_buffs (api_buffs.cpp), called after this
    // marker_set, marker_remove, marker_clear, marker_types, marker_send, marker_unsend: fill_markers (api_markers.cpp)
    t->world_to_screen = &api_world_to_screen;
    t->map_cursor = &api_map_cursor;
    t->on_map_click = &api_on_map_click;
    t->map_action = &api_map_action;
    t->ground_at = &api_ground_at;
    // v35: fill_view (api_view.cpp), called after this
    // remove_building is filled by fill_game (api_game.cpp).
    // path_find, path_cancel: fill_paths (api_paths.cpp)
    t->door_state = &api_door_state;
    t->door_set = &api_door_set;
    t->door_lock = &api_door_lock;
    // enemy_order .. enemy_moving (v39, v40): fill_orders (api_orders.cpp), called after this
    t->player_permissions = &api_player_permissions;  // v43
    // v46: fill_villagers (api_villagers.cpp)
    fill_terrain(t); // v44/v45/v47; spawn_facing is filled by fill_game / fill_spawn
}

}  // namespace kemf
