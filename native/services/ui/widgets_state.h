// SPDX-License-Identifier: MIT
// kiln.ui.widgets' pure rules (kiln_ui_widgets.h): the widgets' geometry from plate 13 of the approved design (the mock's
// components.css and style.css, in UI units), hover and press timing, the slider's numbers (snapping, steps, its value
// text and a typed value), the owner's mouse-wheel rule for sliders, the search field's clear rules, choice movement,
// the hint glyphs per device and pad family, and the input snapshot's defaults. No ImGui, no game, no Windows:
// widgets_core.cpp draws with these, tests/widgets_test.cpp checks them.
#pragma once
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "services/kiln_ui_theme.h"
#include "services/kiln_ui_widgets.h"

namespace kui::wstate {

// ---- plate 13's geometry, UI units (the mock's CSS pixels at 1920x1080) ----
namespace geo {
// buttons (.action): the stone art reaches 6 units past the sides and 5 past the top and bottom; its caps are 25 units
// wide (BUTTON_EDGE); the art is cut at 25 % left / right and 47 % top / bottom; the back glow reaches 8 units out
inline constexpr float kButtonPadX = 19, kButtonMinWidth = 170, kButtonCompactMinWidth = 120, kButtonCompactHeight = 40;
inline constexpr float kButtonArtOutX = 6, kButtonArtOutY = 5, kButtonGlowOut = 8;
inline constexpr float kButtonCutX = 0.25f, kButtonCutY = 0.47f;
// toggle (.toggle img): the switch art and its word
inline constexpr float kToggleW = 58, kToggleH = 39, kToggleGap = 6, kToggleMinW = 80;
inline constexpr float kToggleCompactW = 46, kToggleCompactH = 31;
// check box (.spec-check)
inline constexpr float kCheckBox = 24, kCheckGap = 9, kCheckPad = 5, kCheckStroke = 2;
// slider (.spec-range, input[type=range]): the track, the knob art, the value text after it
inline constexpr float kTrackW = 142, kTrackH = 7, kKnobW = 24, kKnobH = 25, kSliderGap = 14, kSliderPad = 9, kValueMinW = 52;
// sunken controls (.select, .spec-field, .search): drop-down, text field, search
inline constexpr float kFieldW = 198, kFieldPadX = 12, kSelectPadX = 13, kChevron = 9;
inline constexpr float kSearchPadX = 14, kSearchGap = 12, kMagnifier = 15, kMagnifierStroke = 2, kClearHit = 28, kClearX = 10;
inline constexpr float kChoiceText = 18, kChoicePadX = 10, kChoicePadY = 4, kChoiceDiamond = 13;
inline constexpr float kCompactControlH = 38;
// tabs (.demo-tabs, .tab)
inline constexpr float kTabsH = 46, kTabsPadX = 8, kTabGap = 20, kTabPadX = 4, kTabRule = 2;
// badge (.badge)
inline constexpr float kBadgePadX = 9, kBadgePadY = 4, kBadgeGap = 7, kBadgeText = 17, kBadgeLine = 1.12f, kBadgeGlyph = 11;
// key / value pair (.pair)
inline constexpr float kPairH = 42, kPairGap = 18;
// divider (.divider)
inline constexpr float kDividerTop = 16, kDividerBottom = 10, kDividerGap = 12, kDiamond = 4, kTrailingText = 17;
// tooltip (.tooltip)
inline constexpr float kTipPadX = 14, kTipPadY = 8, kTipTail = 7, kTipTailX = 18, kTipText = 20, kTipGap = 6;
// hints (.hint, kbd, .glyph)
inline constexpr float kKeycapMinW = 27, kKeycapH = 23, kKeycapPadX = 6, kHintGap = 8, kPadGlyph = 38;
// states: the error message under a control, the error edge, the pressed line, the hover glow
inline constexpr float kErrorGap = 5, kErrorText = 16, kErrorEdgeOut = 2, kPressLine = 2, kHoverGlowOut = 0;
}  // namespace geo

// Plate 13's state filters: disabled opacity 0.48 and half saturation, pressed brightness 0.82, hover brightness 1.22.
inline constexpr float kDisabledAlpha = 0.48f, kPressedShade = 0.82f, kHoverBright = 1.22f, kDisabledDesaturate = 0.5f;

// A vertex colour (ImGui's packing: 0xAABBGGRR) through a brightness factor and a desaturation (0: none, 1: grey), as
// CSS's brightness() then saturate(); alpha kept.
inline uint32_t filter_abgr(uint32_t c, float bright, float desaturate) {
    float r = static_cast<float>(c & 0xffu), g = static_cast<float>((c >> 8) & 0xffu), b = static_cast<float>((c >> 16) & 0xffu);
    r *= bright, g *= bright, b *= bright;
    if (desaturate > 0) {
        const float l = 0.2126f * r + 0.7152f * g + 0.0722f * b, k = std::clamp(desaturate, 0.0f, 1.0f);
        r += (l - r) * k, g += (l - g) * k, b += (l - b) * k;
    }
    auto q = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 255.0f))); };
    return (c & 0xff000000u) | q(b) << 16 | q(g) << 8 | q(r);
}

// ---- colours (0xRRGGBBAA) ----
inline uint32_t channel(uint32_t c, int shift) { return (c >> shift) & 0xffu; }
inline uint32_t pack(float r, float g, float b, float a) {
    auto q = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 255.0f))); };
    return q(r) << 24 | q(g) << 16 | q(b) << 8 | q(a);
}
inline uint32_t alpha_times(uint32_t c, float k) {
    return (c & 0xffffff00u) | static_cast<uint32_t>(std::lround(std::clamp(channel(c, 0) * k, 0.0f, 255.0f)));
}
inline uint32_t mix(uint32_t a, uint32_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto m = [&](int s) { return channel(a, s) + (static_cast<float>(channel(b, s)) - channel(a, s)) * t; };
    return pack(m(24), m(16), m(8), m(0));
}
inline uint32_t shade(uint32_t c, float k) {
    return pack(channel(c, 24) * k, channel(c, 16) * k, channel(c, 8) * k, static_cast<float>(channel(c, 0)));
}

// ---- states ----
inline bool error_state(uint32_t flags, size_t error_len) { return (flags & KILN_UI_W_ERROR) != 0 || error_len > 0; }

// A widget's look this frame, from its animation and flags. alpha: the opacity everything it draws is multiplied by.
struct Look {
    float hover = 0;        // 0..1, eased: the highlight and back glow
    float press = 0;        // 0..1, eased: the travel and the darkening
    bool focused = false;   // the gold focus outline
    bool disabled = false;
    bool error = false;
    bool selected = false;
    float alpha = 1;
};
inline Look look_of(float hover, float press, bool focused, uint32_t flags, size_t error_len, float outer_alpha) {
    Look l;
    l.hover = std::clamp(hover, 0.0f, 1.0f);
    l.press = std::clamp(press, 0.0f, 1.0f);
    l.disabled = (flags & KILN_UI_W_DISABLED) != 0;
    l.focused = focused && !l.disabled;
    l.error = error_state(flags, error_len);
    l.selected = (flags & KILN_UI_W_SELECTED) != 0;
    l.alpha = std::clamp(outer_alpha, 0.0f, 1.0f) * (l.disabled ? kDisabledAlpha : 1.0f);
    if (l.disabled) l.hover = l.press = 0;
    return l;
}

// item_slot_look's states (KILN_UI_SLOT_*) as the look item_slot draws from input: hover and press whole (a drawn-only slot
// has no animation of its own), the focus outline, the chosen slot, disabled; never the error state.
inline Look slot_look_of(uint32_t look, float outer_alpha) {
    const uint32_t flags = ((look & KILN_UI_SLOT_DISABLED) ? static_cast<uint32_t>(KILN_UI_W_DISABLED) : 0u) |
                           ((look & KILN_UI_SLOT_SELECTED) ? static_cast<uint32_t>(KILN_UI_W_SELECTED) : 0u);
    return look_of((look & KILN_UI_SLOT_HOVERED) ? 1.0f : 0.0f, (look & KILN_UI_SLOT_PRESSED) ? 1.0f : 0.0f,
                   (look & KILN_UI_SLOT_FOCUSED) != 0, flags, 0, outer_alpha);
}

// ---- hover and press timing ----
// One widget's animation, kept by its id: linear progress toward the state it is in; the eased value is drawn.
struct Anim {
    float hover = 0;        // 0..1 toward hovered
    float press = 0;        // 0..1 toward pressed
    bool hovered = false;   // last frame's
    bool focused = false;
    bool held = false;
    bool active = false;    // a gesture (drag, typing) in progress
    int frame = -1;         // the frame it was last drawn in
    float wheel = 0;        // the wheel's fraction not stepped yet (touchpads)
};
// `v` moved toward 1 (on) or 0 by dt over `duration` ms; no duration (reduced motion): at once.
inline float approach(float v, bool on, float dt_ms, float duration_ms) {
    const float target = on ? 1.0f : 0.0f;
    if (!(duration_ms > 0) || !(dt_ms >= 0)) return target;
    const float step = dt_ms / duration_ms;
    return on ? std::min(1.0f, v + step) : std::max(0.0f, v - step);
}
// What changed since last frame (for sounds and gesture bits).
struct Edges {
    bool hover_rose = false, focus_rose = false, active_rose = false, active_fell = false;
};
inline Edges advance(Anim& a, bool hovered, bool focused, bool held, bool active, float dt_ms, float hover_ms, float press_ms) {
    Edges e;
    e.hover_rose = hovered && !a.hovered;
    e.focus_rose = focused && !a.focused;
    e.active_rose = active && !a.active;
    e.active_fell = !active && a.active;
    a.hover = approach(a.hover, hovered, dt_ms, hover_ms);  // focus has its outline, not the highlight
    a.press = approach(a.press, held, dt_ms, press_ms);
    a.hovered = hovered;
    a.focused = focused;
    a.held = held;
    a.active = active;
    return e;
}
inline uint32_t gesture_bits(const Edges& e) {
    return (e.active_rose ? static_cast<uint32_t>(KILN_UI_W_GESTURE_BEGIN) : 0u) |
           (e.active_fell ? static_cast<uint32_t>(KILN_UI_W_GESTURE_END) : 0u);
}

// ---- the slider ----
// The range made sane: min <= max, finite.
inline void sane_range(float& lo, float& hi) {
    if (!std::isfinite(lo)) lo = 0;
    if (!std::isfinite(hi)) hi = lo;
    if (hi < lo) std::swap(lo, hi);
}
// Decimals a step needs (1 -> 0, 0.5 -> 1, 0.25 -> 2, 0.001 -> 3); no step: 2.
inline int step_decimals(float step) {
    if (!(step > 0) || !std::isfinite(step)) return 2;
    for (int d = 0; d <= 6; ++d) {
        const double k = static_cast<double>(step) * std::pow(10.0, d);
        if (std::fabs(k - std::round(k)) < 1e-4 * std::max(1.0, k)) return d;
    }
    return 6;
}
// v on the range's grid: min + n * step, clamped; no step: clamped only. Rounded to the step's decimals (no 0.30000001).
inline float snap(float v, float lo, float hi, float step) {
    sane_range(lo, hi);
    if (!std::isfinite(v)) v = lo;
    v = std::clamp(v, lo, hi);
    if (step > 0 && std::isfinite(step)) {
        const double n = std::round((static_cast<double>(v) - lo) / step);
        double s = lo + n * step;
        const double p = std::pow(10.0, step_decimals(step));
        s = std::round(s * p) / p;
        v = static_cast<float>(std::clamp(s, static_cast<double>(lo), static_cast<double>(hi)));
    }
    return v;
}
// n steps from v (no step: n hundredths of the range), on the grid and in the range.
inline float step_by(float v, int n, float lo, float hi, float step) {
    sane_range(lo, hi);
    const float unit = step > 0 && std::isfinite(step) ? step : (hi - lo) / 100.0f;
    return snap(snap(v, lo, hi, step) + static_cast<float>(n) * unit, lo, hi, step);
}
inline float fraction(float v, float lo, float hi) {
    sane_range(lo, hi);
    if (std::isnan(v) || !(hi > lo)) return 0.0f;  // a NaN value: the knob at the start, never NaN coordinates
    const float f = (v - lo) / (hi - lo);
    return std::isnan(f) ? 0.0f : std::clamp(f, 0.0f, 1.0f);
}
inline float at_fraction(float f, float lo, float hi, float step) {
    sane_range(lo, hi);
    return snap(lo + std::clamp(f, 0.0f, 1.0f) * (hi - lo), lo, hi, step);
}
// ---- slider_map: a non-linear track (0.2.0-dev.32.24) ----
// The knots say which value each place of the track shows (KilnUiSliderKnot: at 0..1 and value, both increasing); between
// two the slider is linear. n == 0: no mapping (the linear slider).
struct SliderMap {
    const KilnUiSliderKnot* k = nullptr;
    uint32_t n = 0;
};
// 2..KILN_UI_SLIDER_KNOTS_MAX finite knots, `at` from 0 to 1 strictly increasing, `value` increasing (equal neighbours
// allowed) and the last above the first.
inline bool map_ok(const KilnUiSliderKnot* k, uint32_t n) {
    if (!k || n < 2 || n > KILN_UI_SLIDER_KNOTS_MAX) return false;
    if (k[0].at != 0.0f || k[n - 1].at != 1.0f || !(k[n - 1].value > k[0].value)) return false;
    for (uint32_t i = 0; i < n; ++i) {
        if (!std::isfinite(k[i].at) || !std::isfinite(k[i].value)) return false;
        if (i && (!(k[i].at > k[i - 1].at) || k[i].value < k[i - 1].value)) return false;
    }
    return true;
}
// The track's place (0..1) of value v: the first knot whose value reaches v, and the line between it and the one before.
inline float map_fraction(const SliderMap& m, float v) {
    if (!m.n) return 0.0f;
    if (std::isnan(v) || v <= m.k[0].value) return 0.0f;
    if (v > m.k[m.n - 1].value) return 1.0f;
    for (uint32_t i = 1; i < m.n; ++i) {
        const KilnUiSliderKnot a = m.k[i - 1], b = m.k[i];
        if (v > b.value) continue;
        const double span = static_cast<double>(b.value) - a.value;
        return span > 0 ? static_cast<float>(a.at + (b.at - a.at) * ((static_cast<double>(v) - a.value) / span)) : a.at;
    }
    return 1.0f;
}
// The value at place f (0..1) of the track.
inline float map_value(const SliderMap& m, float f) {
    if (!m.n) return 0.0f;
    if (!(f > 0.0f)) return m.k[0].value;  // NaN too
    if (f >= 1.0f) return m.k[m.n - 1].value;
    for (uint32_t i = 1; i < m.n; ++i) {
        const KilnUiSliderKnot a = m.k[i - 1], b = m.k[i];
        if (f > b.at) continue;
        return static_cast<float>(a.value + (static_cast<double>(b.value) - a.value) * ((f - a.at) / (b.at - a.at)));
    }
    return m.k[m.n - 1].value;
}
// n presses of a key (or wheel notches) on a mapped slider: 1 % of the track each, snapped to the step, and at least one
// step (or the least change the snap allows) so a press always moves a knob that is not at its end.
inline float map_step_by(const SliderMap& m, float v, int n, float lo, float hi, float step) {
    const float from = snap(v, lo, hi, step);
    if (!n) return from;
    float at = map_fraction(m, from);
    // Inverting a flat piece normally chooses its start. A right press must start at its far edge instead, or every
    // repeat maps back to the same value and the knob can never leave the plateau (especially with step == 0).
    if (n > 0)
        for (uint32_t i = 0; i < m.n; ++i)
            if (m.k[i].value == from) at = m.k[i].at;
    float to = snap(map_value(m, at + 0.01f * static_cast<float>(n)), lo, hi, step);
    if (to == from && step > 0 && std::isfinite(step)) {
        const double next = static_cast<double>(from) + (n > 0 ? step : -step);
        to = snap(static_cast<float>(std::clamp(next, static_cast<double>(lo), static_cast<double>(hi))), lo, hi, step);
    }
    return to;
}

// A printf format with exactly one float conversion (%f %F %e %E %g %G %a %A; flags; a width and a precision of at most
// two digits each; no '*', no length modifier) and any "%%", shorter than kFormatMax bytes, no NUL anywhere: the slider's
// value text. Anything else is refused (a mod's format string never reaches snprintf unchecked: an invalid one ends the
// game's process through the CRT's invalid parameter handler, a huge width or precision stalls the frame). Kiln.Ui's
// wrapper applies the same rule; native plugins reach this one.
inline constexpr size_t kFormatMax = 64;
inline bool format_ok(const char* f, size_t n) {
    if (!f || !n || n >= kFormatMax) return false;
    if (std::memchr(f, '\0', n)) return false;
    auto is = [](char c, const char* set) { return c != '\0' && std::strchr(set, c) != nullptr; };
    auto digits = [&](size_t& i) {  // at most two
        size_t k = 0;
        while (i < n && f[i] >= '0' && f[i] <= '9') ++i, ++k;
        return k <= 2;
    };
    int conversions = 0;
    for (size_t i = 0; i < n; ++i) {
        if (f[i] != '%') continue;
        if (++i >= n) return false;
        if (f[i] == '%') continue;
        while (i < n && is(f[i], "-+ #0")) ++i;  // repeated flags are harmless; the length bounds them
        if (!digits(i)) return false;
        if (i < n && f[i] == '.') {
            ++i;
            if (!digits(i)) return false;
        }
        if (i >= n || !is(f[i], "fFeEgGaA")) return false;
        ++conversions;
    }
    return conversions == 1;
}
// The value as text: the caller's format when it is safe, else the number at the step's decimals.
inline size_t format_value(char* out, size_t cap, const char* fmt, size_t fmt_len, float v, float step) {
    if (!out || !cap) return 0;
    int r = -1;
    if (fmt && fmt_len && format_ok(fmt, fmt_len)) {
        char f[kFormatMax];  // format_ok: fmt_len < kFormatMax
        std::memcpy(f, fmt, fmt_len);
        f[fmt_len] = '\0';
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
        r = std::snprintf(out, cap, f, static_cast<double>(v));
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    } else {
        r = std::snprintf(out, cap, "%.*f", step_decimals(step), static_cast<double>(v));
    }
    if (r < 0) {
        out[0] = '\0';
        return 0;
    }
    return std::min(static_cast<size_t>(r), cap - 1);
}
// The number at the start of a typed text ("160", " 1.5 m", "-3", "2,5", "1e3"): false when there is none.
inline bool parse_number(const char* s, size_t n, float* out) {
    if (!s || !out) return false;
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
    char buf[64];
    size_t k = 0;
    if (i < n && (s[i] == '-' || s[i] == '+')) buf[k++] = s[i++];
    int digits = 0;
    bool point = false;
    while (i < n && k < sizeof buf - 8) {
        const char c = s[i];
        if (c >= '0' && c <= '9') buf[k++] = c, ++digits;
        else if ((c == '.' || c == ',') && !point) buf[k++] = '.', point = true;
        else break;
        ++i;
    }
    if (!digits) return false;
    if (i + 1 < n && (s[i] == 'e' || s[i] == 'E') &&
        ((s[i + 1] >= '0' && s[i + 1] <= '9') || ((s[i + 1] == '-' || s[i + 1] == '+') && i + 2 < n && s[i + 2] >= '0' && s[i + 2] <= '9'))) {
        buf[k++] = s[i++];
        if (s[i] == '-' || s[i] == '+') buf[k++] = s[i++];
        while (i < n && k < sizeof buf - 1 && s[i] >= '0' && s[i] <= '9') buf[k++] = s[i++];
    }
    buf[k] = '\0';
    double v = std::strtod(buf, nullptr);  // an overflow is HUGE_VAL: the end of a float's range below
    if (std::isnan(v)) return false;
    v = std::clamp(v, -static_cast<double>(FLT_MAX), static_cast<double>(FLT_MAX));  // a double past FLT_MAX is not cast
    *out = static_cast<float>(v);
    return true;
}
// A typed value committed: parsed, clamped and snapped; not a number: `current` (ok false).
inline float commit_typed(const char* s, size_t n, float current, float lo, float hi, float step, bool* ok) {
    float v = 0;
    const bool parsed = parse_number(s, n, &v);
    if (ok) *ok = parsed;
    return parsed ? snap(v, lo, hi, step) : current;
}
// The text a value edit starts with: the bare number at the step's decimals.
inline size_t edit_text(char* out, size_t cap, float v, float step) { return format_value(out, cap, nullptr, 0, v, step); }

// The owner's wheel rule: the wheel changes a slider only while the pointer rests on it (no motion for 120 ms) and the
// scroll region around it has been still for 200 ms; else the wheel scrolls the page as usual.
inline constexpr double kWheelRestMs = 120, kWheelQuietMs = 200;
inline bool wheel_applies(bool hovered, double now_ms, double pointer_moved_ms, double region_scrolled_ms) {
    return hovered && now_ms - pointer_moved_ms >= kWheelRestMs && now_ms - region_scrolled_ms >= kWheelQuietMs;
}
// Whole notches out of the wheel (with the fraction kept for the next frame): up = +1 (the value grows).
inline int wheel_notches(float wheel, float& carry) {
    if (!std::isfinite(wheel)) return 0;
    carry += wheel;
    const float whole = std::trunc(carry);
    carry -= whole;
    return static_cast<int>(whole);
}
// Steps a key press makes: one, or ten while LT / RT is held.
inline int key_steps(int dir, bool trigger_held) { return dir * (trigger_held ? 10 : 1); }

// ---- the search field ----
enum class SearchInput { None, Escape, PadClear, ClickClear };
enum class SearchDo { None, Clear, Leave };
// Esc clears a term and, on an empty field, leaves it; the pad's X / Square and the X button clear a term.
inline SearchDo search_do(bool has_text, SearchInput in) {
    switch (in) {
        case SearchInput::Escape: return has_text ? SearchDo::Clear : SearchDo::Leave;
        case SearchInput::PadClear:
        case SearchInput::ClickClear: return has_text ? SearchDo::Clear : SearchDo::None;
        default: return SearchDo::None;
    }
}
inline bool clear_shown(const char* buf, size_t cap, uint32_t flags) {
    return buf && cap && buf[0] != '\0' && !(flags & KILN_UI_W_DISABLED);
}

// ---- choices (drop-down, tabs) ----
inline bool valid_index(int32_t i, uint32_t count) { return i >= 0 && static_cast<uint32_t>(i) < count; }
// One step left / right (or up / down) from i, stopping at the ends; an index out of range starts at the first (dir > 0)
// or the last.
inline int32_t move_choice(int32_t i, uint32_t count, int dir) {
    if (!count) return -1;
    const int32_t last = static_cast<int32_t>(count) - 1;
    if (!valid_index(i, count)) return dir >= 0 ? 0 : last;
    return std::clamp(i + (dir > 0 ? 1 : dir < 0 ? -1 : 0), 0, last);
}

// ---- sizes ----
// A button's width in units: given (> 0), the available width (< 0), or its label with padding, at least the design's.
inline float button_width(float label_units, float width_units, float avail_units, bool compact) {
    if (width_units > 0 && std::isfinite(width_units)) return width_units;
    if (width_units < 0) return std::max(avail_units, 1.0f);
    const float min_w = compact ? geo::kButtonCompactMinWidth : geo::kButtonMinWidth;
    return std::max(min_w, label_units + 2 * geo::kButtonPadX);
}

// ---- tones (badges, rows) ----
inline int tone_token(uint32_t tone) {
    switch (tone) {
        case KILN_UI_TONE_OK: return KILN_UI_TOKEN_OK;
        case KILN_UI_TONE_INFO: return KILN_UI_TOKEN_INFO;
        case KILN_UI_TONE_WARN: return KILN_UI_TOKEN_WARN;
        case KILN_UI_TONE_BAD: return KILN_UI_TOKEN_BAD;
        default: return KILN_UI_TOKEN_SUB;
    }
}
// A badge's ground: the tone at 9 % over the badge colour; its edge: the tone at 38 % (the mock's color-mix).
inline uint32_t badge_ground(uint32_t badge, uint32_t tone) { return mix(badge, tone | 0xffu, 0.09f) | 0xffu; }
inline uint32_t badge_edge(uint32_t tone) { return alpha_times(tone, 0.38f); }

// ---- hints ----
// The keyboard legend of an action (empty: no key of its own).
inline const char* hint_key(uint32_t action) {
    switch (action) {
        case KILN_UI_HINT_CONFIRM: return "Enter";
        case KILN_UI_HINT_BACK: return "Esc";
        case KILN_UI_HINT_SEARCH: return "Ctrl+F";
        case KILN_UI_HINT_PREV: return "Q";
        case KILN_UI_HINT_NEXT: return "E";
        case KILN_UI_HINT_MOVE: return "Arrows";
        case KILN_UI_HINT_SCROLL: return "Wheel";
        case KILN_UI_HINT_MENU: return "Insert";
        case KILN_UI_HINT_VIEW: return "Tab";
        default: return "";
    }
}
// The words a pad glyph falls back to when the game's art is not there (the button's printed name; positions as the
// game's glyphs: Switch's bottom face button is B).
inline const char* hint_pad_text(uint32_t action, uint32_t family) {
    static const char* const kXbox[] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "D-pad", "R", "Menu", "View"};
    static const char* const kPs[] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "D-pad", "R", "Options", "Create"};
    static const char* const kNx[] = {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "D-pad", "R", "+", "-"};
    if (action >= KILN_UI_HINT_COUNT) return "";
    return family == KILN_UI_PAD_GLYPHS_PLAYSTATION ? kPs[action] : family == KILN_UI_PAD_GLYPHS_SWITCH ? kNx[action] : kXbox[action];
}

// ---- the input snapshot ----
// The family hints draw: the player's choice, else the input layer's detection, else Xbox.
inline uint32_t resolve_glyphs(uint32_t setting, uint32_t detected) {
    if (setting >= KILN_UI_PAD_GLYPHS_XBOX && setting <= KILN_UI_PAD_GLYPHS_SWITCH) return setting;
    if (detected >= KILN_UI_PAD_GLYPHS_XBOX && detected <= KILN_UI_PAD_GLYPHS_SWITCH) return detected;
    return KILN_UI_PAD_GLYPHS_XBOX;
}
// What input() answers: the input layer's last snapshot (published.frame != 0), else the defaults (keyboard, nothing
// held), with the player's glyph setting applied.
inline KilnUiWidgetsInput snapshot(const KilnUiWidgetsInput* published, uint32_t setting) {
    KilnUiWidgetsInput in{};
    if (published && published->frame) in = *published;
    else in.device = KILN_UI_DEVICE_KEYBOARD;
    in.size = sizeof in;
    if (setting > KILN_UI_PAD_GLYPHS_SWITCH) setting = KILN_UI_PAD_GLYPHS_AUTO;
    in.glyph_setting = setting;
    in.glyphs = resolve_glyphs(setting, published && published->frame ? published->glyphs : 0);
    if (in.device > KILN_UI_DEVICE_GAMEPAD) in.device = KILN_UI_DEVICE_KEYBOARD;
    return in;
}

}  // namespace kui::wstate
