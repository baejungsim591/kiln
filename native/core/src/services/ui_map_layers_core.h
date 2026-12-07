// SPDX-License-Identifier: MIT
// kiln.map v4's pure parts (abi/services/kiln_map.h, kiln#184 lane b): map layers. No game memory and no Env here:
// ui_map_layers.cpp gives this an Engine (the game's draw calls under guards, the owners, the thread, the native-image
// seam kiln.ui.native_image) and calls it from kiln.map's link on the map's draw; the host test
// (tests/map_layers_test.cpp) drives it with a fake engine and a fake seam.
//
//   geometry    a tile's world rectangle projected onto the map with the view's own numbers (as MapView does), cut at
//               the visible map (the clip rectangle and the world's rectangle) and the picture cropped to match (UVs,
//               row 0 the north edge); the world the visible map shows; pixels per metre.
//   Layers      the layer table (Kiln's lock), the C slots' answers, the order (placement, sort order, age), the draw
//               pass of one drawing call (the placement's sub-layer, each visible layer's callback under a fault guard,
//               layer_draw_tile only inside it on the main thread), the tile generations (layer_clear, a world change),
//               the end of a layer (layer_destroy and owner retirement: never waiting; the pool and release(user) once,
//               after the last callback returned; no game call).
#ifndef KILN_UI_MAP_LAYERS_CORE_H
#define KILN_UI_MAP_LAYERS_CORE_H
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "services/kiln_map.h"
#include "services/kiln_native_image.h"

namespace kiln::uivalues::maplayers {

// ---- geometry ----
// One drawing call's numbers: the whole world on the map and where the map shows (UI units), the world's size (metres)
// and the UI system's pixels per unit (0: not known).
struct ViewNumbers {
    double map_x = 0, map_y = 0, map_w = 0, map_h = 0;
    double clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
    double world_w = 0, world_d = 0;
    double pixels_per_unit = 0;
};
// Finite numbers, sizes above 0.
bool view_ok(const ViewNumbers& v);
// Where the map shows: the clip rectangle and the world's rectangle together (UI units, {x, y, w, h}); false: nothing.
bool visible_rect(const ViewNumbers& v, double out[4]);
// The part of the world the visible map shows (metres); all 0 when nothing shows.
KilnMapWorldBounds visible_world(const ViewNumbers& v);
// Screen pixels per world metre (0 when pixels_per_unit is not known).
double pixels_per_metre(const ViewNumbers& v);
// Finite, max > min on both axes.
bool bounds_ok(const KilnMapWorldBounds* b);

// A tile's quad: its rectangle on the map cut at the visible map (UI units {x, y, w, h}) and the part of its picture that
// shows (u east, v south: row 0 the north edge).
struct TileQuad {
    float rect[4] = {};
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
};
// False: nothing of the tile shows (outside the visible map, or a degenerate view).
bool tile_quad(const ViewNumbers& v, const KilnMapWorldBounds& b, TileQuad* out);
// The game's colour argument for a layer: white with alpha round(255 * (1 - transparency)) in the top byte of the low
// word, brightness 1 (a float) in the high word.
uint32_t alpha_of(float transparency);
uint64_t colour_of(float transparency);
// A packed {float u, float v} (u in the low word).
uint64_t uv_of(float u, float v);

// ---- what the table needs from its host ----
struct Engine {
    virtual ~Engine() = default;
    virtual bool owner_alive(KilnOwner owner) = 0;
    virtual bool main_thread() = 0;                        // the game's main (UI) thread
    virtual const KilnNativeImageApi* seam() = 0;          // kiln.ui.native_image (looked up lazily), or null
    // The draw pass's game calls, under a structured-exception guard: false = it faulted.
    virtual bool push(uint8_t sub_layer) = 0;              // SubLayerScope(scratch, sub_layer)
    virtual bool pop() = 0;                                // its pop
    virtual bool draw(const void* widget, const float rect[4], uint32_t ui_id, uint64_t uv0, uint64_t uv1,
                      uint64_t colour) = 0;                // DrawImageSubUv
    virtual bool call(KilnMapLayerDrawFn fn, const KilnMapLayerFrame* frame, void* user) = 0;  // a layer's callback
    virtual bool release(KilnMapLayerReleaseFn fn, void* user) = 0;  // its release, under the same guard
    virtual void log(int level, const char* text) = 0;
    virtual void off(const char* why) = 0;  // a game call faulted: map.layers goes off for the session (the row lowered)
};

// The service's availability as the host decided it.
enum class State { waiting, on, off };

// One drawing call of the map (main thread): the scope the game drew in (the widget), its numbers, the view the frame
// shows, the screen, the UI frame and the two sub-layers (sigdb's map/layer.below_fog and map/layer.fog).
// What one draw pass did, for kiln.map's draw-pass trace (ui_map_layers.cpp): the host passes one only while the trace is
// on (DrawPass::stats), so a normal frame counts nothing.
struct DrawStats {
    enum Stop : uint8_t { none, state_not_on, bad_numbers, no_layers };
    Stop stop = none;        // why the pass ended before any callback (none: it ran)
    uint32_t eligible = 0;   // living, visible, not faulted layers the pass would call
    uint32_t called = 0;     // callbacks that ran, and how many of them faulted
    uint32_t faulted = 0;
    uint32_t drawn = 0, pending = 0, missing = 0;  // layer_draw_tile's answers in this pass
    KilnMapWorldBounds visible{};                  // the visible world the callbacks got (metres)
    double pixels_per_metre = 0;
};

struct DrawPass {
    const void* widget = nullptr;
    ViewNumbers numbers;
    const KilnMapView* view = nullptr;
    uint32_t screen = KILN_MAP_SCREEN_STANDALONE;
    uint64_t frame = 0;
    uint8_t below_fog = 0, fog = 0;
    DrawStats* stats = nullptr;  // the trace's counters (null: not counted)
};

class Layers {
public:
    explicit Layers(Engine& e) : e_(e) {}

    // ---- the C slots (kiln_map.h v4) ----
    KilnResult create(KilnOwner owner, const KilnMapLayerDesc* desc, KilnMapLayerDrawFn draw,
                      KilnMapLayerReleaseFn release, void* user, KilnHandle* out);
    KilnResult update(KilnHandle layer, const KilnMapLayerDesc* desc);
    KilnResult destroy(KilnHandle layer);
    KilnResult draw_tile(const KilnMapLayerFrame* frame, uint64_t key, const KilnMapWorldBounds* bounds, uint32_t* tile);
    KilnResult supply(KilnHandle layer, uint64_t generation, uint64_t key, uint32_t width, uint32_t height,
                      const uint8_t* rgba8, uint64_t bytes, uint32_t stride, uint32_t* status, uint32_t* why);
    KilnResult release_tile(KilnHandle layer, uint64_t key);
    KilnResult clear(KilnHandle layer);
    KilnResult info(KilnHandle layer, KilnMapLayerInfo* out);

    // ---- the host's ----
    void set_state(State s, const std::string& why);  // why: the reason layer_info gives while not on (no-op once faulted)
    State state() const;
    void owner_retired(KilnOwner owner);  // ends its layers as layer_destroy does (no game call)
    // every layer's next tile generation and every pool cleared (a world change, the native images' epoch moving)
    void next_generation(const char* why);
    uint64_t generation(KilnHandle layer) const;  // tests: the layer's tile generation now, 0 unknown
    void draw(const DrawPass& pass);      // one drawing call of the map (main thread)
    bool any_visible() const;             // a visible layer exists (the host's early out)
    size_t count() const;
    void reset();                         // tests

private:
    struct Layer {
        KilnHandle handle = 0;
        KilnOwner owner = 0;
        uint64_t seq = 0;
        KilnMapLayerDrawFn fn = nullptr;
        KilnMapLayerReleaseFn release = nullptr;
        void* user = nullptr;
        uint32_t fog = 0, flags = 0;
        int32_t sort_order = 0;
        float transparency = 0;
        std::string name;
        std::atomic<KilnHandle> pool{0};  // the seam's pool (made at first need under mu_; 0 none yet)
        std::atomic<uint64_t> generation{1};  // its tile generation (layer_clear, next_generation)
        // The end without waiting (seq_cst, Dekker): the draw pass sets in_call, then reads dead; the ender sets dead,
        // then reads in_call. Whoever sees the other side done finishes it; `finished` makes that once.
        std::atomic<bool> dead{false};      // destroyed or its owner retired: no callback starts, no seam call
        std::atomic<bool> in_call{false};   // its draw callback runs now (main thread)
        std::atomic<bool> finished{false};  // its pool destroyed and its release run
        std::atomic<bool> faulted{false};   // its callback faulted: drawing off for the session
    };
    using LayerPtr = std::shared_ptr<Layer>;
    // One layer as one draw pass sees it (copied under mu_: an update shows from the next pass).
    struct Drawn {
        LayerPtr layer;
        uint32_t fog = 0;
        int32_t sort_order = 0;
        uint64_t seq = 0;
        float transparency = 0;
    };

    LayerPtr find_locked(KilnHandle h) const;
    KilnHandle pool_of(const LayerPtr& l);  // makes it at first need (the seam there); 0 none
    void end(const LayerPtr& l);            // dead (out of the table already); finished now unless its callback runs
    void finish(const LayerPtr& l);         // once: its pool destroyed, its release run (no lock held)
    bool usable_seam(const KilnNativeImageApi** out);
    void seen_epoch(uint32_t epoch);  // main thread: one resolve's epoch; a move starts the next generation
    std::string reason_locked() const;
    void fault_off(const char* why);

    Engine& e_;
    mutable std::mutex mu_;
    std::map<KilnHandle, LayerPtr> layers_;  // mu_
    KilnHandle next_handle_ = 1;             // mu_
    uint64_t next_seq_ = 1;                  // mu_
    State state_ = State::waiting;           // mu_
    std::string why_;                        // mu_
    std::atomic<bool> faulted_{false};       // a game call faulted: off for the session
    // main thread, during one callback only: the frame being drawn and its layer (layer_draw_tile's checks)
    const KilnMapLayerFrame* cur_frame_ = nullptr;
    const Drawn* cur_ = nullptr;
    const DrawPass* cur_pass_ = nullptr;
    // main thread: the native images' epoch (kiln_native_image.h "Epoch") last read, and whether one was read yet
    uint32_t epoch_ = 0;
    bool epoch_known_ = false;
};

// Validates a desc as layer_create / layer_update do (size, name, fog, transparency); the name it keeps (at most
// KILN_MAP_LAYER_NAME - 1 bytes, cut at a UTF-8 character's start).
bool desc_ok(const KilnMapLayerDesc* d, std::string* name);

}  // namespace kiln::uivalues::maplayers
#endif
