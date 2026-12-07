// SPDX-License-Identifier: MIT
// kiln.render v8's GPU frame clock (0.2.0-dev.32.17, kiln#184): the layout checks, one sample over a fake graphics
// device (the order of the reads, every refusal, a writer thread moving the counters as BeginFrame/EndFrame do), the
// capability row, and the service (gpu_frames.cpp) over a fake KilnApi and kiln.caps. Linux host only: no game, GPU
// or Wine (stubs/windows.h maps __try to try).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../gpu_frames.cpp"

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

// character_preview.cpp's answer (the RecordFrame entry link)
static bool link_in = true;
bool kui::preview_frame_link(char (&why)[160]) {
    std::snprintf(why, sizeof why, "%s", link_in ? "" : "preview/RecordFrame did not resolve");
    return link_in;
}

namespace {
// The layout 27054636..27093864 have (test_gpu_frames.py checks it on the exes); the fake objects below use it.
kgpuframes::Layout measured(uintptr_t vtable) {
    kgpuframes::Layout L;
    L.app_target_renderer = 0x5a0, L.renderer_graph_owner = 0xe48, L.owner_device = 8, L.device_backend = 0x278;
    L.frame_next = 0x570, L.frame_submitted = 0x578, L.frame_completed = 0x580, L.frames_in_flight = 0x440;
    L.vulkan_vtable = vtable;
    return L;
}

// A fake application, renderer, render-graph owner, device and backend in this process's memory.
struct Fake {
    alignas(16) uint8_t app[0x600] = {};
    alignas(16) uint8_t renderer[0x1000] = {};
    alignas(16) uint8_t owner[0x20] = {};
    alignas(16) uint8_t device[0x600] = {};
    alignas(16) uint8_t backend[0x10] = {};
    alignas(16) uint8_t vtable[0x40] = {};
    template <class T> void put(uint8_t* base, int64_t at, T v) { std::memcpy(base + at, &v, sizeof v); }
    Fake() {
        const kgpuframes::Layout L = measured(0);
        put(app, L.app_target_renderer, reinterpret_cast<uintptr_t>(renderer));
        put(renderer, L.renderer_graph_owner, reinterpret_cast<uintptr_t>(owner));
        put(owner, L.owner_device, reinterpret_cast<uintptr_t>(device));
        put(device, L.device_backend, reinterpret_cast<uintptr_t>(backend));
        put(backend, 0, reinterpret_cast<uintptr_t>(vtable));
        put<uint32_t>(device, L.frames_in_flight, 2);
        counters(41, 42, 43);
    }
    void counters(uint64_t completed, uint64_t submitted, uint64_t next) {
        const kgpuframes::Layout L = measured(0);
        put(device, L.frame_completed, completed);
        put(device, L.frame_submitted, submitted);
        put(device, L.frame_next, next);
    }
    uintptr_t at() const { return reinterpret_cast<uintptr_t>(app); }
    uintptr_t vt() const { return reinterpret_cast<uintptr_t>(vtable); }
};

// The host reader: the real one (seh_read), with every address it read
struct Recorder {
    std::vector<uintptr_t> reads;
    bool fail_at_count = false;
    size_t fail_after = 0;
    bool operator()(uintptr_t at, void* to, size_t bytes) {
        if (fail_at_count && reads.size() == fail_after) return false;
        reads.push_back(at);
        return seh_read(at, to, bytes);
    }
};

KilnRenderGpuFrames record() {
    KilnRenderGpuFrames r;
    std::memset(&r, 0x5c, sizeof r);  // stale bytes: a sample overwrites every one
    r.size = sizeof r;
    return r;
}

void abi() {
    CHECK(KILN_RENDER_VERSION >= 8u);  // v9 (0.2.0-dev.32.28) adds an outline flag, no member
    CHECK(offsetof(KilnRenderApi, gpu_frames) == 304 && sizeof(KilnRenderApi) == 312);
    CHECK(sizeof(KilnRenderGpuFrames) == 168 && offsetof(KilnRenderGpuFrames, completed) == 24 &&
          offsetof(KilnRenderGpuFrames, frames_in_flight) == 32 && offsetof(KilnRenderGpuFrames, detail) == 40);
}

void layout_checks() {
    char why[128];
    CHECK(kgpuframes::check(measured(0x1000), why) && why[0] == 0);
    auto L = measured(0x1000);
    L.frame_submitted = 0x574;  // misaligned u64
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "render/device.frame_submitted"));
    L = measured(0x1000);
    L.frames_in_flight = 0x442;  // misaligned u32
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "render/device.frames_in_flight"));
    L = measured(0x1000);
    L.app_target_renderer = -8;
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "preview/app.target_renderer"));
    L = measured(0x1000);
    L.renderer_graph_owner = kgpuframes::kFieldLimit;
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "render/renderer.graph_owner"));
    L = measured(0x1000);
    L.frame_completed = L.frame_next;  // two counters on one field
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "overlaps"));
    L = measured(0x1000);
    L.frames_in_flight = L.frame_completed + 4;  // inside a counter
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "overlaps"));
    L = measured(0);
    CHECK(!kgpuframes::check(L, why) && std::strstr(why, "preview/VulkanBackendVtable"));
    // 26430625's counters, 8 bytes lower, are as good
    L = measured(0x1000);
    L.frame_next = 0x568, L.frame_submitted = 0x570, L.frame_completed = 0x578, L.renderer_graph_owner = 0xe30;
    CHECK(kgpuframes::check(L, why));
}

void samples() {
    Fake f;
    const auto L = measured(f.vt());
    Recorder rec;
    auto r = record();
    CHECK(kgpuframes::sample(L, f.at(), rec, &r) == kgpuframes::Got::ok);
    CHECK(r.size == sizeof r && r.available == 1 && r.next == 43 && r.submitted == 42 && r.completed == 41 &&
          r.frames_in_flight == 2 && r.reserved == 0 && r.detail[0] == 0);
    // the reads: the four pointers, the vtable, frames in flight, then completed, submitted, next (in that order)
    const uintptr_t dev = reinterpret_cast<uintptr_t>(f.device);
    CHECK(rec.reads.size() == 9);
    CHECK(rec.reads.size() == 9 && rec.reads[5] == dev + 0x440 && rec.reads[6] == dev + 0x580 && rec.reads[7] == dev + 0x578 &&
          rec.reads[8] == dev + 0x570);
    // no application yet
    r = record();
    CHECK(kgpuframes::sample(L, 0, rec, &r) == kgpuframes::Got::no_application);
    CHECK(r.available == 0 && r.next == 0 && r.completed == 0 && std::strstr(r.detail, "no frame recorded yet"));
    // a null pointer on the way (the device not up, or going)
    for (int which = 0; which != 4; ++which) {
        Fake g;
        uint8_t* bases[] = {g.app, g.renderer, g.owner, g.device};
        const int64_t at[] = {L.app_target_renderer, L.renderer_graph_owner, L.owner_device, L.device_backend};
        g.put<uintptr_t>(bases[which], at[which], 0);
        r = record();
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::no_device);
        CHECK(r.available == 0 && std::strstr(r.detail, "not up"));
    }
    // another backend (not the Vulkan device sigdb names)
    {
        Fake g;
        r = record();
        CHECK(kgpuframes::sample(measured(g.vt() + 8), g.at(), rec, &r) == kgpuframes::Got::not_vulkan);
        CHECK(r.available == 0 && std::strstr(r.detail, "Vulkan"));
        CHECK(kgpuframes::layout_wrong(kgpuframes::Got::not_vulkan));
    }
    // frames in flight out of range
    for (const uint32_t fif : {0u, kgpuframes::kFramesInFlightLimit + 1}) {
        Fake g;
        g.put<uint32_t>(g.device, L.frames_in_flight, fif);
        r = record();
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::frames_in_flight);
        CHECK(r.available == 0 && r.frames_in_flight == 0);
    }
    {
        Fake g;
        g.put<uint32_t>(g.device, L.frames_in_flight, kgpuframes::kFramesInFlightLimit);
        r = record();
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::ok && r.frames_in_flight == 16);
    }
    // counters out of order: not the counters Kiln measured
    {
        Fake g;
        g.counters(43, 42, 44);
        r = record();
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::order && r.available == 0);
        g.counters(41, 45, 44);
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::order);
        g.counters(7, 7, 7);  // EndFrame between its two stores: submitted == next
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::ok && r.next == 7);
        g.counters(0, 0, 0);  // before the first frame
        CHECK(kgpuframes::sample(measured(g.vt()), g.at(), rec, &r) == kgpuframes::Got::ok && r.available == 1);
        CHECK(kgpuframes::layout_wrong(kgpuframes::Got::order) && kgpuframes::layout_wrong(kgpuframes::Got::frames_in_flight));
        CHECK(!kgpuframes::layout_wrong(kgpuframes::Got::fault) && !kgpuframes::layout_wrong(kgpuframes::Got::no_device) &&
              !kgpuframes::layout_wrong(kgpuframes::Got::no_application));
    }
    // a read that faults, at each step
    for (size_t n = 0; n != 9; ++n) {
        Recorder bad;
        bad.fail_at_count = true;
        bad.fail_after = n;
        r = record();
        CHECK(kgpuframes::sample(L, f.at(), bad, &r) == kgpuframes::Got::fault);
        CHECK(r.available == 0 && r.next == 0 && std::strstr(r.detail, "faulted"));
    }
}

// The game's render thread moves the counters as BeginFrame and EndFrame do (completed = max(completed, the slot's
// frame), slot = next; submitted = next, ++next), while another thread samples: completed <= submitted <= next always
// holds in what it reads, with no retry.
void counters_move_under_a_reader() {
    Fake f;
    const auto L = measured(f.vt());
    auto* dev = f.device;
    auto u64 = [&](int64_t at) { return reinterpret_cast<std::atomic<uint64_t>*>(dev + at); };
    static_assert(sizeof(std::atomic<uint64_t>) == 8);
    u64(L.frame_completed)->store(0);
    u64(L.frame_submitted)->store(0);
    u64(L.frame_next)->store(1);
    std::atomic<bool> stop{false};
    std::thread game([&] {
        uint64_t slots[2] = {0, 0};
        for (uint64_t frame = 0; frame != 200000; ++frame) {
            uint64_t& slot = slots[frame % 2];
            // BeginFrame: wait for the slot's frame (here: it is done), completed = max(completed, slot), slot = next
            if (slot > u64(L.frame_completed)->load(std::memory_order_relaxed)) u64(L.frame_completed)->store(slot, std::memory_order_release);
            slot = u64(L.frame_next)->load(std::memory_order_relaxed);
            // EndFrame: submitted = next; ++next
            const uint64_t next = u64(L.frame_next)->load(std::memory_order_relaxed);
            u64(L.frame_submitted)->store(next, std::memory_order_release);
            u64(L.frame_next)->store(next + 1, std::memory_order_release);
        }
        stop.store(true);
    });
    uint64_t samples = 0, bad = 0, last_next = 0, backwards = 0;
    while (!stop.load()) {
        KilnRenderGpuFrames r = record();
        const auto got = kgpuframes::sample(L, f.at(), seh_read, &r);
        ++samples;
        if (got != kgpuframes::Got::ok) ++bad;
        if (r.next < last_next) ++backwards;
        last_next = r.next;
    }
    game.join();
    CHECK(samples > 0 && bad == 0 && backwards == 0);
}

void rows() {
    kgpuframes::Readiness r;
    r.client = false;
    // a server: the feature is on no server's sigdb, so the core has no row of it there; wrong-side, not missing
    auto server = kgpuframes::capability_row(r);
    CHECK(server.report && server.state == KILN_CAP_UNAVAILABLE && server.reason == KILN_CAP_REASON_WRONG_SIDE &&
          std::strstr(server.text, "game client"));
    r.client = true;
    r.feature = false;
    CHECK(!kgpuframes::capability_row(r).report);  // off in sigdb or held: the core's row says why
    r.feature = true;
    r.layout = false;
    r.layout_why = "render/device.frame_next did not resolve";
    auto row = kgpuframes::capability_row(r);
    CHECK(row.report && row.state == KILN_CAP_UNAVAILABLE && row.reason == KILN_CAP_REASON_SYMBOL_MISSING &&
          std::strstr(row.text, "render/device.frame_next"));
    r.layout = true;
    r.frame_link = false;
    r.link_why = "preview/RecordFrame did not resolve";
    row = kgpuframes::capability_row(r);
    CHECK(row.report && row.reason == KILN_CAP_REASON_FAULTED && std::strstr(row.text, "frame link") &&
          std::strstr(row.text, "preview/RecordFrame"));
    r.frame_link = true;
    CHECK(!kgpuframes::capability_row(r).report);  // on: the core's available row stands
    r.layout_wrong = true;
    r.wrong_why = kgpuframes::text_of(kgpuframes::Got::order);
    row = kgpuframes::capability_row(r);
    CHECK(row.report && row.reason == KILN_CAP_REASON_FAULTED && std::strstr(row.text, "frame counters"));
}

// ---- the service over a fake KilnApi ----
namespace host {
uint32_t side = KILN_SIDE_CLIENT;
bool feature_on = true;
std::vector<std::string> missing;
uintptr_t vtable = 0;
struct Report {
    uint32_t state, reason;
    std::string text;
};
std::vector<Report> reports;
std::vector<std::string> logs;
KilnCapsApi caps{};
KilnApi api{};

void reset() {
    side = KILN_SIDE_CLIENT;
    feature_on = true;
    missing.clear();
    reports.clear();
    logs.clear();
    link_in = true;
}
bool is_missing(const std::string& n) {
    for (const auto& m : missing)
        if (m == n) return true;
    return false;
}
void make() {
    caps.header = {sizeof caps, 1};
    caps.report = [](KilnOwner owner, KilnStr name, uint32_t state, uint32_t reason, KilnStr text) -> KilnResult {
        if (owner == 77 && std::string(name.ptr, name.len) == "render.gpu_frames")
            reports.push_back({state, reason, std::string(text.ptr ? text.ptr : "", text.len)});
        return KILN_OK;
    };
    api.size = sizeof api;
    api.side = [] { return side; };
    api.feature = [](KilnStr name) { return feature_on && std::string(name.ptr, name.len) == "render.gpu_frames"; };
    api.log = [](KilnOwner, int32_t, KilnStr text) { logs.emplace_back(text.ptr, text.len); };
    api.service = [](KilnStr name, uint32_t) -> const void* {
        return std::strcmp(name.ptr, KILN_CAPS_SERVICE) == 0 ? &caps : nullptr;
    };
    api.constant = [](KilnStr name, int64_t* out) -> KilnResult {
        const std::string n(name.ptr, name.len);
        if (is_missing(n)) return KILN_ERR_NOT_FOUND;
        const kgpuframes::Layout L = measured(0);
        const std::pair<const char*, int64_t> values[] = {
            {"preview/app.target_renderer", L.app_target_renderer}, {"render/renderer.graph_owner", L.renderer_graph_owner},
            {"preview/owner.device", L.owner_device},               {"preview/device.backend", L.device_backend},
            {"render/device.frame_next", L.frame_next},             {"render/device.frame_submitted", L.frame_submitted},
            {"render/device.frame_completed", L.frame_completed},   {"render/device.frames_in_flight", L.frames_in_flight},
        };
        for (const auto& [k, v] : values)
            if (n == k) return *out = v, KILN_OK;
        return KILN_ERR_NOT_FOUND;
    };
    api.symbol = [](KilnStr name, uintptr_t* out) -> KilnResult {
        const std::string n(name.ptr, name.len);
        *out = 0;
        if (is_missing(n) || n != "preview/VulkanBackendVtable") return KILN_ERR_NOT_FOUND;
        *out = vtable;
        return KILN_OK;
    };
}
}  // namespace host

KilnRenderGpuFrames query_now() {
    KilnRenderGpuFrames r = record();
    CHECK(kui::gpu_frames::query(&r) == KILN_OK);
    return r;
}

void service() {
    Fake f;
    host::vtable = f.vt();
    host::make();
    // arguments
    CHECK(kui::gpu_frames::query(nullptr) == KILN_ERR_INVALID_ARGUMENT);
    KilnRenderGpuFrames shortr{};
    shortr.size = sizeof shortr - 1;
    CHECK(kui::gpu_frames::query(&shortr) == KILN_ERR_INVALID_ARGUMENT);
    // before on_ready
    auto r = query_now();
    CHECK(r.size == sizeof r && r.available == 0 && r.next == 0 && std::strstr(r.detail, "not ready"));
    // a server: wrong-side (the core has no row of a client-only feature there), the query says why
    host::reset();
    host::side = KILN_SIDE_SERVER;
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.size() == 1 && host::reports[0].state == KILN_CAP_UNAVAILABLE &&
          host::reports[0].reason == KILN_CAP_REASON_WRONG_SIDE);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "server"));
    // the feature off or held: the core's row says why; no sample
    host::reset();
    host::feature_on = false;
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.empty());
    kui::gpu_frames::note_application(f.at());
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "render.gpu_frames is off"));
    // a name that did not come: the row names it
    host::reset();
    host::missing = {"render/device.frame_completed"};
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.size() == 1 && host::reports[0].state == KILN_CAP_UNAVAILABLE &&
          host::reports[0].reason == KILN_CAP_REASON_SYMBOL_MISSING &&
          host::reports[0].text.find("render/device.frame_completed did not resolve") != std::string::npos);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "render/device.frame_completed"));
    host::reset();
    host::missing = {"preview/VulkanBackendVtable"};
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.size() == 1 && host::reports[0].text.find("preview/VulkanBackendVtable") != std::string::npos);
    // the character preview's frame link not in: no way to the device
    host::reset();
    link_in = false;
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.size() == 1 && host::reports[0].reason == KILN_CAP_REASON_FAULTED &&
          host::reports[0].text.find("frame link") != std::string::npos);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "preview/RecordFrame"));
    CHECK(!host::logs.empty() && host::logs.back().find("GPU frame clock is off") != std::string::npos);
    // every name, the link in: no report (the core's available row stands); the numbers once a frame was recorded
    host::reset();
    g_app.store(0);
    kui::gpu_frames::ready(&host::api, 77);
    CHECK(host::reports.empty() && host::logs.empty());
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "no frame recorded yet"));
    kui::gpu_frames::note_application(0);  // never a null application
    r = query_now();
    CHECK(r.available == 0);
    kui::gpu_frames::note_application(f.at());
    r = query_now();
    CHECK(r.available == 1 && r.next == 43 && r.submitted == 42 && r.completed == 41 && r.frames_in_flight == 2 && r.detail[0] == 0);
    f.counters(42, 43, 44);
    r = query_now();
    CHECK(r.available == 1 && r.next == 44 && r.completed == 42);
    // a larger record (a newer caller): the v8 part is filled, size says how much
    struct {
        KilnRenderGpuFrames v8;
        uint64_t later;
    } big;
    std::memset(&big, 0x5c, sizeof big);
    big.v8.size = sizeof big;
    CHECK(kui::gpu_frames::query(&big.v8) == KILN_OK && big.v8.size == sizeof(KilnRenderGpuFrames) && big.v8.available == 1);
    // a moment without a device: available 0 for that call, the row stays, nothing turned off
    f.put<uintptr_t>(f.owner, 8, 0);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "not up") && host::reports.empty());
    f.put<uintptr_t>(f.owner, 8, reinterpret_cast<uintptr_t>(f.device));
    r = query_now();
    CHECK(r.available == 1);
    // the device not as measured: off for the session, the row lowered once, one log line
    f.put<uint32_t>(f.device, 0x440, 0);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "frames in flight"));
    CHECK(host::reports.size() == 1 && host::reports[0].reason == KILN_CAP_REASON_FAULTED &&
          host::reports[0].text.find("frames in flight") != std::string::npos);
    CHECK(host::logs.size() == 1 && host::logs[0].find("off for this session") != std::string::npos);
    f.put<uint32_t>(f.device, 0x440, 2);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "frames in flight"));  // stays off
    CHECK(host::reports.size() == 1 && host::logs.size() == 1);
}

// A query takes no lock, on or off: it answers while another thread holds the service's own lock (ready, a switch-off
// or a row report holds it), so a mod may ask from any thread, also from inside the game's frame.
bool answers_while_the_service_is_locked(KilnRenderGpuFrames* out) {
    std::unique_lock lk(g_mu);
    std::atomic<bool> done{false};
    std::thread asker([&] {
        kui::gpu_frames::query(out);
        done.store(true);
    });
    for (int i = 0; i != 300 && !done.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool answered = done.load();
    lk.unlock();
    asker.join();
    return answered;
}

void reads_take_no_lock() {
    Fake f;
    host::vtable = f.vt();
    host::make();
    // off (a server here): the reason, with no lock
    host::reset();
    host::side = KILN_SIDE_SERVER;
    kui::gpu_frames::ready(&host::api, 77);
    auto r = record();
    CHECK(answers_while_the_service_is_locked(&r));
    CHECK(r.available == 0 && std::strstr(r.detail, "server"));
    // on: the numbers, with no lock
    host::reset();
    kui::gpu_frames::ready(&host::api, 77);
    kui::gpu_frames::note_application(f.at());
    r = record();
    CHECK(answers_while_the_service_is_locked(&r));
    CHECK(r.available == 1 && r.next == 43);
    // switched off for the session by a sample: the reason, with no lock
    f.put<uint32_t>(f.device, 0x440, 0);
    r = query_now();
    CHECK(r.available == 0 && std::strstr(r.detail, "frames in flight"));
    r = record();
    CHECK(answers_while_the_service_is_locked(&r));
    CHECK(r.available == 0 && std::strstr(r.detail, "frames in flight"));
}
}  // namespace

int main() {
    abi();
    layout_checks();
    samples();
    counters_move_under_a_reader();
    rows();
    service();
    reads_take_no_lock();
    std::printf("gpu_frames_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
