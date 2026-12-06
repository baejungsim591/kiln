// SPDX-License-Identifier: MIT
// kiln.ui.widgets' scroll list rules (list_scroll.h), no ImGui and no game: the rows in view and the range counter
// ("12–19 of 46", plates 01 and 15), the rail (hidden when the rows fit, thumb length and its 36-unit minimum, position,
// the drag's inverse, a press on the rail), the cut fades, the selection-follow rule, revealing a row, key steps, the
// right stick, positions kept per id, and the meter and hint bar's small rules.
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

#include "../list_scroll.h"

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                   \
        }                                                               \
    } while (0)

static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

namespace L = kui::lists;

// The library of plates 01 and 15: 46 mods, 82-unit rows, a viewport of 513 units (the list window between the state
// tabs and the list foot at 1920x1080, 3 units of padding off).
static const L::Geometry kLibrary{46, 82, 513};

static void geometry() {
    CHECK(near(L::content(kLibrary), 46 * 82));
    CHECK(near(L::scroll_max(kLibrary), 46 * 82 - 513));
    CHECK(L::clamp_scroll(kLibrary, -5) == 0 && near(L::clamp_scroll(kLibrary, 1e9f), L::scroll_max(kLibrary)));
    CHECK(L::clamp_scroll(kLibrary, NAN) == 0 && L::clamp_scroll(kLibrary, INFINITY) == 0);
    CHECK(!L::fits(kLibrary));
    // a short list fits: no rail, nothing to scroll; within the 1-unit slack counts as fitting (library.js: max <= 1)
    CHECK(L::fits({5, 82, 513}) && L::scroll_max({5, 82, 513}) == 0);
    CHECK(L::fits({1, 82, 81.5f}) && !L::fits({1, 82, 80}));
    // nonsense geometry is empty, never a crash or a NaN
    CHECK(L::content({3, 0, 100}) == 0 && L::content({3, NAN, 100}) == 0 && L::scroll_max({3, 82, NAN}) == 0);
    CHECK(L::content({3, -1, 100}) == 0 && L::fits({3, -1, 100}));
}

static void range() {
    // plate 01: the top of the list: rows 1-7 intersect (the seventh, Trail Rations, cut at the bottom), 1-6 fully
    L::Range r = L::visible(kLibrary, 0);
    CHECK(r.first == 0 && r.last == 6 && r.first_full == 0 && r.last_full == 5);
    CHECK(L::range_text(r, 46) == "1\xE2\x80\x93" "7 of 46");
    // plate 15: scrolled so 5 units of row 12 show above Quiet Embers (row 13): "12–19 of 46", rows 13-18 fully
    r = L::visible(kLibrary, 979);
    CHECK(r.first == 11 && r.last == 18 && r.first_full == 12 && r.last_full == 17);
    CHECK(L::range_text(r, 46) == "12\xE2\x80\x93" "19 of 46");
    // every scroll that gives "12-19" is between 963 and 984 (exclusive), and nowhere else
    for (float s = 900; s < 1060; s += 0.5f) {
        const L::Range q = L::visible(kLibrary, s);
        const bool twelve = q.first == 11 && q.last == 18;
        CHECK(twelve == (s > 963 + 0.01f && s < 984 - 0.01f));
    }
    // a row exactly at the edge is in view, the one before it is not (no row with zero pixels showing)
    r = L::visible(kLibrary, 82 * 3);
    CHECK(r.first == 3 && r.first_full == 3);
    r = L::visible({10, 50, 200}, 0);  // exactly four rows: no fifth with no pixels
    CHECK(r.first == 0 && r.last == 3 && r.first_full == 0 && r.last_full == 3);
    // float noise on a boundary does not count a row with no pixels
    r = L::visible({10, 50, 200}, 50.004f);
    CHECK(r.first == 1 && r.last == 4 && r.first_full == 1 && r.last_full == 4);
    // the bottom: the last row's bottom at the viewport's bottom
    r = L::visible(kLibrary, L::scroll_max(kLibrary));
    CHECK(r.last == 45 && r.last_full == 45 && r.first == 39 && r.first_full == 40);
    CHECK(L::range_text(r, 46) == "40\xE2\x80\x93" "46 of 46");
    // a viewport shorter than a row: one or two rows in view, none fully
    r = L::visible({46, 82, 60}, 41);
    CHECK(r.first == 0 && r.last == 1 && r.first_full == -1 && r.last_full == -1);
    // a short list: every row, fully
    r = L::visible({3, 82, 513}, 50);
    CHECK(r.first == 0 && r.last == 2 && r.first_full == 0 && r.last_full == 2);
    // nothing: no rows, no viewport
    r = L::visible({0, 82, 513}, 0);
    CHECK(r.first == -1 && r.last == -1 && r.first_full == -1);
    CHECK(L::range_text(r, 0) == "0 of 0");
    r = L::visible({46, 82, 0}, 0);
    CHECK(r.first == -1 && L::range_text(r, 46) == "0 of 46");
    // one row in view reads "a–a"
    CHECK(L::range_text(L::visible({46, 82, 82}, 82 * 4), 46) == "5\xE2\x80\x93" "5 of 46");
}

static void rail() {
    const float track = 507, min_thumb = 36;  // the rail: the list window less its 3-unit margins
    // no rail when every row fits
    CHECK(!L::thumb({5, 82, 513}, 0, track, min_thumb).shown);
    CHECK(!L::thumb(kLibrary, 0, 0, min_thumb).shown);
    // length: viewport over content times the rail (507 * 513 / 3772 = 68.95), at the top at scroll 0, at the bottom at max
    L::Thumb t = L::thumb(kLibrary, 0, track, min_thumb);
    CHECK(t.shown && near(t.h, track * 513 / (46 * 82.0f)) && t.y == 0);
    t = L::thumb(kLibrary, L::scroll_max(kLibrary), track, min_thumb);
    CHECK(near(t.y + t.h, track));
    // halfway down the range is halfway along the travel
    t = L::thumb(kLibrary, L::scroll_max(kLibrary) * 0.5f, track, min_thumb);
    CHECK(near(t.y, (track - t.h) * 0.5f));
    // the 36-unit minimum for a very long list, and never longer than the rail
    t = L::thumb({4000, 82, 513}, 0, track, min_thumb);
    CHECK(near(t.h, 36));
    t = L::thumb({4000, 82, 513}, 1e9f, track, min_thumb);
    CHECK(near(t.y, track - 36));
    t = L::thumb({7, 82, 513}, 0, 20, min_thumb);
    CHECK(t.shown && near(t.h, 20) && t.y == 0);
    // dragging maps the travel onto the whole range: the inverse of thumb()
    t = L::thumb(kLibrary, 979, track, min_thumb);
    CHECK(near(L::scroll_from_thumb(kLibrary, track, t.h, t.y), 979, 0.05f));
    CHECK(L::scroll_from_thumb(kLibrary, track, t.h, -40) == 0);
    CHECK(near(L::scroll_from_thumb(kLibrary, track, t.h, track), L::scroll_max(kLibrary)));
    CHECK(L::scroll_from_thumb(kLibrary, track, t.h, NAN) == 0);
    // a thumb as long as the rail (no travel): top or bottom only
    CHECK(L::scroll_from_thumb(kLibrary, 20, 20, 0) == 0 && near(L::scroll_from_thumb(kLibrary, 20, 20, 5), L::scroll_max(kLibrary)));
    // the grab: on the thumb where it was pressed, on the rail its middle (the thumb jumps under the pointer)
    t = L::thumb(kLibrary, 0, track, min_thumb);
    CHECK(near(L::grab_offset(10, t), 10));
    CHECK(near(L::grab_offset(300, t), t.h * 0.5f));
    // a press on the rail at y: the thumb's middle goes to y
    const float y = 300, s = L::scroll_from_thumb(kLibrary, track, t.h, y - L::grab_offset(y, t));
    const L::Thumb after = L::thumb(kLibrary, s, track, min_thumb);
    CHECK(near(after.y + after.h * 0.5f, y, 0.05f));
}

static void fades() {
    // the top of the list: a fade at the bottom only; the end: at the top only; in between: both
    L::Cuts c = L::cuts(kLibrary, 0);
    CHECK(!c.top && c.bottom);
    c = L::cuts(kLibrary, L::scroll_max(kLibrary));
    CHECK(c.top && !c.bottom);
    c = L::cuts(kLibrary, 979);
    CHECK(c.top && c.bottom);
    // within a unit of an end counts as the end (library.js: top > 1, top < max - 1)
    CHECK(!L::cuts(kLibrary, 0.9f).top && L::cuts(kLibrary, 1.1f).top);
    CHECK(!L::cuts(kLibrary, L::scroll_max(kLibrary) - 0.9f).bottom);
    // rows that fit: no fades
    c = L::cuts({5, 82, 513}, 0);
    CHECK(!c.top && !c.bottom);
    // the mask: 0.09 at the edge, 1 from 17 units in, linear between
    CHECK(near(L::fade_alpha(0, 17), 0.09f) && near(L::fade_alpha(17, 17), 1) && near(L::fade_alpha(40, 17), 1));
    CHECK(near(L::fade_alpha(8.5f, 17), 0.545f));
    CHECK(near(L::fade_alpha(-3, 17), 0.09f) && L::fade_alpha(5, 0) == 1 && L::fade_alpha(NAN, 17) == 1);
}

static void selection() {
    // plate 15: Lantern Keeper (row 15, index 14) fully visible at scroll 979: it stays selected
    L::Range r = L::visible(kLibrary, 979);
    CHECK(L::follow(14, r) == 14);
    // the wheel carries it over the top cut: the first fully visible row
    r = L::visible(kLibrary, 979 + 3 * 82);
    CHECK(L::follow(14, r) == r.first_full && r.first_full == 15);
    // ... over the bottom cut: the last fully visible row
    r = L::visible(kLibrary, 0);
    CHECK(L::follow(14, r) == 5);
    // partly visible at a cut counts as out (the selection is kept fully visible)
    r = L::visible(kLibrary, 979);
    CHECK(L::follow(11, r) == 12 && L::follow(18, r) == 17);
    // no selection stays none; no fully visible row leaves it alone
    CHECK(L::follow(-1, r) == -1);
    CHECK(L::follow(3, L::visible({46, 82, 60}, 41)) == 3);
    // a selection past a shrunk list's end: its last row; none in an empty list
    CHECK(L::clamp_selected(50, 46) == 45 && L::clamp_selected(3, 0) == -1 && L::clamp_selected(-1, 46) == -1);

    // reveal: the least movement that shows the row fully
    CHECK(near(L::reveal(kLibrary, 979, 14), 979));  // already fully visible: unchanged
    CHECK(near(L::reveal(kLibrary, 979, 11), 11 * 82));  // partly cut at the top: its top at the top
    CHECK(near(L::reveal(kLibrary, 979, 18), 19 * 82 - 513));  // cut at the bottom: its bottom at the bottom
    CHECK(near(L::reveal(kLibrary, 0, 45), L::scroll_max(kLibrary)));
    CHECK(near(L::reveal(kLibrary, 979, -1), 979) && near(L::reveal(kLibrary, 979, 46), 979));
    CHECK(near(L::reveal({46, 82, 60}, 0, 3), 3 * 82));  // a row taller than the viewport: its top
    {
        const L::Range after = L::visible(kLibrary, L::reveal(kLibrary, 979, 18));
        CHECK(after.last_full == 18);
    }

    // keys: arrows one row, pages the fully visible rows less one, Home / End, clamped
    r = L::visible(kLibrary, 979);  // 6 fully visible rows: a page is 5
    CHECK(L::moved(14, L::Move::down, 46, r) == 15 && L::moved(14, L::Move::up, 46, r) == 13);
    CHECK(L::moved(14, L::Move::page_down, 46, r) == 19 && L::moved(14, L::Move::page_up, 46, r) == 9);
    CHECK(L::moved(14, L::Move::home, 46, r) == 0 && L::moved(14, L::Move::end, 46, r) == 45);
    CHECK(L::moved(45, L::Move::down, 46, r) == 45 && L::moved(0, L::Move::up, 46, r) == 0);  // the key is not the list's
    CHECK(L::moved(43, L::Move::page_down, 46, r) == 45);
    CHECK(L::moved(-1, L::Move::down, 46, r) == 12);  // nothing selected: the first fully visible row
    CHECK(L::moved(-1, L::Move::down, 46, L::visible({46, 82, 60}, 41)) == 0);
    CHECK(L::moved(3, L::Move::down, 0, r) == -1);
    CHECK(L::moved(3, L::Move::page_down, 46, L::visible({46, 82, 60}, 41)) == 4);  // a page is at least one row
    CHECK(L::moved(14, L::Move::none, 46, r) == 14 && L::moved(60, L::Move::none, 46, r) == 45);
    // a count past int32's range: End and Page Down land on a row an int32 can name (visible()'s 0x7fffffff rows),
    // never a negative one
    CHECK(L::moved(5, L::Move::end, 0xffffffffu, r) == 0x7ffffffe);
    CHECK(L::moved(0x7ffffffc, L::Move::page_down, 0xffffffffu, r) == 0x7ffffffe);
    CHECK(L::moved(0x7ffffffd, L::Move::down, 0x80000000u, r) == 0x7ffffffe && L::moved(0x7ffffffe, L::Move::down, 0x80000000u, r) == 0x7ffffffe);
    // a step down from the last fully visible row reveals the next by scrolling one row's overhang
    {
        const int32_t to = L::moved(17, L::Move::down, 46, r);
        const float s = L::reveal(kLibrary, 979, to);
        const L::Range after = L::visible(kLibrary, s);
        CHECK(to == 18 && after.last_full == 18 && L::follow(to, after) == to);
    }
}

// The list widget pads its content by 2 units above the first row and below the last (the mock's #modrows padding), so
// a focused row's outline fits at the ends.
static void padded() {
    const L::Geometry g{46, 82, 513, 2};
    CHECK(near(L::content(g), 46 * 82 + 4) && near(L::scroll_max(g), 46 * 82 + 4 - 513));
    CHECK(near(L::row_top(g, 0), 2) && near(L::row_top(g, 14), 2 + 14 * 82));
    L::Range r = L::visible(g, 0);
    CHECK(r.first == 0 && r.last == 6 && r.first_full == 0 && r.last_full == 5);
    // a row just below the top padding is fully visible; scrolled by the padding, row 0 sits at the top
    r = L::visible(g, 2);
    CHECK(r.first == 0 && r.first_full == 0);
    r = L::visible(g, 3);
    CHECK(r.first == 0 && r.first_full == 1);
    // the end: the last row and the padding under it
    r = L::visible(g, L::scroll_max(g));
    CHECK(r.last == 45 && r.last_full == 45);
    CHECK(!L::cuts(g, L::scroll_max(g)).bottom && L::cuts(g, L::scroll_max(g)).top);
    // revealing the first row goes to the very top, the last to the very bottom (no fade left at a reached end)
    CHECK(L::reveal(g, 500, 0) == 0 && near(L::reveal(g, 0, 45), L::scroll_max(g)));
    CHECK(!L::cuts(g, L::reveal(g, 500, 0)).top);
    // the middle: a row revealed upward has its top at the viewport's top
    CHECK(near(L::reveal(g, 2000, 14), L::row_top(g, 14)));
    CHECK(near(L::reveal(g, 0, 10), L::row_top(g, 10) + 82 - 513));
    CHECK(L::visible(g, L::reveal(g, 0, 10)).last_full == 10);
    // nonsense padding is no geometry
    CHECK(L::content({46, 82, 513, -1}) == 0 && L::content({46, 82, 513, NAN}) == 0);
}

static void stick() {
    // full tilt up: toward the first row at 14 rows a second; a small tilt is slower than linear; the dead centre none
    CHECK(near(L::stick_scroll(1, 1.0f / 60, 82), -14 * 82 / 60.0f, 0.01f));
    CHECK(near(L::stick_scroll(-1, 1.0f / 60, 82), 14 * 82 / 60.0f, 0.01f));
    CHECK(std::fabs(L::stick_scroll(0.3f, 1.0f / 60, 82)) < 0.3f * std::fabs(L::stick_scroll(1, 1.0f / 60, 82)));
    CHECK(L::stick_scroll(0, 1.0f / 60, 82) == 0);
    // a long frame moves at most 0.1 s worth; nonsense moves nothing
    CHECK(near(L::stick_scroll(-1, 5, 82), 14 * 82 * 0.1f, 0.01f));
    CHECK(L::stick_scroll(NAN, 0.016f, 82) == 0 && L::stick_scroll(1, -1, 82) == 0 && L::stick_scroll(1, 0.016f, 0) == 0);
    CHECK(near(L::stick_scroll(3, 0.1f, 82), L::stick_scroll(1, 0.1f, 82)));
}

static void positions() {
    L::Positions p(3);
    L::Position& a = p.use(1, 10);
    CHECK(a.fresh && a.scroll_units == 0 && a.selected == -1);
    a.scroll_units = 979;
    a.fresh = false;
    p.use(2, 11);
    p.use(3, 12);
    // a return from another section: the same id finds its position
    CHECK(p.find(1) && p.find(1)->scroll_units == 979 && !p.find(1)->fresh);
    p.use(1, 13);  // used again: 2 is now the oldest
    p.use(4, 14);  // past the cap: the least recently used goes
    CHECK(p.size() == 3 && p.find(2) == nullptr && p.find(1) && p.find(3) && p.find(4));
    CHECK(p.find(4)->fresh);
    p.clear();
    CHECK(p.size() == 0 && p.find(1) == nullptr);
    L::Positions zero(0);  // a cap of 0 still keeps one
    zero.use(9, 1);
    CHECK(zero.size() == 1);
}

static void others() {
    CHECK(L::meter_fill(0.5f) == 0.5f && L::meter_fill(-1) == 0 && L::meter_fill(7) == 1 && L::meter_fill(NAN) == 0);
    // item_slot_look's corner count: as it is while it fits, smaller (never cut: "12.4k" cut reads "2.4k") when the
    // player's text scale makes it wider or taller than the slot holds, nothing in a room with no space
    CHECK(L::corner_fit(38, 20, 40, 46) == 1);
    CHECK(near(L::corner_fit(80, 20, 40, 46), 0.5f));       // too wide: half the size
    CHECK(near(L::corner_fit(30, 60, 40, 45), 0.75f));      // too tall
    CHECK(near(L::corner_fit(80, 92, 40, 46), 0.5f));       // both: the tighter of the two
    CHECK(L::corner_fit(10, 10, 0, 46) == 0 && L::corner_fit(10, 10, 40, -3) == 0 && L::corner_fit(NAN, 10, 40, 46) == 0 &&
          L::corner_fit(10, 10, INFINITY, 46) == 0);
    CHECK(L::corner_fit(0, 0, 40, 46) == 1);
    // hint bar: 26 apart, from the cursor or ending at the rectangle's right edge (the shell's footer)
    const float w[3] = {100, 60, 80};
    float x[3];
    float total = L::hint_positions(w, nullptr, 3, 26, 3, 10, 1000, false, x);
    CHECK(near(total, 292) && x[0] == 10 && x[1] == 136 && x[2] == 222);
    total = L::hint_positions(w, nullptr, 3, 26, 3, 10, 1000, true, x);
    CHECK(near(x[2] + w[2], 1000) && near(x[0], 708));
    const float neg[2] = {-5, 40};
    L::hint_positions(neg, nullptr, 2, 26, 3, 0, 100, false, x);
    CHECK(x[0] == 0 && x[1] == 26);
    CHECK(L::hint_positions(w, nullptr, 0, 26, 3, 0, 100, true, x) == 0);
    // grouped: a hint without words joins the next, 3 apart ([Q][E] Sections), the rest 26 apart, right-aligned
    const bool joined[3] = {true, false, false};
    total = L::hint_positions(w, joined, 3, 26, 3, 0, 1000, true, x);
    CHECK(near(total, 100 + 3 + 60 + 26 + 80) && near(x[1] - (x[0] + w[0]), 3) && near(x[2] - (x[1] + w[1]), 26));
    CHECK(near(x[2] + w[2], 1000));
    const bool last_joined[3] = {false, false, true};  // nothing after it: the row's width has no gap at the end
    CHECK(near(L::hint_positions(w, last_joined, 3, 26, 3, 0, 1000, false, x), 292));

    // a placed bar narrower than its row keeps the end of the row (Choose, Back) and drops whole hints from the start
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, 1000) == 0);  // 292 fits
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, 292) == 0);
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, 291) == 1);  // 60 + 26 + 80 = 166 fits
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, 166) == 1 && L::hint_keep_from(w, nullptr, 3, 26, 3, 165) == 2);
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, 10) == 2);   // the last hint stays even when it alone is too wide
    CHECK(L::hint_keep_from(w, nullptr, 3, 26, 3, NAN) == 2 && L::hint_keep_from(w, nullptr, 0, 26, 3, 10) == 0);
    // a joined pair ([Q][E] Sections) goes or stays as one: 100 + 3 + 60 = 163 with the 80 after it at 26
    const bool pair[3] = {true, false, false};
    CHECK(L::hint_keep_from(w, pair, 3, 26, 3, 269) == 0 && L::hint_keep_from(w, pair, 3, 26, 3, 268) == 2);
    const float w4[4] = {50, 40, 30, 20};
    const bool tail_pair[4] = {false, false, true, false};  // [50] [40] [30][20]: the last group is the pair
    CHECK(L::hint_keep_from(w4, tail_pair, 4, 26, 3, 10) == 2);  // never half a group, even when it alone is too wide
    CHECK(L::hint_keep_from(w4, tail_pair, 4, 26, 3, 53 + 26 + 40) == 1);
    // what is kept fits: laid out from there, it ends at the rectangle's right edge and starts inside it
    {
        const size_t k = L::hint_keep_from(w4, tail_pair, 4, 26, 3, 130);
        float xs[4];
        const float t = L::hint_positions(w4 + k, tail_pair + k, 4 - k, 26, 3, 100, 230, true, xs + k);
        CHECK(k == 1 && t <= 130 && xs[k] >= 100 && near(xs[3] + w4[3], 230));
    }
}

static void legends() {
    std::string_view p[8];
    // "+" splits a legend into caps
    size_t n = L::split_legend("Ctrl+F", p, 8);
    CHECK(n == 2 && p[0] == "Ctrl" && p[1] == "F");
    n = L::split_legend("\xE2\x86\x91+\xE2\x86\x93", p, 8);
    CHECK(n == 2 && L::arrow_of(p[0]) == L::Arrow::up && L::arrow_of(p[1]) == L::Arrow::down);
    n = L::split_legend("Ctrl+Shift+Tab", p, 8);
    CHECK(n == 3 && p[2] == "Tab");
    // the "+" key itself, alone or after a modifier; spaces around parts dropped
    n = L::split_legend("+", p, 8);
    CHECK(n == 1 && p[0] == "+");
    n = L::split_legend("Ctrl++", p, 8);
    CHECK(n == 2 && p[0] == "Ctrl" && p[1] == "+");
    n = L::split_legend(" Ctrl + F ", p, 8);
    CHECK(n == 2 && p[0] == "Ctrl" && p[1] == "F");
    CHECK(L::split_legend("", p, 8) == 0 && L::split_legend("Esc", p, 8) == 1 && p[0] == "Esc");
    CHECK(L::split_legend("A+B+C", p, 2) == 2);  // at most `cap`
    // arrows: the four, nothing else (the game's font has none of them: the caps draw a turned triangle)
    CHECK(L::arrow_of("\xE2\x86\x90") == L::Arrow::left && L::arrow_of("\xE2\x86\x92") == L::Arrow::right);
    CHECK(L::arrow_of("Up") == L::Arrow::none && L::arrow_of("\xE2\x86\x91\xE2\x86\x93") == L::Arrow::none);
    // the triangle's corners: pointing up as drawn; turned, its apex (texture top, v = 0) is at the arrow's side
    float uv[8];
    L::arrow_uvs(L::Arrow::up, uv);
    CHECK(uv[1] == 0 && uv[3] == 0 && uv[5] == 1 && uv[7] == 1);  // top-left and top-right corners at the apex edge
    L::arrow_uvs(L::Arrow::down, uv);
    CHECK(uv[5] == 0 && uv[7] == 0 && uv[1] == 1 && uv[3] == 1);  // bottom corners at the apex edge
    L::arrow_uvs(L::Arrow::right, uv);
    CHECK(uv[3] == 0 && uv[5] == 0 && uv[1] == 1 && uv[7] == 1);  // right corners at the apex edge
    L::arrow_uvs(L::Arrow::left, uv);
    CHECK(uv[1] == 0 && uv[7] == 0 && uv[3] == 1 && uv[5] == 1);  // left corners at the apex edge
}

// The hint bar's pad glyphs are the game's pictures by button (kiln.ui.theme pad_glyph, the current family), mapped from
// the hint actions as kiln_ui_theme.h documents.
static void pad_glyphs() {
    CHECK(L::hint_pad_button(KILN_UI_HINT_CONFIRM) == KILN_UI_PAD_FACE_BOTTOM && L::hint_pad_button(KILN_UI_HINT_BACK) == KILN_UI_PAD_FACE_RIGHT);
    CHECK(L::hint_pad_button(KILN_UI_HINT_ALT) == KILN_UI_PAD_FACE_LEFT && L::hint_pad_button(KILN_UI_HINT_SEARCH) == KILN_UI_PAD_FACE_TOP);
    CHECK(L::hint_pad_button(KILN_UI_HINT_PREV) == KILN_UI_PAD_SHOULDER_LEFT && L::hint_pad_button(KILN_UI_HINT_NEXT) == KILN_UI_PAD_SHOULDER_RIGHT);
    CHECK(L::hint_pad_button(KILN_UI_HINT_LT) == KILN_UI_PAD_TRIGGER_LEFT && L::hint_pad_button(KILN_UI_HINT_RT) == KILN_UI_PAD_TRIGGER_RIGHT);
    CHECK(L::hint_pad_button(KILN_UI_HINT_MOVE) == KILN_UI_PAD_DPAD && L::hint_pad_button(KILN_UI_HINT_SCROLL) == KILN_UI_PAD_RIGHT_STICK);  // plate 12: the plain stick
    CHECK(L::hint_pad_button(KILN_UI_HINT_MENU) == KILN_UI_PAD_MENU && L::hint_pad_button(KILN_UI_HINT_VIEW) == KILN_UI_PAD_VIEW);
    // every action has a picture, nothing past them does
    for (uint32_t a = 0; a < KILN_UI_HINT_COUNT; ++a)
        CHECK(L::hint_pad_button(a) >= 0 && L::hint_pad_button(a) < KILN_UI_PAD_BUTTON_COUNT);
    CHECK(L::hint_pad_button(KILN_UI_HINT_COUNT) == -1 && L::hint_pad_button(0xffffffffu) == -1);
    // the hints ask for the family drawn now (pad_glyph resolves it); the two headers' family numbers agree
    constexpr auto u = [](auto v) { return static_cast<uint32_t>(v); };
    static_assert(u(KILN_UI_PAD_CURRENT) == u(KILN_UI_PAD_GLYPHS_AUTO) && u(KILN_UI_PAD_XBOX) == u(KILN_UI_PAD_GLYPHS_XBOX) &&
                  u(KILN_UI_PAD_PLAYSTATION) == u(KILN_UI_PAD_GLYPHS_PLAYSTATION) && u(KILN_UI_PAD_SWITCH) == u(KILN_UI_PAD_GLYPHS_SWITCH));
    CHECK(L::kHintPadFamily == KILN_UI_PAD_CURRENT);
}

// section captions (0.2.0-dev.32.24): rows 0, 4 and 9 of 10 are captions; the selection steps over them
static void captions() {
    const uint32_t rows[] = {0, 4, 9};
    const L::Captions c{rows, 3};
    CHECK(L::is_caption(c, 0) && L::is_caption(c, 4) && L::is_caption(c, 9));
    CHECK(!L::is_caption(c, 1) && !L::is_caption(c, 8) && !L::is_caption(c, -1) && !L::is_caption(c, 10));
    CHECK(!L::is_caption(L::Captions{}, 0) && !L::is_caption(L::Captions{nullptr, 3}, 0));
    CHECK(L::past_captions(c, 3, 1, 10) == 3);   // not a caption: kept
    CHECK(L::past_captions(c, 4, 1, 10) == 5);   // down over a caption
    CHECK(L::past_captions(c, 4, -1, 10) == 3);  // up over it
    CHECK(L::past_captions(c, 0, -1, 10) == 1);  // up at the top: the nearest row the other way
    CHECK(L::past_captions(c, 9, 1, 10) == 8);   // down at the end: back
    CHECK(L::past_captions(c, 12, 1, 10) == 8);  // past the end: the last row that is no caption
    CHECK(L::past_captions(c, -1, 1, 10) == -1 && L::past_captions(c, 3, 1, 0) == 3);
    const uint32_t all[] = {0, 1, 2};
    CHECK(L::past_captions(L::Captions{all, 3}, 1, 1, 3) == -1);  // only captions: nothing to select
    // with the list's moves: Down from 3 lands on the caption 4, then on 5; Home from 6 lands on 1, End on 8
    const L::Range r = L::visible(kLibrary, 0);
    CHECK(L::past_captions(c, L::moved(3, L::Move::down, 10, r), 1, 10) == 5);
    CHECK(L::past_captions(c, L::moved(6, L::Move::home, 10, r), -1, 10) == 1);
    CHECK(L::past_captions(c, L::moved(6, L::Move::end, 10, r), 1, 10) == 8);
    // the ABI: the captions in what was reserved, the struct's size unchanged
    CHECK(sizeof(KilnUiListState) == 72 && offsetof(KilnUiListState, captions) == 48 && offsetof(KilnUiListState, caption_count) == 56);
    CHECK(KILN_UI_ROW_CAPTION == 4u);
}

int main() {
    pad_glyphs();
    captions();
    geometry();
    range();
    rail();
    fades();
    selection();
    padded();
    stick();
    positions();
    others();
    legends();
    std::printf("list_scroll_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
