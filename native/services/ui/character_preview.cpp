// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.preview's client-only producer result, owned UI play-data snapshot and its own engine preview)
// kiln.preview: contract/lifetime, the game's gear/appearance input refresh (2b), since step 2c Kiln's own preview
// instance per live handle, rendered into Kiln-owned engine targets inside the game's own frame recording, and since
// step 3 the bridge: each published target's VkImage is an external texture of Kiln's overlay (kui::vk, vk_external.h)
// that kiln.ui's image draws (UiDraw.Image, RenderDraw.Image) sample; ui.character_preview reports when that works.
// Static proof of every call, hook site and offset: character_preview_sigdb_test.py (sigdb client.d/character-preview),
// for each client build the feature's qualification names (the addresses below are client 26430625's; every value the
// code uses comes from sigdb per build, preview_qualified_build).
//  - RecordFrame entry (0x140861990): the application in RCX, kept for this call only (thread-local).
//  - RecordHook (+0x5ef, before the frame context load and its finalizer): with work, the application check (R14 ==
//    application + 0x34428) and a live frame context [RBP-0x38], the core retires what is done and, with demand, a
//    ready client and fresh inputs, updates and renders each live preview into its slot target with that context.
//    Never 0x1400fde00, never the finalizer, never the stock preview's options or target.
//  - TeardownHook (ClientTeardown+0x4e6): the client's shutdown destroys its stock preview and the shared services
//    Kiln's instances borrow; Kiln destroys its own instances of that client first.
//  - The draw (the overlay's present thread, inside its frame): a preview's kiln.ui image samples the newest published
//    target's texture, only on the thread that recorded it (the game records, submits and presents a frame in one call
//    on one thread: r167c sections 2-3), and marks that overlay frame its last use; a target is rendered into again or
//    released only after that frame completed.
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>
#include <unordered_map>
#include <vector>
#include "kiln_hook.hpp"
#include "character_preview.h"
#include "character_preview_backend.h"
#include "character_preview_core.h"
#include "gpu_frames.h"
#include "native_images.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_hooks.h"
#include "vk_external.h"

namespace {
std::mutex g_preview_mu; // outer lock: native-image ownership, the core, the backend and every engine call below
kpreview::Core g_previews; // NULL backend until on_ready attaches the engine backend (advertised since step 3)
const KilnClientApi* g_preview_client = nullptr;
const KilnApi* g_preview_api = nullptr;
KilnOwner g_preview_owner = 0;
std::atomic<uint32_t> g_preview_live{0};
std::atomic<bool> g_preview_work{false};       // live handles or queued retirement: the recording hooks do anything
std::atomic<uint64_t> g_preview_refreshes{0};  // forced producer refreshes (2b's result site)
uint64_t g_preview_refresh_floor = 0;          // refreshes when demand last rose from zero (g_preview_mu)
kiln::MidHook2 g_preview_predicate_hook;
kpreview::InputLayout g_preview_inputs;
bool g_preview_inputs_ready = false; // protected by g_preview_mu
uint64_t g_preview_copy_sequence = 0;

// The draw table (step 3): each live preview image's newest published texture, for kiln.ui's image draws on the
// overlay's present thread. g_draw_mu is a leaf; the overlay's lookup and its mark of that texture's last use are one
// step under it, so a target the table no longer names is never newly sampled after the recording hook rebuilt it.
std::mutex g_draw_mu;
std::unordered_map<KilnHandle, uint64_t> g_draw;
std::thread::id g_draw_thread;   // the recording hook's thread: the only one the targets may be sampled on (g_draw_mu)
uint64_t g_draw_gen = 0;         // the core's publish generation g_draw was built from (g_preview_mu)
std::atomic<bool> g_draw_thread_said{false};
uint64_t g_ext_gen = 0;          // the overlay's external-texture generation the handles last saw (g_preview_mu)

// g_preview_mu held.
void sync_draw_locked() {
    const uint64_t gen = g_previews.publish_generation();
    if (gen == g_draw_gen) return;
    g_draw_gen = gen;
    const auto drawn = g_previews.drawn();
    std::lock_guard lk(g_draw_mu);
    g_draw.clear();
    for (const auto& [image, texture] : drawn) g_draw[image] = texture;
}

void update_preview_demand() {
    const uint32_t live = g_previews.demand();
    if (live && !g_preview_live.load(std::memory_order_relaxed))
        g_preview_refresh_floor = g_preview_refreshes.load(std::memory_order_acquire);  // older UI play data is not fresh
    g_preview_live.store(live, std::memory_order_release);
    g_preview_work.store(g_previews.busy(), std::memory_order_release);
    sync_draw_locked();
}

// ui.character_preview (kiln.caps). What on_ready found (g_preview_mu); the row is computed and reported outside
// g_preview_mu (a caps subscriber may call kiln.preview), serialized by g_cap_mu.
const KilnCapsApi* g_caps = nullptr;
std::mutex g_cap_mu;
bool g_cap_client = true, g_cap_sites = false, g_cap_installed = false;
char g_cap_sites_why[160] = "", g_cap_build_why[160] = "";
std::atomic<bool> g_cap_dirty{false};  // a fault turned the backend off: report at the next point outside g_preview_mu

// The first name that did not resolve (on_ready).
bool site_missing(const char* name) {
    if (!*g_cap_sites_why) std::snprintf(g_cap_sites_why, sizeof g_cap_sites_why, "%s did not resolve", name);
    return false;
}

// Installed ONLY at LocalProducer+0x97, after its local-player match and predicate call, before test al,al. Never
// patch the shared predicate, any other caller, HUD-screen selection or stock options/target. With zero demand this
// is one atomic load and no register write. The game's following test instruction sets flags as it always did.
void hk_preview_predicate(KilnRegisters& regs) {
    const uint32_t demand = g_preview_live.load(std::memory_order_acquire);
    if (demand) {
        regs.rax = kpreview::force_result(demand, regs.rax);
        g_preview_refreshes.fetch_add(1, std::memory_order_release);  // the producer refreshes UI play data next
    }
}

bool copy_preview_bytes(void* to, const void* from, size_t bytes) {
    std::memcpy(to, from, bytes);
    return true;
}
// Keep SEH in a leaf without C++ lock guards. This also guards lookup, not merely the final byte copy. A stale or
// unreadable singleton must not publish even a partial snapshot. No game pointer is cached beyond this call.
bool guarded_preview_inputs(const KilnApi* api, const kpreview::InputLayout& layout, uint64_t sequence, kpreview::Inputs* out) {
    __try {
        const uintptr_t world = api->world(KILN_WORLD_CLIENT);
        constexpr char name[] = "G38UiPlayData";
        const uintptr_t play = world ? api->singleton(world, KilnStr{name, sizeof name - 1}) : 0;
        return play && kpreview::copy_inputs(reinterpret_cast<const void*>(play), layout.bytes, layout, sequence, out, &copy_preview_bytes);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = {};
        return false;
    }
}

bool preview_constant(const KilnApi* api, const char* name, uint32_t* out) {
    int64_t value = 0;
    if (api->constant(KilnStr{name, std::strlen(name)}, &value) != KILN_OK || value < 0 ||
        static_cast<uint64_t>(value) > std::numeric_limits<uint32_t>::max()) return site_missing(name);
    *out = static_cast<uint32_t>(value);
    return true;
}
bool preview_symbol(const KilnApi* api, const char* name, uintptr_t* out) {
    *out = 0;
    return (api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out) || site_missing(name);
}

// The executable's identity: a game client. False with the reason in g_cap_build_why.
bool preview_client_build(const KilnApi* api, KilnBuildInfo* build) {
    *build = {};
    build->size = sizeof *build;
    g_cap_build_why[0] = 0;
    if (!api->build_info || api->build_info(build) != KILN_OK) {
        std::snprintf(g_cap_build_why, sizeof g_cap_build_why, "the character preview's executable identity could not be read (KilnApi.build_info)");
        return false;
    }
    if (build->side != KILN_SIDE_CLIENT) {
        g_cap_client = false;
        std::snprintf(g_cap_build_why, sizeof g_cap_build_why, "the character preview draws only in a game client executable");
        return false;
    }
    return true;
}

// Signature resolution can succeed on an unmeasured executable under the runtime's "any" policy. This bridge also
// relies on lifetime contracts read off each measured executable (two engine frames in flight and the frame begin's
// wait, the graphics and present queue, the render-graph owner's fixed texture table, Render's terminal layout), so the
// whole image must be one Kiln measured before even the producer hook goes in, not merely one whose .text has the names.
// Those builds and the values measured on each are sigdb data (ui.character_preview_backend's "qualification", checked
// against each exe by character_preview_sigdb_test.py); the core answers whether this exe is one of them
// (sigdb::qualified through KilnApi.feature "qualified/<feature>": on, not held, and measured). Nothing about a build
// is compiled in here.
bool preview_qualified_build(const KilnApi* api, const KilnBuildInfo& build) {
    constexpr char qualified[] = "qualified/ui.character_preview_backend";
    if (api->feature(KilnStr{qualified, sizeof qualified - 1})) return true;
    std::snprintf(g_cap_build_why, sizeof g_cap_build_why,
                  "the character preview is measured only on the client builds its sigdb definition names; this executable "
                  "(%.8s) is not one of them",
                  build.exe_sha256);
    return false;
}

bool preview_inputs_install(const KilnApi* api, KilnOwner owner, const KilnBuildInfo& build) {
    constexpr char feature[] = "ui.character_preview_backend";
    constexpr char label[] = "preview/PredicateResult";
    if (!api->feature || !api->symbol || !api->constant || !api->feature(KilnStr{feature, sizeof feature - 1})) {
        // the feature's own row says which name failed (sigdb), or that a policy holds it
        KilnCapRow row{};
        row.size = sizeof row;
        if (g_caps && g_caps->find && g_caps->find(KilnStr{feature, sizeof feature - 1}, &row) == KILN_OK && row.text.ptr && row.text.len)
            std::snprintf(g_cap_sites_why, sizeof g_cap_sites_why, "%.*s", static_cast<int>(row.text.len), row.text.ptr);
        else std::snprintf(g_cap_sites_why, sizeof g_cap_sites_why, "off on this build");
        return false;
    }
    if (!preview_qualified_build(api, build)) return false;
    uintptr_t site = 0;
    if (!preview_symbol(api, label, &site)) return false;
    kpreview::InputLayout layout;
    uint32_t prefix_bytes = 0;
    if (!preview_constant(api, "preview/play.prefix", &layout.prefix) || !preview_constant(api, "preview/play.prefix_mask", &layout.prefix_mask) ||
        !preview_constant(api, "preview/play.selection_mask", &layout.selection_mask) || !preview_constant(api, "preview/play.hair_color", &layout.hair_color) ||
        !preview_constant(api, "preview/play.beard_color", &layout.beard_color) || !preview_constant(api, "preview/play.setup", &layout.setup) ||
        !preview_constant(api, "preview/play.prefix_bytes", &prefix_bytes)) return false;
    layout.bytes = kpreview::layout_end(layout);  // the part of the play data read: this build's offsets decide it
    if (prefix_bytes != kpreview::kPrefixBytes || !kpreview::valid_input_layout(layout)) return site_missing("the UI play-data layout");
    g_cap_sites = true;  // so far: the backend's own names come next (preview_backend_resolve)
    if (!g_preview_predicate_hook && !g_preview_predicate_hook.install(api, owner, site, &hk_preview_predicate, label)) {
        if (api->log) {
            const char* error = g_preview_predicate_hook.error();
            api->log(owner, KILN_LOG_WARN, KilnStr{error, std::strlen(error)});
        }
        return false;
    }
    g_preview_inputs = layout;
    return true;
}

void preview_sync() {
    // kiln.client.state is an any-thread immutable snapshot, never a direct engine call. No timer, tick subscription,
    // preview render or allocation exists when no preview is requested; the hooks only load an atomic then.
    if (!g_preview_client) return;
    KilnClientState s{}; s.size = sizeof s;
    // a read kiln.client cannot answer (KILN_ERR_UNAVAILABLE after Kiln's tick faulted) is no world, as the menu is
    const bool answered = g_preview_client->state(&s) == KILN_OK;
    const bool in_world = answered && (s.session == KILN_SESSION_HOST || s.session == KILN_SESSION_REMOTE);
    g_previews.bind(in_world ? s.client_session : 0, in_world ? s.local_player : 0, in_world ? s.generation : 0);
    update_preview_demand();
}

// g_preview_mu held. Main/client thread only. A fresh, completely owned copy under SEH; false leaves it empty.
bool snapshot_locked(kpreview::Inputs* out) {
    *out = {};
    if (!g_preview_live.load(std::memory_order_acquire)) return false;
    const auto* api = g_preview_api;
    if (!g_preview_inputs_ready || !api || api->size < offsetof(KilnApi, on_world_thread) + sizeof(api->on_world_thread) ||
        !api->on_world_thread || !api->on_world_thread(KILN_WORLD_CLIENT) || !api->world || !api->singleton) return false;
    preview_sync();
    if (!g_preview_live.load(std::memory_order_acquire)) return false;
    const uint64_t next = g_preview_copy_sequence + 1;
    if (!guarded_preview_inputs(api, g_preview_inputs, next, out)) return false;
    g_preview_copy_sequence = next;
    return true;
}

// ---------------- step 2c: the engine backend ----------------
// What sigdb found for this build (on_ready, before the game's entry point). Offsets are unsigned displacements.
struct PreviewSites {
    uintptr_t factory = 0, destroy = 0, update = 0, render = 0, allocate = 0, release = 0, owner = 0, format = 0;
    uintptr_t pending = 0, size = 0, format_of = 0, factory_size = 0, ui_context = 0;
    uintptr_t record_entry = 0, record_hook = 0, teardown_hook = 0;
    uintptr_t vulkan_vtable = 0;  // step 3: the Vulkan backend's vtable
    int32_t context = 0;  // the frame context's RBP displacement (-0x38)
    uint32_t app_options = 0, app_client_host = 0, client_host_client = 0, client_ready = 0, client_started = 0,
             client_preview = 0, client_time = 0, client_time_prev = 0, client_resources = 0, client_renderer = 0,
             client_shared = 0, client_color_helper = 0, app_target_renderer = 0, ui_bundle = 0, bundle_full = 0,
             ui_resource_slot = 0, resources_directory = 0, resources_scene = 0, resources_post = 0, target_flags = 0,
             target_usage = 0, instance_recorded = 0;
    // step 3: reference -> texture -> VkImage (sigdb preview/owner.*, device.backend, backend.vulkan, vulkan.device,
    // texture.*)
    uint32_t owner_device = 0, owner_textures = 0, device_backend = 0, backend_vulkan = 0, vulkan_device = 0,
             texture_width = 0, texture_height = 0, texture_layers = 0, texture_type = 0, texture_format = 0,
             texture_samples = 0, texture_mips = 0, texture_usage = 0, texture_image = 0, format_max = 0;
    float degrees_to_radians = 0.0f;
    // since 0.2.0-dev.32.16: the stock factory call's config and result and the stock target description, laid out as
    // this build's code lays them out (sigdb preview/factory.*, preview/target.*; character_preview_backend.h)
    kpreview::FactoryLayout factory_layout;
    kpreview::TargetLayout target_layout;
};
PreviewSites g_sites;
// Kiln's copies of the stock blocks, with room to spare: what this build's code uses (26430625 to 27093864: the config
// through +0x28, the result through +0x10, the description through +0x2e) is captured and checked to fit at install.
constexpr size_t kConfigRoom = 0x30;  // kiln-game-value: sigdb preview/factory.flag (the config's last field; checked to fit)
constexpr size_t kResultRoom = 0x20;  // kiln-game-value: sigdb preview/factory.made (the result's last field; checked to fit)
constexpr size_t kTargetRoom = 0x30;  // kiln-game-value: sigdb preview/target.zero_b1 (the description's last store; checked to fit)

using FactoryFn = void*(__fastcall*)(void* result, void* allocator, const void* config);
using DestroyFn = void(__fastcall*)(void* allocator, void* preview);
using UpdateFn = void(__fastcall*)(void* preview, const void* options, int64_t now, int64_t elapsed);
using RenderFn = void(__fastcall*)(void* preview, void* target, uint64_t optional, void* context, const void* options);
using AllocateFn = void*(__fastcall*)(void* out, void* owner, const void* description);
using ReleaseFn = void(__fastcall*)(void* owner, void* reference);
using RendererFn = void*(__fastcall*)(void* renderer);
using FormatFn = uint8_t(__fastcall*)(void* renderer);
using PendingFn = bool(__fastcall*)(const void* reference);
using SizeFn = uint64_t(__fastcall*)(const void* reference);
using FormatOfFn = uint8_t(__fastcall*)(const void* reference);

// ---- guarded game memory and calls (no C++ objects with destructors in these frames: __try) ----
bool seh_ptr(uintptr_t at, uintptr_t* out) {
    __try {
        *out = *reinterpret_cast<const uintptr_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = 0;
        return false;
    }
}
bool seh_copy(void* to, uintptr_t from, size_t bytes) {
    __try {
        std::memcpy(to, reinterpret_cast<const void*>(from), bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_factory(uintptr_t fn, void* result, uintptr_t allocator, const void* config) {
    __try {
        reinterpret_cast<FactoryFn>(fn)(result, reinterpret_cast<void*>(allocator), config);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_destroy(uintptr_t fn, uintptr_t allocator, uintptr_t preview) {
    __try {
        reinterpret_cast<DestroyFn>(fn)(reinterpret_cast<void*>(allocator), reinterpret_cast<void*>(preview));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_update(uintptr_t fn, uintptr_t preview, const void* options, int64_t now, int64_t elapsed) {
    __try {
        reinterpret_cast<UpdateFn>(fn)(reinterpret_cast<void*>(preview), options, now, elapsed);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_render(uintptr_t fn, uintptr_t preview, void* target, uintptr_t context, const void* options,
                uint32_t recorded_offset, bool* recorded) {
    __try {
        // Render's resource/revision early exits leave this byte unchanged. It is only an output (Factory clears it;
        // Render+0x6f0..+0x6f9 sets it iff the inner recorder returned 0x7ff). Reset Kiln's OWN instance so a previous
        // success cannot certify a skipped render, then inspect this call's result. ImagePending is allocation only.
        auto* done = reinterpret_cast<uint8_t*>(preview + recorded_offset);
        *done = 0;
        reinterpret_cast<RenderFn>(fn)(reinterpret_cast<void*>(preview), target, 0, reinterpret_cast<void*>(context), options);
        *recorded = *done == 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_renderer(uintptr_t owner_fn, uintptr_t format_fn, uintptr_t renderer, uintptr_t* owner, uint8_t* format) {
    __try {
        *owner = reinterpret_cast<uintptr_t>(reinterpret_cast<RendererFn>(owner_fn)(reinterpret_cast<void*>(renderer)));
        if (format) *format = reinterpret_cast<FormatFn>(format_fn)(reinterpret_cast<void*>(renderer));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_allocate(uintptr_t fn, uintptr_t owner, const uint8_t* description, kpreview::ImageRef* out) {
    __try {
        alignas(16) uint8_t scratch[16] = {};
        const void* made = reinterpret_cast<AllocateFn>(fn)(scratch, reinterpret_cast<void*>(owner), description);
        if (made) std::memcpy(out, made, sizeof *out);  // the stock caller copies the returned reference
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_release(uintptr_t fn, uintptr_t owner, kpreview::ImageRef* ref) {
    __try {
        reinterpret_cast<ReleaseFn>(fn)(reinterpret_cast<void*>(owner), ref);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_published(const PreviewSites& s, const kpreview::ImageRef* ref, bool* pending, uint64_t* size, uint8_t* format) {
    __try {
        *pending = reinterpret_cast<PendingFn>(s.pending)(ref);
        if (!*pending) {
            *size = reinterpret_cast<SizeFn>(s.size)(ref);
            *format = reinterpret_cast<FormatOfFn>(s.format_of)(ref);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Step 3: reference -> render-graph owner's texture -> the Vulkan backend's texture object (character_preview_sigdb_test.py
// INSTRUCTIONS_3). vtable_ok: the owner's device's backend is the Vulkan backend (its vtable). Reads only.
bool seh_texture(const PreviewSites& s, const kpreview::ImageRef& ref, kpreview::TextureFacts* f, bool* vtable_ok) {
    __try {
        *vtable_ok = false;
        const uintptr_t owner = static_cast<uintptr_t>(ref.lo);
        const auto index = static_cast<uint32_t>(ref.hi);
        if (!owner || (index & 0x0f000000u) || index > 0xffffu) return true;  // an allocate reference: a u16, no flags
        const uintptr_t device = *reinterpret_cast<const uintptr_t*>(owner + s.owner_device);
        const uintptr_t backend = device ? *reinterpret_cast<const uintptr_t*>(device + s.device_backend) : 0;
        if (!backend || *reinterpret_cast<const uintptr_t*>(backend) != s.vulkan_vtable) return true;
        *vtable_ok = true;
        f->device = *reinterpret_cast<const uint64_t*>(backend + s.backend_vulkan + s.vulkan_device);
        const uintptr_t table = *reinterpret_cast<const uintptr_t*>(owner + s.owner_textures);
        const uintptr_t texture = table ? *reinterpret_cast<const uintptr_t*>(table + 8 * static_cast<uintptr_t>(index)) : 0;
        if (!texture) return true;
        const auto* t = reinterpret_cast<const uint8_t*>(texture);
        std::memcpy(&f->image, t + s.texture_image, 8);
        std::memcpy(&f->width, t + s.texture_width, 4);
        std::memcpy(&f->height, t + s.texture_height, 4);
        uint16_t layers = 0;
        std::memcpy(&layers, t + s.texture_layers, 2);
        f->layers = layers;
        f->type = t[s.texture_type];
        f->format = t[s.texture_format];
        f->samples = t[s.texture_samples];
        f->mips = t[s.texture_mips];
        f->usage = t[s.texture_usage];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *f = {};
        return false;
    }
}

// The client's functions, each under its guard. A read of C's fields that faults is the engine's refusal (failed),
// not a fault of a call; a call that faults turns the backend off.
struct GameEngine final : kpreview::Engine {
    using Call = kpreview::Call;
    Call create(uintptr_t client, uintptr_t* preview) override {
        *preview = 0;
        const auto& s = g_sites;
        uintptr_t allocator = 0, resources = 0, renderer = 0, shared = 0, color_helper = 0;
        uint64_t size = 0;
        if (!seh_ptr(client, &allocator) || !seh_ptr(client + s.client_resources, &resources) ||
            !seh_ptr(client + s.client_renderer, &renderer) || !seh_ptr(client + s.client_shared, &shared) ||
            !seh_ptr(client + s.client_color_helper, &color_helper) || !seh_copy(&size, s.factory_size, 8))
            return Call::failed;
        if (!allocator || !resources || !renderer || !color_helper) return Call::failed;
        // the config and the result where this build's stock call has them (s.factory_layout, checked at install)
        const kpreview::FactoryLayout& l = s.factory_layout;
        alignas(16) uint8_t config[kConfigRoom];
        kpreview::fill_factory_config(config, sizeof config, l, resources, renderer, shared, color_helper, size);
        alignas(16) uint8_t result[kResultRoom] = {};
        if (!seh_factory(s.factory, result, allocator, config)) return Call::faulted;
        uintptr_t made = 0;
        std::memcpy(&made, result + l.made, sizeof made);
        if (result[l.status] != 0 || !made) return Call::failed;  // status 0x4f etc.: the factory's own refusal
        *preview = made;
        return Call::ok;
    }
    Call destroy(uintptr_t client, uintptr_t preview) override {
        uintptr_t allocator = 0;
        if (!seh_ptr(client, &allocator) || !allocator) return Call::failed;
        return seh_destroy(g_sites.destroy, allocator, preview) ? Call::ok : Call::faulted;
    }
    Call allocate(uintptr_t app, uint32_t width, uint32_t height, kpreview::ImageRef* out) override {
        *out = {};
        const auto& s = g_sites;
        uintptr_t renderer = 0, owner = 0;
        uint8_t format = 0;
        if (!seh_ptr(app + s.app_target_renderer, &renderer) || !renderer) return Call::failed;
        if (!seh_renderer(s.owner, s.format, renderer, &owner, &format)) return Call::faulted;
        if (!owner) return Call::failed;
        // The stock target description (0x140858710+0xdc..+0x117) where this build's stock call lays it out
        // (s.target_layout, checked at install), at Kiln's size: depth 1, the stock flags, byte 1, the renderer's format
        // and usage 0x4c (no transfer source).
        alignas(8) uint8_t d[kTargetRoom];
        kpreview::fill_target_description(d, sizeof d, s.target_layout, width, height, 1, s.target_flags, 1, format,
                                          static_cast<uint16_t>(s.target_usage));
        if (!seh_allocate(s.allocate, owner, d, out)) return *out = {}, Call::faulted;
        return out->lo ? Call::ok : Call::failed;
    }
    Call release(uintptr_t app, kpreview::ImageRef* ref) override {
        const auto& s = g_sites;
        uintptr_t renderer = 0, owner = 0;
        if (!seh_ptr(app + s.app_target_renderer, &renderer) || !renderer) return Call::failed;
        if (!seh_renderer(s.owner, 0, renderer, &owner, nullptr)) return Call::faulted;
        if (!owner) return Call::failed;
        return seh_release(s.release, owner, ref) ? Call::ok : Call::faulted;
    }
    Call update(uintptr_t preview, const kpreview::Options& options, int64_t now, int64_t elapsed) override {
        return seh_update(g_sites.update, preview, options.data(), now, elapsed) ? Call::ok : Call::faulted;
    }
    Call render(uintptr_t preview, const kpreview::ImageRef& target, uintptr_t context, const kpreview::Options& options) override {
        kpreview::ImageRef copy = target;  // the stock caller passes a copy of its reference (RecordFrame+0x462)
        bool recorded = false;
        if (!seh_render(g_sites.render, preview, &copy, context, options.data(), g_sites.instance_recorded, &recorded)) return Call::faulted;
        return recorded ? Call::ok : Call::failed;
    }
    Call published(const kpreview::ImageRef& target, kpreview::PublishedTarget* out) override {
        bool pending = true;
        uint64_t size = 0;
        uint8_t format = 0;
        if (!seh_published(g_sites, &target, &pending, &size, &format)) return Call::faulted;
        if (pending) return Call::failed;
        out->width = static_cast<uint32_t>(size);
        out->height = static_cast<uint32_t>(size >> 32);
        out->format = format;
        return Call::ok;
    }
    Call texture(const kpreview::ImageRef& target, kpreview::TextureFacts* out, const char** why) override {
        *out = {};
        bool vulkan = false;
        if (!seh_texture(g_sites, target, out, &vulkan)) {
            *out = {};
            *why = "the preview target's Vulkan image could not be read";
            return Call::failed;  // a read, not a call: the engine's refusal
        }
        if (!vulkan) {
            *why = "the game's graphics device for the preview target is not its Vulkan backend";
            return Call::failed;
        }
        return Call::ok;
    }
};
GameEngine g_engine;

// The overlay's external textures (vk.cpp). The view is Kiln's own: 2D, the engine format (= VkFormat), identity
// swizzle, the one mip level and layer; sampled in SHADER_READ_ONLY_OPTIMAL, where Render leaves its target (r167c).
struct OverlayBridge final : kpreview::Bridge {
    uint64_t add(const kpreview::TextureFacts& f) override {
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = reinterpret_cast<VkImage>(f.image);
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = static_cast<VkFormat>(f.format);
        vi.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY};
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return kui::vk::register_external_image(vi.image, vi, vi.format, VkExtent2D{f.width, f.height},
                                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, reinterpret_cast<VkDevice>(f.device));
    }
    void release(uint64_t texture) override { kui::vk::release_external(texture); }
    uint32_t state(uint64_t texture, char (*why)[112]) override { return static_cast<uint32_t>(kui::vk::external_state(texture, why)); }
    bool idle(uint64_t texture) override { return kui::vk::external_idle(texture); }
    bool gone(uint64_t texture) override { return kui::vk::external_gone(texture); }
};
static_assert(static_cast<uint32_t>(kui::vkext::State::pending) == kpreview::kTexPending &&
              static_cast<uint32_t>(kui::vkext::State::ready) == kpreview::kTexReady &&
              static_cast<uint32_t>(kui::vkext::State::failed) == kpreview::kTexFailed &&
              static_cast<uint32_t>(kui::vkext::State::dropped) == kpreview::kTexDropped);
OverlayBridge g_bridge;
kpreview::Backend* g_backend = nullptr;  // process lifetime once attached (never destroyed: no implicit release)
kiln::MidHook2 g_record_entry_hook, g_record_hook, g_teardown_hook;
uint32_t g_epoch = 0;  // RecordHook frames that did preview work (g_preview_mu)
thread_local uintptr_t t_record_app = 0;

// The client C behind the application, only while C's stock preview lives (its shared services exist).
struct ClientView {
    uintptr_t client = 0;
    bool ready = false;
    int64_t now = 0, previous = 0;
};
ClientView read_client(uintptr_t app) {
    const auto& s = g_sites;
    ClientView v;
    uintptr_t host = 0, client = 0, stock = 0, ready = 0, started = 0;
    if (!seh_ptr(app + s.app_client_host, &host) || !host || !seh_ptr(host + s.client_host_client, &client) || !client ||
        !seh_ptr(client + s.client_preview, &stock) || !stock) return v;
    v.client = client;
    v.ready = seh_ptr(client + s.client_ready, &ready) && ready && seh_ptr(client + s.client_started, &started) && started &&
              seh_copy(&v.now, client + s.client_time, 8) && seh_copy(&v.previous, client + s.client_time_prev, 8);
    return v;
}
bool read_camera(kpreview::Camera* out) {
    const auto& s = g_sites;
    uintptr_t ui = 0, bundle = 0;
    float raw[7] = {};
    if (!seh_ptr(s.ui_context, &ui) || !ui || !seh_ptr(ui + s.ui_bundle, &bundle) || !bundle ||
        !seh_copy(raw, bundle + s.bundle_full, sizeof raw)) return false;
    for (const float f : raw) if (!std::isfinite(f)) return false;
    *out = kpreview::camera_from_view(raw, s.degrees_to_radians);
    return true;
}
bool read_scene_refs(kpreview::SceneRefs* out) {
    const auto& s = g_sites;
    uintptr_t ui = 0, slot = 0, owner = 0, directory = 0;
    if (!seh_ptr(s.ui_context, &ui) || !ui || !seh_ptr(ui + s.ui_resource_slot, &slot) || !slot || !seh_ptr(slot, &owner) ||
        !owner || !seh_ptr(owner + s.resources_directory, &directory) || !directory) return false;
    if (!seh_copy(out->scene.data(), directory + s.resources_scene, 16) || !seh_copy(out->post.data(), directory + s.resources_post, 16))
        return false;
    return kpreview::initialized(out->scene) && kpreview::initialized(out->post);  // copied from loaded resources only
}

void preview_check_fault() {
    char why[128];
    if (!g_backend || !g_backend->take_fault(why)) return;
    g_previews.disable(why);
    g_cap_dirty.store(true, std::memory_order_release);
    if (g_preview_api && g_preview_api->log) g_preview_api->log(g_preview_owner, KILN_LOG_ERROR, KilnStr{why, std::strlen(why)});
}

// Step 3, each recording stage (g_preview_mu): the overlay's drawing went off for the session -> every handle FAILS with
// why; it dropped its textures (the swapchain was recreated, its device went) -> READY handles wait for their next
// frame, whose publication registers the target's image again.
void preview_overlay_locked() {
    char why[160] = "";
    if (kui::vk::overlay_vk_state(&why) == 2 && !g_previews.disabled()) {
        char text[128];
        std::snprintf(text, sizeof text, "Kiln's overlay does not draw in this session: %.80s", why);
        g_previews.disable(text);
        g_cap_dirty.store(true, std::memory_order_release);
    }
    const uint64_t gen = kui::vk::external_generation();
    if (gen != g_ext_gen) {
        g_ext_gen = gen;
        g_previews.wait_all(kpreview::kRedrawn);
    }
}

// The capability row from what is known now; never under g_preview_mu.
void report_capability_now() {
    std::lock_guard cap(g_cap_mu);
    if (!g_caps || !g_caps->report) return;
    kpreview::CapabilityInput in;
    char fault[128] = "";
    {
        std::lock_guard lock(g_preview_mu);
        in.client = g_cap_client;
        in.build_problem = *g_cap_build_why ? g_cap_build_why : nullptr;
        in.sites = g_cap_sites;
        in.sites_why = g_cap_sites_why;
        in.installed = g_cap_installed;
        if (g_previews.disabled_why(fault)) in.fault = fault;
    }
    char overlay_why[160] = "";
    in.overlay = kui::vk::overlay_vk_state(&overlay_why);
    in.overlay_why = overlay_why;
    const kpreview::CapabilityRow row = kpreview::capability_row(in);
    constexpr char name[] = "ui.character_preview";
    g_caps->report(g_preview_owner, KilnStr{name, sizeof name - 1}, row.state, row.reason, KilnStr{row.text, std::strlen(row.text)});
}
void report_capability_if_dirty() {
    if (g_cap_dirty.exchange(false, std::memory_order_acq_rel)) report_capability_now();
}
// vk.cpp, outside its locks, after the overlay's Vulkan state or its textures changed: the handles follow at once (the
// recording hook does the same each frame), then the capability.
void on_overlay_changed() {
    {
        std::lock_guard lock(g_preview_mu);
        if (g_backend) {
            preview_overlay_locked();
            update_preview_demand();
        }
    }
    g_cap_dirty.store(false, std::memory_order_relaxed);
    report_capability_now();
}

// RecordHook with work, a checked application and a live frame context: one recording stage.
void preview_frame(uintptr_t app, uintptr_t context) {
    std::lock_guard lock(g_preview_mu);
    if (!g_backend) return;
    preview_sync();
    kpreview::FrameState f;
    f.app = app;
    f.context = context;
    if (++g_epoch == 0) g_epoch = 1;
    f.clock.epoch = g_epoch;
    f.clock.presents = static_cast<uint32_t>(kui::vk_presents());
    const ClientView c = read_client(app);
    f.client = c.client;
    f.ready = c.ready;
    f.now = c.now;
    f.previous = c.previous;
    const bool fresh = g_preview_refreshes.load(std::memory_order_acquire) > g_preview_refresh_floor;
    preview_overlay_locked();
    {
        std::lock_guard lk(g_draw_mu);
        g_draw_thread = std::this_thread::get_id();
    }
    if (g_previews.demand() && f.ready && !g_backend->disabled() && !g_previews.disabled())
        f.inputs = fresh && snapshot_locked(&f.in) && read_camera(&f.camera) && read_scene_refs(&f.refs);
    g_backend->begin_frame(f);
    g_previews.drain();
    if (f.inputs) g_previews.produce_all(f.clock.epoch);
    g_backend->end_frame();
    preview_check_fault();
    update_preview_demand();
}

void hk_record_entry(KilnRegisters& regs) {
    kui::gpu_frames::note_application(regs.rcx);  // kiln.render's GPU frame clock reaches the graphics device from it
    // the preview's work, or Kiln's native images' pump (kiln.ui.native_image, native_images.cpp)
    const bool work = g_preview_work.load(std::memory_order_relaxed) || kui::native_images::busy();
    t_record_app = work ? regs.rcx : 0;
}
void hk_record_hook(KilnRegisters& regs) {
    const uintptr_t app = t_record_app;
    t_record_app = 0;
    if (!app) return;
    if (regs.r14 != app + g_sites.app_options) return;  // not this call's application (static: R14 = app+0x34428)
    kui::native_images::frame(app);  // its own lock and guards; nothing when it has no pools or images
    if (!g_preview_work.load(std::memory_order_acquire)) return;
    uintptr_t context = 0;
    if (!seh_ptr(regs.rbp + static_cast<intptr_t>(g_sites.context), &context) || !context) return;
    preview_frame(app, context);
    report_capability_if_dirty();
}
void hk_teardown(KilnRegisters& regs) {
    if (!g_preview_work.load(std::memory_order_acquire)) return;
    {
        std::lock_guard lock(g_preview_mu);
        if (!g_backend || !g_backend->live_engine_previews()) return;
        g_previews.end_all(KILN_PREVIEW_ENDED, KILN_PREVIEW_BINDING_CHANGED, "the client session ended");
        g_backend->teardown(regs.r14);
        preview_check_fault();
        update_preview_demand();
    }
    report_capability_if_dirty();
}

bool preview_backend_resolve(const KilnApi* api, kpreview::DescriptionConstants* k) {
    auto& s = g_sites;
    const auto sym = [&](const char* n, uintptr_t* out) { return preview_symbol(api, n, out); };
    const auto cst = [&](const char* n, uint32_t* out) { return preview_constant(api, n, out); };
    if (!sym("preview/Factory", &s.factory) || !sym("preview/Destroy", &s.destroy) || !sym("preview/Update", &s.update) ||
        !sym("preview/Render", &s.render) || !sym("preview/ImageAllocate", &s.allocate) || !sym("preview/ImageRelease", &s.release) ||
        !sym("preview/RenderGraphOwner", &s.owner) || !sym("preview/ImageFormat", &s.format) || !sym("preview/ImagePending", &s.pending) ||
        !sym("preview/ImageSize", &s.size) || !sym("preview/ImageFormatOf", &s.format_of) || !sym("preview/FactorySize", &s.factory_size) ||
        !sym("preview/UiContext", &s.ui_context) || !sym("preview/RecordFrame", &s.record_entry) ||
        !sym("preview/RecordHook", &s.record_hook) || !sym("preview/TeardownHook", &s.teardown_hook)) return false;
    uint32_t disp8 = 0, valid = 0, snapshot = 0, payload = 0;
    if (!cst("preview/frame.context.disp8", &disp8) || disp8 > 0xff || !cst("preview/app.options", &s.app_options) ||
        !cst("preview/app.client_host", &s.app_client_host) || !cst("preview/client_host.client", &s.client_host_client) ||
        !cst("preview/client.ready", &s.client_ready) || !cst("preview/client.started", &s.client_started) ||
        !cst("preview/client.preview", &s.client_preview) || !cst("preview/client.time", &s.client_time) ||
        !cst("preview/client.time_prev", &s.client_time_prev) || !cst("preview/client.resources", &s.client_resources) ||
        !cst("preview/client.renderer", &s.client_renderer) || !cst("preview/client.shared", &s.client_shared) ||
        !cst("preview/client.color_helper", &s.client_color_helper) || !cst("preview/app.target_renderer", &s.app_target_renderer) ||
        !cst("preview/ui.bundle", &s.ui_bundle) || !cst("preview/bundle.full", &s.bundle_full) ||
        !cst("preview/ui.resource_slot", &s.ui_resource_slot) || !cst("preview/resources.directory", &s.resources_directory) ||
        !cst("preview/resources.scene", &s.resources_scene) || !cst("preview/resources.post", &s.resources_post) ||
        !cst("preview/target.desc_flags", &s.target_flags) || !cst("preview/target.usage", &s.target_usage) || s.target_usage > 0xffff ||
        !cst("preview/instance.recorded", &s.instance_recorded) || s.instance_recorded != 0x508 ||
        !cst("preview/options.valid", &valid) || !cst("preview/options.snapshot_bytes", &snapshot) ||
        !cst("preview/description.bytes", &payload)) return false;
    // Kiln's options record has the proven layout of this build, or the backend stays off.
    if (valid != kpreview::OptionsLayout::valid || payload != kpreview::OptionsLayout::valid || snapshot != kpreview::OptionsLayout::bytes)
        return site_missing("the options record layout");
    s.context = static_cast<int8_t>(static_cast<uint8_t>(disp8));  // mov rcx,[rbp+disp8]: signed (0xc8 = -0x38)
    if (s.context >= 0) return site_missing("preview/frame.context.disp8");
    // The build's constant data, checked against sigdb's statically proven values (.rdata is not scanned at runtime).
    char text[37] = {};
    uintptr_t at = 0;
    uint32_t word = 0, hash = 0;
    kpreview::Guid parsed{};
    if (!sym("preview/AnimationGuidText", &at) || !seh_copy(text, at, 36) || !kpreview::parse_engine_guid(text, 36, &k->animation))
        return site_missing("preview/AnimationGuidText");
    for (int n = 0; n != 4; ++n) {
        char name[40];
        std::snprintf(name, sizeof name, "preview/AnimationGuid.word%d", n);
        if (!cst(name, &word) || std::memcmp(k->animation.data() + 4 * n, &word, 4) != 0) return site_missing(name);
    }
    for (int g = 0; g != 2; ++g) {
        kpreview::Guid& out = g ? k->gender1 : k->gender0;
        char name[40];
        std::snprintf(name, sizeof name, "preview/Gender%dGuid", g);
        if (!sym(name, &at) || !seh_copy(out.data(), at, 16)) return site_missing(name);
        for (int n = 0; n != 4; ++n) {
            std::snprintf(name, sizeof name, "preview/Gender%dGuid.word%d", g, n);
            if (!cst(name, &word) || std::memcmp(out.data() + 4 * n, &word, 4) != 0) return site_missing(name);
        }
    }
    if (!sym("preview/HashGuidText", &at) || !seh_copy(text, at, 36) || !kpreview::parse_engine_guid(text, 36, &parsed) ||
        !cst("preview/description.guid_hash", &hash) || kpreview::engine_guid_hash(parsed) != hash) return site_missing("preview/HashGuidText");
    k->hash = hash;
    uintptr_t d2r_at = 0;
    if (!sym("preview/DegreesToRadians", &d2r_at) || !seh_copy(&s.degrees_to_radians, d2r_at, 4) ||
        s.degrees_to_radians != static_cast<float>(3.14159265358979323846 / 180.0)) return site_missing("preview/DegreesToRadians");
    // Step 3: an engine reference's texture and the Vulkan image behind it (the bridge's names).
    if (!sym("preview/VulkanBackendVtable", &s.vulkan_vtable) || !cst("preview/owner.device", &s.owner_device) ||
        !cst("preview/owner.textures", &s.owner_textures) || !cst("preview/device.backend", &s.device_backend) ||
        !cst("preview/backend.vulkan", &s.backend_vulkan) || !cst("preview/vulkan.device", &s.vulkan_device) ||
        !cst("preview/texture.width", &s.texture_width) || !cst("preview/texture.height", &s.texture_height) ||
        !cst("preview/texture.layers", &s.texture_layers) || !cst("preview/texture.type", &s.texture_type) ||
        !cst("preview/texture.format", &s.texture_format) || !cst("preview/texture.samples", &s.texture_samples) ||
        !cst("preview/texture.mips", &s.texture_mips) || !cst("preview/texture.usage", &s.texture_usage) ||
        !cst("preview/texture.image", &s.texture_image) || !cst("preview/vk_format.max", &s.format_max)) return false;
    // captured d8/d32 fields of small objects: anything else is not this layout
    for (const uint32_t o : {s.owner_device, s.texture_width, s.texture_height, s.texture_layers, s.texture_type, s.texture_format,
                             s.texture_samples, s.texture_mips, s.texture_usage, s.texture_image})
        if (o > 0xff) return site_missing("the Vulkan texture layout");
    if (s.owner_textures > 0x10000 || s.device_backend > 0x10000 || s.backend_vulkan + s.vulkan_device > 0x10000 ||
        !s.format_max || s.format_max > 0xff) return site_missing("the Vulkan texture layout");
    k->format_max = s.format_max;
    // The stock factory call's and target description's layouts (since 0.2.0-dev.32.16 captured, not compiled in): after
    // the names above, so a capture sigdb could not find keeps its own reason; here only fields that do not fit.
    kpreview::FactorySlots fs;
    kpreview::TargetSlots ts;
    if (!cst("preview/factory.config", &fs.config) || !cst("preview/factory.resources", &fs.resources) ||
        !cst("preview/factory.renderer", &fs.renderer) || !cst("preview/factory.shared", &fs.shared) ||
        !cst("preview/factory.color_helper", &fs.color_helper) || !cst("preview/factory.size", &fs.size) ||
        !cst("preview/factory.flag", &fs.flag) || !cst("preview/factory.result", &fs.result) ||
        !cst("preview/factory.status", &fs.status) || !cst("preview/factory.made", &fs.made) ||
        !cst("preview/target.desc", &ts.desc) || !cst("preview/target.width", &ts.width) ||
        !cst("preview/target.height", &ts.height) || !cst("preview/target.depth", &ts.depth) ||
        !cst("preview/target.flags_at", &ts.flags) || !cst("preview/target.kind", &ts.kind) ||
        !cst("preview/target.format", &ts.format) || !cst("preview/target.usage_at", &ts.usage) ||
        !cst("preview/target.zero_q0", &ts.zero_q0) || !cst("preview/target.zero_q1", &ts.zero_q1) ||
        !cst("preview/target.zero_d", &ts.zero_d) || !cst("preview/target.zero_b0", &ts.zero_b0) ||
        !cst("preview/target.zero_b1", &ts.zero_b1)) return false;
    if (!kpreview::resolve_factory_layout(fs, kConfigRoom, kResultRoom, &s.factory_layout))
        return site_missing("the stock factory call's config and result layout");
    size_t extent = 0;
    if (!kpreview::resolve_target_layout(ts, kTargetRoom, &s.target_layout, &extent))
        return site_missing("the stock target description's layout");
    return true;
}

// The backend goes in only when the inputs (2b) did and every 2c and step-3 (bridge) site resolved; its hooks go in together
// or not at all.
bool preview_backend_install(const KilnApi* api, KilnOwner owner) {
    static kpreview::DescriptionConstants constants;
    if (!preview_backend_resolve(api, &constants)) return g_cap_sites = false;
    const auto log_error = [&](const kiln::MidHook2& h) {
        if (!api->log) return;
        const char* error = h.error();
        api->log(owner, KILN_LOG_WARN, KilnStr{error, std::strlen(error)});
    };
    if (!g_teardown_hook.install(api, owner, g_sites.teardown_hook, &hk_teardown, "preview/TeardownHook"))
        return log_error(g_teardown_hook), false;
    if (!g_record_entry_hook.install(api, owner, g_sites.record_entry, &hk_record_entry, "preview/RecordFrame")) {
        log_error(g_record_entry_hook);
        g_teardown_hook.revoke();
        return false;
    }
    if (!g_record_hook.install(api, owner, g_sites.record_hook, &hk_record_hook, "preview/RecordHook")) {
        log_error(g_record_hook);
        g_record_entry_hook.revoke();
        g_teardown_hook.revoke();
        return false;
    }
    auto* backend = new kpreview::Backend(g_engine, g_bridge, constants);
    if (!g_previews.attach(backend, true)) {  // advertised (step 3): kiln.ui's image draws sample its targets
        delete backend;  // never reachable: the hooks act only through g_backend
        g_record_hook.revoke();
        g_record_entry_hook.revoke();
        g_teardown_hook.revoke();
        return false;
    }
    g_backend = backend;
    g_cap_installed = true;
    return true;
}

KilnResult KILN_CALL preview_create(KilnOwner owner, uint32_t w, uint32_t h, KilnHandle* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    *out = 0;
    if (!kpreview::Core::valid_size(w, h)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_preview_mu);
    preview_sync();
    const KilnHandle image = kui::image_create_preview(owner, w, h);
    if (!image) return KILN_ERR_INTERNAL;
    const auto rc = g_previews.create(owner, w, h, out, image);
    update_preview_demand();
    if (rc != KILN_OK) kui::image_free(image);
    return rc;
}
KilnResult KILN_CALL preview_resize(KilnHandle handle, uint32_t w, uint32_t h) {
    std::lock_guard lock(g_preview_mu);
    if (g_previews.demand()) preview_sync();
    const auto rc = g_previews.resize(handle, w, h);
    KilnHandle image = 0;
    if (rc == KILN_OK && g_previews.image(handle, &image) == KILN_OK && image) kui::image_preview_resize(image, w, h);
    return rc;
}
KilnResult KILN_CALL preview_info(KilnHandle handle, KilnPreviewInfo* out) {
    std::lock_guard lock(g_preview_mu);
    if (g_previews.demand()) preview_sync();
    return g_previews.info(handle, out);
}
KilnResult KILN_CALL preview_release(KilnHandle handle) {
    std::lock_guard lock(g_preview_mu);  // the draw table drops it before this returns (update_preview_demand)
    KilnHandle image = 0;
    const auto rc = g_previews.release(handle, &image);
    update_preview_demand();
    if (image) kui::image_free(image);
    return rc;
}
KilnResult KILN_CALL preview_image(KilnHandle handle, KilnHandle* out) {
    std::lock_guard lock(g_preview_mu);
    if (g_previews.demand()) preview_sync();
    return g_previews.image(handle, out);
}
KilnResult KILN_CALL preview_status(KilnPreviewStatus* out) {
    std::lock_guard lock(g_preview_mu);
    if (g_previews.demand()) preview_sync();
    return g_previews.status(out);
}
void KILN_CALL preview_owner_retiring(KilnOwner owner, void*) {
    std::lock_guard lock(g_preview_mu);
    for (const auto image : g_previews.revoke_owner(owner)) kui::image_free(image);
    update_preview_demand();
}
void KILN_CALL preview_world(const KilnWorldEvent* e, void*) {
    if (!e || e->kind != KILN_WORLD_CLIENT) return;
    std::lock_guard lock(g_preview_mu);
    if (g_previews.demand()) g_previews.bind(e->event == KILN_WORLD_STOPPING ? 0 : e->session, 0, e->session);
    update_preview_demand();
}
const KilnPreviewApi kPreviewTable = {{sizeof(KilnPreviewApi), KILN_PREVIEW_VERSION}, &preview_create, &preview_resize,
                                    &preview_info, &preview_release, &preview_image, &preview_status};
}

namespace kui {
const KilnPreviewApi* preview_table() { return &kPreviewTable; }
bool preview_snapshot(kpreview::Inputs* out) {
    if (!out) return false;
    *out = {};
    if (!g_preview_live.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(g_preview_mu);
    return snapshot_locked(out);
}
bool preview_published(KilnHandle handle, kpreview::PublishedTarget* out) {
    std::lock_guard lock(g_preview_mu);
    return g_previews.published(handle, out) == KILN_OK;
}
bool preview_texture(KilnHandle image, uint64_t* tex_id) {
    std::lock_guard lk(g_draw_mu);
    const auto it = g_draw.find(image);
    if (it == g_draw.end()) return false;
    if (std::this_thread::get_id() != g_draw_thread) {
        // the game presented on another thread than it recorded on: its submit may not precede this draw (r167c)
        if (!g_draw_thread_said.exchange(true) && g_preview_api && g_preview_api->log) {
            constexpr char text[] = "ui: a character preview is not drawn: the game presents on another thread than it records "
                                    "the preview on, so its frame may not be submitted before Kiln's overlay samples it";
            g_preview_api->log(g_preview_owner, KILN_LOG_WARN, KilnStr{text, sizeof text - 1});
        }
        return false;
    }
    return kui::vk::external_sample(it->second, tex_id);
}
bool preview_frame_link(char (&why)[160]) {
    std::lock_guard lock(g_preview_mu);
    why[0] = 0;
    if (g_cap_installed) return true;
    if (!g_cap_client) std::snprintf(why, sizeof why, "not a client");
    else if (*g_cap_build_why) std::snprintf(why, sizeof why, "%s", g_cap_build_why);
    else if (*g_cap_sites_why) std::snprintf(why, sizeof why, "%s", g_cap_sites_why);
    else if (!g_preview_inputs_ready) std::snprintf(why, sizeof why, "ui.character_preview_backend is off on this game build");
    else std::snprintf(why, sizeof why, "its links could not be installed (the log says which)");
    return false;
}
void preview_ready(const KilnApi* api, KilnOwner owner) {
    if (!api || !api->service) return;
    const auto* client = static_cast<const KilnClientApi*>(api->service(KilnStr{KILN_CLIENT_SERVICE, sizeof(KILN_CLIENT_SERVICE) - 1}, 1));
    const auto* caps = static_cast<const KilnCapsApi*>(api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    bool backend = false;
    {
        std::lock_guard lock(g_preview_mu);
        g_preview_api = api;
        g_preview_owner = owner;
        g_caps = caps && caps->header.size >= offsetof(KilnCapsApi, report) + sizeof(caps->report) ? caps : nullptr;
        g_cap_client = !(api->size >= offsetof(KilnApi, side) + sizeof(api->side) && api->side) || api->side() == KILN_SIDE_CLIENT;
        g_cap_sites = false;
        g_cap_sites_why[0] = 0;
        KilnBuildInfo build;
        g_preview_inputs_ready = preview_client_build(api, &build) && preview_inputs_install(api, owner, build);
        if (client && client->header.size >= offsetof(KilnClientApi, state) + sizeof(client->state) && client->state)
            g_preview_client = client;
        backend = g_preview_inputs_ready && (g_backend || preview_backend_install(api, owner));
        update_preview_demand();
    }
    const auto* hooks = static_cast<const KilnHooksApi*>(api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 2));
    KilnHandle h = 0;
    if (hooks && hooks->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(hooks->subscribe_owner_retiring) &&
        hooks->subscribe_owner_retiring)
        hooks->subscribe_owner_retiring(owner, &preview_owner_retiring, nullptr, &h);
    if (api->size >= offsetof(KilnApi, subscribe_world) + sizeof(api->subscribe_world) && api->subscribe_world)
        api->subscribe_world(owner, &preview_world, nullptr, &h);
    (void)backend;
    // ui.character_preview: unavailable with the precise reason, pending until the overlay draws with Vulkan, then
    // available; again on every change of the overlay's state and after a fault (report_capability_now)
    kui::vk::set_overlay_listener(&on_overlay_changed);
    report_capability_now();
}
}
