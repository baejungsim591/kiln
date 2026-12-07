// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui.native_image: Kiln-owned game images for Kiln's own map layers; the client-owned
// kind localRender, schema/registry/localRender.json; DESIGN 8.1 G15)
// kiln.ui.native_image v1 (kiln#184, Kiln-internal: native/core/abi/services/kiln_native_image.h; docs/kiln/render.md
// "Kiln-owned native images (internal)", docs/re/map.md "Kiln-owned native images"). The game side of
// native_images_core.h: every game site from sigdb (feature ui.native_images, client.d/native-images.json), every call
// and read under SEH, nothing hard-coded.
//  - The pump runs on the game's render thread from the character preview's RecordHook link (frame()), for the
//    application whose frame it records: application -> [+ preview/app.target_renderer] renderer ->
//    [+ render/renderer.graph_owner] render-graph owner -> [+ preview/owner.device] device ->
//    [+ render/device.upload_heap] upload heap -> [+ render/heap.limit] its size limit. It calls preview/ImageAllocate
//    (the stock target description at the tile's size, format ui/image.format_rgba8, usage ui/image.usage_tile),
//    ui/ImageUpload and preview/ImageRelease.
//  - resolve runs on the game's main thread inside a UI draw pass (kiln.map's layers): the widget's UI image registry,
//    ui/UiImageRegister once, ui/BindImage on every use. ui_frame() (game.cpp's GameUiFrame hook, after the game's UI
//    frame) calls ui/UiImageUnregister for images going back. A link at ui/UiRegistryDestroy's entry (the app's
//    teardown) forgets that registry's ids.
//  - The clock is kiln.render's gpu_frames (gpu_frames.cpp), the world kiln.client's state.
// A fault in any game call turns native images off for the session (one log line, the capability row lowered).
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>

#include "character_preview_backend.h"
#include "gpu_frames.h"
#include "kiln_hook.hpp"
#include "native_images.h"
#include "native_images_core.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_hooks.h"
#include "services/kiln_render.h"

namespace {
constexpr char kRow[] = "ui.native_images";
constexpr size_t kDescRoom = 0x30;  // kiln-game-value: sigdb preview/image_desc.bytes (checked at ready)
// kiln-game-value: sigdb ui/upload.result_bytes (checked at ready: the game's block must fit, native_images_sigdb_test.py check 7)
constexpr size_t kUploadRoom = 0x80;
// the first three qwords of Upload's result block (its +0, +8 and +0x10): the staging memory, its bytes and the row pitch
struct UploadHead {
    uint8_t* mapped;
    uint64_t bytes, pitch;
};

struct Sites {
    uintptr_t allocate = 0, release = 0, upload = 0, reg = 0, bind = 0, unreg = 0, destroy = 0;
    uint32_t app_target_renderer = 0, renderer_graph_owner = 0, owner_device = 0, device_upload_heap = 0, heap_limit = 0;
    uint32_t scope_node = 0, node_ui = 0, ui_ctx = 0, ctx_kind = 0, ctx_kind_draw = 0, ctx_draw_list = 0;
    uint32_t registry_owner = 0, bind_count = 0, bind_base = 0;
    uint32_t target_flags = 0, format = 0, usage = 0;
    kpreview::TargetLayout target;
};
Sites g_s;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnCapsApi* g_caps = nullptr;
const KilnClientApi* g_client = nullptr;
std::atomic<bool> g_on{false};
std::mutex g_row_mu;  // the row's text; never held across a report
char g_off_why[160] = "";
kiln::MidHook2 g_destroy_hook;

void log_line(int level, const char* text) {
    if (g_api && g_api->log) g_api->log(g_owner, level, KilnStr{text, std::strlen(text)});
}

// ---- guarded game memory and calls (no C++ objects with destructors in these frames: __try) ----
using AllocateFn = void*(__fastcall*)(void* out, void* owner, const void* description);
using ReleaseFn = void(__fastcall*)(void* owner, void* reference);
using UploadFn = void*(__fastcall*)(void* result, void* owner, const void* reference, uint32_t mode, const void* access);
using RegisterFn = uint32_t(__fastcall*)(void* registry, const void* reference, uint64_t origin, uint64_t size, uint8_t bind);
using BindFn = void(__fastcall*)(void* owner, uint32_t slot, const void* reference);
using UnregisterFn = void(__fastcall*)(void* registry, uint32_t id);

bool seh_ptr(uintptr_t at, uintptr_t* out) {
    __try {
        *out = *reinterpret_cast<const uintptr_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = 0;
        return false;
    }
}
bool seh_u32(uintptr_t at, uint32_t* out) {
    __try {
        *out = *reinterpret_cast<const uint32_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = 0;
        return false;
    }
}
bool seh_allocate(uintptr_t fn, uintptr_t owner, const uint8_t* description, knimg::ImageRef* out) {
    __try {
        alignas(16) uint8_t scratch[16] = {};
        const void* made = reinterpret_cast<AllocateFn>(fn)(scratch, reinterpret_cast<void*>(owner), description);
        if (made) std::memcpy(out, made, sizeof *out);  // the stock caller copies the returned reference
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_release(uintptr_t fn, uintptr_t owner, knimg::ImageRef* ref) {
    __try {
        reinterpret_cast<ReleaseFn>(fn)(reinterpret_cast<void*>(owner), ref);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_upload(uintptr_t fn, uintptr_t owner, const knimg::ImageRef* ref, knimg::Mapped* out) {
    __try {
        // Upload fills a whole result block through its first argument, not just the three qwords Kiln reads: on every
        // client build it stores through +0x38 (0x40 bytes: docs/re/map.md section 14). A buffer of the three qwords let
        // those stores run over this frame's saved registers and return address (kiln#184). kUploadRoom is checked
        // against sigdb ui/upload.result_bytes at ready.
        alignas(16) uint8_t result[kUploadRoom] = {};
        UploadHead head;
        alignas(8) uint64_t access = 0x400;  // the game's own callers' access (RE.md 8)
        reinterpret_cast<UploadFn>(fn)(result, reinterpret_cast<void*>(owner), ref, 7, &access);
        std::memcpy(&head, result, sizeof head);
        out->data = head.mapped;
        out->bytes = head.bytes;
        out->pitch = head.pitch;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_register(uintptr_t fn, uintptr_t registry, const knimg::ImageRef* ref, uint64_t size, uint32_t* id) {
    __try {
        *id = reinterpret_cast<RegisterFn>(fn)(reinterpret_cast<void*>(registry), ref, 0, size, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *id = 0;
        return false;
    }
}
bool seh_bind(uintptr_t fn, uintptr_t owner, uint32_t slot, const knimg::ImageRef* ref) {
    __try {
        reinterpret_cast<BindFn>(fn)(reinterpret_cast<void*>(owner), slot, ref);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_unregister(uintptr_t fn, uintptr_t registry, uint32_t id) {
    __try {
        reinterpret_cast<UnregisterFn>(fn)(reinterpret_cast<void*>(registry), id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The game, as the core calls it.
struct GameEngine final : knimg::Engine {
    bool clock(uint64_t* next, uint64_t* completed) override {
        KilnRenderGpuFrames f{};
        f.size = sizeof f;
        if (kui::gpu_frames::query(&f) != KILN_OK || !f.available) return false;
        *next = f.next;
        *completed = f.completed;
        return true;
    }
    knimg::Call allocate(uintptr_t owner, uint32_t width, uint32_t height, knimg::ImageRef* out) override {
        *out = {};
        alignas(8) uint8_t d[kDescRoom];
        kpreview::fill_target_description(d, sizeof d, g_s.target, width, height, 1, g_s.target_flags, 1,
                                          static_cast<uint8_t>(g_s.format), static_cast<uint16_t>(g_s.usage));
        if (!seh_allocate(g_s.allocate, owner, d, out)) return *out = {}, knimg::Call::faulted;
        return out->lo ? knimg::Call::ok : knimg::Call::failed;
    }
    knimg::Call upload(uintptr_t owner, const knimg::ImageRef& ref, knimg::Mapped* out) override {
        *out = {};
        return seh_upload(g_s.upload, owner, &ref, out) ? knimg::Call::ok : knimg::Call::faulted;
    }
    knimg::Call release(uintptr_t owner, knimg::ImageRef* ref) override {
        return seh_release(g_s.release, owner, ref) ? knimg::Call::ok : knimg::Call::faulted;
    }
    // [[[widget + scope.node] + node.ui] + ui.ctx]: a drawing UI context when [ctx + kind] is kind_draw; its draw list
    // [ctx + draw_list]; the registry is the draw list's first qword
    knimg::Call registry(const void* widget, uintptr_t* out) override {
        *out = 0;
        uintptr_t node = 0, ui = 0, ctx = 0, list = 0;
        uint32_t kind = 0;
        const auto w = reinterpret_cast<uintptr_t>(widget);
        if (!seh_ptr(w + g_s.scope_node, &node)) return knimg::Call::faulted;
        if (!node) return knimg::Call::failed;
        if (!seh_ptr(node + g_s.node_ui, &ui)) return knimg::Call::faulted;
        if (!ui) return knimg::Call::failed;
        if (!seh_ptr(ui + g_s.ui_ctx, &ctx)) return knimg::Call::faulted;
        if (!ctx) return knimg::Call::failed;
        if (!seh_u32(ctx + g_s.ctx_kind, &kind)) return knimg::Call::faulted;
        if (kind != g_s.ctx_kind_draw) return knimg::Call::failed;
        if (!seh_ptr(ctx + g_s.ctx_draw_list, &list)) return knimg::Call::faulted;
        if (!list) return knimg::Call::failed;
        if (!seh_ptr(list, out)) return knimg::Call::faulted;
        return *out ? knimg::Call::ok : knimg::Call::failed;
    }
    knimg::Call register_image(uintptr_t registry, const knimg::ImageRef& ref, uint32_t width, uint32_t height,
                               uint32_t* id) override {
        // the size packs the width in the low dword and the height in the high one (docs/re/map.md: RE.md 5 has it the
        // other way round; square tiles do not tell them apart)
        const uint64_t size = (uint64_t{height} << 32) | width;
        if (!seh_register(g_s.reg, registry, &ref, size, id)) return knimg::Call::faulted;
        return *id ? knimg::Call::ok : knimg::Call::failed;
    }
    // as UiImageRegister binds (@ui/UiImageBind): nothing while the registry has no bindless slots
    knimg::Call bind(uintptr_t registry, uint32_t id, const knimg::ImageRef& ref) override {
        uint32_t count = 0, base = 0;
        uintptr_t owner = 0;
        if (!seh_u32(registry + g_s.bind_count, &count)) return knimg::Call::faulted;
        if (!count) return knimg::Call::ok;
        if (!seh_u32(registry + g_s.bind_base, &base) || !seh_ptr(registry + g_s.registry_owner, &owner)) return knimg::Call::faulted;
        if (!owner) return knimg::Call::failed;
        return seh_bind(g_s.bind, owner, base + (id & 0xfffffu), &ref) ? knimg::Call::ok : knimg::Call::faulted;
    }
    knimg::Call unregister(uintptr_t registry, uint32_t id) override {
        return seh_unregister(g_s.unreg, registry, id) ? knimg::Call::ok : knimg::Call::faulted;
    }
    void log(int level, const char* text) override { log_line(level, text); }
};
GameEngine g_engine;
knimg::Core g_core(g_engine);

// The client world now: kiln.client's immutable snapshot (any thread, never a game call); 0 at the menu and loading.
void sync_world() {
    if (!g_client) return;
    KilnClientState s{};
    s.size = sizeof s;
    const bool answered = g_client->state(&s) == KILN_OK;
    const bool in_world = answered && (s.session == KILN_SESSION_HOST || s.session == KILN_SESSION_REMOTE);
    g_core.world(in_world ? s.client_session : 0);
}

void report_row(uint32_t reason, const char* text) {
    if (g_caps && g_caps->report)
        g_caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, KILN_CAP_UNAVAILABLE, reason, KilnStr{text, std::strlen(text)});
}

// A game call faulted (the core is off now): one log line, the row lowered.
void check_fault() {
    char why[160];
    if (!g_core.take_fault(why)) return;
    g_on.store(false, std::memory_order_release);
    {
        std::lock_guard lk(g_row_mu);
        std::snprintf(g_off_why, sizeof g_off_why, "%s", why);
    }
    char line[224];
    std::snprintf(line, sizeof line, "ui: %s", why);
    log_line(KILN_LOG_WARN, line);
    report_row(KILN_CAP_REASON_FAULTED, why);
}

// ---- the table ----
KilnResult KILN_CALL ni_pool_create(KilnOwner owner, KilnHandle* out) { return g_core.pool_create(owner, out); }
KilnResult KILN_CALL ni_pool_destroy(KilnHandle pool) { return g_core.pool_destroy(pool); }
KilnResult KILN_CALL ni_supply(KilnHandle pool, uint64_t key, uint32_t width, uint32_t height, const uint8_t* rgba8, uint32_t stride,
                               uint32_t* status, uint32_t* why) {
    sync_world();
    return g_core.supply(pool, key, width, height, rgba8, stride, status, why);
}
KilnResult KILN_CALL ni_release(KilnHandle pool, uint64_t key) { return g_core.release(pool, key); }
KilnResult KILN_CALL ni_clear(KilnHandle pool) { return g_core.clear(pool); }
KilnResult KILN_CALL ni_resolve(KilnHandle pool, uint64_t key, const void* widget, KilnNativeImageUse* out) {
    const KilnResult r = g_core.resolve(pool, key, widget, out);
    check_fault();
    return r;
}
KilnResult KILN_CALL ni_set_idle(KilnHandle pool, uint32_t idle) { return g_core.set_idle(pool, idle); }
KilnResult KILN_CALL ni_status(KilnHandle pool, KilnNativeImageStatus* out) { return g_core.status(pool, out); }
const KilnNativeImageApi kTable = {{sizeof(KilnNativeImageApi), KILN_NATIVE_IMAGE_VERSION}, &ni_pool_create, &ni_pool_destroy,
                                   &ni_supply, &ni_release, &ni_clear, &ni_resolve, &ni_set_idle, &ni_status};

// ---- observers (no game call) ----
void KILN_CALL on_owner_retiring(KilnOwner owner, void*) { g_core.owner_retiring(owner); }
void KILN_CALL on_world(const KilnWorldEvent* e, void*) {
    if (!e || e->kind != KILN_WORLD_CLIENT) return;
    if (e->event == KILN_WORLD_STOPPING) g_core.world(0);
    else sync_world();
}
void hk_registry_destroy(KilnRegisters& regs) { g_core.registry_destroyed(regs.rcx); }

// ---- sigdb ----
bool sym(const char* name, uintptr_t* out, char (&why)[160]) {
    *out = 0;
    if (g_api->symbol && g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out) return true;
    std::snprintf(why, sizeof why, "%s did not resolve", name);
    return false;
}
bool cst(const char* name, uint32_t* out, char (&why)[160]) {
    int64_t v = 0;
    if (g_api->constant && g_api->constant(KilnStr{name, std::strlen(name)}, &v) == KILN_OK && v >= 0 &&
        static_cast<uint64_t>(v) <= std::numeric_limits<uint32_t>::max()) {
        *out = static_cast<uint32_t>(v);
        return true;
    }
    std::snprintf(why, sizeof why, "%s did not resolve", name);
    return false;
}

// Every name of ui.native_images and the stock target description's layout; false: `why` names the first missing one.
bool resolve(char (&why)[160]) {
    Sites& s = g_s;
    const struct {
        const char* name;
        uintptr_t* to;
    } symbols[] = {{"preview/ImageAllocate", &s.allocate}, {"preview/ImageRelease", &s.release}, {"ui/ImageUpload", &s.upload},
                   {"ui/UiImageRegister", &s.reg},        {"ui/BindImage", &s.bind},           {"ui/UiImageUnregister", &s.unreg},
                   {"ui/UiRegistryDestroy", &s.destroy}};
    for (const auto& n : symbols)
        if (!sym(n.name, n.to, why)) return false;
    const struct {
        const char* name;
        uint32_t* to;
    } constants[] = {{"preview/app.target_renderer", &s.app_target_renderer}, {"render/renderer.graph_owner", &s.renderer_graph_owner},
                     {"preview/owner.device", &s.owner_device},               {"render/device.upload_heap", &s.device_upload_heap},
                     {"render/heap.limit", &s.heap_limit},                    {"ui/scope.node", &s.scope_node},
                     {"ui/node.ui", &s.node_ui},                              {"ui/ui.ctx", &s.ui_ctx},
                     {"ui/ctx.kind", &s.ctx_kind},                            {"ui/ctx.kind_draw", &s.ctx_kind_draw},
                     {"ui/ctx.draw_list", &s.ctx_draw_list},                  {"ui/registry.owner", &s.registry_owner},
                     {"ui/registry.bind_count", &s.bind_count},               {"ui/registry.bind_base", &s.bind_base},
                     {"preview/target.desc_flags", &s.target_flags},          {"ui/image.format_rgba8", &s.format},
                     {"ui/image.usage_tile", &s.usage}};
    for (const auto& n : constants)
        if (!cst(n.name, n.to, why)) return false;
    if (s.format > 0xff || s.usage > 0xffff) return std::snprintf(why, sizeof why, "the image format or usage is out of range"), false;
    uint32_t desc_bytes = 0;
    if (!cst("preview/image_desc.bytes", &desc_bytes, why)) return false;
    if (desc_bytes > kDescRoom) return std::snprintf(why, sizeof why, "preview/image_desc.bytes is larger than Kiln's room"), false;
    uint32_t result_bytes = 0;
    char unresolved[160] = "";
    const bool have_result = cst("ui/upload.result_bytes", &result_bytes, unresolved);
    if (!knimg::upload_room_fits(have_result, result_bytes, kUploadRoom, why)) return false;  // Upload is never called
    kpreview::TargetSlots ts;
    if (!cst("preview/target.desc", &ts.desc, why) || !cst("preview/target.width", &ts.width, why) ||
        !cst("preview/target.height", &ts.height, why) || !cst("preview/target.depth", &ts.depth, why) ||
        !cst("preview/target.flags_at", &ts.flags, why) || !cst("preview/target.kind", &ts.kind, why) ||
        !cst("preview/target.format", &ts.format, why) || !cst("preview/target.usage_at", &ts.usage, why) ||
        !cst("preview/target.zero_q0", &ts.zero_q0, why) || !cst("preview/target.zero_q1", &ts.zero_q1, why) ||
        !cst("preview/target.zero_d", &ts.zero_d, why) || !cst("preview/target.zero_b0", &ts.zero_b0, why) ||
        !cst("preview/target.zero_b1", &ts.zero_b1, why))
        return false;
    size_t extent = 0;
    if (!kpreview::resolve_target_layout(ts, kDescRoom, &s.target, &extent))
        return std::snprintf(why, sizeof why, "the stock target description's layout does not fit"), false;
    return true;
}
}  // namespace

namespace kui::native_images {

const KilnNativeImageApi* table() { return &kTable; }

bool busy() { return g_on.load(std::memory_order_relaxed) && g_core.busy(); }

void frame(uintptr_t app) {
    if (!busy()) return;
    sync_world();
    knimg::Frame f;
    uintptr_t renderer = 0, owner = 0, device = 0, heap = 0;
    // a read that faults or finds nothing is no frame for native images (the device is being made or goes away)
    if (seh_ptr(app + g_s.app_target_renderer, &renderer) && renderer && seh_ptr(renderer + g_s.renderer_graph_owner, &owner) &&
        owner && seh_ptr(owner + g_s.owner_device, &device) && device && seh_ptr(device + g_s.device_upload_heap, &heap) && heap) {
        f.owner = owner;
        uint64_t limit = 0;
        if (seh_ptr(heap + g_s.heap_limit, reinterpret_cast<uintptr_t*>(&limit))) f.heap_limit = limit;
    }
    g_core.pump(f);
    check_fault();
}

void ui_frame() {
    if (!busy()) return;
    g_core.ui_frame();
    check_fault();
}

void ready(const KilnApi* api, KilnOwner owner) {
    if (!api) return;
    g_api = api;
    g_owner = owner;
    const auto service = [&](const char* name, uint32_t version) {
        return api->service ? api->service(KilnStr{name, std::strlen(name)}, version) : nullptr;
    };
    const auto* caps = static_cast<const KilnCapsApi*>(service(KILN_CAPS_SERVICE, 1));
    g_caps = caps && caps->header.size >= offsetof(KilnCapsApi, report) + sizeof(caps->report) ? caps : nullptr;
    const auto* client = static_cast<const KilnClientApi*>(service(KILN_CLIENT_SERVICE, 1));
    if (client && client->header.size >= offsetof(KilnClientApi, state) + sizeof(client->state) && client->state) g_client = client;

    const bool is_client = !(api->size >= offsetof(KilnApi, side) + sizeof(api->side) && api->side) || api->side() == KILN_SIDE_CLIENT;
    char why[160] = "";
    uint32_t reason = KILN_CAP_REASON_NONE;
    bool on = false;
    if (!is_client) {
        reason = KILN_CAP_REASON_WRONG_SIDE;
        std::snprintf(why, sizeof why, "native images are the game client's");
    } else if (!api->feature || !api->feature(KilnStr{kRow, sizeof kRow - 1})) {
        std::snprintf(why, sizeof why, "ui.native_images is off on this game build (its capability row says why)");
    } else if (!api->feature(KilnStr{"render.gpu_frames", 17})) {
        reason = KILN_CAP_REASON_SYMBOL_MISSING;
        std::snprintf(why, sizeof why, "the GPU frame clock (render.gpu_frames) is off on this game build");
    } else if (char miss[160] = ""; !resolve(miss)) {
        reason = KILN_CAP_REASON_SYMBOL_MISSING;
        std::snprintf(why, sizeof why, "%s", miss);
    } else if (char link[160] = ""; !kui::preview_frame_link(link)) {
        reason = KILN_CAP_REASON_FAULTED;
        std::snprintf(why, sizeof why, "the character preview's frame link is not in: %s", link);
    } else if (!g_destroy_hook && !g_destroy_hook.install(api, owner, g_s.destroy, &hk_registry_destroy, "ui/UiRegistryDestroy")) {
        reason = KILN_CAP_REASON_FAULTED;
        std::snprintf(why, sizeof why, "the UI image registry's teardown link could not be installed: %s",
                      g_destroy_hook.error() ? g_destroy_hook.error() : "");
    } else {
        on = true;
    }
    {
        std::lock_guard lk(g_row_mu);
        std::snprintf(g_off_why, sizeof g_off_why, "%s", why);
    }
    g_core.set_available(on, why);
    g_on.store(on, std::memory_order_release);
    // pools are made (and must go with their owner) whether or not images can be
    const auto* hooks = static_cast<const KilnHooksApi*>(service(KILN_HOOKS_SERVICE, 2));
    KilnHandle h = 0;
    if (hooks && hooks->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(hooks->subscribe_owner_retiring) &&
        hooks->subscribe_owner_retiring)
        hooks->subscribe_owner_retiring(owner, &on_owner_retiring, nullptr, &h);
    if (on) {
        if (api->size >= offsetof(KilnApi, subscribe_world) + sizeof(api->subscribe_world) && api->subscribe_world)
            api->subscribe_world(owner, &on_world, nullptr, &h);
        sync_world();
        return;  // the core's own row (available) stands
    }
    if (reason == KILN_CAP_REASON_NONE) return;  // the feature is off: the core's row says why
    char line[224];
    std::snprintf(line, sizeof line, "ui: Kiln's native images are off: %s", why);
    log_line(is_client ? KILN_LOG_WARN : KILN_LOG_DEBUG, line);
    report_row(reason, why);
}

}  // namespace kui::native_images
