// SPDX-License-Identifier: MIT
// Linux host only: the lifetime model and real service table, with no game, GPU or Wine.
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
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
uint64_t vk_presents() { return 0; }
}
// kiln.render's GPU frame clock (gpu_frames.cpp): the entry link's application (character_preview_backend_test checks it)
void kui::gpu_frames::note_application(uintptr_t) {}
// kiln.ui.native_image's glue (native_images.cpp; its own tests: native_images_test.cpp, native_images_sigdb_test.py)
bool kui::native_images::busy() { return false; }
void kui::native_images::frame(uintptr_t) {}

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void inputs_contract() {
    const kpreview::InputLayout layout;
    std::vector<uint8_t> play(layout.bytes + 16, 0xa5);
    for (size_t n = 0; n != kpreview::kPrefixBytes; ++n) play[layout.prefix + n] = static_cast<uint8_t>(n);
    const auto put = [&](size_t at, uint32_t value) { std::memcpy(play.data() + at, &value, sizeof value); };
    put(layout.hair_color, 17); put(layout.beard_color, 23);
    put(layout.prefix_mask, 0x1234); put(layout.selection_mask, 0x5678);
    play[layout.setup] = 1;  // CharacterSetup's gender byte (2c)
    kpreview::Inputs inputs;
    const auto copy = +[](void* to, const void* from, size_t count) -> bool { std::memcpy(to, from, count); return true; };
    CHECK(kpreview::copy_inputs(play.data(), layout.bytes, layout, 1, &inputs, copy));
    CHECK(inputs.sequence == 1 && inputs.hair_color == 17 && inputs.beard_color == 23);
    CHECK(inputs.gender == 1 && layout.setup == 0x1100);
    auto outside = layout; outside.setup = layout.bytes;
    CHECK(!kpreview::valid_input_layout(outside));
    CHECK(inputs.prefix_mask == 0x1234 && inputs.selection_mask == 0x5678);
    CHECK(inputs.prefix.front() == 0 && inputs.prefix.back() == 0x3f);
    play[layout.prefix] = 99;
    CHECK(inputs.prefix.front() == 0); // owned bytes, never a borrowed game buffer
    CHECK(!kpreview::copy_inputs(play.data(), layout.bytes - 1, layout, 2, &inputs, copy));
    CHECK(inputs.sequence == 0);
    CHECK(!kpreview::copy_inputs(nullptr, layout.bytes, layout, 2, &inputs, copy));
    CHECK(!kpreview::copy_inputs(play.data(), layout.bytes, layout, 2, nullptr, copy));
    auto bad = layout; bad.prefix = UINT32_MAX;
    CHECK(!kpreview::copy_inputs(play.data(), layout.bytes, bad, 2, &inputs, copy));
    bad = layout; bad.selection_mask = layout.bytes - 3;
    CHECK(!kpreview::copy_inputs(play.data(), layout.bytes, bad, 2, &inputs, copy));
    const auto fault = +[](void* to, const void* from, size_t count) -> bool {
        if (count == 4) return false; // prefix copied, then a scalar read faults: no partial snapshot may escape
        std::memcpy(to, from, count); return true;
    };
    CHECK(!kpreview::copy_inputs(play.data(), layout.bytes, layout, 2, &inputs, fault));
    CHECK(inputs.sequence == 0 && inputs.prefix.front() == 0 && inputs.prefix.back() == 0);
    // the readable prefix is the end of the last field read, from the build's own offsets (play data fields +8 on 27054636)
    CHECK(kpreview::layout_end(layout) == 0x1134);
    kpreview::InputLayout moved;
    moved.prefix = 0x8c8; moved.prefix_mask = 0x1134; moved.selection_mask = 0x1138;
    moved.hair_color = 0x111c; moved.beard_color = 0x1120; moved.setup = 0x1108;
    moved.bytes = kpreview::layout_end(moved);
    CHECK(moved.bytes == 0x113c && kpreview::valid_input_layout(moved));
    std::vector<uint8_t> moved_play(moved.bytes, 0);
    const uint32_t selection = 0x5678;
    std::memcpy(moved_play.data() + moved.selection_mask, &selection, sizeof selection);
    CHECK(kpreview::copy_inputs(moved_play.data(), moved.bytes, moved, 3, &inputs, copy) && inputs.selection_mask == 0x5678);
    auto far = moved; far.prefix = UINT32_MAX;
    far.bytes = kpreview::layout_end(far);
    CHECK(far.bytes == 0 && !kpreview::valid_input_layout(far));
    CHECK(kpreview::force_result(0, 0xfedcba9876543200ull) == 0xfedcba9876543200ull);
    CHECK(kpreview::force_result(0, 0xfedcba9876543201ull) == 0xfedcba9876543201ull);
    CHECK(kpreview::force_result(1, 0xfedcba9876543200ull) == 0xfedcba9876543201ull);
    CHECK(kpreview::force_result(20, 0xfedcba98765432ffull) == 0xfedcba9876543201ull);
}

struct FakeBackend final : kpreview::PreviewBackend {
    unsigned creates = 0, destroys = 0, sizes = 0, produces = 0, polls = 0, releases = 0;
    uint32_t width = 0, height = 0;
    uint64_t completed = 0, fence = 0, targets = 1000;
    bool fail_create = false, fail_size = false, fail_frame = false, ready = true, skip = false;
    KilnResult create_instance(uint32_t w, uint32_t h, uint64_t, uint32_t, uint64_t& instance) override {
        ++creates; width = w; height = h;
        instance = fail_create ? 0 : creates;
        return fail_create ? KILN_ERR_INTERNAL : KILN_OK;
    }
    bool destroy_instance(uint64_t) override { ++destroys; return true; }
    KilnResult set_size(uint64_t, uint32_t w, uint32_t h, std::vector<kpreview::Retiring>& retire) override {
        ++sizes; width = w; height = h;
        retire.push_back({++targets, fence});  // the old size's target, with its last use
        return fail_size ? KILN_ERR_INTERNAL : KILN_OK;
    }
    kpreview::ProducedFrame produce(uint64_t, uint64_t) override {
        ++produces;
        kpreview::ProducedFrame r;
        if (skip) return r.skipped = true, r;
        r.state = fail_frame ? KILN_PREVIEW_FAILED : ready ? KILN_PREVIEW_READY : KILN_PREVIEW_WAITING;
        r.fence = ++fence;
        r.detail = fail_frame ? "fake production failed" : "";
        r.published = !fail_frame && ready;
        r.record.width = width; r.record.height = height; r.record.format = 0x25; r.record.slot = fence & 1;
        return r;
    }
    bool release_target(uint64_t) override { ++releases; return true; }
    bool retire_done(uint64_t value) override { ++polls; return value <= completed; }
};

static KilnPreviewInfo info(kpreview::Core& core, KilnHandle h) {
    KilnPreviewInfo i{}; i.size = sizeof i;
    CHECK(core.info(h, &i) == KILN_OK);
    return i;
}

int main() {
    inputs_contract();
    FakeBackend b;
    kpreview::Core core(&b);
    core.bind(10, 7, 1);
    core.tick(1);
    CHECK(b.creates == 0 && b.produces == 0 && b.polls == 0 && core.demand() == 0);
    KilnHandle h = 0, other = 0;
    CHECK(core.create(1, 0, 10, &h) == KILN_ERR_INVALID_ARGUMENT && h == 0);
    CHECK(core.create(1, 10, 4097, &h) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(core.create(1, 10, 10, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(core.create(1, 100, 200, &h) == KILN_OK);
    CHECK(core.create(2, 40, 50, &other) == KILN_OK);
    CHECK(core.demand() == 2 && b.creates == 0);
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING);
    CHECK(info(core, h).session == 10 && info(core, h).player == 7);
    KilnPreviewInfo short_info{}; short_info.size = sizeof short_info - 1;
    CHECK(core.info(h, &short_info) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(core.info(h, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(core.resize(h, 300, 400) == KILN_OK);
    CHECK(core.resize(h, 500, 600) == KILN_OK);
    CHECK(core.resize(h, 0, 600) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(b.sizes == 0);
    core.tick(2);
    CHECK(b.creates == 2 && b.produces == 2 && b.sizes == 0);
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 2);
    CHECK(info(core, h).width == 500 && info(core, h).height == 600);
    kpreview::PublishedTarget pub;
    CHECK(core.published(h, &pub) == KILN_OK && pub.frame == 2 && pub.format == 0x25);
    CHECK(core.published(h, nullptr) == KILN_ERR_INVALID_ARGUMENT && core.published(999, &pub) == KILN_ERR_NOT_FOUND);
    CHECK(core.resize(h, 700, 800) == KILN_OK);
    CHECK(core.resize(h, 900, 1000) == KILN_OK);
    // 2c: a resize starts new targets at once (production never waits for the whole entry); the replaced target
    // retires through its own fence. Only the last queued size reaches the backend.
    b.ready = false;
    core.tick(3);
    CHECK(b.sizes == 1 && b.produces == 4 && b.width == 900 && b.height == 1000);
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING && core.published(h, &pub) == KILN_ERR_UNAVAILABLE);
    CHECK(core.retiring() == 1 && b.releases == 0);  // still in flight
    b.ready = true;
    b.skip = true;
    core.tick(4);
    CHECK(info(core, h).state == KILN_PREVIEW_WAITING && b.releases == 0);  // a skipped frame changes nothing
    b.skip = false;
    b.completed = b.fence;
    core.tick(5);
    CHECK(b.releases == 1 && core.retiring() == 0);
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 5);
    CHECK(core.published(h, &pub) == KILN_OK && pub.width == 900 && pub.height == 1000 && pub.frame == 5);
    b.skip = true;
    core.tick(6);
    CHECK(info(core, h).state == KILN_PREVIEW_READY && info(core, h).frame == 5);  // READY stays on a skipped frame
    b.skip = false;
    CHECK(core.busy());
    CHECK(core.release(h) == KILN_OK);
    CHECK(core.release(h) == KILN_OK);
    CHECK(info(core, h).state == KILN_PREVIEW_ENDED && info(core, h).reason == KILN_PREVIEW_RELEASED);
    CHECK(core.resize(h, 10, 20) == KILN_ERR_UNAVAILABLE);
    CHECK(core.demand() == 1 && b.destroys == 0);
    CHECK(core.published(h, &pub) == KILN_ERR_UNAVAILABLE);
    core.revoke_owner(2);
    CHECK(core.info(other, &short_info) == KILN_ERR_INVALID_ARGUMENT);
    short_info.size = sizeof short_info;
    CHECK(core.info(other, &short_info) == KILN_ERR_NOT_FOUND);
    CHECK(core.demand() == 0);
    const auto produced = b.produces;
    core.tick(7);
    CHECK(b.destroys == 0 && b.produces == produced);
    b.completed = b.fence;
    core.tick(8);
    CHECK(b.destroys == 2 && b.produces == produced && !core.busy());
    const auto polls = b.polls;
    core.tick(9);
    CHECK(b.polls == polls); // drained, zero demand really does no work

    // Session, world and local-player incarnations each end all handles. Old ones never rebind.
    for (unsigned change = 0; change != 3; ++change) {
        CHECK(core.create(10 + change, 1, 4096, &h) == KILN_OK);
        core.tick(8);
        core.bind(change == 0 ? 11 : 10, change == 1 ? 8 : 7, change == 2 ? 2 : 1);
        CHECK(info(core, h).state == KILN_PREVIEW_ENDED && info(core, h).reason == KILN_PREVIEW_BINDING_CHANGED);
        CHECK(core.demand() == 0);
        core.bind(10, 7, 1);
        CHECK(info(core, h).state == KILN_PREVIEW_ENDED);
        b.completed = b.fence; core.tick(9);
        core.revoke_owner(10 + change);
    }
    // A failed backend is terminal and supplies a diagnostic, not a stale ready frame.
    b.fail_frame = true;
    CHECK(core.create(4, 10, 20, &h) == KILN_OK);
    core.tick(10);
    CHECK(info(core, h).state == KILN_PREVIEW_FAILED && std::strcmp(info(core, h).detail, "fake production failed") == 0);
    CHECK(core.demand() == 0);
    b.completed = b.fence; core.tick(11);
    core.revoke_owner(4);
    b.fail_frame = false; b.fail_create = true;
    CHECK(core.create(40, 10, 20, &h) == KILN_OK);
    core.tick(12);
    CHECK(info(core, h).state == KILN_PREVIEW_FAILED && core.demand() == 0);
    core.revoke_owner(40);
    b.fail_create = false; b.fail_size = true;
    CHECK(core.create(41, 10, 20, &h) == KILN_OK);
    core.tick(13); b.completed = b.fence;
    CHECK(core.resize(h, 20, 30) == KILN_OK);
    core.tick(14);
    CHECK(info(core, h).state == KILN_PREVIEW_FAILED && core.demand() == 0);
    core.tick(15); core.revoke_owner(41);
    b.fail_size = false;
    // 2c: a fault turns the backend off: every live handle FAILS with its text; later creates fail at once; queued
    // retirement still drains.
    KilnHandle a1 = 0, a2 = 0;
    CHECK(core.create(42, 10, 20, &a1) == KILN_OK && core.create(43, 10, 20, &a2) == KILN_OK);
    core.tick(16);
    core.disable("faulted in a test");
    CHECK(core.disabled() && core.demand() == 0);
    CHECK(info(core, a1).state == KILN_PREVIEW_FAILED && std::strcmp(info(core, a2).detail, "faulted in a test") == 0);
    KilnHandle a3 = 0;
    CHECK(core.create(44, 10, 20, &a3) == KILN_OK && info(core, a3).state == KILN_PREVIEW_FAILED && core.demand() == 0);
    const auto produces_off = b.produces;
    b.completed = b.fence;
    core.tick(17);
    CHECK(b.produces == produces_off && !core.busy());
    KilnPreviewStatus off{}; off.size = sizeof off;
    CHECK(core.status(&off) == KILN_OK && off.installed == 1);
    core.revoke_owner(42); core.revoke_owner(43); core.revoke_owner(44);
    // advertise=false (2c): a backend renders, the capability (status.installed) stays off with kNotDrawn.
    FakeBackend quiet;
    kpreview::Core hidden;
    CHECK(hidden.attach(&quiet, false) && !hidden.attach(&quiet, false));
    CHECK(hidden.status(&off) == KILN_OK && off.installed == 0 && std::strcmp(off.detail, kpreview::kNotDrawn) == 0);
    CHECK(hidden.create(1, 5, 5, &h) == KILN_OK && info(hidden, h).state == KILN_PREVIEW_WAITING);
    hidden.end_all(KILN_PREVIEW_ENDED, KILN_PREVIEW_BINDING_CHANGED, "the client session ended");
    CHECK(info(hidden, h).state == KILN_PREVIEW_ENDED && hidden.demand() == 0);
    kpreview::Core late;
    CHECK(late.create(1, 5, 5, &h) == KILN_OK && !late.attach(&quiet, false));  // never under existing handles

    kpreview::Core none;
    CHECK(none.create(0, 100, 100, &h) == KILN_OK); // owner 0 is Kiln's managed UI
    CHECK(info(none, h).state == KILN_PREVIEW_UNAVAILABLE);
    CHECK(std::strcmp(info(none, h).detail, "the character preview backend is not in this build yet") == 0);
    CHECK(none.release(h) == KILN_OK && none.release(h) == KILN_OK && none.demand() == 0);
    CHECK(info(none, h).state == KILN_PREVIEW_ENDED);
    none.revoke_owner(0);
    CHECK(none.create(0, 100, 100, &h) == KILN_ERR_REVOKED);

    // Concurrent callers may enqueue, inspect and retire, but only tick calls the backend.
    kpreview::Core concurrent;
    auto caller = [&] {
        for (int n = 0; n != 100; ++n) {
            KilnHandle x = 0;
            concurrent.create(5, 10, 10, &x);
            concurrent.resize(x, 20, 30);
            KilnPreviewInfo i{}; i.size = sizeof i;
            concurrent.info(x, &i);
            concurrent.release(x); concurrent.release(x);
        }
    };
    std::thread a(caller), c(caller); a.join(); c.join();
    CHECK(concurrent.demand() == 0);
    concurrent.revoke_owner(5);

    // Production service: a genuine UI-image record, but no backend or GPU work.
    const auto* api = kui::preview_table();
    CHECK(api->header.version == 1 && api->header.size == sizeof(KilnPreviewApi));
    KilnPreviewStatus status{}; status.size = sizeof status;
    CHECK(api->status(&status) == KILN_OK && status.installed == 0 && status.live_handles == 0);
    CHECK(api->create(6, 123, 234, &h) == KILN_OK);
    KilnPreviewInfo i{}; i.size = sizeof i;
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_UNAVAILABLE);
    CHECK(std::strcmp(i.detail, "the character preview backend is not in this build yet") == 0);
    KilnHandle image = 0;
    CHECK(api->image(h, &image) == KILN_OK && image != 0 && kui::images.count(image) == 1);
    CHECK(api->image(h, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(api->release(h) == KILN_OK && api->release(h) == KILN_OK);
    CHECK(kui::images.empty());
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_ENDED);
    CHECK(api->image(h, &image) == KILN_OK && image == 0);
    CHECK(api->status(&status) == KILN_OK && status.live_handles == 0);
    CHECK(api->status(nullptr) == KILN_ERR_INVALID_ARGUMENT);
    status.size--;
    CHECK(api->status(&status) == KILN_ERR_INVALID_ARGUMENT);
    status.size = sizeof status;

    // The actual service follows kiln.client's snapshot, world events and native owner revocation too.
    static KilnClientState client_state{};
    static KilnResult client_rc = KILN_OK;  // what kiln.client's state answers
    static KilnClientApi client{};
    static KilnHooksApi hooks{};
    static KilnOwnerRetiringFn revoked = nullptr;
    static KilnWorldEventFn world_event = nullptr;
    static bool feature_enabled = false, on_client = true, world_live = true, lookup_fault = false;
    // sigdb's measured-build qualification as the core answers it ("qualified/<feature>"), and the running exe: the
    // service compiles in no build, so any exe the core qualifies installs and any other does not
    static bool qualified = true, layout_27054636 = false;
    static const char* exe_sha256 = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77";
    static uintptr_t installed_site = 0;
    static KilnMidFn mid_callback = nullptr;
    static void* mid_user = nullptr;
    static unsigned installs = 0, lookups = 0;
    static std::vector<uint8_t> play(0x1134, 0);
    static uint8_t* current_play = play.data();
    static uint32_t prefix_bytes = 0x840;
    client.header = {sizeof client, 1};
    client.state = [](KilnClientState* out) -> KilnResult { *out = client_state; return client_rc; };
    hooks.header = {sizeof hooks, 2};
    hooks.subscribe_owner_retiring = [](KilnOwner, KilnOwnerRetiringFn fn, void*, KilnHandle* out) -> KilnResult {
        revoked = fn; *out = 91; return KILN_OK;
    };
    hooks.mid2 = [](KilnOwner, uintptr_t site, const KilnHookOrder*, KilnMidFn fn, void* user, KilnHandle* out) -> KilnResult {
        installed_site = site; mid_callback = fn; mid_user = user; ++installs; *out = 93; return KILN_OK;
    };
    KilnApi host{}; host.size = sizeof host;
    host.build_info = [](KilnBuildInfo* out) -> KilnResult {
        out->side = KILN_SIDE_CLIENT;
        std::snprintf(out->exe_sha256, sizeof out->exe_sha256, "%s", exe_sha256);
        return KILN_OK;
    };
    host.feature = [](KilnStr name) -> bool {
        const std::string n(name.ptr, name.len);
        return feature_enabled && (n == "ui.character_preview_backend" || (qualified && n == "qualified/ui.character_preview_backend"));
    };
    host.symbol = [](KilnStr name, uintptr_t* out) -> KilnResult {
        *out = std::strcmp(name.ptr, "preview/PredicateResult") == 0 ? 0x140388ef7ull : 0;
        return *out ? KILN_OK : KILN_ERR_NOT_FOUND;
    };
    host.constant = [](KilnStr name, int64_t* out) -> KilnResult {
        const std::pair<const char*, uint32_t> values[] = {
            {"preview/play.prefix", 0x8c0}, {"preview/play.prefix_mask", 0x112c}, {"preview/play.selection_mask", 0x1130},
            {"preview/play.hair_color", 0x1114}, {"preview/play.beard_color", 0x1118}, {"preview/play.setup", 0x1100},
            {"preview/play.prefix_bytes", prefix_bytes}};  // no readable size: the offsets give it (layout_end)
        // client 27054636's capture of the same fields (the play data's fields moved by 8; sigdb, per build)
        const std::pair<const char*, uint32_t> values_27054636[] = {
            {"preview/play.prefix", 0x8c8}, {"preview/play.prefix_mask", 0x1134}, {"preview/play.selection_mask", 0x1138},
            {"preview/play.hair_color", 0x111c}, {"preview/play.beard_color", 0x1120}, {"preview/play.setup", 0x1108},
            {"preview/play.prefix_bytes", prefix_bytes}};
        for (const auto& [key, value] : layout_27054636 ? values_27054636 : values)
            if (std::strcmp(name.ptr, key) == 0) { *out = value; return KILN_OK; }
        return KILN_ERR_NOT_FOUND;
    };
    host.on_world_thread = [](uint32_t kind) -> bool { return kind == KILN_WORLD_CLIENT && on_client; };
    host.world = [](uint32_t kind) -> uintptr_t { return world_live && kind == KILN_WORLD_CLIENT ? 1 : 0; };
    host.singleton = [](uintptr_t world, KilnStr name) -> uintptr_t {
        ++lookups;
        if (lookup_fault) throw 1; // the host Windows shim models the production SEH catch
        return world == 1 && std::strcmp(name.ptr, "G38UiPlayData") == 0 ? reinterpret_cast<uintptr_t>(current_play) : 0;
    };
    host.service = [](KilnStr name, uint32_t) -> const void* {
        if (std::strcmp(name.ptr, KILN_CLIENT_SERVICE) == 0) return &client;
        if (std::strcmp(name.ptr, KILN_HOOKS_SERVICE) == 0) return &hooks;
        return nullptr;
    };
    host.subscribe_world = [](KilnOwner, KilnWorldEventFn fn, void*, KilnHandle* out) -> KilnResult {
        world_event = fn; *out = 92; return KILN_OK;
    };
    kui::preview_ready(&host, 99);
    CHECK(revoked && world_event);
    CHECK(installs == 0); // unresolved/disabled backend-site feature must never patch even the result site
    client_state.session = KILN_SESSION_REMOTE; client_state.client_session = 3;
    client_state.local_player = 17; client_state.generation = 6;
    CHECK(api->create(7, 20, 30, &h) == KILN_OK);
    CHECK(api->info(h, &i) == KILN_OK && i.session == 3 && i.player == 17);
    CHECK(api->resize(h, 30, 40) == KILN_OK);
    client_state.local_player = 18;
    CHECK(api->info(h, &i) == KILN_OK && i.state == KILN_PREVIEW_ENDED && i.player == 17);
    // kiln.client cannot tell the session (KILN_ERR_UNAVAILABLE after Kiln's tick faulted): no world, as in the menu.
    // The binding ends even though the record still names a world: a preview never stays bound to one Kiln cannot see.
    // (Before 0.2.0-dev.32.18 a refused read kept the old binding: this preview stayed open with player 18.)
    KilnHandle unknown = 0;
    CHECK(api->create(9, 20, 30, &unknown) == KILN_OK);
    CHECK(api->info(unknown, &i) == KILN_OK && i.state != KILN_PREVIEW_ENDED && i.session == 3 && i.player == 18);
    client_rc = KILN_ERR_UNAVAILABLE;
    CHECK(api->info(unknown, &i) == KILN_OK && i.state == KILN_PREVIEW_ENDED && i.reason == KILN_PREVIEW_BINDING_CHANGED);
    client_rc = KILN_OK;
    CHECK(api->release(unknown) == KILN_OK);
    CHECK(api->create(8, 40, 50, &other) == KILN_OK);
    CHECK(kui::images.size() == 2);
    revoked(7, nullptr);
    CHECK(kui::images.size() == 1 && api->info(h, &i) == KILN_ERR_NOT_FOUND);
    CHECK(api->release(h) == KILN_OK);
    CHECK(api->create(7, 20, 30, &h) == KILN_ERR_REVOKED && h == 0 && kui::images.size() == 1);
    KilnWorldEvent stopping{}; stopping.kind = KILN_WORLD_CLIENT; stopping.event = KILN_WORLD_STOPPING; stopping.session = 3;
    world_event(&stopping, nullptr);
    CHECK(api->info(other, &i) == KILN_OK && i.state == KILN_PREVIEW_ENDED);
    CHECK(api->image(other, &image) == KILN_OK && image == 0);
    CHECK(api->release(other) == KILN_OK && kui::images.empty());
    CHECK(api->status(&status) == KILN_OK && status.live_handles == 0);

    // No rendering backend: the ONLY installed hook is the producer-local result at +0x97, never the predicate.
    feature_enabled = true;
    // the names resolve, but the core does not qualify this exe (sigdb's qualification names other builds): nothing
    // goes in, not even the producer result hook
    qualified = false;
    kui::preview_ready(&host, 99);
    CHECK(installs == 0);
    qualified = true;
    prefix_bytes = 0x841;
    kui::preview_ready(&host, 99);
    CHECK(installs == 0); // a qualified feature without a safe layout still cannot install
    prefix_bytes = 0x840;
    kui::preview_ready(&host, 99);
    CHECK(installs == 1 && installed_site == 0x140388ef7ull && installed_site != 0x1412219f0ull);
    CHECK(mid_callback && mid_user);
    KilnRegisters regs{};
    std::memset(&regs, 0x5a, sizeof regs);
    regs.rax = 0xfedcba9876543200ull;
    const KilnRegisters untouched = regs;
    mid_callback(&regs, mid_user);
    CHECK(std::memcmp(&regs, &untouched, sizeof regs) == 0);
    CHECK(api->create(20, 20, 30, &h) == KILN_OK);
    mid_callback(&regs, mid_user);
    auto forced = untouched; forced.rax = 0xfedcba9876543201ull;
    CHECK(std::memcmp(&regs, &forced, sizeof regs) == 0); // only AL, including preserving flags and every other register
    CHECK(api->status(&status) == KILN_OK && status.installed == 0); // capability remains false
    for (size_t n = 0; n != 0x840; ++n) play[0x8c0 + n] = static_cast<uint8_t>(n);
    const auto set_play = [&](size_t offset, uint32_t value) { std::memcpy(play.data() + offset, &value, 4); };
    set_play(0x112c, 0x1234); set_play(0x1130, 0x5678); set_play(0x1114, 17); set_play(0x1118, 23);
    kpreview::Inputs captured;
    CHECK(!kui::preview_snapshot(nullptr));
    CHECK(kui::preview_snapshot(&captured));
    CHECK(captured.sequence == 1 && captured.prefix.front() == 0 && captured.prefix.back() == 0x3f);
    CHECK(captured.prefix_mask == 0x1234 && captured.selection_mask == 0x5678 && captured.hair_color == 17 && captured.beard_color == 23);
    CHECK(lookups == 1);
    std::vector<uint8_t> other_play = play;
    other_play[0x8c0] = 73; current_play = other_play.data();
    CHECK(captured.prefix.front() == 0); // old snapshot is owned
    CHECK(kui::preview_snapshot(&captured) && captured.prefix.front() == 73 && captured.sequence == 2 && lookups == 2);
    current_play = nullptr;
    CHECK(!kui::preview_snapshot(&captured) && captured.sequence == 0);
    current_play = play.data(); on_client = false;
    const auto before_wrong_thread = lookups;
    CHECK(!kui::preview_snapshot(&captured) && lookups == before_wrong_thread);
    on_client = true; world_live = false;
    CHECK(!kui::preview_snapshot(&captured) && captured.sequence == 0 && lookups == before_wrong_thread);
    world_live = true; lookup_fault = true;
    CHECK(!kui::preview_snapshot(&captured) && captured.sequence == 0 && captured.prefix.back() == 0);
    lookup_fault = false;
    CHECK(kui::preview_snapshot(&captured) && captured.sequence == 3); // fault never advances sequence or publishes output
    CHECK(api->release(h) == KILN_OK);
    regs = untouched; mid_callback(&regs, mid_user);
    CHECK(std::memcmp(&regs, &untouched, sizeof regs) == 0);
    const auto before_zero = lookups;
    CHECK(!kui::preview_snapshot(&captured) && lookups == before_zero && captured.sequence == 0);
    CHECK(api->create(21, 20, 30, &h) == KILN_OK);
    revoked(21, nullptr);
    regs = untouched; mid_callback(&regs, mid_user);
    CHECK(std::memcmp(&regs, &untouched, sizeof regs) == 0);
    CHECK(api->create(22, 20, 30, &h) == KILN_OK);
    world_event(&stopping, nullptr);
    regs = untouched; mid_callback(&regs, mid_user);
    CHECK(std::memcmp(&regs, &untouched, sizeof regs) == 0);
    CHECK(api->release(h) == KILN_OK);
    CHECK(api->create(23, 20, 30, &h) == KILN_OK);
    ++client_state.local_player;
    CHECK(!kui::preview_snapshot(&captured)); // refresh the binding before reading a replacement player's fields
    regs = untouched; mid_callback(&regs, mid_user);
    CHECK(std::memcmp(&regs, &untouched, sizeof regs) == 0);
    CHECK(api->release(h) == KILN_OK && kui::images.empty());

    // Client 27054636 (another exe the core qualifies): the same service, no build compiled in, reads that build's
    // captured play-data fields (+8), and its readable part is those offsets' end (0x113c).
    exe_sha256 = "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c";
    layout_27054636 = true;
    static std::vector<uint8_t> play_27054636(0x113c, 0);
    for (size_t n = 0; n != 0x840; ++n) play_27054636[0x8c8 + n] = static_cast<uint8_t>(n ^ 0x5a);
    const auto set_new = [&](size_t offset, uint32_t value) { std::memcpy(play_27054636.data() + offset, &value, 4); };
    set_new(0x1134, 0x4321); set_new(0x1138, 0x8765); set_new(0x111c, 71); set_new(0x1120, 32);
    play_27054636[0x1108] = 1;
    current_play = play_27054636.data();
    kui::preview_ready(&host, 99);
    CHECK(installs == 1 && installed_site == 0x140388ef7ull);  // the same result hook, already in (the fake's one site)
    CHECK(api->create(24, 20, 30, &h) == KILN_OK);
    CHECK(kui::preview_snapshot(&captured));
    CHECK(captured.prefix.front() == 0x5a && captured.prefix.back() == static_cast<uint8_t>(0x83f ^ 0x5a) && captured.gender == 1);
    CHECK(captured.prefix_mask == 0x4321 && captured.selection_mask == 0x8765 && captured.hair_color == 71 && captured.beard_color == 32);
    CHECK(api->release(h) == KILN_OK);
    // the same exe once the core no longer qualifies it (a sigdb without its entry): off again
    qualified = false;
    kui::preview_ready(&host, 99);
    CHECK(api->create(25, 20, 30, &h) == KILN_OK);
    CHECK(!kui::preview_snapshot(&captured));
    CHECK(api->release(h) == KILN_OK && kui::images.empty());
    std::printf("character_preview_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
