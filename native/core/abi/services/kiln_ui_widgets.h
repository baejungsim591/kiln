/* SPDX-License-Identifier: MIT
 * kiln.ui.widgets v1 (native/services/ui, client only; experimental since 0.2.0-dev.32.2, KILNX033): the game-look widget
 * set of Kiln's redesigned UI (the approved design "Kiln in Embervale", plate 13 "Default components"), drawn by Kiln in
 * Dear ImGui with the game's own art, type and sounds through kiln.ui.theme (kiln_ui_theme.h). Kiln.Ui's pages, managed
 * mods (UiDraw.ActionButton, Toggle, ValueSlider, ...) and native plugins share this one implementation, which keeps each
 * widget's state (hover and press animation, sounds, focus, an edit in progress) by its ImGui id.
 *
 * Every widget:
 * - draws at the cursor of the current window and advances the layout like an ImGui item (place() puts the next one in a
 *   rectangle instead; kiln.ui's set_next_item_width sets the next one's width);
 * - has the six states of plate 13: normal, hover (a 100 ms highlight and back glow), pressed (70 ms, 1 unit of travel),
 *   focused (a 2-unit gold outline 3 units out; rows and cards: a cream fill with dark ink and the gold outline),
 *   disabled (KILN_UI_W_DISABLED: 0.48 alpha, skipped by keyboard and pad navigation), error (KILN_UI_W_ERROR or a
 *   non-empty `error`: a 1-unit red edge, and the `error` text as a message line under the control);
 * - plays its sounds (hover, click or confirm, toggle, slider step, focus move) through kiln.ui.theme, so the player's
 *   sound switch and the game's cooldowns apply; animates by the theme's motion tokens (none with reduced motion);
 * - takes its colours, sizes and type from the tokens in effect (kiln.ui.theme push_tokens / UiDraw.TokenOverride), its
 *   sizes in UI units times the theme's scale (inside a kiln.ui.chrome window drawn at another scale, "Match the game's
 *   UI scale" off: the window's, its scale_here, since 0.2.0-dev.32.17); the game's art when it is loaded, a flat drawing
 *   when it is not;
 * - returns KILN_UI_W_* result bits (0 when it was not drawn).
 *
 * Every drawing call is for a frame callback (KilnUiFrameFn) inside a window or a child; elsewhere it draws nothing and
 * answers 0 / false. Texts are UTF-8 KilnStr (ImGui id rules for ids: "##" hides the rest, ids are scoped by push_id).
 * Check header.size >= offsetof(KilnUiWidgetsApi, member) + sizeof(void*) before calling a member added after v1's.
 * Guide: docs/kiln/ui.md "Game-look widgets (experimental)".
 */
#ifndef KILN_UI_WIDGETS_H
#define KILN_UI_WIDGETS_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_UI_WIDGETS_SERVICE "kiln.ui.widgets"
#define KILN_UI_WIDGETS_VERSION 1u

/* Result bits every widget returns. */
enum {
    KILN_UI_W_CLICKED = 1u << 0,        /* activated: clicked, or A / Enter / Space while focused */
    KILN_UI_W_CHANGED = 1u << 1,        /* its value changed this frame (a toggle, a slider step, a choice, a typed letter) */
    KILN_UI_W_HOVERED = 1u << 2,        /* the pointer is over it */
    KILN_UI_W_FOCUSED = 1u << 3,        /* it has keyboard or pad focus */
    KILN_UI_W_ACTIVE = 1u << 4,         /* held: a press in progress, a slider drag, a field being typed in, a list open */
    KILN_UI_W_GESTURE_BEGIN = 1u << 5,  /* a gesture starts: a slider drag, a held key, typing in a field (one Undo step) */
    KILN_UI_W_GESTURE_END = 1u << 6,    /* ... and ends (the value the gesture leaves is the one to save) */
    KILN_UI_W_SUBMITTED = 1u << 7,      /* Enter in a text or search field, or a slider's typed value committed */
    KILN_UI_W_CANCELLED = 1u << 8,      /* Esc / B: an edit dropped, a drop-down closed without a choice, an empty search left */
};

/* Flags in (the `flags` argument of every widget). */
enum {
    KILN_UI_W_DISABLED = 1u << 0,       /* drawn at 0.48 alpha, takes no input, skipped by navigation */
    KILN_UI_W_ERROR = 1u << 1,          /* the error state (also implied by a non-empty `error`) */
    KILN_UI_W_DEFAULT_FOCUS = 1u << 2,  /* takes keyboard / pad focus when its window appears (a dialog's safe choice) */
    KILN_UI_W_SELECTED = 1u << 3,       /* tabs, rows, cards, slots: the selected one (the subdued band, kept while focus moves) */
    KILN_UI_W_COMPACT = 1u << 4,        /* the smaller size (dense forms, tool windows) */
    KILN_UI_W_INLINE = 1u << 5,         /* info_tip: drawn in the layout at the cursor (an inspector line), not as a hover pop-up */
    KILN_UI_W_NO_FIND_KEYS = 1u << 6,   /* search: Ctrl+F and Y / Triangle do not focus this field */
};

/* button kinds */
enum {
    KILN_UI_BUTTON_PRIMARY = 0,         /* the main action: the game's pointed stone with its gold ornament and cream label */
    KILN_UI_BUTTON_SECONDARY = 1,       /* the square-ended plain stone (Settings, Undo, Cancel) */
    KILN_UI_BUTTON_DESTRUCTIVE = 2,     /* the red stone (Remove, Reset): a dialog opens with focus on the safe choice */
    KILN_UI_BUTTON_DESTRUCTIVE_PLAIN = 3, /* the square-ended red stone (a destructive secondary action) */
};

/* tones (badge, list rows): each is a colour token, a glyph and the words given */
enum {
    KILN_UI_TONE_NEUTRAL = 0,           /* Off, idle (SUB) */
    KILN_UI_TONE_OK = 1,                /* On, Ready (OK, a diamond) */
    KILN_UI_TONE_INFO = 2,              /* information (INFO, a ring) */
    KILN_UI_TONE_WARN = 3,              /* Needs restart, Modified (WARN, a triangle) */
    KILN_UI_TONE_BAD = 4,               /* Error, Failed (BAD, a cross) */
};

/* panel_begin styles */
enum {
    KILN_UI_PANEL_PLAIN = 0,            /* the opaque reading surface with its edge */
    KILN_UI_PANEL_FRAMED = 1,           /* the detail frame: the surface, the ring pattern and the game's ornamented frame */
    KILN_UI_PANEL_BOOK = 2,             /* the list book: the list surface's gradient, a quiet frame */
};

/* hint actions: what a key cap / pad glyph stands for. The glyph follows the device the player used last (input()):
 * keyboard legends (or KilnUiHint.key), or the pad family's face buttons. */
enum {
    KILN_UI_HINT_CONFIRM = 0,           /* A / Cross; Enter */
    KILN_UI_HINT_BACK = 1,              /* B / Circle; Esc */
    KILN_UI_HINT_ALT = 2,               /* X / Square (a mod's Settings, clear a search); no default key */
    KILN_UI_HINT_SEARCH = 3,            /* Y / Triangle; Ctrl+F */
    KILN_UI_HINT_PREV = 4,              /* LB / L1; Q (the previous section) */
    KILN_UI_HINT_NEXT = 5,              /* RB / R1; E (the next section) */
    KILN_UI_HINT_LT = 6,                /* LT / L2 */
    KILN_UI_HINT_RT = 7,                /* RT / R2 */
    KILN_UI_HINT_MOVE = 8,              /* D-pad / left stick; arrow keys */
    KILN_UI_HINT_SCROLL = 9,            /* right stick; mouse wheel */
    KILN_UI_HINT_MENU = 10,             /* Menu / Options; Insert (the Kiln menu) */
    KILN_UI_HINT_VIEW = 11,             /* View / Create; Tab */
    KILN_UI_HINT_COUNT = 12,
};

/* KilnUiWidgetsInput.device */
enum {
    KILN_UI_DEVICE_KEYBOARD = 0,        /* keyboard and mouse (the default until a pad is used) */
    KILN_UI_DEVICE_GAMEPAD = 1,
};

/* controller glyph families (KilnUiWidgetsInput.glyphs / glyph_setting, set_glyphs; kiln_ui.h's KILN_UI_GLYPHS_* are font glyphs) */
enum {
    KILN_UI_PAD_GLYPHS_AUTO = 0,            /* the setting only: detect (the game's own choice, Steam Input), else Xbox */
    KILN_UI_PAD_GLYPHS_XBOX = 1,
    KILN_UI_PAD_GLYPHS_PLAYSTATION = 2,
    KILN_UI_PAD_GLYPHS_SWITCH = 3,
};

/* KilnUiWidgetsInput.flags */
enum {
    KILN_UI_INPUT_LIVE = 1u,            /* filled by kiln.ui's input layer this frame (0: the defaults: keyboard, no pad) */
    KILN_UI_INPUT_PAD_CONNECTED = 2u,   /* a controller is connected */
    KILN_UI_INPUT_POINTER_MOVED = 4u,   /* the mouse pointer moved this frame */
    KILN_UI_INPUT_TEXT_ACTIVE = 8u,     /* a text field has the keyboard */
};

/* KilnUiWidgetsInput.pad_held: controller buttons held now */
enum {
    KILN_UI_PAD_A = 1u << 0, KILN_UI_PAD_B = 1u << 1, KILN_UI_PAD_X = 1u << 2, KILN_UI_PAD_Y = 1u << 3,
    KILN_UI_PAD_LB = 1u << 4, KILN_UI_PAD_RB = 1u << 5, KILN_UI_PAD_LT = 1u << 6, KILN_UI_PAD_RT = 1u << 7,
    KILN_UI_PAD_UP = 1u << 8, KILN_UI_PAD_DOWN = 1u << 9, KILN_UI_PAD_LEFT = 1u << 10, KILN_UI_PAD_RIGHT = 1u << 11,
    KILN_UI_PAD_START = 1u << 12, KILN_UI_PAD_BACK = 1u << 13, KILN_UI_PAD_LSTICK = 1u << 14, KILN_UI_PAD_RSTICK = 1u << 15,
};

/* input: the input facts the widgets read (the last device, the glyph family, the triggers and the right stick).
 * kiln.ui's input layer fills it once per overlay frame; before it does (or on a build without it) the defaults say
 * keyboard, Xbox glyphs, nothing held. */
typedef struct KilnUiWidgetsInput {
    uint32_t size;          /* sizeof(KilnUiWidgetsInput) */
    uint32_t device;        /* KILN_UI_DEVICE_*: the device the player used last */
    uint32_t glyphs;        /* KILN_UI_PAD_GLYPHS_XBOX / _PLAYSTATION / _SWITCH: the pad family hints draw (never AUTO) */
    uint32_t glyph_setting; /* the player's choice (set_glyphs), KILN_UI_PAD_GLYPHS_*; AUTO by default */
    uint32_t flags;         /* KILN_UI_INPUT_* */
    float left_trigger;     /* 0..1 */
    float right_trigger;    /* 0..1 */
    float right_stick_x;    /* -1..1 after the dead zone */
    float right_stick_y;    /* -1..1 after the dead zone, up positive */
    uint32_t pad_held;      /* KILN_UI_PAD_* held now */
    uint64_t frame;         /* the overlay frame this snapshot is of (0: never filled) */
    uint64_t device_frame;  /* the overlay frame `device` last changed */
    uint32_t reserved[8];
} KilnUiWidgetsInput;       /* 88 bytes */

/* state: the widget drawn last (any widget of this service; after list_end: the list) */
typedef struct KilnUiWidgetState {
    uint32_t size;          /* sizeof(KilnUiWidgetState) */
    uint32_t result;        /* its KILN_UI_W_* result bits (HOVERED, FOCUSED, ACTIVE, ...) */
    float x0, y0, x1, y1;   /* its rectangle, screen pixels (without the error line) */
    uint32_t id;            /* its ImGui id (0: no id, a passive widget) */
    uint32_t flags;         /* the KILN_UI_W_* flags it was drawn with */
    uint32_t reserved[4];
} KilnUiWidgetState;        /* 48 bytes */

/* list_begin / list_end: a virtualised scroll list (the Mods library, the Settings directory). */
enum {  /* KilnUiListState.request: in, cleared by list_begin */
    KILN_UI_LIST_REQ_TOP = 1u,          /* the search or a filter changed: start at the first row (and select it) */
    KILN_UI_LIST_REQ_REVEAL = 2u,       /* scroll `selected` fully into view */
};
enum {  /* KilnUiListState.flags: out */
    KILN_UI_LIST_SELECTION_MOVED = 1u,  /* `selected` changed this frame (arrows, a click, free scrolling): refresh the detail */
    KILN_UI_LIST_SCROLLED = 2u,         /* the list moved this frame */
    KILN_UI_LIST_AT_TOP = 4u,           /* the first row's top is in view (no fade at the top cut) */
    KILN_UI_LIST_AT_BOTTOM = 8u,        /* the last row's bottom is in view (no fade at the bottom cut) */
    KILN_UI_LIST_FITS = 16u,            /* every row fits: no rail */
    KILN_UI_LIST_FOCUSED = 32u,         /* the list has keyboard or pad focus */
};
typedef struct KilnUiListState {
    uint32_t size;          /* sizeof(KilnUiListState) */
    uint32_t request;       /* in: KILN_UI_LIST_REQ_*, cleared by list_begin */
    int32_t selected;       /* in/out: the selected row, -1 none. Arrows, D-pad and left stick move it one row and keep it
                               fully visible; free scrolling (wheel, right stick, the thumb) that carries it over a cut edge
                               selects the nearest fully visible row */
    int32_t first, last;    /* out: the rows intersecting the viewport (partly visible ones included), first..last
                               inclusive, -1 when none: draw these (list_row) between list_begin and list_end. "first + 1 -
                               last + 1 of count" is the design's range counter ("12-19 of 46") */
    int32_t first_full, last_full; /* out: the fully visible rows */
    uint32_t count;         /* out: the row count list_begin had */
    uint32_t flags;         /* out: KILN_UI_LIST_* */
    float scroll;           /* out: the scroll offset, UI units (kept per id across frames and sections) */
    float scroll_max;       /* out: its largest value, UI units */
    float row_height;       /* out: one row, pixels */
    /* 0.2.0-dev.32.23 (zero before it: no captions) */
    const uint32_t* captions; /* in: the rows that are section captions (list_row with KILN_UI_ROW_CAPTION), ascending;
                                 NULL: none. The arrows, the d-pad, the left stick, free scrolling and REQ_TOP never select
                                 one: they step over it to the next row (back, at the list's end) */
    uint32_t caption_count; /* in: how many */
    uint32_t reserved[3];
} KilnUiListState;          /* 72 bytes */

/* list_row: a library row (82 units: the icon at 56 units, the name, a subtitle, a right-aligned trailing text and a
 * state badge). */
enum {  /* KilnUiRow.row_flags */
    KILN_UI_ROW_CHEVRON = 1u,           /* a ">" at the right end: the row opens something */
    KILN_UI_ROW_SMALL_ICON = 2u,        /* the icon at text height (plate 13's list row), not the 56-unit slot */
    KILN_UI_ROW_CAPTION = 4u,           /* 0.2.0-dev.32.23: a section caption in a list (the divider's look: the title in
                                           gold capitals, the diamond-tipped rule, the trailing words muted at its right
                                           end, at the row's foot), no item: never focused, selected or clicked. Name its
                                           row in KilnUiListState.captions. An older kiln.ui draws a plain row */
};
typedef struct KilnUiRow {
    uint32_t size;          /* sizeof(KilnUiRow) */
    uint32_t tone;          /* KILN_UI_TONE_* of the badge */
    KilnHandle icon;        /* a kiln.ui image (a mod icon, the default emblem, a game art image); 0: none */
    KilnStr title;          /* the name */
    KilnStr subtitle;       /* the second line (author and engine); empty: one line */
    KilnStr trailing;       /* right-aligned text (the installed version); empty: none */
    KilnStr badge;          /* the state words (On, Off, Error, Needs restart); empty: no badge */
    KilnStr error;          /* the message line under the row in the error state */
    uint32_t row_flags;     /* KILN_UI_ROW_* */
    float height_units;     /* 0: the list's row height (outside a list: the library row, 82 units) */
    uint32_t reserved[4];
} KilnUiRow;                /* 120 bytes */

/* card: an image, a caps caption over a title, a subtitle (plate 13's card) */
typedef struct KilnUiCard {
    uint32_t size;          /* sizeof(KilnUiCard) */
    uint32_t card_flags;    /* 0 */
    KilnHandle image;       /* a kiln.ui image; 0: none */
    KilnStr caption;        /* the small caps caption ("WORLD"); empty: none */
    KilnStr title;
    KilnStr subtitle;       /* empty: none */
    KilnStr error;          /* the message line under the card in the error state */
    float width_units;      /* 0: fits its content; < 0: the available width */
    float height_units;     /* 0: fits its content */
    uint32_t reserved[4];
} KilnUiCard;               /* 104 bytes */

/* hint_bar / hint: an action's key cap or pad glyph and its words ("A Select", "B Back") */
typedef struct KilnUiHint {
    uint32_t action;        /* KILN_UI_HINT_* */
    uint32_t flags;         /* KILN_UI_W_DISABLED: shown dimmed */
    KilnStr label;          /* the words */
    KilnStr key;            /* the keyboard legend: "+" separates caps ("Ctrl+F" is [Ctrl][F]); an arrow (U+2190..2193)
                               is drawn as an arrow cap (the game's font has none). Empty: the action's default (Move and
                               Scroll: [↑][↓]) */
} KilnUiHint;               /* 40 bytes */

/* item_slot_look (added in 0.2.0-dev.32.9): item_slot's look, drawn only. The states item_slot takes from input come in
 * KilnUiSlotLook.look instead. */
enum {  /* KilnUiSlotLook.look */
    KILN_UI_SLOT_HOVERED = 1u << 0,     /* the pointer is over it: the hover glow, the slot a little brighter */
    KILN_UI_SLOT_PRESSED = 1u << 1,     /* held: the press travel, darker, the pressed line along its bottom */
    KILN_UI_SLOT_FOCUSED = 1u << 2,     /* the focus outline (give it only while keyboard or pad navigation shows) */
    KILN_UI_SLOT_SELECTED = 1u << 3,    /* the chosen slot: its own gold outline, kept while focus moves */
    KILN_UI_SLOT_DISABLED = 1u << 4,    /* 0.48 alpha, greyed; no hover or press look */
};
typedef struct KilnUiSlotLook {
    uint32_t size;          /* sizeof(KilnUiSlotLook) */
    uint32_t look;          /* KILN_UI_SLOT_* */
    float x0, y0, x1, y1;   /* the slot, screen pixels */
    KilnHandle image;       /* a kiln.ui image in it (an item icon, as item_slot draws it); 0: empty */
    uint32_t rarity_rgba;   /* its shape and outline tinted (0xRRGGBBAA, as item_slot); 0: the plain slot */
    uint32_t reserved0;     /* 0 */
    KilnStr corner;         /* a count or a short word on a dark plate in the bottom right corner ("12", "1.2k"); empty: none */
    uint32_t reserved[4];
} KilnUiSlotLook;           /* 72 bytes */

/* slider_map (added in 0.2.0-dev.32.23): one point of a slider's value <-> track mapping. The track's position `at` (0 at
 * the left end, 1 at the right) shows `value`; between two points the slider is linear. */
typedef struct KilnUiSliderKnot {
    float at;               /* 0..1, increasing from point to point (the first 0, the last 1) */
    float value;            /* increasing from point to point (the first is the slider's least value, the last its most) */
} KilnUiSliderKnot;         /* 8 bytes */
enum { KILN_UI_SLIDER_KNOTS_MAX = 64 };

typedef struct KilnUiWidgetsApi {
    KilnServiceHeader header; /* { sizeof(KilnUiWidgetsApi), KILN_UI_WIDGETS_VERSION } */

    /* ---- layout, state, input ---- */

    /* place: the next widget of this service fills this rectangle (screen pixels) instead of going at the cursor (a
     *   page that lays out by hand); the cursor does not move. Only for the next widget, in the same window and frame (one
     *   not used by then is dropped); outside a frame callback it does nothing. */
    void(KILN_CALL* place)(float x0, float y0, float x1, float y1);
    /* state: the widget drawn last (KilnUiWidgetState; set out->size first). INVALID_ARGUMENT: NULL or too small;
     *   UNAVAILABLE: outside a frame callback. */
    KilnResult(KILN_CALL* state)(KilnUiWidgetState* out);
    /* input: this frame's input facts (KilnUiWidgetsInput; set out->size first). Any thread. */
    KilnResult(KILN_CALL* input)(KilnUiWidgetsInput* out);
    /* set_glyphs: the player's controller glyph setting (KILN_UI_PAD_GLYPHS_*). Kiln.Ui's call (Settings -> Kiln); refused
     *   for native plugins (UNAVAILABLE). Any thread. */
    KilnResult(KILN_CALL* set_glyphs)(uint32_t family);

    /* ---- controls ---- */

    /* button: a KILN_UI_BUTTON_* with `label` (the UI_BUTTON type style). width_units: 0 fits the label (at least the
     *   design's 170 units, COMPACT less), < 0 the available width. CLICKED on release over it or A / Enter. */
    uint32_t(KILN_CALL* button)(KilnStr id, KilnStr label, uint32_t kind, float width_units, uint32_t flags,
                                KilnStr error);
    /* toggle: the game's switch art and `label` after it (empty: the state's word, "On" / "Off"; Kiln.Ui passes them in
     *   the player's language). A click, A or Enter flips *value: CHANGED (sound TOGGLE). */
    uint32_t(KILN_CALL* toggle)(KilnStr id, KilnStr label, bool* value, uint32_t flags, KilnStr error);
    /* check: a check box and `label`. A click, A or Enter flips *value: CHANGED. */
    uint32_t(KILN_CALL* check)(KilnStr id, KilnStr label, bool* value, uint32_t flags, KilnStr error);
    /* slider: a track from min to max in steps of `step` (0: continuous), the knob, and the value as text after it.
     *   format: one printf conversion of a float with any words around it ("%.0f m"); empty: "%g" at the step's digits.
     *   label: drawn before the track; empty: none.
     *   Drag: CHANGED as it moves, one GESTURE_BEGIN ... GESTURE_END for the whole drag (one Undo). Left / right (keys,
     *   D-pad) one step; LT / RT held ten steps. The mouse wheel over the slider changes it by one step only while the
     *   pointer has rested on it (no pointer motion for 120 ms) and the scroll region around it has not scrolled for
     *   200 ms, so a page scrolled past it never changes it; otherwise the wheel scrolls the page. Clicking the value
     *   text (or Enter / A on a focused slider's value) opens it as a number field: Enter commits (SUBMITTED, clamped
     *   to the range, snapped to the step), Esc / B cancels (CANCELLED). Sound SLIDER per step. */
    uint32_t(KILN_CALL* slider)(KilnStr id, KilnStr label, float* value, float min, float max, float step,
                                KilnStr format, uint32_t flags, KilnStr error);
    /* dropdown: the chosen one of `choices` in a sunken box with a chevron; a click, A or Enter opens the list in the
     *   game's pop-up box (the current choice marked), a choice sets *index (CHANGED), Esc / B closes it (CANCELLED).
     *   *index outside 0..count-1: shown empty. */
    uint32_t(KILN_CALL* dropdown)(KilnStr id, KilnStr label, int32_t* index, const KilnStr* choices, uint32_t count,
                                  uint32_t flags, KilnStr error);
    /* text_field: a sunken single-line field editing `buffer` (UTF-8, NUL-terminated, `capacity` bytes with the NUL).
     *   placeholder: shown in italics while it is empty. CHANGED per edit, SUBMITTED on Enter, CANCELLED on Esc / B (the
     *   text goes back to what it was when the edit began: CHANGED too if that differs); GESTURE_BEGIN / _END around an
     *   editing session (one Undo). label: drawn before it; empty: none. */
    uint32_t(KILN_CALL* text_field)(KilnStr id, KilnStr label, char* buffer, size_t capacity, KilnStr placeholder,
                                    uint32_t flags, KilnStr error);
    /* search: a text field with the magnifier, and an "X" inside its right end while it holds a term: one click on the
     *   X erases the term (CHANGED). Keyboard: Esc on a focused field that holds a term clears it (CHANGED), Esc on an
     *   empty one leaves it (CANCELLED). Pad: X / Square while it is focused clears it. Ctrl+F and Y / Triangle focus it
     *   (the first search drawn in a frame; KILN_UI_W_NO_FIND_KEYS opts out). SUBMITTED on Enter. */
    uint32_t(KILN_CALL* search)(KilnStr id, char* buffer, size_t capacity, KilnStr placeholder, uint32_t flags,
                                KilnStr error);
    /* tabs: `labels` as letter-spaced capitals (UI_TAB) over a rule; the chosen one in ink with the gold rule under it.
     *   A click, or left / right while focused, sets *selected: CHANGED (sound TAB). */
    uint32_t(KILN_CALL* tabs)(KilnStr id, const KilnStr* labels, uint32_t count, int32_t* selected, uint32_t flags,
                              KilnStr error);
    /* divider: a section caption in gold capitals, the diamond-tipped rule, and `trailing` (muted, right) after it;
     *   empty caption: the rule alone. */
    void(KILN_CALL* divider)(KilnStr caption, KilnStr trailing);
    /* value_row: a key / value pair (the key in SUB on the left, the value right-aligned) over a hairline. */
    uint32_t(KILN_CALL* value_row)(KilnStr key, KilnStr value, uint32_t flags);
    /* badge: a state badge: the tone's glyph and `text` in the tone's colour on a tinted ground with a 38 % edge. */
    uint32_t(KILN_CALL* badge)(KilnStr text, uint32_t tone, uint32_t flags);
    /* hint: one key cap or pad glyph for `action` (the last-used device's) and `label` after it. CLICKED: clicked with
     *   the mouse (a hint is also a button for mouse players). */
    uint32_t(KILN_CALL* hint)(uint32_t action, KilnStr label);
    /* info_tip: the design's tooltip (the pop-up surface, a gold-brown edge and a tail) with `text`, shown over the
     *   widget drawn last while it is hovered or focused; KILN_UI_W_INLINE: drawn in the layout at the cursor instead
     *   (an inspector line). */
    uint32_t(KILN_CALL* info_tip)(KilnStr text, uint32_t flags, KilnStr error);
    /* focus_ring: the focus outline (FOCUS_WIDTH in GOLD, FOCUS_OFFSET out) around a rectangle, screen pixels: for rows
     *   a page draws by hand. */
    void(KILN_CALL* focus_ring)(float x0, float y0, float x1, float y1);
    /* panel_begin: a child region drawn as a KILN_UI_PANEL_* (body, pattern, frame), width / height in UI units (0: the
     *   available space; < 0: the available space less that much). True: draw its contents, then panel_end. False:
     *   nothing to draw, do not call panel_end. Panels nest. */
    bool(KILN_CALL* panel_begin)(KilnStr id, uint32_t style, float width_units, float height_units);
    void(KILN_CALL* panel_end)(void);

    /* ---- lists ---- */

    /* list_begin: a virtualised scroll list of `count` rows of `row_units` UI units filling the space left in the
     *   current window or panel: the game's gold thumb on its dark rail (a 36-unit shortest thumb; hidden when every row
     *   fits), 17-unit fades at a cut edge, wheel and right stick scroll continuously, arrows / D-pad one row (see
     *   KilnUiListState). True: draw the rows state->first..last with list_row (or by hand), then list_end; false
     *   (nothing to draw): do not call list_end. The position is kept per id. */
    bool(KILN_CALL* list_begin)(KilnStr id, uint32_t count, float row_units, KilnUiListState* state);
    void(KILN_CALL* list_end)(KilnUiListState* state);
    /* list_row: a KilnUiRow at the cursor (in a list: the next row's place). KILN_UI_W_SELECTED: the selected band. A
     *   click or A selects / opens it: CLICKED. */
    uint32_t(KILN_CALL* list_row)(KilnStr id, const KilnUiRow* row, uint32_t flags);
    /* card: a KilnUiCard. CLICKED on a click or A. */
    uint32_t(KILN_CALL* card)(KilnStr id, const KilnUiCard* card, uint32_t flags);
    /* item_slot: the game's item slot (shape and outline masks) tinted by `rarity_rgba` (0xRRGGBBAA; 0: the plain slot)
     *   with an image in it (a kiln.ui image, an item icon; 0: empty). CLICKED on a click or A. */
    uint32_t(KILN_CALL* item_slot)(KilnStr id, KilnHandle image, uint32_t rarity_rgba, uint32_t flags, KilnStr error);
    /* meter: a progress bar (the game's loading-bar art, else flat) filled to `fraction` (0..1) with `label` after it
     *   ("3 / 6"; empty: none). */
    uint32_t(KILN_CALL* meter)(KilnStr id, float fraction, KilnStr label, uint32_t flags, KilnStr error);
    /* hint_bar: a row of hints (the shell's footer, a dialog's foot), each the last-used device's key caps or pad glyph and its
     *   words. At the cursor the row starts there; placed (place()), it is right-aligned in the rectangle and centred in its
     *   height, like the game's own hint bar. A hint with an empty label belongs to the hint after it (3 units between
     *   them instead of 26): (PREV, "") + (NEXT, "Sections") reads [Q][E] Sections, [LB][RB] Sections. Answers the index
     *   of a hint clicked with the mouse this frame, else -1. */
    int32_t(KILN_CALL* hint_bar)(const KilnUiHint* hints, uint32_t count);

    /* ---- added in 0.2.0-dev.32.9: check header.size first ---- */

    /* item_slot_look: item_slot's look over the rectangle of `look` (KilnUiSlotLook), drawn only: no ImGui item (no id,
     *   input, navigation or sound) and the layout and the cursor untouched. For slots whose clicks, drags and drops the
     *   page handles itself (its own hit area gives the states). item_slot draws through the same code; a corner plate
     *   is this call's only addition. Nothing for NULL, a size below sizeof(KilnUiSlotLook), an empty rectangle or
     *   outside a frame callback. */
    void(KILN_CALL* item_slot_look)(const KilnUiSlotLook* look);
    /* hint_bar_size: the size in pixels hint_bar draws `hints` with at the cursor (every hint, the last-used device's key
     *   caps or glyphs, the words), so a page can size the rest of its foot and place() the bar in what is left (placed
     *   narrower, the bar drops whole hints from its start). 0, 0 for no hints or outside a frame callback; width or
     *   height may be NULL. */
    void(KILN_CALL* hint_bar_size)(const KilnUiHint* hints, uint32_t count, float* width, float* height);

    /* ---- added in 0.2.0-dev.32.23: check header.size first ---- */

    /* slider_map: slider with a non-linear track (a log scale, a piecewise one): `knots` (2..KILN_UI_SLIDER_KNOTS_MAX
     *   points, KilnUiSliderKnot) say which value each place of the track shows; the slider runs from the first point's
     *   value to the last's. Everything else as slider: the drag follows the mapping, the value is snapped to `step`
     *   (0: none) and typed in values; left / right and the d-pad move the knob 1 % of the track (10 % with LT / RT held),
     *   at least one step, as does a wheel notch. Points that are not increasing (or not finite, or too few or many) draw
     *   the linear slider between the first and the last value. */
    uint32_t(KILN_CALL* slider_map)(KilnStr id, KilnStr label, float* value, const KilnUiSliderKnot* knots, uint32_t count, float step,
                                    KilnStr format, uint32_t flags, KilnStr error);
    /* show_focus: the keyboard and controller focus shows now (the gold outline on the focused widget, as after a d-pad or
     *   arrow press), until the pointer moves: for a window that takes the focus on a key or button press of its own (a
     *   panel beside the game's crafting screen). Frame callbacks only; nothing in a window without navigation. */
    void(KILN_CALL* show_focus)(void);
} KilnUiWidgetsApi;

#ifdef __cplusplus
static_assert(sizeof(KilnUiWidgetsInput) == 88, "KilnUiWidgetsInput is 88 bytes");
static_assert(sizeof(KilnUiWidgetState) == 48, "KilnUiWidgetState is 48 bytes");
static_assert(sizeof(KilnUiListState) == 72, "KilnUiListState is 72 bytes");
static_assert(sizeof(KilnUiRow) == 120, "KilnUiRow is 120 bytes");
static_assert(sizeof(KilnUiCard) == 104, "KilnUiCard is 104 bytes");
static_assert(sizeof(KilnUiHint) == 40, "KilnUiHint is 40 bytes");
static_assert(sizeof(KilnUiSlotLook) == 72, "KilnUiSlotLook is 72 bytes");
static_assert(sizeof(KilnUiSliderKnot) == 8, "KilnUiSliderKnot is 8 bytes");
#endif

#ifdef __cplusplus
}
#endif
#endif
