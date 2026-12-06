// SPDX-License-Identifier: MIT
// kiln.ui.widgets' scroll list rules (list_begin / list_end, kiln_ui_widgets.h; drawn by widgets_list.cpp): the approved
// design's "Browsing a long library" (DESIGN.md, plates 01 and 15, the mock's library.js) as plain logic, no ImGui and no
// game, so tests/list_scroll_test.cpp checks it on the build machine.
//
// - The rows are `count` rows of one height in a viewport; the scroll offset runs from 0 to content - viewport.
// - The rail shows only when the rows do not fit (more than kCutSlack to scroll); the thumb's length is the viewport over
//   the content times the rail, at least the design's 36 units (SCROLL_MIN_THUMB), and its travel maps onto the whole
//   scroll range (dragging it, and clicking the rail: the thumb's middle jumps to the pointer).
// - A cut edge (an end of the list not reached) fades over CUT_FADE units: the content's opacity is 0.09 at the edge
//   and 1 from 17 units in (style.css's mask); the fade at an end goes once that end is reached.
// - The range counter counts every row intersecting the viewport, partly visible ones included ("12-19 of 46").
// - Arrows, D-pad and left stick move the selection one row and keep it fully visible; free scrolling (wheel, right
//   stick, thumb) that carries the selection over a cut edge selects the nearest fully visible row.
// - The position is kept per list id (Positions), in UI units so a scale change keeps the same rows in view.
// Lengths are in one unit throughout (widgets_list.cpp passes screen pixels).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include "services/kiln_ui_theme.h"
#include "services/kiln_ui_widgets.h"

namespace kui::lists {

inline constexpr float kCutSlack = 1.0f;         // a scroll within this of an end is at that end (library.js: top > 1)
inline constexpr float kEps = 0.01f;             // float noise: a row cut by less than this is not cut
inline constexpr float kFadeEdgeAlpha = 0.09f;   // the content's opacity right at a cut edge (style.css --fade-top: .09)
inline constexpr float kStickRowsPerSecond = 14; // the right stick at full tilt (the wheel is ImGui's own scrolling)

struct Geometry {
    uint32_t count = 0;  // rows
    float row = 0;       // one row's height (> 0)
    float view = 0;      // the viewport's height
    float pad = 0;       // space above the first row and below the last (the mock's 2 units: a focus outline fits)
};

inline bool sane(const Geometry& g) {
    return std::isfinite(g.row) && g.row > 0 && std::isfinite(g.view) && g.view >= 0 && std::isfinite(g.pad) && g.pad >= 0;
}
inline float content(const Geometry& g) { return sane(g) ? g.row * static_cast<float>(g.count) + 2 * g.pad : 0.0f; }
// Row i's top in the content.
inline float row_top(const Geometry& g, int32_t i) { return g.pad + g.row * static_cast<float>(i); }
inline float scroll_max(const Geometry& g) { return sane(g) ? std::max(0.0f, content(g) - g.view) : 0.0f; }
inline float clamp_scroll(const Geometry& g, float s) { return std::isfinite(s) ? std::clamp(s, 0.0f, scroll_max(g)) : 0.0f; }
// Every row fits: no rail, no fades.
inline bool fits(const Geometry& g) { return scroll_max(g) <= kCutSlack; }

// ---- which rows are in view ----
struct Range {
    int32_t first = -1, last = -1;            // the rows intersecting the viewport (partly visible included); -1: none
    int32_t first_full = -1, last_full = -1;  // the fully visible rows; -1: none (a viewport shorter than a row)
};

inline Range visible(const Geometry& g, float scroll) {
    Range r;
    if (!sane(g) || g.count == 0 || g.view <= kEps) return r;
    const int32_t n = static_cast<int32_t>(std::min<uint32_t>(g.count, 0x7fffffffu));
    const double top = static_cast<double>(clamp_scroll(g, scroll)) - g.pad, bottom = top + g.view, row = g.row;
    // row i spans [i * row, (i + 1) * row): it intersects [top, bottom) when i * row < bottom and (i + 1) * row > top
    int64_t first = static_cast<int64_t>(std::floor((top + kEps) / row));
    int64_t last = static_cast<int64_t>(std::ceil((bottom - kEps) / row)) - 1;
    first = std::clamp<int64_t>(first, 0, n - 1);
    last = std::clamp<int64_t>(last, 0, n - 1);
    if (last < first) return r;
    r.first = static_cast<int32_t>(first);
    r.last = static_cast<int32_t>(last);
    // fully visible: i * row >= top and (i + 1) * row <= bottom
    const int64_t ff = std::max<int64_t>(0, static_cast<int64_t>(std::ceil((top - kEps) / row)));
    const int64_t lf = std::min<int64_t>(n - 1, static_cast<int64_t>(std::floor((bottom + kEps) / row)) - 1);
    if (ff <= lf) {
        r.first_full = static_cast<int32_t>(ff);
        r.last_full = static_cast<int32_t>(lf);
    }
    return r;
}

// The design's range counter, "12–19 of 46": the rows intersecting the viewport, 1-based, an en dash; "0 of 46" with
// none in view, "0 of 0" with no rows. English: Kiln.Ui's page formats its own in the player's language from the same
// numbers (KilnUiListState.first / last / count).
inline std::string range_text(const Range& r, uint32_t count) {
    if (count == 0 || r.first < 0 || r.last < r.first) return "0 of " + std::to_string(count);
    return std::to_string(r.first + 1) + "\xE2\x80\x93" + std::to_string(r.last + 1) + " of " + std::to_string(count);
}

// ---- the rail ----
struct Thumb {
    bool shown = false;  // false: every row fits (no rail)
    float y = 0;         // its top, from the rail's top
    float h = 0;         // its length
};

// The thumb on a rail `track` long: viewport / content of the rail, at least `min_thumb` (never longer than the rail),
// placed so its travel (track - h) maps onto the scroll range.
inline Thumb thumb(const Geometry& g, float scroll, float track, float min_thumb) {
    Thumb t;
    if (fits(g) || !(track > 0) || !std::isfinite(track)) return t;
    const float mn = std::isfinite(min_thumb) ? std::max(0.0f, min_thumb) : 0.0f;
    t.shown = true;
    t.h = std::min(track, std::max(mn, track * g.view / content(g)));
    t.y = (track - t.h) * clamp_scroll(g, scroll) / scroll_max(g);
    return t;
}

// Where the pointer holds the thumb while dragging: pressed on the thumb, where it was grabbed; pressed on the rail
// beside it, the thumb's middle (the thumb jumps under the pointer, as the mock's rail does).
inline float grab_offset(float pointer_in_track, const Thumb& t) {
    if (!t.shown) return 0;
    return (pointer_in_track >= t.y && pointer_in_track <= t.y + t.h) ? pointer_in_track - t.y : t.h * 0.5f;
}

// The scroll for the thumb's top at `thumb_top` (from the rail's top): its travel maps onto the whole range.
inline float scroll_from_thumb(const Geometry& g, float track, float thumb_h, float thumb_top) {
    const float travel = track - thumb_h;
    if (!(travel > 0) || !std::isfinite(thumb_top)) return thumb_top > 0 && std::isfinite(thumb_top) ? scroll_max(g) : 0.0f;
    return clamp_scroll(g, thumb_top / travel * scroll_max(g));
}

// ---- the fades at cut edges ----
struct Cuts {
    bool top = false;     // rows above the viewport: fade the top edge
    bool bottom = false;  // rows below: fade the bottom edge
};

inline Cuts cuts(const Geometry& g, float scroll) {
    if (fits(g)) return {};
    const float s = clamp_scroll(g, scroll);
    return {s > kCutSlack, s < scroll_max(g) - kCutSlack};
}

// The content's opacity `d` in from a cut edge: kFadeEdgeAlpha at the edge, rising linearly to 1 at `len` (CUT_FADE).
inline float fade_alpha(float d, float len) {
    if (!(len > 0) || !std::isfinite(d)) return 1.0f;
    return kFadeEdgeAlpha + (1.0f - kFadeEdgeAlpha) * std::clamp(d / len, 0.0f, 1.0f);
}

// ---- selection ----

// The selection-follow rule: after free scrolling (wheel, right stick, thumb), a selected row that is not fully visible
// gives way to the nearest fully visible one: the last when it went out at the bottom, the first when at the top. No
// selection (-1) or no fully visible row: unchanged.
inline int32_t follow(int32_t selected, const Range& r) {
    if (selected < 0 || r.first_full < 0) return selected;
    if (selected > r.last_full) return r.last_full;
    if (selected < r.first_full) return r.first_full;
    return selected;
}

// Section captions (0.2.0-dev.32.23, KilnUiListState.captions): rows the selection steps over. `rows` ascending.
struct Captions {
    const uint32_t* rows = nullptr;
    uint32_t n = 0;
};
inline bool is_caption(const Captions& c, int64_t row) {
    if (!c.rows || !c.n || row < 0 || row > 0xffffffffll) return false;
    uint32_t lo = 0, hi = c.n;  // binary search: the rows are ascending
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (c.rows[mid] < row) lo = mid + 1;
        else hi = mid;
    }
    return lo < c.n && c.rows[lo] == row;
}
// The row a selection landing on `row` takes: `row` itself unless it is a caption; else the next row that is none going
// `dir` (+1 down, -1 up), else the nearest one the other way; -1 when every row is a caption (or there are none).
inline int32_t past_captions(const Captions& c, int32_t row, int dir, uint32_t count) {
    if (row < 0 || count == 0) return row;
    const int64_t n = std::min<int64_t>(count, 0x7fffffff);
    if (row >= n) row = static_cast<int32_t>(n - 1);
    if (!is_caption(c, row)) return row;
    const int step = dir < 0 ? -1 : 1;
    for (int64_t i = row + step; i >= 0 && i < n; i += step)
        if (!is_caption(c, i)) return static_cast<int32_t>(i);
    for (int64_t i = row - step; i >= 0 && i < n; i -= step)
        if (!is_caption(c, i)) return static_cast<int32_t>(i);
    return -1;
}

// A selection made valid for `count` rows: past the end, the last row; none stays none; no rows, none.
inline int32_t clamp_selected(int32_t selected, uint32_t count) {
    if (count == 0 || selected < 0) return -1;
    return std::min<int64_t>(selected, static_cast<int64_t>(count) - 1);
}

// The scroll that shows row `i` fully with the least movement (a row taller than the viewport: its top at the top). The
// first row goes to the very top and the last to the very bottom (the padding too: no fade left at a reached end).
inline float reveal(const Geometry& g, float scroll, int32_t i) {
    float s = clamp_scroll(g, scroll);
    if (!sane(g) || i < 0 || static_cast<uint32_t>(i) >= g.count) return s;
    const float top = row_top(g, i), bottom = top + g.row;
    if (g.row > g.view || top < s) s = i == 0 ? 0.0f : top;
    else if (bottom > s + g.view) s = static_cast<uint32_t>(i) + 1 == g.count ? scroll_max(g) : bottom - g.view;
    return clamp_scroll(g, s);
}

enum class Move { none, up, down, page_up, page_down, home, end };

// The row a key moves the selection to: arrows, D-pad and left stick one row; Page Up / Page Down the fully visible rows
// less one (at least one); Home / End the ends; clamped to the list (a move past an end answers the same row: the key
// is not the list's, so focus may leave it). No selection: the first fully visible row (else the first in view).
inline int32_t moved(int32_t selected, Move m, uint32_t count, const Range& r) {
    if (count == 0 || m == Move::none) return clamp_selected(selected, count);
    const int64_t n = std::min<int64_t>(count, 0x7fffffff);  // the rows an int32 selection can name
    if (selected < 0 || selected >= n) return r.first_full >= 0 ? r.first_full : (r.first >= 0 ? r.first : 0);
    const int64_t page = r.first_full >= 0 ? std::max<int64_t>(1, r.last_full - r.first_full) : 1;
    int64_t to = selected;
    switch (m) {
        case Move::up: to = selected - 1; break;
        case Move::down: to = selected + 1; break;
        case Move::page_up: to = selected - page; break;
        case Move::page_down: to = selected + page; break;
        case Move::home: to = 0; break;
        case Move::end: to = n - 1; break;
        case Move::none: break;
    }
    return static_cast<int32_t>(std::clamp<int64_t>(to, 0, n - 1));
}

// ---- free scrolling ----

// The right stick: continuous scrolling, up to kStickRowsPerSecond rows a second at full tilt, eased (the square of the
// deflection) so a small tilt reads slowly. Up (positive) scrolls toward the first row. A long frame moves at most 0.1 s.
inline float stick_scroll(float stick_y, float dt_seconds, float row) {
    if (!std::isfinite(stick_y) || !std::isfinite(dt_seconds) || !(dt_seconds > 0) || !(row > 0) || !std::isfinite(row))
        return 0.0f;
    const float v = std::clamp(stick_y, -1.0f, 1.0f), dt = std::min(dt_seconds, 0.1f);
    return -v * std::fabs(v) * kStickRowsPerSecond * row * dt;
}

// ---- positions kept per list id ----
struct Position {
    float scroll_units = 0;      // the scroll offset, UI units
    int32_t selected = -1;       // the selection list_end left (for a list whose caller does not keep it)
    int32_t focus_row = -1;      // the row that had keyboard / pad focus at the last frame, -1 none
    uint32_t focus_id = 0;       // its ImGui id
    uint32_t count = 0;          // the row count at the last frame
    float grab = 0;              // a thumb drag: where the pointer holds the thumb (grab_offset)
    uint64_t frame = 0;          // the frame it was last used
    bool fresh = true;           // never drawn yet
};

// The lists' remembered positions: one entry per id, the least recently used dropped past `cap`.
class Positions {
public:
    explicit Positions(size_t cap = 256) : cap_(std::max<size_t>(cap, 1)) {}
    Position& use(uint32_t id, uint64_t frame) {
        auto it = map_.find(id);
        if (it == map_.end()) {
            if (map_.size() >= cap_) drop_oldest();
            it = map_.emplace(id, Position{}).first;
        }
        it->second.frame = frame;
        return it->second;
    }
    const Position* find(uint32_t id) const {
        const auto it = map_.find(id);
        return it == map_.end() ? nullptr : &it->second;
    }
    size_t size() const { return map_.size(); }
    void clear() { map_.clear(); }

private:
    void drop_oldest() {
        auto oldest = map_.begin();
        for (auto it = map_.begin(); it != map_.end(); ++it)
            if (it->second.frame < oldest->second.frame) oldest = it;
        if (oldest != map_.end()) map_.erase(oldest);
    }
    size_t cap_;
    std::unordered_map<uint32_t, Position> map_;
};

// ---- the other B2 widgets' small rules ----

// A meter's fill: the fraction made safe (not finite: empty), 0..1.
inline float meter_fill(float fraction) { return std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f; }

// item_slot_look's corner: the factor (0..1] its words' size is multiplied by so words measured w x h fit a room
// room_w x room_h (1: they fit as they are, at the player's text scale); 0 when no words fit (an empty or broken room).
// A count cut at the slot's edge would read as another number, so the words get smaller instead.
inline float corner_fit(float w, float h, float room_w, float room_h) {
    if (!std::isfinite(w) || !std::isfinite(h) || !std::isfinite(room_w) || !std::isfinite(room_h)) return 0.0f;
    if (!(room_w > 0) || !(room_h > 0)) return 0.0f;
    float k = 1.0f;
    if (w > room_w) k = std::min(k, room_w / w);
    if (h > room_h) k = std::min(k, room_h / h);
    return k;
}

// hint_bar's layout: hint i starts at x[i]. Hints are `gap` apart (the design's 26 units), except that a hint with no
// words (joined[i]) belongs to the hint after it: `joined_gap` (3 units) between them, so (Previous, "") + (Next,
// "Sections") reads as one hint, [LB][RB] Sections / [Q][E] Sections (plates 01 and 12). In a placed rectangle
// (right_align) the row ends at `x1`, as the game's own hint bar; at the cursor it starts at `x0`. joined may be null.
// Answers the row's width.
inline float hint_positions(const float* widths, const bool* joined, size_t n, float gap, float joined_gap, float x0, float x1,
                            bool right_align, float* x) {
    auto after = [&](size_t i) { return joined && joined[i] ? joined_gap : gap; };
    float total = 0;
    for (size_t i = 0; i < n; ++i) total += std::max(0.0f, widths[i]) + (i ? after(i - 1) : 0.0f);
    float at = right_align ? x1 - total : x0;
    for (size_t i = 0; i < n; ++i) {
        x[i] = at;
        at += std::max(0.0f, widths[i]) + after(i);
    }
    return total;
}

// A placed hint bar whose row is wider than its rectangle (`room`): the first hint it keeps. The row is right-aligned (the
// end, Choose and Back, matters most), so whole groups (a word-less hint and the hint it joins) go from the start until the
// rest fits; the last group always stays (the caller clips it when it alone is too wide). Lay the rest out with
// hint_positions(widths + k, joined + k, n - k, ...). 0: everything fits (or no hints).
inline size_t hint_keep_from(const float* widths, const bool* joined, size_t n, float gap, float joined_gap, float room) {
    auto after = [&](size_t i) { return joined && joined[i] ? joined_gap : gap; };
    size_t keep = n;
    float total = 0;
    while (keep > 0) {
        size_t start = keep - 1;  // the group that ends at keep - 1
        while (start > 0 && joined && joined[start - 1]) --start;
        float with = total;
        for (size_t k = start; k < keep; ++k) with += std::max(0.0f, widths[k]) + (k + 1 < keep ? after(k) : 0.0f);
        if (keep < n) with += after(keep - 1);  // the gap to the kept row
        if (keep < n && !(with <= room)) break;
        total = with;
        keep = start;
    }
    return keep;
}

// ---- the hint bar's pad glyphs (kiln.ui.theme pad_glyph: the game's own button pictures) ----

// The game's button picture a hint action shows (KILN_UI_PAD_*), -1 for none: the face buttons by position, the shoulders
// for the sections, Move the d-pad, Scroll the plain right stick (plate 12).
inline int32_t hint_pad_button(uint32_t action) {
    switch (action) {
        case KILN_UI_HINT_CONFIRM: return KILN_UI_PAD_FACE_BOTTOM;
        case KILN_UI_HINT_BACK: return KILN_UI_PAD_FACE_RIGHT;
        case KILN_UI_HINT_ALT: return KILN_UI_PAD_FACE_LEFT;
        case KILN_UI_HINT_SEARCH: return KILN_UI_PAD_FACE_TOP;
        case KILN_UI_HINT_PREV: return KILN_UI_PAD_SHOULDER_LEFT;
        case KILN_UI_HINT_NEXT: return KILN_UI_PAD_SHOULDER_RIGHT;
        case KILN_UI_HINT_LT: return KILN_UI_PAD_TRIGGER_LEFT;
        case KILN_UI_HINT_RT: return KILN_UI_PAD_TRIGGER_RIGHT;
        case KILN_UI_HINT_MOVE: return KILN_UI_PAD_DPAD;
        case KILN_UI_HINT_SCROLL: return KILN_UI_PAD_RIGHT_STICK;
        case KILN_UI_HINT_MENU: return KILN_UI_PAD_MENU;
        case KILN_UI_HINT_VIEW: return KILN_UI_PAD_VIEW;
        default: return -1;
    }
}
// The family the hints ask pad_glyph for: the one drawn now (kiln.ui keeps it with the player's setting and the device).
inline constexpr uint32_t kHintPadFamily = KILN_UI_PAD_CURRENT;

// ---- the hint bar's key caps ----

// An arrow key's legend: the game's font has no arrow glyphs, so a cap whose legend is one arrow draws the game's
// triangle mask turned that way instead of the text.
enum class Arrow { none, up, down, left, right };
inline Arrow arrow_of(std::string_view part) {
    if (part == "\xE2\x86\x91") return Arrow::up;     // U+2191
    if (part == "\xE2\x86\x93") return Arrow::down;   // U+2193
    if (part == "\xE2\x86\x90") return Arrow::left;   // U+2190
    if (part == "\xE2\x86\x92") return Arrow::right;  // U+2192
    return Arrow::none;
}

// A keyboard legend split into its caps at "+": "Ctrl+F" is [Ctrl][F], "↑+↓" is [↑][↓]. A "+" with nothing before it
// in its part, or at the very end, is the key itself ("+", "Ctrl++" is [Ctrl][+]); spaces around a part are dropped and
// empty parts skipped. Answers the number of caps (at most `cap`).
inline size_t split_legend(std::string_view legend, std::string_view* parts, size_t cap) {
    size_t n = 0, start = 0;
    auto push = [&](size_t a, size_t b) {
        while (a < b && legend[a] == ' ') ++a;
        while (b > a && legend[b - 1] == ' ') --b;
        if (b > a && n < cap) parts[n++] = legend.substr(a, b - a);
    };
    for (size_t i = 0; i < legend.size(); ++i) {
        if (legend[i] != '+') continue;
        bool before = false;
        for (size_t k = start; k < i; ++k) before = before || legend[k] != ' ';
        if (!before || i + 1 >= legend.size()) continue;  // a "+" that is the key
        push(start, i);
        start = i + 1;
    }
    push(start, legend.size());
    return n;
}

// The texture corners (u, v pairs for the quad's top-left, top-right, bottom-right, bottom-left) that turn a mask
// drawn pointing up (the game's primitives.triangle) to point `a`.
inline void arrow_uvs(Arrow a, float uv[8]) {
    static constexpr float kUp[8] = {0, 0, 1, 0, 1, 1, 0, 1};
    static constexpr float kDown[8] = {1, 1, 0, 1, 0, 0, 1, 0};
    static constexpr float kRight[8] = {0, 1, 0, 0, 1, 0, 1, 1};
    static constexpr float kLeft[8] = {1, 0, 1, 1, 0, 1, 0, 0};
    const float* s = a == Arrow::down ? kDown : a == Arrow::right ? kRight : a == Arrow::left ? kLeft : kUp;
    for (int i = 0; i < 8; ++i) uv[i] = s[i];
}

}  // namespace kui::lists
