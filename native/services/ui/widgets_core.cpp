// SPDX-License-Identifier: MIT
// kiln.ui.widgets (native/core/abi/services/kiln_ui_widgets.h): the game-look widget set of plate 13 ("Default
// components") drawn in Dear ImGui with the game's art, type and sounds through kiln.ui.theme. This file: the table, the
// shared toolkit (kui::w, widgets.h) and the controls: button, toggle, check box, slider (the owner's wheel rule and the
// editable value), drop-down, text field, search (the clear X), tabs, divider, value row, badge, key hint, info tip,
// focus ring, panel. The lists (scroll list, row, card, item slot, meter, hint bar) are widgets_list.cpp's. Pure rules:
// widgets_state.h (tests/widgets_test.cpp). Every widget keeps its animation by its ImGui id, takes its colours, sizes
// and type from the tokens in effect, draws flat where the game's art is missing and is silent without sounds.
#include <windows.h>
#ifdef _MSC_VER
#include <intrin.h>
#define KILN_WIDGETS_RETURN_ADDRESS() _ReturnAddress()
#else
#define KILN_WIDGETS_RETURN_ADDRESS() __builtin_return_address(0)
#endif

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "font_metrics.h"
#include "game_art.h"
#include "text_glyphs.h"
#include "theme.h"
#include "theme_tokens.h"
#include "ui.h"
#include "widgets.h"
#include "widgets_state.h"

namespace kui {
namespace {

namespace ws = wstate;
namespace geo = wstate::geo;

// ---- state across frames (render thread) ----
std::unordered_map<ImGuiID, ws::Anim> g_anims;
int g_gc_frame = 0;

ws::Anim& anim_of(ImGuiID id) {
    const int f = ImGui::GetFrameCount();
    if (f - g_gc_frame > 600) {  // forget widgets not drawn for a while (a closed page)
        for (auto it = g_anims.begin(); it != g_anims.end();)
            it = f - it->second.frame > 300 ? g_anims.erase(it) : std::next(it);
        g_gc_frame = f;
    }
    ws::Anim& a = g_anims[id];
    return a;
}

// place()'s rectangle, for the next widget of the same frame and window only: one a mod set and never used (it threw, or
// drew nothing) does not move another window's widget, nor the next frame's
struct Place {
    bool on = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int frame = -1;
    ImGuiWindow* window = nullptr;
};
Place g_place;
Specimen g_specimen = Specimen::None;
bool g_specimen_open = false;
KilnUiWidgetState g_last{};

// the slider wheel rule's clocks: when the pointer last moved, when each scroll region last moved (ImGui time, ms)
double g_pointer_moved = -1e9;
int g_pointer_frame = -1;
struct Seen {
    float y = 0;
    double moved = -1e9;
    int frame = 0;  // the frame it was last looked at
};
std::unordered_map<ImGuiID, Seen> g_scrolls;
std::unordered_map<uint32_t, double> g_noted;

// the first search drawn in a frame takes Ctrl+F and Y
int g_find_frame = -1;
// a slider's value being typed (one at a time)
char g_edit_buf[64];
// The panels open now: the child window each panel_begin opened, innermost last, this frame only. panel_end closes the
// innermost one only while it is the current window, so an unbalanced pair (a mod that threw between them, Kiln having
// ended its window) never ends another window's child or a window itself; entries whose window has ended are dropped.
// widgets_unwind ends the ones a callback left open (serial: the order they opened in; lists: lists_open() then).
struct Panel {
    ImGuiWindow* window;
    uint64_t serial;
    int lists;
};
std::vector<Panel> g_panels;
int g_panels_frame = -1;
uint64_t g_panel_serial = 0;
constexpr size_t kMaxPanels = 32;  // nested panels in one frame; deeper ones draw nothing (panel_begin false)
// kiln.ui's native windows begun this frame (t_begin), each with the mark its t_end unwinds to
std::vector<WidgetsMark> g_window_marks;
// the scroll clocks' entries are pruned once a frame (the rule looks back 200 ms; a closed window's entry goes)
int g_scrolls_frame = -1;

double ui_ms() { return ImGui::GetTime() * 1000.0; }  // ImGui time: the harness steps it too

bool ready() { return in_frame() && ImGui::GetCurrentContext() && ImGui::GetCurrentWindowRead(); }

// This overlay frame's input facts (input.cpp's snapshot: the device used last, the glyph family, triggers, the right
// stick); the defaults (keyboard, Xbox glyphs) if it cannot answer.
KilnUiWidgetsInput input_now() {
    KilnUiWidgetsInput in{};
    in.size = sizeof in;
    if (input_widgets_input(&in) != KILN_OK) in = ws::snapshot(nullptr, KILN_UI_PAD_GLYPHS_AUTO);
    return in;
}

ImU32 im(uint32_t rgba, float alpha) {
    const float a = static_cast<float>(rgba & 0xffu) * std::clamp(alpha, 0.0f, 1.0f);
    return IM_COL32((rgba >> 24) & 0xffu, (rgba >> 16) & 0xffu, (rgba >> 8) & 0xffu, static_cast<int>(a + 0.5f));
}

// An id's bytes up to its first NUL (a NUL-terminated copy hashes no further).
size_t id_bytes(KilnStr s) {
    if (!s.ptr || !s.len) return 0;
    const void* nul = std::memchr(s.ptr, '\0', s.len);
    return nul ? static_cast<size_t>(static_cast<const char*>(nul) - s.ptr) : s.len;
}

const char* zstr(KilnStr s, std::string& buf) {
    buf.assign(s.ptr ? s.ptr : "", id_bytes(s));
    return buf.c_str();
}

// The pointer's and the scroll regions' clocks, once per frame and per window.
void watch_scroll(ImGuiWindow* win) {
    ImGuiContext& g = *GImGui;
    const double now = ui_ms();
    if (g_pointer_frame != g.FrameCount) {
        g_pointer_frame = g.FrameCount;
        if (g.IO.MouseDelta.x != 0 || g.IO.MouseDelta.y != 0) g_pointer_moved = now;
        // ImGui's stationary clock runs in every frame, also those that drew no slider: a pointer that moved while no slider
        // was on screen (a page change under it) has not rested
        g_pointer_moved = std::max(g_pointer_moved, now - static_cast<double>(std::max(0.0f, g.MouseStationaryTimer)) * 1000.0);
    }
    if (g_scrolls_frame != g.FrameCount) {  // forget what the rule no longer looks at: closed windows, old list scrolls
        g_scrolls_frame = g.FrameCount;
        if (g_scrolls.size() > 64)
            std::erase_if(g_scrolls, [&](const auto& e) { return g.FrameCount - e.second.frame > 600; });
        std::erase_if(g_noted, [&](const auto& e) { return now - e.second > 10 * ws::kWheelQuietMs; });
    }
    for (ImGuiWindow* w = win; w; w = w->ParentWindow) {
        Seen& s = g_scrolls[w->ID];
        s.frame = g.FrameCount;
        if (s.y != w->Scroll.y) {
            s.y = w->Scroll.y;
            s.moved = now;
        }
        if (g.WheelingWindow == w) s.moved = now;
        if (!(w->Flags & ImGuiWindowFlags_ChildWindow)) break;
    }
}
double region_moved(ImGuiWindow* win) {
    double t = -1e9;
    for (ImGuiWindow* w = win; w; w = w->ParentWindow) {
        auto it = g_scrolls.find(w->ID);
        if (it != g_scrolls.end()) t = std::max(t, it->second.moved);
        if (!(w->Flags & ImGuiWindowFlags_ChildWindow)) break;
    }
    for (const auto& [id, at] : g_noted) t = std::max(t, at);
    return t;
}

// A font at `em_px` pixels per em, as the styled text sizes it (ImGui sizes a font by its height: font_metrics.h), whatever
// the style's and the window's scales (PushFont multiplies by them).
bool push_font_em(ImFont* font, float em_px) {
    if (!font) font = ImGui::GetFont();
    if (!font || !(em_px > 0)) return false;
    const float px = em_px * font_em(font);
    ImGuiContext& g = *GImGui;
    float k = g.Style.FontScaleMain * g.Style.FontScaleDpi;
    if (g.CurrentWindow) k *= g.CurrentWindow->FontWindowScale;
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    k *= g.IO.FontGlobalScale * font->Scale;
#endif
    if (!(k > 0)) k = 1;
    ImGui::PushFont(font, px / k);
    return true;
}
float type_px(const w::Env& e, uint32_t style, float size_units = 0) {
    return theme::type_pixels(e.t, style, size_units, e.s);
}
// One line of text `units` UI units per em (at the text scale) tall, pixels: the game's face is font_em ems tall (1.2 for
// Harmonique Display), CSS's "normal" line height.
float line_px(const w::Env& e, float units) {
    ImFont* f = style_font(KILN_UI_FONT_GAME);
    return units * e.text_scale * e.s * font_em(f ? f : ImGui::GetFont());
}

// The text of a small inline label before a control (slider, drop-down, text field): drawn and laid out, then the
// control follows on the same line.
void lead_label(const w::Env& e, KilnStr label, float alpha) {
    if (!label.len || !label.ptr) return;
    float lw = 0, lh = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, label.ptr, label.len, 0, &lw, &lh);
    const float h = e.t.metrics[KILN_UI_METRIC_CONTROL_HEIGHT] * e.s;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    w::text(ImGui::GetWindowDrawList(), e, KILN_TEXT_STYLE_UI_CONTROL, at.x, at.y + h * 0.5f, label.ptr, label.len,
            w::color(e, KILN_UI_TOKEN_SUB), alpha, KILN_RENDER_TEXT_CENTER_Y);
    ImGui::ItemSize(ImVec2(lw, h));
    ImGui::SameLine(0, e.t.metrics[KILN_UI_METRIC_SPACE_3] * e.s);
}

// The width the caller set for the next item (kiln.ui's set_next_item_width), else `fallback`.
float next_width(float fallback) {
    ImGuiContext& g = *GImGui;
    if (g.NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth) return ImGui::CalcItemWidth();
    return fallback;
}

// A chevron (an open "v" or "^") centred at (cx, cy).
void chevron(ImDrawList* d, float cx, float cy, float size, bool up, ImU32 c, float thick) {
    const float hw = size * 0.5f, hh = size * 0.28f;
    const ImVec2 p[3] = {ImVec2(cx - hw, cy + (up ? hh : -hh)), ImVec2(cx, cy + (up ? -hh : hh)), ImVec2(cx + hw, cy + (up ? hh : -hh))};
    d->AddPolyline(p, 3, c, ImDrawFlags_None, thick);
}

void diamond(ImDrawList* d, float cx, float cy, float r, ImU32 c) {
    d->AddQuadFilled(ImVec2(cx, cy - r), ImVec2(cx + r, cy), ImVec2(cx, cy + r), ImVec2(cx - r, cy), c);
}

void play(uint32_t s) {
    if (const KilnUiThemeApi* t = theme_table()) t->sound(s);
}

void record(const w::Item& it) {
    g_last = KilnUiWidgetState{};
    g_last.size = sizeof g_last;
    g_last.result = it.result;
    g_last.x0 = it.x0, g_last.y0 = it.y0, g_last.x1 = it.x1, g_last.y1 = it.y1;
    g_last.id = it.id;
    g_last.flags = it.flags;
}

// The line an error message takes under a control (with the edge's offset and the gap), pixels.
float error_height(const w::Item& it, const w::Env& e) {
    return (it.error && it.error_len) ? (geo::kErrorEdgeOut + geo::kErrorGap) * e.s + line_px(e, geo::kErrorText) : 0.0f;
}

// ---------------------------------------------------------------------------------------------------------------------
// the table's slots
// ---------------------------------------------------------------------------------------------------------------------

void KILN_CALL t_place(float x0, float y0, float x1, float y1) {
    if (!ready() || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) || x1 < x0 || y1 < y0) {
        g_place.on = false;
        return;
    }
    g_place = {true, x0, y0, x1, y1, ImGui::GetFrameCount(), ImGui::GetCurrentWindowRead()};
}

KilnResult KILN_CALL t_state(KilnUiWidgetState* out) {
    if (!out || out->size < sizeof(KilnUiWidgetState)) return KILN_ERR_INVALID_ARGUMENT;
    if (!in_frame()) return KILN_ERR_UNAVAILABLE;
    const uint32_t size = out->size;
    *out = g_last;
    out->size = size;
    return KILN_OK;
}

KilnResult KILN_CALL t_input(KilnUiWidgetsInput* out) { return input_widgets_input(out); }  // it checks out and its size

// A native plugin's call (it exports kiln_plugin_main): set_glyphs is Kiln.Ui's (the player chooses).
bool from_plugin(void* ret) {
#ifdef _WIN32
    HMODULE m = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(ret), &m) &&
           m && GetProcAddress(m, "kiln_plugin_main") != nullptr;
#else
    (void)ret;
    return false;
#endif
}

// kiln.ui.theme's pad glyph families are this header's numbers: CURRENT is the snapshot's family (theme_set_pad_family)
static_assert(int{KILN_UI_PAD_CURRENT} == int{KILN_UI_PAD_GLYPHS_AUTO} && int{KILN_UI_PAD_XBOX} == int{KILN_UI_PAD_GLYPHS_XBOX} &&
                  int{KILN_UI_PAD_PLAYSTATION} == int{KILN_UI_PAD_GLYPHS_PLAYSTATION} &&
                  int{KILN_UI_PAD_SWITCH} == int{KILN_UI_PAD_GLYPHS_SWITCH} && int{KILN_UI_PAD_FAMILY_COUNT} == int{KILN_UI_PAD_GLYPHS_SWITCH},
              "kiln_ui_theme.h's KILN_UI_PAD_<family> = kiln_ui_widgets.h's KILN_UI_PAD_GLYPHS_<family>");

KilnResult KILN_CALL t_set_glyphs(uint32_t family) {
    if (from_plugin(KILN_WIDGETS_RETURN_ADDRESS())) return KILN_ERR_UNAVAILABLE;
    const KilnResult r = input_set_glyphs(family);  // INVALID_ARGUMENT above KILN_UI_PAD_GLYPHS_SWITCH
    // the family the hints draw from now on is kiln.ui.theme's CURRENT too (pad_glyph, B2's hint bar), at once; input.cpp
    // keeps them in step each overlay frame
    if (r == KILN_OK) theme_set_pad_family(input_now().glyphs);
    return r;
}

// ---- button ----
uint32_t KILN_CALL t_button(KilnStr id, KilnStr label, uint32_t kind, float width_units, uint32_t flags, KilnStr error) {
    if (!ready()) return 0;
    const w::Env e = w::env();
    if (kind > KILN_UI_BUTTON_DESTRUCTIVE_PLAIN) kind = KILN_UI_BUTTON_SECONDARY;
    const bool compact = (flags & KILN_UI_W_COMPACT) != 0;
    float lw = 0, lh = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_BUTTON, label.ptr, label.len, 0, &lw, &lh);
    float wu = std::isfinite(width_units) ? width_units : 0;
    if (wu == 0) wu = next_width(0) / e.s;
    const float wpx = ws::button_width(lw / e.s, wu, ImGui::GetContentRegionAvail().x / e.s, compact) * e.s;
    const float hpx = (compact ? geo::kButtonCompactHeight : e.t.metrics[KILN_UI_METRIC_BUTTON_HEIGHT]) * e.s;
    w::Item it;
    if (!w::begin(it, e, id, wpx, hpx, flags, error, ImGuiButtonFlags_None)) return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float s = e.s, x0 = it.x0, x1 = it.x1, y0 = it.y0 + it.travel, y1 = it.y1 + it.travel;
    const bool plain = kind == KILN_UI_BUTTON_SECONDARY || kind == KILN_UI_BUTTON_DESTRUCTIVE_PLAIN;
    const float glow = std::max(it.hover, it.focus_shown ? 1.0f : 0.0f);
    const float out = geo::kButtonGlowOut * s;
    // the back glow (hover and focus): the game's glow mask in gold
    if (glow > 0.001f)
        w::art(d, e, plain ? KILN_UI_ART_BUTTON_PLAIN_GLOW : KILN_UI_ART_BUTTON_GLOW, x0 - out, y0 - out, x1 + out, y1 + out,
               ws::mix(w::color(e, KILN_UI_TOKEN_GOLD), w::color(e, KILN_UI_TOKEN_CAPTION_GOLD), 0.5f), it.alpha * 0.4f * glow, nullptr, nullptr,
               KILN_UI_NINE_STRETCH);
    // the stone: the caps kept, the gold rail stretched; pressed darkens it
    const float ax0 = x0 - geo::kButtonArtOutX * s, ax1 = x1 + geo::kButtonArtOutX * s;
    const float ay0 = y0 - geo::kButtonArtOutY * s, ay1 = y1 + geo::kButtonArtOutY * s;
    const float cap = std::min(e.t.metrics[KILN_UI_METRIC_BUTTON_EDGE] * s, (ax1 - ax0) * 0.5f);
    const float cut[4] = {geo::kButtonCutX, geo::kButtonCutY, geo::kButtonCutX, geo::kButtonCutY};
    const float edges[4] = {cap, (ay1 - ay0) * 0.5f, cap, (ay1 - ay0) * 0.5f};
    const uint32_t shade = 0xffffffffu;  // press and hover: end()'s filter
    const uint32_t stone = kind == KILN_UI_BUTTON_PRIMARY       ? KILN_UI_ART_BUTTON
                           : kind == KILN_UI_BUTTON_DESTRUCTIVE ? KILN_UI_ART_BUTTON_DESTRUCTIVE
                           : kind == KILN_UI_BUTTON_DESTRUCTIVE_PLAIN ? KILN_UI_ART_BUTTON_PLAIN_DESTRUCTIVE
                                                                  : KILN_UI_ART_BUTTON_PLAIN;
    bool drawn = false;
    if (kind == KILN_UI_BUTTON_SECONDARY)  // the design's desaturated stone, where the theme offers it
        drawn = w::art_at(d, e, "menu.button.standaloneSmall.background#grey", ax0, ay0, ax1, ay1, shade, it.alpha, 0);
    if (!drawn) drawn = w::art(d, e, stone, ax0, ay0, ax1, ay1, shade, it.alpha, cut, edges);
    if (!drawn) {  // flat: the stone's colour, a trim edge on the main action
        const uint32_t fill = kind == KILN_UI_BUTTON_PRIMARY ? ws::mix(w::color(e, KILN_UI_TOKEN_SELECTED), w::color(e, KILN_UI_TOKEN_TRIM), 0.12f)
                              : (kind == KILN_UI_BUTTON_DESTRUCTIVE || kind == KILN_UI_BUTTON_DESTRUCTIVE_PLAIN)
                                  ? ws::mix(w::color(e, KILN_UI_TOKEN_PANEL_DARK), w::color(e, KILN_UI_TOKEN_DESTRUCTIVE), 0.42f)
                                  : w::color(e, KILN_UI_TOKEN_SELECTED);
        w::rect(d, x0, y0, x1, y1, fill, it.alpha);
        w::rect(d, x0, y0, x1, y1, kind == KILN_UI_BUTTON_PRIMARY ? w::color(e, KILN_UI_TOKEN_TRIM) : w::color(e, KILN_UI_TOKEN_EDGE), it.alpha,
                e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    }
    // the gold ornament: the main action's, faint on the pointed destructive stone
    if (drawn && (kind == KILN_UI_BUTTON_PRIMARY || kind == KILN_UI_BUTTON_DESTRUCTIVE))
        w::art(d, e, KILN_UI_ART_BUTTON_ORNAMENT, ax0, ay0, ax1, ay1, w::color(e, KILN_UI_TOKEN_TRIM),
               it.alpha * (kind == KILN_UI_BUTTON_PRIMARY ? 1.0f : 0.5f), cut, edges);
    // the label: the main action's cream, the others' ivory
    const uint32_t ink = kind == KILN_UI_BUTTON_PRIMARY ? w::color(e, KILN_UI_TOKEN_BUTTON_LABEL) : w::color(e, KILN_UI_TOKEN_INK);
    w::text(d, e, KILN_TEXT_STYLE_UI_BUTTON, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, label.ptr, label.len, ink, it.alpha,
            KILN_RENDER_TEXT_CENTER_X | KILN_RENDER_TEXT_CENTER_Y);
    if (it.pressed) w::sound(it, KILN_UI_SOUND_CLICK);
    w::end(it, e);
    return it.result;
}

// ---- toggle ----
uint32_t KILN_CALL t_toggle(KilnStr id, KilnStr label, bool* value, uint32_t flags, KilnStr error) {
    if (!ready() || !value) return 0;
    const w::Env e = w::env();
    const bool compact = (flags & KILN_UI_W_COMPACT) != 0;
    const float s = e.s, tw = (compact ? geo::kToggleCompactW : geo::kToggleW) * s, th = (compact ? geo::kToggleCompactH : geo::kToggleH) * s;
    const bool on_before = *value;
    KilnStr words = label;
    if (!words.len) words = on_before ? KilnStr{"On", 2} : KilnStr{"Off", 3};
    float lw = 0, lh = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, words.ptr, words.len, 0, &lw, &lh);
    const float wpx = std::max(geo::kToggleMinW * s, tw + geo::kToggleGap * s + lw);
    w::Item it;
    if (!w::begin(it, e, id, wpx, std::max(th, lh), flags, error, ImGuiButtonFlags_None)) return 0;
    if (it.pressed) {
        *value = !*value;
        it.result |= KILN_UI_W_CHANGED;
        w::sound(it, KILN_UI_SOUND_TOGGLE);
    }
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float x0 = it.x0, cy = (it.y0 + it.y1) * 0.5f + it.travel, y0 = cy - th * 0.5f, y1 = cy + th * 0.5f;
    if (it.hover > 0.001f) w::hover_glow(d, e, it.x0, it.y0 + it.travel, it.x1, it.y1 + it.travel, it.hover, it.alpha);
    if (!w::art(d, e, on_before ? KILN_UI_ART_TOGGLE_ON : KILN_UI_ART_TOGGLE_OFF, x0, y0, x0 + tw, y1, 0xffffffffu, it.alpha, nullptr, nullptr,
                KILN_UI_NINE_STRETCH)) {
        // flat: a track in the state's colour and the knob at its end
        const float ty0 = cy - th * 0.22f, ty1 = cy + th * 0.22f, r = th * 0.3f;
        const uint32_t track = ws::mix(w::color(e, KILN_UI_TOKEN_FIELD), w::color(e, on_before ? KILN_UI_TOKEN_OK : KILN_UI_TOKEN_DESTRUCTIVE), 0.55f);
        d->AddRectFilled(ImVec2(x0 + 4 * s, ty0), ImVec2(x0 + tw - 4 * s, ty1), im(track, it.alpha), (ty1 - ty0) * 0.5f);
        d->AddCircleFilled(ImVec2(on_before ? x0 + tw - 4 * s - r : x0 + 4 * s + r, cy), r, im(w::color(e, KILN_UI_TOKEN_KEYCAP), it.alpha));
    }
    const bool now = *value;
    KilnStr shown = label.len ? label : (now ? KilnStr{"On", 2} : KilnStr{"Off", 3});
    w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, x0 + tw + geo::kToggleGap * s, cy, shown.ptr, shown.len, w::color(e, KILN_UI_TOKEN_INK), it.alpha,
            KILN_RENDER_TEXT_CENTER_Y);
    w::end(it, e);
    return it.result;
}

// ---- check box ----
uint32_t KILN_CALL t_check(KilnStr id, KilnStr label, bool* value, uint32_t flags, KilnStr error) {
    if (!ready() || !value) return 0;
    const w::Env e = w::env();
    const float s = e.s, box = geo::kCheckBox * s, pad = geo::kCheckPad * s, gap = geo::kCheckGap * s;
    float lw = 0, lh = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, label.ptr, label.len, 0, &lw, &lh);
    const float wpx = pad + box + (label.len ? gap + lw : 0) + pad, hpx = std::max(box, lh) + 2 * pad;
    w::Item it;
    if (!w::begin(it, e, id, wpx, hpx, flags, error, ImGuiButtonFlags_None)) return 0;
    if (it.pressed) {
        *value = !*value;
        it.result |= KILN_UI_W_CHANGED;
        w::sound(it, KILN_UI_SOUND_TOGGLE);
    }
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float cy = (it.y0 + it.y1) * 0.5f + it.travel, bx0 = it.x0 + pad, by0 = cy - box * 0.5f, bx1 = bx0 + box, by1 = by0 + box;
    if (it.hover > 0.001f) w::hover_glow(d, e, it.x0, it.y0, it.x1, it.y1, it.hover, it.alpha);
    w::rect(d, bx0, by0, bx1, by1, w::color(e, KILN_UI_TOKEN_FIELD), it.alpha);
    w::rect(d, bx0, by0, bx1, by1, w::color(e, KILN_UI_TOKEN_TOOLTIP_EDGE), it.alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    if (*value) {  // the plate's check mark: a short stroke down, a long one up
        const ImVec2 p[3] = {ImVec2(bx0 + box * 0.22f, by0 + box * 0.50f), ImVec2(bx0 + box * 0.42f, by0 + box * 0.74f),
                             ImVec2(bx0 + box * 0.80f, by0 + box * 0.20f)};
        d->AddPolyline(p, 3, im(w::color(e, KILN_UI_TOKEN_CAPTION_GOLD), it.alpha), ImDrawFlags_None, geo::kCheckStroke * s);
    }
    if (label.len)
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, bx1 + gap, cy, label.ptr, label.len, w::color(e, KILN_UI_TOKEN_INK), it.alpha,
                KILN_RENDER_TEXT_CENTER_Y);
    w::end(it, e);
    return it.result;
}

// ---- slider ----
// slider and slider_map: `m` maps the track to the values (slider_map), null for the linear slider over lo..hi.
uint32_t slider_impl(KilnStr id, KilnStr label, float* value, float lo, float hi, float step, KilnStr format, uint32_t flags,
                     KilnStr error, const ws::SliderMap* m) {
    if (!ready() || !value) return 0;
    ImGuiContext& g = *GImGui;
    const w::Env e = w::env();
    if (m) lo = m->k[0].value, hi = m->k[m->n - 1].value;
    ws::sane_range(lo, hi);
    if (!(step >= 0) || !std::isfinite(step)) step = 0;
    const float s = e.s, pad = geo::kSliderPad * s, gap = geo::kSliderGap * s;
    lead_label(e, label, e.alpha * ((flags & KILN_UI_W_DISABLED) ? ws::kDisabledAlpha : 1.0f));
    // the value text's width: the widest of the ends, so the track does not move as the value changes
    char text[64];
    float vw = geo::kValueMinW * s, tmpw = 0, tmph = 0;
    for (float v : {lo, hi}) {
        const size_t n = ws::format_value(text, sizeof text, format.ptr, format.len, v, step);
        w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, text, n, 0, &tmpw, &tmph);
        vw = std::max(vw, tmpw);
    }
    float track_w = geo::kTrackW * s;
    float total = pad + track_w + gap + vw + pad;
    if (const float nw = next_width(0); nw > 0) {
        total = nw;
        track_w = std::max(geo::kKnobW * s * 2, total - 2 * pad - gap - vw);
    }
    const float hpx = std::max(geo::kKnobH * s, line_px(e, e.t.type[theme::type_index(KILN_TEXT_STYLE_UI_CONTROL)].size)) + 2 * pad;
    std::string idz;
    zstr(id, idz);
    // while its value is typed the number field has the item (ImGui's button behaviour would end the edit)
    const bool typing = ImGui::TempInputIsActive(ImGui::GetID(idz.c_str()));
    const bool placed = g_place.on;  // (begin() takes it)
    w::Item it;
    if (!w::begin(it, e, id, total, hpx, flags, error, typing ? w::kNoBehaviour : ImGuiButtonFlags_PressedOnClick)) return 0;
    ws::Anim& a = *it.anim;
    // a place() narrower than the default width: the track gives way, so the value text keeps its gap (never runs into it),
    // down to two knobs' width as a narrow SetNextItemWidth's; a slider not placed keeps its track as it was
    if (placed) track_w = std::min(track_w, std::max(geo::kKnobW * s * 2, (it.x1 - it.x0) - 2 * pad - gap - vw));
    const float tx0 = it.x0 + pad, tx1 = tx0 + track_w, vx0 = tx1 + gap, vx1 = it.x1 - pad;
    const float cy = (it.y0 + it.y1) * 0.5f;
    float v = ws::snap(*value, lo, hi, 0);
    const bool by_nav = it.pressed && g.NavActivatePressedId == it.id;
    bool start_edit = false;
    // a press: on the value text (or A / Enter) types a number; on the track drags
    if (it.pressed && !it.disabled) {
        if (by_nav || g.IO.MousePos.x >= vx0 - gap * 0.5f) start_edit = true;
        else a.wheel = 0, a.active = false;
    }
    const bool editing = g.ActiveId == it.id && g.TempInputId == it.id;
    const bool dragging = !editing && !start_edit && it.held && g.ActiveId == it.id && g.ActiveIdSource == ImGuiInputSource_Mouse;
    bool stepped = false;
    if (dragging && track_w > 0) {
        const float at = (g.IO.MousePos.x - tx0) / track_w;
        const float nv = m ? ws::snap(ws::map_value(*m, std::clamp(at, 0.0f, 1.0f)), lo, hi, step) : ws::at_fraction(at, lo, hi, step);
        if (nv != v) v = nv, stepped = true;
    }
    // keys and the pad: left / right one step, ten with LT / RT held; the nav move they would make is cancelled
    bool key_held = false;
    if (it.focused && !editing && !start_edit && !it.disabled && !it.specimen) {
        const KilnUiWidgetsInput in = input_now();
        const bool trig = ImGui::IsKeyDown(ImGuiKey_GamepadL2) || ImGui::IsKeyDown(ImGuiKey_GamepadR2) || in.left_trigger > 0.5f ||
                          in.right_trigger > 0.5f;
        int dir = 0;
        for (ImGuiKey k : {ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft})
            if (ImGui::IsKeyPressed(k, true)) dir = -1;
        for (ImGuiKey k : {ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight})
            if (ImGui::IsKeyPressed(k, true)) dir = 1;
        for (ImGuiKey k : {ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_RightArrow,
                           ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight})
            key_held = key_held || ImGui::IsKeyDown(k);
        if (dir) {
            const int n = ws::key_steps(dir, trig);
            const float nv = m ? ws::map_step_by(*m, v, n, lo, hi, step) : ws::step_by(v, n, lo, hi, step);
            if (nv != v) v = nv, stepped = true;
        }
        if (key_held && (g.NavMoveDir == ImGuiDir_Left || g.NavMoveDir == ImGuiDir_Right)) ImGui::NavMoveRequestCancel();
    }
    // the mouse wheel: only after the pointer rested on it and the page has been still (else the page scrolls)
    watch_scroll(g.CurrentWindow);
    if (!it.disabled && !it.specimen && !editing) {
        const bool rule = ws::wheel_applies(it.hovered, ui_ms(), g_pointer_moved, region_moved(g.CurrentWindow));
        const bool owned = ImGui::GetKeyOwner(ImGuiKey_MouseWheelY) == it.id;
        if (owned && g.IO.MouseWheel != 0) {
            if (rule) {
                const int n = ws::wheel_notches(g.IO.MouseWheel, a.wheel);
                if (n) {
                    const float nv = m ? ws::map_step_by(*m, v, n, lo, hi, step) : ws::step_by(v, n, lo, hi, step);
                    if (nv != v) v = nv, stepped = true;
                }
            } else {  // claimed, but the pointer moved since: scroll what the page's wheel would (ImGui's choice: the hovered
                      // window, else the first parent that can scroll)
                ImGuiWindow* win = g.HoveredWindow;
                while (win && (win->ScrollMax.y == 0.0f || (win->Flags & (ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMouseInputs))) &&
                       (win->Flags & ImGuiWindowFlags_ChildWindow))
                    win = win->ParentWindow;
                if (win && win->ScrollMax.y != 0.0f && !(win->Flags & (ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMouseInputs))) {
                    const float step_px = ImTrunc(ImMin(2 * win->FontRefSize, win->InnerRect.GetHeight() * 0.67f));
                    ImGui::SetScrollY(win, win->Scroll.y - g.IO.MouseWheel * step_px);
                }
            }
        }
        if (rule) ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, it.id);  // this frame's and the next frame's wheel are the slider's
    }
    if (stepped && v != *value) {
        *value = v;
        it.result |= KILN_UI_W_CHANGED;
        w::sound(it, KILN_UI_SOUND_SLIDER);
    }
    // one gesture for a drag or a held key (one Undo step)
    const bool was_active = a.active;
    a.active = dragging || key_held;
    if (a.active && !was_active) it.result |= KILN_UI_W_GESTURE_BEGIN;
    if (!a.active && was_active) it.result |= KILN_UI_W_GESTURE_END;
    if (dragging) it.result |= KILN_UI_W_ACTIVE;

    ImDrawList* d = ImGui::GetWindowDrawList();
    if (it.hover > 0.001f) w::hover_glow(d, e, it.x0, it.y0, it.x1, it.y1, it.hover, it.alpha);
    const float f = m ? ws::map_fraction(*m, ws::snap(*value, lo, hi, 0)) : ws::fraction(*value, lo, hi);
    const float ty = cy + it.travel, th = geo::kTrackH * s, kx = tx0 + track_w * f;
    // the track: the filled part in the slider gold, the rest sunken, a fine edge
    w::rect(d, tx0, ty - th * 0.5f, tx1, ty + th * 0.5f, ws::mix(w::color(e, KILN_UI_TOKEN_FIELD), w::color(e, KILN_UI_TOKEN_PANEL_DARK), 0.3f), it.alpha);
    w::rect(d, tx0, ty - th * 0.5f, kx, ty + th * 0.5f, w::color(e, KILN_UI_TOKEN_SLIDER_FILL), it.alpha);
    w::rect(d, tx0, ty - th * 0.5f, tx1, ty + th * 0.5f, ws::mix(w::color(e, KILN_UI_TOKEN_DIVIDER), w::color(e, KILN_UI_TOKEN_RULE), 0.3f), it.alpha,
            e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    // the knob: the game's
    const float kw = geo::kKnobW * s, kh = geo::kKnobH * s;
    if (!w::art(d, e, KILN_UI_ART_SLIDER_KNOB, kx - kw * 0.5f, ty - kh * 0.5f, kx + kw * 0.5f, ty + kh * 0.5f,
                0xffffffffu, it.alpha, nullptr, nullptr, KILN_UI_NINE_STRETCH)) {
        diamond(d, kx, ty, kh * 0.42f, im(w::color(e, KILN_UI_TOKEN_TRIM), it.alpha));
        diamond(d, kx, ty, kh * 0.22f, im(w::color(e, KILN_UI_TOKEN_PANEL_DARK), it.alpha));
    }
    // the value: text, or a number field while it is typed
    if (start_edit) {
        ws::edit_text(g_edit_buf, sizeof g_edit_buf, *value, step);
        a.wheel = 0;
    }
    if (start_edit || editing || typing) {
        const ImRect vb(ImVec2(vx0 - 4 * s, it.y0 + pad * 0.5f), ImVec2(vx1 + 4 * s, it.y1 - pad * 0.5f));
        const float fpx = type_px(e, KILN_TEXT_STYLE_UI_CONTROL);
        const bool font = push_font_em(style_font(KILN_UI_FONT_GAME), fpx);
        // every style value ImGui's text edit reads, from the tokens (not the look the slider is drawn in)
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6 * s, std::max(0.0f, (vb.GetHeight() - ImGui::GetFontSize()) * 0.5f)));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_FIELD), 1)));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_FIELD), 1)));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_FIELD), 1)));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_INK), 1)));
        ImGui::PushStyleColor(ImGuiCol_InputTextCursor, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_GOLD), 1)));
        ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImGui::ColorConvertU32ToFloat4(im(ws::alpha_times(w::color(e, KILN_UI_TOKEN_GOLD), 0.35f), 1)));
        ImGui::PushClipRect(vb.Min, vb.Max, true);  // the label part of the id is not drawn
        ImGui::TempInputText(vb, it.id, idz.c_str(), g_edit_buf, sizeof g_edit_buf, ImGuiInputTextFlags_CharsScientific | ImGuiInputTextFlags_CharsNoBlank);
        ImGui::PopClipRect();
        ImGui::PopStyleColor(6);
        ImGui::PopStyleVar(3);
        if (font) ImGui::PopFont();
        w::rect(d, vb.Min.x, vb.Min.y, vb.Max.x, vb.Max.y, w::color(e, KILN_UI_TOKEN_GOLD), it.alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
        const bool still = g.ActiveId == it.id && g.TempInputId == it.id;
        if (!start_edit && !still) {  // the edit ended: Enter or a click elsewhere commits, Esc / B cancels
            const bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, ImGuiInputFlags_None, it.id) ||
                                ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, ImGuiInputFlags_None, it.id);
            if (cancel) {
                it.result |= KILN_UI_W_CANCELLED;
                w::sound(it, KILN_UI_SOUND_CANCEL);
            } else {
                bool ok = false;
                const float nv = ws::commit_typed(g_edit_buf, std::strlen(g_edit_buf), *value, lo, hi, step, &ok);
                if (nv != *value) {
                    *value = nv;
                    it.result |= KILN_UI_W_CHANGED;
                }
                it.result |= KILN_UI_W_SUBMITTED;
                w::sound(it, ok ? KILN_UI_SOUND_SLIDER : KILN_UI_SOUND_ERROR);
            }
        } else {
            it.result |= KILN_UI_W_ACTIVE;
        }
    } else {
        const size_t n = ws::format_value(text, sizeof text, format.ptr, format.len, *value, step);
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, vx1, ty, text, n, w::color(e, KILN_UI_TOKEN_INK), it.alpha,
                KILN_RENDER_TEXT_RIGHT | KILN_RENDER_TEXT_CENTER_Y);
    }
    w::end(it, e);
    return it.result;
}

uint32_t KILN_CALL t_slider(KilnStr id, KilnStr label, float* value, float lo, float hi, float step, KilnStr format, uint32_t flags,
                            KilnStr error) {
    return slider_impl(id, label, value, lo, hi, step, format, flags, error, nullptr);
}

// show_focus (0.2.0-dev.32.23): ImGui's navigation cursor shown, as a navigation key would (a window that took the focus on
// a press of its own: ImGui shows it only after a move)
void KILN_CALL t_show_focus() {
    if (!ready()) return;
    ImGui::SetNavCursorVisible(true);
}

// slider_map (0.2.0-dev.32.23): knots that do not make a mapping draw the linear slider between the first and the last value
uint32_t KILN_CALL t_slider_map(KilnStr id, KilnStr label, float* value, const KilnUiSliderKnot* knots, uint32_t count, float step,
                                KilnStr format, uint32_t flags, KilnStr error) {
    if (ws::map_ok(knots, count)) {
        const ws::SliderMap m{knots, count};
        return slider_impl(id, label, value, 0, 0, step, format, flags, error, &m);
    }
    const bool ends = knots && count >= 1 && count <= KILN_UI_SLIDER_KNOTS_MAX;
    return slider_impl(id, label, value, ends ? knots[0].value : 0.0f, ends ? knots[count - 1].value : 1.0f, step, format, flags, error,
                       nullptr);
}

// ---- drop-down ----
// The open list's rows, under a box (in the pop-up, or in place for a specimen). Answers the row chosen, else -1.
int32_t choice_rows(const w::Env& e, float x0, float y0, float w, const KilnStr* choices, uint32_t count, int32_t current, float alpha,
                    bool interactive, bool appearing) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float s = e.s, rh = line_px(e, geo::kChoiceText) + 2 * geo::kChoicePadY * s;
    int32_t chosen = -1;
    for (uint32_t i = 0; i < count; ++i) {
        const float ry0 = y0 + rh * static_cast<float>(i), ry1 = ry0 + rh;
        bool hovered = false, held = false, focused = false;
        if (interactive) {
            ImGuiWindow* win = ImGui::GetCurrentWindow();
            const ImGuiID rid = win->GetID(static_cast<int>(i));
            const ImRect bb(ImVec2(x0, ry0), ImVec2(x0 + w, ry1));
            ImGui::ItemSize(bb.GetSize());
            if (!ImGui::ItemAdd(bb, rid)) continue;  // scrolled out of a cut list: laid out (and navigable), not drawn
            if (ImGui::ButtonBehavior(bb, rid, &hovered, &held)) chosen = static_cast<int32_t>(i);
            if (appearing && static_cast<int32_t>(i) == current) ImGui::SetItemDefaultFocus();
            focused = GImGui->NavId == rid && GImGui->NavCursorVisible;
        }
        const bool cur = static_cast<int32_t>(i) == current;
        if (cur) w::rect(d, x0, ry0, x0 + w, ry1, w::color(e, KILN_UI_TOKEN_HOVER), alpha);
        else if (hovered || focused) w::rect(d, x0, ry0, x0 + w, ry1, w::color(e, KILN_UI_TOKEN_HOVER_CONTROL), alpha);
        if (focused) w::rect(d, x0 + s, ry0 + s, x0 + w - s, ry1 - s, w::color(e, KILN_UI_TOKEN_GOLD), alpha, e.t.metrics[KILN_UI_METRIC_FOCUS_WIDTH] * s * 0.5f);
        float tx = x0 + geo::kChoicePadX * s;
        if (cur) {
            diamond(d, tx + geo::kChoiceDiamond * 0.5f * s, (ry0 + ry1) * 0.5f, geo::kChoiceDiamond * 0.5f * s, im(w::color(e, KILN_UI_TOKEN_CAPTION_GOLD), alpha));
            tx += (geo::kChoiceDiamond + 6) * s;
        }
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, tx, (ry0 + ry1) * 0.5f, choices[i].ptr, choices[i].ptr ? choices[i].len : 0,
                w::color(e, cur ? KILN_UI_TOKEN_CAPTION_GOLD : KILN_UI_TOKEN_INK), alpha, KILN_RENDER_TEXT_CENTER_Y, geo::kChoiceText);
    }
    return chosen;
}
float choices_height(const w::Env& e, uint32_t count) {
    return (line_px(e, geo::kChoiceText) + 2 * geo::kChoicePadY * e.s) * static_cast<float>(count) +
           2 * e.t.metrics[KILN_UI_METRIC_HAIRLINE] * e.s;
}

uint32_t KILN_CALL t_dropdown(KilnStr id, KilnStr label, int32_t* index, const KilnStr* choices, uint32_t count, uint32_t flags, KilnStr error) {
    if (!ready() || !index || (count && !choices)) return 0;
    const w::Env e = w::env();
    const float s = e.s;
    lead_label(e, label, e.alpha * ((flags & KILN_UI_W_DISABLED) ? ws::kDisabledAlpha : 1.0f));
    const float wpx = next_width(geo::kFieldW * s);
    const float hpx = ((flags & KILN_UI_W_COMPACT) ? geo::kCompactControlH : e.t.metrics[KILN_UI_METRIC_CONTROL_HEIGHT]) * s;
    const bool specimen_open = g_specimen_open;
    const float list_h = specimen_open ? choices_height(e, count) : 0;
    w::Item it;
    if (!w::begin(it, e, id, wpx, hpx, flags, error, ImGuiButtonFlags_None)) return 0;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (list_h > 0 && !(it.error && it.error_len)) ImGui::ItemSize(ImVec2(0, list_h));  // the specimen's list keeps its room
    const ImGuiID popup = ImHashStr("##choices", 0, it.id);
    ws::Anim& a = *it.anim;
    if (it.pressed && count) {
        ImGui::OpenPopupEx(popup, ImGuiPopupFlags_None);
        w::sound(it, KILN_UI_SOUND_CLICK);
    }
    const bool open = it.open || ImGui::IsPopupOpen(popup, ImGuiPopupFlags_None);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float x0 = it.x0, x1 = it.x1, y0 = it.y0 + it.travel, y1 = it.y1 + it.travel;
    if (it.hover > 0.001f && !open) w::hover_glow(d, e, x0, y0, x1, y1, it.hover, it.alpha);
    const uint32_t ground = open ? w::color(e, KILN_UI_TOKEN_HOVER_CONTROL)
                                 : ws::mix(w::color(e, KILN_UI_TOKEN_FIELD), w::color(e, KILN_UI_TOKEN_HOVER_CONTROL), 0.25f * it.hover);
    w::rect(d, x0, y0, x1, y1, ground, it.alpha);
    w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_FIELD_EDGE), it.alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    const float cw = geo::kChevron * s, cx = x1 - geo::kSelectPadX * s - cw * 0.5f, cy = (y0 + y1) * 0.5f;
    chevron(d, cx, cy, cw, open, im(w::color(e, KILN_UI_TOKEN_TRIM), it.alpha), 1.5f * s);
    if (ws::valid_index(*index, count)) {
        d->PushClipRect(ImVec2(x0, y0), ImVec2(cx - cw, y1), true);
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, x0 + geo::kSelectPadX * s, cy, choices[*index].ptr, choices[*index].ptr ? choices[*index].len : 0,
                w::color(e, KILN_UI_TOKEN_INK), it.alpha, KILN_RENDER_TEXT_CENTER_Y);
        d->PopClipRect();
    }
    if (it.open) {  // the specimen: the list in place under the box
        const float ly0 = y1, hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
        w::rect(d, x0, ly0, x1, ly0 + list_h, w::color(e, KILN_UI_TOKEN_FIELD), it.alpha);
        choice_rows(e, x0 + hl, ly0 + hl, x1 - x0 - 2 * hl, choices, count, *index, it.alpha, false, false);
        w::rect(d, x0, ly0, x1, ly0 + list_h, w::color(e, KILN_UI_TOKEN_FIELD_EDGE), it.alpha, hl);
    } else if (open) {  // the pop-up: the game's fancy box under the box, as wide; above it when the screen has more room
                        // there, and never taller than the room (a long list scrolls)
        const float hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const float full = choices_height(e, count), row = choices_height(e, 1);
        const float below = vp->Pos.y + vp->Size.y - y1, above = y0 - vp->Pos.y;
        const bool up = full > below && above > below;
        const float lh = std::min(full, std::max(row, up ? above : below));
        const bool cut = lh < full;
        ImGui::SetNextWindowPos(ImVec2(x0, up ? y0 - lh : y1));
        ImGui::SetNextWindowSize(ImVec2(x1 - x0, lh));
        const w::ContainerStyle container(e);  // its scrollbar, rounding and borders: the tokens', in any look
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(hl, hl));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, hl);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_FIELD), it.alpha)));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_FIELD_EDGE), it.alpha)));
        if (ImGui::BeginPopupEx(popup, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoSavedSettings | (cut ? 0 : ImGuiWindowFlags_NoScrollbar))) {
            const bool appearing = ImGui::IsWindowAppearing();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float rw = cut ? std::max(1.0f, ImGui::GetContentRegionAvail().x) : x1 - x0 - 2 * hl;  // beside its scrollbar
            const int32_t chosen = choice_rows(e, at.x, at.y, rw, choices, count, *index, it.alpha, true, appearing);
            if (chosen >= 0) {
                if (chosen != *index) it.result |= KILN_UI_W_CHANGED;
                *index = chosen;
                a.active = false;
                ImGui::CloseCurrentPopup();
                w::sound(it, KILN_UI_SOUND_CONFIRM);
            } else {
                a.active = true;
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(4);
    }
    (void)win;
    // closed without a choice (Esc / B, a click elsewhere)
    if (!it.open && a.active && !ImGui::IsPopupOpen(popup, ImGuiPopupFlags_None)) {
        a.active = false;
        it.result |= KILN_UI_W_CANCELLED;
        w::sound(it, KILN_UI_SOUND_CANCEL);
    }
    if (open) it.result |= KILN_UI_W_ACTIVE;
    if (it.open) it.y1 += list_h;  // the specimen's list is part of it: the edge, the focus outline and the message go round it
    w::end(it, e);
    return it.result;
}

// ---- text field and search ----
// ImGui's InputText draws the text; the box, placeholder, states and decorations are Kiln's. Colours are pushed at full
// alpha: ImGui multiplies them by the style's (the player's opacity, and BeginDisabled's 0.48).
struct FieldStyle {
    int colors = 0, vars = 0;
    bool font = false;
};
FieldStyle push_field(const w::Env& e, float pad_x, float h) {
    FieldStyle f;
    f.font = push_font_em(style_font(KILN_UI_FONT_GAME), type_px(e, KILN_TEXT_STYLE_UI_CONTROL));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad_x, std::max(0.0f, (h - ImGui::GetFontSize()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, ws::kDisabledAlpha);
    f.vars = 4;
    const ImVec4 clear(0, 0, 0, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, clear);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_INK), 1)));
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_GOLD), 1)));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImGui::ColorConvertU32ToFloat4(im(ws::alpha_times(w::color(e, KILN_UI_TOKEN_GOLD), 0.35f), 1)));
    f.colors = 6;
    return f;
}
void pop_field(const FieldStyle& f) {
    ImGui::PopStyleColor(f.colors);
    ImGui::PopStyleVar(f.vars);
    if (f.font) ImGui::PopFont();
}

// The sunken box a field draws in, before its text: the ground (hovered from last frame) and the edge.
void field_box(ImDrawList* d, const w::Env& e, float x0, float y0, float x1, float y1, float hover, float alpha) {
    if (hover > 0.001f) w::hover_glow(d, e, x0, y0, x1, y1, hover, alpha);
    w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_FIELD), alpha);
    w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_FIELD_EDGE), alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * e.s);
}

// The InputText a field wraps, in `bb` (its ImGui id: `label`, "##..." so nothing is drawn beside it). The field's frame
// is `frame` (the layout continues after it on the same line). placed: the cursor stays where it was.
struct FieldRun {
    bool changed = false, active = false, activated = false, deactivated = false, hovered = false, focused = false, submitted = false,
         cancelled = false;
};
FieldRun run_field(const w::Env& e, const char* label, ImGuiID id, char* buf, size_t cap, const ImRect& bb, const ImRect& frame, float pad_x,
                   uint32_t flags, ImGuiInputTextFlags extra, bool placed, bool focus_now) {
    FieldRun r;
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = g.CurrentWindow;
    const ImVec2 back = win->DC.CursorPos, back_prev = win->DC.CursorPosPrevLine, back_max = win->DC.CursorMaxPos;
    const float back_line = win->DC.PrevLineSize.y, back_cur = win->DC.CurrLineSize.y;
    win->DC.CursorPos = bb.Min;
    const std::string before(buf, strnlen(buf, cap));
    const bool disabled = (flags & KILN_UI_W_DISABLED) != 0;
    const FieldStyle fs = push_field(e, pad_x, bb.GetHeight());
    if (disabled) ImGui::BeginDisabled(true);
    if (focus_now) ImGui::SetKeyboardFocusHere(0);
    ImGui::InputTextEx(label, nullptr, buf, static_cast<int>(std::min<size_t>(cap, INT32_MAX)), bb.GetSize(), extra);
    if (disabled) ImGui::EndDisabled();
    pop_field(fs);
    if ((flags & KILN_UI_W_DEFAULT_FOCUS) && !disabled) ImGui::SetItemDefaultFocus();
    r.hovered = ImGui::IsItemHovered();
    r.active = ImGui::IsItemActive();
    r.activated = ImGui::IsItemActivated();
    r.deactivated = ImGui::IsItemDeactivated();
    r.focused = g.NavId == id;
    r.changed = before != std::string(buf, strnlen(buf, cap));
    if (r.deactivated) {
        r.submitted = ImGui::IsKeyPressed(ImGuiKey_Enter, ImGuiInputFlags_None, id) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, ImGuiInputFlags_None, id);
        r.cancelled = !r.submitted && (ImGui::IsKeyPressed(ImGuiKey_Escape, ImGuiInputFlags_None, id) ||
                                       ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, ImGuiInputFlags_None, id));
    }
    note_text(buf, strnlen(buf, cap));
    if (placed) {  // place(): the layout does not move
        win->DC.CursorPos = back, win->DC.CursorPosPrevLine = back_prev, win->DC.CursorMaxPos = back_max;
        win->DC.PrevLineSize.y = back_line, win->DC.CurrLineSize.y = back_cur;
    } else {  // the field's frame, not the InputText inside it, is what a following SameLine continues after
        win->DC.CursorPosPrevLine.x = frame.Max.x;
        win->DC.CursorMaxPos.x = std::max(win->DC.CursorMaxPos.x, frame.Max.x);
    }
    return r;
}

// A field's animation and sounds after its InputText ran (begin's kCallerLays leaves them to the caller).
void settle(w::Item& it, const w::Env& e, const FieldRun& r) {
    ImGuiContext& g = *GImGui;
    if (it.specimen) return;
    ws::Anim& a = *it.anim;
    const float dt = a.frame >= 0 && a.frame != g.FrameCount ? g.IO.DeltaTime * 1000.0f : 0.0f;
    const bool nav_focus = r.focused && g.NavCursorVisible;
    const ws::Edges ed = ws::advance(a, r.hovered && !it.disabled, nav_focus, false, r.active, dt, e.t.motion[KILN_UI_MOTION_HOVER_MS],
                                     e.t.motion[KILN_UI_MOTION_PRESS_MS]);
    a.frame = g.FrameCount;
    if (ed.hover_rose && !nav_focus) play(KILN_UI_SOUND_HOVER);
    if (ed.focus_rose) play(KILN_UI_SOUND_FOCUS);
    it.hovered = r.hovered;
    it.focused = r.focused || r.active;
    it.focus_shown = !it.disabled && (nav_focus || r.active);
    it.result = w::on(r.hovered, KILN_UI_W_HOVERED) | w::on(it.focused, KILN_UI_W_FOCUSED) | w::on(r.active, KILN_UI_W_ACTIVE) |
                w::on(r.changed, KILN_UI_W_CHANGED) | ws::gesture_bits(ed) | w::on(r.submitted, KILN_UI_W_SUBMITTED) |
                w::on(r.cancelled, KILN_UI_W_CANCELLED);
}

// The InputText's label: the id with "##" in front (nothing drawn beside the field; a "name###id" keeps its id, as "###"
// starts the hash again), up to a NUL as begin() hashes it.
std::string field_label(KilnStr id) {
    std::string s(id.ptr ? id.ptr : "", id_bytes(id));
    return s.rfind("##", 0) == 0 ? s : "##" + s;
}

// After a field: the error message's line under it (InputText laid out only the field).
void field_error_room(const w::Item& it, const w::Env& e, bool placed) {
    const float h = error_height(it, e);
    if (h <= 0 || placed) return;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    win->DC.CursorPos.y += h;
    win->DC.CursorMaxPos.y = std::max(win->DC.CursorMaxPos.y, win->DC.CursorPos.y);
}

uint32_t KILN_CALL t_text_field(KilnStr id, KilnStr label, char* buf, size_t cap, KilnStr placeholder, uint32_t flags, KilnStr error) {
    if (!ready() || !buf || !cap) return 0;
    buf[cap - 1] = '\0';
    const w::Env e = w::env();
    const float s = e.s;
    lead_label(e, label, e.alpha * ((flags & KILN_UI_W_DISABLED) ? ws::kDisabledAlpha : 1.0f));
    const float wpx = next_width(geo::kFieldW * s);
    const float hpx = ((flags & KILN_UI_W_COMPACT) ? geo::kCompactControlH : e.t.metrics[KILN_UI_METRIC_CONTROL_HEIGHT]) * s;
    const std::string lab = field_label(id);
    const bool placed = g_place.on;
    w::Item it;
    if (!w::begin(it, e, KilnStr{lab.data(), lab.size()}, wpx, hpx, flags, error, w::kCallerLays)) return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImRect frame(ImVec2(it.x0, it.y0), ImVec2(it.x1, it.y1));
    field_box(d, e, it.x0, it.y0, it.x1, it.y1, it.hover, it.alpha);
    const FieldRun r = run_field(e, lab.c_str(), it.id, buf, cap, frame, frame, geo::kFieldPadX * s, flags, ImGuiInputTextFlags_None, placed, false);
    settle(it, e, r);
    if (it.specimen && it.focus_shown) {  // the caret the plate draws
        float tw = 0, th = 0;
        w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, buf, std::strlen(buf), 0, &tw, &th);
        const float cx = it.x0 + geo::kFieldPadX * s + tw + 2 * s;
        w::rect(d, cx, (it.y0 + it.y1) * 0.5f - th * 0.45f, cx + s, (it.y0 + it.y1) * 0.5f + th * 0.45f, w::color(e, KILN_UI_TOKEN_GOLD), it.alpha);
    }
    if (!buf[0] && placeholder.len)
        w::text(d, e, KILN_TEXT_STYLE_UI_PLACEHOLDER, it.x0 + geo::kFieldPadX * s, (it.y0 + it.y1) * 0.5f, placeholder.ptr, placeholder.len,
                w::color(e, KILN_UI_TOKEN_PLACEHOLDER), it.alpha, KILN_RENDER_TEXT_CENTER_Y);
    if (r.submitted) w::sound(it, KILN_UI_SOUND_CONFIRM);
    field_error_room(it, e, placed);
    w::end(it, e);
    return it.result;
}

uint32_t KILN_CALL t_search(KilnStr id, char* buf, size_t cap, KilnStr placeholder, uint32_t flags, KilnStr error) {
    if (!ready() || !buf || !cap) return 0;
    buf[cap - 1] = '\0';
    ImGuiContext& g = *GImGui;
    const w::Env e = w::env();
    const float s = e.s;
    const float wpx = next_width(geo::kFieldW * s);
    const float hpx = ((flags & KILN_UI_W_COMPACT) ? geo::kCompactControlH : e.t.metrics[KILN_UI_METRIC_CONTROL_HEIGHT]) * s;
    const std::string lab = field_label(id);
    const bool placed = g_place.on;
    w::Item it;
    if (!w::begin(it, e, KilnStr{lab.data(), lab.size()}, wpx, hpx, flags, error, w::kCallerLays)) return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImGuiID input_id = it.id;
    const float pad = geo::kSearchPadX * s, mag = geo::kMagnifier * s, hit = geo::kClearHit * s;
    const bool disabled = (flags & KILN_UI_W_DISABLED) != 0;
    field_box(d, e, it.x0, it.y0, it.x1, it.y1, it.hover, it.alpha);
    // the clear X first (its press empties the term before the field reads it); a mouse target only, the pad has X / Square
    bool cleared = false;
    if (ws::clear_shown(buf, cap, flags)) {
        const ImRect xb(ImVec2(it.x1 - hit - 4 * s, it.y0), ImVec2(it.x1 - 4 * s, it.y1));
        const ImGuiID xid = ImHashStr("##clear", 0, input_id);
        bool xh = false, xheld = false;
        ImGui::ItemAdd(xb, xid, nullptr, ImGuiItemFlags_NoNav);
        if (!it.specimen && ImGui::ButtonBehavior(xb, xid, &xh, &xheld) && ws::search_do(true, ws::SearchInput::ClickClear) == ws::SearchDo::Clear)
            cleared = true;
        const float cx = (xb.Min.x + xb.Max.x) * 0.5f, cy = (xb.Min.y + xb.Max.y) * 0.5f, r = geo::kClearX * 0.5f * s;
        if (xh) d->AddCircleFilled(ImVec2(cx, cy), r * 1.7f, im(w::color(e, KILN_UI_TOKEN_HOVER_CONTROL), it.alpha));
        const ImU32 xc = im(w::color(e, xh ? KILN_UI_TOKEN_INK : KILN_UI_TOKEN_SUB), it.alpha);
        d->AddLine(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), xc, 1.6f * s);
        d->AddLine(ImVec2(cx - r, cy + r), ImVec2(cx + r, cy - r), xc, 1.6f * s);
    }
    // the pad's X / Square clears while the field is focused; Esc while typing is the field's own EscapeClearsAll (the
    // first Esc clears a term, the next leaves)
    if (!it.specimen && !disabled && buf[0] && (g.NavId == input_id || g.ActiveId == input_id) &&
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) && ws::search_do(true, ws::SearchInput::PadClear) == ws::SearchDo::Clear)
        cleared = true;
    if (cleared) {
        buf[0] = '\0';
        if (g.ActiveId == input_id)
            if (ImGuiInputTextState* st = ImGui::GetInputTextState(input_id)) st->ReloadUserBufAndMoveToEnd();
        w::sound(it, KILN_UI_SOUND_TEXT_DELETE);
    }
    // Ctrl+F and Y / Triangle focus the first search drawn in a frame
    bool find = false;
    if (!it.specimen && !disabled && !(flags & KILN_UI_W_NO_FIND_KEYS) && g_find_frame != g.FrameCount) {
        g_find_frame = g.FrameCount;
        find = g.ActiveId != input_id &&
               (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal, input_id) ||
                (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)));
    }
    // the magnifier
    const float sw = geo::kMagnifierStroke * s, mr = (mag - sw) * 0.5f, mx = it.x0 + pad + mr + sw * 0.5f, my = (it.y0 + it.y1) * 0.5f - mag * 0.1f;
    const ImU32 mc = im(w::color(e, KILN_UI_TOKEN_SUB), it.alpha);
    d->AddCircle(ImVec2(mx, my), mr, mc, 0, sw);
    d->AddLine(ImVec2(mx + mr * 0.72f, my + mr * 0.72f), ImVec2(mx + mr * 0.72f + 5.4f * s, my + mr * 0.72f + 6 * s), mc, sw);
    const float tx0 = it.x0 + pad + mag + geo::kSearchGap * s - 3 * s;
    const float tx1 = std::max(tx0 + 8 * s, it.x1 - (ws::clear_shown(buf, cap, flags) ? hit + 4 * s : pad));
    const ImRect frame(ImVec2(it.x0, it.y0), ImVec2(it.x1, it.y1));
    const FieldRun r = run_field(e, lab.c_str(), input_id, buf, cap, ImRect(ImVec2(tx0, it.y0), ImVec2(tx1, it.y1)), frame, 3 * s, flags,
                                 ImGuiInputTextFlags_EscapeClearsAll, placed, find);
    settle(it, e, r);
    if (!buf[0] && placeholder.len)
        w::text(d, e, KILN_TEXT_STYLE_UI_PLACEHOLDER, tx0 + 3 * s, (it.y0 + it.y1) * 0.5f, placeholder.ptr, placeholder.len,
                w::color(e, KILN_UI_TOKEN_PLACEHOLDER), it.alpha, KILN_RENDER_TEXT_CENTER_Y);
    if (cleared) it.result |= KILN_UI_W_CHANGED;
    if (r.cancelled && buf[0]) it.result &= ~static_cast<uint32_t>(KILN_UI_W_CANCELLED);  // that Esc cleared a term
    if (r.submitted) w::sound(it, KILN_UI_SOUND_CONFIRM);
    field_error_room(it, e, placed);
    w::end(it, e);
    return it.result;
}

// ---- tabs ----
uint32_t KILN_CALL t_tabs(KilnStr id, const KilnStr* labels, uint32_t count, int32_t* selected, uint32_t flags, KilnStr error) {
    if (!ready() || !selected || (count && !labels)) return 0;
    ImGuiContext& g = *GImGui;
    const w::Env e = w::env();
    const float s = e.s, padx = geo::kTabsPadX * s, gapx = geo::kTabGap * s, tpad = geo::kTabPadX * s;
    float widths[64];
    const uint32_t n = std::min<uint32_t>(count, 64);
    float content = 2 * padx;
    for (uint32_t i = 0; i < n; ++i) {
        float tw = 0, th = 0;
        w::measure(e, KILN_TEXT_STYLE_UI_TAB, labels[i].ptr, labels[i].ptr ? labels[i].len : 0, 0, &tw, &th);
        widths[i] = tw + 2 * tpad;
        content += widths[i] + (i ? gapx : 0);
    }
    const float wpx = std::max(content, next_width(content));
    w::Item it;
    if (!w::begin(it, e, id, wpx, geo::kTabsH * s, flags, error, ImGuiButtonFlags_None)) return 0;
    // which tab the pointer is over
    int32_t under = -1;
    {
        float x = it.x0 + padx;
        for (uint32_t i = 0; i < n; ++i) {
            if (!it.specimen && g.IO.MousePos.x >= x - gapx * 0.5f && g.IO.MousePos.x < x + widths[i] + gapx * 0.5f && it.hovered)
                under = static_cast<int32_t>(i);
            x += widths[i] + gapx;
        }
    }
    int32_t sel = *selected;
    const bool by_nav = it.pressed && g.NavActivatePressedId == it.id;
    if (it.pressed && !by_nav && under >= 0) sel = under;
    else if (by_nav) sel = ws::move_choice(sel, n, 1) == sel ? 0 : ws::move_choice(sel, n, 1);  // A / Enter: the next one
    if (it.focused && !it.disabled && !it.specimen) {
        int dir = 0;
        for (ImGuiKey k : {ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft})
            if (ImGui::IsKeyPressed(k, true)) dir = -1;
        for (ImGuiKey k : {ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight})
            if (ImGui::IsKeyPressed(k, true)) dir = 1;
        if (dir) {
            sel = ws::move_choice(sel, n, dir);
            if (g.NavMoveDir == ImGuiDir_Left || g.NavMoveDir == ImGuiDir_Right) ImGui::NavMoveRequestCancel();
        }
    }
    if (sel != *selected && ws::valid_index(sel, n)) {
        *selected = sel;
        it.result |= KILN_UI_W_CHANGED;
        w::sound(it, KILN_UI_SOUND_TAB);
    }
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float y0 = it.y0 + it.travel, y1 = it.y1 + it.travel, hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
    w::rect(d, it.x0, y1 - hl, it.x1, y1, ws::mix(w::color(e, KILN_UI_TOKEN_RULE), w::color(e, KILN_UI_TOKEN_TOAST_EDGE), 0.3f), it.alpha);
    float x = it.x0 + padx;
    const float ty = (y0 + y1 - 6 * s) * 0.5f;
    for (uint32_t i = 0; i < n; ++i) {
        const bool chosen = static_cast<int32_t>(i) == *selected;
        const bool lit = chosen || static_cast<int32_t>(i) == under;
        uint32_t c = w::color(e, lit ? KILN_UI_TOKEN_INK : KILN_UI_TOKEN_MUTED);
        if (!chosen && it.specimen && it.hover > 0) c = ws::mix(c, w::color(e, KILN_UI_TOKEN_INK), 0.35f * it.hover);
        w::text(d, e, KILN_TEXT_STYLE_UI_TAB, x + widths[i] * 0.5f, ty, labels[i].ptr, labels[i].ptr ? labels[i].len : 0, c, it.alpha,
                KILN_RENDER_TEXT_CENTER_X | KILN_RENDER_TEXT_CENTER_Y);
        if (chosen) w::rect(d, x, y1 - geo::kTabRule * s, x + widths[i], y1, w::color(e, KILN_UI_TOKEN_TAB_RULE), it.alpha);
        x += widths[i] + gapx;
    }
    w::end(it, e);
    return it.result;
}

// ---- divider, value row, badge ----
void KILN_CALL t_divider(KilnStr caption, KilnStr trailing) {
    if (!ready()) return;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (win->SkipItems) return;
    const w::Env e = w::env();
    const float s = e.s;
    const float line = w::divider_line_height(e, caption, trailing);
    const float x0 = win->DC.CursorPos.x, y0 = win->DC.CursorPos.y, x1 = x0 + std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float hpx = (geo::kDividerTop + geo::kDividerBottom) * s + line;
    ImGui::ItemSize(ImVec2(x1 - x0, hpx));
    if (!ImGui::ItemAdd(ImRect(ImVec2(x0, y0), ImVec2(x1, y0 + hpx)), 0)) return;
    w::divider_line(ImGui::GetWindowDrawList(), e, x0, x1, y0 + geo::kDividerTop * s + line * 0.5f, caption, trailing, e.alpha);
}

uint32_t KILN_CALL t_value_row(KilnStr key, KilnStr value, uint32_t flags) {
    if (!ready()) return 0;
    const w::Env e = w::env();
    const float s = e.s;
    const float wpx = std::max(1.0f, next_width(ImGui::GetContentRegionAvail().x));
    w::Item it;
    if (!w::begin(it, e, KilnStr{nullptr, 0}, wpx, geo::kPairH * s, flags, KilnStr{nullptr, 0}, -1, false)) return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float cy = (it.y0 + it.y1) * 0.5f;
    float kw = 0, kh = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, key.ptr, key.len, 0, &kw, &kh);
    w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, it.x0, cy, key.ptr, key.len, w::color(e, KILN_UI_TOKEN_SUB), it.alpha, KILN_RENDER_TEXT_CENTER_Y);
    d->PushClipRect(ImVec2(it.x0 + kw + geo::kPairGap * s, it.y0), ImVec2(it.x1, it.y1), true);
    w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, it.x1, cy, value.ptr, value.len, w::color(e, it.error ? KILN_UI_TOKEN_BAD : KILN_UI_TOKEN_INK),
            it.alpha, KILN_RENDER_TEXT_RIGHT | KILN_RENDER_TEXT_CENTER_Y);
    d->PopClipRect();
    w::rect(d, it.x0, it.y1 - e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s, it.x1, it.y1, ws::alpha_times(w::color(e, KILN_UI_TOKEN_RULE), 0.4f), it.alpha);
    it.error = false;  // the value says it; no edge
    w::end(it, e);
    return it.result;
}

uint32_t KILN_CALL t_badge(KilnStr text, uint32_t tone, uint32_t flags) {
    if (!ready()) return 0;
    const w::Env e = w::env();
    const float s = e.s;
    if (flags & KILN_UI_W_ERROR) tone = KILN_UI_TONE_BAD;
    float tw = 0, th = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, text.ptr, text.len, geo::kBadgeText, &tw, &th);
    const float g = geo::kBadgeGlyph * s;
    const float wpx = 2 * geo::kBadgePadX * s + g + geo::kBadgeGap * s + tw;
    const float hpx = 2 * geo::kBadgePadY * s + std::max(geo::kBadgeText * geo::kBadgeLine * e.text_scale * s, g);
    w::Item it;
    if (!w::begin(it, e, KilnStr{nullptr, 0}, wpx, hpx, flags & ~static_cast<uint32_t>(KILN_UI_W_ERROR), KilnStr{nullptr, 0}, -1, false)) return 0;
    if (flags & KILN_UI_W_ERROR) it.error = true;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const uint32_t tc = w::color(e, ws::tone_token(tone));
    const float y0 = it.y0 + it.travel, y1 = it.y1 + it.travel, cy = (y0 + y1) * 0.5f;
    w::rect(d, it.x0, y0, it.x1, y1, ws::badge_ground(w::color(e, KILN_UI_TOKEN_BADGE), tc), it.alpha);
    w::rect(d, it.x0, y0, it.x1, y1, ws::badge_edge(tc), it.alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    w::tone_glyph(d, tone, it.x0 + geo::kBadgePadX * s + g * 0.5f, cy, g, tc, it.alpha);
    w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, it.x0 + geo::kBadgePadX * s + g + geo::kBadgeGap * s, cy, text.ptr, text.len, tc, it.alpha,
            KILN_RENDER_TEXT_CENTER_Y, geo::kBadgeText);
    w::end(it, e);
    return it.result;
}

// ---- hint ----
uint32_t KILN_CALL t_hint(uint32_t action, KilnStr label) {
    KilnUiHint h{};
    h.action = action;
    h.label = label;
    return w::hint_one(h);
}

// ---- info tip ----
void tip_tail(ImDrawList* d, const w::Env& e, float x, float y, float alpha) {
    const float t = geo::kTipTail * e.s * 0.72f;
    const ImVec2 a(x - t, y), b(x + t, y), c(x, y + t);
    d->AddTriangleFilled(a, b, c, im(w::color(e, KILN_UI_TOKEN_TOOLTIP), alpha));
    d->AddLine(b, c, im(w::color(e, KILN_UI_TOKEN_TOOLTIP_EDGE), alpha), e.t.metrics[KILN_UI_METRIC_HAIRLINE] * e.s);
    d->AddLine(a, c, im(w::color(e, KILN_UI_TOKEN_TOOLTIP_EDGE), alpha), e.t.metrics[KILN_UI_METRIC_HAIRLINE] * e.s);
}

uint32_t KILN_CALL t_info_tip(KilnStr text, uint32_t flags, KilnStr error) {
    if (!ready()) return 0;
    ImGuiContext& g = *GImGui;
    const w::Env e = w::env();
    const float s = e.s;
    float tw = 0, th = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, text.ptr, text.len, geo::kTipText, &tw, &th);
    const float bw = tw + 2 * geo::kTipPadX * s, bh = th + 2 * geo::kTipPadY * s;  // th: one line (the face's height)
    if (flags & KILN_UI_W_INLINE) {
        w::Item it;
        if (!w::begin(it, e, KilnStr{nullptr, 0}, bw, bh, flags, error, -1, false)) return 0;
        ImGui::ItemSize(ImVec2(0, geo::kTipTail * s));
        ImDrawList* d = ImGui::GetWindowDrawList();
        const float y0 = it.y0 + it.travel, y1 = it.y1 + it.travel;
        w::rect(d, it.x0, y0, it.x1, y1, w::color(e, KILN_UI_TOKEN_TOOLTIP), it.alpha);
        w::rect(d, it.x0, y0, it.x1, y1, w::color(e, KILN_UI_TOKEN_TOOLTIP_EDGE), it.alpha, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
        tip_tail(d, e, it.x0 + geo::kTipTailX * s, y1 - 0.5f * s, it.alpha);
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, it.x0 + geo::kTipPadX * s, (y0 + y1) * 0.5f, text.ptr, text.len, w::color(e, KILN_UI_TOKEN_INK),
                it.alpha, KILN_RENDER_TEXT_CENTER_Y, geo::kTipText);
        w::end(it, e);
        return it.result;
    }
    // over the widget drawn last, while it is hovered (after ImGui's tooltip delay) or has the visible focus
    const bool shown = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) ||
                       (g.LastItemData.ID && g.NavId == g.LastItemData.ID && g.NavCursorVisible);
    if (!shown || !text.len) return 0;
    const ImRect last = g.LastItemData.Rect;
    const bool err = ws::error_state(flags, error.len);
    float ew = 0, eh = 0;
    if (err && error.len) w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, error.ptr, error.len, geo::kErrorText, &ew, &eh);
    ImGui::SetNextWindowPos(ImVec2(last.Min.x, last.Min.y - geo::kTipGap * s - geo::kTipTail * s), ImGuiCond_Always, ImVec2(0, 1));
    const w::ContainerStyle container(e);  // the tooltip window's style: the tokens', in any look
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(geo::kTipPadX * s, geo::kTipPadY * s));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::ColorConvertU32ToFloat4(im(w::color(e, KILN_UI_TOKEN_TOOLTIP), e.alpha)));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(im(w::color(e, err ? KILN_UI_TOKEN_BAD : KILN_UI_TOKEN_TOOLTIP_EDGE), e.alpha)));
    if (ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_None)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, at.x, at.y, text.ptr, text.len, w::color(e, KILN_UI_TOKEN_INK), e.alpha, 0, geo::kTipText);
        float hgt = th;
        if (err && error.len) {
            std::string msg = "! ";
            msg.append(error.ptr, error.len);
            w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, at.x, at.y + hgt, msg.data(), msg.size(), w::color(e, KILN_UI_TOKEN_BAD), e.alpha, 0,
                    geo::kErrorText);
            hgt += eh;
        }
        ImGui::Dummy(ImVec2(std::max(tw, ew + 2 * s), hgt));
        ImGuiWindow* tipw = ImGui::GetCurrentWindow();
        tip_tail(ImGui::GetForegroundDrawList(tipw->Viewport), e, tipw->Pos.x + geo::kTipTailX * s, tipw->Pos.y + tipw->Size.y - 0.5f * s, e.alpha);
        ImGui::EndTooltip();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(5);
    return KILN_UI_W_HOVERED;
}

// ---- focus ring, panels ----
void KILN_CALL t_focus_ring(float x0, float y0, float x1, float y1) {
    if (!ready() || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return;
    const w::Env e = w::env();
    w::focus_outline(ImGui::GetWindowDrawList(), e, x0, y0, x1, y1, e.alpha);
}

// The panel stack of this frame, without the entries whose child window is no longer open (ended by Kiln when a mod's
// window callback threw, or left by an earlier window).
bool window_open(const ImGuiWindow* w) {
    for (const ImGuiWindowStackData& s : GImGui->CurrentWindowStack)
        if (s.Window == w) return true;
    return false;
}
void panels_sync() {
    ImGuiContext& g = *GImGui;
    if (g_panels_frame != g.FrameCount) {
        g_panels.clear();
        g_panels_frame = g.FrameCount;
    }
    std::erase_if(g_panels, [](const Panel& p) { return !window_open(p.window); });
}

bool KILN_CALL t_panel_begin(KilnStr id, uint32_t style, float width_units, float height_units) {
    if (!ready()) return false;
    panels_sync();
    if (g_panels.size() >= kMaxPanels) {
        w::take_place(nullptr, nullptr, nullptr, nullptr);  // place() was for this panel
        return false;
    }
    const w::Env e = w::env();
    const float s = e.s;
    std::string idz;
    zstr(id, idz);
    float px0 = 0, py0 = 0, px1 = 0, py1 = 0;
    ImVec2 size(std::isfinite(width_units) ? width_units * s : 0, std::isfinite(height_units) ? height_units * s : 0);
    if (w::take_place(&px0, &py0, &px1, &py1)) {
        ImGui::SetCursorScreenPos(ImVec2(px0, py0));
        size = ImVec2(px1 - px0, py1 - py0);
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 sz = ImGui::CalcItemSize(size, avail.x, avail.y);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float x0 = p.x, y0 = p.y, x1 = p.x + sz.x, y1 = p.y + sz.y;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
    float pad = e.t.metrics[KILN_UI_METRIC_SPACE_5] * s;
    switch (style) {
        case KILN_UI_PANEL_FRAMED: {
            pad = e.t.metrics[KILN_UI_METRIC_PANEL_PADDING] * s;
            const float body[4] = {0, 0, 0, 0};
            (void)body;
            if (!w::art(d, e, KILN_UI_ART_PANEL_SHAPE_FULL, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_PANEL), e.alpha, nullptr,
                        std::array<float, 4>{30 * s, 30 * s, 30 * s, 30 * s}.data()))
                w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_PANEL), e.alpha);
            w::art(d, e, KILN_UI_ART_PANEL_PATTERN, x0 + 4 * s, y0 + 4 * s, x1 - 4 * s, std::min(y1, y0 + 300 * s), w::color(e, KILN_UI_TOKEN_PATTERN),
                   e.alpha, nullptr, nullptr, KILN_UI_NINE_STRETCH);
            const float fe = e.t.metrics[KILN_UI_METRIC_FRAME_EDGE] * s;
            if (!w::art(d, e, KILN_UI_ART_FRAME_FULL, x0 - 4 * s, y0 - 4 * s, x1 + 4 * s, y1 + 4 * s, 0xffffffffu, e.alpha, nullptr,
                        std::array<float, 4>{fe, fe, fe, fe}.data(), KILN_UI_NINE_NO_CENTER))
                w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_TRIM), e.alpha, hl);
            break;
        }
        case KILN_UI_PANEL_BOOK: {
            d->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(x1, y1), im(w::color(e, KILN_UI_TOKEN_LIST_TOP), e.alpha), im(w::color(e, KILN_UI_TOKEN_LIST_TOP), e.alpha),
                                       im(w::color(e, KILN_UI_TOKEN_LIST_BOTTOM), e.alpha), im(w::color(e, KILN_UI_TOKEN_LIST_BOTTOM), e.alpha));
            w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_EDGE), e.alpha, hl);
            break;
        }
        default:
            w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_PANEL), e.alpha);
            w::rect(d, x0, y0, x1, y1, w::color(e, KILN_UI_TOKEN_EDGE), e.alpha, hl);
            break;
    }
    bool open = false;
    {
        // the child window's scrollbar, rounding and colours are the tokens' (taken at its Begin), not those of the look the
        // panel is drawn in: the same panel in an older mod's classic window, the token look or a mod's theme
        const w::ContainerStyle container(e);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        open = ImGui::BeginChild(idz.c_str(), sz, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_None);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
    if (!open) {
        ImGui::EndChild();
        return false;
    }
    g_panels.push_back(Panel{ImGui::GetCurrentWindow(), ++g_panel_serial, lists_open()});
    return true;
}

void KILN_CALL t_panel_end() {
    if (!ready()) return;
    panels_sync();
    // only the innermost open panel, and only while it is the current window (else an unbalanced call would end a mod's own
    // child, or the window itself)
    if (g_panels.empty() || g_panels.back().window != GImGui->CurrentWindow) return;
    g_panels.pop_back();
    // contents that end inside the panel's bottom padding (a page placing its actions near the frame, as the design's pages
    // do: the Mods detail's sit 24 units from it in a 32-unit padding) do not make it scroll: ImGui would count the padding
    // under them and show a scrollbar for those few pixels. They stay fully drawn (the child's clip reaches its edge);
    // contents past the edge scroll as before.
    ImGuiWindow* win = GImGui->CurrentWindow;
    const float box = win->Size.y - 2 * win->WindowPadding.y;  // the padded content box's height
    const float content = win->DC.CursorMaxPos.y - win->DC.CursorStartPos.y;
    if (content > box && content <= box + win->WindowPadding.y) win->DC.CursorMaxPos.y = win->DC.CursorStartPos.y + box;
    ImGui::EndChild();
}

const KilnUiWidgetsApi kTable = {
    {sizeof(KilnUiWidgetsApi), KILN_UI_WIDGETS_VERSION},
    &t_place, &t_state, &t_input, &t_set_glyphs,
    &t_button, &t_toggle, &t_check, &t_slider, &t_dropdown, &t_text_field, &t_search, &t_tabs, &t_divider, &t_value_row, &t_badge,
    &t_hint, &t_info_tip, &t_focus_ring, &t_panel_begin, &t_panel_end,
    &w_list_begin, &w_list_end, &w_list_row, &w_card, &w_item_slot, &w_meter, &w_hint_bar,
    &w_item_slot_look, &w_hint_bar_size,  // 0.2.0-dev.32.9
    &t_slider_map, &t_show_focus,         // 0.2.0-dev.32.23
};
static_assert(sizeof(kTable) == sizeof(KilnServiceHeader) + 31 * sizeof(void*), "kiln.ui.widgets: every slot filled");

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// internal entry points (widgets.h)
// ---------------------------------------------------------------------------------------------------------------------

const KilnUiWidgetsApi* widgets_table() { return &kTable; }

void widgets_note_scroll(uint32_t region) {
    if (ImGui::GetCurrentContext()) g_noted[region] = ui_ms();
}

void widgets_specimen(Specimen s, bool open) {
    g_specimen = s;
    g_specimen_open = open;
}

WidgetsMark widgets_mark() {
    WidgetsMark m;
    if (!ImGui::GetCurrentContext()) return m;
    panels_sync();
    m.frame = ImGui::GetFrameCount();
    m.panel_serial = g_panel_serial;
    m.lists = lists_open();
    m.window = GImGui->CurrentWindow;
    m.windows = g_window_marks.size();
    return m;
}

void widgets_unwind(const WidgetsMark& m) {
    if (!ImGui::GetCurrentContext() || m.frame != ImGui::GetFrameCount()) return;
    ImGuiContext& g = *GImGui;
    panels_sync();
    const ImGuiWindow* home = static_cast<const ImGuiWindow*>(m.window);
    const bool home_open = home && window_open(home);
    // innermost first: the lists inside the innermost panel left open, then that panel; a child window a callback left open
    // through kiln.ui's begin_child inside them is ended on the way; bounded (each step ends one window or one list)
    for (int step = 0; step < 512; ++step) {
        const bool panel = !g_panels.empty() && g_panels.back().serial > m.panel_serial;
        const int inner = std::max(m.lists, panel ? g_panels.back().lists : m.lists);
        const int open_lists = lists_open();
        if (open_lists > inner) {
            lists_end_to(open_lists - 1);
            if (lists_open() < open_lists) continue;
        }
        if (panel && g.CurrentWindow == g_panels.back().window) {
            g_panels.pop_back();
            ImGui::EndChild();
            continue;
        }
        ImGuiWindow* cur = g.CurrentWindow;
        const ImGuiWindowFlags not_plain = ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu;
        if (home_open && cur && cur != home && (cur->Flags & ImGuiWindowFlags_ChildWindow) && !(cur->Flags & not_plain)) {
            // a plain child window above the mark's window (the current one is the stack's top): one the callback opened
            // through kiln.ui's begin_child and left open, inside a panel or list or not
            ImGui::EndChild();
            panels_sync();
            if (!window_open(home)) break;
            continue;
        }
        break;
    }
    // what could not be ended (a window the callback left open between them) is forgotten here; ImGui ends it at the frame's end
    std::erase_if(g_panels, [&](const Panel& p) { return p.serial > m.panel_serial && !window_open(p.window); });
    if (g_window_marks.size() > m.windows) g_window_marks.resize(m.windows);
}

void widgets_window_begun() {
    if (!ImGui::GetCurrentContext()) return;
    if (!g_window_marks.empty() && g_window_marks.back().frame != ImGui::GetFrameCount()) g_window_marks.clear();
    g_window_marks.push_back(widgets_mark());
}

void widgets_window_ending() {
    if (!ImGui::GetCurrentContext()) return;
    const int f = ImGui::GetFrameCount();
    // the marks of windows already ended (a mod's begin without its end, ended by ImGui or an outer end) go first
    while (!g_window_marks.empty() &&
           (g_window_marks.back().frame != f || !window_open(static_cast<const ImGuiWindow*>(g_window_marks.back().window))))
        g_window_marks.pop_back();
    if (g_window_marks.empty()) return;
    const WidgetsMark m = g_window_marks.back();
    g_window_marks.pop_back();
    widgets_unwind(m);
}

namespace w {

Env env() {
    Env e;
    e.t = theme_tokens_now();
    e.s = theme_unit_pixels();
    if (!(e.s > 0) || !std::isfinite(e.s)) e.s = 1;
    e.text_scale = e.t.text_scale > 0 ? e.t.text_scale : 1;
    e.alpha = ImGui::GetCurrentContext() ? std::clamp(ImGui::GetStyle().Alpha, 0.0f, 1.0f) : 1.0f;
    return e;
}
float px(const Env& e, float units) { return units * e.s; }
uint32_t color(const Env& e, int token) {
    return token >= 0 && token < KILN_UI_TOKEN_COLOR_COUNT ? e.t.colors[token] : e.t.colors[KILN_UI_TOKEN_INK];
}

namespace {
// The token look's style at this scale and these tokens (theme_make_style), built once per change: what a container takes
struct TokenStyle {
    ImGuiStyle st;
    uint32_t revision = 0;
    float s = 0;
    bool done = false;
    uint32_t colors_hash = 0;
};
TokenStyle g_token_style;

uint32_t colors_hash(const KilnUiTokens& t) {  // a mod's push_tokens changes colours and metrics without a new revision
    uint32_t h = 2166136261u;
    auto mix = [&](const void* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
    };
    mix(t.colors, sizeof t.colors);
    mix(t.metrics, sizeof t.metrics);
    return h;
}

const ImGuiStyle& token_style(const Env& e) {
    TokenStyle& c = g_token_style;
    const uint32_t h = colors_hash(e.t);
    if (!c.done || c.revision != e.t.revision || c.s != e.s || c.colors_hash != h) {
        theme_make_style(e.t, e.s, 1.0f, c.st);  // the em only sizes frame padding, which no container uses
        c.revision = e.t.revision, c.s = e.s, c.colors_hash = h, c.done = true;
    }
    return c.st;
}
}  // namespace

ContainerStyle::ContainerStyle(const Env& e) {
    const ImGuiStyle& t = token_style(e);
    auto var = [&](ImGuiStyleVar v, float f) {
        ImGui::PushStyleVar(v, f);
        ++vars_;
    };
    auto var2 = [&](ImGuiStyleVar v, ImVec2 f) {
        ImGui::PushStyleVar(v, f);
        ++vars_;
    };
    auto col = [&](ImGuiCol c) {
        ImGui::PushStyleColor(c, t.Colors[c]);
        ++cols_;
    };
    var2(ImGuiStyleVar_WindowPadding, t.WindowPadding);
    var(ImGuiStyleVar_WindowRounding, t.WindowRounding);
    var(ImGuiStyleVar_WindowBorderSize, t.WindowBorderSize);
    var2(ImGuiStyleVar_WindowMinSize, t.WindowMinSize);
    var(ImGuiStyleVar_ChildRounding, t.ChildRounding);
    var(ImGuiStyleVar_ChildBorderSize, t.ChildBorderSize);
    var(ImGuiStyleVar_PopupRounding, t.PopupRounding);
    var(ImGuiStyleVar_PopupBorderSize, t.PopupBorderSize);
    var(ImGuiStyleVar_ScrollbarSize, t.ScrollbarSize);
    var(ImGuiStyleVar_ScrollbarRounding, t.ScrollbarRounding);
    var(ImGuiStyleVar_ScrollbarPadding, t.ScrollbarPadding);
    var(ImGuiStyleVar_GrabMinSize, t.GrabMinSize);
    for (ImGuiCol c : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_Border, ImGuiCol_BorderShadow, ImGuiCol_ScrollbarBg,
                       ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive, ImGuiCol_NavCursor})
        col(c);
}

ContainerStyle::~ContainerStyle() {
    if (cols_) ImGui::PopStyleColor(cols_);
    if (vars_) ImGui::PopStyleVar(vars_);
}

bool take_place(float* x0, float* y0, float* x1, float* y1) {
    if (!g_place.on) return false;
    g_place.on = false;
    if (!ImGui::GetCurrentContext() || g_place.frame != ImGui::GetFrameCount() || g_place.window != ImGui::GetCurrentWindowRead())
        return false;  // set in another frame or window: not this widget's
    if (!x0 || !y0 || !x1 || !y1) return true;  // consumed only
    *x0 = g_place.x0, *y0 = g_place.y0, *x1 = g_place.x1, *y1 = g_place.y1;
    return true;
}

bool begin(Item& it, const Env& e, KilnStr id, float wpx, float hpx, uint32_t flags, KilnStr error, int button_flags, bool nav) {
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = g.CurrentWindow;
    const Specimen sp = g_specimen;
    const bool sp_open = g_specimen_open;
    g_specimen = Specimen::None;
    g_specimen_open = false;
    float px0 = 0, py0 = 0, px1 = 0, py1 = 0;
    const bool placed = take_place(&px0, &py0, &px1, &py1);
    if (!win || win->SkipItems) return false;
    it = Item{};
    it.flags = flags;
    it.error_text = error.ptr;
    it.error_len = error.ptr ? error.len : 0;
    it.error = ws::error_state(flags, it.error_len);
    it.selected = (flags & KILN_UI_W_SELECTED) != 0;
    const bool outer_disabled = (g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    it.disabled = (flags & KILN_UI_W_DISABLED) != 0 || outer_disabled;
    // the id up to a NUL, as the NUL-terminated copies the text fields, the slider's number field and panels hash
    const size_t id_len = id.ptr ? id_bytes(id) : 0;
    it.id = id_len ? win->GetID(id.ptr, id.ptr + id_len) : 0;
    ImVec2 pos = win->DC.CursorPos;
    if (placed) {
        pos = ImVec2(px0, py0);
        wpx = px1 - px0;
        hpx = py1 - py0;
    }
    const ImRect bb(pos, ImVec2(pos.x + std::max(0.0f, wpx), pos.y + std::max(0.0f, hpx)));
    it.x0 = bb.Min.x, it.y0 = bb.Min.y, it.x1 = bb.Max.x, it.y1 = bb.Max.y;
    const bool caller_lays = button_flags == kCallerLays;
    const bool with_id = button_flags >= 0 || button_flags == kNoBehaviour;
    if (!placed && !caller_lays) ImGui::ItemSize(ImVec2(bb.GetWidth(), bb.GetHeight() + error_height(it, e)));
    ImGuiItemFlags extra = 0;
    if (it.disabled) extra |= ImGuiItemFlags_Disabled;
    if (!nav || !with_id || !it.id) extra |= ImGuiItemFlags_NoNav;
    if (!caller_lays && !ImGui::ItemAdd(bb, with_id ? it.id : 0, nullptr, extra)) return false;
    it.visible = true;
    if ((flags & KILN_UI_W_DEFAULT_FOCUS) && with_id && !caller_lays) ImGui::SetItemDefaultFocus();
    if (button_flags >= 0 && it.id && !it.disabled)
        it.pressed = ImGui::ButtonBehavior(bb, it.id, &it.hovered, &it.held, static_cast<ImGuiButtonFlags>(button_flags));
    else if (!caller_lays)
        it.hovered = !it.disabled && ImGui::IsItemHovered();
    // a press on a disabled control is denied input
    if (it.disabled && !outer_disabled && !caller_lays && ImGui::IsMouseHoveringRect(bb.Min, bb.Max) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered())
        play(KILN_UI_SOUND_ERROR);
    it.focused = it.id && g.NavId == it.id && g.NavWindow && g.NavWindow->RootWindowForNav == win->RootWindowForNav;
    it.focus_shown = it.focused && g.NavCursorVisible;
    const bool nav_held = it.id && g.NavActivateDownId == it.id;
    static ws::Anim scratch;
    scratch = ws::Anim{};
    it.anim = it.id ? &anim_of(it.id) : &scratch;
    ws::Anim& a = *it.anim;
    const int frame = g.FrameCount;
    if (sp != Specimen::None || sp_open) {
        it.specimen = true;
        it.hovered = sp == Specimen::Hover;
        it.held = sp == Specimen::Pressed;
        it.focused = it.focus_shown = sp == Specimen::Focused;
        it.open = sp_open;
        it.pressed = false;
        it.hover = it.hovered ? 1.0f : 0.0f;
        it.press = it.held ? 1.0f : 0.0f;
    } else if (caller_lays) {
        // the caller runs the item and settles the animation (settle())
        it.hover = theme::bezier(e.t.easing[KILN_UI_EASE_PRESS], a.hover);
    } else {
        const float dt = a.frame >= 0 && a.frame != frame ? g.IO.DeltaTime * 1000.0f : 0.0f;
        const ws::Edges ed = ws::advance(a, it.hovered, it.focus_shown, (it.held && it.hovered) || nav_held, a.active, dt,
                                         e.t.motion[KILN_UI_MOTION_HOVER_MS], e.t.motion[KILN_UI_MOTION_PRESS_MS]);
        const float* ease = e.t.easing[KILN_UI_EASE_PRESS];
        it.hover = theme::bezier(ease, a.hover);
        it.press = theme::bezier(ease, a.press);
        if (ed.hover_rose && !it.focus_shown && it.id) play(KILN_UI_SOUND_HOVER);
        if (ed.focus_rose && it.id) play(KILN_UI_SOUND_FOCUS);
    }
    if (!caller_lays) a.frame = frame;
    const ws::Look l = ws::look_of(it.hover, it.press, it.focus_shown, it.disabled && !outer_disabled ? (flags | KILN_UI_W_DISABLED) : (flags & ~static_cast<uint32_t>(KILN_UI_W_DISABLED)),
                                   it.error_len, e.alpha);
    it.hover = l.hover;
    it.press = l.press;
    it.focus_shown = l.focused;
    it.alpha = l.alpha;
    it.travel = it.press * e.t.motion[KILN_UI_MOTION_PRESS_TRAVEL] * e.s;
    it.vtx0 = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    it.result = w::on(it.hovered, KILN_UI_W_HOVERED) | w::on(it.focused, KILN_UI_W_FOCUSED) |
                w::on(it.id && g.ActiveId == it.id, KILN_UI_W_ACTIVE) | w::on(it.pressed, KILN_UI_W_CLICKED);
    return true;
}

void end(Item& it, const Env& e) {
    if (!it.visible) return;
    finish(it, e);
    record(it);
}

void finish(const Item& it, const Env& e) {
    if (!it.visible) return;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float s = e.s, hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
    // the state's filter over what the widget drew (the plate's CSS filters): hover brightens, a press darkens, disabled
    // takes half the colour out. Vertex colours only: a white-tinted texture cannot get brighter than itself.
    const float bright = (1.0f + (ws::kHoverBright - 1.0f) * it.hover) * (1.0f - (1.0f - ws::kPressedShade) * it.press);
    const float grey = it.disabled ? ws::kDisabledDesaturate : 0.0f;
    if ((bright != 1.0f || grey > 0) && it.vtx0 <= d->VtxBuffer.Size)
        for (int i = it.vtx0; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].col = ws::filter_abgr(d->VtxBuffer[i].col, bright, grey);
    // pressed: the plate's line along the bottom
    if (it.press > 0.01f)
        rect(d, it.x0, it.y1 - geo::kPressLine * s + it.travel, it.x1, it.y1 + it.travel,
             ws::alpha_times(color(e, KILN_UI_TOKEN_SELECTED_BAR), 0.67f * it.press), it.alpha);
    // error: a red edge 2 units out and the message under it
    float my = it.y1;
    if (it.error) {
        const float o = geo::kErrorEdgeOut * s;
        rect(d, it.x0 - o, it.y0 - o, it.x1 + o, it.y1 + o, color(e, KILN_UI_TOKEN_BAD), it.alpha, hl);
        my = it.y1 + o;
    }
    if (it.focus_shown) focus_outline(d, e, it.x0, it.y0 + it.travel, it.x1, it.y1 + it.travel, it.alpha);
    if (it.error && it.error_len && it.error_text) {
        std::string msg = "! ";
        msg.append(it.error_text, it.error_len);
        float mw = 0, mh = 0;
        measure(e, KILN_TEXT_STYLE_UI_SECONDARY, msg.data(), msg.size(), geo::kErrorText, &mw, &mh);
        const float x = mw < it.x1 - it.x0 ? (it.x0 + it.x1 - mw) * 0.5f : it.x0;
        text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, x, my + geo::kErrorGap * s, msg.data(), msg.size(), color(e, KILN_UI_TOKEN_BAD),
             e.alpha * (it.disabled ? ws::kDisabledAlpha : 1.0f), 0, geo::kErrorText);
    }
}

void rect(ImDrawList* d, float x0, float y0, float x1, float y1, uint32_t rgba, float alpha, float thick) {
    if (!d) return;
    if (thick > 0) {
        const float h = thick * 0.5f;  // the stroke inside the rectangle's edge
        d->AddRect(ImVec2(x0 + h, y0 + h), ImVec2(x1 - h, y1 - h), im(rgba, alpha), 0, 0, thick);
    } else {
        d->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), im(rgba, alpha));
    }
}

void text(ImDrawList* d, const Env& e, uint32_t style, float x, float y, const char* s, size_t n, uint32_t rgba, float alpha, uint32_t flags,
          float size_units) {
    if (!d || !s || !n) return;
    const float units = size_units > 0 ? size_units * e.text_scale : 0;
    const int v0 = d->VtxBuffer.Size;
    if (styled_text(d, style, x, y, s, n, units, flags & (KILN_RENDER_TEXT_CENTER_X | KILN_RENDER_TEXT_CENTER_Y | KILN_RENDER_TEXT_RIGHT),
                    nullptr, nullptr) != KILN_OK) {
        // no style: the current font at the style's size
        float pxs = theme::type_pixels(e.t, style, size_units, e.s);
        if (!(pxs > 0)) pxs = ImGui::GetFontSize();
        const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(pxs, FLT_MAX, 0.0f, s, s + n);
        float xx = x, yy = y;
        if (flags & KILN_RENDER_TEXT_RIGHT) xx -= sz.x;
        else if (flags & KILN_RENDER_TEXT_CENTER_X) xx -= sz.x * 0.5f;
        if (flags & KILN_RENDER_TEXT_CENTER_Y) yy -= sz.y * 0.5f;
        d->AddText(ImGui::GetFont(), pxs, ImVec2(xx, yy), IM_COL32_WHITE, s, s + n);
    }
    // the style's own colour becomes the widget's (its state, its alpha)
    const ImU32 c = im(rgba, alpha);
    for (int i = v0; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].col = c;
}

void measure(const Env& e, uint32_t style, const char* s, size_t n, float size_units, float* w, float* h) {
    if (w) *w = 0;
    if (h) *h = 0;
    if (!s || !n) return;
    const float units = size_units > 0 ? size_units * e.text_scale : 0;
    if (styled_text(nullptr, style, 0, 0, s, n, units, 0, w, h) == KILN_OK) return;
    float pxs = theme::type_pixels(e.t, style, size_units, e.s);
    if (!(pxs > 0)) pxs = ImGui::GetFontSize();
    const ImVec2 v = ImGui::GetFont()->CalcTextSizeA(pxs, FLT_MAX, 0.0f, s, s + n);
    if (w) *w = v.x;
    if (h) *h = v.y;
}

namespace {
bool draw_nine(ImDrawList* d, const Env& e, const KilnUiArt& a, float x0, float y0, float x1, float y1, uint32_t tint, float alpha,
               const float* cut, const float* edges, uint32_t nine_flags) {
    if (!d || a.state != KILN_UI_ART_READY || !a.image) return false;
    uint32_t iw = 0, ih = 0;
    ImTextureRef tex;
    if (!image_size(a.image, &iw, &ih) || !image_texture(a.image, &tex)) return false;
    KilnUiNineSlice sl{};
    sl.size = sizeof sl;
    sl.x0 = x0, sl.y0 = y0, sl.x1 = x1, sl.y1 = y1;
    for (int i = 0; i < 4; ++i) {
        sl.border[i] = (nine_flags & KILN_UI_NINE_STRETCH) ? 0.0f : cut ? cut[i] : a.border[i];
        sl.edge[i] = edges ? edges[i] : 0.0f;
    }
    sl.scale = e.s * 0.5f;  // the game's UI textures are drawn at half their pixels at 1080p
    sl.tint = ws::alpha_times(tint ? tint : 0xffffffffu, std::clamp(alpha, 0.0f, 1.0f));
    sl.flags = nine_flags;
    return theme_draw_nine(d, tex, static_cast<float>(iw), static_cast<float>(ih), sl, nullptr) == KILN_OK;
}
}  // namespace

bool art_ready(uint32_t id) {
    if (id >= KILN_UI_ART_COUNT) return false;
    KilnUiArt a{};
    a.size = sizeof a;
    const char* p = art::kArtPaths[id];
    return art_lookup(p, std::strlen(p), &a) == KILN_OK && a.state == KILN_UI_ART_READY;
}

bool art(ImDrawList* d, const Env& e, uint32_t id, float x0, float y0, float x1, float y1, uint32_t tint, float alpha, const float* cut,
         const float* edges, uint32_t nine_flags) {
    if (id >= KILN_UI_ART_COUNT || alpha <= 0.002f) return id < KILN_UI_ART_COUNT && art_ready(id);
    KilnUiArt a{};
    a.size = sizeof a;
    const char* p = art::kArtPaths[id];
    if (art_lookup(p, std::strlen(p), &a) != KILN_OK) return false;
    return draw_nine(d, e, a, x0, y0, x1, y1, tint, alpha, cut, edges, nine_flags);
}

bool art_at(ImDrawList* d, const Env& e, const char* path, float x0, float y0, float x1, float y1, uint32_t tint, float alpha, uint32_t nine_flags) {
    if (!path) return false;
    KilnUiArt a{};
    a.size = sizeof a;
    if (art_lookup(path, std::strlen(path), &a) != KILN_OK) return false;
    return draw_nine(d, e, a, x0, y0, x1, y1, tint, alpha, nullptr, nullptr, nine_flags);
}

void focus_outline(ImDrawList* d, const Env& e, float x0, float y0, float x1, float y1, float alpha) {
    if (!d) return;
    const float wth = e.t.metrics[KILN_UI_METRIC_FOCUS_WIDTH] * e.s, off = e.t.metrics[KILN_UI_METRIC_FOCUS_OFFSET] * e.s;
    rect(d, x0 - off - wth, y0 - off - wth, x1 + off + wth, y1 + off + wth, color(e, KILN_UI_TOKEN_GOLD), alpha, wth);
}

void hover_glow(ImDrawList* d, const Env& e, float x0, float y0, float x1, float y1, float amount, float alpha) {
    if (!d || amount <= 0.001f) return;
    // radial-gradient(ellipse, #d1b47823 20%, transparent 75%) over the widget's box
    const float o = geo::kHoverGlowOut * e.s;
    const uint32_t c = ws::alpha_times(ws::mix(color(e, KILN_UI_TOKEN_CAPTION_GOLD), color(e, KILN_UI_TOKEN_SELECTED_BAR), 0.5f), 0x23 / 255.0f);
    if (!art(d, e, KILN_UI_ART_SOFT_GLOW, x0 - o, y0 - o, x1 + o, y1 + o, c, alpha * amount, nullptr, nullptr, KILN_UI_NINE_STRETCH)) {
        const ImVec2 mid((x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
        d->AddEllipseFilled(mid, ImVec2((x1 - x0) * 0.4f, (y1 - y0) * 0.4f), im(c, alpha * amount * 0.6f));
    }
}

void tone_glyph(ImDrawList* d, uint32_t tone, float cx, float cy, float size, uint32_t rgba, float alpha) {
    if (!d) return;
    const ImU32 c = im(rgba, alpha);
    const float r = size * 0.5f;
    switch (tone) {
        case KILN_UI_TONE_OK: diamond(d, cx, cy, r, c); break;
        case KILN_UI_TONE_INFO: d->AddCircle(ImVec2(cx, cy), r * 0.8f, c, 0, std::max(1.0f, size * 0.18f)); break;
        case KILN_UI_TONE_WARN:
            d->AddTriangleFilled(ImVec2(cx, cy - r), ImVec2(cx + r, cy + r * 0.8f), ImVec2(cx - r, cy + r * 0.8f), c);
            break;
        case KILN_UI_TONE_BAD:
            d->AddLine(ImVec2(cx - r * 0.7f, cy - r * 0.7f), ImVec2(cx + r * 0.7f, cy + r * 0.7f), c, std::max(1.0f, size * 0.2f));
            d->AddLine(ImVec2(cx - r * 0.7f, cy + r * 0.7f), ImVec2(cx + r * 0.7f, cy - r * 0.7f), c, std::max(1.0f, size * 0.2f));
            break;
        default: d->AddQuad(ImVec2(cx, cy - r), ImVec2(cx + r, cy), ImVec2(cx, cy + r), ImVec2(cx - r, cy), c, std::max(1.0f, size * 0.15f)); break;
    }
}

void sound(const Item& it, uint32_t s) {
    if (!it.specimen) play(s);
}

// One hint: B2's drawing of the hint bar's piece (widgets_list.cpp: "+" caps, arrow caps), so hint() and hint_bar() agree.
uint32_t hint_one(const KilnUiHint& h) { return list_hint_one(h); }

// The divider's line: one line of the caption style or the trailing words, at least 1.2 em of the caption (t_divider and
// a list's caption row lay out by it).
float divider_line_height(const Env& e, KilnStr caption, KilnStr trailing) {
    float cw = 0, ch = 0, tw = 0, th = 0;
    measure(e, KILN_TEXT_STYLE_UI_CAPTION, caption.ptr, caption.len, 0, &cw, &ch);
    measure(e, KILN_TEXT_STYLE_UI_SECONDARY, trailing.ptr, trailing.len, geo::kTrailingText, &tw, &th);
    return std::max({ch, th, type_px(e, KILN_TEXT_STYLE_UI_CAPTION) * 1.2f});
}

// The divider drawn across (x0, x1) with its line's middle at cy: the caption in gold capitals, the diamond-tipped rule,
// the trailing words muted at the right end (t_divider; a list's caption row).
void divider_line(ImDrawList* d, const Env& e, float x0, float x1, float cy, KilnStr caption, KilnStr trailing, float alpha) {
    const float s = e.s, gap = geo::kDividerGap * s;
    float cw = 0, ch = 0, tw = 0, th = 0;
    measure(e, KILN_TEXT_STYLE_UI_CAPTION, caption.ptr, caption.len, 0, &cw, &ch);
    measure(e, KILN_TEXT_STYLE_UI_SECONDARY, trailing.ptr, trailing.len, geo::kTrailingText, &tw, &th);
    float lx0 = x0, lx1 = x1;
    if (caption.len) {
        text(d, e, KILN_TEXT_STYLE_UI_CAPTION, x0, cy, caption.ptr, caption.len, color(e, KILN_UI_TOKEN_CAPTION_GOLD), alpha,
             KILN_RENDER_TEXT_CENTER_Y);
        lx0 = x0 + cw + gap;
    }
    if (trailing.len) {
        text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, x1, cy, trailing.ptr, trailing.len, color(e, KILN_UI_TOKEN_MUTED), alpha,
             KILN_RENDER_TEXT_RIGHT | KILN_RENDER_TEXT_CENTER_Y, geo::kTrailingText);
        lx1 = x1 - tw - gap;
    }
    if (lx1 > lx0) {
        const float hl = e.t.metrics[KILN_UI_METRIC_HAIRLINE] * s;
        const ImU32 left = im(ws::alpha_times(color(e, KILN_UI_TOKEN_DIVIDER), 0.6f), alpha);
        const ImU32 right = im(ws::alpha_times(color(e, KILN_UI_TOKEN_RULE), 0.27f), alpha);
        d->AddRectFilledMultiColor(ImVec2(lx0, cy - hl * 0.5f), ImVec2(lx1, cy + hl * 0.5f), left, right, right, left);
        diamond(d, lx0 + geo::kDiamond * 0.5f * s, cy, geo::kDiamond * 0.72f * s,
                im(ws::mix(color(e, KILN_UI_TOKEN_DIVIDER), color(e, KILN_UI_TOKEN_CAPTION_GOLD), 0.5f), alpha));
    }
}

}  // namespace w
}  // namespace kui
