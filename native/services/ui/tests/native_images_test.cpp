// SPDX-License-Identifier: MIT
// kiln.ui.native_image v1 (kiln#184): the pure core (native_images_core.h) over a fake engine. The state machine, a
// key supplied again (immutable: no new copy), the GPU frame clock rule (no image reused, unregistered or released before the clock's
// completed frame reached its last use, the clock driven by hand, a UI frame built ahead included), pacing against the
// upload heap's limit, eviction (idle pools first, never this frame's, same-size reuse), Deferred/OutOfMemory, the
// world, the renderer, a registry's end, an owner's end (no game call in the observer), a fault, and a supply storm
// from 8 threads (also under TSan: run.sh). Linux host only: no game, GPU or Wine.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../native_images_core.h"
#include "services/kiln_map.h"

// the seam's supply answers are kiln.map's public numbers (kiln_native_image.h)
constexpr bool same(uint32_t a, uint32_t b) { return a == b; }
static_assert(same(knimg::kAccepted, KILN_MAP_SUPPLY_ACCEPTED) && same(knimg::kDeferred, KILN_MAP_SUPPLY_DEFERRED) &&
              same(knimg::kRefused, KILN_MAP_SUPPLY_REFUSED));
static_assert(same(knimg::kWhyNone, KILN_MAP_SUPPLY_WHY_NONE) && same(knimg::kBadSize, KILN_MAP_SUPPLY_WHY_BAD_SIZE) &&
              same(knimg::kBadStride, KILN_MAP_SUPPLY_WHY_BAD_STRIDE) && same(knimg::kTooLarge, KILN_MAP_SUPPLY_WHY_TOO_LARGE) &&
              same(knimg::kNotReady, KILN_MAP_SUPPLY_WHY_NOT_READY) &&
              same(knimg::kOutOfMemory, KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY) &&
              same(knimg::kLayerRemoved, KILN_MAP_SUPPLY_WHY_LAYER_REMOVED) &&
              same(knimg::kBadKey, KILN_MAP_SUPPLY_WHY_BAD_KEY) && same(knimg::kBusy, KILN_MAP_SUPPLY_WHY_BUSY));

static std::atomic<int> checks{0}, failures{0};
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

namespace {
using knimg::Call;

// A fake graphics device, UI image registry and clock. It checks the rules the core must keep: an image is uploaded
// into again, unregistered or released only once completed >= the frame its last draw lands in (the clock's next at
// the bind plus one: a UI frame built ahead), an id is bound only while registered and its image lives, and an image's
// ids are unregistered before it is released.
struct Fake final : knimg::Engine {
    std::recursive_mutex mu;
    uint64_t next = 10, completed = 8;
    bool clock_ok = true;
    uintptr_t owner = 0x7000;
    size_t capacity = 1000;   // images the device makes
    size_t id_capacity = 1000;
    bool map_null = false;    // Upload's staging allocation fails (no mapped pointer)
    bool fault_upload = false, fault_bind = false;
    uint64_t advance_at_bind = 0;  // the render thread moves the clock on just before a bind (between resolve's locks)
    uint64_t next_index = 0;
    struct Img {
        uint32_t w = 0, h = 0;
        uint64_t last_draw = 0;  // the frame the last draw lands in
        std::vector<uint8_t> px;
        uint64_t pitch = 0;
        bool ids = false;
    };
    std::map<uint64_t, Img> live;  // texture index -> image
    std::map<std::pair<uintptr_t, uint32_t>, uint64_t> ids;  // (registry, id) -> texture index
    uint32_t next_id = 0;
    int violations = 0;
    int allocs = 0, uploads = 0, releases = 0, registers = 0, binds = 0, unregisters = 0;
    std::atomic<int> calls{0};  // every game call (the observer tests: none while they run)
    std::vector<std::string> lines;
    std::thread::id ui_thread{}, render_thread{};
    bool check_threads = false;

    void bad(const char* what) {
        ++violations;
        std::printf("VIOLATION: %s (next %llu completed %llu)\n", what, (unsigned long long)next, (unsigned long long)completed);
    }
    bool clock(uint64_t* n, uint64_t* c) override {
        std::lock_guard lk(mu);
        if (!clock_ok) return false;
        *n = next;
        *c = completed;
        return true;
    }
    Call allocate(uintptr_t o, uint32_t w, uint32_t h, knimg::ImageRef* out) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != render_thread) bad("allocate off the render thread");
        if (o != owner) bad("allocate with another owner");
        if (live.size() >= capacity) return Call::failed;
        ++allocs;
        const uint64_t index = ++next_index;
        Img& i = live[index];
        i.w = w, i.h = h;
        i.pitch = (uint64_t{w} * 4 + 255) / 256 * 256;
        i.px.assign(i.pitch * h, 0);
        *out = {o, index};
        return Call::ok;
    }
    Call upload(uintptr_t o, const knimg::ImageRef& ref, knimg::Mapped* m) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != render_thread) bad("upload off the render thread");
        if (fault_upload) return Call::faulted;
        auto it = live.find(ref.hi);
        if (o != owner || ref.lo != o || it == live.end()) {
            bad("upload into an image that does not live");
            return Call::failed;
        }
        if (completed < it->second.last_draw) bad("upload into an image a frame in flight draws");
        ++uploads;
        if (map_null) {
            *m = {};
            return Call::ok;  // the game queues its copy anyway; Kiln sees no mapping
        }
        *m = {it->second.px.data(), it->second.px.size(), it->second.pitch};
        return Call::ok;
    }
    Call release(uintptr_t o, knimg::ImageRef* ref) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != render_thread) bad("release off the render thread");
        auto it = live.find(ref->hi);
        if (o != owner || it == live.end()) {
            bad("release of an image that does not live");
            return Call::ok;
        }
        if (completed < it->second.last_draw) bad("release of an image a frame in flight draws");
        for (const auto& [k, v] : ids)
            if (v == ref->hi) bad("release of an image whose UI id is still registered");
        live.erase(it);
        ++releases;
        *ref = {};
        return Call::ok;
    }
    Call registry(const void* widget, uintptr_t* out) override {
        ++calls;
        *out = widget ? *static_cast<const uintptr_t*>(widget) : 0;
        return *out ? Call::ok : Call::failed;
    }
    Call register_image(uintptr_t reg, const knimg::ImageRef& ref, uint32_t w, uint32_t h, uint32_t* id) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != ui_thread) bad("register off the UI thread");
        auto it = live.find(ref.hi);
        if (it == live.end() || it->second.w != w || it->second.h != h) bad("register of an image that does not live");
        size_t in = 0;
        for (const auto& [k, v] : ids) in += k.first == reg;
        if (in >= id_capacity) {
            *id = 0;
            return Call::failed;
        }
        ++registers;
        *id = ++next_id | (1u << 20);
        ids[{reg, *id}] = ref.hi;
        return Call::ok;
    }
    Call bind(uintptr_t reg, uint32_t id, const knimg::ImageRef& ref) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != ui_thread) bad("bind off the UI thread");
        if (fault_bind) return Call::faulted;
        next += advance_at_bind, completed += advance_at_bind;
        auto it = ids.find({reg, id});
        if (it == ids.end() || it->second != ref.hi || !live.count(ref.hi)) bad("bind of an id that is not registered to a live image");
        else live[ref.hi].last_draw = std::max(live[ref.hi].last_draw, next + 1);
        ++binds;
        return Call::ok;
    }
    Call unregister(uintptr_t reg, uint32_t id) override {
        std::lock_guard lk(mu);
        ++calls;
        if (check_threads && std::this_thread::get_id() != ui_thread) bad("unregister off the UI thread");
        auto it = ids.find({reg, id});
        if (it == ids.end()) {
            bad("unregister of an id that is not registered");
            return Call::ok;
        }
        auto li = live.find(it->second);
        if (li != live.end() && completed < li->second.last_draw) bad("unregister of an id a frame in flight draws");
        ids.erase(it);
        ++unregisters;
        return Call::ok;
    }
    void log(int, const char* text) override { lines.emplace_back(text); }
    // the pixels the device holds for an image (row y, 4 bytes at x)
    uint32_t pixel(uint64_t index, uint32_t x, uint32_t y) {
        std::lock_guard lk(mu);
        auto it = live.find(index);
        if (it == live.end()) return 0;
        const Img& i = it->second;
        uint32_t v;
        std::memcpy(&v, i.px.data() + y * i.pitch + x * 4, 4);
        return v;
    }
    int said(const char* part) {
        int n = 0;
        for (const auto& l : lines) n += l.find(part) != std::string::npos;
        return n;
    }
};

struct Widget {
    uintptr_t registry;
};

std::vector<uint8_t> tile(uint32_t w, uint32_t h, uint32_t fill) {
    std::vector<uint8_t> px(size_t{w} * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) std::memcpy(&px[i], &fill, 4);
    return px;
}

struct Rig {
    Fake f;
    knimg::Core c{f};
    Widget w{0x5000};
    knimg::Frame frame;
    Rig() {
        c.set_available(true, "");
        c.world(77);
        frame.owner = f.owner;
        frame.heap_limit = 64ull << 20;
    }
    void pump() { c.pump(frame); }
    // one render frame: the clock moves on (completed lags by two) and the pump runs
    void step(int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            f.next += 1;
            f.completed = f.next - 2;
            pump();
        }
    }
    uint32_t supply(KilnHandle pool, uint64_t key, uint32_t w, uint32_t h, uint32_t fill = 0x11223344, uint32_t* why = nullptr) {
        const auto px = tile(w, h, fill);
        uint32_t s = 0, y = 0;
        const KilnResult rc = c.supply(pool, key, w, h, px.data(), 0, &s, &y);
        CHECK(rc == KILN_OK);
        if (why) *why = y;
        return s;
    }
    KilnNativeImageUse use(KilnHandle pool, uint64_t key) {
        KilnNativeImageUse u{};
        u.size = sizeof u;
        CHECK(c.resolve(pool, key, &w, &u) == KILN_OK);
        return u;
    }
    KilnHandle pool(KilnOwner owner = 5) {
        KilnHandle p = 0;
        CHECK(c.pool_create(owner, &p) == KILN_OK && p);
        return p;
    }
};

// 1. missing -> pending -> uploaded -> ready (from the next render frame) -> released
void test_state_machine() {
    Rig r;
    const KilnHandle p = r.pool();
    CHECK(r.use(p, 9).state == KILN_NIMG_MISSING);
    CHECK(r.supply(p, 9, 4, 2, 0xff0000ff) == knimg::kAccepted);
    CHECK(r.use(p, 9).state == KILN_NIMG_PENDING);
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    // a waiting copy: a tile held, pending, no GPU image yet
    CHECK(r.c.status(p, &s) == KILN_OK && s.size == sizeof s && s.tiles == 1 && s.pending == 1 && s.images == 0);
    CHECK(r.c.status(0, &s) == KILN_OK && s.tiles == 1 && s.pending == 1 && s.images == 0);
    r.step();  // uploaded in this frame
    CHECK(r.c.status(p, &s) == KILN_OK && s.tiles == 1 && s.pending == 1 && s.images == 1);
    CHECK(r.f.uploads == 1);
    CHECK(r.use(p, 9).state == KILN_NIMG_PENDING);  // a copy queued in this render frame is not READY yet
    r.step();
    const auto u = r.use(p, 9);
    CHECK(u.state == KILN_NIMG_READY && u.ui_id && u.width == 4 && u.height == 2 && u.size == sizeof u);
    CHECK(r.f.registers == 1 && r.f.binds == 1);
    CHECK(r.f.pixel(1, 3, 1) == 0xff0000ffu && r.f.pixel(1, 0, 0) == 0xff0000ffu);
    const auto u2 = r.use(p, 9);
    CHECK(u2.ui_id == u.ui_id && r.f.registers == 1 && r.f.binds == 2);  // registered once, bound on every use
    CHECK(r.c.status(p, &s) == KILN_OK && s.tiles == 1 && s.images == 1 && s.pending == 0 && s.gpu_bytes == 32 &&
          s.uploaded == 1 && s.available == 1);
    CHECK(r.c.release(p, 9) == KILN_OK && r.c.release(p, 12345) == KILN_OK);
    CHECK(r.use(p, 9).state == KILN_NIMG_MISSING);
    CHECK(r.c.status(p, &s) == KILN_OK && s.images == 0 && s.tiles == 0);
    CHECK(r.c.status(0, &s) == KILN_OK && s.images == 1 && s.tiles == 0);  // a retired image is no tile
    r.step(4);
    CHECK(r.c.free_images() == 1);  // kept for a tile of its size
    CHECK(r.c.status(0, &s) == KILN_OK && s.images == 1 && s.tiles == 0);  // nor is a kept-free one
    CHECK(r.f.violations == 0);
}

// 2. keys are immutable (v1): a key held in any state takes no newer copy and is not uploaded again; once it went it
// may be supplied again
void test_immutable_keys() {
    Rig r;
    const KilnHandle p = r.pool();
    CHECK(r.supply(p, 1, 8, 8, 0x01010101) == knimg::kAccepted);
    CHECK(r.supply(p, 1, 8, 8, 0x02020202) == knimg::kAccepted);  // queued: nothing changes
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    r.c.status(p, &s);
    CHECK(s.pending == 1);
    r.step();
    CHECK(r.supply(p, 1, 4, 4, 0x03030303) == knimg::kAccepted);  // uploaded, not READY yet: nothing changes
    r.step();
    const auto a = r.use(p, 1);
    CHECK(a.state == KILN_NIMG_READY && a.width == 8 && r.f.uploads == 1 && r.f.pixel(1, 7, 7) == 0x01010101u);
    CHECK(r.supply(p, 1, 8, 8, 0x04040404) == knimg::kAccepted);  // READY: nothing changes
    r.step(2);
    CHECK(r.f.uploads == 1 && r.f.pixel(1, 0, 0) == 0x01010101u && r.use(p, 1).ui_id == a.ui_id);
    // released, then supplied again: a new copy goes up (into another image: the GPU may still draw the old one)
    r.c.release(p, 1);
    CHECK(r.supply(p, 1, 8, 8, 0x05050505) == knimg::kAccepted);
    r.step(4);
    CHECK(r.f.uploads == 2 && r.use(p, 1).state == KILN_NIMG_READY && r.f.pixel(2, 3, 3) == 0x05050505u);
    CHECK(r.f.violations == 0);
}

// 3. the clock rule, driven by hand, with a UI frame built ahead of the render thread
void test_clock_rule() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 4, 4);
    r.step(2);
    r.f.next = 20, r.f.completed = 18;
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);  // drawn: the UI frame may land in frame 21
    r.c.release(p, 1);
    r.f.completed = 20;  // frame 20 done, 21 may still draw it
    r.pump();
    CHECK(r.c.free_images() == 0 && r.f.unregisters == 0 && r.f.releases == 0);
    // a same-size supply must not reuse it yet: it gets a new image
    r.supply(p, 2, 4, 4);
    r.pump();
    CHECK(r.f.allocs == 2);
    r.f.completed = 21;
    r.pump();
    CHECK(r.c.free_images() == 1);
    // now a same-size tile reuses it in place (no allocation)
    r.supply(p, 3, 4, 4);
    r.f.next = 22;
    r.pump();
    CHECK(r.f.allocs == 2 && r.f.uploads == 3);
    // the clock unreadable: no stamp, no draw
    r.f.next = 23, r.f.completed = 22;
    r.pump();
    r.f.clock_ok = false;
    CHECK(r.use(p, 3).state == KILN_NIMG_PENDING);
    r.pump();  // and the pump does nothing
    r.f.clock_ok = true;
    CHECK(r.use(p, 3).state == KILN_NIMG_READY);
    CHECK(r.f.violations == 0);
}

// 4. pacing: a quarter of the heap limit per frame, at least one tile up to half of it, larger ones refused
void test_pacing() {
    Rig r;
    const KilnHandle p = r.pool();
    r.frame.heap_limit = 1 << 20;  // 1 MiB: 256 KiB a frame, 16 tiles of 16 KiB
    for (uint64_t k = 1; k <= 40; ++k) CHECK(r.supply(p, k, 64, 64) == knimg::kAccepted);
    r.step();
    CHECK(r.f.uploads == 16);
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    r.c.status(0, &s);
    CHECK(s.upload_bytes_last_frame == 16 * 16384 && s.pending == 40);
    r.step();
    CHECK(r.f.uploads == 32);
    r.step();
    CHECK(r.f.uploads == 40);
    r.c.status(0, &s);
    CHECK(s.upload_bytes_last_frame == 8 * 16384);
    r.step();
    r.c.status(0, &s);
    CHECK(s.pending == 0 && s.images == 40 && s.upload_bytes_last_frame == 0);
    // one tile a frame at most when it is over a quarter, up to half of the limit
    r.frame.heap_limit = 160 << 10;  // budget 40 KiB, half 80 KiB
    for (uint64_t k = 100; k < 103; ++k) CHECK(r.supply(p, k, 128, 128) == knimg::kAccepted);  // 64 KiB each
    const int u = r.f.uploads;
    r.step();
    CHECK(r.f.uploads == u + 1);
    r.step();
    CHECK(r.f.uploads == u + 2);
    // a tile over half the largest limit seen is refused at supply
    uint32_t why = 0;
    CHECK(r.supply(p, 200, 1024, 512, 1, &why) == knimg::kRefused && why == knimg::kTooLarge);  // 2 MiB > 512 KiB
    // the heap read 0 this frame: nothing uploads, nothing is lost
    r.frame.heap_limit = 0;
    const int u2 = r.f.uploads;
    r.step();
    CHECK(r.f.uploads == u2);
    r.frame.heap_limit = 160 << 10;
    r.step();
    CHECK(r.f.uploads == u2 + 1);
    // before any limit was read, a large tile is accepted, then dropped at the pump (MISSING) and said once
    Rig q;
    const KilnHandle p2 = q.pool();
    q.frame.heap_limit = 0;
    CHECK(q.supply(p2, 1, 1024, 1024) == knimg::kAccepted);
    q.step();
    q.frame.heap_limit = 1 << 20;
    q.step();
    CHECK(q.use(p2, 1).state == KILN_NIMG_MISSING && q.f.uploads == 0 && q.f.said("too large") == 1);
    CHECK(q.supply(p2, 1, 1024, 1024, 1, &why) == knimg::kRefused && why == knimg::kTooLarge);
    CHECK(r.f.violations == 0 && q.f.violations == 0);
}

// 5. pressure: allocation fails -> the least recently drawn ready image is evicted, idle pools first, never one a
// frame in flight draws; a same-size victim is reused in place; another size is given back and allocation retried
void test_eviction() {
    Rig r;
    r.f.capacity = 4;
    const KilnHandle a = r.pool(5), b = r.pool(6);
    r.supply(a, 1, 8, 8);
    r.supply(a, 2, 8, 8);
    r.supply(b, 3, 8, 8);
    r.supply(b, 4, 8, 8);
    r.step(2);
    for (uint64_t k = 1; k <= 2; ++k) CHECK(r.use(a, k).state == KILN_NIMG_READY);
    for (uint64_t k = 3; k <= 4; ++k) CHECK(r.use(b, k).state == KILN_NIMG_READY);
    r.step(3);
    CHECK(r.use(b, 4).state == KILN_NIMG_READY);  // drawn now: never a victim this frame
    CHECK(r.use(a, 2).state == KILN_NIMG_READY);
    CHECK(r.c.set_idle(b, 1) == KILN_OK);
    // a new same-size tile: the device is full; the idle pool's least recently drawn (b/3) goes and its image is reused
    r.supply(a, 5, 8, 8, 0x55555555);
    r.step();
    CHECK(r.use(b, 3).state == KILN_NIMG_MISSING);
    CHECK(r.use(b, 4).state == KILN_NIMG_READY);
    CHECK(r.f.allocs == 4 && r.f.releases == 0);
    r.step();
    CHECK(r.use(a, 5).state == KILN_NIMG_READY);
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    r.c.status(b, &s);
    CHECK(s.evicted == 1);
    r.c.status(0, &s);
    CHECK(s.evicted == 1);
    // another size: a victim is given back (ids unregistered on the UI thread, then released), allocation next frame
    r.c.set_idle(b, 0);
    r.step(3);
    r.use(a, 1);  // a/1 drawn now; a/2 and b/4 are older
    r.supply(a, 6, 16, 16);
    r.step();
    const int evicted_now = (r.use(a, 2).state == KILN_NIMG_MISSING) + (r.use(b, 4).state == KILN_NIMG_MISSING);
    CHECK(evicted_now == 1);
    CHECK(r.use(a, 1).state == KILN_NIMG_READY);
    r.step(3);
    r.c.ui_frame();
    r.step(2);
    CHECK(r.f.releases == 1);
    r.step(2);
    CHECK(r.use(a, 6).state == KILN_NIMG_READY);
    CHECK(r.f.violations == 0);
}

// 6. no image and none can go: the copies fail back to MISSING (the layer supplies them again) and supplies answer
// Deferred/OutOfMemory until an image can go, one is given back, or kRetryFrames passed
void test_out_of_memory() {
    Rig r;
    r.f.capacity = 2;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.supply(p, 2, 8, 8);
    r.step(2);
    r.supply(p, 3, 8, 8);
    for (int i = 0; i < 3; ++i) {  // both drawn in every UI frame: nothing can go
        r.use(p, 1), r.use(p, 2);
        r.step();
    }
    uint32_t why = 0;
    CHECK(r.use(p, 3).state == KILN_NIMG_MISSING && r.f.said("cannot make another image") == 1);
    CHECK(r.supply(p, 4, 8, 8, 1, &why) == knimg::kDeferred && why == knimg::kOutOfMemory);
    CHECK(r.supply(p, 1, 8, 8, 1, &why) == knimg::kAccepted);  // a held key is still a no-op
    // stop drawing key 1: once the GPU is past its last use it can go, and supplies are taken again
    r.use(p, 2);
    r.step();
    r.use(p, 2);
    r.step();
    CHECK(r.supply(p, 3, 8, 8, 1, &why) == knimg::kAccepted);
    r.use(p, 2);
    r.step();  // key 1 is the victim, its image reused in place for key 3
    r.use(p, 2);
    r.step();
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING && r.use(p, 3).state == KILN_NIMG_READY && r.f.allocs == 2);
    // the deferral ends with a release too: the released image is kept and reused for the next tile of its size
    Rig q;
    q.f.capacity = 1;
    const KilnHandle p2 = q.pool();
    q.supply(p2, 1, 8, 8);
    q.step(2);
    q.supply(p2, 2, 8, 8);
    q.use(p2, 1);
    q.step();
    CHECK(q.use(p2, 2).state == KILN_NIMG_MISSING);
    CHECK(q.supply(p2, 3, 8, 8, 1, &why) == knimg::kDeferred && why == knimg::kOutOfMemory);
    q.c.release(p2, 1);
    CHECK(q.supply(p2, 3, 8, 8, 1, &why) == knimg::kAccepted);
    q.step(4);
    CHECK(q.use(p2, 3).state == KILN_NIMG_READY && q.f.allocs == 1);
    // and after kRetryFrames render frames (the game may have made room of its own)
    Rig t;
    t.f.capacity = 1;
    const KilnHandle p3 = t.pool();
    t.supply(p3, 1, 8, 8);
    t.step(2);
    t.supply(p3, 2, 8, 8);
    for (uint64_t i = 0; i <= knimg::kRetryFrames; ++i) {
        t.use(p3, 1);
        t.step();
    }
    CHECK(t.supply(p3, 2, 8, 8, 1, &why) == knimg::kAccepted);
    t.f.capacity = 2;  // the game freed room
    t.use(p3, 1);
    t.step(2);
    CHECK(t.use(p3, 2).state == KILN_NIMG_READY);
    CHECK(r.f.violations == 0 && q.f.violations == 0 && t.f.violations == 0);
}

// 7. a world change drops every key; no world: Deferred/NotReady
void test_world() {
    Rig r;
    const KilnHandle p = r.pool(), p2 = r.pool(8);
    r.supply(p, 1, 8, 8);
    r.supply(p2, 2, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.supply(p, 3, 8, 8);  // queued
    const int calls = r.f.calls;
    r.c.world(0);  // left the world: no game call
    CHECK(r.f.calls == calls);
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING && r.use(p2, 2).state == KILN_NIMG_MISSING && r.use(p, 3).state == KILN_NIMG_MISSING);
    uint32_t why = 0;
    CHECK(r.supply(p, 1, 8, 8, 1, &why) == knimg::kDeferred && why == knimg::kNotReady);
    r.step(4);
    r.c.ui_frame();
    CHECK(r.c.free_images() == 2 && r.f.uploads == 2);
    r.c.world(78);  // another world: the pools stay
    CHECK(r.supply(p, 1, 8, 8) == knimg::kAccepted);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY && r.f.allocs == 2);  // reused a kept image
    // a change straight from one world to another drops the keys too
    r.c.world(79);
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING);
    CHECK(r.f.violations == 0);
}

// 8. the render-graph owner changed: every image is forgotten without a game call, every key MISSING, said once
void test_renderer_change() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.supply(p, 2, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.supply(p, 2, 8, 8);
    const int rel = r.f.releases, unreg = r.f.unregisters;
    r.frame.owner = 0x9000;
    r.f.owner = 0x9000;
    r.step();
    CHECK(r.f.releases == rel && r.f.unregisters == unreg);
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING && r.use(p, 2).state == KILN_NIMG_MISSING);
    CHECK(r.c.images() == 0 && r.f.said("render-graph owner changed") == 1);
    CHECK(r.supply(p, 1, 8, 8) == knimg::kAccepted);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    // no owner this frame: nothing happens, nothing is forgotten
    r.frame.owner = 0;
    r.step();
    CHECK(r.use(p, 1).state == KILN_NIMG_READY && r.f.said("render-graph owner changed") == 1);
}

// 9. the game destroys a registry: its ids are forgotten (never unregistered); another registry registers anew
void test_registry_destroy() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.step(2);
    const auto a = r.use(p, 1);
    CHECK(a.state == KILN_NIMG_READY);
    const int calls = r.f.calls;
    r.c.registry_destroyed(0x5000);
    CHECK(r.f.calls == calls);
    r.f.ids.clear();  // what the game's destruction does
    r.w.registry = 0x6000;
    const auto b = r.use(p, 1);
    CHECK(b.state == KILN_NIMG_READY && r.f.registers == 2);
    r.c.release(p, 1);
    r.step(4);
    r.c.ui_frame();
    CHECK(r.f.unregisters == 0);  // free list: the id stays with the image
    // a widget that is not a drawing context: READY never answers there
    Widget none{0};
    KilnNativeImageUse u{};
    u.size = sizeof u;
    r.supply(p, 2, 8, 8);
    r.step(2);
    CHECK(r.c.resolve(p, 2, &none, &u) == KILN_OK && u.state == KILN_NIMG_PENDING);
    CHECK(r.f.violations == 0);
}

// 10. an owner retiring: its pools go at once (no game call), their images retire through the clock
void test_owner_retire() {
    Rig r;
    const KilnHandle p = r.pool(5), keep = r.pool(6);
    r.supply(p, 1, 8, 8);
    r.supply(keep, 1, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.supply(p, 2, 8, 8);
    const int calls = r.f.calls;
    r.c.owner_retiring(5);
    CHECK(r.f.calls == calls);
    KilnNativeImageUse u{};
    u.size = sizeof u;
    CHECK(r.c.resolve(p, 1, &r.w, &u) == KILN_ERR_NOT_FOUND);
    uint32_t s = 0, y = 0;
    const auto px = tile(8, 8, 1);
    CHECK(r.c.supply(p, 1, 8, 8, px.data(), 0, &s, &y) == KILN_ERR_NOT_FOUND);
    KilnHandle again = 0;
    CHECK(r.c.pool_create(5, &again) == KILN_ERR_REVOKED && again == 0);
    CHECK(r.use(keep, 1).state == KILN_NIMG_READY);
    r.step(4);
    CHECK(r.c.free_images() == 1);
    CHECK(r.c.pool_destroy(keep) == KILN_OK && r.c.pool_destroy(keep) == KILN_ERR_NOT_FOUND);
    r.step(4);
    CHECK(r.c.free_images() == 2 && r.f.violations == 0);
}

// 11. a fault in a game call turns native images off for the session
void test_fault() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.supply(p, 2, 8, 8);
    r.f.fault_upload = true;
    r.step();
    char why[160];
    CHECK(r.c.take_fault(why) && std::strstr(why, "upload") && !r.c.take_fault(why));
    CHECK(r.c.off() && r.use(p, 1).state == KILN_NIMG_MISSING);
    uint32_t y = 0;
    CHECK(r.supply(p, 3, 8, 8, 1, &y) == knimg::kDeferred && y == knimg::kNotReady);
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    CHECK(r.c.status(0, &s) == KILN_OK && s.available == 0 && std::strstr(s.reason, "off for this session"));
    const int calls = r.f.calls;
    r.step(3);
    r.c.ui_frame();
    CHECK(r.f.calls == calls);  // nothing touched again
    // a fault on the UI thread too
    Rig q;
    const KilnHandle p2 = q.pool();
    q.supply(p2, 1, 8, 8);
    q.step(2);
    q.f.fault_bind = true;
    CHECK(q.use(p2, 1).state == KILN_NIMG_MISSING && q.c.off());
}

// 12. arguments: NULLs, short records, refusals, unknown pools, owner 0
void test_arguments() {
    Rig r;
    KilnHandle p = 0;
    CHECK(r.c.pool_create(0, &p) == KILN_ERR_INVALID_ARGUMENT && r.c.pool_create(5, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    p = r.pool();
    const auto px = tile(4, 4, 1);
    uint32_t s = 9, y = 9;
    CHECK(r.c.supply(p, 1, 4, 4, nullptr, 0, &s, &y) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(r.c.supply(p, 1, 4, 4, px.data(), 0, nullptr, &y) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(r.c.supply(p, 1, 4, 4, px.data(), 0, &s, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(r.c.supply(999, 1, 4, 4, px.data(), 0, &s, &y) == KILN_ERR_NOT_FOUND);
    CHECK(r.c.supply(p, 0, 4, 4, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kRefused && y == knimg::kBadKey);
    CHECK(r.c.supply(p, 1, 0, 4, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kRefused && y == knimg::kBadSize);
    CHECK(r.c.supply(p, 1, 4, 0, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kRefused && y == knimg::kBadSize);
    CHECK(r.c.supply(p, 1, 0x40000000u, 1, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kRefused && y == knimg::kBadSize);
    CHECK(r.c.supply(p, 1, 4, 4, px.data(), 15, &s, &y) == KILN_OK && s == knimg::kRefused && y == knimg::kBadStride);
    // a stride with padding: only width * 4 bytes of each row are taken
    std::vector<uint8_t> padded(3 * 24 + 16, 0xee);
    for (int row = 0; row < 4; ++row) std::memset(&padded[row * 24], row + 1, 16);
    CHECK(r.c.supply(p, 7, 4, 4, padded.data(), 24, &s, &y) == KILN_OK && s == knimg::kAccepted && y == knimg::kWhyNone);
    r.step(2);
    CHECK(r.use(p, 7).state == KILN_NIMG_READY && r.f.pixel(1, 3, 2) == 0x03030303u && r.f.pixel(1, 0, 3) == 0x04040404u);
    KilnNativeImageUse u{};
    u.size = 23;
    CHECK(r.c.resolve(p, 7, &r.w, &u) == KILN_ERR_INVALID_ARGUMENT && r.c.resolve(p, 7, &r.w, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    u.size = sizeof u;
    CHECK(r.c.resolve(p, 7, nullptr, &u) == KILN_ERR_INVALID_ARGUMENT && r.c.resolve(999, 7, &r.w, &u) == KILN_ERR_NOT_FOUND);
    CHECK(r.c.resolve(p, 0, &r.w, &u) == KILN_OK && u.state == KILN_NIMG_MISSING);
    KilnNativeImageStatus st{};
    st.size = KILN_NATIVE_IMAGE_STATUS_V1_SIZE - 1;
    CHECK(r.c.status(p, &st) == KILN_ERR_INVALID_ARGUMENT && r.c.status(p, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    // a v1 caller (208 bytes): the v1 record and its size back, nothing written past it
    std::memset(&st, 0xab, sizeof st);
    st.size = KILN_NATIVE_IMAGE_STATUS_V1_SIZE;
    CHECK(r.c.status(p, &st) == KILN_OK && st.size == KILN_NATIVE_IMAGE_STATUS_V1_SIZE && st.available == 1 &&
          st.tiles == 0xababababu && st.reserved == 0xababababu);
    st.size = sizeof st + 8;  // a later, larger caller: the record this service knows (key 7, READY, is the one tile)
    CHECK(r.c.status(p, &st) == KILN_OK && st.size == sizeof st && st.tiles == 1 && st.reserved == 0);
    st.size = sizeof st;
    CHECK(r.c.status(999, &st) == KILN_ERR_NOT_FOUND);
    CHECK(r.c.release(999, 1) == KILN_ERR_NOT_FOUND && r.c.clear(999) == KILN_ERR_NOT_FOUND && r.c.set_idle(999, 1) == KILN_ERR_NOT_FOUND);
    CHECK(r.c.clear(p) == KILN_OK && r.use(p, 7).state == KILN_NIMG_MISSING);
    // not available yet: supply defers with the reason, resolve says MISSING, status says why
    Fake f2;
    knimg::Core c2(f2);
    KilnHandle p2 = 0;
    CHECK(c2.pool_create(5, &p2) == KILN_OK);
    CHECK(c2.supply(p2, 1, 4, 4, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kDeferred && y == knimg::kNotReady);
    CHECK(c2.status(0, &st) == KILN_OK && st.available == 0 && st.reason[0]);
    c2.set_available(false, "ui/ImageUpload did not resolve");
    CHECK(c2.status(0, &st) == KILN_OK && std::strstr(st.reason, "ui/ImageUpload"));
}

// 13. upload priority: keys resolved PENDING in the last UI frame first, then the oldest
void test_priority() {
    Rig r;
    const KilnHandle p = r.pool();
    r.frame.heap_limit = 160 << 10;  // one 64 KiB tile a frame
    for (uint64_t k = 1; k <= 5; ++k) r.supply(p, k, 128, 128);
    CHECK(r.use(p, 4).state == KILN_NIMG_PENDING);  // the map asked for key 4
    r.step();                                       // 4 uploads
    r.step();                                       // 4 READY, 1 uploads (the oldest)
    CHECK(r.use(p, 4).state == KILN_NIMG_READY && r.f.uploads == 2);
    CHECK(r.use(p, 1).state == KILN_NIMG_PENDING);
    CHECK(r.use(p, 5).state == KILN_NIMG_PENDING);  // the map asks for key 5 now
    r.step();                                       // 1 READY, 5 uploads before 2 and 3
    r.step();                                       // 5 READY, 2 uploads
    CHECK(r.use(p, 1).state == KILN_NIMG_READY && r.use(p, 5).state == KILN_NIMG_READY);
    CHECK(r.use(p, 2).state == KILN_NIMG_PENDING && r.use(p, 3).state == KILN_NIMG_PENDING);
    r.step();
    CHECK(r.use(p, 2).state == KILN_NIMG_READY && r.use(p, 3).state == KILN_NIMG_PENDING);
}

// 14. housekeeping: a free image no key took for kFreeFrames render frames goes back to the game
void test_free_housekeeping() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.step(2);
    r.use(p, 1);
    r.c.release(p, 1);
    r.step(4);
    r.c.ui_frame();
    CHECK(r.c.free_images() == 1 && r.f.releases == 0);
    r.step(int(knimg::kFreeFrames) - 10);
    r.c.ui_frame();
    CHECK(r.f.releases == 0);
    r.step(12);
    r.c.ui_frame();
    r.step(1);
    CHECK(r.f.unregisters == 1 && r.f.releases == 1 && r.c.images() == 0 && r.f.live.empty());
    CHECK(r.f.violations == 0);
}

// 15. the UI registry full (UiImageRegister answers 0): PENDING, and the least recently drawn image makes room
void test_registry_full() {
    Rig r;
    r.f.id_capacity = 2;
    const KilnHandle p = r.pool();
    for (uint64_t k = 1; k <= 3; ++k) r.supply(p, k, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.step();
    CHECK(r.use(p, 2).state == KILN_NIMG_READY);
    CHECK(r.use(p, 3).state == KILN_NIMG_PENDING);  // no id left
    CHECK(r.f.said("UI image registry") == 1);
    r.step(3);
    r.c.ui_frame();  // the victim's id goes (UI thread)
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING);
    CHECK(r.use(p, 3).state == KILN_NIMG_READY);
    CHECK(r.f.violations == 0);
}

// 16. Upload gave no mapping (the game's upload memory ran out; it still queues its copy, RE.md 8): the key goes back
// to MISSING (said once), the image is kept, and the layer's next supply lands
void test_failed_mapping() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8, 0x0a0a0a0a);
    r.f.map_null = true;
    r.step();
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING && r.f.said("no mapped memory") == 1);
    r.supply(p, 1, 8, 8, 0x0a0a0a0a);
    r.step();
    CHECK(r.use(p, 1).state == KILN_NIMG_MISSING && r.f.said("no mapped memory") == 1);
    r.f.map_null = false;
    r.supply(p, 1, 8, 8, 0x0b0b0b0b);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);
    r.step(2);
    CHECK(r.c.free_images() == 1 && r.f.violations == 0);  // the second image; the first holds the tile now
}

// 17. ids are unregistered only on the UI thread, before the image is released on the render thread; the device is
// small, so images are reused, evicted and given back all the time
void test_threads() {
    Rig r;
    r.f.check_threads = true;
    r.f.capacity = 9;
    const KilnHandle p = r.pool();
    std::atomic<bool> stop{false}, started{false};
    std::atomic<int> phase{0};
    r.f.render_thread = std::this_thread::get_id();
    std::thread ui([&] {
        {
            std::lock_guard lk(r.f.mu);
            r.f.ui_thread = std::this_thread::get_id();
        }
        started = true;
        while (!stop.load()) {
            for (uint64_t k = 1; k <= 6; ++k) r.use(p, k);
            r.c.ui_frame();
            ++phase;
            std::this_thread::yield();
        }
    });
    while (!started.load()) std::this_thread::yield();
    for (int round = 0; round < 40; ++round) {
        for (uint64_t k = 1; k <= 6; ++k) {
            if (round % 2 == 0) r.c.release(p, k);
            r.supply(p, k, 8 + 8 * uint32_t(round % 3), 8);
        }
        for (int i = 0; i < 8; ++i) {
            const int at = phase.load();
            while (phase.load() == at) std::this_thread::yield();
            {
                std::lock_guard lk(r.f.mu);
                r.f.next += 1;
                r.f.completed = r.f.next - 2;
            }
            r.c.pump(r.frame);
        }
    }
    stop = true;
    ui.join();
    CHECK(r.f.violations == 0 && r.f.unregisters > 0 && r.f.releases > 0);
}

// 20. the render thread moves the clock on between resolve's stamp and its bind (the game calls run outside the lock):
// the draw lands after the newer next, so the image's last use follows the clock read after the bind; a same-size tile
// reuses it only once that frame is done
void test_clock_moves_during_bind() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 4, 4);
    r.step(2);
    r.f.next = 30, r.f.completed = 28;
    r.f.advance_at_bind = 1;
    CHECK(r.use(p, 1).state == KILN_NIMG_READY);  // stamped at next 30, bound at next 31: the draw may land in 32
    r.f.advance_at_bind = 0;
    r.c.release(p, 1);
    r.f.next = 33, r.f.completed = 31;  // frame 31 done, 32 may still draw it
    r.pump();
    CHECK(r.c.free_images() == 0);
    r.supply(p, 2, 4, 4);
    r.pump();
    CHECK(r.f.allocs == 2);  // a new image, not the one frame 32 may draw
    r.f.next = 34, r.f.completed = 32;
    r.pump();
    CHECK(r.c.free_images() == 1);
    r.supply(p, 3, 4, 4);
    r.pump();
    CHECK(r.f.allocs == 2 && r.f.uploads == 3);  // now reused in place
    CHECK(r.f.violations == 0);
}

// 21. the epoch (KilnNativeImageUse.epoch): a renderer change moves it and every key answers MISSING; a world change, a
// registry's end and the service going off move it too; nothing else does
void test_epoch() {
    Rig r;
    const KilnHandle p = r.pool();
    r.supply(p, 1, 8, 8);
    r.supply(p, 2, 8, 8);
    r.step(2);
    const auto a = r.use(p, 1);
    CHECK(a.state == KILN_NIMG_READY && r.use(p, 2).epoch == a.epoch);
    r.step(3);
    r.c.release(p, 2);
    r.step();
    CHECK(r.use(p, 1).epoch == a.epoch && r.use(p, 9).epoch == a.epoch);  // uploads, releases, unknown keys: no move
    // the render-graph owner changes: the epoch moves, every key is MISSING
    r.frame.owner = 0x9000;
    r.f.owner = 0x9000;
    r.step();
    const auto b = r.use(p, 1);
    CHECK(b.state == KILN_NIMG_MISSING && b.epoch != a.epoch);
    CHECK(r.use(p, 2).state == KILN_NIMG_MISSING && r.use(p, 2).epoch == b.epoch);
    // a world change, a registry's end, a fault: each moves it once
    r.supply(p, 1, 8, 8);
    r.step(2);
    CHECK(r.use(p, 1).state == KILN_NIMG_READY && r.use(p, 1).epoch == b.epoch);
    r.c.world(78);
    const uint32_t c = r.use(p, 1).epoch;
    CHECK(c != b.epoch && r.use(p, 1).state == KILN_NIMG_MISSING);
    r.c.world(78);
    CHECK(r.use(p, 1).epoch == c);  // the same world: no move
    r.c.registry_destroyed(0x5000);
    const uint32_t d = r.use(p, 1).epoch;
    CHECK(d != c);
    r.supply(p, 1, 8, 8);
    r.f.fault_upload = true;
    r.step();
    CHECK(r.c.off() && r.use(p, 1).state == KILN_NIMG_MISSING && r.use(p, 1).epoch != d);
    CHECK(r.f.violations == 0);
}

// 19. backpressure: the copies waiting may hold up to pending_budget (the largest upload heap limit seen) of Kiln's
// memory; over it supply answers Deferred/Busy (kiln.map's KILN_MAP_SUPPLY_WHY_BUSY, told apart from OutOfMemory)
// before any copy; one copy is always taken when nothing waits
void test_backpressure() {
    Rig r;
    const KilnHandle p = r.pool();
    r.frame.heap_limit = 256 << 10;  // 256 KiB: 64 KiB a frame, the budget 256 KiB
    r.step();                        // the limit is read
    for (uint64_t k = 1; k <= 4; ++k) CHECK(r.supply(p, k, 64, 64) == knimg::kAccepted);  // 4 x 16 KiB
    CHECK(r.supply(p, 5, 128, 128) == knimg::kAccepted);                                 // 64 + 64 KiB
    CHECK(r.supply(p, 6, 128, 128) == knimg::kAccepted);                                 // 192 KiB
    uint32_t why = 0;
    CHECK(r.supply(p, 7, 128, 128, 1, &why) == knimg::kAccepted);                        // 256 KiB: full
    CHECK(r.supply(p, 8, 64, 64, 1, &why) == knimg::kDeferred && why == KILN_MAP_SUPPLY_WHY_BUSY);
    CHECK(r.use(p, 8).state == KILN_NIMG_MISSING);
    r.step();  // 64 KiB go up
    CHECK(r.supply(p, 8, 64, 64, 1, &why) == knimg::kAccepted);
    r.step(6);
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    r.c.status(0, &s);
    CHECK(s.pending == 0 && s.images == 8);
    // nothing waits: a tile up to half the limit is always taken
    CHECK(r.supply(p, 9, 128, 256, 1, &why) == knimg::kAccepted);  // 128 KiB
    CHECK(r.f.violations == 0);
}

// 18. a supply storm from 8 threads while the render thread pumps and the UI thread resolves
void test_storm() {
    Rig r;
    r.f.capacity = 300;
    std::vector<KilnHandle> pools;
    for (int i = 0; i < 4; ++i) pools.push_back(r.pool(10 + i));
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> accepted{0}, deferred{0};
    std::thread render([&] {
        while (!stop.load()) {
            {
                std::lock_guard lk(r.f.mu);
                r.f.next += 1;
                r.f.completed = r.f.next - 2;
            }
            r.c.pump(r.frame);
            std::this_thread::yield();
        }
    });
    std::thread ui([&] {
        while (!stop.load()) {
            for (KilnHandle pl : pools)
                for (uint64_t k = 1; k <= 64; k += 7) r.use(pl, k);
            r.c.ui_frame();
            std::this_thread::yield();
        }
    });
    std::vector<std::thread> workers;
    for (int t = 0; t < 8; ++t)
        workers.emplace_back([&, t] {
            const auto px = tile(16, 16, 0x01010101u * uint32_t(t + 1));
            for (int i = 0; i < 400; ++i) {
                const KilnHandle pl = pools[size_t(i + t) % pools.size()];
                const uint64_t key = 1 + uint64_t(i * 7 + t) % 64;
                uint32_t s = 0, y = 0;
                if (r.c.supply(pl, key, 16, 16, px.data(), 0, &s, &y) == KILN_OK)
                    (s == knimg::kAccepted ? accepted : deferred) += 1;
                if (i % 50 == 0) r.c.release(pl, key);
                if (i % 133 == 0) r.c.set_idle(pl, uint32_t(i & 1));
            }
        });
    for (auto& w : workers) w.join();
    for (int i = 0; i < 50; ++i) std::this_thread::yield();
    stop = true;
    render.join();
    ui.join();
    KilnNativeImageStatus s{};
    s.size = sizeof s;
    CHECK(r.c.status(0, &s) == KILN_OK && s.uploaded > 0 && accepted.load() > 0);
    // drain: every queued key lands
    for (int i = 0; i < 400; ++i) r.step();
    r.c.status(0, &s);
    CHECK(s.pending == 0);
    CHECK(r.f.violations == 0);
    std::printf("storm: %llu accepted, %llu deferred, %llu uploaded, %u held\n", (unsigned long long)accepted.load(),
                (unsigned long long)deferred.load(), (unsigned long long)s.uploaded, s.images);
}
// 22. the game's Upload result block against Kiln's room (kiln#184): a build whose value is missing, zero or bigger than
// the room keeps native images off with a reason and Upload is never called; the recorded size fits
void test_upload_room() {
    char why[160] = "";
    CHECK(knimg::upload_room_fits(true, 0x40, 0x80, why));  // the recorded clients: 0x40 into the 0x80 room
    CHECK(knimg::upload_room_fits(true, 0x80, 0x80, why));  // exactly the room
    // too big for the room: the reason names the value
    CHECK(!knimg::upload_room_fits(true, 0x88, 0x80, why) && std::strstr(why, "ui/upload.result_bytes") && std::strstr(why, "larger"));
    // the 24-byte buffer of 0.2.0-dev.32.27 against the 0x40 block the game stores: what kiln#184 should have been caught by
    CHECK(!knimg::upload_room_fits(true, 0x40, 3 * sizeof(uint64_t), why) && std::strstr(why, "larger"));
    // missing, or 0: it did not resolve
    why[0] = 0;
    CHECK(!knimg::upload_room_fits(false, 0, 0x80, why) && std::strstr(why, "ui/upload.result_bytes") && std::strstr(why, "did not resolve"));
    why[0] = 0;
    CHECK(!knimg::upload_room_fits(true, 0, 0x80, why) && std::strstr(why, "did not resolve"));

    // ready() with a value that does not fit: the core is set off with that reason. A supply is Deferred/NotReady, the
    // pump and the UI frame make no game call (no Allocate, no Upload), and the status says why.
    for (const bool have : {true, false}) {
        Fake f;
        knimg::Core c(f);
        char reason[160] = "";
        CHECK(!knimg::upload_room_fits(have, 0x88, 0x80, reason));
        c.set_available(false, reason);
        c.world(77);
        knimg::Frame frame;
        frame.owner = f.owner;
        frame.heap_limit = 64ull << 20;
        KilnHandle p = 0;
        CHECK(c.pool_create(5, &p) == KILN_OK && p);
        const auto px = tile(8, 8, 0x11223344);
        uint32_t s = 0, y = 0;
        CHECK(c.supply(p, 1, 8, 8, px.data(), 0, &s, &y) == KILN_OK && s == knimg::kDeferred && y == knimg::kNotReady);
        for (int i = 0; i < 4; ++i) {
            f.next += 1;
            f.completed = f.next - 2;
            c.pump(frame);
            c.ui_frame();
        }
        CHECK(f.uploads == 0 && f.allocs == 0 && f.calls == 0);
        KilnNativeImageStatus st{};
        st.size = sizeof st;
        CHECK(c.status(0, &st) == KILN_OK && st.available == 0 && std::strstr(st.reason, "ui/upload.result_bytes"));
    }

    // the normal size: available, the same supply is accepted and the pump makes the one Upload
    Rig r;
    char ok[160] = "";
    CHECK(knimg::upload_room_fits(true, 0x40, 0x80, ok));
    const KilnHandle p = r.pool();
    CHECK(r.supply(p, 1, 8, 8) == knimg::kAccepted);
    r.step(2);
    CHECK(r.f.allocs == 1 && r.f.uploads == 1 && r.use(p, 1).state == KILN_NIMG_READY);
}
}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_state_machine();
    test_immutable_keys();
    test_clock_rule();
    test_pacing();
    test_eviction();
    test_out_of_memory();
    test_world();
    test_renderer_change();
    test_registry_destroy();
    test_owner_retire();
    test_fault();
    test_arguments();
    test_priority();
    test_free_housekeeping();
    test_registry_full();
    test_failed_mapping();
    test_threads();
    test_storm();
    test_backpressure();
    test_clock_moves_during_bind();
    test_epoch();
    test_upload_room();
    std::printf("native images: %d checks, %d failures\n", checks.load(), failures.load());
    return failures ? 1 : 0;
}
