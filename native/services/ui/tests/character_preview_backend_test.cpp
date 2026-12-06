// SPDX-License-Identifier: MIT
// Linux host only (kiln#167 steps 2c and 3): kiln.preview's engine backend. Part 1 drives the pure backend
// (character_preview_backend.h) with a fake engine and a fake overlay bridge; part 2 drives the real service glue
// (character_preview.cpp) through its recording hooks over fake game memory, fake engine functions and the REAL
// external-texture registry with a fake overlay device (vk_bridge_fake.h): publication, the draw lookup, drain before
// reuse and release, resize, swapchain recreation, the overlay going off, ui.character_preview. No game, GPU or Wine.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include "../character_preview.cpp"
#include "vk_bridge_fake.h"

namespace kui {
static KilnHandle next_image = 100;
static std::unordered_map<KilnHandle, KilnOwner> images;
KilnHandle image_create_preview(KilnOwner owner, uint32_t, uint32_t) {
    images[++next_image] = owner;
    return next_image;
}
void image_preview_resize(KilnHandle, uint32_t, uint32_t) {}
void image_free(KilnHandle h) { images.erase(h); }
static uint64_t presents = 0;
uint64_t vk_presents() { return presents; }
}
// kiln.render's GPU frame clock (gpu_frames.cpp; its own test is gpu_frames_test.cpp): the applications RecordFrame's
// entry link handed it
namespace kui::gpu_frames {
static std::vector<uintptr_t> noted;
void note_application(uintptr_t app) { noted.push_back(app); }
}
// kiln.ui.native_image's glue (native_images.cpp; its own tests: native_images_test.cpp, native_images_sigdb_test.py):
// the applications the RecordHook link handed its pump
namespace kui::native_images {
static std::vector<uintptr_t> pumped;
bool busy() { return false; }
void frame(uintptr_t app) { pumped.push_back(app); }
}

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

using namespace kpreview;

static Guid guid_of(std::initializer_list<int> bytes) {
    Guid g{};
    size_t n = 0;
    for (const int b : bytes) g[n++] = static_cast<uint8_t>(b);
    return g;
}
template <class T> static T at(const Options& o, size_t offset) {
    T v{};
    std::memcpy(&v, o.data() + offset, sizeof v);
    return v;
}

// ---------------- the stock callers' layouts (since 0.2.0-dev.32.16 sigdb captures, not Kiln's numbers) ----------------
// The factory call's config and result (ClientCreate, rsp slots) and the target description (StockTarget, rbp slots) as
// the game's code lays them out: the d8 bytes every client 26430625..27093864 has there (ui_layouts_sigdb_test.py).
static FactorySlots stock_factory() {
    FactorySlots s;
    s.config = 0x40, s.resources = 0x40, s.renderer = 0x48, s.shared = 0x50, s.color_helper = 0x58, s.size = 0x60;
    s.flag = 0x68, s.result = 0x20, s.status = 0x20, s.made = 0x28;
    return s;
}
static TargetSlots stock_target() {
    TargetSlots s;
    s.desc = 0xc8, s.width = 0xcc, s.height = 0xd0, s.depth = 0xd4, s.flags = 0xd8, s.kind = 0xdc, s.format = 0xdd;
    s.usage = 0xde, s.zero_q0 = 0xe0, s.zero_q1 = 0xe8, s.zero_d = 0xf0, s.zero_b0 = 0xf4, s.zero_b1 = 0xf6;
    return s;
}
static void captured_layouts() {
    // the factory: the config's fields and the result's status and instance, as 0.2.0-dev.32.13 compiled them in
    FactoryLayout f;
    CHECK(resolve_factory_layout(stock_factory(), 0x30, 0x20, &f));
    CHECK(f.resources == 0 && f.renderer == 8 && f.shared == 0x10 && f.color_helper == 0x18 && f.size == 0x20 && f.flag == 0x28);
    CHECK(f.status == 0 && f.made == 8);
    uint8_t config[0x30];
    std::memset(config, 0xee, sizeof config);
    fill_factory_config(config, sizeof config, f, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555);
    uint64_t q = 0;
    std::memcpy(&q, config + 0x00, 8); CHECK(q == 0x1111);
    std::memcpy(&q, config + 0x08, 8); CHECK(q == 0x2222);
    std::memcpy(&q, config + 0x10, 8); CHECK(q == 0x3333);
    std::memcpy(&q, config + 0x18, 8); CHECK(q == 0x4444);
    std::memcpy(&q, config + 0x20, 8); CHECK(q == 0x5555);
    CHECK(config[0x28] == 0 && config[0x2f] == 0);  // the flag and the rest: zero, as Kiln's zeroed struct had them
    // another build's layout (size and colour helper swapped, the blocks lower in the frame): the fields follow it
    FactorySlots moved = stock_factory();
    moved.config = 0x30, moved.resources = 0x30, moved.renderer = 0x38, moved.shared = 0x40, moved.size = 0x48;
    moved.color_helper = 0x50, moved.flag = 0x58, moved.result = 0x10, moved.status = 0x10, moved.made = 0x18;
    CHECK(resolve_factory_layout(moved, 0x30, 0x20, &f) && f.size == 0x18 && f.color_helper == 0x20 && f.flag == 0x28);
    std::memset(config, 0xee, sizeof config);
    fill_factory_config(config, sizeof config, f, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555);
    std::memcpy(&q, config + 0x18, 8); CHECK(q == 0x5555);
    std::memcpy(&q, config + 0x20, 8); CHECK(q == 0x4444);
    // refusals: all or nothing, the result untouched
    const FactoryLayout keep = f;
    auto refused = [&](FactorySlots s, size_t config_room = 0x30, size_t result_room = 0x20) {
        FactoryLayout out = keep;
        return !resolve_factory_layout(s, config_room, result_room, &out) && out.size == keep.size && out.made == keep.made;
    };
    FactorySlots bad = stock_factory();
    bad.resources = 0x3f;  // a field before the config
    CHECK(refused(bad));
    bad = stock_factory(), bad.flag = 0x70;  // the flag past Kiln's 0x30 bytes
    CHECK(refused(bad));
    bad = stock_factory(), bad.size = 0x6c;  // a qword that would end past the room
    CHECK(refused(bad));
    bad = stock_factory(), bad.status = 0x1f;  // the status before the result
    CHECK(refused(bad));
    bad = stock_factory(), bad.made = 0x3a;  // the instance past the result's room
    CHECK(refused(bad));
    bad = stock_factory(), bad.renderer = 0x44;  // two fields over each other
    CHECK(refused(bad));
    bad = stock_factory(), bad.made = 0x20;  // the instance on the status byte
    CHECK(refused(bad));
    CHECK(refused(stock_factory(), 0x28));  // a room that does not hold the flag
    CHECK(refused(stock_factory(), 0x30, 0x0f));
    // the description: rbp slots below zero (C8 = -0x38), the fields from there
    TargetLayout t;
    size_t extent = 0;
    CHECK(resolve_target_layout(stock_target(), 0x30, &t, &extent));
    CHECK(t.width == 4 && t.height == 8 && t.depth == 0xc && t.flags == 0x10 && t.kind == 0x14 && t.format == 0x15 &&
          t.usage == 0x16 && extent == 0x2f);
    uint8_t d[0x30];
    std::memset(d, 0xee, sizeof d);
    fill_target_description(d, sizeof d, t, 1920, 1080, 1, 0x1010001, 1, 0x2b, 0x4c);
    uint32_t v = 0;
    std::memcpy(&v, d + 4, 4); CHECK(v == 1920);
    std::memcpy(&v, d + 8, 4); CHECK(v == 1080);
    std::memcpy(&v, d + 0xc, 4); CHECK(v == 1);
    std::memcpy(&v, d + 0x10, 4); CHECK(v == 0x1010001);
    uint16_t u = 0;
    std::memcpy(&u, d + 0x16, 2); CHECK(u == 0x4c);
    CHECK(d[0] == 0 && d[0x14] == 1 && d[0x15] == 0x2b && d[0x18] == 0 && d[0x2e] == 0 && d[0x2f] == 0);
    TargetSlots swapped = stock_target();  // width and height the other way round: followed
    swapped.width = 0xd0, swapped.height = 0xcc;
    CHECK(resolve_target_layout(swapped, 0x30, &t, &extent) && t.width == 8 && t.height == 4 && extent == 0x2f);
    TargetSlots tb = stock_target();
    tb.zero_b1 = 0x08;  // past the frame pointer: out of the description
    CHECK(!resolve_target_layout(tb, 0x30, &t, &extent));
    tb = stock_target(), tb.width = 0xc4;  // before the description
    CHECK(!resolve_target_layout(tb, 0x30, &t, &extent));
    tb = stock_target(), tb.zero_b1 = 0xf8;  // its last byte past Kiln's room
    CHECK(!resolve_target_layout(tb, 0x30, &t, &extent));
    tb = stock_target(), tb.format = 0xdc;  // the format on the kind byte
    CHECK(!resolve_target_layout(tb, 0x30, &t, &extent));
    tb = stock_target(), tb.usage = 0xdd;  // the usage over the format
    CHECK(!resolve_target_layout(tb, 0x30, &t, &extent));
    CHECK(!resolve_target_layout(stock_target(), 0x2e, &t, &extent));
}

// ---------------- part 0: pure rules ----------------
static void pure_rules() {
    // the engine clock (0x140861990+0x3e8..+0x43f)
    constexpr int64_t inf = INT64_MAX, ninf = INT64_MIN;
    CHECK(elapsed_time(1000, 400) == 600 && elapsed_time(5, 5) == 0 && elapsed_time(-3, 4) == -7);
    CHECK(elapsed_time(inf, inf) == 0 && elapsed_time(inf, 7) == inf && elapsed_time(ninf, ninf) == 0);
    CHECK(elapsed_time(ninf, 7) == ninf && elapsed_time(7, inf) == ninf && elapsed_time(7, ninf) == inf);
    // GUIDs as 0x1402b1ab0 parses them, and 0x140223400's hash
    Guid g{};
    CHECK(parse_engine_guid("d86c7efa-d930-40d3-b1df-348406c20af4", 36, &g));
    CHECK(g == guid_of({0xfa, 0x7e, 0x6c, 0xd8, 0x30, 0xd9, 0xd3, 0x40, 0xb1, 0xdf, 0x34, 0x84, 0x06, 0xc2, 0x0a, 0xf4}));
    CHECK(parse_engine_guid("001b080f-0069-419c-b981-5ca01ffcb1d1", 36, &g) && engine_guid_hash(g) == 0x9e099cfcu);
    CHECK(parse_engine_guid("853BC4C5-C554-4416-B5B9-122AED6659C6", 36, &g));
    CHECK(g == guid_of({0xc5, 0xc4, 0x3b, 0x85, 0x54, 0xc5, 0x16, 0x44, 0xb5, 0xb9, 0x12, 0x2a, 0xed, 0x66, 0x59, 0xc6}));
    CHECK(!parse_engine_guid("d86c7efa-d930-40d3-b1df-348406c20af", 35, &g));
    CHECK(!parse_engine_guid("d86c7efa_d930-40d3-b1df-348406c20af4", 36, &g));
    CHECK(!parse_engine_guid("d86c7efa-d930-40d3-b1df-348406c20afg", 36, &g));
    CHECK(engine_guid_hash(Guid{}) == 0 && !initialized(Guid{}));
    // the camera: look-at and distance as authored, pitch/yaw/FOV times degrees-to-radians
    const float raw[7] = {1, 2, 3, 4, 90, 180, 45};
    const float d2r = static_cast<float>(3.14159265358979323846 / 180.0);
    const Camera cam = camera_from_view(raw, d2r);
    CHECK(cam.v[0] == 1 && cam.v[3] == 4 && cam.v[4] == 90 * d2r && cam.v[5] == 180 * d2r && cam.v[6] == 45 * d2r);
    // fences: two more engine frames by epoch AND presents, even from a zero present origin
    const uint64_t f = fence_of({10, 50});
    CHECK(fence_done(0, {0, 0}) && !fence_done(f, {11, 60}) && !fence_done(f, {12, 51}) && fence_done(f, {12, 52}));
    CHECK(!fence_done(fence_of({10, 0}), {12, 0}) && !fence_done(fence_of({10, 0}), {11, 900}));
    CHECK(!fence_done(fence_of({10, 0}), {12, 1}) && fence_done(fence_of({10, 0}), {12, 2}));
    CHECK(fence_done(fence_of({0xffffffffu, 0xffffffffu}), {1, 1}));  // wraps
    // the options record: every field of the stock description's tail, zero padding, the validity byte
    Inputs in;
    for (size_t n = 0; n != kPrefixBytes; ++n) in.prefix[n] = static_cast<uint8_t>(n * 7);
    in.prefix_mask = 0x11; in.selection_mask = 0x22; in.hair_color = 0x33; in.beard_color = 0x44; in.gender = 1;
    SceneRefs refs;
    refs.scene.fill(0x5c); refs.post.fill(0x9d);
    DescriptionConstants k;
    k.animation.fill(0xa1); k.gender0.fill(0xb0); k.gender1.fill(0xb1); k.hash = 0x9e099cfc;
    Options o;
    o.fill(0xee);
    build_options(o, in, cam, refs, k, 0.5f, 320, 240);
    using L = OptionsLayout;
    CHECK(std::memcmp(o.data(), in.prefix.data(), kPrefixBytes) == 0);
    CHECK(at<float>(o, L::camera) == 1 && at<float>(o, L::camera + 24) == 45 * d2r);
    CHECK(at<float>(o, L::rect) == 0 && at<float>(o, L::rect + 4) == 0 && at<float>(o, L::rect + 8) == 320 && at<float>(o, L::rect + 12) == 240);
    CHECK(o[L::scene] == 0x5c && o[L::scene + 15] == 0x5c && o[L::post] == 0x9d && o[L::post + 15] == 0x9d);
    CHECK(o[L::animation] == 0xa1 && o[L::gender] == 0xb1 && o[L::gender + 15] == 0xb1);
    CHECK(o[L::flag0] == 0 && o[L::flag1] == 1 && o[0x8ae] == 0 && o[0x8af] == 0);
    CHECK(at<uint32_t>(o, L::hair) == 0x33 && at<uint32_t>(o, L::beard) == 0x44 && at<uint32_t>(o, L::hash) == 0x9e099cfc);
    CHECK(at<float>(o, L::rotation) == 0.5f && at<float>(o, L::optional_value) == 0 && o[L::optional_on] == 0);
    CHECK(o[0x8c5] == 0 && o[0x8c6] == 0 && o[0x8c7] == 0);
    CHECK(at<uint32_t>(o, L::prefix_mask) == 0x11 && at<uint32_t>(o, L::selection_mask) == 0x22);
    CHECK(o[L::valid] == 1 && o[0x8d1] == 0 && o[0x8d2] == 0 && o[0x8d3] == 0 && o.size() == 0x8d4);
    in.gender = 0;
    build_options(o, in, cam, refs, k, 0, 1, 1);
    CHECK(o[L::gender] == 0xb0);
    in.gender = 2;
    build_options(o, in, cam, refs, k, 0, 1, 1);
    CHECK(o[L::gender] == 0 && o[L::gender + 15] == 0);  // any other value: the zero GUID, as stock
}

// ---------------- part 1: the backend over a fake engine ----------------
struct FakeEngine final : Engine {
    unsigned creates = 0, destroys = 0, allocs = 0, releases = 0, updates = 0, renders = 0;
    bool fail_create = false, fault_render = false, pending = false, fault_alloc = false, skip_render = false;
    bool not_vulkan = false, cube = false, fault_texture = false;
    std::vector<uint64_t> attempted;  // every target a render was asked for, recorded or not
    uint64_t next_ref = 0x5000;
    std::set<uint64_t> live_refs;
    std::set<uintptr_t> live_previews;
    std::vector<uint64_t> rendered, released;
    std::vector<std::pair<uint32_t, uint32_t>> sizes;
    std::map<uint64_t, std::pair<uint32_t, uint32_t>> ref_size;
    int64_t elapsed = -1, now = -1;
    uintptr_t context = 0, destroyed_with = 0;
    Call create(uintptr_t client, uintptr_t* preview) override {
        ++creates;
        if (fail_create) return Call::failed;
        *preview = 0x7000 + creates + (client << 8);
        live_previews.insert(*preview);
        return Call::ok;
    }
    Call destroy(uintptr_t client, uintptr_t preview) override {
        ++destroys;
        destroyed_with = client;
        live_previews.erase(preview);
        return Call::ok;
    }
    Call allocate(uintptr_t, uint32_t w, uint32_t h, ImageRef* out) override {
        ++allocs;
        if (fault_alloc) return Call::faulted;
        out->lo = ++next_ref; out->hi = 7;
        live_refs.insert(out->lo);
        sizes.push_back({w, h});
        ref_size[out->lo] = {w, h};
        return Call::ok;
    }
    Call release(uintptr_t, ImageRef* ref) override {
        ++releases;
        released.push_back(ref->lo);
        live_refs.erase(ref->lo);
        *ref = {};
        return Call::ok;
    }
    Call update(uintptr_t, const Options&, int64_t n, int64_t e) override {
        ++updates; now = n; elapsed = e;
        return Call::ok;
    }
    Call render(uintptr_t, const ImageRef& target, uintptr_t ctx, const Options& o) override {
        attempted.push_back(target.lo);
        if (fault_render) return Call::faulted;
        if (skip_render) return Call::failed;  // resources unresolved: Render returns without recording
        ++renders;
        rendered.push_back(target.lo);
        context = ctx;
        return o[OptionsLayout::valid] == 1 ? Call::ok : Call::failed;
    }
    Call published(const ImageRef& target, PublishedTarget* out) override {
        if (pending) return Call::failed;
        out->width = ref_size[target.lo].first; out->height = ref_size[target.lo].second; out->format = 0x25;
        return Call::ok;
    }
    static uint64_t image_of(uint64_t ref) { return 0x1000000 + ref; }
    Call texture(const ImageRef& target, TextureFacts* out, const char** why) override {
        if (fault_texture) return Call::faulted;
        if (not_vulkan) return *why = "the game's graphics device for the preview target is not its Vulkan backend", Call::failed;
        out->image = image_of(target.lo); out->device = 0xDE;
        out->width = ref_size[target.lo].first; out->height = ref_size[target.lo].second;
        out->layers = 1; out->type = cube ? 3 : 1; out->format = 0x25; out->samples = 1; out->mips = 1; out->usage = 0x4c;
        return Call::ok;
    }
};

// The overlay's external textures as the backend sees them. A texture is idle unless the test says a frame that
// sampled it is in flight; gone once released and idle (or, with `deferred`, only after the overlay's next collect()).
struct FakeBridge final : Bridge {
    struct Tex {
        TextureFacts f;
        uint32_t state = kTexPending;
        bool released = false, busy = false, collected = false;
        char why[112] = "";
    };
    std::map<uint64_t, Tex> t;
    uint64_t next = 0;
    unsigned adds = 0;
    size_t budget = 16;
    bool deferred = false;
    size_t live() const {
        size_t n = 0;
        for (const auto& [id, x] : t) n += !(x.released && (x.collected || !deferred) && !x.busy);
        return n;
    }
    uint64_t add(const TextureFacts& f) override {
        if (live() >= budget) return 0;
        ++adds;
        t[++next].f = f;
        return next;
    }
    void release(uint64_t id) override { if (t.count(id)) t[id].released = true; }
    uint32_t state(uint64_t id, char (*why)[112]) override {
        if (!t.count(id) || t[id].released) return kTexUnknown;
        if (why) std::snprintf(*why, sizeof *why, "%s", t[id].why);
        return t[id].state;
    }
    bool idle(uint64_t id) override { return !t.count(id) || !t[id].busy; }
    bool gone(uint64_t id) override {
        if (!t.count(id)) return true;
        const Tex& x = t[id];
        return x.released && !x.busy && (!deferred || x.collected);
    }
    void collect() { for (auto& [id, x] : t) if (x.released && !x.busy) x.collected = true; }
};

static FrameState frame_at(uint32_t epoch, uint32_t presents, bool inputs = true, uintptr_t client = 0xC1) {
    FrameState f;
    f.app = 0xA11; f.client = client; f.context = 0xF00 + epoch; f.ready = client != 0; f.inputs = inputs;
    f.now = epoch * 1000; f.previous = f.now - 16;
    f.clock = {epoch, presents};
    f.refs.scene.fill(1); f.refs.post.fill(2);
    return f;
}
static void run(Core& core, Backend& b, const FrameState& f) {
    b.begin_frame(f);
    core.drain();
    if (f.inputs && f.ready) core.produce_all(f.clock.epoch);
    b.end_frame();
}
static KilnPreviewInfo info(Core& core, KilnHandle h) {
    KilnPreviewInfo i{}; i.size = sizeof i;
    CHECK(core.info(h, &i) == KILN_OK);
    return i;
}

static void backend_contract() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core;
    CHECK(core.attach(&b, false));
    core.bind(3, 17, 1);
    // demand 0: a frame retires nothing, calls nothing
    run(core, b, frame_at(1, 1));
    CHECK(e.creates == 0 && e.allocs == 0 && e.updates == 0 && e.renders == 0 && !core.busy());
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h) == KILN_OK && core.busy());
    // no fresh snapshot: no instance, no render
    run(core, b, frame_at(2, 2, false));
    CHECK(e.creates == 0 && e.renders == 0 && info(core, h).state == KILN_PREVIEW_WAITING);
    // no frame context: the instance may exist, nothing is recorded
    FrameState nocontext = frame_at(3, 3);
    nocontext.context = 0;
    run(core, b, nocontext);
    CHECK(e.creates == 1 && e.allocs == 0 && e.updates == 0 && e.renders == 0 && info(core, h).state == KILN_PREVIEW_WAITING);
    // two-slot rotation: slot 0, slot 1, slot 0 again once its frame is two engine frames old
    run(core, b, frame_at(4, 4));
    CHECK(e.allocs == 1 && e.renders == 1 && e.context == 0xF04 && e.elapsed == 16 && e.now == 4000);
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 4);
    PublishedTarget p;
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 0 && p.width == 64 && p.height == 48 && p.format == 0x25 && p.frame == 4);
    const uint64_t slot0 = p.ref.lo;
    run(core, b, frame_at(5, 5));
    CHECK(e.allocs == 2 && e.renders == 2 && e.elapsed == 1000);  // the instance's own clock from the second update on
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 1 && p.ref.lo != slot0 && p.frame == 5);
    const uint64_t slot1 = p.ref.lo;
    run(core, b, frame_at(6, 6));
    CHECK(e.allocs == 2 && e.renders == 3 && e.rendered.back() == slot0);
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 0 && p.ref.lo == slot0);
    // a second recording in the same engine frame (epoch moves, presents do not): slot 1 is still in flight
    run(core, b, frame_at(7, 6));
    CHECK(e.renders == 3 && info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 6);
    // once presents caught up as well, slot 1 (epoch 5, presents 5) is reused
    run(core, b, frame_at(7, 9));
    CHECK(e.renders == 4 && e.rendered.back() == slot1);
    // an extra presenter (frame generation: presents move faster than frames) cannot age a fence by itself either:
    // slot 0 was used at epoch 6
    run(core, b, frame_at(7, 20));
    CHECK(e.renders == 4);
    run(core, b, frame_at(8, 20));
    CHECK(e.renders == 5 && e.rendered.back() == slot0 && e.allocs == 2);
    // No presents since use: recording-hook calls alone never prove target completion.
    CHECK(!fence_done(fence_of({8, 0}), {10, 0}));
    core.revoke_owner(1);
}

// A zero present counter is a real origin, not evidence that recording alone proves completion.
static void backend_zero_presents() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core(&b, false);
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h) == KILN_OK);
    run(core, b, frame_at(1, 0));
    run(core, b, frame_at(2, 0));
    run(core, b, frame_at(3, 0));
    CHECK(e.renders == 2);  // slot 0 is still in flight even after two recording-hook calls
    CHECK(core.release(h) == KILN_OK);
    run(core, b, frame_at(4, 0));
    CHECK(e.destroys == 0 && e.releases == 0 && core.busy());
    run(core, b, frame_at(5, 1));
    CHECK(e.destroys == 0 && e.releases == 0 && core.busy());
    run(core, b, frame_at(6, 2));
    CHECK(e.destroys == 1 && e.releases == 2 && !core.busy());
}

static void backend_lifetime() {
    // resize: new targets at once, the replaced ones retire through their own fences; destroy waits for the last use
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core;
    CHECK(core.attach(&b, false));
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h) == KILN_OK);
    run(core, b, frame_at(1, 1));
    run(core, b, frame_at(2, 2));
    CHECK(e.allocs == 2 && e.renders == 2 && e.live_refs.size() == 2);
    const std::set<uint64_t> old_refs = e.live_refs;
    CHECK(core.resize(h, 100, 80) == KILN_OK && core.resize(h, 128, 96) == KILN_OK);
    run(core, b, frame_at(3, 3));
    CHECK(e.allocs == 3 && e.sizes.back() == std::make_pair(128u, 96u) && e.releases == 0);  // old ones still in flight
    CHECK(core.retiring() == 2 && b.targets() == 3);
    PublishedTarget p;
    CHECK(core.published(h, &p) == KILN_OK && p.width == 128 && p.height == 96 && p.slot == 0);
    run(core, b, frame_at(4, 4));  // the old slot 0 (epoch 1) and slot 1 (epoch 2) are two frames old now
    CHECK(e.releases == 2 && std::set<uint64_t>(e.released.begin(), e.released.end()) == old_refs && core.retiring() == 0);
    // pending targets publish nothing: the handle stays WAITING after a resize until a target is really produced
    e.pending = true;
    CHECK(core.resize(h, 32, 32) == KILN_OK);
    run(core, b, frame_at(5, 5));
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING && core.published(h, &p) == KILN_ERR_UNAVAILABLE && e.renders == 5);
    e.pending = false;
    run(core, b, frame_at(6, 6));
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 6);
    // release: the instance is destroyed (and its targets released) only after its last use is two frames old
    const unsigned releases = e.releases;
    CHECK(core.release(h) == KILN_OK && core.busy());
    run(core, b, frame_at(7, 7));
    CHECK(e.destroys == 0 && core.busy());
    run(core, b, frame_at(8, 8));
    CHECK(e.destroys == 1 && e.live_previews.empty() && e.live_refs.empty() && e.releases > releases && !core.busy());
    CHECK(b.instances() == 0 && b.targets() == 0);
    // owner revocation frees the instance and the targets the same way
    KilnHandle r1 = 0, r2 = 0;
    CHECK(core.create(5, 16, 16, &r1) == KILN_OK && core.create(5, 16, 16, &r2) == KILN_OK);
    run(core, b, frame_at(9, 9));
    run(core, b, frame_at(10, 10));
    CHECK(e.live_previews.size() == 2 && e.live_refs.size() == 4);
    core.revoke_owner(5);
    CHECK(core.demand() == 0 && core.busy());
    run(core, b, frame_at(11, 11));
    CHECK(e.live_previews.size() == 2);
    run(core, b, frame_at(12, 12));
    CHECK(e.live_previews.empty() && e.live_refs.empty() && !core.busy());
    const unsigned calls = e.creates + e.allocs + e.releases + e.destroys + e.updates + e.renders;
    run(core, b, frame_at(13, 13));
    CHECK(calls == e.creates + e.allocs + e.releases + e.destroys + e.updates + e.renders);  // drained: no work at all
    // the client's teardown destroys the engine preview at once; the targets still retire through their fences
    KilnHandle t = 0;
    CHECK(core.create(6, 16, 16, &t) == KILN_OK);
    run(core, b, frame_at(14, 14));
    CHECK(e.live_previews.size() == 1 && b.live_engine_previews() == 1);
    core.end_all(KILN_PREVIEW_ENDED, KILN_PREVIEW_BINDING_CHANGED, "the client session ended");
    b.teardown(0xC1);
    CHECK(e.live_previews.empty() && e.destroyed_with == 0xC1 && e.live_refs.size() == 1 && info(core, t).state == KILN_PREVIEW_ENDED);
    const unsigned destroys = e.destroys;
    run(core, b, frame_at(15, 15, true, 0));  // no client any more: targets release (application-owned), no destroy
    run(core, b, frame_at(16, 16, true, 0));
    CHECK(e.live_refs.empty() && e.destroys == destroys && !core.busy());
    core.revoke_owner(6);
    // an instance whose client went away without the teardown guard is abandoned, never destroyed through another C
    KilnHandle m = 0;
    CHECK(core.create(7, 16, 16, &m) == KILN_OK);
    run(core, b, frame_at(17, 17));
    CHECK(core.release(m) == KILN_OK);
    run(core, b, frame_at(18, 18, true, 0xC9));
    run(core, b, frame_at(19, 19, true, 0xC9));
    CHECK(e.destroys == destroys && b.instances() == 0 && !core.busy());
    core.revoke_owner(7);
    // creation refused by the engine: FAILED, nothing allocated
    e.fail_create = true;
    KilnHandle c = 0;
    CHECK(core.create(8, 16, 16, &c) == KILN_OK);
    const unsigned allocs = e.allocs;
    run(core, b, frame_at(20, 20));
    CHECK(info(core, c).state == KILN_PREVIEW_FAILED && e.allocs == allocs && core.demand() == 0);
    core.revoke_owner(8);
}

static void backend_foreign_teardown() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core(&b, false);
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h) == KILN_OK);
    run(core, b, frame_at(1, 1));  // built from client C1
    core.end_all(KILN_PREVIEW_ENDED, KILN_PREVIEW_BINDING_CHANGED, "the client session ended");
    b.teardown(0xC2);  // C1's shutdown was missed: only a different, now-live client is known
    CHECK(b.live_engine_previews() == 0 && e.destroys == 0);  // C1 must be abandoned NOW
    run(core, b, frame_at(3, 3, true, 0xC1));  // a new client can reuse C1's numeric address before the fence drains
    CHECK(e.destroys == 0 && b.instances() == 0 && e.live_refs.empty() && !core.busy());
}

static void backend_publication() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core(&b, false);
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h) == KILN_OK);
    e.skip_render = true;
    run(core, b, frame_at(1, 1));
    PublishedTarget p;
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING && core.published(h, &p) == KILN_ERR_UNAVAILABLE);
    e.skip_render = false;
    run(core, b, frame_at(2, 2));
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 2);
    e.skip_render = true;
    run(core, b, frame_at(3, 3));
    CHECK(info(core, h).frame == 2 && core.published(h, &p) == KILN_OK && p.frame == 2);
    core.release(h);
    run(core, b, frame_at(5, 5));
    CHECK(e.live_refs.empty() && e.live_previews.empty());
}

static void backend_fault() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core;
    CHECK(core.attach(&b, false));
    core.bind(3, 17, 1);
    KilnHandle a = 0, z = 0;
    CHECK(core.create(1, 16, 16, &a) == KILN_OK && core.create(2, 16, 16, &z) == KILN_OK);
    run(core, b, frame_at(1, 1));
    CHECK(e.renders == 2 && e.live_previews.size() == 2);
    e.fault_render = true;
    b.begin_frame(frame_at(2, 2));
    core.drain();
    core.produce_all(2);
    b.end_frame();
    char why[128];
    CHECK(b.take_fault(why) && std::strstr(why, "recording a preview frame") && !b.take_fault(why));
    core.disable(why);
    CHECK(info(core, a).state == KILN_PREVIEW_FAILED && info(core, z).state == KILN_PREVIEW_FAILED);
    CHECK(std::strstr(info(core, a).detail, "faulted") && std::strstr(info(core, z).detail, "faulted"));
    CHECK(b.disabled() && core.demand() == 0);
    KilnHandle late = 0;
    CHECK(core.create(3, 16, 16, &late) == KILN_OK && info(core, late).state == KILN_PREVIEW_FAILED);
    e.fault_render = false;
    const unsigned updates = e.updates, renders = e.renders, creates = e.creates;
    run(core, b, frame_at(3, 3));
    run(core, b, frame_at(4, 4));
    run(core, b, frame_at(5, 5));
    CHECK(e.updates == updates && e.renders == renders && e.creates == creates);  // the backend is off for the session
    // the faulting instance and its targets are abandoned; the other one still retires normally
    CHECK(e.live_previews.size() == 1 && e.destroys == 1 && !core.busy());
    core.revoke_owner(1); core.revoke_owner(2); core.revoke_owner(3);
    // a fault while allocating is a fault too
    FakeEngine e2;
    FakeBridge br2;
    Backend b2(e2, br2, DescriptionConstants{});
    Core core2;
    CHECK(core2.attach(&b2, false));
    core2.bind(3, 17, 1);
    e2.fault_alloc = true;
    CHECK(core2.create(1, 16, 16, &a) == KILN_OK);
    run(core2, b2, frame_at(1, 1));
    CHECK(b2.take_fault(why) && std::strstr(why, "allocating") && info(core2, a).state == KILN_PREVIEW_FAILED);
    core2.disable(why);
    run(core2, b2, frame_at(2, 2));
    run(core2, b2, frame_at(3, 3));
    CHECK(e2.live_previews.empty() && e2.destroys == 1 && !core2.busy());  // cleanup continues after the fault
}

// ---------------- part 1b (step 3): the overlay's textures of the targets ----------------
static void backend_bridge() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core(&b, true);
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h, 777) == KILN_OK);
    CHECK(core.drawn().empty());  // nothing published: nothing to draw
    run(core, b, frame_at(1, 1));
    PublishedTarget p;
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 0 && p.texture && br.adds == 1);
    const uint64_t tex0 = p.texture, slot0 = p.ref.lo;
    // the texture is the target's VkImage on the backend's device, at its size and format
    const TextureFacts& f0 = br.t[tex0].f;
    CHECK(f0.image == FakeEngine::image_of(slot0) && f0.device == 0xDE && f0.width == 64 && f0.height == 48 && f0.format == 0x25);
    auto drawn = core.drawn();
    CHECK(drawn.size() == 1 && drawn[0].first == 777 && drawn[0].second == tex0);
    const uint64_t gen = core.publish_generation();
    run(core, b, frame_at(2, 2));
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 1 && p.texture != tex0 && br.adds == 2);
    const uint64_t tex1 = p.texture, slot1 = p.ref.lo;
    CHECK(core.publish_generation() != gen && core.drawn()[0].second == tex1);
    // drain before reuse: an overlay frame that sampled slot 0's texture is in flight, so slot 0 is not rendered over
    br.t[tex0].busy = true;
    run(core, b, frame_at(3, 3));
    CHECK(e.renders == 2 && core.published(h, &p) == KILN_OK && p.slot == 1);
    br.t[tex0].busy = false;
    run(core, b, frame_at(4, 4));
    CHECK(e.renders == 3 && e.rendered.back() == slot0 && core.published(h, &p) == KILN_OK && p.texture == tex0 && br.adds == 2);
    // never over the picture being drawn: slot 1's frame publishes nothing, so slot 0 stays the newest; the next frame
    // uses slot 1 again (once its own frame is two old), never slot 0
    e.skip_render = true;
    run(core, b, frame_at(5, 5));
    CHECK(e.attempted.back() == slot1 && core.published(h, &p) == KILN_OK && p.slot == 0 && p.frame == 4);
    e.skip_render = false;
    const size_t attempts = e.attempted.size();
    run(core, b, frame_at(6, 6));
    CHECK(e.attempted.size() == attempts);  // slot 0 is the newest, slot 1 is still in flight: nothing recorded
    run(core, b, frame_at(7, 7));
    CHECK(e.attempted.size() == attempts + 1 && e.attempted.back() == slot1 && core.published(h, &p) == KILN_OK && p.slot == 1);
    // the overlay dropped slot 1's texture (swapchain recreated): its next publication registers the image again and the
    // old texture is released
    br.t[tex1].state = kTexDropped;
    run(core, b, frame_at(8, 8));   // slot 0
    run(core, b, frame_at(9, 9));   // slot 1: a new texture
    CHECK(core.published(h, &p) == KILN_OK && p.slot == 1 && p.texture != tex1 && br.t[tex1].released && br.adds == 3);
    CHECK(br.t[p.texture].f.image == FakeEngine::image_of(slot1));
    // the overlay cannot draw the texture (another device): the handle FAILS with the overlay's reason
    std::snprintf(br.t[p.texture].why, sizeof br.t[p.texture].why, "the image is not on the device Kiln's overlay draws with");
    br.t[p.texture].state = kTexFailed;
    run(core, b, frame_at(10, 10));
    run(core, b, frame_at(11, 11));
    KilnPreviewInfo i = info(core, h);
    CHECK(i.state == KILN_PREVIEW_FAILED && std::strstr(i.detail, "not on the device") && core.drawn().empty());
    // its instance and targets still retire, textures first
    run(core, b, frame_at(12, 12)); run(core, b, frame_at(13, 13));
    CHECK(e.live_refs.empty() && e.live_previews.empty() && !core.busy());
    for (const auto& [id, x] : br.t) CHECK(x.released);
    core.revoke_owner(1);

    // the device's backend is not the Vulkan one / not a single 2D picture: FAILED with why, nothing registered
    e.not_vulkan = true;
    KilnHandle v = 0;
    CHECK(core.create(2, 32, 32, &v, 778) == KILN_OK);
    const unsigned adds = br.adds;
    run(core, b, frame_at(20, 20));
    CHECK(info(core, v).state == KILN_PREVIEW_FAILED && std::strstr(info(core, v).detail, "not its Vulkan backend") && br.adds == adds);
    e.not_vulkan = false;
    e.cube = true;
    KilnHandle c = 0;
    CHECK(core.create(3, 32, 32, &c, 779) == KILN_OK);
    run(core, b, frame_at(21, 21));
    CHECK(info(core, c).state == KILN_PREVIEW_FAILED && std::strstr(info(core, c).detail, "not a single 2D image") && br.adds == adds);
    e.cube = false;
    run(core, b, frame_at(22, 22)); run(core, b, frame_at(23, 23));
    CHECK(!core.busy());
    core.revoke_owner(2); core.revoke_owner(3);

    // the overlay's budget is full: WAITING with why until a texture is free, then READY
    br.budget = br.live();
    KilnHandle w = 0;
    CHECK(core.create(4, 16, 16, &w, 780) == KILN_OK);
    run(core, b, frame_at(30, 30));
    CHECK(info(core, w).state == KILN_PREVIEW_WAITING && std::strstr(info(core, w).detail, "too many character previews"));
    CHECK(core.drawn().empty());
    br.budget = 16;
    run(core, b, frame_at(31, 31));
    CHECK(info(core, w).state == KILN_PREVIEW_READY && core.drawn().size() == 1);

    // release: the engine images go only after the overlay's last frame that sampled them completed AND the overlay
    // destroyed its view and descriptor (its next present)
    br.deferred = true;
    run(core, b, frame_at(32, 32));
    CHECK(core.published(w, &p) == KILN_OK);
    const uint64_t drawn_tex = p.texture;
    br.t[drawn_tex].busy = true;
    const unsigned releases = e.releases;
    CHECK(core.release(w) == KILN_OK && core.drawn().empty());
    for (uint32_t n = 33; n != 37; ++n) run(core, b, frame_at(n, n));
    CHECK(!br.t[drawn_tex].released && e.live_refs.size() == 2);     // in flight: not even released to the overlay
    br.t[drawn_tex].busy = false;
    run(core, b, frame_at(37, 37));
    CHECK(br.t[drawn_tex].released && e.live_refs.size() >= 1 && core.busy());  // released, its view not yet gone
    // the overlay's presents collect what was released; each target's image goes once its view and set are gone
    uint32_t epoch = 38;
    const auto settle = [&](int frames) {
        for (int n = 0; n != frames; ++n, ++epoch) {
            br.collect();
            run(core, b, frame_at(epoch, epoch));
        }
    };
    settle(1);
    CHECK(e.live_refs.size() == 1 && core.busy());  // slot 0's image went; slot 1's texture was released just now
    settle(2);
    CHECK(e.live_refs.empty() && e.live_previews.empty() && !core.busy() && e.releases >= releases + 2);
    core.revoke_owner(4);

    // resize: the old targets' textures retire with them (overlay first), the new targets get their own
    KilnHandle r = 0;
    CHECK(core.create(5, 16, 16, &r, 781) == KILN_OK);
    epoch = 40;
    run(core, b, frame_at(40, 40)); run(core, b, frame_at(41, 41));
    CHECK(core.published(r, &p) == KILN_OK);
    const uint64_t before = p.texture;
    br.t[before].busy = true;
    CHECK(core.resize(r, 24, 24) == KILN_OK);
    run(core, b, frame_at(42, 42));
    CHECK(core.published(r, &p) == KILN_OK && p.width == 24 && p.texture != before && core.retiring() == 2);
    run(core, b, frame_at(43, 43)); run(core, b, frame_at(44, 44));
    CHECK(core.retiring() >= 1 && !br.t[before].released);  // still sampled in flight
    br.t[before].busy = false;
    epoch = 45;
    settle(3);
    CHECK(core.retiring() == 0 && br.t[before].released);
    core.revoke_owner(5);
    settle(5);
    CHECK(!core.busy() && e.live_refs.empty());

    // a fault while reading the target's Vulkan image: the backend is off, like any fault
    e.fault_texture = true;
    KilnHandle z = 0;
    CHECK(core.create(6, 16, 16, &z, 782) == KILN_OK);
    run(core, b, frame_at(epoch, epoch));
    char why[128];
    CHECK(b.take_fault(why) && std::strstr(why, "Vulkan image") && info(core, z).state == KILN_PREVIEW_FAILED);
    core.revoke_owner(6);
}

// The overlay dropped every texture (the swapchain was recreated): READY handles wait for their next frame.
static void backend_wait_all() {
    FakeEngine e;
    FakeBridge br;
    Backend b(e, br, DescriptionConstants{});
    Core core(&b, true);
    core.bind(3, 17, 1);
    KilnHandle h = 0;
    CHECK(core.create(1, 64, 48, &h, 900) == KILN_OK);
    run(core, b, frame_at(1, 1));
    CHECK(info(core, h).state == KILN_PREVIEW_READY && core.drawn().size() == 1);
    const uint64_t gen = core.publish_generation();
    core.wait_all(kRedrawn);
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING && std::strcmp(info(core, h).detail, kRedrawn) == 0);
    CHECK(core.drawn().empty() && core.publish_generation() != gen);
    run(core, b, frame_at(2, 2));
    CHECK(info(core, h).state == KILN_PREVIEW_READY && core.drawn().size() == 1 && info(core, h).detail[0] == 0);
    core.revoke_owner(1);
}

// ui.character_preview's truth table.
static void capability_table() {
    CapabilityInput in;
    in.sites = true; in.installed = true; in.overlay = 1;
    CapabilityRow r = capability_row(in);
    CHECK(r.state == KILN_CAP_AVAILABLE && r.reason == KILN_CAP_REASON_NONE && r.text[0] == 0);
    in.overlay = 0;
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_PENDING && r.reason == KILN_CAP_REASON_SESSION && std::strstr(r.text, "start drawing with Vulkan"));
    in.overlay = 2; in.overlay_why = "its Vulkan device was lost";
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_FAULTED && std::strstr(r.text, "device was lost"));
    in.overlay = 1; in.fault = "the character preview backend faulted in recording a preview frame and is off for this session";
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_FAULTED && std::strstr(r.text, "faulted in recording"));
    in.fault = nullptr; in.installed = false;
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_FAULTED && std::strstr(r.text, "hook could not be installed"));
    in.sites = false; in.sites_why = "preview/VulkanBackendVtable did not resolve";
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_SYMBOL_MISSING && std::strstr(r.text, "VulkanBackendVtable did not resolve"));
    in.build_problem = "this executable differs from the measured client";
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_POLICY && std::strstr(r.text, "executable differs"));
    in.client = false;
    r = capability_row(in);
    CHECK(r.state == KILN_CAP_UNAVAILABLE && r.reason == KILN_CAP_REASON_WRONG_SIDE);
    // every state except "all of it" is not available; the order is side, build, sites, hooks, fault, overlay
    for (int mask = 0; mask != 64; ++mask) {
        CapabilityInput x;
        x.client = mask & 1; x.sites = mask & 2; x.installed = mask & 4; x.fault = (mask & 8) ? "f" : nullptr;
        x.overlay = (mask & 16) ? 1 : 2;
        x.build_problem = (mask & 32) ? "unmeasured executable" : nullptr;
        const bool all = x.client && !x.build_problem && x.sites && x.installed && !x.fault && x.overlay == 1;
        CHECK((capability_row(x).state == KILN_CAP_AVAILABLE) == all);
    }
    // a sampleable texture: a single 2D picture of the target's size and a Vulkan format, on a known device
    TextureFacts f;
    f.image = 1; f.device = 2; f.width = 8; f.height = 4; f.layers = 1; f.type = 1; f.format = 0x25; f.samples = 1; f.mips = 1; f.usage = 0x4c;
    CHECK(unsampleable(f, 8, 4, 0x92) == nullptr);
    auto g = f; g.image = 0; CHECK(unsampleable(g, 8, 4, 0x92));
    g = f; g.device = 0; CHECK(unsampleable(g, 8, 4, 0x92));
    g = f; g.layers = 6; CHECK(unsampleable(g, 8, 4, 0x92));
    g = f; g.mips = 2; CHECK(unsampleable(g, 8, 4, 0x92));
    g = f; g.samples = 4; CHECK(unsampleable(g, 8, 4, 0x92));
    g = f; g.usage = 0x48; CHECK(std::strstr(unsampleable(g, 8, 4, 0x92), "cannot be sampled"));
    g = f; g.format = 0x93; CHECK(std::strstr(unsampleable(g, 8, 4, 0x92), "pixel format"));
    g = f; g.format = 0; CHECK(unsampleable(g, 8, 4, 0x92));
    CHECK(std::strstr(unsampleable(f, 8, 5, 0x92), "size"));
}

// ---------------- part 2: the service glue through its hooks ----------------
namespace game {
struct Calls {
    unsigned factory = 0, destroy = 0, update = 0, render = 0, allocate = 0, release = 0, pending = 0;
    bool fault_render = false, skip_render = false;
    uint64_t next = 0x9000;
    std::vector<std::vector<uint8_t>> descs;
    std::vector<uint64_t> rendered;
    uintptr_t context = 0, allocator = 0, destroyed_allocator = 0;
    uint64_t optional = 99;
    std::vector<uint8_t> options;
    int64_t now = 0, elapsed = 0;
    std::vector<uint8_t> config;
    std::set<uintptr_t> previews;
    std::set<uint64_t> refs;
} calls;
std::map<uint64_t, std::pair<uint32_t, uint32_t>> sizes;
void* factory(void* result, void* allocator, const void* config) {
    ++calls.factory;
    calls.allocator = reinterpret_cast<uintptr_t>(allocator);
    calls.config.assign(static_cast<const uint8_t*>(config), static_cast<const uint8_t*>(config) + 0x30);
    auto* r = static_cast<uint8_t*>(result);
    r[0] = 0;
    static uint8_t storage[32][0x510] = {};  // real memory for the instance's recording-status byte
    const uintptr_t preview = reinterpret_cast<uintptr_t>(storage[calls.factory % 32]);
    std::memset(reinterpret_cast<void*>(preview), 0, 0x510);
    std::memcpy(r + 8, &preview, 8);
    calls.previews.insert(preview);
    return result;
}
void destroy(void* allocator, void* preview) {
    ++calls.destroy;
    calls.destroyed_allocator = reinterpret_cast<uintptr_t>(allocator);
    calls.previews.erase(reinterpret_cast<uintptr_t>(preview));
}
void update(void*, const void* options, int64_t now, int64_t elapsed) {
    ++calls.update;
    calls.options.assign(static_cast<const uint8_t*>(options), static_cast<const uint8_t*>(options) + 0x8d4);
    calls.now = now; calls.elapsed = elapsed;
}
void render(void* preview, void* target, uint64_t optional, void* context, const void*) {
    if (calls.fault_render) throw 1;  // the host Windows shim turns __except into catch(...)
    if (calls.skip_render) return;  // matches Render's resource/revision early exits; leaves +0x508 untouched
    static_cast<uint8_t*>(preview)[0x508] = 1;  // Render+0x6f9: inner recording returned all readiness bits (0x7ff)
    ++calls.render;
    uint64_t index = 0;
    std::memcpy(&index, static_cast<const uint8_t*>(target) + 8, 8);
    calls.rendered.push_back(index);
    calls.optional = optional;
    calls.context = reinterpret_cast<uintptr_t>(context);
}
// The render-graph owner (allocate's references point at it): +8 its graphics device, whose backend (+0x278) is the
// Vulkan backend (vtable VulkanBackendVtable, VkDevice at +0x1690+0x798); +0x178 its texture table, each texture the
// Vulkan backend's object (+0x10 width, +0x14 height, +0x1e layers, +0x20 type, +0x21 format, +0x22 samples, +0x24
// mips, +0x25 usage, +0x30 VkImage).
alignas(16) uint8_t owner_mem[0x200], device_mem[0x300], backend_mem[0x2000];
uintptr_t vtable[64], table[64];
alignas(16) uint8_t textures[64][0x40];
uint32_t next_index = 0;
void wire() {
    const auto at = [](uint8_t* p, size_t off, uint64_t v) { std::memcpy(p + off, &v, 8); };
    at(owner_mem, 8, reinterpret_cast<uintptr_t>(device_mem));
    at(owner_mem, 0x178, reinterpret_cast<uintptr_t>(table));
    at(device_mem, 0x278, reinterpret_cast<uintptr_t>(backend_mem));
    at(backend_mem, 0, reinterpret_cast<uintptr_t>(vtable));
    at(backend_mem, 0x1690 + 0x798, 0xDE);
}
void* allocate(void* out, void*, const void* desc) {
    ++calls.allocate;
    calls.descs.emplace_back(static_cast<const uint8_t*>(desc), static_cast<const uint8_t*>(desc) + 0x30);
    const uint64_t index = ++next_index % 64 ? next_index % 64 : ++next_index % 64;
    const uint64_t ref[2] = {reinterpret_cast<uintptr_t>(owner_mem), index};
    std::memcpy(out, ref, 16);
    uint32_t w = 0, h = 0;
    std::memcpy(&w, static_cast<const uint8_t*>(desc) + 4, 4);
    std::memcpy(&h, static_cast<const uint8_t*>(desc) + 8, 4);
    sizes[index] = {w, h};
    uint8_t* t = textures[index];
    std::memset(t, 0, 0x40);
    const uint16_t layers = 1;
    const uint64_t image = 0x1A6E0000 + index;
    std::memcpy(t + 0x10, &w, 4); std::memcpy(t + 0x14, &h, 4); std::memcpy(t + 0x1e, &layers, 2);
    t[0x20] = 1; t[0x21] = static_cast<const uint8_t*>(desc)[0x15]; t[0x22] = 1; t[0x24] = 1; t[0x25] = static_cast<const uint8_t*>(desc)[0x16];
    std::memcpy(t + 0x30, &image, 8);
    table[index] = reinterpret_cast<uintptr_t>(t);
    calls.refs.insert(index);
    return out;
}
void release(void*, void* ref) {
    ++calls.release;
    uint64_t index = 0;
    std::memcpy(&index, static_cast<const uint8_t*>(ref) + 8, 8);
    calls.refs.erase(index);
    table[index % 64] = 0;
    std::memset(ref, 0, 16);
}
void* owner(void* renderer) { return static_cast<uint8_t*>(renderer) + 1; }
uint8_t format(void*) { return 0x25; }
bool pending(const void*) { ++calls.pending; return false; }
uint64_t size(const void* ref) {
    uint64_t index = 0;
    std::memcpy(&index, static_cast<const uint8_t*>(ref) + 8, 8);
    return static_cast<uint64_t>(sizes[index].second) << 32 | sizes[index].first;
}
uint8_t format_of(const void*) { return 0x25; }
}  // namespace game

static void glue() {
    // game memory: the application, the client chain, the UI context, the bundle, the resource directory, play data
    static std::vector<uint8_t> app(0x352b0), client_host(0x1c0), client(0x47d4e8), ui(0xd8), bundle(0xd188), owner(0x50),
        directory(0x920), renderer(0x10), play(0x1134);
    static uintptr_t ui_context = reinterpret_cast<uintptr_t>(ui.data()), slot = reinterpret_cast<uintptr_t>(owner.data());
    static const char animation_text[] = "d86c7efa-d930-40d3-b1df-348406c20af4";
    static const char hash_text[] = "001b080f-0069-419c-b981-5ca01ffcb1d1";
    static const uint8_t gender0[16] = {0xc5, 0xc4, 0x3b, 0x85, 0x54, 0xc5, 0x16, 0x44, 0xb5, 0xb9, 0x12, 0x2a, 0xed, 0x66, 0x59, 0xc6};
    static const uint8_t gender1[16] = {0x2b, 0x4a, 0x95, 0x67, 0x77, 0x73, 0xdd, 0x4a, 0xb3, 0x67, 0x46, 0xea, 0x8a, 0x4f, 0x17, 0xce};
    static const float d2r = static_cast<float>(3.14159265358979323846 / 180.0);
    static const uint64_t factory_size = 0;
    const auto put = [](std::vector<uint8_t>& v, size_t at, uint64_t value, size_t n = 8) { std::memcpy(v.data() + at, &value, n); };
    const auto addr = [](std::vector<uint8_t>& v) { return reinterpret_cast<uintptr_t>(v.data()); };
    put(app, 0x352a0, addr(client_host));
    put(app, 0x5a0, addr(renderer));
    put(client_host, 0x1b8, addr(client));
    put(client, 0, 0xA110C);            // allocator
    put(client, 0x58, 0x5E5);           // resources
    put(client, 0x50, 0x2E2);           // renderer system
    put(client, 0x10, 0x10);            // shared
    put(client, 0x466af8, 0xC0102);     // color helper
    put(client, 0x466b00, 0x570C);      // the stock preview lives
    put(client, 0x188, 1);
    put(client, 0x47d4e0, 1);
    put(client, 0x47d4c8, 5000);        // engine clock now
    put(client, 0x47d4d0, 4984);        // previous
    put(ui, 0xc8, addr(bundle));
    put(ui, 0xd0, reinterpret_cast<uintptr_t>(&slot));
    put(owner, 0x48, addr(directory));
    std::memset(directory.data() + 0x8d0, 0x5c, 16);
    std::memset(directory.data() + 0x910, 0x9d, 16);
    const float view[7] = {1, 2, 3, 4, 90, 180, 45};
    std::memcpy(bundle.data() + 0xd168, view, sizeof view);
    for (size_t n = 0; n != 0x840; ++n) play[0x8c0 + n] = static_cast<uint8_t>(n);
    put(play, 0x112c, 0x1234, 4); put(play, 0x1130, 0x5678, 4); put(play, 0x1114, 17, 4); put(play, 0x1118, 23, 4);
    play[0x1100] = 1;

    static std::map<std::string, uintptr_t> symbols = {
        {"preview/PredicateResult", 0x140388ef7}, {"preview/RecordFrame", 0x140861990}, {"preview/RecordHook", 0x140861f7f},
        {"preview/TeardownHook", 0x14084e7e6},
        {"preview/Factory", reinterpret_cast<uintptr_t>(&game::factory)}, {"preview/Destroy", reinterpret_cast<uintptr_t>(&game::destroy)},
        {"preview/Update", reinterpret_cast<uintptr_t>(&game::update)}, {"preview/Render", reinterpret_cast<uintptr_t>(&game::render)},
        {"preview/ImageAllocate", reinterpret_cast<uintptr_t>(&game::allocate)},
        {"preview/ImageRelease", reinterpret_cast<uintptr_t>(&game::release)},
        {"preview/RenderGraphOwner", reinterpret_cast<uintptr_t>(&game::owner)},
        {"preview/ImageFormat", reinterpret_cast<uintptr_t>(&game::format)},
        {"preview/ImagePending", reinterpret_cast<uintptr_t>(&game::pending)},
        {"preview/ImageSize", reinterpret_cast<uintptr_t>(&game::size)},
        {"preview/ImageFormatOf", reinterpret_cast<uintptr_t>(&game::format_of)},
        {"preview/FactorySize", reinterpret_cast<uintptr_t>(&factory_size)},
        {"preview/UiContext", reinterpret_cast<uintptr_t>(&ui_context)},
        {"preview/AnimationGuidText", reinterpret_cast<uintptr_t>(animation_text)},
        {"preview/HashGuidText", reinterpret_cast<uintptr_t>(hash_text)},
        {"preview/Gender0Guid", reinterpret_cast<uintptr_t>(gender0)}, {"preview/Gender1Guid", reinterpret_cast<uintptr_t>(gender1)},
        {"preview/DegreesToRadians", reinterpret_cast<uintptr_t>(&d2r)},
        {"preview/VulkanBackendVtable", reinterpret_cast<uintptr_t>(game::vtable)},
    };
    static std::map<std::string, int64_t> constants = {
        {"preview/play.prefix", 0x8c0}, {"preview/play.prefix_mask", 0x112c}, {"preview/play.selection_mask", 0x1130},
        {"preview/play.hair_color", 0x1114}, {"preview/play.beard_color", 0x1118}, {"preview/play.setup", 0x1100},
        {"preview/play.readable_bytes", 0x1134}, {"preview/play.prefix_bytes", 0x840},
        {"preview/frame.context.disp8", 0xc8}, {"preview/app.options", 0x34428}, {"preview/app.client_host", 0x352a0},
        {"preview/client_host.client", 0x1b8}, {"preview/client.ready", 0x188}, {"preview/client.started", 0x47d4e0},
        {"preview/client.preview", 0x466b00}, {"preview/client.time", 0x47d4c8}, {"preview/client.time_prev", 0x47d4d0},
        {"preview/client.resources", 0x58}, {"preview/client.renderer", 0x50}, {"preview/client.shared", 0x10},
        {"preview/client.color_helper", 0x466af8}, {"preview/instance.recorded", 0x508},
        {"preview/app.target_renderer", 0x5a0}, {"preview/ui.bundle", 0xc8},
        {"preview/bundle.full", 0xd168}, {"preview/ui.resource_slot", 0xd0}, {"preview/resources.directory", 0x48},
        {"preview/resources.scene", 0x8d0}, {"preview/resources.post", 0x910}, {"preview/target.desc_flags", 0x1010001},
        {"preview/target.usage", 0x4c}, {"preview/options.valid", 0x8d0}, {"preview/options.snapshot_bytes", 0x8d4},
        {"preview/description.bytes", 0x8d0}, {"preview/description.guid_hash", 0x9e099cfc},
        {"preview/AnimationGuid.word0", 3630989050}, {"preview/AnimationGuid.word1", 1087625520},
        {"preview/AnimationGuid.word2", 2218057649}, {"preview/AnimationGuid.word3", 4094345734},
        {"preview/Gender0Guid.word0", 2235286725}, {"preview/Gender0Guid.word1", 1142342996},
        {"preview/Gender0Guid.word2", 705870261}, {"preview/Gender0Guid.word3", 3327747821},
        {"preview/Gender1Guid.word0", 1737837099}, {"preview/Gender1Guid.word1", 1256026999},
        {"preview/Gender1Guid.word2", 3930482611}, {"preview/Gender1Guid.word3", 3457634186},
        // step 3: the bridge's layout (character_preview_sigdb_test.py CONSTANTS_3)
        {"preview/owner.device", 0x8}, {"preview/owner.textures", 0x178}, {"preview/device.backend", 0x278},
        {"preview/backend.vulkan", 0x1690}, {"preview/vulkan.device", 0x798}, {"preview/texture.width", 0x10},
        {"preview/texture.height", 0x14}, {"preview/texture.layers", 0x1e}, {"preview/texture.type", 0x20},
        {"preview/texture.format", 0x21}, {"preview/texture.samples", 0x22}, {"preview/texture.mips", 0x24},
        {"preview/texture.usage", 0x25}, {"preview/texture.image", 0x30}, {"preview/vk_format.max", 0x92},
        // since 0.2.0-dev.32.16: the stock factory call's and target description's frame slots (stock_factory/stock_target)
        {"preview/factory.config", 0x40}, {"preview/factory.resources", 0x40}, {"preview/factory.renderer", 0x48},
        {"preview/factory.shared", 0x50}, {"preview/factory.color_helper", 0x58}, {"preview/factory.size", 0x60},
        {"preview/factory.flag", 0x68}, {"preview/factory.result", 0x20}, {"preview/factory.status", 0x20},
        {"preview/factory.made", 0x28}, {"preview/target.desc", 0xc8}, {"preview/target.width", 0xcc},
        {"preview/target.height", 0xd0}, {"preview/target.depth", 0xd4}, {"preview/target.flags_at", 0xd8},
        {"preview/target.kind", 0xdc}, {"preview/target.format", 0xdd}, {"preview/target.usage_at", 0xde},
        {"preview/target.zero_q0", 0xe0}, {"preview/target.zero_q1", 0xe8}, {"preview/target.zero_d", 0xf0},
        {"preview/target.zero_b0", 0xf4}, {"preview/target.zero_b1", 0xf6},
    };
    game::wire();
    static std::map<uintptr_t, std::pair<KilnMidFn, void*>> mids;
    static KilnClientState state{};
    static KilnClientApi client_api{};
    static KilnHooksApi hooks{};
    static KilnOwnerRetiringFn revoked = nullptr;
    static uint8_t* current_play = play.data();
    client_api.header = {sizeof client_api, 1};
    client_api.state = [](KilnClientState* out) -> KilnResult { *out = state; return KILN_OK; };
    hooks.header = {sizeof hooks, 2};
    hooks.subscribe_owner_retiring = [](KilnOwner, KilnOwnerRetiringFn fn, void*, KilnHandle* out) -> KilnResult {
        revoked = fn; *out = 91; return KILN_OK;
    };
    hooks.mid2 = [](KilnOwner, uintptr_t site, const KilnHookOrder*, KilnMidFn fn, void* user, KilnHandle* out) -> KilnResult {
        mids[site] = {fn, user}; *out = 100 + mids.size(); return KILN_OK;
    };
    hooks.revoke = [](KilnHandle) -> KilnResult { return KILN_OK; };
    KilnApi host{}; host.size = sizeof host;
    static const char* build_hash = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77";
    host.build_info = [](KilnBuildInfo* out) -> KilnResult {
        out->side = KILN_SIDE_CLIENT;
        std::snprintf(out->exe_sha256, sizeof out->exe_sha256, "%s", build_hash);
        return KILN_OK;
    };
    // the core's answer for the feature and for "qualified/<feature>" (sigdb's measured-build qualification names this exe)
    static bool qualified = true;
    host.feature = [](KilnStr name) -> bool {
        const std::string n(name.ptr, name.len);
        return n == "ui.character_preview_backend" || (qualified && n == "qualified/ui.character_preview_backend");
    };
    host.symbol = [](KilnStr name, uintptr_t* out) -> KilnResult {
        const auto it = symbols.find(std::string(name.ptr, name.len));
        *out = it == symbols.end() ? 0 : it->second;
        return *out ? KILN_OK : KILN_ERR_NOT_FOUND;
    };
    host.constant = [](KilnStr name, int64_t* out) -> KilnResult {
        const auto it = constants.find(std::string(name.ptr, name.len));
        if (it == constants.end()) return KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    };
    host.on_world_thread = [](uint32_t kind) -> bool { return kind == KILN_WORLD_CLIENT; };
    host.world = [](uint32_t kind) -> uintptr_t { return kind == KILN_WORLD_CLIENT ? 1 : 0; };
    host.singleton = [](uintptr_t, KilnStr name) -> uintptr_t {
        return std::strcmp(name.ptr, "G38UiPlayData") == 0 ? reinterpret_cast<uintptr_t>(current_play) : 0;
    };
    // kiln.caps: the last report of ui.character_preview
    static KilnCapsApi caps{};
    static uint32_t cap_state = 99, cap_reason = 99;
    static std::string cap_text;
    caps.header = {sizeof caps, 1};
    caps.report = [](KilnOwner owner, KilnStr name, uint32_t state, uint32_t reason, KilnStr text) -> KilnResult {
        if (owner == 99 && std::string(name.ptr, name.len) == "ui.character_preview") {
            cap_state = state; cap_reason = reason; cap_text.assign(text.ptr ? text.ptr : "", text.len);
        }
        return KILN_OK;
    };
    caps.find = [](KilnStr, KilnCapRow*) -> KilnResult { return KILN_ERR_NOT_FOUND; };
    host.service = [](KilnStr name, uint32_t) -> const void* {
        if (std::strcmp(name.ptr, KILN_CLIENT_SERVICE) == 0) return &client_api;
        if (std::strcmp(name.ptr, KILN_HOOKS_SERVICE) == 0) return &hooks;
        if (std::strcmp(name.ptr, KILN_CAPS_SERVICE) == 0) return &caps;
        return nullptr;
    };
    // Policy "any" can resolve every signature on a different executable. That is not a measured build: no hooks,
    // and no available capability, even if the overlay already draws. Isolate these boot checks from the real install.
    // The measured builds are sigdb data (the feature's qualification): the core answers "qualified/<feature>" false for
    // any other exe (case 1); no executable identity at all (case 0). Case 2: another exe the core does qualify (client
    // 27054636) installs like the first: kiln-ui compiles in no build.
    for (int unknown = 0; unknown != 3; ++unknown) {
        const pid_t child = fork();
        CHECK(child >= 0);
        if (child == 0) {
            const int before = failures;
            fakevk::overlay = 1;
            if (unknown == 2) build_hash = "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c";
            else if (unknown) build_hash = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", qualified = false;
            else host.build_info = nullptr;
            kui::preview_ready(&host, 99);
            if (unknown == 2) {
                CHECK(cap_state == KILN_CAP_AVAILABLE && cap_reason == KILN_CAP_REASON_NONE && cap_text.empty());
                CHECK(g_backend && mids.size() == 4);
            } else {
                CHECK(cap_state == KILN_CAP_UNAVAILABLE && cap_reason == KILN_CAP_REASON_POLICY &&
                      cap_text.find("executable") != std::string::npos);
                if (unknown) CHECK(cap_text.find("aaaaaaaa") != std::string::npos);  // names the exe it refused
                CHECK(!g_backend && mids.empty());
            }
            std::fflush(stdout);
            _exit(failures == before ? 0 : 1);
        }
        int result = 0;
        CHECK(waitpid(child, &result, 0) == child && WIFEXITED(result) && WEXITSTATUS(result) == 0);
    }
    // step 3: a build without one of the bridge's names: no backend, the capability says which name
    symbols.erase("preview/VulkanBackendVtable");
    kui::preview_ready(&host, 99);
    CHECK(cap_state == KILN_CAP_UNAVAILABLE && cap_reason == KILN_CAP_REASON_SYMBOL_MISSING &&
          cap_text.find("preview/VulkanBackendVtable did not resolve") != std::string::npos);
    CHECK(mids.size() == 1);  // only 2b's result site: the backend's hooks need every name first
    {
        char why[160];  // the GPU frame clock has no way to the graphics device then, and says why
        CHECK(!kui::preview_frame_link(why) && std::strstr(why, "preview/VulkanBackendVtable did not resolve"));
    }
    symbols["preview/VulkanBackendVtable"] = reinterpret_cast<uintptr_t>(game::vtable);
    kui::preview_ready(&host, 99);
    // every name: the backend is in and advertised; ui.character_preview waits for the overlay to draw with Vulkan
    CHECK(cap_state == KILN_CAP_PENDING && cap_reason == KILN_CAP_REASON_SESSION && cap_text.find("start drawing with Vulkan") != std::string::npos);
    fakevk::overlay = 1;
    CHECK(fakevk::listener != nullptr);
    fakevk::listener();
    CHECK(cap_state == KILN_CAP_AVAILABLE && cap_reason == KILN_CAP_REASON_NONE && cap_text.empty());
    // the result site, the client teardown guard, RecordFrame's entry and RecordHook; never the shared predicate
    CHECK(mids.size() == 4 && mids.count(0x140388ef7) && mids.count(0x14084e7e6) && mids.count(0x140861990) && mids.count(0x140861f7f));
    const auto* api = kui::preview_table();
    KilnPreviewStatus status{}; status.size = sizeof status;
    CHECK(api->status(&status) == KILN_OK && status.installed == 1 && status.detail[0] == 0);  // advertised since step 3
    {
        char why[160];
        CHECK(kui::preview_frame_link(why) && why[0] == 0);  // the GPU frame clock's way to the device is in
    }

    static uint8_t stack[0x200];
    const uintptr_t rbp = reinterpret_cast<uintptr_t>(stack) + 0x100;
    const uintptr_t context = 0xC0DE;
    std::memcpy(stack + 0x100 - 0x38, &context, 8);
    const auto mid = [](uintptr_t site, KilnRegisters& r) { mids[site].first(&r, mids[site].second); };
    const auto frame = [&](uintptr_t application, uintptr_t r14, uintptr_t frame_rbp) {
        KilnRegisters entry{};
        entry.rcx = application;
        mid(0x140861990, entry);
        KilnRegisters exit{};
        exit.r14 = r14; exit.rbp = frame_rbp;
        mid(0x140861f7f, exit);
        ++kui::presents;  // the engine presents after recording
    };
    const auto refresh = [&] { KilnRegisters r{}; mid(0x140388ef7, r); };  // the game's producer ran (forced)
    const uintptr_t a = addr(app), r14 = a + 0x34428;
    const auto total = [] { return game::calls.factory + game::calls.update + game::calls.render + game::calls.allocate +
                                   game::calls.release + game::calls.destroy; };

    // no handle: the hooks do nothing at all, but the entry link hands the application to the GPU frame clock
    kui::gpu_frames::noted.clear();
    frame(a, r14, rbp);
    CHECK(total() == 0);
    CHECK(kui::gpu_frames::noted.size() == 1 && kui::gpu_frames::noted[0] == a);
    state.size = sizeof state; state.session = KILN_SESSION_REMOTE; state.client_session = 4; state.local_player = 21; state.generation = 2;
    KilnHandle h = 0;
    CHECK(api->create(1, 320, 240, &h) == KILN_OK);
    // demand, but no producer refresh since the demand began: no fresh snapshot, so no instance and no render
    frame(a, r14, rbp);
    CHECK(total() == 0);
    refresh();
    // a hook call without its own entry capture, the wrong application, a null frame context: nothing
    kui::native_images::pumped.clear();
    { KilnRegisters exit{}; exit.r14 = r14; exit.rbp = rbp; mid(0x140861f7f, exit); }
    frame(a, r14 + 8, rbp);
    static uint8_t empty[0x200] = {};
    frame(a, r14, reinterpret_cast<uintptr_t>(empty) + 0x100);
    CHECK(total() == 0);
    // native images' pump (kiln.ui.native_image) runs for this call's application only, ahead of the context check
    CHECK(kui::native_images::pumped.size() == 1 && kui::native_images::pumped[0] == a);
    // the first real frame: instance, slot 0 target, update + render with the borrowed context, publication
    frame(a, r14, rbp);
    CHECK(game::calls.factory == 1 && game::calls.allocate == 1 && game::calls.update == 1 && game::calls.render == 1);
    CHECK(game::calls.allocator == 0xA110C && game::calls.context == context && game::calls.optional == 0);
    uint64_t cfg[6] = {};
    std::memcpy(cfg, game::calls.config.data(), 0x30);
    CHECK(cfg[0] == 0x5E5 && cfg[1] == 0x2E2 && cfg[2] == 0x10 && cfg[3] == 0xC0102 && cfg[4] == 0 && (cfg[5] & 0xff) == 0);
    const auto& d = game::calls.descs.back();
    uint32_t w = 0, hh = 0, depth = 0, flags = 0;
    uint16_t usage = 0;
    std::memcpy(&w, d.data() + 4, 4); std::memcpy(&hh, d.data() + 8, 4); std::memcpy(&depth, d.data() + 0xc, 4);
    std::memcpy(&flags, d.data() + 0x10, 4); std::memcpy(&usage, d.data() + 0x16, 2);
    CHECK(d[0] == 0 && w == 320 && hh == 240 && depth == 1 && flags == 0x1010001 && d[0x14] == 1 && d[0x15] == 0x25 && usage == 0x4c);
    CHECK(std::all_of(d.begin() + 0x18, d.end(), [](uint8_t b) { return b == 0; }));
    Options o{};
    std::memcpy(o.data(), game::calls.options.data(), o.size());
    CHECK(o[0] == 0 && o[0x83f] == 0x3f && at<uint32_t>(o, 0x8c8) == 0x1234 && at<uint32_t>(o, 0x8cc) == 0x5678);
    CHECK(at<uint32_t>(o, 0x8b0) == 17 && at<uint32_t>(o, 0x8b4) == 23 && at<uint32_t>(o, 0x8b8) == 0x9e099cfc);
    CHECK(o[0x86c] == 0x5c && o[0x87c] == 0x9d && o[0x88c] == 0xfa && o[0x89c] == 0x2b && o[0x8d0] == 1);  // gender 1
    CHECK(at<float>(o, 0x840) == 1 && at<float>(o, 0x84c) == 4 && at<float>(o, 0x850) == 90 * d2r && at<float>(o, 0x85c + 8) == 320);
    CHECK(game::calls.now == 5000 && game::calls.elapsed == 16);
    KilnPreviewInfo i{}; i.size = sizeof i;
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_READY && i.frame != 0);
    PublishedTarget p;
    CHECK(kui::preview_published(h, &p) && p.slot == 0 && p.width == 320 && p.height == 240 && p.format == 0x25);
    CHECK(api->status(&status) == KILN_OK && status.installed == 1);
    CHECK(p.texture != 0 && kui::vk::external_state(p.texture) == kui::vkext::State::pending);
    // two-slot rotation over the next frames, two targets in all
    put(client, 0x47d4c8, 5016);
    frame(a, r14, rbp);
    CHECK(game::calls.allocate == 2 && game::calls.render == 2 && game::calls.elapsed == 16);
    CHECK(kui::preview_published(h, &p) && p.slot == 1);
    frame(a, r14, rbp);
    CHECK(game::calls.allocate == 2 && game::calls.render == 3 && game::calls.rendered[2] == game::calls.rendered[0]);
    // resize: new targets now, the old ones only after two more engine frames
    CHECK(api->resize(h, 160, 120) == KILN_OK);
    frame(a, r14, rbp);
    CHECK(game::calls.allocate == 3 && game::calls.release == 0 && kui::preview_published(h, &p) && p.width == 160);
    frame(a, r14, rbp);
    frame(a, r14, rbp);
    CHECK(game::calls.release == 2 && game::calls.refs.size() == 2);
    // release: the hooks keep draining until the instance and its targets are gone, then do nothing again
    CHECK(api->release(h) == KILN_OK);
    frame(a, r14, rbp);
    CHECK(game::calls.destroy == 0);
    frame(a, r14, rbp);
    frame(a, r14, rbp);
    CHECK(game::calls.destroy == 1 && game::calls.destroyed_allocator == 0xA110C && game::calls.previews.empty() && game::calls.refs.empty());
    const unsigned quiet = total();
    frame(a, r14, rbp);
    CHECK(total() == quiet);
    // owner revocation frees the instance and its targets
    CHECK(api->create(2, 64, 64, &h) == KILN_OK);
    refresh();
    frame(a, r14, rbp);
    frame(a, r14, rbp);
    CHECK(game::calls.previews.size() == 1 && game::calls.refs.size() == 2);
    revoked(2, nullptr);
    frame(a, r14, rbp); frame(a, r14, rbp); frame(a, r14, rbp);
    CHECK(game::calls.previews.empty() && game::calls.refs.empty());
    // the client's shutdown: Kiln's instance of that client is destroyed at the guard, before the stock one
    CHECK(api->create(3, 64, 64, &h) == KILN_OK);
    refresh();
    frame(a, r14, rbp);
    CHECK(game::calls.previews.size() == 1);
    const unsigned destroys = game::calls.destroy;
    { KilnRegisters r{}; r.r14 = addr(client); mid(0x14084e7e6, r); }
    CHECK(game::calls.destroy == destroys + 1 && game::calls.previews.empty());
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_ENDED && i.reason == KILN_PREVIEW_BINDING_CHANGED);
    put(client, 0x466b00, 0);  // the stock preview is gone too
    frame(a, r14, rbp); frame(a, r14, rbp); frame(a, r14, rbp);
    CHECK(game::calls.refs.empty() && game::calls.destroy == destroys + 1);  // targets released, nothing destroyed twice
    CHECK(api->release(h) == KILN_OK);
    put(client, 0x466b00, 0x570C);
    // ImagePending can be false while the scene/model is still unresolved: a skipped Render is NOT a new frame.
    CHECK(api->create(8, 64, 64, &h) == KILN_OK);
    refresh();
    game::calls.skip_render = true;
    frame(a, r14, rbp);
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_WAITING && i.frame == 0);
    CHECK(!kui::preview_published(h, &p));
    game::calls.skip_render = false;
    frame(a, r14, rbp);
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_READY);
    const uint64_t recorded = i.frame;
    game::calls.skip_render = true;
    frame(a, r14, rbp);  // +0x508 still contains the previous success unless the wrapper resets it
    CHECK(api->info(h, &i) == KILN_OK && i.frame == recorded);
    CHECK(kui::preview_published(h, &p) && p.frame == recorded);
    game::calls.skip_render = false;
    CHECK(api->release(h) == KILN_OK);
    frame(a, r14, rbp); frame(a, r14, rbp); frame(a, r14, rbp);
    CHECK(game::calls.previews.empty() && game::calls.refs.empty());
    // ---- step 3: kiln.ui's image draws sample the newest published target, on the recording thread only ----
    CHECK(api->create(10, 64, 32, &h) == KILN_OK);
    KilnHandle image = 0;
    CHECK(api->image(h, &image) == KILN_OK && image);
    refresh();
    uint64_t drawn_id = 0;
    const auto draw = [&] { drawn_id = 0; return kui::preview_texture(image, &drawn_id); };
    fakevk::present([&] { CHECK(!draw()); });  // nothing published yet: nothing to draw
    frame(a, r14, rbp);
    CHECK(kui::preview_published(h, &p) && p.texture && p.slot == 0);
    const uint64_t first = p.texture;
    CHECK(kui::vk::external_state(first) == kui::vkext::State::pending);
    // the overlay's next present makes a view of the target's VkImage (2D, its engine format = VkFormat, one level and
    // layer) and draws it
    const uint64_t f1 = fakevk::present([&] { CHECK(draw() && drawn_id != 0); });
    CHECK(f1 != 0 && kui::vk::external_state(first) == kui::vkext::State::ready);
    const VkImageViewCreateInfo& vi = fakevk::ops.made.back();
    CHECK(vi.image == reinterpret_cast<VkImage>(uintptr_t{0x1A6E0000} + p.ref.hi) && vi.format == VK_FORMAT_R8G8B8A8_UNORM);
    CHECK(vi.viewType == VK_IMAGE_VIEW_TYPE_2D && vi.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
          vi.subresourceRange.levelCount == 1 && vi.subresourceRange.layerCount == 1);
    // another thread than the one that recorded it: never drawn (its frame may not be submitted yet)
    bool elsewhere = true;
    fakevk::registry.begin_frame(fakevk::ops.dev);
    std::thread([&] { uint64_t x = 0; elsewhere = kui::preview_texture(image, &x); }).join();
    fakevk::registry.end_frame(false);
    CHECK(!elsewhere);
    // drain before reuse: the slot an overlay frame still in flight sampled is not rendered over
    frame(a, r14, rbp);
    CHECK(kui::preview_published(h, &p) && p.slot == 1);
    const uint64_t slot1_tex = p.texture;
    const uint64_t f2 = fakevk::present([&] { CHECK(draw()); }, false);
    CHECK(f2 && !kui::vk::external_idle(slot1_tex));
    frame(a, r14, rbp);
    CHECK(kui::preview_published(h, &p) && p.slot == 0 && p.texture == first);
    const unsigned rendered = game::calls.render;
    frame(a, r14, rbp);
    CHECK(game::calls.render == rendered);  // slot 1 is still read by the overlay
    fakevk::signalled.insert(f2);
    frame(a, r14, rbp);
    CHECK(game::calls.render == rendered + 1 && kui::preview_published(h, &p) && p.slot == 1 && p.texture == slot1_tex);
    // the swapchain was recreated: the overlay drops its textures and says so (vk.cpp calls the listener); the handle
    // waits with why and draws nothing, then draws again from its next frame
    fakevk::registry.drop_all("the game's swapchain was recreated");
    fakevk::listener();
    KilnPreviewInfo w3{}; w3.size = sizeof w3;
    CHECK(api->info(h, &w3) == KILN_OK && w3.state == KILN_PREVIEW_WAITING && std::strstr(w3.detail, "swapchain was recreated"));
    fakevk::present([&] { CHECK(!draw()); });
    frame(a, r14, rbp);
    CHECK(api->info(h, &w3) == KILN_OK && w3.state == KILN_PREVIEW_READY && kui::preview_published(h, &p) && p.texture != first &&
          p.texture != slot1_tex);
    fakevk::present([&] { CHECK(draw()); });
    // release: drawn no more at once; the images go only after the overlay's frames that sampled them completed and
    // their views and descriptor sets went
    const uint64_t f3 = fakevk::present([&] { CHECK(draw()); }, false);
    const unsigned releases = game::calls.release;
    CHECK(api->release(h) == KILN_OK);
    fakevk::present([&] { CHECK(!draw()); });
    for (int n = 0; n != 4; ++n) { frame(a, r14, rbp); fakevk::present(); }
    CHECK(game::calls.release == releases && game::calls.refs.size() >= 2);
    fakevk::signalled.insert(f3);
    for (int n = 0; n != 6; ++n) { fakevk::present(); frame(a, r14, rbp); }
    CHECK(game::calls.release == releases + 2 && game::calls.previews.empty() && game::calls.refs.empty());
    fakevk::present();
    CHECK(fakevk::ops.views.empty() && fakevk::ops.sets.empty() && fakevk::registry.size() == 0);

    // the overlay's drawing goes off for the session (its device was lost): every handle FAILS with why, later ones too,
    // and the capability says so. A child process: it ends the session's backend.
    std::fflush(stdout);
    const pid_t child = fork();
    if (child == 0) {
        const int before = failures;
        KilnHandle x = 0, y = 0;
        CHECK(api->create(11, 32, 32, &x) == KILN_OK);
        refresh();
        frame(a, r14, rbp);
        CHECK(kui::preview_published(x, &p));
        fakevk::overlay = 2;
        std::snprintf(fakevk::overlay_why, sizeof fakevk::overlay_why, "a Vulkan call returned VK_ERROR_DEVICE_LOST");
        fakevk::registry.drop_all("Kiln's overlay stopped drawing");
        fakevk::listener();
        KilnPreviewInfo xi{}; xi.size = sizeof xi;
        CHECK(api->info(x, &xi) == KILN_OK && xi.state == KILN_PREVIEW_FAILED && std::strstr(xi.detail, "DEVICE_LOST"));
        CHECK(cap_state == KILN_CAP_UNAVAILABLE && cap_reason == KILN_CAP_REASON_FAULTED && cap_text.find("DEVICE_LOST") != std::string::npos);
        CHECK(api->create(12, 32, 32, &y) == KILN_OK && api->info(y, &xi) == KILN_OK && xi.state == KILN_PREVIEW_FAILED);
        frame(a, r14, rbp);
        std::fflush(stdout);
        _exit(failures != before ? 1 : 0);
    }
    int child_status = 0;
    CHECK(child > 0 && waitpid(child, &child_status, 0) == child && WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0);

    // a fault: that preview FAILS, the backend is off for the session, the game's frame goes on
    state.client_session = 5;
    CHECK(api->create(4, 64, 64, &h) == KILN_OK);
    KilnHandle other = 0;
    CHECK(api->create(5, 64, 64, &other) == KILN_OK);
    refresh();
    game::calls.fault_render = true;
    frame(a, r14, rbp);
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_FAILED && std::strstr(i.detail, "faulted"));
    CHECK(api->info(other, &i) == KILN_OK && i.state == KILN_PREVIEW_FAILED);
    CHECK(api->status(&status) == KILN_OK && status.installed == 1 && std::strstr(status.detail, "faulted"));
    CHECK(cap_state == KILN_CAP_UNAVAILABLE && cap_reason == KILN_CAP_REASON_FAULTED && cap_text.find("faulted") != std::string::npos);
    game::calls.fault_render = false;
    KilnHandle after = 0;
    CHECK(api->create(6, 64, 64, &after) == KILN_OK && api->info(after, &i) == KILN_OK && i.state == KILN_PREVIEW_FAILED);
    const unsigned renders = game::calls.render, updates = game::calls.update, factories = game::calls.factory;
    refresh();
    frame(a, r14, rbp); frame(a, r14, rbp); frame(a, r14, rbp);
    CHECK(game::calls.render == renders && game::calls.update == updates && game::calls.factory == factories);
    CHECK(api->release(h) == KILN_OK && api->release(other) == KILN_OK && api->release(after) == KILN_OK);
    CHECK(kui::images.empty());
}

int main() {
    pure_rules();
    captured_layouts();
    backend_contract();
    backend_zero_presents();
    backend_lifetime();
    backend_foreign_teardown();
    backend_publication();
    backend_fault();
    backend_bridge();
    backend_wait_all();
    capability_table();
    glue();
    std::printf("character_preview_backend_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
