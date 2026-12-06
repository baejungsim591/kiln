// SPDX-License-Identifier: MIT
// kiln.ui.widgets' pure rules (widgets_state.h), no ImGui and no game: the ABI's sizes and offsets, the states a widget
// draws (error, disabled, focus), hover and press timing and the gesture bits, the slider's numbers (snapping, steps,
// fractions, safe formats, its value text, typed values, slider_map's track), the owner's mouse-wheel rule, the search field's clear rules,
// choice movement, button widths, badge colours, the hint glyphs per device and pad family, and the input snapshot.
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

#include "../widgets_state.h"

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                   \
        }                                                               \
    } while (0)

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

namespace ws = kui::wstate;

static void abi() {
    // the table: the header, then 4 + 16 + 7 calls, in the order of kiln_ui_widgets.h
    CHECK(offsetof(KilnUiWidgetsApi, place) == sizeof(KilnServiceHeader));
    CHECK(offsetof(KilnUiWidgetsApi, button) == sizeof(KilnServiceHeader) + 4 * sizeof(void*));
    CHECK(offsetof(KilnUiWidgetsApi, panel_end) == sizeof(KilnServiceHeader) + 19 * sizeof(void*));
    CHECK(offsetof(KilnUiWidgetsApi, list_begin) == sizeof(KilnServiceHeader) + 20 * sizeof(void*));
    CHECK(offsetof(KilnUiWidgetsApi, hint_bar) == sizeof(KilnServiceHeader) + 26 * sizeof(void*));
    // added in 0.2.0-dev.32.9, after v1's 27 (a caller checks header.size first)
    CHECK(offsetof(KilnUiWidgetsApi, item_slot_look) == sizeof(KilnServiceHeader) + 27 * sizeof(void*));
    CHECK(offsetof(KilnUiWidgetsApi, hint_bar_size) == sizeof(KilnServiceHeader) + 28 * sizeof(void*));
    CHECK(offsetof(KilnUiWidgetsApi, slider_map) == sizeof(KilnServiceHeader) + 29 * sizeof(void*));  // 0.2.0-dev.32.24
    CHECK(offsetof(KilnUiWidgetsApi, show_focus) == sizeof(KilnServiceHeader) + 30 * sizeof(void*));
    CHECK(sizeof(KilnUiWidgetsApi) == sizeof(KilnServiceHeader) + 31 * sizeof(void*));
    CHECK(sizeof(KilnUiSliderKnot) == 8 && offsetof(KilnUiSliderKnot, value) == 4);
    CHECK(sizeof(KilnUiSlotLook) == 72 && offsetof(KilnUiSlotLook, x0) == 8 && offsetof(KilnUiSlotLook, image) == 24 &&
          offsetof(KilnUiSlotLook, rarity_rgba) == 32 && offsetof(KilnUiSlotLook, corner) == 40 && offsetof(KilnUiSlotLook, reserved) == 56);
    // the records other lanes fill or read (B2's lists, D1's input snapshot)
    CHECK(sizeof(KilnUiWidgetsInput) == 88 && offsetof(KilnUiWidgetsInput, frame) == 40);
    CHECK(sizeof(KilnUiListState) == 72 && offsetof(KilnUiListState, scroll) == 36);
    CHECK(sizeof(KilnUiRow) == 120 && offsetof(KilnUiRow, title) == 16 && offsetof(KilnUiRow, row_flags) == 96);
    CHECK(sizeof(KilnUiCard) == 104 && sizeof(KilnUiHint) == 40 && sizeof(KilnUiWidgetState) == 48);
    // result bits and flags are distinct within their own sets
    const uint32_t results[] = {KILN_UI_W_CLICKED, KILN_UI_W_CHANGED, KILN_UI_W_HOVERED, KILN_UI_W_FOCUSED, KILN_UI_W_ACTIVE,
                                KILN_UI_W_GESTURE_BEGIN, KILN_UI_W_GESTURE_END, KILN_UI_W_SUBMITTED, KILN_UI_W_CANCELLED};
    uint32_t seen = 0;
    for (uint32_t r : results) {
        CHECK((seen & r) == 0);
        seen |= r;
    }
    const uint32_t flags[] = {KILN_UI_W_DISABLED, KILN_UI_W_ERROR, KILN_UI_W_DEFAULT_FOCUS, KILN_UI_W_SELECTED,
                              KILN_UI_W_COMPACT, KILN_UI_W_INLINE, KILN_UI_W_NO_FIND_KEYS};
    seen = 0;
    for (uint32_t f : flags) {
        CHECK((seen & f) == 0);
        seen |= f;
    }
}

static void states() {
    // the error state: the flag, or a message
    CHECK(!ws::error_state(0, 0));
    CHECK(ws::error_state(KILN_UI_W_ERROR, 0));
    CHECK(ws::error_state(0, 12));
    // disabled: 0.48 of the window's alpha, no hover, press or focus
    ws::Look l = ws::look_of(1, 1, true, KILN_UI_W_DISABLED, 0, 1);
    CHECK(l.disabled && !l.focused && l.hover == 0 && l.press == 0 && near(l.alpha, 0.48f));
    l = ws::look_of(0.5f, 0.25f, true, 0, 0, 0.5f);
    CHECK(!l.disabled && l.focused && near(l.hover, 0.5f) && near(l.press, 0.25f) && near(l.alpha, 0.5f));
    l = ws::look_of(2, -1, false, KILN_UI_W_SELECTED | KILN_UI_W_ERROR, 0, 3);
    CHECK(l.selected && l.error && l.hover == 1 && l.press == 0 && l.alpha == 1);
    // item_slot_look's states: hover and press whole, the focus outline, the chosen slot, never the error state
    l = ws::slot_look_of(0, 1);
    CHECK(l.hover == 0 && l.press == 0 && !l.focused && !l.selected && !l.disabled && !l.error && l.alpha == 1);
    l = ws::slot_look_of(KILN_UI_SLOT_HOVERED | KILN_UI_SLOT_PRESSED | KILN_UI_SLOT_FOCUSED | KILN_UI_SLOT_SELECTED, 0.5f);
    CHECK(l.hover == 1 && l.press == 1 && l.focused && l.selected && !l.disabled && !l.error && near(l.alpha, 0.5f));
    l = ws::slot_look_of(KILN_UI_SLOT_HOVERED | KILN_UI_SLOT_PRESSED | KILN_UI_SLOT_FOCUSED | KILN_UI_SLOT_DISABLED, 1);
    CHECK(l.disabled && l.hover == 0 && l.press == 0 && !l.focused && !l.selected && near(l.alpha, 0.48f));
    {
        const uint32_t slot[] = {KILN_UI_SLOT_HOVERED, KILN_UI_SLOT_PRESSED, KILN_UI_SLOT_FOCUSED, KILN_UI_SLOT_SELECTED, KILN_UI_SLOT_DISABLED};
        uint32_t seen = 0;
        for (uint32_t f : slot) {
            CHECK((seen & f) == 0);
            seen |= f;
        }
    }
    // colours
    CHECK(ws::alpha_times(0x112233ffu, 0.5f) == 0x11223380u);
    CHECK(ws::mix(0x000000ffu, 0xffffffffu, 0.5f) == 0x808080ffu);
    CHECK(ws::shade(0x646464ffu, 0.82f) == 0x525252ffu);
    CHECK(ws::badge_edge(0xa1d59dffu) == 0xa1d59d61u);
    CHECK((ws::badge_ground(0x292d39ffu, 0xff9c99ffu) & 0xffu) == 0xffu);
    CHECK(ws::tone_token(KILN_UI_TONE_BAD) == KILN_UI_TOKEN_BAD && ws::tone_token(99) == KILN_UI_TOKEN_SUB);
}

static void timing() {
    // 100 ms hover over six 16.7 ms frames reaches 1; leaving goes back the same way; no duration: at once
    ws::Anim a;
    ws::Edges e = ws::advance(a, true, false, false, false, 16.7f, 100, 70);
    CHECK(e.hover_rose && !e.focus_rose && near(a.hover, 0.167f));
    for (int i = 0; i < 6; ++i) e = ws::advance(a, true, false, false, false, 16.7f, 100, 70);
    CHECK(!e.hover_rose && a.hover == 1.0f);
    ws::advance(a, false, false, false, false, 50, 100, 70);
    CHECK(near(a.hover, 0.5f));
    CHECK(ws::approach(0.3f, true, 16, 0) == 1.0f && ws::approach(0.3f, false, 16, 0) == 0.0f);
    CHECK(ws::approach(0.3f, true, NAN, 100) == 1.0f);
    // focus has its outline, not the highlight; its rising edge is the focus sound's moment
    ws::Anim f;
    e = ws::advance(f, false, true, false, false, 100, 100, 70);
    CHECK(e.focus_rose && !e.hover_rose && f.hover == 0.0f);
    // the state filters (ImGui's 0xAABBGGRR): brightness clamps, desaturation keeps alpha, nothing at 1 / 0
    CHECK(ws::filter_abgr(0x80102030u, 1.0f, 0.0f) == 0x80102030u);
    CHECK(ws::filter_abgr(0xff0000ffu, 0.5f, 0.0f) == 0xff000080u);
    CHECK(ws::filter_abgr(0xff8080f0u, 1.22f, 0.0f) == 0xff9c9cffu);
    const uint32_t grey = ws::filter_abgr(0xff0000ffu, 1.0f, 1.0f);
    CHECK((grey & 0xffu) == ((grey >> 8) & 0xffu) && ((grey >> 8) & 0xffu) == ((grey >> 16) & 0xffu) && (grey >> 24) == 0xffu);
    // press: 70 ms
    ws::Anim p;
    ws::advance(p, true, false, true, false, 35, 100, 70);
    CHECK(near(p.press, 0.5f));
    // a gesture: one begin, one end (a slider drag is one Undo step)
    ws::Anim g;
    e = ws::advance(g, true, false, true, true, 16, 100, 70);
    CHECK(ws::gesture_bits(e) == KILN_UI_W_GESTURE_BEGIN);
    e = ws::advance(g, true, false, true, true, 16, 100, 70);
    CHECK(ws::gesture_bits(e) == 0);
    e = ws::advance(g, true, false, false, false, 16, 100, 70);
    CHECK(ws::gesture_bits(e) == KILN_UI_W_GESTURE_END);
}

static void slider() {
    // the grid: min + n * step, clamped, no float noise
    CHECK(ws::snap(163, 20, 300, 10) == 160);
    CHECK(ws::snap(166, 20, 300, 10) == 170);
    CHECK(ws::snap(-5, 20, 300, 10) == 20 && ws::snap(900, 20, 300, 10) == 300);
    CHECK(ws::snap(0.3f, 0, 1, 0.1f) == 0.3f);
    CHECK(ws::snap(0.30000001f, 0, 1, 0.1f) == 0.3f);
    CHECK(ws::snap(7, 1, 10, 3) == 7);       // 1, 4, 7, 10
    CHECK(ws::snap(8.6f, 1, 10, 3) == 10);
    CHECK(ws::snap(0.123f, 0, 1, 0) == 0.123f);  // no step: continuous
    CHECK(ws::snap(NAN, 5, 9, 1) == 5);
    CHECK(ws::snap(5, 9, 1, 1) == 5);        // a reversed range is swapped
    CHECK(ws::snap(25, 0, 30, 7) == 28);     // 0, 7, 14, 21, 28 (30 is not on the grid but is the max)
    CHECK(ws::snap(30, 0, 30, 7) == 28);
    // steps: one, ten (LT / RT), at the ends, none = hundredths
    CHECK(ws::step_by(160, 1, 20, 300, 10) == 170);
    CHECK(ws::step_by(160, -10, 20, 300, 10) == 60);
    CHECK(ws::step_by(295, 1, 20, 300, 10) == 300);
    CHECK(ws::step_by(20, -1, 20, 300, 10) == 20);
    CHECK(near(ws::step_by(0.5f, 1, 0, 1, 0), 0.51f));
    CHECK(ws::step_by(0.2f, 1, 0, 1, 0.1f) == 0.3f);
    CHECK(ws::key_steps(1, false) == 1 && ws::key_steps(-1, true) == -10);
    // fractions and positions
    CHECK(near(ws::fraction(160, 20, 300), 0.5f));
    CHECK(ws::fraction(5, 5, 5) == 0 && ws::fraction(-3, 0, 1) == 0 && ws::fraction(4, 0, 1) == 1);
    CHECK(ws::at_fraction(0.5f, 20, 300, 10) == 160);
    CHECK(ws::at_fraction(0.52f, 20, 300, 10) == 170);
    CHECK(ws::at_fraction(2, 20, 300, 10) == 300);
    // decimals of a step
    CHECK(ws::step_decimals(1) == 0 && ws::step_decimals(10) == 0 && ws::step_decimals(0.5f) == 1);
    CHECK(ws::step_decimals(0.25f) == 2 && ws::step_decimals(0.001f) == 3 && ws::step_decimals(0) == 2);
    // formats: one float conversion, nothing else
    auto ok = [](const char* f) { return ws::format_ok(f, std::strlen(f)); };
    CHECK(ok("%.0f m") && ok("%g") && ok("%5.2f%%") && ok("x %+08.3e y") && ok("%%%f"));
    CHECK(!ok("%d") && !ok("%s") && !ok("%n") && !ok("%f %f") && !ok("no number") && !ok("%*f") && !ok("%") && !ok("%.f%"));
    CHECK(!ws::format_ok(nullptr, 3));
    // a NUL inside a conversion is refused (strchr matches the terminator: "%5\0" would reach snprintf as "%5", an invalid
    // format that ends the game's process through the CRT's invalid parameter handler), anywhere else too
    CHECK(!ws::format_ok("%5\0", 3) && !ws::format_ok("%\0", 2) && !ws::format_ok("%.\0f", 4) && !ws::format_ok("%-\0f", 4));
    CHECK(!ws::format_ok("%f\0", 3) && !ws::format_ok("%f m\0x", 6));
    // width and precision: at most two digits each (a "%999999999f" pads a frame away); bounded length
    CHECK(ok("%99.99f") && ok("%12.3f m") && ok("%.f"));
    CHECK(!ok("%100f") && !ok("%.100f") && !ok("%999999999f") && !ok("%.999999999f") && !ok("%0999f"));
    CHECK(!ok("%lf") && !ok("%Lf") && !ok("%'f") && !ok("%hf"));
    const std::string long_fmt = std::string(70, 'x') + "%f";
    CHECK(!ws::format_ok(long_fmt.data(), long_fmt.size()));
    char buf[64];
    ws::format_value(buf, sizeof buf, "%.0f m", 6, 160, 10);
    CHECK(std::string(buf) == "160 m");
    ws::format_value(buf, sizeof buf, "%s", 2, 160, 10);  // refused: the number at the step's decimals
    CHECK(std::string(buf) == "160");
    ws::format_value(buf, sizeof buf, nullptr, 0, 0.25f, 0.05f);
    CHECK(std::string(buf) == "0.25");
    ws::format_value(buf, sizeof buf, "", 0, 1.5f, 0);
    CHECK(std::string(buf) == "1.50");
    ws::format_value(buf, sizeof buf, "%5\0", 3, 160, 10);  // refused: the number at the step's decimals, never "%5"
    CHECK(std::string(buf) == "160");
    ws::format_value(buf, sizeof buf, "%.999999999f", 12, 160, 10);
    CHECK(std::string(buf) == "160");
    // a value that is not a number is still a slider position (the knob at the start), never NaN coordinates
    CHECK(ws::fraction(NAN, 0, 1) == 0 && ws::fraction(INFINITY, 0, 1) == 1 && ws::fraction(-INFINITY, 0, 1) == 0);
    char tiny[4];
    CHECK(ws::format_value(tiny, sizeof tiny, "%.0f metres", 11, 160, 1) == 3 && std::string(tiny) == "160");
    // typed values: the number at the start, a decimal comma, units after it; clamped and snapped
    float v = 0;
    CHECK(ws::parse_number("160", 3, &v) && v == 160);
    CHECK(ws::parse_number(" 1.5 m", 6, &v) && v == 1.5f);
    CHECK(ws::parse_number("2,5", 3, &v) && v == 2.5f);
    CHECK(ws::parse_number("-3", 2, &v) && v == -3);
    CHECK(ws::parse_number("1e3", 3, &v) && v == 1000);
    CHECK(ws::parse_number("12em", 4, &v) && v == 12);  // "e" without digits is not an exponent
    CHECK(!ws::parse_number("", 0, &v) && !ws::parse_number("m", 1, &v) && !ws::parse_number("-", 1, &v));
    CHECK(!ws::parse_number(".", 1, &v));
    bool parsed = false;
    CHECK(ws::commit_typed("1000", 4, 160, 20, 300, 10, &parsed) == 300 && parsed);
    CHECK(ws::commit_typed("163 m", 5, 160, 20, 300, 10, &parsed) == 160 && parsed);
    CHECK(ws::commit_typed("abc", 3, 160, 20, 300, 10, &parsed) == 160 && !parsed);
    // past a float's range: the end of the slider's range, not its start (a double beyond FLT_MAX is not cast to float)
    CHECK(ws::commit_typed("1e39", 4, 160, 20, 300, 10, &parsed) == 300 && parsed);
    CHECK(ws::commit_typed("-1e300", 6, 160, 20, 300, 10, &parsed) == 20 && parsed);
    CHECK(ws::parse_number("1e39", 4, &v) && std::isfinite(v));
    // a long run of digits is read as far as the buffer holds it, never past it
    const std::string digits(500, '9');
    CHECK(ws::parse_number(digits.data(), digits.size(), &v) && std::isfinite(v));
    ws::edit_text(buf, sizeof buf, 160, 10);
    CHECK(std::string(buf) == "160");
    ws::edit_text(buf, sizeof buf, 0.6f, 0.05f);
    CHECK(std::string(buf) == "0.60");
}

static void wheel() {
    // the pointer has rested 120 ms and the page has been still 200 ms: the wheel steps the slider
    CHECK(ws::wheel_applies(true, 1000, 880, 800));
    CHECK(!ws::wheel_applies(false, 1000, 0, 0));          // not over it
    CHECK(!ws::wheel_applies(true, 1000, 900, 0));         // moved 100 ms ago
    CHECK(!ws::wheel_applies(true, 1000, 0, 850));         // the page scrolled 150 ms ago: it was scrolled past
    CHECK(ws::wheel_applies(true, 1000, 880, 800));
    // notches, with a touchpad's fractions carried
    float carry = 0;
    CHECK(ws::wheel_notches(1, carry) == 1 && carry == 0);
    CHECK(ws::wheel_notches(-2, carry) == -2);
    CHECK(ws::wheel_notches(0.4f, carry) == 0 && ws::wheel_notches(0.4f, carry) == 0 && ws::wheel_notches(0.4f, carry) == 1);
    CHECK(near(carry, 0.2f));
    CHECK(ws::wheel_notches(NAN, carry) == 0);
}

static void search_and_choices() {
    using ws::SearchDo;
    using ws::SearchInput;
    CHECK(ws::search_do(true, SearchInput::Escape) == SearchDo::Clear);    // the first Esc clears the term
    CHECK(ws::search_do(false, SearchInput::Escape) == SearchDo::Leave);   // the second leaves
    CHECK(ws::search_do(true, SearchInput::PadClear) == SearchDo::Clear);
    CHECK(ws::search_do(false, SearchInput::PadClear) == SearchDo::None);
    CHECK(ws::search_do(true, SearchInput::ClickClear) == SearchDo::Clear);
    CHECK(ws::search_do(true, SearchInput::None) == SearchDo::None);
    char term[8] = "altar", empty[8] = "";
    CHECK(ws::clear_shown(term, sizeof term, 0));
    CHECK(!ws::clear_shown(empty, sizeof empty, 0) && !ws::clear_shown(term, sizeof term, KILN_UI_W_DISABLED));
    CHECK(!ws::clear_shown(nullptr, 4, 0) && !ws::clear_shown(term, 0, 0));
    // choices: one step, stopping at the ends; out of range starts at an end
    CHECK(ws::move_choice(0, 2, 1) == 1 && ws::move_choice(1, 2, 1) == 1 && ws::move_choice(0, 2, -1) == 0);
    CHECK(ws::move_choice(-1, 3, 1) == 0 && ws::move_choice(9, 3, -1) == 2 && ws::move_choice(0, 0, 1) == -1);
    CHECK(ws::valid_index(2, 3) && !ws::valid_index(3, 3) && !ws::valid_index(-1, 3));
    // button widths: the label with 19 units each side, at least 170 (120 compact); given; the available width
    CHECK(ws::button_width(90, 0, 600, false) == 170);
    CHECK(ws::button_width(200, 0, 600, false) == 238);
    CHECK(ws::button_width(60, 0, 600, true) == 120);
    CHECK(ws::button_width(90, 240, 600, false) == 240);
    CHECK(ws::button_width(90, -1, 600, false) == 600);
}

static void hints() {
    // every action has a pad word in every family; keyboard legends where the design names a key
    for (uint32_t a = 0; a < KILN_UI_HINT_COUNT; ++a)
        for (uint32_t f = KILN_UI_PAD_GLYPHS_XBOX; f <= KILN_UI_PAD_GLYPHS_SWITCH; ++f) CHECK(ws::hint_pad_text(a, f)[0] != '\0');
    CHECK(std::string(ws::hint_pad_text(KILN_UI_HINT_CONFIRM, KILN_UI_PAD_GLYPHS_PLAYSTATION)) == "Cross");
    CHECK(std::string(ws::hint_pad_text(KILN_UI_HINT_CONFIRM, KILN_UI_PAD_GLYPHS_SWITCH)) == "B");
    CHECK(std::string(ws::hint_key(KILN_UI_HINT_BACK)) == "Esc" && std::string(ws::hint_key(KILN_UI_HINT_SEARCH)) == "Ctrl+F");
    CHECK(std::string(ws::hint_key(KILN_UI_HINT_PREV)) == "Q" && std::string(ws::hint_key(KILN_UI_HINT_NEXT)) == "E");
    CHECK(ws::hint_key(KILN_UI_HINT_ALT)[0] == '\0' && ws::hint_key(77)[0] == '\0');
}

static void input() {
    // nothing published yet: keyboard, Xbox glyphs, nothing held
    KilnUiWidgetsInput in = ws::snapshot(nullptr, KILN_UI_PAD_GLYPHS_AUTO);
    CHECK(in.size == sizeof in && in.device == KILN_UI_DEVICE_KEYBOARD && in.glyphs == KILN_UI_PAD_GLYPHS_XBOX && in.frame == 0);
    CHECK(in.glyph_setting == KILN_UI_PAD_GLYPHS_AUTO && in.pad_held == 0 && in.flags == 0);
    // the player's choice wins over the detection; AUTO takes the detection
    KilnUiWidgetsInput pub{};
    pub.frame = 42;
    pub.device = KILN_UI_DEVICE_GAMEPAD;
    pub.glyphs = KILN_UI_PAD_GLYPHS_PLAYSTATION;
    pub.flags = KILN_UI_INPUT_LIVE | KILN_UI_INPUT_PAD_CONNECTED;
    pub.right_trigger = 0.75f;
    in = ws::snapshot(&pub, KILN_UI_PAD_GLYPHS_AUTO);
    CHECK(in.device == KILN_UI_DEVICE_GAMEPAD && in.glyphs == KILN_UI_PAD_GLYPHS_PLAYSTATION && in.frame == 42 && in.right_trigger == 0.75f);
    in = ws::snapshot(&pub, KILN_UI_PAD_GLYPHS_SWITCH);
    CHECK(in.glyphs == KILN_UI_PAD_GLYPHS_SWITCH && in.glyph_setting == KILN_UI_PAD_GLYPHS_SWITCH);
    // nonsense is made safe
    pub.glyphs = 9;
    pub.device = 7;
    in = ws::snapshot(&pub, 12);
    CHECK(in.glyphs == KILN_UI_PAD_GLYPHS_XBOX && in.glyph_setting == KILN_UI_PAD_GLYPHS_AUTO && in.device == KILN_UI_DEVICE_KEYBOARD);
    CHECK(ws::resolve_glyphs(KILN_UI_PAD_GLYPHS_AUTO, 0) == KILN_UI_PAD_GLYPHS_XBOX);
}

// slider_map's track: a log-like mapping 1 / 10 / 100 / 1000 at thirds, and a piecewise one with a flat run
static void slider_map() {
    const KilnUiSliderKnot logk[] = {{0, 1}, {1.0f / 3, 10}, {2.0f / 3, 100}, {1, 1000}};
    CHECK(ws::map_ok(logk, 4));
    const ws::SliderMap m{logk, 4};
    CHECK(near(ws::map_fraction(m, 1), 0) && near(ws::map_fraction(m, 10), 1.0f / 3) && near(ws::map_fraction(m, 1000), 1));
    CHECK(near(ws::map_fraction(m, 55), 0.5f));  // half way between 10 and 100: the middle of the track
    CHECK(near(ws::map_fraction(m, -5), 0) && near(ws::map_fraction(m, 5000), 1) && ws::map_fraction(m, NAN) == 0);
    CHECK(near(ws::map_value(m, 0.5f), 55) && near(ws::map_value(m, 0), 1) && near(ws::map_value(m, 1), 1000));
    CHECK(ws::map_value(m, NAN) == 1 && ws::map_value(m, -1) == 1 && ws::map_value(m, 7) == 1000);
    for (float f = 0; f <= 1.0f; f += 0.05f) CHECK(near(ws::map_fraction(m, ws::map_value(m, f)), f, 1e-3f));
    // a key press: 1 % of the track, snapped; at least one step when 1 % is less than a step; nothing past an end
    CHECK(near(ws::map_step_by(m, 10, 1, 1, 1000, 0), ws::map_value(m, 1.0f / 3 + 0.01f), 1e-3f));
    CHECK(ws::map_step_by(m, 1, 1, 1, 1000, 1) == 2);      // 1 % of the first third is 0.27: one whole step instead
    CHECK(ws::map_step_by(m, 1, -1, 1, 1000, 1) == 1);     // the low end holds
    CHECK(ws::map_step_by(m, 1000, 10, 1, 1000, 1) == 1000);
    CHECK(ws::map_step_by(m, 500, 10, 1, 1000, 1) > 500);  // ten (LT / RT): 10 % of the track
    CHECK(ws::map_step_by(m, 40, 0, 1, 1000, 5) == 41);    // no press: the value on the grid (1 + n * 5)
    // a piecewise track with a flat part: its values are kept, the value's place is where the flat part starts
    const KilnUiSliderKnot flat[] = {{0, 0}, {0.5f, 50}, {0.75f, 50}, {1, 60}};
    CHECK(ws::map_ok(flat, 4));
    const ws::SliderMap f{flat, 4};
    CHECK(near(ws::map_fraction(f, 50), 0.5f) && near(ws::map_value(f, 0.6f), 50) && near(ws::map_value(f, 0.875f), 55));
    // A right press must leave a flat piece even without a numerical step.
    CHECK(ws::map_step_by(f, 50, 1, 0, 60, 0) > 50);
    const KilnUiSliderKnot flat_ends[] = {{0, 0}, {0.25f, 0}, {0.75f, 50}, {1, 50}};
    const ws::SliderMap ends{flat_ends, 4};
    CHECK(ws::map_step_by(ends, 0, 1, 0, 50, 0) > 0);
    CHECK(near(ws::map_fraction(ends, 50), 0.75f));
    CHECK(ws::map_step_by(ends, 50, -1, 0, 50, 0) < 50);
    const float largest = std::numeric_limits<float>::max();
    const KilnUiSliderKnot wide[] = {{0, -largest}, {1, largest}};
    const ws::SliderMap range{wide, 2};
    CHECK(ws::map_ok(wide, 2));
    CHECK(ws::map_value(range, 0.5f) == 0);
    CHECK(near(ws::map_fraction(range, 0), 0.5f));
    const KilnUiSliderKnot positive[] = {{0, 0}, {1, largest}};
    const ws::SliderMap positive_range{positive, 2};
    CHECK(ws::map_step_by(positive_range, largest, 1, 0, largest, largest) == largest);
    // not a mapping: too few, not from 0 to 1, a step back, the last value not above the first, not finite
    const KilnUiSliderKnot one[] = {{0, 0}}, short_[] = {{0, 0}, {0.9f, 1}}, back[] = {{0, 0}, {0.6f, 5}, {0.5f, 6}, {1, 9}},
                           down[] = {{0, 5}, {0.5f, 4}, {1, 9}}, same[] = {{0, 5}, {1, 5}}, inf[] = {{0, 0}, {1, INFINITY}};
    CHECK(!ws::map_ok(one, 1) && !ws::map_ok(short_, 2) && !ws::map_ok(back, 4) && !ws::map_ok(down, 3) && !ws::map_ok(same, 2));
    CHECK(!ws::map_ok(inf, 2) && !ws::map_ok(nullptr, 2) && !ws::map_ok(logk, KILN_UI_SLIDER_KNOTS_MAX + 1));
}

int main() {
    abi();
    states();
    timing();
    slider();
    slider_map();
    wheel();
    search_and_choices();
    hints();
    input();
    std::printf("widgets_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
