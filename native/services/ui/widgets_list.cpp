// SPDX-License-Identifier: MIT
// kiln.ui.widgets' lists (kiln_ui_widgets.h; lane B2 of the game-look UI): the virtualised scroll list (list_begin /
// list_end), the library row (list_row), the card, the item slot, the meter and the hint bar, drawn with the widget
// toolkit of widgets_core.cpp (kui::w in widgets.h) and the scroll list's pure rules (list_scroll.h). The approved design:
// DESIGN.md "Browsing a long library", plates 01, 12, 13 and 15, the mock's style.css (.listwindow, #modrows, .modrow,
// #modtrack) and components.css (.spec-row, .spec-card, .spec-progress, .rare).
//
// The list is a child window the size of the rows' viewport (ImGui clips, hit-tests and scrolls it: the mouse wheel is
// ImGui's own scrolling of that window) with the game's rail beside it in the parent window. Kiln keeps each list's
// position by its id (lists::Positions, UI units) and sets the child's scroll every frame unless ImGui has a scroll of
// its own pending (the wheel, a nav scroll-into-view): then ImGui's is the new position. Keys and the D-pad move the
// selection one row while a row of the list has keyboard / pad focus (ImGui's own nav move is cancelled for those keys),
// the right stick and the thumb scroll freely, and free scrolling applies the selection-follow rule.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

#include "imgui.h"
#include "imgui_internal.h"
#include "game_art.h"
#include "list_scroll.h"
#include "services/kiln_ui.h"
#include "services/kiln_ui_widgets.h"
#include "theme.h"
#include "theme_tokens.h"
#include "ui.h"
#include "widgets.h"
#include "widgets_state.h"

namespace kui {
namespace {

namespace L = lists;
namespace ws = wstate;

// ---- the design's sizes, UI units (the mock's CSS pixels at 1920x1080) ----
namespace geo {
// the list window (.listwindow, #modrows, #modtrack)
constexpr float kListPadX = 5, kListPadY = 2;     // #modrows padding: a focused row's outline fits inside
constexpr float kRailGap = 5;                     // .listwindow gap between the rows and the rail column
constexpr float kRailMarginY = 3;                 // #modtrack margin-block
constexpr float kTrackInsetX = 3;                 // #modtrack:before inset 0 3px: the art is 19 units wide
constexpr float kTrackCap = 15, kThumbCap = 16;   // the rail's and the thumb's end caps as drawn
// the library row (.modrow, .mods-split .modrow, .thumb, .rowname, .ver, .ownerrow)
constexpr float kRowPadX = 13;
constexpr float kRowGap = 15;                     // icon | name
constexpr float kIconFrame = 2;                   // .thumb: 60 around the 56-unit icon
constexpr float kIconGlowY = 0.78f, kIconGlowR = 0.8f;  // .thumb's radial-gradient(ellipse at 50% 78%, ..., 80%)
constexpr float kColGap = 12;                     // between the trailing columns
constexpr float kTrailingCol = 54;                // the installed version
constexpr float kBadgeCol = 147;                  // the state badge (right-aligned in it)
constexpr float kChevronCol = 24;                 // .ownerrow's chevron column
constexpr float kChevron = 8;                     // the chevron's size
constexpr float kSubtitleGap = 3;                 // .rowname small margin-top
constexpr float kFocusBar = 4;                    // a focused row's gold bar (.modrow:focus inset 4px)
constexpr float kFocusOutlineOut = 1;             // ... its outline 1 unit out (outline-offset: 1px)
constexpr float kBandAlpha = 0.216f;              // the selected band's gold at its left end (#a8987355 at opacity .65)
constexpr float kBandMix = 0.33f;                 // ... SELECTED_BAR toward RULE: #a89873
constexpr float kRuleMix = 0.35f;                 // the row line: RULE toward LIST_BOTTOM (#4a4d5c)
// plate 13's list row (.spec-row): a boxed row with a text-high icon
constexpr float kSmallRowW = 215, kSmallPadX = 13, kSmallPadY = 9, kSmallIcon = 22, kSmallGap = 12, kSmallText = 21;
// the card (.spec-card)
constexpr float kCardW = 215, kCardPadX = 13, kCardPadY = 9, kCardGap = 12, kCardImageW = 59, kCardImageH = 58;
constexpr float kCardCaption = 12, kCardTitle = 21;
// the item slot (.rare, .slot)
constexpr float kSlot = 54, kSlotCompact = 47, kSlotImage = 0.9f, kSlotOutlineAlpha = 0.38f, kChosenOut = 2;
constexpr float kSlotLitFrom = 0.2f;              // the slot's light rises from the bottom to here
// item_slot_look's corner plate (the game's inventory count): its words, its padding, its place in from the slot's edge
constexpr float kCornerText = 17, kCornerPadX = 4, kCornerPadY = 1, kCornerIn = 3, kCornerAlpha = 0.86f;
// the meter (.spec-progress)
constexpr float kMeterW = 118, kMeterH = 10, kMeterGap = 14, kMeterPadY = 9, kMeterText = 20;
// the hint bar (.hintset, .hint, kbd)
constexpr float kHintSetGap = 26;                 // between hints
constexpr float kCapGap = 3;                      // between the caps of one hint, and a word-less hint and the next
constexpr float kArrow = 9;                       // an arrow key's triangle
constexpr float kPadWordText = 11;                // a pad glyph's fallback word longer than two letters
}  // namespace geo

constexpr size_t kMaxDepth = 4;  // lists inside lists' rows
constexpr uint32_t kMaxHints = 16;  // a hint bar's hints

// ---- small helpers ----
inline uint32_t tok(const w::Env& e, int token) { return w::color(e, token); }
inline bool str_ok(KilnStr s) { return !s.len || s.ptr; }
inline size_t len_of(KilnStr s) { return s.ptr ? s.len : 0; }
inline ImU32 im(uint32_t rgba, float alpha) {
    const float a = std::clamp(static_cast<float>(rgba & 0xffu) * alpha, 0.0f, 255.0f);
    return IM_COL32(rgba >> 24, (rgba >> 16) & 0xffu, (rgba >> 8) & 0xffu, static_cast<int>(a + 0.5f));
}

// A kiln.ui image (a mod icon, an item icon, an emblem, a pad glyph) fitted into a box, its aspect kept (object-fit:
// contain). False: nothing drawn (no image, or not uploaded yet).
bool image_fit(KilnHandle image, float x0, float y0, float x1, float y1, float alpha) {
    if (!image || x1 <= x0 || y1 <= y0) return false;
    uint32_t iw = 0, ih = 0;
    if (!image_size(image, &iw, &ih) || !iw || !ih) return false;
    const float bw = x1 - x0, bh = y1 - y0, k = std::min(bw / static_cast<float>(iw), bh / static_cast<float>(ih));
    const float w = static_cast<float>(iw) * k, h = static_cast<float>(ih) * k;
    const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    KilnUiNineSlice d{};
    d.size = sizeof d;
    d.layer = KILN_UI_LAYER_WINDOW;
    d.x0 = std::round(cx - w * 0.5f), d.y0 = std::round(cy - h * 0.5f);
    d.x1 = d.x0 + std::round(w), d.y1 = d.y0 + std::round(h);
    d.tint = 0xffffff00u | static_cast<uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    d.flags = KILN_UI_NINE_STRETCH;
    return theme_table()->nine_slice(image, &d) == KILN_OK;
}

// The surface under a list at screen height y: the list book's gradient (LIST_TOP to LIST_BOTTOM) over the window the
// list is in. The cut fades paint it over the rows, as the design's mask lets it through.
uint32_t surface_at(const w::Env& e, const ImGuiWindow* win, float y) {
    const float top = win ? win->Rect().Min.y : 0, h = win ? win->Rect().GetHeight() : 1;
    const float t = h > 0 ? std::clamp((y - top) / h, 0.0f, 1.0f) : 0.0f;
    return ws::mix(tok(e, KILN_UI_TOKEN_LIST_TOP), tok(e, KILN_UI_TOKEN_LIST_BOTTOM), t);
}

// A state badge at (right edge, vertical centre): the tone's glyph and words on a tinted ground with a 38 % edge (the
// badge widget's look, placed by hand). Answers its width, pixels.
float badge_at(ImDrawList* d, const w::Env& e, float right, float cy, const char* text, size_t n, uint32_t tone, float alpha) {
    if (!n) return 0;
    const uint32_t fg = tok(e, ws::tone_token(tone));
    float tw = 0, th = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, text, n, ws::geo::kBadgeText, &tw, &th);
    const float pad_x = w::px(e, ws::geo::kBadgePadX), pad_y = w::px(e, ws::geo::kBadgePadY), gap = w::px(e, ws::geo::kBadgeGap);
    const float glyph = w::px(e, ws::geo::kBadgeGlyph);
    const float wdt = std::round(pad_x * 2 + glyph + gap + tw), hgt = std::round(th + pad_y * 2);
    const float x0 = std::round(right - wdt), y0 = std::round(cy - hgt * 0.5f);
    w::rect(d, x0, y0, x0 + wdt, y0 + hgt, ws::badge_ground(tok(e, KILN_UI_TOKEN_BADGE), fg), alpha);
    w::rect(d, x0, y0, x0 + wdt, y0 + hgt, ws::badge_edge(fg), alpha, w::px(e, 1));
    w::tone_glyph(d, tone, x0 + pad_x + glyph * 0.5f, y0 + hgt * 0.5f, glyph, fg, alpha);
    w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, x0 + pad_x + glyph + gap, y0 + hgt * 0.5f, text, n, fg, alpha,
            KILN_RENDER_TEXT_CENTER_Y, ws::geo::kBadgeText);
    return wdt;
}

// A type style's line box, pixels: its size times the player's text scale times its line height.
float line_px(const w::Env& e, uint32_t style) {
    if (!theme::is_ui_style(style)) return 0;
    const KilnUiTypeToken& tt = e.t.type[theme::type_index(style)];
    return tt.size * e.text_scale * tt.line_height * e.s;
}

// A ">" chevron (a row that opens something) centred at (cx, cy).
void chevron(ImDrawList* d, const w::Env& e, float cx, float cy, uint32_t rgba, float alpha) {
    const float h = w::px(e, geo::kChevron) * 0.5f, t = std::max(1.0f, w::px(e, 1.6f));
    const ImVec2 pts[3] = {ImVec2(cx - h * 0.5f, cy - h), ImVec2(cx + h * 0.5f, cy), ImVec2(cx - h * 0.5f, cy + h)};
    d->AddPolyline(pts, 3, im(rgba, alpha), ImDrawFlags_None, t);
}

// ---- the scroll lists in progress (render thread; nested lists in rows: a small stack) ----
struct ListCtx {
    KilnUiListState* st = nullptr;
    ImGuiID id = 0;
    ImGuiWindow* parent = nullptr;
    ImGuiWindow* child = nullptr;
    L::Geometry g;                  // pixels
    float s = 1;
    float scroll = 0;               // the position Kiln keeps (pixels, fractional: the stick's slow tilts add up)
    float shown = 0;                // the child's scroll this frame (whole pixels): where the rows are drawn
    float prev = 0;                 // last frame's
    ImRect frame, view, rail;       // the whole list; the rows' viewport; the rail column
    int32_t next = 0;               // the row list_row draws next
    int32_t sel = -1, sel_in = -1;  // the selection now; as the caller gave it
    int32_t pending_focus = -1;     // move keyboard / pad focus to this row when it is drawn
    bool key_focus = false;         // ... a key or the pad moved it: show the focus outline
    bool had_focus = false;         // a row of this list had focus at the last frame
    int32_t focus_row = -1;         // the row with focus this frame
    uint32_t focus_id = 0;
    bool focus_drawn = false;       // a focused row's outline, drawn over the rows at list_end
    ImRect focus_rect;
    float focus_alpha = 1;
    bool rail_hovered = false, rail_held = false;
    L::Thumb thumb;
    bool placed = false;            // place(): restore the parent's layout cursor at list_end
    ImVec2 cursor, cursor_prev_line, cursor_max, curr_line, prev_line;
    float curr_base = 0, prev_base = 0;
    bool same_line = false, set_pos = false;
    int frame_no = -1;              // the ImGui frame list_begin ran in
};
ListCtx g_lists[kMaxDepth];
size_t g_depth = 0;
L::Positions g_positions(256);
// The list whose row had keyboard / pad focus at the last list_end (the right stick is that list's, not the one under a
// resting pointer).
struct FocusOwner {
    ImGuiID list = 0;
    uint32_t row = 0;  // the focused row's ImGui id
    int frame = -1;
};
FocusOwner g_focus_owner;

bool in_window_stack(const ImGuiContext& g, const ImGuiWindow* w) {
    for (const ImGuiWindowStackData& s : g.CurrentWindowStack)
        if (s.Window == w) return true;
    return false;
}

// Lists begun and never ended (a callback threw or faulted between list_begin and list_end; ImGui's End or its error
// recovery closed the child window): forgotten before the stack is used again, so they never fill it (every later list
// would stop drawing) and their state pointers (the caller's KilnUiListState, maybe gone) are never touched again. An
// entry counts while it is this frame's and its child is still on ImGui's window stack.
void drop_stale_lists(const ImGuiContext& g) {
    while (g_depth) {
        const ListCtx& c = g_lists[g_depth - 1];
        if (c.frame_no == g.FrameCount && in_window_stack(g, c.child)) break;
        g_lists[--g_depth] = ListCtx{};
    }
}

ListCtx* current_list() {
    if (!g_depth || !GImGui) return nullptr;
    ListCtx& c = g_lists[g_depth - 1];
    return GImGui->CurrentWindow == c.child && c.frame_no == GImGui->FrameCount ? &c : nullptr;
}

void fill_empty(KilnUiListState* st, uint32_t count) {
    st->request = 0;
    st->first = st->last = st->first_full = st->last_full = -1;
    st->count = count;
    st->flags = KILN_UI_LIST_AT_TOP | KILN_UI_LIST_AT_BOTTOM | KILN_UI_LIST_FITS;
    st->selected = L::clamp_selected(st->selected, count);
}

// The key that moves the selection this frame, if any (arrows and the D-pad / left stick with repeat; pages; ends).
L::Move key_move() {
    const ImGuiInputFlags rep = ImGuiInputFlags_Repeat;
    auto any = [&](std::initializer_list<ImGuiKey> keys, bool repeat) {
        for (ImGuiKey k : keys)
            if (ImGui::IsKeyPressed(k, repeat ? rep : ImGuiInputFlags_None)) return true;
        return false;
    };
    if (GImGui->IO.KeyCtrl || GImGui->IO.KeyAlt) return L::Move::none;
    if (any({ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown}, true)) return L::Move::down;
    if (any({ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp}, true)) return L::Move::up;
    if (any({ImGuiKey_PageDown}, true)) return L::Move::page_down;
    if (any({ImGuiKey_PageUp}, true)) return L::Move::page_up;
    if (any({ImGuiKey_Home}, false)) return L::Move::home;
    if (any({ImGuiKey_End}, false)) return L::Move::end;
    return L::Move::none;
}

// The rail and its thumb (the game's art: the dark rail with its end caps, the gold thumb; flat when it is not there).
void draw_rail(const ListCtx& c, const w::Env& e) {
    if (!c.thumb.shown) return;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = e.alpha;
    const float x0 = std::round(c.rail.Min.x + w::px(e, geo::kTrackInsetX)), x1 = std::round(c.rail.Max.x - w::px(e, geo::kTrackInsetX));
    const float half = (x1 - x0) * 0.5f;
    const float track_edges[4] = {half, w::px(e, geo::kTrackCap), half, w::px(e, geo::kTrackCap)};
    if (!w::art(d, e, KILN_UI_ART_SCROLL_TRACK, x0, c.rail.Min.y, x1, c.rail.Max.y, 0, a, nullptr, track_edges)) {
        w::rect(d, x0, c.rail.Min.y, x1, c.rail.Max.y, tok(e, KILN_UI_TOKEN_RAIL), a);
        w::rect(d, x0, c.rail.Min.y, x1, c.rail.Max.y, tok(e, KILN_UI_TOKEN_EDGE), a, w::px(e, 1));
    }
    const float ty0 = std::round(c.rail.Min.y + c.thumb.y), ty1 = std::round(ty0 + c.thumb.h);
    const float glow = c.rail_held ? 1.0f : c.rail_hovered ? 0.7f : 0.0f;
    if (glow > 0) w::hover_glow(d, e, x0, ty0, x1, ty1, glow, a);
    const float shade = c.rail_held ? ws::kPressedShade : 1.0f;
    const uint32_t tint = ws::pack(255 * shade, 255 * shade, 255 * shade, 255);
    const float thumb_edges[4] = {half, std::min(w::px(e, geo::kThumbCap), (ty1 - ty0) * 0.5f), half,
                                  std::min(w::px(e, geo::kThumbCap), (ty1 - ty0) * 0.5f)};
    if (!w::art(d, e, KILN_UI_ART_SCROLL_THUMB, x0, ty0, x1, ty1, tint, a, nullptr, thumb_edges))
        w::rect(d, x0 + w::px(e, 2), ty0, x1 - w::px(e, 2), ty1, ws::shade(tok(e, KILN_UI_TOKEN_SCROLL_THUMB), shade), a);
}

// The fades at cut edges, painted over the rows in the surface's colour: 0.91 of it at the edge to none 17 units in
// (the design's mask: the content at 0.09 at the edge, whole from 17 units).
void draw_fades(const ListCtx& c, const w::Env& e) {
    const L::Cuts cut = L::cuts(c.g, c.shown);
    if (!cut.top && !cut.bottom) return;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float len = std::min(w::px(e, e.t.metrics[KILN_UI_METRIC_CUT_FADE]), c.view.GetHeight() * 0.5f);
    const float edge = (1.0f - L::kFadeEdgeAlpha) * e.alpha;
    if (cut.top) {
        const uint32_t col = surface_at(e, c.parent, c.view.Min.y);
        d->AddRectFilledMultiColor(c.view.Min, ImVec2(c.view.Max.x, c.view.Min.y + len), im(col, edge), im(col, edge), im(col, 0),
                                   im(col, 0));
    }
    if (cut.bottom) {
        const uint32_t col = surface_at(e, c.parent, c.view.Max.y);
        d->AddRectFilledMultiColor(ImVec2(c.view.Min.x, c.view.Max.y - len), c.view.Max, im(col, 0), im(col, 0), im(col, edge),
                                   im(col, edge));
    }
}

// The selected row's band (.modrow.selected:before): a gold fading from the left to nothing at the right, seen through
// the game's band mask (the main menu's entry highlight). The gradient is the quad's vertex colours over the mask.
void selected_band(ImDrawList* d, const w::Env& e, float x0, float y0, float x1, float y1, float alpha) {
    const uint32_t gold = ws::mix(tok(e, KILN_UI_TOKEN_SELECTED_BAR), tok(e, KILN_UI_TOKEN_RULE), geo::kBandMix);
    const ImU32 left = im(gold, alpha * geo::kBandAlpha), right = im(gold, 0);
    KilnUiArt art{};
    art.size = sizeof art;
    ImTextureRef tex;
    const char* path = art::kArtPaths[KILN_UI_ART_ROW_BAND];
    if (art_lookup(path, std::strlen(path), &art) == KILN_OK && art.state == KILN_UI_ART_READY && image_texture(art.image, &tex)) {
        d->PushTexture(tex);
        d->PrimReserve(6, 4);
        const ImDrawIdx i0 = static_cast<ImDrawIdx>(d->_VtxCurrentIdx);
        for (int k : {0, 1, 2, 0, 2, 3}) d->PrimWriteIdx(static_cast<ImDrawIdx>(i0 + k));
        d->PrimWriteVtx(ImVec2(x0, y0), ImVec2(0, 0), left);
        d->PrimWriteVtx(ImVec2(x1, y0), ImVec2(1, 0), right);
        d->PrimWriteVtx(ImVec2(x1, y1), ImVec2(1, 1), right);
        d->PrimWriteVtx(ImVec2(x0, y1), ImVec2(0, 1), left);
        d->PopTexture();
    } else {
        d->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(x1, y1), left, right, right, left);
    }
}

// ---- the library row's drawing ----
struct RowText {
    const char* title;
    size_t title_n;
    const char* sub;
    size_t sub_n;
    bool sub_is_error;
};

void draw_library_row(ImDrawList* d, const w::Env& e, const w::Item& it, const KilnUiRow& r, const RowText& tx,
                      bool focus_fill, bool boxed) {
    const float a = it.alpha;
    const float x0 = it.x0, x1 = it.x1, y0 = it.y0 + it.travel, y1 = it.y1 + it.travel;
    const bool small = boxed || (r.row_flags & KILN_UI_ROW_SMALL_ICON);
    // the ground: focused (cream, gold bar) > selected (the subdued band, its gold bar and the game's band art) > hover
    if (focus_fill) {
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_FOCUS_FILL), a);
        w::rect(d, x0, y0, x0 + w::px(e, geo::kFocusBar), y1, tok(e, KILN_UI_TOKEN_GOLD), a);
    } else if (it.selected) {
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_SELECTED), a);
        selected_band(d, e, x0, y0, x1, y1, a);
        w::rect(d, x0, y0, x0 + w::px(e, e.t.metrics[KILN_UI_METRIC_SELECTED_BAR]), y1, tok(e, KILN_UI_TOKEN_SELECTED_BAR), a);
    } else if (boxed) {  // plate 13's row: a raised box (the toolkit's hover glow and state filter brighten or darken it)
        if (it.hover > 0.001f) w::hover_glow(d, e, x0, y0, x1, y1, it.hover, a);
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_HOVER), a);
    } else if (it.hover > 0) {  // a library row: the hover band (.modrow:hover)
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_HOVER), a * it.hover);
    }
    if (!boxed && it.press > 0 && !focus_fill)  // a library row pressed: a little darker
        w::rect(d, x0, y0, x1, y1, ws::alpha_times(tok(e, KILN_UI_TOKEN_PANEL_DARK), 0.35f * it.press), a);
    if (boxed && !focus_fill)
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_FIELD_EDGE), a, w::px(e, 1));
    else if (!boxed)  // the row line under it
        w::rect(d, x0, y1 - w::px(e, e.t.metrics[KILN_UI_METRIC_HAIRLINE]), x1, y1,
                ws::mix(tok(e, KILN_UI_TOKEN_RULE), tok(e, KILN_UI_TOKEN_LIST_BOTTOM), geo::kRuleMix), a);
    if (tx.sub_is_error)  // a row in error inside a list: the red edge within the row
        w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_BAD), a, w::px(e, e.t.metrics[KILN_UI_METRIC_HAIRLINE]));

    const uint32_t ink = tok(e, focus_fill ? KILN_UI_TOKEN_FOCUS_INK : KILN_UI_TOKEN_INK);
    const uint32_t sub = tok(e, focus_fill ? KILN_UI_TOKEN_FOCUS_SUB : KILN_UI_TOKEN_SUB);
    const float cy = (y0 + y1) * 0.5f;
    float x = x0 + w::px(e, small ? geo::kSmallPadX : geo::kRowPadX);
    // the icon: the 56-unit slot with its frame, or a text-high icon
    if (small) {
        if (r.icon) {
            const float sz = w::px(e, geo::kSmallIcon);
            image_fit(r.icon, x, cy - sz * 0.5f, x + sz, cy + sz * 0.5f, a);
            x += sz + w::px(e, geo::kSmallGap);
        }
    } else {
        const float icon = w::px(e, e.t.metrics[KILN_UI_METRIC_LIST_ICON]), box = icon + 2 * w::px(e, geo::kIconFrame);
        const float bx0 = std::round(x), by0 = std::round(cy - box * 0.5f), bx1 = bx0 + std::round(box), by1 = by0 + std::round(box);
        // the slot (.thumb): a dark ground lit from below (a radial glow at 50 % / 78 %), a 1-unit edge, the icon in it
        w::rect(d, bx0, by0, bx1, by1, tok(e, KILN_UI_TOKEN_BADGE), a);
        d->PushClipRect(ImVec2(bx0, by0), ImVec2(bx1, by1), true);
        const float gx = (bx0 + bx1) * 0.5f, gy = by0 + box * geo::kIconGlowY, gr = box * geo::kIconGlowR;
        w::art(d, e, KILN_UI_ART_SOFT_GLOW, gx - gr, gy - gr, gx + gr, gy + gr, ws::alpha_times(tok(e, KILN_UI_TOKEN_EDGE), 0.85f), a,
               nullptr, nullptr, KILN_UI_NINE_STRETCH);
        image_fit(r.icon, bx0 + w::px(e, geo::kIconFrame), by0 + w::px(e, geo::kIconFrame), bx1 - w::px(e, geo::kIconFrame),
                  by1 - w::px(e, geo::kIconFrame), a);
        d->PopClipRect();
        w::rect(d, bx0, by0, bx1, by1, tok(e, KILN_UI_TOKEN_FIELD_EDGE), a, w::px(e, 1));
        x = bx1 + w::px(e, geo::kRowGap);
    }
    // the right end: chevron, badge column, trailing column
    float right = x1 - w::px(e, small ? geo::kSmallPadX : geo::kRowPadX);
    if (r.row_flags & KILN_UI_ROW_CHEVRON) {
        const float col = w::px(e, geo::kChevronCol);
        chevron(d, e, right - col * 0.5f, cy, focus_fill ? ink : tok(e, KILN_UI_TOKEN_CAPTION_GOLD), a);
        right -= col + w::px(e, geo::kColGap);
    }
    if (len_of(r.badge)) {
        const float bw = badge_at(d, e, right, cy, r.badge.ptr, r.badge.len, r.tone, a);
        right -= std::max(bw, small ? 0.0f : w::px(e, geo::kBadgeCol)) + w::px(e, geo::kColGap);
    }
    if (len_of(r.trailing)) {
        w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, right, cy, r.trailing.ptr, r.trailing.len, sub, a,
                KILN_RENDER_TEXT_RIGHT | KILN_RENDER_TEXT_CENTER_Y);
        float tw = 0, th = 0;
        w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, r.trailing.ptr, r.trailing.len, 0, &tw, &th);
        right -= std::max(tw, small ? 0.0f : w::px(e, geo::kTrailingCol)) + w::px(e, geo::kColGap);
    }
    // the name and the second line, clipped to the space left
    d->PushClipRect(ImVec2(x, y0), ImVec2(std::max(x, right), y1), true);
    if (small) {
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, x, cy, tx.title, tx.title_n, ink, a, KILN_RENDER_TEXT_CENTER_Y, geo::kSmallText);
    } else {
        // two line boxes (.rowname strong, small: the type tokens' line heights) and the gap, centred in the row
        const float t_h = line_px(e, KILN_TEXT_STYLE_UI_LIST_NAME), s_h = tx.sub_n ? line_px(e, KILN_TEXT_STYLE_UI_SECONDARY) : 0;
        const float gap = tx.sub_n ? w::px(e, geo::kSubtitleGap) : 0;
        const float top = cy - (t_h + gap + s_h) * 0.5f;
        w::text(d, e, KILN_TEXT_STYLE_UI_LIST_NAME, x, std::round(top + t_h * 0.5f), tx.title, tx.title_n, ink, a,
                KILN_RENDER_TEXT_CENTER_Y);
        if (tx.sub_n)
            w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, x, std::round(top + t_h + gap + s_h * 0.5f), tx.sub, tx.sub_n,
                    tx.sub_is_error ? tok(e, KILN_UI_TOKEN_BAD) : sub, a, KILN_RENDER_TEXT_CENTER_Y);
    }
    d->PopClipRect();
}

// The widget state of a list (state() after list_end): its rectangle and what it is doing. A bare item through the
// toolkit's end(): nothing to decorate, recorded as the widget drawn last.
void record_list(const ListCtx& c, const w::Env& e, uint32_t result) {
    w::Item it;
    it.id = c.id;
    it.x0 = c.frame.Min.x, it.y0 = c.frame.Min.y, it.x1 = c.frame.Max.x, it.y1 = c.frame.Max.y;
    it.visible = true;
    it.result = result;
    it.vtx0 = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    w::end(it, e);
}

}  // namespace

// ---- the scroll list ----

bool KILN_CALL w_list_begin(KilnStr id, uint32_t count, float row_units, KilnUiListState* st) {
    if (!st || st->size < sizeof(KilnUiListState)) return false;
    if (!str_ok(id) || !in_frame() || !ImGui::GetCurrentContext()) {
        fill_empty(st, count);
        return false;
    }
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = g.CurrentWindow;
    const w::Env e = w::env();
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    const bool placed = w::take_place(&x0, &y0, &x1, &y1);
    drop_stale_lists(g);
    if (!win || win->SkipItems || g_depth >= kMaxDepth) {
        fill_empty(st, count);
        return false;
    }
    if (!placed) {
        const ImVec2 p = win->DC.CursorPos, avail = ImGui::GetContentRegionAvail();
        x0 = p.x, y0 = p.y, x1 = p.x + std::max(0.0f, avail.x), y1 = p.y + std::max(0.0f, avail.y);
    }
    const float s = e.s;
    if (!(row_units > 0) || !std::isfinite(row_units)) row_units = e.t.metrics[KILN_UI_METRIC_LIBRARY_ROW];
    const float row = std::max(1.0f, std::round(std::min(row_units, 4096.0f) * s));
    const float rail_w = std::round(w::px(e, e.t.metrics[KILN_UI_METRIC_SCROLLBAR_WIDTH]));
    const ImRect frame(std::round(x0), std::round(y0), std::round(x1), std::round(y1));
    const ImRect view(frame.Min, ImVec2(std::max(frame.Min.x, frame.Max.x - rail_w - std::round(w::px(e, geo::kRailGap))), frame.Max.y));
    const ImRect rail(ImVec2(frame.Max.x - rail_w, frame.Min.y + std::round(w::px(e, geo::kRailMarginY))),
                      ImVec2(frame.Max.x, frame.Max.y - std::round(w::px(e, geo::kRailMarginY))));
    if (view.GetWidth() < 1 || view.GetHeight() < 1) {  // no room: nothing to draw (and no child the size of "the rest")
        fill_empty(st, count);
        return false;
    }
    const L::Geometry geom{count, row, view.GetHeight(), std::round(w::px(e, geo::kListPadY))};

    // an empty id hashes a fixed name (ImGui hashes a zero length up to a NUL: never past the KilnStr's bytes)
    static constexpr char kNoId[] = "##kiln.list";
    const ImGuiID lid = len_of(id) ? win->GetID(id.ptr, id.ptr + id.len) : win->GetID(kNoId, kNoId + sizeof kNoId - 1);
    L::Position& mem = g_positions.use(lid, static_cast<uint64_t>(g.FrameCount));
    const float prev = mem.fresh ? 0.0f : mem.scroll_units * s;
    float scroll = prev;
    const int32_t sel_in = st->selected;
    // section captions (0.2.0-dev.32.23): never selected; a page that names one selects the row after it
    const L::Captions caps{st->captions, st->captions ? st->caption_count : 0u};
    int32_t sel = L::past_captions(caps, L::clamp_selected(sel_in, count), 1, count);
    bool want = mem.fresh, key_moved = false, free_scroll = false;

    // the page's requests: a new search or filter starts at the first row; reveal the selection
    const bool requested = (st->request & (KILN_UI_LIST_REQ_TOP | KILN_UI_LIST_REQ_REVEAL)) != 0;
    if (st->request & KILN_UI_LIST_REQ_TOP) {
        scroll = 0;
        sel = count ? L::past_captions(caps, 0, 1, count) : -1;
        want = true;
    }
    if (st->request & KILN_UI_LIST_REQ_REVEAL) {
        scroll = L::reveal(geom, scroll, sel);
        want = true;
    }
    st->request = 0;

    // keyboard / pad focus: a row of this list had ImGui's nav id at the last frame, and still has it
    const bool had_focus = mem.focus_id != 0 && g.NavId == mem.focus_id;
    int32_t pending = -1;
    bool key_focus = false;
    if (had_focus && count) {
        const L::Move m = key_move();
        if (m != L::Move::none) {
            const int32_t from = mem.focus_row >= 0 ? L::clamp_selected(mem.focus_row, count) : sel;
            int32_t to = L::moved(from, m, count, L::visible(geom, scroll));
            if (to != from) to = L::past_captions(caps, to, to > from ? 1 : -1, count);  // over a caption
            if (to != from) {  // the list's key (at an end it is not: ImGui's nav may leave the list)
                ImGui::NavMoveRequestCancel();
                sel = to;
                scroll = L::reveal(geom, scroll, to);
                want = key_moved = key_focus = true;
                pending = to;
            }
        }
    }
    if (sel >= 0 && requested && had_focus) pending = sel;

    // the right stick: while the list has focus, or the pointer when no other list has the focus (a pad player's
    // resting pointer over one list does not scroll it along with the focused one)
    const bool pointer_in = ImGui::IsMouseHoveringRect(frame.Min, frame.Max, false) && g.HoveredWindow &&
                            g.HoveredWindow->RootWindow == win->RootWindow;
    const bool other_focused = g_focus_owner.list != lid && g_focus_owner.row != 0 && g.NavId == g_focus_owner.row &&
                               g_focus_owner.frame >= g.FrameCount - 1;
    KilnUiWidgetsInput in{};
    in.size = sizeof in;
    if (widgets_table()->input(&in) == KILN_OK && (had_focus || (pointer_in && !other_focused))) {
        const float dy = L::stick_scroll(in.right_stick_y, g.IO.DeltaTime, row);
        if (dy != 0) {
            scroll = L::clamp_scroll(geom, scroll + dy);
            want = free_scroll = true;
        }
    }

    // the rail: drag the thumb, or press the rail (the thumb's middle jumps under the pointer)
    const float track = rail.GetHeight(), min_thumb = w::px(e, e.t.metrics[KILN_UI_METRIC_SCROLL_MIN_THUMB]);
    L::Thumb th = L::thumb(geom, scroll, track, min_thumb);
    bool rail_hov = false, rail_held = false;
    if (th.shown) {
        const ImGuiID rail_id = ImHashStr("##kiln.list.rail", 0, lid);
        if (ImGui::ItemAdd(rail, rail_id, nullptr, ImGuiItemFlags_NoNav)) {
            // NoNavFocus: a press on the rail keeps the keyboard / pad focus on the list's row (the arrows still step rows)
            ImGui::ButtonBehavior(rail, rail_id, &rail_hov, &rail_held, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_NoNavFocus);
            if (rail_held) {
                const float py = g.IO.MousePos.y - rail.Min.y;
                if (g.ActiveIdIsJustActivated) mem.grab = L::grab_offset(py, th);
                scroll = L::scroll_from_thumb(geom, track, th.h, py - mem.grab);
                want = free_scroll = true;
            }
        }
    }

    // the rows' viewport: a child window ImGui scrolls (the wheel) and clips, named as BeginChild names it (ImGui's temp
    // buffer: no allocation per frame)
    const char* child_name = nullptr;
    ImFormatStringToTempBuffer(&child_name, nullptr, "%s/%08X", win->Name, lid);
    const ImGuiWindow* before = ImGui::FindWindowByName(child_name);
    // ImGui's own pending scroll (the wheel, a nav scroll-into-view) is the new position; not its left-stick scrolling of
    // a focused window: in a list the left stick steps rows
    const bool lstick = ImGui::IsKeyDown(ImGuiKey_GamepadLStickUp) || ImGui::IsKeyDown(ImGuiKey_GamepadLStickDown);
    const bool native = !want && before && before->ScrollTarget.y < FLT_MAX && !(had_focus && lstick);
    scroll = L::clamp_scroll(geom, scroll);
    ImGui::SetNextWindowContentSize(ImVec2(0.0f, L::content(geom)));
    if (!native) ImGui::SetNextWindowScroll(ImVec2(-1.0f, scroll));

    ListCtx& c = g_lists[g_depth];
    c = ListCtx{};
    c.placed = placed;
    if (placed) {
        c.cursor = win->DC.CursorPos, c.cursor_prev_line = win->DC.CursorPosPrevLine, c.cursor_max = win->DC.CursorMaxPos;
        c.curr_line = win->DC.CurrLineSize, c.prev_line = win->DC.PrevLineSize;
        c.curr_base = win->DC.CurrLineTextBaseOffset, c.prev_base = win->DC.PrevLineTextBaseOffset;
        c.same_line = win->DC.IsSameLine, c.set_pos = win->DC.IsSetPos;
    }
    win->DC.CursorPos = view.Min;
    bool open = false;
    {
        const w::ContainerStyle container(e);  // the viewport child's style: the tokens', in any look (widgets.h)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        open = ImGui::BeginChild(lid, view.GetSize(), ImGuiChildFlags_NavFlattened,
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
    }
    ImGuiWindow* child = g.CurrentWindow;
    const float shown = child->Scroll.y;
    if (native) {
        scroll = shown;
        free_scroll = true;
    }
    c.st = st, c.id = lid, c.parent = win, c.child = child, c.g = geom, c.s = s;
    c.scroll = scroll, c.shown = shown, c.prev = prev;
    c.frame = frame, c.view = view, c.rail = rail;
    c.thumb = L::thumb(geom, shown, track, min_thumb);
    c.rail_hovered = rail_hov, c.rail_held = rail_held;
    c.had_focus = had_focus, c.key_focus = key_focus;
    c.sel = sel, c.sel_in = sel_in, c.pending_focus = pending;
    c.frame_no = g.FrameCount;
    ++g_depth;
    if (!open) {  // clipped away: nothing to draw (the child still ends, and the position is kept)
        fill_empty(st, count);
        w_list_end(st);
        st->selected = sel;
        return false;
    }

    // free scrolling that carried the selection over a cut edge selects the nearest fully visible row
    const L::Range rg = L::visible(geom, shown);
    if (free_scroll && !key_moved && !requested && std::fabs(shown - prev) >= 0.5f) {
        int32_t f = L::follow(sel, rg);
        if (f != sel) f = L::past_captions(caps, f, f > sel ? 1 : -1, count);  // a caption at the cut edge: the row inside
        if (f != sel) {
            sel = f;
            if (had_focus) c.pending_focus = f;
        }
    }
    c.sel = sel;
    c.next = rg.first >= 0 ? rg.first : 0;

    st->selected = sel;
    st->first = rg.first, st->last = rg.last, st->first_full = rg.first_full, st->last_full = rg.last_full;
    st->count = count;
    const L::Cuts cut = L::cuts(geom, shown);
    st->flags = w::on(sel != sel_in, KILN_UI_LIST_SELECTION_MOVED) | w::on(std::fabs(shown - prev) >= 0.5f, KILN_UI_LIST_SCROLLED) |
                w::on(!cut.top, KILN_UI_LIST_AT_TOP) | w::on(!cut.bottom, KILN_UI_LIST_AT_BOTTOM) | w::on(L::fits(geom), KILN_UI_LIST_FITS) |
                w::on(had_focus, KILN_UI_LIST_FOCUSED);
    st->scroll = shown / s;
    st->scroll_max = L::scroll_max(geom) / s;
    st->row_height = row;
    // the first row's place, for rows drawn by hand (the cursor itself: the content's size is the list's, not the cursor's)
    child->DC.CursorPos = child->DC.CursorPosPrevLine =
        ImVec2(view.Min.x + std::round(w::px(e, geo::kListPadX)), view.Min.y + L::row_top(geom, c.next) - shown);
    return true;
}

namespace {
// Ends the innermost list (its child window is the current window): the outline and fades over its rows, its child, the
// rail, the parent's cursor, its remembered position; with `report`, the caller's KilnUiListState (list_begin's) gets the
// selection and flags. Unwinding passes false: that state may be gone with the callback that left the list open.
void end_top_list(ImGuiContext& g, bool report) {
    ListCtx& c = g_lists[g_depth - 1];
    const w::Env e = w::env();
    // over the rows: a focused row's outline, then the fades at the cut edges
    if (c.focus_drawn)
        w::focus_outline(ImGui::GetWindowDrawList(), e, c.focus_rect.Min.x, c.focus_rect.Min.y, c.focus_rect.Max.x,
                         c.focus_rect.Max.y, c.focus_alpha);
    draw_fades(c, e);
    c.child->DC.IsSetPos = false;  // rows placed by hand do not grow the child: its content size is the list's
    ImGui::EndChild();
    ImGuiWindow* win = g.CurrentWindow;
    draw_rail(c, e);
    if (c.placed) {  // place(): the cursor does not move
        win->DC.CursorPos = c.cursor, win->DC.CursorPosPrevLine = c.cursor_prev_line, win->DC.CursorMaxPos = c.cursor_max;
        win->DC.CurrLineSize = c.curr_line, win->DC.PrevLineSize = c.prev_line;
        win->DC.CurrLineTextBaseOffset = c.curr_base, win->DC.PrevLineTextBaseOffset = c.prev_base;
        win->DC.IsSameLine = c.same_line, win->DC.IsSetPos = c.set_pos;
    } else {
        win->DC.CursorMaxPos.x = std::max(win->DC.CursorMaxPos.x, c.frame.Max.x);  // the rail column is the list's too
    }
    // remembered for the next frame (and a return from another section): the position in UI units, the focus
    L::Position& mem = g_positions.use(c.id, static_cast<uint64_t>(g.FrameCount));
    mem.scroll_units = c.scroll / c.s;
    mem.selected = c.sel;
    mem.focus_row = c.focus_row;
    mem.focus_id = c.focus_id;
    mem.count = c.g.count;
    mem.fresh = false;
    if (report && c.st) {
        c.st->selected = c.sel;
        if (c.sel != c.sel_in) c.st->flags |= KILN_UI_LIST_SELECTION_MOVED;
        if (c.focus_row >= 0) c.st->flags |= KILN_UI_LIST_FOCUSED;
        else c.st->flags &= ~static_cast<uint32_t>(KILN_UI_LIST_FOCUSED);
    }
    const bool hovered = ImGui::IsMouseHoveringRect(c.frame.Min, c.frame.Max, false) && g.HoveredWindow &&
                         g.HoveredWindow->RootWindow == win->RootWindow;
    record_list(c, e, w::on(hovered, KILN_UI_W_HOVERED) | w::on(c.focus_row >= 0, KILN_UI_W_FOCUSED) | w::on(c.rail_held, KILN_UI_W_ACTIVE) |
                          w::on(c.sel != c.sel_in, KILN_UI_W_CHANGED));
    if (c.focus_row >= 0) g_focus_owner = FocusOwner{c.id, c.focus_id, g.FrameCount};
    g_lists[--g_depth] = ListCtx{};
}
}  // namespace

void KILN_CALL w_list_end(KilnUiListState* st) {
    (void)st;  // the list in progress (list_begin's state) is the one ended
    if (!GImGui) return;
    ImGuiContext& g = *GImGui;
    drop_stale_lists(g);
    // only while its child is the current window: a child a row began and did not end is in the way (ImGui's checks
    // report it), and the list stays open for widgets_unwind to end properly after that child (lists_end_to)
    if (!g_depth || g.CurrentWindow != g_lists[g_depth - 1].child) return;
    end_top_list(g, true);
}

// ---- the lists half of widgets_unwind (widgets.h) ----

int lists_open() {
    if (!ImGui::GetCurrentContext() || !in_frame()) return 0;
    drop_stale_lists(*GImGui);
    return static_cast<int>(g_depth);
}

void lists_end_to(int depth) {
    if (!ImGui::GetCurrentContext() || !in_frame()) return;
    ImGuiContext& g = *GImGui;
    drop_stale_lists(g);
    const size_t keep = depth > 0 ? static_cast<size_t>(depth) : 0;
    while (g_depth > keep && g.CurrentWindow == g_lists[g_depth - 1].child) {
        g_lists[g_depth - 1].st = nullptr;  // the caller's state is never touched again
        end_top_list(g, false);
        drop_stale_lists(g);
    }
}

// ---- a row ----

namespace {
// A section caption row (KILN_UI_ROW_CAPTION, 0.2.0-dev.32.23): the divider at the foot of the list's next row, no item
// (never focused, selected or clicked); outside a list, the divider at the cursor.
uint32_t caption_row(ListCtx* c, const w::Env& e, const KilnUiRow& row) {
    if (!c) {
        widgets_table()->divider(row.title, row.trailing);
        return 0;
    }
    const int32_t index = c->next++;
    const float y = c->view.Min.y + L::row_top(c->g, index) - c->shown;
    const float pad = std::round(w::px(e, geo::kListPadX));
    const float line = w::divider_line_height(e, row.title, row.trailing);
    const float cy = y + c->g.row - std::round(w::px(e, ws::geo::kDividerBottom)) - line * 0.5f;
    w::divider_line(ImGui::GetWindowDrawList(), e, c->view.Min.x + pad, c->view.Max.x - pad, cy, row.title, row.trailing, e.alpha);
    return 0;
}
}  // namespace

uint32_t KILN_CALL w_list_row(KilnStr id, const KilnUiRow* row, uint32_t flags) {
    if (!row || row->size < sizeof(KilnUiRow) || !str_ok(id) || !in_frame() || !ImGui::GetCurrentContext()) return 0;
    for (KilnStr s : {row->title, row->subtitle, row->trailing, row->badge, row->error})
        if (!str_ok(s)) return 0;
    const w::Env e = w::env();
    ListCtx* c = current_list();
    if (row->row_flags & KILN_UI_ROW_CAPTION) return caption_row(c, e, *row);
    int32_t index = -1;
    char row_id[24];
    KilnStr rid = id;
    float h_units = row->height_units > 0 && std::isfinite(row->height_units) ? std::min(row->height_units, 4096.0f) : 0.0f;
    if (c) {  // the list's next row: its place in the viewport
        index = c->next++;
        const float y = c->view.Min.y + L::row_top(c->g, index) - c->shown;
        const float h = h_units > 0 ? std::round(w::px(e, h_units)) : c->g.row;
        const float pad = std::round(w::px(e, geo::kListPadX));
        widgets_table()->place(c->view.Min.x + pad, y, c->view.Max.x - pad, y + h);
        if (!id.len) {  // no id given: the row's index keeps rows apart
            rid = KilnStr{row_id, static_cast<size_t>(std::snprintf(row_id, sizeof row_id, "##row%d", index))};
        }
        if (index == c->sel) flags |= KILN_UI_W_SELECTED;
    }
    const bool boxed = !c && (row->row_flags & KILN_UI_ROW_SMALL_ICON);
    // outside a list: the library row across the available width, or plate 13's boxed row fitted to its text
    float wdt = 0, hgt = 0;
    if (!c) {
        if (boxed) {
            float tw = 0, th = 0;
            w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, row->title.ptr ? row->title.ptr : "", len_of(row->title), geo::kSmallText, &tw, &th);
            wdt = std::max(w::px(e, geo::kSmallRowW), tw + w::px(e, 2 * geo::kSmallPadX + geo::kSmallIcon + geo::kSmallGap + geo::kChevronCol));
            hgt = h_units > 0 ? w::px(e, h_units) : th + w::px(e, 2 * geo::kSmallPadY);
        } else {
            wdt = std::max(1.0f, ImGui::GetContentRegionAvail().x);
            hgt = w::px(e, h_units > 0 ? h_units : e.t.metrics[KILN_UI_METRIC_LIBRARY_ROW]);
        }
    }
    // in a list the error is the second line and a red edge inside the row (the rows keep their height and do not draw
    // over each other); outside a list, the toolkit's edge and the message line under the row
    const KilnStr err = c ? KilnStr{nullptr, 0} : row->error;
    const uint32_t item_flags = c ? (flags & ~static_cast<uint32_t>(KILN_UI_W_ERROR)) : flags;
    w::Item it;
    if (!w::begin(it, e, rid, std::round(wdt), std::round(hgt), item_flags, err)) return 0;
    if (c) {
        // keyboard / pad focus: a move the list made lands here; focus arriving (a nav move into the list) selects
        if (index == c->pending_focus && it.id) {
            ImGui::SetFocusID(it.id, c->child);
            if (c->key_focus) ImGui::SetNavCursorVisibleAfterMove();
            it.focused = true;
            it.focus_shown = (c->key_focus || it.focus_shown) && !it.disabled;
            it.result |= KILN_UI_W_FOCUSED;
            c->pending_focus = -1;
        }
        if (it.focused) {
            c->focus_row = index;
            c->focus_id = it.id;
            const L::Position* mem = g_positions.find(c->id);
            if (index != c->sel && (!mem || mem->focus_row != index)) c->sel = index;
        }
        if (it.pressed && index != c->sel) c->sel = index;
    }
    ImDrawList* d = ImGui::GetWindowDrawList();
    const bool focus_fill = it.focus_shown;
    if (!boxed) it.travel = 0;  // a library row does not move when pressed (the mock's .modrow)
    RowText tx{row->title.ptr, len_of(row->title), row->subtitle.ptr, len_of(row->subtitle), false};
    if (c && (len_of(row->error) || (flags & KILN_UI_W_ERROR))) {
        if (len_of(row->error)) tx.sub = row->error.ptr, tx.sub_n = row->error.len;
        tx.sub_is_error = true;
    }
    draw_library_row(d, e, it, *row, tx, focus_fill, boxed);
    if (c && it.focus_shown) {  // the row's own outline (1 unit out, .modrow:focus), drawn over the rows at list_end
        const float out = w::px(e, geo::kFocusOutlineOut) - w::px(e, e.t.metrics[KILN_UI_METRIC_FOCUS_OFFSET]);
        c->focus_drawn = true;
        c->focus_rect = ImRect(it.x0 - out, it.y0 + it.travel - out, it.x1 + out, it.y1 + it.travel + out);
        c->focus_alpha = it.alpha;
        it.focus_shown = false;  // not the generic outline in w::end
    }
    if (!boxed) it.hover = it.press = 0;  // a library row shows hover and press itself: no state filter, no pressed line
    w::end(it, e);
    return it.result;
}

// ---- a card ----

uint32_t KILN_CALL w_card(KilnStr id, const KilnUiCard* card, uint32_t flags) {
    if (!card || card->size < sizeof(KilnUiCard) || !str_ok(id) || !in_frame() || !ImGui::GetCurrentContext()) return 0;
    for (KilnStr s : {card->caption, card->title, card->subtitle, card->error})
        if (!str_ok(s)) return 0;
    const w::Env e = w::env();
    float cw = 0, ch = 0, tw = 0, th = 0, sw = 0, sh = 0;
    if (len_of(card->caption)) w::measure(e, KILN_TEXT_STYLE_UI_CAPTION, card->caption.ptr, card->caption.len, geo::kCardCaption, &cw, &ch);
    if (len_of(card->title)) w::measure(e, KILN_TEXT_STYLE_UI_LIST_NAME, card->title.ptr, card->title.len, geo::kCardTitle, &tw, &th);
    if (len_of(card->subtitle)) w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, card->subtitle.ptr, card->subtitle.len, 0, &sw, &sh);
    const float img_w = card->image ? w::px(e, geo::kCardImageW) : 0, img_h = card->image ? w::px(e, geo::kCardImageH) : 0;
    const float gap = card->image ? w::px(e, geo::kCardGap) : 0;
    const float text_w = std::max({cw, tw, sw}), text_h = ch + th + sh;
    float wdt = 0, hgt = 0;
    if (card->width_units > 0 && std::isfinite(card->width_units)) wdt = w::px(e, std::min(card->width_units, 8192.0f));
    else if (card->width_units < 0) wdt = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    else wdt = std::max(w::px(e, geo::kCardW), w::px(e, 2 * geo::kCardPadX) + img_w + gap + text_w);
    if (card->height_units > 0 && std::isfinite(card->height_units)) hgt = w::px(e, std::min(card->height_units, 8192.0f));
    else hgt = w::px(e, 2 * geo::kCardPadY) + std::max(img_h, text_h);
    w::Item it;
    if (!w::begin(it, e, id, std::round(wdt), std::round(hgt), flags, card->error)) return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = it.alpha, x0 = it.x0, y0 = it.y0 + it.travel, x1 = it.x1, y1 = it.y1 + it.travel;
    const bool focus_fill = it.focus_shown;
    // the ground: the game's widget background tinted, cream when focused (hover and press: the toolkit's glow and filter)
    if (it.hover > 0.001f) w::hover_glow(d, e, x0, y0, x1, y1, it.hover, a);
    uint32_t ground = focus_fill ? tok(e, KILN_UI_TOKEN_FOCUS_FILL) : tok(e, KILN_UI_TOKEN_HOVER);
    if (it.selected && !focus_fill) ground = tok(e, KILN_UI_TOKEN_SELECTED);
    w::rect(d, x0, y0, x1, y1, ground, a);  // plate 13's card: a clean raised box (the game's card art has a torn edge)
    if (!focus_fill) w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_FIELD_EDGE), a, w::px(e, 1));
    if (it.selected && !focus_fill)
        w::rect(d, x0, y0, x0 + w::px(e, e.t.metrics[KILN_UI_METRIC_SELECTED_BAR]), y1, tok(e, KILN_UI_TOKEN_SELECTED_BAR), a);
    float x = x0 + w::px(e, geo::kCardPadX);
    const float cy = (y0 + y1) * 0.5f;
    if (card->image) {
        image_fit(card->image, x, cy - img_h * 0.5f, x + img_w, cy + img_h * 0.5f, a);
        x += img_w + gap;
    }
    d->PushClipRect(ImVec2(x, y0), ImVec2(std::max(x, x1 - w::px(e, geo::kCardPadX)), y1), true);
    float y = std::round(cy - text_h * 0.5f);
    const uint32_t sub = tok(e, focus_fill ? KILN_UI_TOKEN_FOCUS_SUB : KILN_UI_TOKEN_SUB);
    if (ch > 0) {
        w::text(d, e, KILN_TEXT_STYLE_UI_CAPTION, x, y, card->caption.ptr, card->caption.len, sub, a, 0, geo::kCardCaption);
        y += ch;
    }
    if (th > 0) {
        w::text(d, e, KILN_TEXT_STYLE_UI_LIST_NAME, x, y, card->title.ptr, card->title.len,
                tok(e, focus_fill ? KILN_UI_TOKEN_FOCUS_INK : KILN_UI_TOKEN_INK), a, 0, geo::kCardTitle);
        y += th;
    }
    if (sh > 0) w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, x, y, card->subtitle.ptr, card->subtitle.len, sub, a);
    d->PopClipRect();
    w::end(it, e);
    return it.result;
}

// ---- an item slot ----

namespace {

// The slot item_slot and item_slot_look draw over (x0, y0)-(x1, y1) (the press travel already in): the hover glow, the
// ground and its light, the outline, the image, the chosen slot's gold outline. `hover` 0..1, `a` the state's alpha.
void slot_body(ImDrawList* d, const w::Env& e, float x0, float y0, float x1, float y1, KilnHandle image, uint32_t rarity_rgba,
               float hover, bool selected, float a) {
    const bool rare = (rarity_rgba & 0xffu) != 0;
    const uint32_t base = tok(e, KILN_UI_TOKEN_BADGE);
    const uint32_t edge = rare ? (rarity_rgba | 0xffu) : tok(e, KILN_UI_TOKEN_FIELD_EDGE);
    // the slot: a dark ground lit from below in the rarity's colour (.rare's radial-gradient(ellipse at bottom, ...)), the
    // game's slot mask when it is there (hover and press: the toolkit's glow and filter)
    const uint32_t ground = rare ? ws::mix(base, rarity_rgba | 0xffu, 0.10f) : base;
    const uint32_t lit = ws::mix(ground, rare ? (rarity_rgba | 0xffu) : tok(e, KILN_UI_TOKEN_EDGE), rare ? 0.45f : 0.6f);
    if (hover > 0.001f) w::hover_glow(d, e, x0, y0, x1, y1, hover, a);
    if (!w::art(d, e, KILN_UI_ART_SLOT, x0, y0, x1, y1, ground, a, nullptr, nullptr, KILN_UI_NINE_STRETCH)) w::rect(d, x0, y0, x1, y1, ground, a);
    const float mid = y0 + (y1 - y0) * geo::kSlotLitFrom;
    d->AddRectFilledMultiColor(ImVec2(x0, mid), ImVec2(x1, y1), im(lit, 0), im(lit, 0), im(lit, a), im(lit, a));
    w::art(d, e, KILN_UI_ART_SLOT_OUTLINE, x0, y0, x1, y1, ws::alpha_times(edge, geo::kSlotOutlineAlpha), a, nullptr, nullptr,
           KILN_UI_NINE_STRETCH);
    w::rect(d, x0, y0, x1, y1, edge, a, w::px(e, 1));
    if (image) {
        const float inset = (x1 - x0) * (1.0f - geo::kSlotImage) * 0.5f;
        image_fit(image, x0 + inset, y0 + inset, x1 - inset, y1 - inset, a);
    }
    if (selected) {  // a chosen slot keeps its own gold outline while focus moves (.slot.chosen)
        const float out = w::px(e, geo::kChosenOut + e.t.metrics[KILN_UI_METRIC_FOCUS_WIDTH] * 0.5f);
        w::rect(d, x0 - out, y0 - out, x1 + out, y1 + out, tok(e, KILN_UI_TOKEN_GOLD), a, w::px(e, e.t.metrics[KILN_UI_METRIC_FOCUS_WIDTH]));
    }
}

// item_slot_look's corner: `text` on a dark plate in the slot's bottom right corner (the game's inventory count), kept
// inside the slot. The player's text scale grows it only as far as the slot holds it: past that the words get smaller
// instead, since a count cut at the slot's edge reads as another number ("2.4k" for "12.4k").
void slot_corner(ImDrawList* d, const w::Env& e, float x0, float y0, float x1, float y1, KilnStr text, float a) {
    const size_t n = len_of(text);
    if (!n) return;
    const float in = w::px(e, geo::kCornerIn), pad = w::px(e, geo::kCornerPadX), pad_y = w::px(e, geo::kCornerPadY);
    // the plate sits `in` from the bottom right corner and may reach the slot's other edges
    const float room_w = (x1 - x0) - in - 2 * pad, room_h = (y1 - y0) - in - 2 * pad_y;
    float size = geo::kCornerText, tw = 0, th = 0;
    w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, text.ptr, n, size, &tw, &th);
    // a second pass for the font's rounding at the new size (a little under the room's measure)
    for (int pass = 0; pass < 2 && (tw > room_w || th > room_h); ++pass) {
        const float k = L::corner_fit(tw, th, room_w, room_h) * (pass ? 0.94f : 1.0f);
        if (!(k > 0)) return;  // a slot too small for any words
        size *= k;
        w::measure(e, KILN_TEXT_STYLE_UI_SECONDARY, text.ptr, n, size, &tw, &th);
    }
    const float right = x1 - in, bottom = y1 - in;
    const float px0 = right - tw - 2 * pad, py0 = bottom - th - 2 * pad_y;
    d->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
    w::rect(d, px0, py0, right, bottom, ws::alpha_times(tok(e, KILN_UI_TOKEN_PANEL_DARK), geo::kCornerAlpha), a);
    w::text(d, e, KILN_TEXT_STYLE_UI_SECONDARY, right - pad, py0 + pad_y, text.ptr, n, tok(e, KILN_UI_TOKEN_INK), a,
            KILN_RENDER_TEXT_RIGHT, size);
    d->PopClipRect();
}

}  // namespace

uint32_t KILN_CALL w_item_slot(KilnStr id, KilnHandle image, uint32_t rarity_rgba, uint32_t flags, KilnStr error) {
    if (!str_ok(id) || !str_ok(error) || !in_frame() || !ImGui::GetCurrentContext()) return 0;
    const w::Env e = w::env();
    const float size = std::round(w::px(e, (flags & KILN_UI_W_COMPACT) ? geo::kSlotCompact : geo::kSlot));
    w::Item it;
    if (!w::begin(it, e, id, size, size, flags, error)) return 0;
    slot_body(ImGui::GetWindowDrawList(), e, it.x0, it.y0 + it.travel, it.x1, it.y1 + it.travel, image, rarity_rgba, it.hover,
              it.selected, it.alpha);
    w::end(it, e);
    return it.result;
}

void KILN_CALL w_item_slot_look(const KilnUiSlotLook* look) {
    if (!look || look->size < sizeof(KilnUiSlotLook) || !str_ok(look->corner) || !in_frame() || !ImGui::GetCurrentContext()) return;
    ImGuiWindow* win = GImGui->CurrentWindow;
    if (!win || win->SkipItems) return;
    const float x0 = look->x0, y0 = look->y0, x1 = look->x1, y1 = look->y1;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) || !(x1 > x0) || !(y1 > y0)) return;
    const w::Env e = w::env();
    const float out = w::px(e, 8);  // the chosen and focus outlines reach past the slot
    if (!ImGui::IsRectVisible(ImVec2(x0 - out, y0 - out), ImVec2(x1 + out, y1 + out))) return;
    // no ImGui item: the states come from the caller, item_slot's look and decorations (w::finish) from the same code
    const ws::Look l = ws::slot_look_of(look->look, e.alpha);
    w::Item it;
    it.visible = true;
    it.x0 = x0, it.y0 = y0, it.x1 = x1, it.y1 = y1;
    it.hover = l.hover, it.press = l.press, it.focus_shown = l.focused, it.alpha = l.alpha;
    it.disabled = l.disabled, it.selected = l.selected;
    it.flags = (l.disabled ? static_cast<uint32_t>(KILN_UI_W_DISABLED) : 0u) | (l.selected ? static_cast<uint32_t>(KILN_UI_W_SELECTED) : 0u);
    it.travel = it.press * e.t.motion[KILN_UI_MOTION_PRESS_TRAVEL] * e.s;
    ImDrawList* d = ImGui::GetWindowDrawList();
    it.vtx0 = d->VtxBuffer.Size;
    slot_body(d, e, x0, y0 + it.travel, x1, y1 + it.travel, look->image, look->rarity_rgba, it.hover, it.selected, it.alpha);
    slot_corner(d, e, x0, y0 + it.travel, x1, y1 + it.travel, look->corner, it.alpha);
    w::finish(it, e);
}

// ---- a meter ----

uint32_t KILN_CALL w_meter(KilnStr id, float fraction, KilnStr label, uint32_t flags, KilnStr error) {
    if (!str_ok(id) || !str_ok(label) || !str_ok(error) || !in_frame() || !ImGui::GetCurrentContext()) return 0;
    ImGuiContext& g = *GImGui;
    const w::Env e = w::env();
    float track = w::px(e, geo::kMeterW);
    // kiln.ui's set_next_item_width: the whole meter (a width that is not a finite number is no width; at most the
    // design's widest box, so the layout never gets an infinite item)
    if ((g.NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth) && std::isfinite(g.NextItemData.Width)) {
        const float want = g.NextItemData.Width;
        const float whole = want > 0 ? want : std::max(1.0f, ImGui::GetContentRegionAvail().x + want);
        float lw = 0, lh = 0;
        if (len_of(label)) w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, label.ptr, label.len, geo::kMeterText, &lw, &lh);
        track = std::clamp(whole - (lw > 0 ? lw + w::px(e, geo::kMeterGap) : 0) - w::px(e, 2 * geo::kMeterPadY), w::px(e, 24),
                           w::px(e, 8192));
    }
    float lw = 0, lh = 0;
    if (len_of(label)) w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, label.ptr, label.len, geo::kMeterText, &lw, &lh);
    const float pad = w::px(e, geo::kMeterPadY), bar_h = std::round(w::px(e, geo::kMeterH));
    const float wdt = std::round(pad * 2 + track + (lw > 0 ? w::px(e, geo::kMeterGap) + lw : 0));
    const float hgt = std::round(pad * 2 + std::max(bar_h, lh));
    w::Item it;
    if (!w::begin(it, e, id, wdt, hgt, flags, error, -1, false)) return 0;  // passive: no button behaviour, not a stop
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = it.alpha, cy = (it.y0 + it.y1) * 0.5f + it.travel;
    const float x0 = std::round(it.x0 + pad), x1 = std::round(x0 + track), y0 = std::round(cy - bar_h * 0.5f), y1 = y0 + bar_h;
    const float f = L::meter_fill(fraction);
    if (it.hover > 0.001f) w::hover_glow(d, e, it.x0, it.y0, it.x1, it.y1, it.hover, a);
    // plate 13's meter (.spec-progress): a sunken track with its edge, the cream-gold fill inside it (the game's loading-bar
    // art is a thin line of another shape: not used)
    const float edge = std::max(1.0f, std::round(w::px(e, e.t.metrics[KILN_UI_METRIC_HAIRLINE])));
    w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_FIELD), a);
    if (f > 0) {
        const float fx = std::round(x0 + edge + (x1 - x0 - 2 * edge) * f);
        w::rect(d, x0 + edge, y0 + edge, fx, y1 - edge, ws::mix(tok(e, KILN_UI_TOKEN_SLIDER_FILL), tok(e, KILN_UI_TOKEN_CAPTION_GOLD), 0.5f), a);
    }
    w::rect(d, x0, y0, x1, y1, tok(e, KILN_UI_TOKEN_DIVIDER), a, edge);
    if (lw > 0)
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, x1 + w::px(e, geo::kMeterGap), cy, label.ptr, label.len, tok(e, KILN_UI_TOKEN_INK), a,
                KILN_RENDER_TEXT_CENTER_Y, geo::kMeterText);
    w::end(it, e);
    return it.result;
}

// ---- the hint bar ----

namespace {

// One hint's pieces and size: the keyboard's caps (one per "+" part; an arrow part draws the game's triangle), or the
// pad family's glyph, then its words.
struct HintLook {
    bool pad = false;
    std::string_view caps[6];
    float cap_w[6] = {};
    size_t ncaps = 0;
    KilnHandle glyph = 0;       // the pad glyph: the game's picture (kiln.ui.theme pad_glyph) when it is there
    float glyph_w = 0, glyph_h = 0;
    float label_w = 0, label_h = 0, gap = 0;
    float w = 0, h = 0;
};

// The keyboard legend a hint shows: its own, else the action's (Move and Scroll: the arrow keys, which move and scroll
// lists; the font has no arrows, so they are caps with the triangle).
std::string_view legend_of(const KilnUiHint& h) {
    if (h.key.len && h.key.ptr) return std::string_view(h.key.ptr, h.key.len);
    if (h.action == KILN_UI_HINT_MOVE || h.action == KILN_UI_HINT_SCROLL) return "\xE2\x86\x91+\xE2\x86\x93";
    return ws::hint_key(h.action);
}

HintLook measure_hint(const w::Env& e, const KilnUiHint& h, const KilnUiWidgetsInput& in) {
    HintLook k;
    k.pad = in.device == KILN_UI_DEVICE_GAMEPAD;
    if (!k.pad) {
        k.ncaps = L::split_legend(legend_of(h), k.caps, 6);
        for (size_t i = 0; i < k.ncaps; ++i) {
            float tw = 0, th = 0;
            if (L::arrow_of(k.caps[i]) != L::Arrow::none) tw = w::px(e, geo::kArrow);
            else w::measure(e, KILN_TEXT_STYLE_UI_KEYCAP, k.caps[i].data(), k.caps[i].size(), 0, &tw, &th);
            k.cap_w[i] = std::round(std::max(w::px(e, ws::geo::kKeycapMinW), tw + 2 * w::px(e, ws::geo::kKeycapPadX)));
            k.glyph_w += k.cap_w[i] + (i ? std::round(w::px(e, geo::kCapGap)) : 0);
        }
        k.glyph_h = k.ncaps ? std::round(w::px(e, ws::geo::kKeycapH)) : 0;
    } else {
        k.glyph_h = std::round(w::px(e, ws::geo::kPadGlyph));
        k.glyph_w = k.glyph_h;
        const int32_t button = L::hint_pad_button(h.action);
        KilnUiArt a{};
        a.size = sizeof a;
        if (button < 0) {
            k.glyph_w = k.glyph_h = 0;  // an action with no button: its words only
        } else if (theme_table()->pad_glyph(L::kHintPadFamily, static_cast<uint32_t>(button), &a) == KILN_OK &&
                   a.state == KILN_UI_ART_READY && a.image && a.width && a.height) {
            k.glyph = a.image;  // the glyph's own shape: shoulder buttons are wider than face buttons
            k.glyph_w = std::round(k.glyph_h * std::clamp(static_cast<float>(a.width) / static_cast<float>(a.height), 0.5f, 2.5f));
        }  // else the art is missing (or still loading): the fallback circle with the button's name
    }
    if (h.label.len && h.label.ptr) w::measure(e, KILN_TEXT_STYLE_UI_CONTROL, h.label.ptr, h.label.len, 0, &k.label_w, &k.label_h);
    k.gap = k.glyph_w > 0 && k.label_w > 0 ? std::round(w::px(e, ws::geo::kHintGap)) : 0;
    k.w = std::round(k.glyph_w + k.gap + k.label_w);
    k.h = std::max({k.glyph_h, k.label_h, 1.0f});
    return k;
}

// The game's triangle mask turned to an arrow, centred at (cx, cy): `size` along the arrow, a little less across.
void arrow_at(ImDrawList* d, const w::Env& e, L::Arrow dir, float cx, float cy, float size, uint32_t rgba, float alpha) {
    const bool flat = dir == L::Arrow::up || dir == L::Arrow::down;
    const float hw = (flat ? size : size * 0.86f) * 0.5f, hh = (flat ? size * 0.86f : size) * 0.5f;
    const ImU32 c = im(rgba, alpha);
    KilnUiArt a{};
    a.size = sizeof a;
    ImTextureRef tex;
    const char* path = art::kArtPaths[KILN_UI_ART_TRIANGLE];
    if (art_lookup(path, std::strlen(path), &a) == KILN_OK && a.state == KILN_UI_ART_READY && image_texture(a.image, &tex)) {
        float uv[8];
        L::arrow_uvs(dir, uv);
        d->AddImageQuad(tex, ImVec2(cx - hw, cy - hh), ImVec2(cx + hw, cy - hh), ImVec2(cx + hw, cy + hh), ImVec2(cx - hw, cy + hh),
                        ImVec2(uv[0], uv[1]), ImVec2(uv[2], uv[3]), ImVec2(uv[4], uv[5]), ImVec2(uv[6], uv[7]), c);
        return;
    }
    switch (dir) {  // no art: a flat triangle
        case L::Arrow::down: d->AddTriangleFilled(ImVec2(cx - hw, cy - hh), ImVec2(cx + hw, cy - hh), ImVec2(cx, cy + hh), c); break;
        case L::Arrow::left: d->AddTriangleFilled(ImVec2(cx + hw, cy - hh), ImVec2(cx + hw, cy + hh), ImVec2(cx - hw, cy), c); break;
        case L::Arrow::right: d->AddTriangleFilled(ImVec2(cx - hw, cy - hh), ImVec2(cx - hw, cy + hh), ImVec2(cx + hw, cy), c); break;
        default: d->AddTriangleFilled(ImVec2(cx - hw, cy + hh), ImVec2(cx + hw, cy + hh), ImVec2(cx, cy - hh), c); break;
    }
}

// A hint's ImGui id seed: its action, words and key (two hints of one action in a window are two widgets, each with its
// own hover and press), salted with its place in a bar.
uint32_t hint_seed(const KilnUiHint& h, uint32_t salt) {
    ImGuiID s = ImHashData(&h.action, sizeof h.action, salt);
    if (len_of(h.label)) s = ImHashData(h.label.ptr, h.label.len, s);
    if (len_of(h.key)) s = ImHashData(h.key.ptr, h.key.len, s);
    return s;
}

// One hint drawn at (x, its vertical centre cy) as a button (a mouse player clicks it); its result bits.
uint32_t draw_hint(const w::Env& e, const KilnUiHint& h, const HintLook& k, const KilnUiWidgetsInput& in, float x, float cy, uint32_t seed) {
    char id[24];
    const int n = std::snprintf(id, sizeof id, "##hint%08X", seed);
    widgets_table()->place(x, std::round(cy - k.h * 0.5f), x + k.w, std::round(cy - k.h * 0.5f) + k.h);
    w::Item it;
    if (!w::begin(it, e, KilnStr{id, static_cast<size_t>(n)}, k.w, k.h, h.flags & KILN_UI_W_DISABLED, KilnStr{nullptr, 0},
                  ImGuiButtonFlags_None, false))
        return 0;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = it.alpha, mid = cy + it.travel;
    float gx = it.x0;
    if (!k.pad) {
        const float kh = k.glyph_h, y0 = std::round(mid - kh * 0.5f), y1 = y0 + kh, r = w::px(e, e.t.metrics[KILN_UI_METRIC_KEYCAP_RADIUS]);
        const float shade = std::max(1.0f, std::round(w::px(e, 2)));
        for (size_t i = 0; i < k.ncaps; ++i) {
            const float x1 = gx + k.cap_w[i];
            d->AddRectFilled(ImVec2(gx, y0), ImVec2(x1, y1), im(tok(e, KILN_UI_TOKEN_KEYCAP_SHADE), a), r);  // the cap's lower edge
            d->AddRectFilled(ImVec2(gx, y0), ImVec2(x1, y1 - shade), im(tok(e, KILN_UI_TOKEN_KEYCAP), a), r);
            const L::Arrow dir = L::arrow_of(k.caps[i]);
            if (dir != L::Arrow::none)
                arrow_at(d, e, dir, (gx + x1) * 0.5f, (y0 + y1 - shade) * 0.5f, w::px(e, geo::kArrow), tok(e, KILN_UI_TOKEN_KEYCAP_INK), a);
            else
                w::text(d, e, KILN_TEXT_STYLE_UI_KEYCAP, (gx + x1) * 0.5f, (y0 + y1 - shade) * 0.5f, k.caps[i].data(), k.caps[i].size(),
                        tok(e, KILN_UI_TOKEN_KEYCAP_INK), a, KILN_RENDER_TEXT_CENTER_X | KILN_RENDER_TEXT_CENTER_Y);
            gx = x1 + std::round(w::px(e, geo::kCapGap));
        }
    } else if (k.glyph_w > 0) {
        const float y0 = std::round(mid - k.glyph_h * 0.5f);
        if (!image_fit(k.glyph, gx, y0, gx + k.glyph_w, y0 + k.glyph_h, a)) {  // the art missing: a circle and the name
            const char* word = ws::hint_pad_text(h.action, in.glyphs);
            d->AddCircleFilled(ImVec2(gx + k.glyph_w * 0.5f, mid), k.glyph_h * 0.42f, im(tok(e, KILN_UI_TOKEN_KEYCAP), a));
            w::text(d, e, KILN_TEXT_STYLE_UI_KEYCAP, gx + k.glyph_w * 0.5f, mid, word, std::strlen(word), tok(e, KILN_UI_TOKEN_KEYCAP_INK), a,
                    KILN_RENDER_TEXT_CENTER_X | KILN_RENDER_TEXT_CENTER_Y, std::strlen(word) > 2 ? geo::kPadWordText : 0.0f);
        }
    }
    if (k.label_w > 0)
        w::text(d, e, KILN_TEXT_STYLE_UI_CONTROL, it.x0 + k.glyph_w + k.gap, mid, h.label.ptr, h.label.len,
                ws::mix(tok(e, KILN_UI_TOKEN_INK), tok(e, KILN_UI_TOKEN_GOLD), 0.4f * it.hover), a, KILN_RENDER_TEXT_CENTER_Y);
    it.focus_shown = false;  // a hint is not a focus stop
    w::end(it, e);
    return it.result;
}

// A hint bar's hints measured (hint_bar and hint_bar_size draw and size by the same numbers): each hint's look and width,
// which ones belong to the hint after them, the tallest. False when a hint's texts are not valid. count <= kMaxHints.
bool measure_bar(const w::Env& e, const KilnUiHint* hints, uint32_t count, const KilnUiWidgetsInput& in, HintLook* looks, float* widths,
                 bool* joined, float* line_h) {
    for (uint32_t i = 0; i < count; ++i)
        if (!str_ok(hints[i].label) || !str_ok(hints[i].key)) return false;
    *line_h = 0;
    for (uint32_t i = 0; i < count; ++i) {
        looks[i] = measure_hint(e, hints[i], in);
        widths[i] = looks[i].w;
        joined[i] = !hints[i].label.len && i + 1 < count;  // no words: one hint with the next ([Q][E] Sections)
        *line_h = std::max(*line_h, looks[i].h);
    }
    return true;
}

// The gaps between a bar's hints, pixels: between two hints, and between a word-less hint and the one it joins.
float bar_gap(const w::Env& e) { return std::round(w::px(e, geo::kHintSetGap)); }
float bar_joined_gap(const w::Env& e) { return std::round(w::px(e, geo::kCapGap)); }

}  // namespace

int32_t KILN_CALL w_hint_bar(const KilnUiHint* hints, uint32_t count) {
    if ((!hints && count) || !in_frame() || !ImGui::GetCurrentContext()) return -1;
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = g.CurrentWindow;
    const w::Env e = w::env();
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    const bool placed = w::take_place(&x0, &y0, &x1, &y1);
    if (!win || win->SkipItems || !count) return -1;
    count = std::min<uint32_t>(count, kMaxHints);
    KilnUiWidgetsInput in{};
    in.size = sizeof in;
    widgets_table()->input(&in);
    HintLook looks[kMaxHints];
    float widths[kMaxHints], xs[kMaxHints];
    bool joined[kMaxHints];
    float line_h = 0;
    if (!measure_bar(e, hints, count, in, looks, widths, joined, &line_h)) return -1;
    if (!placed) {
        const ImVec2 p = win->DC.CursorPos;
        x0 = p.x, y0 = p.y, x1 = p.x + ImGui::GetContentRegionAvail().x, y1 = p.y + line_h;
    }
    // placed (the shell's footer): right-aligned in the rectangle and centred in its height, as the game's hint bar; a row
    // wider than the rectangle drops whole hints from its start (the end, Choose and Back, stays), and what still does
    // not fit is clipped to the rectangle: never drawn outside it
    const float gap = bar_gap(e), joined_gap = bar_joined_gap(e);
    // (half a pixel of slack, as the clip below: a rectangle hint_bar_size's width wide, placed at fractional pixels, keeps
    // every hint)
    const uint32_t keep = placed ? static_cast<uint32_t>(L::hint_keep_from(widths, joined, count, gap, joined_gap, x1 - x0 + 0.5f)) : 0;
    const float total = L::hint_positions(widths + keep, joined + keep, count - keep, gap, joined_gap, x0, x1, placed, xs + keep);
    const bool clip = placed && total > x1 - x0 + 0.5f;
    if (clip) ImGui::PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
    const float cy = placed ? (y0 + y1) * 0.5f : y0 + line_h * 0.5f;
    int32_t clicked = -1;
    for (uint32_t i = keep; i < count; ++i) {
        const uint32_t r = draw_hint(e, hints[i], looks[i], in, std::round(xs[i]), cy, hint_seed(hints[i], i + 1));
        if ((r & KILN_UI_W_CLICKED) && clicked < 0) clicked = static_cast<int32_t>(i);
    }
    if (clip) ImGui::PopClipRect();
    if (!placed) ImGui::ItemSize(ImVec2(total, line_h));  // at the cursor: one item the size of the row
    return clicked;
}

void KILN_CALL w_hint_bar_size(const KilnUiHint* hints, uint32_t count, float* width, float* height) {
    if (width) *width = 0;
    if (height) *height = 0;
    if (!hints || !count || !in_frame() || !ImGui::GetCurrentContext()) return;
    count = std::min<uint32_t>(count, kMaxHints);
    const w::Env e = w::env();
    KilnUiWidgetsInput in{};
    in.size = sizeof in;
    widgets_table()->input(&in);
    HintLook looks[kMaxHints];
    float widths[kMaxHints], xs[kMaxHints];
    bool joined[kMaxHints];
    float line_h = 0;
    if (!measure_bar(e, hints, count, in, looks, widths, joined, &line_h)) return;
    // the row at the cursor, as hint_bar lays it out there (placed in a rectangle this wide, it keeps every hint)
    const float total = L::hint_positions(widths, joined, count, bar_gap(e), bar_joined_gap(e), 0, 0, false, xs);
    if (width) *width = total;
    if (height) *height = line_h;
}

// One hint at the cursor, drawn as the hint bar draws it (grouping aside): for the toolkit's single hint().
uint32_t list_hint_one(const KilnUiHint& h) {
    if (!in_frame() || !ImGui::GetCurrentContext() || !str_ok(h.label) || !str_ok(h.key)) return 0;
    ImGuiWindow* win = GImGui->CurrentWindow;
    if (!win || win->SkipItems) return 0;
    const w::Env e = w::env();
    KilnUiWidgetsInput in{};
    in.size = sizeof in;
    widgets_table()->input(&in);
    const HintLook k = measure_hint(e, h, in);
    const ImVec2 p = win->DC.CursorPos;
    const uint32_t r = draw_hint(e, h, k, in, std::round(p.x), p.y + k.h * 0.5f, hint_seed(h, 0));
    ImGui::ItemSize(ImVec2(k.w, k.h));
    return r;
}

}  // namespace kui
