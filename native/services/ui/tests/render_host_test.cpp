// SPDX-License-Identifier: MIT
// Exercise the actual render service with host ImGui and OS/hook stand-ins, under ASan/UBSan.
#include <cassert>
#include <future>
#include <thread>
#include <limits>
#include "../render.cpp"
#include "../slider.h"

namespace kui {
const KilnApi* g_api = nullptr;
static thread_local bool drawing = false;
bool in_frame() { return drawing; }
KilnHandle next_handle() { static std::atomic<KilnHandle> h{1}; return h++; }
void logf(int, const char*, ...) {}
void vk_status(KilnUiStatus* out) { out->width = 1920; out->height = 1080; }
static bool image_ready = false;  // an uploaded image (or a captured render texture) draws
bool image_texture(KilnHandle, ImTextureRef* out) {
    if (!image_ready) return false;
    *out = ImTextureRef(static_cast<ImTextureID>(0x77));
    return true;
}
static textstyle::Cache test_styles;
static uint32_t pushed_face = 0;
const textstyle::Style& style_text(uint32_t id) { return test_styles[id < textstyle::kStyleCount ? id : 0]; }
bool style_push_font(uint32_t face) { pushed_face = face; ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[0], 0); return true; }
// outline.cpp is Windows glue (its logic is outline_core.h, tests/outline_test.cpp): stand-ins for kTable's v2 members
KilnResult KILN_CALL outline_add(KilnOwner, KilnEntity, const KilnRenderOutline*, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
KilnResult KILN_CALL outline_info(KilnHandle, KilnRenderOutlineInfo*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL outline_remove(KilnHandle) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL outline_clear(KilnOwner) { return KILN_OK; }
// the table serves them through the Gate's recording wrappers (gate_kind.cpp, lane G15): here straight through
KilnResult KILN_CALL gate_outline_add(KilnOwner o, KilnEntity e, const KilnRenderOutline* p, KilnHandle* h) { return outline_add(o, e, p, h); }
KilnResult KILN_CALL gate_outline_remove(KilnHandle h) { return outline_remove(h); }
KilnResult KILN_CALL gate_outline_clear(KilnOwner o) { return outline_clear(o); }
KilnResult KILN_CALL outline_status(KilnRenderOutlineStatus*) { return KILN_ERR_UNAVAILABLE; }
KilnResult KILN_CALL outline_shape(KilnHandle, KilnRenderOutlineShape*, void*, uint32_t) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL outline_shape_status(KilnRenderShapeStatus*) { return KILN_ERR_UNAVAILABLE; }
// render_texture.cpp is Windows glue (its logic is render_texture_core.h, tests/render_texture_test.cpp): kTable's v6 members
namespace rtex {
KilnResult KILN_CALL create(KilnOwner, uint32_t, uint32_t, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
KilnResult KILN_CALL capture(KilnHandle, const KilnRenderCapture*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL info(KilnHandle, KilnRenderTextureInfo*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL image(KilnHandle, KilnHandle*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL read(KilnHandle, uint8_t*, size_t, size_t*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL release(KilnHandle) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL clear(KilnOwner) { return KILN_OK; }
KilnResult KILN_CALL status(KilnRenderTextureStatus*) { return KILN_ERR_UNAVAILABLE; }
}  // namespace rtex
// faces.cpp is Windows glue (its logic is faces_core.h, tests/faces_test.cpp): kTable's v7 members
namespace faces {
KilnResult KILN_CALL create(KilnOwner, const KilnRenderFaceBatch*, const KilnRenderFace*, uint32_t, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
KilnResult KILN_CALL set(KilnHandle, const KilnRenderFace*, uint32_t) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL options(KilnHandle, const KilnRenderFaceBatch*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL info(KilnHandle, KilnRenderFaceInfo*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL release(KilnHandle) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL clear(KilnOwner) { return KILN_OK; }
KilnResult KILN_CALL status(KilnRenderFacesStatus*) { return KILN_ERR_UNAVAILABLE; }
}  // namespace faces
// gpu_frames.cpp is Windows glue (its logic is gpu_frames_core.h, tests/gpu_frames_test.cpp): kTable's v8 member
namespace gpu_frames {
KilnResult KILN_CALL query(KilnRenderGpuFrames*) { return KILN_ERR_UNAVAILABLE; }
}  // namespace gpu_frames
}

int main() {
    // Unknown build: no hook is installed, screen APIs remain registered.
    KilnApi api{};
    api.feature = [](KilnStr) -> bool { return false; };
    kui::g_api = &api;
    assert(!kui::render_install());
    KilnRenderCamera camera{};
    camera.size = sizeof camera;
    assert(t_camera(&camera) == KILN_ERR_UNAVAILABLE && !camera.available && !camera.valid);
    assert(t_acquire(1, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    KilnHandle handle = 0;
    kui::g_overlay_mode = kui::OverlayMode::drawing_off;
    assert(t_acquire(1, &handle) == KILN_ERR_UNAVAILABLE && handle == 0 && kui::g_render_demand == 0);
    kui::g_overlay_mode = kui::OverlayMode::on;
    assert(t_acquire(1, &handle) == KILN_OK && kui::g_render_demand == 1);
    assert(t_release(handle) == KILN_OK && kui::g_render_demand == 0);
    assert(t_release(handle) == KILN_ERR_NOT_FOUND);

    // Copy and metadata stay coherent while a main-thread writer and multiple readers contend.
    g_cam_on = true;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (int i = 1; i <= 20000; ++i) {
            std::lock_guard lk(g_cam_mu);
            g_cam.pos[0] = i; g_cam.pos[1] = i * 2; g_cam.pos[2] = i * 3;
            g_cam_frames = i;
            g_cam_ms = GetTickCount64();
        }
        done = true;
    });
    auto reader = [&] {
        do {
            CamData d{}; uint64_t frame = 0, age = 0;
            if (snapshot(&d, &frame, &age)) {
                assert(d.pos[0] == static_cast<int64_t>(frame));
                assert(d.pos[1] == d.pos[0] * 2 && d.pos[2] == d.pos[0] * 3);
                assert(age < 60000);  // no unsigned underflow
            }
        } while (!done);
    };
    std::thread r1(reader), r2(reader);
    writer.join(); r1.join(); r2.join();
    // A contended read returns immediately instead of stalling the render thread.
    std::unique_lock held(g_cam_mu);
    auto read = std::async(std::launch::async, [] {
        CamData d{}; uint64_t f, a; return snapshot(&d, &f, &a);
    });
    assert(read.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    assert(!read.get());
    held.unlock();

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    ImGui::NewFrame();
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    t_line(0, 0, 10, 10, ~0u, 1);  // out of callback: no-op
    assert(kTable.header.size == 312 && kTable.header.version == 9 && kTable.text_styled && kTable.outline_shape &&
           kTable.outline_shape_status && kTable.image_quad && kTable.texture_status && kTable.faces_create &&
           kTable.faces_status && kTable.gpu_frames == &kui::gpu_frames::query);
    const float quad[8] = {0, 0, 10, 0, 12, 10, -2, 10}, quad_uv[8] = {0, 0, 1, 0, 1, 1, 0, 1};
    kui::image_ready = true;
    t_image_quad(1, quad, quad_uv, ~0u);  // out of callback: no-op
    assert(kTable.text_styled(1, 100, 200, "hi", 0, 0) == KILN_ERR_WRONG_THREAD);
    kui::drawing = true;
    auto* d = ImGui::GetBackgroundDrawList();
    const int before = d->VtxBuffer.Size;
    t_line(0, 0, 10, 10, ~0u, inf);
    t_rect(0, 0, 10, 10, ~0u, nan, 1, 1);
    t_circle(10, 10, 4, ~0u, 0, inf, 0);
    t_triangle(0, 0, 10, 0, 5, 10, ~0u, inf, 0);
    float pts[] = {0, 0, 5, 5, 10, 0};
    t_polyline(pts, 3, ~0u, nan, 0, 0);
    // v6's image_quad: NULL corners, a non-finite one, an image not uploaded: nothing; else one quad of four vertices
    const float bad[8] = {0, 0, nan, 0, 12, 10, -2, 10};
    t_image_quad(1, nullptr, quad_uv, ~0u);
    t_image_quad(1, bad, quad_uv, ~0u);
    kui::image_ready = false;
    t_image_quad(1, quad, quad_uv, ~0u);
    assert(d->VtxBuffer.Size == before);
    kui::image_ready = true;
    t_image_quad(1, quad, quad_uv, ~0u);
    assert(d->VtxBuffer.Size == before + 4 && d->VtxBuffer[before + 2].pos.x == 12 && d->VtxBuffer[before + 2].uv.y == 1);
    const int after_quad = d->VtxBuffer.Size;
    kui::image_ready = false;
    t_polyline(pts, 3, ~0u, 2, 1, 0);
    t_text(10, 10, ~0u, 16, KILN_RENDER_TEXT_OUTLINE, {"hello", 5});
    assert(d->VtxBuffer.Size > after_quad);
    for (const auto& v : d->VtxBuffer) assert(std::isfinite(v.pos.x) && std::isfinite(v.pos.y));
    // NONE, unknown and unreadable styles must be the existing plain white text call, ignoring every flag.
    auto vertices = [&] (auto draw) {
        const int start = d->VtxBuffer.Size;
        draw();
        return std::vector<ImDrawVert>(d->VtxBuffer.Data + start, d->VtxBuffer.Data + d->VtxBuffer.Size);
    };
    auto same_vertices = [](const auto& a, const auto& b) {
        assert(a.size() == b.size());
        for (size_t i = 0; i < a.size(); ++i) {
            assert(a[i].pos.x == b[i].pos.x && a[i].pos.y == b[i].pos.y && a[i].col == b[i].col);
        }
    };
    auto plain = vertices([&] { t_text(100, 200, 0xffffffffu, 20, 0, {"ab", 2}); });
    for (uint32_t id : {0u, 1u, 9u, UINT32_MAX}) {
        auto fallback = vertices([&] { assert(kTable.text_styled(id, 100, 200, "ab", 20, 31) == KILN_OK); });
        same_vertices(plain, fallback);
    }
    auto& style = kui::test_styles[1];
    style.available = true; style.size_units = 24; style.bold = true; style.uppercase = true; style.spacing = 0.1f;
    style.fill = 0x123456ffu; style.shadow = true; style.shadow_color = 0x224466ffu;
    style.shadow_x = 2; style.shadow_y = 3; style.outline = true; style.outline_color = 0x667788ffu;
    ImFont* font = ImGui::GetFont();
    // styles are sized by the em, as the game sizes text: the style's units times the font's height in ems (font_metrics.h)
    const float em = kui::font_em(font);
    auto styled = vertices([&] { assert(kTable.text_styled(1, 100, 200, "ab", 0, KILN_RENDER_TEXT_CENTER_X) == KILN_OK); });
    assert(kui::pushed_face == KILN_UI_FONT_GAME_BOLD && ImGui::GetFont() == font); // push/pop balanced
    assert(styled.size() == 80); // two glyphs, ten complete passes, four vertices per glyph
    assert(styled[0].col == col(style.shadow_color) && styled[8].col == col(style.outline_color) && styled[72].col == col(style.fill));
    kui::textstyle::Input styled_in{100, 200, 0, 1920, 1080, ImGui::GetFontSize(), KILN_RENDER_TEXT_CENTER_X};
    styled_in.unit_pixels = em;  // 1 pixel per unit at 1920x1080, times the em
    const auto plan = kui::textstyle::build(1, style, styled_in, "ab",
        [&](uint32_t, float pixels, const char* text, size_t n) { return font->CalcTextSizeA(pixels, FLT_MAX, 0, text, text + n).x; });
    auto expected = vertices([&] {
        for (size_t i = 0; i < plan.count; ++i) for (const auto& g : plan.glyphs) {
            const auto& pass = plan.passes[i];
            d->AddText(font, plan.pixels, ImVec2(pass.x + g.x, pass.y + g.y), col(pass.color), plan.text.data() + g.at, plan.text.data() + g.at + g.bytes);
        }
    });
    same_vertices(styled, expected);
    const auto decorated = vertices([&] { assert(kTable.text_styled(1, 100, 200, "ab", 0, KILN_RENDER_TEXT_CENTER_X | 3) == KILN_OK); });
    same_vertices(styled, decorated); // SHADOW/OUTLINE flags cannot change a style
    ImGui::PushFont(font, 48); // a Kiln/player/window font scale must not scale style UI units again
    const auto scaled = vertices([&] { assert(kTable.text_styled(1, 100, 200, "ab", 0, KILN_RENDER_TEXT_CENTER_X) == KILN_OK); });
    same_vertices(styled, scaled);
    ImGui::PopFont();
    style.bold = false;
    assert(kTable.text_styled(1, 100, 200, "ab", 0, 0) == KILN_OK && kui::pushed_face == KILN_UI_FONT_GAME);
    assert(kTable.text_styled(1, nan, 0, "ab", 0, 0) == KILN_ERR_INVALID_ARGUMENT);
    assert(kTable.text_styled(1, 0, 0, nullptr, 0, 0) == KILN_ERR_INVALID_ARGUMENT);
    assert(kTable.text_styled(1, 0, 0, "ab", inf, 0) == KILN_ERR_INVALID_ARGUMENT);
    const int empty_before = d->VtxBuffer.Size;
    assert(kTable.text_styled(1, 0, 0, "", 0, 0) == KILN_OK && d->VtxBuffer.Size == empty_before);
    // Positive UI sizes are not restricted to ImGui's rasterizer sizes: keep the requested geometry even below
    // half a pixel (ImGui rounds that bake to zero) or above a practical atlas size (do not bake a giant glyph).
    style.uppercase = false; style.spacing = 0; style.outline = false; style.shadow = false;
    for (const float pixels : {0.125f, 65536.0f}) {
        const auto extreme = vertices([&] { assert(kTable.text_styled(1, 100, 200, "A", pixels, 0) == KILN_OK); });
        assert(extreme.size() == 4);
        auto* baked = font->GetFontBaked(std::clamp(pixels * em, 1.0f, 512.0f));
        const auto* glyph = baked->FindGlyph('A');
        const float scale = pixels * em / baked->Size;
        assert(extreme[0].pos.x == 100 + glyph->X0 * scale && extreme[0].pos.y == 200 + glyph->Y0 * scale);
        assert(extreme[2].pos.x == 100 + glyph->X1 * scale && extreme[2].pos.y == 200 + glyph->Y1 * scale);
        for (const auto& v : extreme) assert(std::isfinite(v.pos.x) && std::isfinite(v.pos.y));
        assert(ImGui::GetFont() == font);
    }
    std::puts("render_styled_host: fallback, passes, face, tracking, flags, refusals and 2 extreme sizes passed");
    kui::drawing = false;
    ImGui::Render();

    // Real mouse input must select values inside a tiny float range. ImGui's default %.3f rounds this to 0.
    constexpr float tiny_min = 1e-5f, tiny_max = 2e-5f;
    float tiny = tiny_min;
    ImVec2 tiny_start{}, tiny_end{};
    io.ConfigInputTrickleEventQueue = false;
    auto slider_frame = [&](ImVec2 mouse, bool down) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20));
        ImGui::SetNextWindowSize(ImVec2(400, 100));
        ImGui::Begin("slider input test", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetNextItemWidth(240);
        const bool changed = kui::slider_float("##tiny", &tiny, tiny_min, tiny_max);
        tiny_start = ImGui::GetItemRectMin();
        tiny_end = ImGui::GetItemRectMax();
        ImGui::End();
        ImGui::Render();
        return changed;
    };
    slider_frame(ImVec2(-100, -100), false);
    const ImVec2 middle((tiny_start.x + tiny_end.x) * 0.5f, (tiny_start.y + tiny_end.y) * 0.5f);
    slider_frame(middle, false); // hover the actual widget before pressing
    assert(slider_frame(middle, true));
    assert(std::isfinite(tiny) && tiny > tiny_min && tiny < tiny_max);
    const float midpoint = tiny;
    const ImVec2 three_quarters(tiny_start.x + (tiny_end.x - tiny_start.x) * 0.75f, middle.y);
    assert(slider_frame(three_quarters, true));
    assert(std::isfinite(tiny) && tiny > midpoint && tiny < tiny_max);
    const float selected = tiny;
    slider_frame(three_quarters, false);
    assert(tiny == selected);
    std::printf("float_slider: actual mouse selected %.9g in [%.9g, %.9g], release kept it\n", tiny, tiny_min, tiny_max);
    ImGui::DestroyContext();

    // Also exercise an unlocked, dynamic atlas, as the real Vulkan backend uses. A huge draw must not rasterize at
    // the requested huge size; the locked legacy atlas above would conceal that by choosing its existing bake.
    ImGui::CreateContext();
    auto& dynamic_io = ImGui::GetIO();
    dynamic_io.IniFilename = nullptr;
    dynamic_io.DisplaySize = ImVec2(1920, 1080);
    dynamic_io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    dynamic_io.Fonts->AddFontDefaultVector();
    ImGui::NewFrame();
    kui::drawing = true;
    auto* dynamic_font = ImGui::GetFont();
    auto* dynamic_draw = ImGui::GetBackgroundDrawList();
    for (const float pixels : {0.125f, 65536.0f}) {
        const int start = dynamic_draw->VtxBuffer.Size;
        assert(kTable.text_styled(1, 100, 200, "A", pixels, 0) == KILN_OK);
        assert(dynamic_draw->VtxBuffer.Size == start + 4);
        assert(dynamic_font->LastBaked->Size >= 1 && dynamic_font->LastBaked->Size <= 512);
        assert(ImGui::GetFont() == dynamic_font);
    }
    for (const auto& v : dynamic_draw->VtxBuffer) assert(std::isfinite(v.pos.x) && std::isfinite(v.pos.y));
    kui::drawing = false;
    ImGui::Render();
    ImGui::DestroyContext();
    std::puts("render_styled_sizes: 4 locked/dynamic atlas cases passed");

    // A snapshot cannot call a canceled callback, and unsubscribe waits for an in-flight call.
    auto state = std::make_shared<kui::CallbackLifetime>();
    std::promise<void> entered, finish;
    auto release = finish.get_future();
    std::thread callback([&] {
        std::lock_guard call(state->gate);
        assert(state->active);
        entered.set_value();
        release.wait();
    });
    entered.get_future().wait();
    assert(!state->drain(true).owns_lock()); // cross-callback cancellation must not block
    auto unsubscribe = std::async(std::launch::async, [&] {
        state->active.store(false, std::memory_order_release);
        auto drained = state->drain();
        assert(drained.owns_lock());
    });
    assert(unsubscribe.wait_for(std::chrono::milliseconds(10)) == std::future_status::timeout);
    finish.set_value();
    callback.join(); unsubscribe.get();
    {
        std::lock_guard call(state->gate);
        kui::CallbackLifetime::Invocation outer(state.get());
        assert(!state->active);
        assert(state->drain(true).owns_lock()); // self-unsubscribe is reentrant
        kui::CallbackLifetime other;
        kui::CallbackLifetime::Invocation inner(&other);
        assert(!state->drain(true).owns_lock()); // the outer call is still on this thread's stack
        assert(other.drain(true).owns_lock());
        kui::CallbackLifetime idle;
        assert(idle.drain(true).owns_lock()); // another idle subscription can still drain
        kui::CallbackLifetime::Invocation recursive(state.get());
        assert(!state->drain(true).owns_lock()); // self-unsubscribe also cannot drain an earlier recursive invocation
    }
    std::puts("render_host: all checks passed");
}
