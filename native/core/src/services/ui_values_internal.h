// SPDX-License-Identifier: MIT
// kiln.ui.values inside kiln-core: what its files share (abi/services/kiln_ui_values.h is the public table).
//
//   ui_values.cpp          the table, the owner registry (quotas, ordered provider lists, faults), the value chain
//   ui_values_text.cpp     the process-lifetime text store
//   ui_values_bars.cpp     the item detail bar and the slot bar (mids before the game draws a temporary Bar)
//   ui_values_update.cpp   the player-UI update: HUD pairs, the held item, the pre-provider stage (below)
//   ui_values_changes.cpp  change publication: identities, the 4096-entry cache, Added/Updated/Removed/Evicted/Reset
//   ui_values_slots.cpp    the drawn slots of each completed UI frame (copy_slots, subscribe_slots)
//   ui_values_gemforge.cpp the copied GEMS candidate list and selection context
//   ui_values_sockets.cpp  gems.sockets: the Gem Forge lists' category masks widened for sockets on other gear
//   ui_values_sources.cpp  ui.gemforge.sources: a server's offered chest gems in the GEMS grid
//   ui_values_lines.cpp    tooltip lines collected at the item detail view, the details window's snapshots
//   ui_values_tooltip.cpp  native lines drawn inside the game's item detail view (ui.tooltip.lines), stat numbers
//                          scaled in it (ui.tooltip.values), and the tooltip probe for the guided client session
//   ui_values_inventory.cpp kiln.ui.inventory: slot clicks (kiln.ui presses hit-tested on the slot frames), slot_at,
//                          the units-to-pixels mapping, the backpack/chest screen view (v2)
//   ui_values_service.cpp  the production environment (owners, kiln.caps, sigdb, kiln.hooks, kiln.client, kiln.ui),
//                          the SEH guards and the service's registration with the core
//
// Everything but ui_values_service.cpp is plain C++ over Env below, so native/core/tests/ui_values_test.cpp builds it
// with the host compiler against fakes.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "services/kiln_hooks.h"
#include "services/kiln_ui_inventory.h"
#include "services/kiln_ui_item_detail.h"
#include "services/kiln_ui_slots.h"
#include "services/kiln_ui_snapshot.h"
#include "services/kiln_ui_tints.h"
#include "services/kiln_ui_chest.h"
#include "services/kiln_map.h"
#include "services/kiln_native_image.h"
#include "services/kiln_ui_hudline.h"
#include "services/kiln_ui_gamehud.h"
#include "services/kiln_ui_screenrows.h"
#include "services/kiln_ui_confirm.h"
#include "services/kiln_ui_entity_screens.h"
#include "services/kiln_ui_values.h"

namespace kiln::uivalues {

// ---- limits (chapter 05a §5.1, §5.2) ----
inline constexpr uint32_t kValueKinds = 6;             // KUI_DETAIL .. KUI_MANA
inline constexpr uint32_t kRegistrationsPerMod = 128;  // value, line, slot and change subscriptions together
inline constexpr uint32_t kFaultLimit = 5;             // consecutive faults that remove a registration
inline constexpr size_t kTextMaxBytes = 4096;          // one string, without the NUL
inline constexpr size_t kCallbackTextBytes = 64 * 1024;
inline constexpr uint64_t kModTextBudget = 8ull << 20;
inline constexpr uint64_t kGlobalTextBudget = 64ull << 20;
inline constexpr uint32_t kGlobalStrings = 65536;
inline constexpr uint64_t kEntryOverhead = 1 + 64;  // charged per string on top of its bytes
inline constexpr uint64_t kMembershipCharge = 16;   // charged per mod holding a string
inline constexpr double kNewStringsPerSecond = 64;  // per mod
inline constexpr double kNewStringsBurst = 128;

// Registration lists: the value kinds (KilnUiValueKind), then these.
enum : uint32_t { kListLines = kValueKinds, kListSlots, kListChanges, kListGemForge, kListValues, kListClicks, kListTints, kListChest, kListMap, kLists };

// The capability row of a list ("ui.values.hud" for the three HUD kinds).
const char* row_of(uint32_t list);

// ---- what the service takes from its host (production: ui_values_service.cpp; host tests: fakes) ----
struct ClientNow {
    uint32_t local_player = 0;  // kiln.client's local player, 0 = none
    uint64_t session = 0;       // client worlds since boot
    uint64_t step = 0;          // client-world steps since boot
};
namespace text { struct GameText; }
struct Env {
    std::string (*owner_name)(KilnOwner) = nullptr;  // the stable mod id ("mod:<id>", "native:<id>")
    bool (*owner_alive)(KilnOwner) = nullptr;
    uint64_t (*registry_version)() = nullptr;  // moves when an owner is revoked
    double (*now_ms)() = nullptr;              // monotonic milliseconds (text rate)
    uint64_t (*tick_ms)() = nullptr;           // GetTickCount64 (capture times)
    bool (*client_side)() = nullptr;
    bool (*layout_supported)() = nullptr;  // private UI layout measured for this client image
    bool (*row_available)(const char* name) = nullptr;              // kiln.caps shows the row available
    void (*row_off)(const char* name, const char* text) = nullptr;  // reports the row unavailable (faulted)
    bool (*client)(ClientNow* out) = nullptr;
    bool (*screen)(KilnUiScreen* out) = nullptr;                 // kiln.ui's last completed screen
    bool (*read)(void* dst, uintptr_t src, size_t n) = nullptr;  // game memory, guarded
    bool (*write)(uintptr_t dst, const void* src, size_t n) = nullptr;
    bool (*symbol)(const char* name, uintptr_t* out) = nullptr;
    bool (*constant)(const char* name, int64_t* out) = nullptr;
    // priority: higher runs first (outer); kiln.ui's own links are at 0
    KilnResult (*hook_raw)(uintptr_t target, const char* label, int32_t priority, void* fn, void** original) = nullptr;
    KilnResult (*hook_mid)(uintptr_t target, const char* label, KilnMidFn fn) = nullptr;
    // A provider called under a structured-exception guard: false = it faulted (*rc untouched).
    bool (*call_value)(KilnUiValueFn fn, const KilnUiProviderContext* c, const KilnUiItemView* v,
                       const KilnUiBarValue* in, KilnUiBarEdit* e, void* user, KilnResult* rc) = nullptr;
    bool (*call_changed)(KilnUiValueChangedFn fn, const KilnUiValueChange* c, void* user) = nullptr;
    bool (*call_lines)(KilnUiLinesFn fn, const KilnUiProviderContext* c, const KilnUiItemView* v, KilnUiLineWriter* w,
                       void* user, KilnResult* rc) = nullptr;
    bool (*call_slots)(KilnUiSlotsFn fn, const KilnUiSlotsFrame* f, const KilnUiVisibleSlot* s, uint32_t n,
                       void* user) = nullptr;
    bool (*call_slots_v2)(KilnUiSlotsFnV2, const KilnUiSlotsFrame*, const KilnUiVisibleSlotV2*, uint32_t, void*) = nullptr;
    // fn(frame) on the UI thread after every completed game UI frame (kiln.ui's subscribe_ui_tick); false = none
    bool (*subscribe_frames)(void (*fn)(uint64_t frame, void* user), void* user) = nullptr;
    void (*log)(int level, const char* text) = nullptr;
    // the Gate (lane G15, ui_gate.cpp): a call this service performed for `owner` (its kind localUi's actions: 0 provider,
    // 1 gemForge, 2 closeDetails), recorded per (action, mod); null in hosts without the Gate (the tests)
    void (*gate_noted)(KilnOwner owner, uint32_t action, const char* source) = nullptr;
    bool (*gemforge_abi)() = nullptr;  // sigdb's measured Win64 fingerprint
    // n bytes of the exe file's code at a live address (sigdb::file_bytes): false on sigdb's live fallback or outside
    // .text. ui.gemforge.sources proves its call sites with it (the call's target, live bytes = the file's).
    bool (*file_bytes)(uintptr_t at, uint8_t* out, size_t n) = nullptr;
    // Kiln's immutable item catalog: 1 known (category set), 0 not in it (a mod's item while its mod is not loaded,
    // a placeholder), -1 no catalog.
    int (*item_category)(uint32_t item, uint8_t* category) = nullptr;
    bool (*call_gemforge)(KilnUiGemForgeFn, const KilnUiGemForgeFrame*, const KilnUiGemForgeCandidate*, uint32_t,
                         void* user) = nullptr;
    // ---- native tooltip lines (ui_values_tooltip.cpp) ----
    // Builds and draws one game text line as TextDraw says, under a structured-exception guard: false = it faulted.
    // *node = the line's UI node (for its layout rectangle; 0 when unknown).
    bool (*draw_text)(const struct TextDraw* d, uintptr_t* node) = nullptr;
    // The last layout rectangle of a UI node through the game's UiNodeRect (fn), guarded; false = faulted or none.
    bool (*node_rect)(uintptr_t fn, uintptr_t node, float out[4]) = nullptr;
    bool (*key_down)(uint32_t vk) = nullptr;  // the key is held now (the probe's phase key)
    uint32_t (*thread_id)() = nullptr;
    // A sigdb feature resolved on this build and not held by the client gate (usable before kiln.caps has rows).
    bool (*feature_open)(const char* name) = nullptr;
    bool (*call_scale)(KilnUiScaleFn fn, const KilnUiProviderContext* c, const KilnUiItemView* v, float* scale,
                       void* user, KilnResult* rc) = nullptr;
    // kiln.inventory (0.2.0-dev.30): kiln.ui's subscribe_pointer_press with the service's owner (false: not there, too
    // old, refused); a click subscriber called under a structured-exception guard; the cursor in the game window's
    // client pixels with the client area's size (false: no game window in front).
    bool (*subscribe_pointer)(KilnUiPointerFn fn, void* user) = nullptr;
    bool (*call_click)(KilnUiSlotClickFn fn, const KilnUiSlotClick* c, void* user) = nullptr;
    bool (*cursor_client)(float* x, float* y, float* width, float* height) = nullptr;
    // kiln.inventory v2: kiln.ui's screen_target (the entity a chest, chest-style or factory screen is about, of its last
    // completed UI frame; 0 = none, an older kiln.ui, the constant not resolved).
    uint32_t (*screen_target)() = nullptr;
    bool (*call_tint)(KilnUiTintFn, const KilnUiItemView*, uint32_t*, void*, KilnResult*) = nullptr;
    bool (*draw_chest)(uintptr_t, const text::GameText*, bool*) = nullptr;
    bool (*call_chest)(KilnUiChestFn, const KilnUiChestPress*, void*, KilnResult*) = nullptr;
    // ---- kiln.ui.hudline (ui_native_hudline.cpp, 0.2.0-dev.31.35) ----
    // fn(a, b) of the game under a structured-exception guard, *rax its return; false = it faulted.
    bool (*call_game)(uintptr_t fn, uintptr_t a, uintptr_t b, uint64_t* rax) = nullptr;
    // One of Kiln's rows in the +XP column, drawn as HudLineDraw says, under a structured-exception guard: false = it faulted.
    bool (*draw_hud_line)(const struct HudLineDraw* d) = nullptr;
    // ---- kiln.ui.confirm (ui_native_confirm.cpp, 0.2.0-dev.32.2) ----
    // The game's confirmation renderer fn(answer, title, body, yes, no) under a structured-exception guard, *keep its
    // answer (true: still open); false = it faulted.
    bool (*call_confirm)(uintptr_t fn, uint8_t* answer, const text::GameText* title, const text::GameText* body,
                         const text::GameText* yes, const text::GameText* no, bool* keep) = nullptr;
    // A question's done callback under a structured-exception guard: false = it faulted.
    bool (*call_confirm_done)(KilnUiConfirmDoneFn fn, const KilnUiConfirmResult* result, void* user) = nullptr;
    // fn(frame, user) on the UI thread after every completed game UI frame: a subscription of its own on kiln.ui's
    // subscribe_ui_tick, never removed; false = kiln.ui is not there (yet), too old, or refused.
    bool (*subscribe_ui_tick)(void (*fn)(uint64_t frame, void* user), void* user) = nullptr;
    // The running executable's SHA-256 is this one (lowercase hex).
    bool (*image_is)(const char* sha256) = nullptr;
    // The running exe has a verified build record (KilnBuildInfo.verified, boot's answer): what qualifies a build for
    // kiln.ui.confirm's dialog contract (its holds keep ui.confirm off where the contract is not checked)
    bool (*build_verified)() = nullptr;
    // sigdb::qualified (0.2.0-dev.32.6): the running build is one the feature was measured on and each of its measured
    // values is that build's (the feature's sigdb qualification); else false and why.
    bool (*qualified)(const char* feature, std::string* why) = nullptr;
    // ---- kiln.ui.entityscreens (ui_native_entity_screens.cpp, 0.2.0-dev.32.2) ----
    // The game's HUD screen setter fn(play, screen) under a structured-exception guard; false = it faulted.
    bool (*call_screen_setter)(uintptr_t fn, uintptr_t play, uint8_t screen) = nullptr;
    // A request's done callback under a structured-exception guard: false = it faulted.
    bool (*call_entity_screen_done)(KilnUiEntityScreenDoneFn fn, const KilnUiEntityScreenResult* result,
                                    void* user) = nullptr;
    // v2 (0.2.0-dev.32.3): the link's question to the server under a structured-exception guard, *sent its answer;
    // false = it faulted.
    bool (*call_entity_screen_ask)(KilnUiEntityScreenAskFn fn, uint64_t id, uint32_t target, uint32_t screen, void* user,
                                   uint32_t* sent) = nullptr;
    // v2's client view of the press rules (review-es2): the client world (0 = none); its components (GetComponent:
    // dynamic, GetTemplateComponent: template data) and singletons, guarded (0 = none or faulted); the game's
    // PlayerPermissions(&out, id, infos) under a structured-exception guard (false = it faulted).
    uintptr_t (*client_world)() = nullptr;
    uintptr_t (*component)(uintptr_t world, uint32_t hash, uint32_t entity) = nullptr;
    uintptr_t (*template_component)(uintptr_t world, uint32_t hash, uint32_t entity) = nullptr;
    uintptr_t (*singleton)(uintptr_t world, const char* name) = nullptr;
    bool (*call_permissions)(uintptr_t fn, uint32_t id, uintptr_t infos, uint8_t* out) = nullptr;
    // v3 (ui_native_entity_nav.cpp, 0.2.0-dev.32.16, kiln#181): the game's tab-list push fn(list, entry) under a
    // structured-exception guard, *rax its return (the pushed entry, 0: not pushed); false = it faulted. A navigation
    // session's event callback under a structured-exception guard: false = it faulted.
    bool (*call_entity_nav_push)(uintptr_t fn, uintptr_t list, const void* entry, uint64_t* rax) = nullptr;
    bool (*call_entity_nav_event)(KilnUiEntityNavEventFn fn, const KilnUiEntityNavEvent* event, void* user) = nullptr;
    // ---- kiln.map v2 (ui_map.cpp, 0.2.0-dev.32.11, GitHub issue 178) ----
    // keen::HudScreenType's value of `name` on the running build (kiln.types by name); -1 = not there (no kiln.types).
    int64_t (*hud_value)(const char* name) = nullptr;
    // An own field of the game's struct `type` by name on the running build (kiln.types): its offset and its type's size;
    // false = not there (no kiln.types, no such type or field). kiln.ui.entityscreens' client view (0.2.0-dev.32.16).
    bool (*type_field)(const char* type, const char* field, uint64_t* offset, uint32_t* size) = nullptr;
    // The game's toggleHudScreen fn(ctx, type) under a structured-exception guard; false = it faulted.
    bool (*call_map_toggle)(uintptr_t fn, uintptr_t ctx, uint8_t type) = nullptr;
    // A map request's done callback under a structured-exception guard: false = it faulted.
    bool (*call_map_done)(KilnMapDoneFn fn, const KilnMapResult* result, void* user) = nullptr;
    // map-178-center: the map's own focus fn(view, point, cursor) (ui/MapViewFocus; point: 2 floats, the map's metres)
    // under a structured-exception guard; false = it faulted.
    bool (*call_map_focus)(uintptr_t fn, uintptr_t view, const float* point, bool cursor) = nullptr;
    // kiln.map v3: the game's FogDiscover fn(fow, xz, range) (the next of Kiln's link: the game's own code) under a
    // structured-exception guard; false = it faulted.
    bool (*call_fog)(uintptr_t fn, uintptr_t fow, const float* xz, float range) = nullptr;
    // ---- kiln.ui.screenrows (ui_native_screenrows.cpp, 0.2.0-dev.32.15) ----
    // Every feature sigdb defines for this side (resolved or not); a screen is the feature ui.screen_rows.<name>.
    std::vector<std::string> (*features)() = nullptr;
    // A mid hook whose handler gets `user` (kiln.hooks' own user pointer).
    KilnResult (*hook_mid_user)(uintptr_t target, const char* label, KilnMidFn fn, void* user) = nullptr;
    // One of Kiln's value rows, drawn as ScreenValueDraw says, under a structured-exception guard: false = it faulted.
    bool (*draw_screen_value)(const struct ScreenValueDraw* d) = nullptr;
    // One of Kiln's action rows: the game's menu entry fn(label, 1, 0) under a structured-exception guard, *pressed its
    // activation; false = it faulted.
    bool (*draw_screen_action)(uintptr_t entry, const text::GameText* label, bool* pressed) = nullptr;
    // ---- kiln.map v4 (ui_map_layers.cpp, kiln#184): map layers ----
    // The game's sub-layer push fn(scratch, sub) or pop fn(scratch) (sub ignored) under a structured-exception guard;
    // false = it faulted.
    bool (*call_map_sublayer)(uintptr_t fn, void* scratch, uint8_t sub, bool push) = nullptr;
    // The game's DrawImageSubUv fn(widget, rect, id, uv0, uv1, colour) under a structured-exception guard; false = it
    // faulted.
    bool (*call_map_image)(uintptr_t fn, const void* widget, const float* rect, uint32_t id, uint64_t uv0, uint64_t uv1,
                           uint64_t colour) = nullptr;
    // A map layer's draw callback / its release callback under a structured-exception guard: false = it faulted.
    bool (*call_map_layer)(KilnMapLayerDrawFn fn, const KilnMapLayerFrame* frame, void* user) = nullptr;
    bool (*call_map_layer_release)(KilnMapLayerReleaseFn fn, void* user) = nullptr;
    // kiln-ui's native images (kiln.ui.native_image v1, Kiln-internal): null until kiln-ui published its table.
    const KilnNativeImageApi* (*native_image)() = nullptr;
    // kiln.map v4's draw-pass trace is switched on (KILN_MAP_LAYERS_TRACE or kiln.json "mapLayersTrace"); null: off.
    bool (*map_trace)() = nullptr;
};
const KilnUiTintsApi* tints_table();
const KilnUiChestApi* chest_table();
// kiln.map v1 (ui_map.cpp): the world map's view of each UI frame (list kListMap: its installer, row map.view)
const KilnMapApi* map_table();
void map_reset_for_tests();  // reset_for_tests() and the map's own state (host tests only)
void map_owner_retired(KilnOwner owner);  // kiln.map v2: its requests go without a call
// kiln.map v3 (ui_map_native.cpp, 0.2.0-dev.32.13, lane gel-native-map): the explored map and the zoom steps.
struct MapZoomFields {  // the view block's zoom fields (sigdb map.zoom, ui_map.cpp's ZoomLayout)
    int64_t step_count = 0, steps = 0, index = 0;
    uint32_t room = 0;  // scales the view has room for
};
bool map_native_ensure();     // ui_map.cpp's map_ensure (the plan; the hooks wait for the tick)
bool map_installed();         // the hooks are in (the tick ran the installer and it took)
uint32_t map_zoom_room();     // map.zoom's room for scales now, 0 off
void map_native_plan();       // plan_map, after the control's plan
void map_native_hook();       // install_map, after the control's mids
void map_native_frame_begin(); // GameUiFrame: the marker-cache revision this frame must show
void map_native_frame_end();   // only a frame that reached the cache rebuild consumes the revision
KilnResult KILN_CALL map_invalidate_markers(uint32_t request);
void map_native_tick(bool installed);  // every post-frame UI tick after the install (the main thread)
void map_native_draw(uintptr_t view, const MapZoomFields& f);  // MapCanvasDraw after the game drew the map
void map_native_owner_retired(KilnOwner owner);
void map_native_reset_for_tests();
// kiln.map v4 (ui_map_layers.cpp, kiln#184 lane b): map layers. ui_map.cpp calls these from its plan, its install, its
// frame link and its MapCanvasDraw link; the slots fill the v4 part of the table.
struct MapLayerDraw {           // one drawing call of the map (MapCanvasDraw's link, after the game drew the map)
    uintptr_t scope = 0;        // MapCanvasDraw's mapScaled scope: the widget Kiln draws with
    const KilnMapView* view = nullptr;  // this frame's view (OPEN | CLIP; PIXELS when known)
    uint32_t screen = 0;        // KILN_MAP_SCREEN_*
};
void map_layers_plan(bool clip);   // plan_map: map.layers' sites and values (inst_mu; nothing patched)
void map_layers_hook(bool clip);   // install_map, after the view's links went in: layers draw from now on
void map_layers_frame();           // GameUiFrame's link (the UI thread): the thread, a world change
bool map_layers_drawing();         // the service is on and a layer is visible (the draw link's early out)
void map_layers_draw(const MapLayerDraw& d);
void map_layers_owner_retired(KilnOwner owner);
// kiln.map v4's draw-pass trace (ui_map_layers.cpp, kiln#184; docs/kiln/services/map.md "Diagnosing a layer that never
// draws"): off unless Env::map_trace says so. ui_map.cpp's links report what each stage of a UI frame saw, all on the UI
// thread; one block of kiln.log lines per map screen (M map, menu tab), rate-limited, comes out of map_trace_frame_end.
// Nothing here touches the game, and a frame with the trace off costs one atomic load per call.
bool map_trace_on();
void map_trace_frame_begin();  // GameUiFrame's link, before the game's frame
// MapCenteringOpen's mid: the node's rectangle (and its parent node's, when readable) as read, and whether it is a clip
void map_trace_centering(bool read, const float rect[4], bool parent_read, const float parent[4], bool clip);
void map_trace_link(bool first, bool view_ok);  // MapCanvasDraw's link: called; the first call's view read was valid
void map_trace_gate(bool view_ok, bool clip);   // the link's gate before map_layers_draw: why it stops, or that it passes
enum ClipSource : uint8_t { kClipNone, kClipNode, kClipParent, kClipAncestor, kClipWindow };  // what map layers clip to
struct MapTraceEnd {
    bool drawn = false;            // MapCanvasDraw's link ran in this frame (the map drew)
    uint32_t screen = 0;           // KILN_MAP_SCREEN_*
    bool hud_map_no_link = false;  // the HUD says the M map shows, the link did not run
    bool window_ok = false;        // the UI system's mapping is known: window = the game window in UI units
    float window[4] = {};
    float canvas[2] = {};
    ClipSource clip_src = kClipNone;  // where the rectangle map layers clip to came from, and that rectangle
    float clip_used[4] = {};
};
void map_trace_frame_end(const MapTraceEnd& e);  // after the game's frame: merge, and write a block when it is time
void map_layers_reset_for_tests();
bool map_refused();                // kiln.map's hooks are off for the process (map_ensure refused them)
KilnResult KILN_CALL map_layer_create(KilnOwner owner, const KilnMapLayerDesc* desc, KilnMapLayerDrawFn draw,
                                      KilnMapLayerReleaseFn release, void* user, KilnHandle* out);
KilnResult KILN_CALL map_layer_update(KilnHandle layer, const KilnMapLayerDesc* desc);
KilnResult KILN_CALL map_layer_destroy(KilnHandle layer);
KilnResult KILN_CALL map_layer_draw_tile(const KilnMapLayerFrame* frame, uint64_t key, const KilnMapWorldBounds* bounds,
                                         uint32_t* tile);
KilnResult KILN_CALL map_layer_supply(KilnHandle layer, uint64_t generation, uint64_t key, uint32_t width,
                                      uint32_t height, const uint8_t* rgba8, uint64_t bytes, uint32_t stride,
                                      uint32_t* status, uint32_t* why);
KilnResult KILN_CALL map_layer_release_tile(KilnHandle layer, uint64_t key);
KilnResult KILN_CALL map_layer_clear(KilnHandle layer);
KilnResult KILN_CALL map_layer_info(KilnHandle layer, KilnMapLayerInfo* out);
KilnResult KILN_CALL map_fog(KilnMapFog* out);
KilnResult KILN_CALL map_fog_extent(KilnMapFogExtent* out);
KilnResult KILN_CALL map_fog_read(uint32_t column, uint32_t row, uint32_t width, uint32_t height, uint8_t* out,
                                  uint32_t stride);
KilnResult KILN_CALL map_fog_reveal(KilnOwner owner, const KilnMapReveal* req, KilnMapDoneFn done, void* user,
                                    uint64_t* id);
KilnResult KILN_CALL map_fog_range(KilnOwner owner, float scale);
KilnResult KILN_CALL map_zoom_steps(KilnOwner owner, const float* scales, uint32_t count);
const KilnUiHudLineApi* hudline_table();
void KILN_CALL hudline_world_event(const KilnWorldEvent* event, void*);
void hudline_reset_for_tests();
size_t hudline_texts_for_tests();  // the texts kiln.ui.hudline keeps for the game now
// kiln.ui.gamehud v1 (ui_native_gamehud.cpp, 0.2.0-dev.32.13): Kiln.Ui's GameHints in the game's key-hint bar, the game
// compass's layout for GameCompass
const KilnUiGameHudApi* gamehud_table();
// kiln.ui.screenrows v1 (ui_native_screenrows.cpp, 0.2.0-dev.32.15): mods' rows on the game's own screens
const KilnUiScreenRowsApi* screenrows_table();
void screenrows_owner_retired(KilnOwner owner);  // its rows and presses go
void screenrows_reset_for_tests();
// kiln.ui.confirm v1 (ui_native_confirm.cpp, 0.2.0-dev.32.2): the game's confirmation dialog for a mod's question
const KilnUiConfirmApi* confirm_table();
void confirm_boot();                         // init: the row off where the dialog cannot be (a build not measured)
void confirm_owner_retired(KilnOwner owner);  // its questions go without a call
void confirm_reset_for_tests();
// kiln.ui.entityscreens v2 (ui_native_entity_screens.cpp, v1 0.2.0-dev.32.2, v2 0.2.0-dev.32.3): a game screen about an
// entity for the local player (an NPC's or a station's crafting screen; a chest, factory or altar after the server's yes)
const KilnUiEntityScreensApi* entity_screens_table();
void entity_screens_boot();                         // init: the row off where it cannot be (a build not measured)
void entity_screens_owner_retired(KilnOwner owner);  // its requests go without a call
void entity_screens_reset_for_tests();
// What a navigation session (v3) needs of the open path (ui_native_entity_screens.cpp): it is on or scheduled (else why
// not), the kinds request() takes (after a yes from entity_screens_ensure), it went off for the session (and why), Kiln's
// HudScreenType of a kind (0: none), and request() for a session's switch (told at the ask: entity_nav_asked).
bool entity_screens_ensure(std::string* why);
uint32_t entity_screens_kinds();
bool entity_screens_off(std::string* why);
uint8_t entity_screen_hud(uint32_t kind);
KilnResult entity_screens_request_for(KilnOwner owner, KilnEntity target, uint32_t screen, KilnUiEntityScreenDoneFn done,
                                      void* user, uint64_t* id, uint64_t nav);
// kiln.ui.entityscreens v3 (ui_native_entity_nav.cpp, 0.2.0-dev.32.16, kiln#181): a mod's navigation session over an NPC's
// or a station's crafting screen (the table's nav_* members).
KilnResult KILN_CALL entity_nav_status(KilnUiEntityNavStatus* out);
KilnResult KILN_CALL entity_nav_begin(KilnOwner owner, KilnEntity target, uint32_t screen, const KilnUiEntityNav* nav,
                                      KilnUiEntityNavEventFn events, void* user, uint64_t* session);
KilnResult KILN_CALL entity_nav_set(KilnOwner owner, uint64_t session, const KilnUiEntityNav* nav);
KilnResult KILN_CALL entity_nav_switch(KilnOwner owner, uint64_t session, KilnEntity target, uint32_t screen,
                                       KilnUiEntityScreenDoneFn done, void* user, uint64_t* id);
KilnResult KILN_CALL entity_nav_end(KilnOwner owner, uint64_t session);
// The player-UI update's merge point, before the open path's own work (`before`: a shown session's close only) and after
// it. Answers the session that ended CLOSED in it (0: none): the open path drops that session's switches not asked yet.
uint64_t entity_nav_update(uintptr_t play, bool before);
// A shown source whose crafting component disappeared must first get the game's target maintenance (after the merge),
// not be replaced by a queued switch in that same update. No session or not shown yet: nothing to wait for.
bool entity_nav_source_ready(uintptr_t play, uint64_t session);
bool entity_nav_owns(KilnOwner owner, uint64_t session);  // the owner's session is open (open path lock held)
void entity_nav_asked(uint64_t session, uint32_t target, uint32_t kind);  // a session's switch was asked (open path lock held)
void entity_nav_boot();  // init: the row off where it cannot be (a server is not; a client build not measured)
void entity_nav_owner_retired(KilnOwner owner);  // its session ends without a call
void entity_nav_reset_for_tests();
Env& env();
void logf(int level, const char* fmt, ...);

// ---- the registry ----
struct Provider {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    std::string mod;  // stable mod id at registration (quotas and text are charged to it)
    uint32_t list = 0;
    uint32_t item = 0;  // 0 = any nonempty item
    uint32_t flags = 0;  // lines: KilnUiNativeLinesFlags (tooltip_lines_native)
    void* fn = nullptr;
    void* user = nullptr;
    KilnUiTextId label = 0; // permanent native chest caption, set before publication
    uint64_t seq = 0;  // accepted registration order
    std::atomic<bool> live{true};
    std::atomic<uint32_t> faults{0};   // consecutive
    std::atomic<uint32_t> refusal{0};  // the last refusal reason logged (once per transition)
};
using ProviderList = std::vector<std::shared_ptr<Provider>>;

// Adds a registration after the caller checked the arguments. KILN_OK with out->ok = 0 and KUI_REGISTRATION_BUDGET
// when the mod holds 128; KILN_ERR_REVOKED for a retired owner.
KilnResult add(KilnOwner owner, uint32_t list, uint32_t item, void* fn, void* user, KilnUiRegistration* out,
               uint32_t flags = 0, std::string_view caption = {});
KilnResult remove(KilnHandle h);
// The live providers of a list in registration order, as one immutable snapshot (changes made while a dispatch holds
// it apply to the next one). Never null.
std::shared_ptr<const ProviderList> providers(uint32_t list);
bool any(uint32_t list);              // lock-free: false = nothing registered (the hot path's early out)
uint64_t providers_revision(uint32_t list);  // changes even when a remove/add leaves the count equal
size_t active(std::string_view mod);  // registrations the mod holds (tests)
void owner_retired(KilnOwner owner);  // core owner-retiring notification: flags old dispatch snapshots dead
bool provider_live(const Provider& p);

// A fault of `p` (SEH, invalid edit, KILN_ERR_INTERNAL): the fifth in a row removes it.
void fault(Provider& p, const char* what);
// An accepted edit or a pass-through.
void succeeded(Provider& p);
// A refusal: logged once per reason transition, never a fault.
void refused(Provider& p, uint32_t reason);

// A kind's hooks: installed once, when the first provider of the kind registers and its row is available. Each kind's
// file registers its installer; false = the kind stays unavailable (its row is reported off).
using Installer = bool (*)(uint32_t list);
void set_installer(uint32_t list, Installer fn);
bool ensure_installed(uint32_t list);
void disable_kind(uint32_t list, const char* why);

// ---- the value chain ----
// Runs the providers of `kind` matching view.item over `game` in order and returns the accumulated value. Writes no
// game memory. A nested chain on the same thread (a provider reaching game UI code) passes through.
struct ChainStamp {
    uint64_t session = 0, frame = 0, step = 0;
};
KilnUiBarValue run_chain(uint32_t kind, const KilnUiItemView& view, const KilnUiBarValue& game,
                         const ChainStamp& stamp);
// Validates `e` against the kind's mask and the input; on success applies it to *acc. False = KUI_INVALID_EDIT.
bool apply_edit(uint32_t kind, const KilnUiBarEdit& e, const std::string& mod, KilnUiBarValue* acc);

// ---- tooltip lines and the details window's snapshots (ui_values_lines.cpp) ----
KilnResult tooltip_open(KilnOwner owner, KilnUiTooltipOpen* out);
KilnResult tooltip_close(KilnOwner owner);
// the Gate's views of localUi (ui_gate.cpp): live providers of every list, and whether Kiln's details window is open
uint32_t live_providers();
bool details_open();
// ui_gate.cpp: the kinds localUi and localMap (production only: the tests have no Gate)
void gate_start(KilnOwner service);                                  // init: register them (or when the Gate is up)
void gate_noted(KilnOwner owner, uint32_t action, const char* source);  // Env::gate_noted in production
KilnResult tooltip_refresh(KilnOwner owner, KilnUiTooltipOpen* out);
KilnResult tooltip_details(KilnOwner owner, uint32_t which, KilnUiTooltipDetails* out);
void lines_reset_for_tests();


// ---- visible slots (ui_values_slots.cpp) ----
KilnResult slots_copy(KilnOwner owner, uint64_t expected_session, uint64_t expected_frame, KilnUiSlotsFrame* frame,
                      KilnUiVisibleSlotV2* slots, uint32_t capacity, uint32_t* required);
void slots_reset_for_tests();
// The latest completed slot frame (immutable; null before the first). Any thread.
struct SlotsSnapshot {
    KilnUiSlotsFrame meta{};
    std::vector<KilnUiVisibleSlotV2> slots;
};
std::shared_ptr<const SlotsSnapshot> slots_latest();

// ---- kiln.ui.inventory (ui_values_inventory.cpp) ----
// Registration of any list after the caller checked its arguments (ui_values.cpp's register_in).
KilnResult register_list(KilnOwner owner, uint32_t list, uint32_t item, void* fn, void* user, KilnUiRegistration* out);
// the slots' publish, UI thread: delivers the clicks pressed since the last frame; a click of another client session
// than this frame's (the world was left in between) is dropped
void clicks_frame_published(uint64_t session);
bool pointer_screen(const KilnUiScreen& s);
uint32_t panel_screen(const KilnUiScreen& s);  // KUI_VIEW_* of a screen a panel may sit beside (KUI_VIEW_NONE: none)  // the screen has a pointer: slot clicks may hit there
// units-to-pixels for a target size (0 = the game's picture: the viewport's pixels, never the canvas's units);
// false = the frame has no usable viewport. *scaled (optional): the target is not the picture's size
bool map_frame(const KilnUiSlotsFrame& m, float target_w, float target_h, float* sx, float* sy, float* ox, float* oy,
               bool* scaled = nullptr);
// the slot under (x, y) target pixels: its index, -1 = none (the last drawn wins)
int hit_slot(const SlotsSnapshot& f, float x, float y, float target_w, float target_h);
uint32_t on_pointer(const KilnUiPointerPress* p);  // what kiln.ui's press callback does (tests call it directly)
const KilnUiInventoryApi* inventory_table();
void clicks_reset_for_tests();
KilnResult gemforge_copy(KilnOwner, uint64_t, uint64_t, KilnUiGemForgeFrame*, KilnUiGemForgeCandidate*, uint32_t,
                        uint32_t*);
void gemforge_reset_for_tests();

// ---- gems.sockets: the Gem Forge's widened category masks (ui_values_sockets.cpp) ----
KilnResult sockets_set(KilnOwner owner, uint32_t category_mask);
void sockets_owner_retired(KilnOwner owner);
uint32_t sockets_effective();  // the OR over owners without Weapons (the extra bits the hooks add); 0 = vanilla
uint32_t sockets_seen();       // every extra bit applied in this process: a list built a frame ago may still hold one
void sockets_reset_for_tests();

// ---- ui.gemforge.sources: a server's offered chest gems in the GEMS grid (ui_values_sources.cpp) ----
KilnResult sources_set(KilnOwner owner, const KilnUiGemForgeSource* rows, uint32_t count, const KilnUiGemForgePayer* payers,
                       uint32_t payer_count);
KilnResult sources_state(KilnUiGemForgeSourcesState* out);
void sources_owner_retired(KilnOwner owner);
void sources_reset_for_tests();
bool gemforge_grid_hooked();  // ui.gemforge.inspect's link is on the GEMS grid (its entry is Kiln's detour now)

// ---- change publication (ui_values_changes.cpp) ----
bool changes_wanted();  // a change subscriber exists: the chains stage their results
// The final value of one chain run under its identity (the bars and the update call it after writing).
void publish_value(uint32_t kind, const KilnUiItemView& view, const KilnUiBarValue& value);
void update_done();                   // a player-UI update captured the local player (held/HUD absence counts these)
void changes_reset(uint32_t reason);  // KilnUiResetReason: one Reset at the next frame, the cache cleared
KilnResult changes_subscribe(KilnOwner owner, KilnUiValueChangedFn fn, void* user, KilnUiRegistration* out);
void changes_reset_for_tests();

// ---- game memory and sigdb through Env ----
inline bool sig_constant(const char* name, int64_t* out) { return env().constant && env().constant(name, out); }
inline bool sig_symbol(const char* name, uintptr_t* out) { return env().symbol && env().symbol(name, out) && *out; }
template <class T>
bool game_read(uintptr_t at, T* out) {
    return at && env().read && env().read(out, at, sizeof(T));
}

// ---- the item view (ui_values_bars.cpp) ----
// The ItemView prefix Kiln copies (a detail record's first bytes): a buffer size, checked where the layout is loaded
// against the build's sigdb ui/view.stride (pinned by @ui/ViewFill.fields' pattern), which refuses a build whose views
// differ (load_view_layout, ui_values_sources.cpp src_install_locked).
// kiln-game-value: sigdb ui/view.stride (checked where loaded: every reader refuses a build whose stride differs)
inline constexpr size_t kViewBytes = 0x48;
struct ViewLayout {                         // offsets inside the prefix (sigdb ui/view.*)
    int64_t page = 0, index = 0, item = 0, count = 0, pide = 0, durability = 0, durability_max = 0, fuel = 0,
            fuel_max = 0, level = 0, rarity = 0;
};
bool load_view_layout(ViewLayout* out);  // false when a constant is missing or does not fit the prefix
// Fills identity, flags and values of `v` from a copied prefix. base_flags: KUI_DETAIL_COPY for a detail record (an
// all-zero identity then makes it KUI_SYNTHETIC), 0 for a slot's or a model's view. server_entity stays 0.
void fill_view(const uint8_t* raw, const ViewLayout& layout, uint32_t base_flags, KilnUiItemView* v);
void complete_slot_view(KilnUiItemView* v);  // size, divisor and current client/screen metadata, UI thread
void load_charge_layout();                  // once; the balancing offsets for units_per_charge
uint32_t units_per_charge(uintptr_t play);  // max(1, the water charge amount) through play's balancing registry

// ---- the pre-provider stage of the player-UI update (ui_values_update.cpp) ----
// For 09-ui-blocks' snapshot service (chapter 09 §4.4: local vitals and inventory), so it never edits the update hook.
// What the game's player-UI update copied for the local player, BEFORE any held or HUD provider patched it: the
// original u32 pairs and the local player's own inventory (its own models only: no open container, no detail copy),
// nonempty slots sorted by (page, index). Called on the thread of the update (the client's main thread) right after
// the update's original returned and play+localEntity was checked against kiln.client's local player, before the
// providers run. Everything is borrowed for the call and holds no game pointer: copy what you keep. Tagged with the
// client world's session and step (kiln.client) and GetTickCount64 milliseconds. Not called without a local player or
// when the update's capture was ambiguous. The observer must not fault (it is core code; no SEH guard).
struct StageRow {  // the layout of chapter 09's KilnUiInventoryRow (Kiln's own ABI, kiln_ui_snapshot.h)
    uint32_t holder, inventory_page, slot_index, item, count, pide;
};
static_assert(sizeof(StageRow) == sizeof(KilnUiInventoryRow) && offsetof(StageRow, pide) == offsetof(KilnUiInventoryRow, pide));
inline constexpr uint32_t kStageRowsMax = 512;  // rows carried; rows_total says when there were more
enum : uint32_t {
    kStageVitals = 1,     // health / stamina / mana and their maxima are the game's
    kStageInventory = 2,  // rows / rows_total are the local player's inventory (0 rows = nothing in it)
};
struct Stage {
    uint32_t size;
    uint32_t available;  // kStage*: the parts that are valid (inventory needs the model layout to resolve)
    uint32_t local_player;
    uint32_t health, health_max, stamina, stamina_max, mana, mana_max;
    uint32_t rows_total;  // nonempty own slots found; above kStageRowsMax only the first 512 by (page, index) are here
    uint32_t row_count;
    const StageRow* rows;
    uint64_t session, step, capture_ms;
};
using StageFn = void (*)(const Stage* stage, void* user);
// Adds an observer (any thread). It needs the update hook, which comes with ui.values.hud: KILN_ERR_UNAVAILABLE while
// that row is held by the client gate or off. Owner 0 is the core's own; another owner's observers stop when it is
// revoked. Remove with stage_unsubscribe.
KilnResult stage_subscribe(KilnOwner owner, StageFn fn, void* user, KilnHandle* out);
KilnResult stage_unsubscribe(KilnHandle h);
void stage_owner_retired(KilnOwner owner);

// ---- text (ui_values_text.cpp) ----
namespace text {
struct GameText {  // the game's string view (24 bytes): UTF-8, byte length, signed-byte FNV-1a 64
    const char* p;
    uint64_t n;
    uint64_t fnv;
};
static_assert(sizeof(GameText) == 24);
uint64_t fnv64(const char* p, size_t n);
bool valid_utf8(std::string_view s);  // also refuses NUL
// Interns `s` for `mod`: KILN_OK + *out (0 for ""); KILN_ERR_INVALID_ARGUMENT (not UTF-8, a NUL);
// KILN_ERR_BUFFER_TOO_SMALL (a length, budget or rate limit: KUI_TEXT_BUDGET).
KilnResult intern(const std::string& mod, std::string_view s, KilnUiTextId* out);
bool held_by(KilnUiTextId id, std::string_view mod);  // id 0 counts as held
bool bytes(KilnUiTextId id, std::string_view* out);   // any id of the store; process-stable bytes
bool game_text(KilnUiTextId id, GameText* out);       // for a descriptor's label: permanent bytes
struct Usage {
    uint64_t charged = 0;  // bytes charged
    uint32_t strings = 0;  // strings (store) or memberships (a mod)
};
Usage usage(std::string_view mod);
Usage usage_all();
void reset_for_tests();
}  // namespace text

// The text ops a provider's context carries, and the call it may use them in.
inline constexpr uint32_t kCallMagic = 0x55564331u;  // "UVC1"
struct CallState {
    uint32_t magic = 0;
    const Provider* provider = nullptr;
    KilnUiTextId input_label = 0;  // the accumulated input's label: resolvable and usable by this callback
    size_t bytes = 0;              // interned during this callback
    uint32_t latched = 0;          // KUI_TEXT_BUDGET after a refused intern: the callback is refused
};
const KilnUiTextOps* text_ops();
// Binds `cs` to the calling thread for the callback's duration (restores the previous one: nested calls).
struct CallScope {
    explicit CallScope(CallState* cs);
    ~CallScope();
    CallState* prev;
};

// One detail occurrence: ItemDetail's own record, copied while ItemDetail runs on this thread (ui_values_lines.cpp
// keeps the innermost on a thread-local stack; a nested detail gets its own).
inline constexpr uint32_t kNativeLines = 16;
// KilnUiLine flags of a native line: Kiln's own ABI, the public header's KUI_LINE_* (since 0.2.0-dev.29.19)
inline constexpr uint32_t kLineColorMask = KUI_LINE_COLOR_MASK, kLineSmall = KUI_LINE_SMALL,
                          kLineAfterStats = KUI_LINE_AFTER_STATS,
                          kLineFlagsKnown = KUI_LINE_COLOR_MASK | KUI_LINE_SMALL | KUI_LINE_AFTER_STATS;
// KilnUiLineColor, then two probe-only sources (the stats block's buff icon tints, Q6 of the client session)
inline constexpr uint32_t kColorDefault = 0, kColorPositive = 1, kColorNegative = 2, kColorCommon = 3,
                          kColorUncommon = 4, kColorRare = 5, kColorEpic = 6, kColorLegendary = 7, kColorUnique = 8,
                          kColorMuted = 9, kColorsPublic = 10, kColorBuffPositive = 10, kColorBuffNegative = 11,
                          kColors = 12;
struct NativeLine {
    std::string_view text;  // process-lifetime bytes (the text store, or the probe's static strings)
    uint32_t flags = 0;
};
struct ItemDetailCapture;
struct DetailCopy {
    std::shared_ptr<ItemDetailCapture> capture;
    bool suppress_capture = false;
    uint8_t raw[kViewBytes] = {};
    bool ok = false, collected = false;
    uintptr_t record = 0;      // ItemDetail's record (valid while ItemDetail runs)
    bool native_ready = false;  // the native lines below were gathered (once per occurrence)
    uint32_t native_count = 0;
    NativeLine native[kNativeLines];
    bool drawn[kNativeLines] = {};
    uintptr_t nodes[kNativeLines] = {};
    bool scaled = false;  // the values scale below was computed (once per occurrence)
    float scale = 1.0f;
};
bool item_detail_on();
bool item_detail_stats_install();
void item_detail_begin(DetailCopy& c);
void item_detail_end(DetailCopy& c);
void item_detail_text(DetailCopy& c, const char* text, size_t bytes, bool value, float number);
void item_detail_stat(DetailCopy& c, float value, void (*draw)(const void*, float), const void* label);
KilnResult KILN_CALL item_detail_copy(KilnOwner owner, const KilnUiItemDetailQuery* query, KilnUiItemDetailSnapshot* out, KilnUiItemDetailLine* lines, uint32_t capacity);
const KilnUiItemDetailApi* item_detail_table();
const KilnUiSlotsApi* slots_table();
void item_detail_reset_for_tests();
DetailCopy* current_detail();          // this thread's innermost detail occurrence, or null
void collect_once(DetailCopy& c);      // runs the lines providers over c once (the details window's snapshot)
// The ItemDetail link (shared by the lines, the native lines and the values): installed once; false = not possible.
bool detail_hook_install();
bool detail_wanted();                  // a copy of each detail occurrence is needed (providers or the probe)

// ---- native tooltip lines and values (ui_values_tooltip.cpp) ----
// Kiln-owned capacities, not game sizes. The complete constructor probes pin every store (and text setup),
// capturing their furthest dword/byte. Refuse missing or oversized extents before calling either constructor.
inline constexpr int32_t kTextCopyBytes = 0x200;
inline constexpr int32_t kFrameCopyBytes = 0x80;
struct NativeTextLayout {
    int32_t text_bytes = 0, frame_bytes = 0;
    bool fits() const {
        return frame_bytes > 0 && frame_bytes <= kFrameCopyBytes && text_bytes >= frame_bytes &&
               text_bytes <= kTextCopyBytes;
    }
};
bool load_native_text_layout(NativeTextLayout* out);
// One text line built as the game builds the detail's description: NativeTextLine(object, text, style, 1); the shown
// byte; UiNodeAlign(node, align) and the same u16 in the object; the wrap byte; UiNodeSize(node, {1, 0}); optionally
// the colour (bits |= 1, flags |= 0x40, the 8-byte palette entry, flags2 = 0) and the small size (flags |= 8, the
// size field); NativeTextDraw(object). Offsets are inside the build's captured text extent.
struct TextDraw {
    NativeTextLayout layout;
    uintptr_t line_fn = 0, draw_fn = 0, align_fn = 0, size_fn = 0;
    uintptr_t style = 0;  // the style record inside the UI bundle
    const char* text = nullptr;  // the game's string view: UTF-8, byte length, signed-byte FNV-1a 64
    uint64_t text_len = 0, text_fnv = 0;
    uint16_t align = 0;
    int32_t node = 0, shown = 0, align_field = 0, wrap = 0, flags = 0, flags2 = 0, color = 0, bits = 0, size_field = 0;
    bool colored = false;
    uint64_t color_value = 0;
    bool small = false;
    float small_size = 0;
};
// One of kiln.ui.hudline's rows in the HUD's +XP column, drawn the way XpLineDraw draws its label (client 0xcf9f11..
// 0xcf9fab; sigdb @ui/XpLineDraw.label): ChildFrame(frame, 0); NativeTextLine(object, text, style, 0); object[shown] = 1;
// flags |= 8 and the size field = the small font size; Margins(node, margins); Plate(frame); NativeTextDraw(object);
// UiFrameEnd(frame). Both constructors must fit the build's captured extents and Kiln's capacities above.
struct HudLineDraw {
    NativeTextLayout layout;
    uintptr_t child_fn = 0, line_fn = 0, margins_fn = 0, plate_fn = 0, draw_fn = 0, end_fn = 0;
    uintptr_t style = 0;  // the style record inside the UI bundle
    text::GameText text{};
    int32_t shown = 0, node = 0, flags = 0, size_field = 0;
    float small_size = 0;
    uint8_t margins[16] = {};
    // NativeTextLine's own child frame, for a fault's unwind (sigdb, per build): the return point of its ChildFrame call
    // (ui/NativeTextLineChildRet), that of its style and text setup, where its cleanup begins (ui/NativeTextLineSetupRet),
    // and the frame's two flags in the text object: begun, owning its layout stack entry (ui/frame.open), and closed by
    // the cleanup (ui/textline.closed). Client 26430625 and 27054636: +0x29, +0x17a, 0x14, 0x16.
    uintptr_t child_ret = 0, setup_ret = 0;
    int32_t frame_open = 0, frame_closed = 0;
};
// One of kiln.ui.screenrows' value rows, drawn the way the screen draws its own stat blocks (sigdb ui/screen_rows.<name>.*,
// client 27093864 EntityAltarUi 0xbd00a6..0xbd04e7): ValueFrame(frame, 0); ValueWidth(*(frame + node), width);
// ValueRow(&label, &value, &next); ValueEnd(frame). The frame is Kiln's own buffer of kFrameCopyBytes; node fits in it.
struct ScreenValueDraw {
    uintptr_t frame_fn = 0, width_fn = 0, row_fn = 0, end_fn = 0;
    int64_t node = 0;
    float width = 0;
    text::GameText label{}, value{}, next{};
};
// NativeTextLine opens a child on its text object and closes it before returning. Only unwind that child
// for a fault after its begin returned and before its end began. Never retry a partially executed pop.
inline void end_faulted_hud_row(const HudLineDraw& d, uint8_t* row, uint8_t* obj, const uintptr_t* stack, size_t depth,
                                bool (*end)(uintptr_t, void*)) {
    if (obj[d.frame_open] && !obj[d.frame_closed]) {
        for (size_t i = 0; i < depth; ++i) {
            const uintptr_t at = stack[i];
            // A caller return address at the child's return point means the child constructor is still running.
            if ((i == 0 ? at >= d.child_ret : at > d.child_ret) && at <= d.setup_ret) {
                if (end(d.end_fn, obj)) end(d.end_fn, row);
                return;
            }
        }
        // An unconfirmed or partially popped inner frame makes an outer pop unsafe.
        return;
    }
    end(d.end_fn, row);
}
// A provider registered with KUI_LINES_IN_GAME_TOOLTIP: installs the native sites once when ui.tooltip.lines is
// available (false = the lines stay in the details window).
bool tooltip_lines_request();
KilnResult tooltip_native_state(KilnUiTooltipNativeState* out);
bool tooltip_lines_on();     // native lines are drawn now
bool tooltip_values_on();    // stat numbers are scaled now
bool tooltip_probe_on();
// Starts the tooltip probe (the guided client session's build): spec = the key name ("" = the default). Installs the
// ItemDetail link and the native sites the open features allow. Client only.
bool probe_start(KilnOwner owner, const char* spec);
uint32_t probe_key_of(const char* spec);  // the virtual-key code of a key name ("F1".."F24", "A".."Z"), 0 = invalid
void tooltip_detail_enter(DetailCopy& c);  // ItemDetail entry (the probe's DETAIL line and its key)
void tooltip_reset_for_tests();

const KilnUiValuesApi* table();
void reset_for_tests();  // registry, installers' state and text (host tests only)

}  // namespace kiln::uivalues
