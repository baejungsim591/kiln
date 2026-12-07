// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui.native_image's pure part: Kiln-owned game images for Kiln's own map layers; the
// game calls go through Engine, native_images.cpp)
// kiln.ui.native_image v1 (kiln#184, native/core/abi/services/kiln_native_image.h): the pure logic, host-testable over a
// fake Engine (tests/native_images_test.cpp), as character_preview_backend.h and gpu_frames_core.h are. Nothing here
// reads game memory: native_images.cpp's Engine makes every game call under SEH and reads the clock.
//
// The tables: pools (one per map layer, owner-scoped), keys (the caller's), images (the game's GPU images Kiln made).
// Kiln's own mutex guards all three. Threads:
//  - supply, release, clear, pool_*, set_idle, status, owner_retiring, world: any thread; supply copies the pixels
//    before it takes the lock and makes no game call;
//  - pump: the game's render thread, once per recorded frame (the character preview's frame link): the clock, the
//    renderer, promotion, retirement, ImageRelease, eviction, ImageAllocate and the uploads (the row copies outside the
//    lock);
//  - resolve and ui_frame: the game's UI (main) thread: the UI image registry's register, bind and unregister.
// The lifetime rule: an image's last use is stamped with the GPU frame clock's next frame (plus one frame for a UI
// frame built ahead of the render thread) on every resolve that answers READY and on every upload into it; it is
// reused, unregistered or released only once the clock's completed frame reached that stamp.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "services/kiln_native_image.h"

namespace knimg {

// kiln_map.h v4's KILN_MAP_SUPPLY_* (supply's *status and *why): the same numbers.
enum : uint32_t { kAccepted = 1, kDeferred = 2, kRefused = 3 };
enum : uint32_t {
    kWhyNone = 0, kBadSize = 1, kBadStride = 2, kTooLarge = 3, kNotReady = 4, kOutOfMemory = 5, kLayerRemoved = 6, kBadKey = 7,
    kBusy = 10  // over the pending budget (the game's room is OutOfMemory)
};

// Kiln's housekeeping, not a limit on mods: a free image (kept for an in-place reuse by a tile of its size) that no
// key took for this many render frames is given back to the game.
inline constexpr uint64_t kFreeFrames = 600;
// A UI frame may be built while the render thread still records the one before it (RE.md 11.1): resolve stamps the
// clock's next frame plus this many (read before the bind and again after it, as the render thread may move on
// meanwhile), so an image a UI frame drew is never reused before the GPU finished that frame.
inline constexpr uint64_t kUiLead = 1;
// Kiln's housekeeping, not a limit on mods: after the game made no image and none of Kiln's could go, supplies answer
// Deferred/OutOfMemory until an image can go, one is given back, or this many render frames passed (the game may have
// made room of its own).
inline constexpr uint64_t kRetryFrames = 60;

enum class Call : uint8_t { ok, failed, faulted };  // faulted: an SEH guard caught a fault (the service goes off)

struct ImageRef {  // the game's 16-byte image reference: {render-graph owner, u16 texture index}
    uint64_t lo = 0, hi = 0;
};
struct Mapped {  // Upload's answer: where to copy the rows
    uint8_t* data = nullptr;
    uint64_t bytes = 0, pitch = 0;
};

// The game's Upload result block against Kiln's room for it (native_images.cpp's ready; host-tested): Upload stores
// `game_bytes` (sigdb ui/upload.result_bytes) through its first argument and seh_upload's buffer has `room` bytes. A value
// that did not resolve (`have` false), is 0, or is larger than the room is a build Kiln must not call Upload on (its
// stores would run over Kiln's stack, kiln#184): false, `why` says which, and the service stays off.
inline bool upload_room_fits(bool have, uint64_t game_bytes, size_t room, char (&why)[160]) {
    if (!have || !game_bytes) return std::snprintf(why, sizeof why, "ui/upload.result_bytes did not resolve"), false;
    if (game_bytes > room)
        return std::snprintf(why, sizeof why, "ui/upload.result_bytes (%llu) is larger than Kiln's room for Upload's result (%llu)",
                             static_cast<unsigned long long>(game_bytes), static_cast<unsigned long long>(room)),
               false;
    return true;
}

// The game, as native_images.cpp calls it (each under its guard); the host test: a fake.
struct Engine {
    virtual ~Engine() = default;
    // any thread: the GPU frame clock (kiln.render gpu_frames); false when it cannot be read now
    virtual bool clock(uint64_t* next, uint64_t* completed) = 0;
    // the render thread (pump)
    virtual Call allocate(uintptr_t owner, uint32_t width, uint32_t height, ImageRef* out) = 0;  // failed: no image
    virtual Call upload(uintptr_t owner, const ImageRef& ref, Mapped* out) = 0;  // the copy is queued in this frame
    virtual Call release(uintptr_t owner, ImageRef* ref) = 0;
    // the UI thread (resolve, ui_frame)
    virtual Call registry(const void* widget, uintptr_t* out) = 0;  // failed: not a drawing UI context
    virtual Call register_image(uintptr_t registry, const ImageRef& ref, uint32_t width, uint32_t height, uint32_t* id) = 0;
    virtual Call bind(uintptr_t registry, uint32_t id, const ImageRef& ref) = 0;
    virtual Call unregister(uintptr_t registry, uint32_t id) = 0;
    // a line for kiln.log (called with the core's lock held; must not call back into the core)
    virtual void log(int level, const char* text) { (void)level; (void)text; }
};

// What the pump read this render frame (native_images.cpp: the frame link's application).
struct Frame {
    uintptr_t owner = 0;      // the render-graph owner ([renderer + render/renderer.graph_owner]); 0: none this frame
    uint64_t heap_limit = 0;  // [[device + render/device.upload_heap] + render/heap.limit]; 0: not read
};

// Supply's verdict on its arguments alone (no tables): kAccepted means the call may go on.
struct Verdict {
    uint32_t status = kAccepted, why = kWhyNone;
    uint64_t row = 0, bytes = 0;  // bytes of one row and of the whole tile (RGBA8, packed)
};
// key 0, an empty or overflowing size, a stride shorter than a row, a tile over half the largest upload heap limit
// seen (`heap_max`, 0: none seen yet): the largest copy Kiln queues alongside the game's own uploads. Checked
// arithmetic: a row is at most 2^32 - 4 bytes, so the tile's bytes and the rows read ((height - 1) * stride + row)
// fit 64 bits.
Verdict check_supply(uint64_t key, uint32_t width, uint32_t height, uint32_t stride, uint64_t heap_max);
// The copies waiting for upload (queued and in this frame's pump) may hold up to this many bytes of Kiln's memory
// before supply answers Deferred/Busy: the largest upload heap limit seen, four render frames at Kiln's pace
// (0: none seen yet, no bound). A copy is always taken when nothing waits.
inline uint64_t pending_budget(uint64_t heap_max) { return heap_max; }

class Core {
public:
    explicit Core(Engine& engine) : e_(engine) {}

    // The glue: whether the game sites are there and the frame link is in (false: `why`, copied).
    void set_available(bool on, const char* why);
    bool available() const;
    // anything for the pump: pools or images exist (one relaxed load for the frame link)
    bool busy() const { return busy_.load(std::memory_order_acquire); }

    // kiln.ui.native_image v1's slots (kiln_native_image.h)
    KilnResult pool_create(KilnOwner owner, KilnHandle* out);
    KilnResult pool_destroy(KilnHandle pool);
    KilnResult supply(KilnHandle pool, uint64_t key, uint32_t width, uint32_t height, const uint8_t* rgba8, uint32_t stride,
                      uint32_t* status, uint32_t* why);
    KilnResult release(KilnHandle pool, uint64_t key);
    KilnResult clear(KilnHandle pool);
    KilnResult resolve(KilnHandle pool, uint64_t key, const void* widget, KilnNativeImageUse* out);
    KilnResult set_idle(KilnHandle pool, uint32_t idle);
    KilnResult status(KilnHandle pool, KilnNativeImageStatus* out);

    // Events. None of them calls the game.
    void owner_retiring(KilnOwner owner);  // its pools go as pool_destroy does
    void world(uint64_t session);          // the client world now (0: none); a change drops every key
    void registry_destroyed(uintptr_t registry);  // the game is destroying a UI image registry: forget its ids

    // The render thread, once per recorded frame.
    void pump(const Frame& f);
    // The UI thread, after the game's UI frame: the ids of retired images are unregistered there.
    void ui_frame();

    // A fault's text, once (the glue logs it and lowers ui.native_images).
    bool take_fault(char (&why)[160]);
    bool off() const;

    // For the tests and the status: counts now.
    size_t images() const;          // every image Kiln holds (any state)
    size_t free_images() const;     // on the free list
    uint64_t owner_seen() const;

private:
    // uploading: a job holds it in this pump; uploaded: its copy was queued in render frame uploaded_at (the key's
    // incoming); ready: the key's image; retired: no key, waiting for the clock; free_: kept for a tile of its size;
    // unregister: its UI ids go on the UI thread; release: ImageRelease on the render thread.
    enum class St : uint8_t { uploading, uploaded, ready, retired, free_, unregister, release };
    struct Image {
        ImageRef ref;
        uintptr_t owner = 0;
        uint32_t w = 0, h = 0;
        St st = St::uploading;
        KilnHandle pool = 0;
        uint64_t key = 0;
        uint64_t last_use = 0;     // no reuse, unregister or release before completed >= last_use
        uint64_t uploaded_at = 0;  // the frame (next) its copy was queued in
        uint64_t free_since = 0;   // next when it went on the free list
        uint32_t pins = 0;         // a resolve is registering or binding it outside the lock
        bool drop = false;         // retired to be given back (not kept on the free list)
        std::vector<std::pair<uintptr_t, uint32_t>> ids;  // (registry, UI id)
        uint64_t bytes() const { return uint64_t{w} * h * 4; }
    };
    struct Copy {
        std::vector<uint8_t> px;  // packed rows
        uint32_t w = 0, h = 0;
        uint64_t order = 0;       // queue position (kept when a newer copy replaces a queued one)
    };
    // Keys are immutable (v1): a key held in any state (queued, uploading, uploaded, READY) takes no newer copy; it
    // goes (release, clear, eviction, a failed upload, a world or renderer change) and may then be supplied again.
    struct Key {
        uint64_t gen = 0;        // this entry's identity (a released and supplied-again key is another one)
        uint64_t image = 0;      // READY: what resolve answers
        uint64_t incoming = 0;   // uploaded, READY from the next render frame
        bool has_copy = false;   // the supplied copy waits for upload
        bool uploading = false;  // the pump has the copy now
        Copy copy;
        uint64_t wanted = 0;     // next at the last resolve that answered PENDING (upload priority)
    };
    struct Pool {
        KilnOwner owner = 0;
        bool idle = false;
        std::unordered_map<uint64_t, Key> keys;
        uint64_t uploaded = 0, evicted = 0;
    };
    struct Job {
        uint64_t image = 0;        // 0: ImageAllocate first
        ImageRef ref;
        KilnHandle pool = 0;
        uint64_t key = 0, gen = 0;
        Copy copy;
        bool allocated = false;    // ImageAllocate made ref in this pump
        bool no_image = false;     // ImageAllocate failed (or was not tried after a failure)
        bool mapped = false;       // Upload answered a mapping and the rows were copied
    };

    Engine& e_;
    mutable std::mutex mu_;
    std::atomic<bool> busy_{false};
    bool avail_ = false, off_ = false, fault_new_ = false;
    char why_[160] = "native images are not ready yet (kiln.ui has not started)";
    std::unordered_map<KilnHandle, Pool> pools_;
    std::unordered_set<KilnOwner> retiring_;
    std::unordered_map<uint64_t, Image> images_;
    std::map<uint64_t, std::pair<KilnHandle, uint64_t>> queue_;  // copy order -> (pool, key)
    std::vector<uint64_t> incoming_, retired_, free_, unregister_, release_;  // images by state (St)
    KilnHandle next_pool_ = 0;
    uint64_t next_image_ = 0, next_gen_ = 0, next_order_ = 0;
    uint64_t world_ = 0;
    uintptr_t owner_ = 0;  // the render-graph owner the images belong to
    // KilnNativeImageUse.epoch: moves at a world change, a render-graph owner change, a registry's end and a fault
    uint32_t epoch_ = 1;
    std::atomic<uint64_t> heap_max_{0};
    uint64_t queued_bytes_ = 0;  // the copies' bytes: queued and in the pump's jobs (pending_budget)
    uint64_t oom_since_ = 0;     // next when oom_ was set
    bool pressure_ = false;      // ImageAllocate failed and has not made an image since
    bool oom_ = false, id_pressure_ = false, renderer_said_ = false, too_large_said_ = false, mapping_said_ = false,
         id_said_ = false, oom_said_ = false;
    std::thread::id ui_thread_{};
    bool ui_thread_known_ = false;
    uint64_t uploaded_ = 0, evicted_ = 0, upload_bytes_last_ = 0;

    // all under mu_
    void update_busy();
    void fault_locked(const char* what);
    void forget_images_locked();
    void set_state_locked(uint64_t id, Image& img, St st);
    void retire_locked(uint64_t image, bool drop = false);
    void give_back_locked(uint64_t image);
    void drop_key_locked(Pool& p, uint64_t key);
    void destroy_pool_locked(KilnHandle pool);
    void promote_locked(uint64_t next);
    void retire_done_locked(uint64_t next, uint64_t completed);
    bool key_live_locked(const Job& j, Pool** p, Key** k);
    void requeue_locked(Job& j);
    void drop_copy_locked(Job& j);  // a copy that cannot land: its key goes (MISSING), the layer supplies it again
    void set_oom_locked(uint64_t next);
    void unqueue_bytes_locked(uint64_t bytes);
    uint64_t victim_locked(uint64_t completed, bool need_ids) const;
    void evict_locked(uint64_t victim);
    uint64_t take_free_locked(uint32_t w, uint32_t h);
    bool returning_locked() const;  // retired images (free or given back soon) and images on their way back to the game
    void say(int level, bool* once, const char* text);
    void commit_locked(std::vector<Job>& jobs, uint64_t next, uint64_t completed, std::vector<Job>* again);
};

}  // namespace knimg
