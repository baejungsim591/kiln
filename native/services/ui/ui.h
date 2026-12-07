// SPDX-License-Identifier: MIT
// kiln.ui internals shared by ui.cpp (service, frame, drawing table), vk.cpp (Vulkan interception + rendering) and
// input.cpp (game window input). See native/core/abi/services/kiln_ui.h and docs/re/client-render.md.
#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "kiln_api.h"
#include "overlay_mode.h"
#include "services/kiln_render.h"
#include "services/kiln_ui.h"
#include "services/kiln_ui_input.h"
#include "services/kiln_ui_widgets.h"

namespace kui {

// Snapshots hold this state, not a bare callback. Unsubscribe cancels queued calls and waits for an in-flight call
// before the plugin may unload. A callback may unsubscribe itself (the gate is recursive).
struct CallbackLifetime {
    // A recursive gate alone cannot distinguish self-unsubscribe from a nested callback canceling an outer one.
    // Keep the invocation stack so the latter cannot claim that the still-running outer call has drained.
    struct Invocation {
        CallbackLifetime* state;
        Invocation* outer;
        inline static thread_local Invocation* current = nullptr;
        explicit Invocation(CallbackLifetime* s) : state(s), outer(current) { current = this; }
        ~Invocation() { current = outer; }
        Invocation(const Invocation&) = delete;
        Invocation& operator=(const Invocation&) = delete;
    };
    std::recursive_mutex gate;
    std::atomic<bool> active{true};
    std::unique_lock<std::recursive_mutex> drain(bool nonblocking = false) {
        std::unique_lock lock(gate, std::defer_lock);
        if (nonblocking && Invocation::current) {
            for (auto* i = Invocation::current->outer; i; i = i->outer)
                if (i->state == this) return lock;
        }
        if (nonblocking && !lock.try_lock()) return lock;
        if (!nonblocking) lock.lock();
        return lock;
    }
};

// The kiln.ui callback running on this thread (null outside one): unsubscribe does not wait from inside a callback.
extern thread_local CallbackLifetime* t_callback;

// ---- owner_retire.cpp (bugs-1206): what an owner registered with kiln.ui and kiln.render goes when it is revoked ----
// kiln-ui's owner-retiring observer (kiln.hooks subscribe_owner_retiring: the path every Kiln service takes for a revoked
// owner, whether a mod unloading, a plugin whose start failed or a stopped Greeneye generation). It runs on the revoking
// thread and never waits: a call already running ends on its own and none starts after (each dispatch checks `active`
// under the subscription's gate; game-UI snapshots check owner_gone before each call). From then on what the owner asks
// for is refused (KILN_ERR_REVOKED): each subscribe asks owner_gone under its list's mutex, and the observer marks it gone before
// it takes those mutexes, so a subscribe that races the revoke is either refused or removed by it. Owners are never reused.
void owner_retire_attach(const KilnApi* api, KilnOwner owner);  // plugin main, before the services are registered
void KILN_CALL owner_retiring(KilnOwner retiring, void* user);   // the observer (the window-input harness calls it)
struct GoneOwners {
    std::mutex mu;
    std::unordered_set<KilnOwner> owners;
};
inline GoneOwners& gone_owners() {
    static GoneOwners g;
    return g;
}
inline bool owner_gone(KilnOwner owner) {  // any thread; owner 0 never
    if (!owner) return false;
    GoneOwners& g = gone_owners();
    std::lock_guard lk(g.mu);
    return g.owners.count(owner) != 0;
}
// One subscription list's part: the owner's subscriptions switched off and dropped, not waited for (the caller holds the
// list's mutex). A later unsubscribe of one of them answers KILN_ERR_NOT_FOUND.
template <typename List>
size_t retire_owner_subs(List& subs, KilnOwner owner) {
    return std::erase_if(subs, [&](const auto& s) {
        if (!owner || s->owner != owner) return false;
        s->active.store(false, std::memory_order_release);
        return true;
    });
}
void frame_owner_retired(KilnOwner owner);   // ui.cpp: frame callbacks (subscribe_frame)
void keys_owner_retired(KilnOwner owner);    // keys.cpp: key subscribers
void input_owner_retired(KilnOwner owner);   // input.cpp: window-input and pointer-press subscribers
void own_owner_retired(KilnOwner owner);     // input_own.cpp: owning subscribers (their presses are nobody's)
void game_owner_retired(KilnOwner owner);    // game.cpp: screen, UI-tick and frame-tick subscribers, menu entries
void render_owner_retired(KilnOwner owner);  // render.cpp: render-frame demand (kiln.render acquire)
void wheel_owner_retired(KilnOwner owner);   // wheel.cpp: its open wheel closes (no callback)

extern const KilnApi* g_api;
extern KilnOwner g_owner;
void logf(int level, const char* fmt, ...);
// progress.json (kiln.progress v2 `mark`): the main menu, or a start's first world frame, drew. Once per process; any
// later call returns at an atomic test. `what` names it for the log line.
void start_drawn(const char* what);
uint64_t now_ms();

// ---- state (any thread) ----
extern std::atomic<uint32_t> g_demand;       // drawable layers registered by Kiln.Ui (HUD, windows, toasts)
extern std::atomic<uint32_t> g_interactive;  // interactive windows open
extern std::atomic<bool> g_menu_open;
extern std::atomic<uint32_t> g_menu_vk, g_menu_mods;
extern std::atomic<HWND> g_hwnd;             // the game window (from the swapchain's surface)
extern std::atomic<bool> g_text_input;       // ImGui wants text input (last frame)
extern std::atomic<bool> g_want_mouse;       // ImGui wants the mouse (last frame)
extern std::atomic<bool> g_wheel_active;     // a radial wheel is open (wheel.cpp)
extern std::atomic<bool> g_page_capture;     // the Kiln page in the game's main menu is opening or shown (menu_page.cpp)
inline bool wheel_active() { return g_wheel_active.load(std::memory_order_relaxed); }
// The overlay's drawing turned off during this session (vk.cpp: a failed Vulkan submit, a fault, a present queue Kiln
// cannot draw with; ui.cpp overlay_turned_off). Set once, never cleared: from then on nothing of Kiln's captures the
// game's input or asks to draw, and the Mods entry shows the reason as with the drawing off from the start.
extern std::atomic<bool> g_overlay_failed;
inline bool overlay_failed() { return g_overlay_failed.load(std::memory_order_acquire); }
// The overlay draws in this session: its drawing was on at the start and has not turned off since.
inline bool overlay_draws() { return overlay_drawing_on() && !overlay_failed(); }
// Kiln's menu fell back to the game's own Mods rows in this session (since 0.2.0-dev.30.2): it was asked for in the
// overlay and no frame of the overlay was drawn and presented in about a second (overlay_guard.cpp overlay_menu_ask;
// another layer on the game's presents, say). The Mods entry then works as with the drawing off: its caption in the game's
// own menu, g_menu_open its state. Cleared by the next ask once a frame of the overlay was presented since, and when the
// drawing turns off (that state says it all then).
extern std::atomic<bool> g_menu_fell_back;
// Kiln's menu opens in the overlay: the overlay draws and its menu did not fall back.
inline bool menu_in_overlay() { return overlay_draws() && !g_menu_fell_back.load(std::memory_order_relaxed); }
// Kiln's menu is open in the overlay (g_menu_open), not as the Mods entry's caption after the fallback.
inline bool menu_open_in_overlay() {
    return g_menu_open.load(std::memory_order_relaxed) && !g_menu_fell_back.load(std::memory_order_relaxed);
}
// vk.cpp, once, on the present call after the overlay's drawing turned off, outside the overlay's locks: the one log
// line (at `level`: an error for a failure, a warning for a present Kiln cannot draw in), kiln.ui's status, the Mods
// caption, the capability rows and the crash guard (ui.cpp). `reason` is short (the Mods caption and Ui.Status.Error
// carry it), `detail` goes into kiln.log only.
void overlay_turned_off(int level, const char* reason, const char* detail);
const std::string& overlay_off_reason();  // the reason (after overlay_failed() said true), else ""
// overlay_turned_off, with g_overlay_failed set: what the last drawn frame left set lets go of the game's input. ImGui's
// text field flag is not built again (key bindings would take every press for typing: KilnUiKey.text_input), and
// Kiln's menu, no longer shown, is closed (Escape would close it instead of reaching the game; a Keys page that was
// waiting for a key would take the next press). The menu key opens the Mods entry's caption, as with drawing off.
inline void release_input_after_turn_off() {
    g_text_input.store(false);
    g_menu_open.store(false);
    g_menu_fell_back.store(false);
}
inline bool capturing() {
    return overlay_draws() && (menu_open_in_overlay() || g_page_capture.load(std::memory_order_relaxed) ||
           g_interactive.load(std::memory_order_relaxed) > 0 || wheel_active());
}
// Something to draw this frame. The native fallback menu counts too.
extern std::atomic<uint32_t> g_render_demand;  // kiln.render acquire_frames handles (render.cpp)
extern std::atomic<uint32_t> g_footer_demand;  // Kiln's mark next to its line in the main menu's footer (menu_footer.cpp)
extern std::atomic<uint32_t> g_graphics_demand;  // the graphics readout (graphics.cpp)
extern std::atomic<uint32_t> g_chat_completion_demand; // focused native slash-command suggestions (issue #44)
extern std::atomic<uint32_t> g_chat_click_demand;      // clickable Kiln lines in a chat that frees the mouse (chat_click.cpp)
extern std::atomic<uint64_t> g_texture_due_ms;         // kiln.render's next capture (now_ms; UINT64_MAX: none) (render_texture.cpp)
extern std::atomic<uint32_t> g_faces_demand;           // kiln.render's drawable world face batches (faces.cpp)
inline bool texture_capture_due() {
    const uint64_t due = g_texture_due_ms.load(std::memory_order_relaxed);
    return due != UINT64_MAX && now_ms() >= due;
}
inline bool want_draw() {
    return overlay_draws() && (capturing() || g_demand.load(std::memory_order_relaxed) > 0 || g_render_demand.load(std::memory_order_relaxed) > 0 ||
                                    g_footer_demand.load(std::memory_order_relaxed) > 0 || g_graphics_demand.load(std::memory_order_relaxed) > 0 ||
                                    g_chat_completion_demand.load(std::memory_order_relaxed) > 0 ||
                                    g_chat_click_demand.load(std::memory_order_relaxed) > 0 || texture_capture_due() ||
                                    g_faces_demand.load(std::memory_order_relaxed) > 0);
}
bool in_frame();  // the calling thread is inside the overlay frame's callbacks (drawing calls work)

void set_error(const char* fmt, ...);
KilnHandle next_handle();                    // one handle space for every kiln.ui subscription (any thread)
extern std::atomic<uint32_t> g_hover_panels; // Kiln panels that take the mouse only while it is over them

// ---- chat_input_probe.cpp (GitHub issue 44: Up/Down history in the game's chat field) ----
bool chat_input_probe_install();  // game_install: hooks the chat field when chat history (or a diagnostic) is on
void chat_input_frame_end(uintptr_t sys10);  // game's UI thread, focus and native rectangle conversion
void chat_input_log_reset();      // a server/world change retires the panel, its keys and pending field edits
void chat_input_exit();           // on_unload: writes the history file still pending, stops its writer thread
KilnResult chat_completion_io(KilnUiChatCompletion* io);  // internal managed snapshot/selection/replacement, NOT game call
KilnResult chat_search_io(KilnUiChatSearch* io); // internal Ctrl+R search snapshot/mouse selection, NOT a game call
int chat_env_switch(const char* name);            // an environment switch: 1 or 0, else -1 (chat_input_probe.cpp)
bool chat_kiln_json_option(const char* key, bool fallback);  // kiln.json "ui": {key: bool}, read now (chat_setting.h)
long long chat_kiln_json_number(const char* key, long long fallback);  // kiln.json "ui": {key: integer}, read now
// The chat field with typing focus after this UI frame (1 HUD, 2 Social) and its rectangle in overlay pixels; false: none.
// Game's UI thread, after chat_input_frame_end (chat_click.cpp).
bool chat_field_focus(uint32_t* field, float px[4]);
bool chat_field_geometry();  // the chat field's rectangle is followed at all (Tab completion or the history's search on)
// ---- chat_offline.cpp (lane chat-offline: the game's own chat in an offline world) ----
bool chat_offline_install();                       // game_install: feature chat.ui.offline, its three mid hooks
KilnResult chat_offline_io(KilnUiChatSearch* io);  // Kiln.Ui's private ops 4 and 5 on the chat_search slot
bool chat_offline_op(uint32_t operation);          // one of those ops

// ---- chat_rich.cpp (GitHub issue 44 phase 2: Kiln's rich lines in the game's chat) ----
bool chat_rich_install();        // game_install: the two mid hooks in the chat line renderer, unless switched off
void chat_rich_after_frame();    // game's UI thread, after each UI frame: pins, crash guard, the style colours' read
void chat_rich_exit();           // on_unload: the crash guard's marker goes
KilnResult chat_lines_io(KilnUiChatLines* io);  // internal Kiln.Ui RichLine feed and Caps flags, NOT a game call
// chat_lines ops past kiln_ui.h's 1-8 (GitHub #44 leftovers, 0.2.0-dev.32.24; Kiln.Ui only, like the rest of the slot, and
// kept out of the public header as the completion slot's ops 6-9 are): 9 the server's sensitive commands, 10 the chat
// history's state, 11 clear the chat history (chat_input_probe.cpp chat_history_io; Kiln.Ui ChatHistoryNative.cs).
inline constexpr uint32_t kChatLinesSensitive = 9, kChatLinesHistory = 10, kChatLinesHistoryClear = 11;
KilnResult chat_history_io(KilnUiChatLines* io);  // chat_lines ops 9-11 (chat_input_probe.cpp)

// ---- chat_click.cpp (GitHub issue 44 phase 3: clickable Kiln lines in the game's chat; S3.1 geometry and hover) ----
bool chat_click_install();                     // game_install, after chat_rich_install and chat_log_install
void chat_click_after_frame(uintptr_t sys10);  // game's UI thread, after chat_input_frame_end: rectangles, checks, publish
KilnResult chat_click_io(KilnUiChatLines* io); // chat_lines op 5 (rects)
uint32_t chat_click_features();                // KILN_UI_CHAT_FEATURE_CLICK while clickable lines are on
uint32_t chat_click_changes();                 // moves whenever chat_click_features() changes

// ---- chat_log.cpp (GitHub issue 44 phase 4: the chat log's store, S4.1; memory only) ----
bool chat_log_install();                       // game_install: its ChatLogAdd link, unless switched off
bool chat_log_on();
size_t chat_log_pending();                     // lines that may still learn a name or drawn text (any thread, cheap)
// A line the game drew (UI thread, chat_click.cpp's LineRender hook): its fields, raw text and name, the drawn markup.
void chat_log_drawn(uint8_t type, uint32_t tag1, uint32_t tag2, uint64_t account, bool own, std::string_view text,
                    std::string_view name, std::string_view markup);
void chat_log_session(uint32_t link);          // chat_lines reset: the server link changed (a separator)
void chat_log_rich(uint32_t link, const uint8_t* body, size_t len);  // chat_lines put, a RichLine body that decoded
KilnResult chat_log_io(KilnUiChatLines* io);   // chat_lines ops 6 (read) and 7 (clear)
namespace chat_sensitive { class Names; }
void chat_log_sensitive(const chat_sensitive::Names& names);  // chat_lines op 9: the server's sensitive commands (any thread)
uint32_t chat_log_features();                  // KILN_UI_CHAT_FEATURE_LOG while the log is on
uint32_t chat_log_changes();
// While one lives on a thread, a line Kiln adds to the client's chat itself (ChatLogAdd from any caller) goes into the
// chat log as a local line (DESIGN 3.1 seam 1, for a future local-line adder; the chat log takes only the client's
// server-line handler's lines otherwise).
struct ChatLogLocalLine {
    ChatLogLocalLine();
    ~ChatLogLocalLine();
    ChatLogLocalLine(const ChatLogLocalLine&) = delete;
    ChatLogLocalLine& operator=(const ChatLogLocalLine&) = delete;
};

// The window procedure's one hook point for the game's chat field (input.cpp calls it on the window thread, before
// Kiln's own key handling). Set by chat_input_probe_install while chat history or its diagnostic runs; null otherwise,
// and in the input.cpp host harnesses, which do not link chat_input_probe.cpp.
struct ChatInputSink {
    // a key transition (scan: its scan code, 0 none); true keeps a press from the game
    bool (*key)(uint32_t vk, uint32_t mods, bool down, bool captured, uint32_t scan);
    bool (*text)(uint32_t ch);                                           // WM_CHAR / WM_UNICHAR; true drops a consumed Tab's character
    void (*ime)(bool composing);                                         // an IME composition started (true) or ended
    void (*blur)();                                                      // the window lost focus / the game was deactivated
};
void input_set_chat_sink(const ChatInputSink* sink);  // input.cpp; the sink must live for the process
// The chat field's controller buttons (lane chat-pad): a pad press or release (kiln.ui's pad codes, pad_keys.h; `mods`:
// the shoulders and triggers held) while Kiln does not have the input; true keeps a press from the game until its
// release. Called on the game's pad polling threads. input.cpp; null turns it off.
using ChatPadFn = bool (*)(uint32_t vk, uint32_t mods, bool down);
void input_set_chat_pad(ChatPadFn fn);

// ---- input.cpp ----
void input_install_iat();       // SetCursorPos / ClipCursor slots of the game exe (plugin main)
void input_hook_xinput();      // after XInput loads: idle pad for the game while Kiln has the input
void input_poll_window();       // drawing off: discover this process's game window without Vulkan
void input_attach(HWND hwnd);   // subclasses the window (idempotent; re-subclasses when the game replaced its WndProc)
bool input_attached();
void input_replay();            // render thread, before ImGui::NewFrame: feeds queued window messages to ImGui
void input_capture_changed();   // render thread: capture started/stopped (cursor clip, ImGui mouse cursor)
void input_cursor_release();    // drawing failure / ImGui shutdown / Kiln unload: bounded window-thread cursor restore
// render thread, after input_replay, instead of ImGui_ImplWin32_NewFrame: runs the Win32 backend's frame (or
// `backend_new_frame`, a test's), sets the display to the swapchain's size and keeps Kiln's pointer the one Dear ImGui
// draws and hit-tests while Kiln has the mouse (pointer_space.h; since 0.2.0-dev.32.17)
void input_new_frame(float width, float height, void (*backend_new_frame)() = nullptr);
uint32_t input_take_pressed(uint32_t* mods);
void key_name(uint32_t vk, char* out, size_t cap);
// Runs the menu key, the wheel and the key subscribers; true = consumed. `mouse`: a mouse press (mouse_press.h), which
// only subscribers with KILN_UI_KEYS_MOUSE get (keys.cpp).
bool dispatch_key(const KilnUiKey& key, bool mouse = false);
bool input_key_held(uint32_t vk);         // the key is down now, as far as the window's messages have told (any thread)
// subscribe_window_input (kiln_ui.h v5): the window's input records for native subscribers. Any thread.
KilnResult input_feed_subscribe(KilnOwner owner, KilnUiWindowInputFn fn, void* user, KilnHandle* out);
KilnResult input_feed_unsubscribe(KilnHandle h);  // KILN_ERR_NOT_FOUND: not a window-input subscription
// subscribe_pointer_press (0.2.0-dev.30): left/right presses over the game's UI for native subscribers. Any thread.
KilnResult input_pointer_subscribe(KilnOwner owner, KilnUiPointerFn fn, void* user, KilnHandle* out);
KilnResult input_pointer_unsubscribe(KilnHandle h);  // KILN_ERR_NOT_FOUND: not a pointer subscription

// ---- keys.cpp (the key subscribers: subscribe_key, v7 subscribe_key_ex) ----
KilnResult keys_subscribe(KilnOwner owner, KilnUiKeyFn fn, void* user, uint32_t flags, KilnHandle* out);  // KILN_UI_KEYS_*
KilnResult keys_unsubscribe(KilnHandle h);  // KILN_ERR_NOT_FOUND: not a key subscription
bool keys_dispatch(const KilnUiKey& key, bool mouse);  // to the subscribers that get it; true = one of them took it
bool keys_mouse_wanted();                  // a subscriber gets mouse presses (any thread)
// 0.2.0-dev.30.5: to the subscribers whose flags hold `need` (0 = every one: a keyboard key); true = one of them took it.
// Since 0.2.0-dev.31.13 a new press goes to the owning subscribers first (input_own.cpp): one that takes it owns it, and
// none of the subscribers gets it. `controller`: a pad's XInput user (KILN_UI_KEYS_PAD), 0 otherwise.
// Optional chat pad sink: after a new owner's offer, before ordinary key subscribers (never during capture).
bool keys_dispatch_to(const KilnUiKey& key, uint32_t need, uint32_t controller = 0, ChatPadFn chat = nullptr);
bool keys_pad_wanted();                    // a subscriber gets pad presses (KILN_UI_KEYS_PAD; any thread)
// A key Kiln makes itself is dispatched on this thread while on (input_synth_escape): keys_dispatch_to never offers it to
// the owning subscribers (kiln.ui.input). Returns the previous value (to restore).
bool keys_synthetic(bool on);
size_t keys_count();

// ---- input_own.cpp (kiln.ui.input, kiln_ui_input.h, 0.2.0-dev.31.13): a press an owning subscriber took is its own
// until the release (the rules: input_own.h) ----
struct OwnInput {
    uint32_t vk = 0, scan = 0, mods = 0, controller = 0, time = 0;
    float x = 0, y = 0, client_width = 0, client_height = 0;  // the pointer's
    bool text_input = false, captured = false;
};
KilnResult own_subscribe(KilnOwner owner, uint32_t sources, KilnUiOwnedFn fn, void* user, KilnHandle* out);
KilnResult own_unsubscribe(KilnHandle h);  // KILN_ERR_NOT_FOUND: not an owning subscription
uint32_t own_disown(KilnHandle h, uint32_t vk, uint32_t controller);
bool own_owns(KilnHandle h, uint32_t vk, uint32_t controller);
bool own_wanted(uint32_t sources);  // an owning subscriber of one of `sources` exists, or a press is claimed (any thread)
bool own_claimed();                 // a press is claimed (an owner's or nobody's) now (any thread)
// A later down or up of a claimed press: true = ownership decided it (nobody else may get it), *keep = keep it from the
// game. A new press of a claimed code ends that claim (lost) and answers false: offer it.
bool own_route(const OwnInput& e, bool down, bool repeat, bool* keep);
bool own_offer(const OwnInput& e);              // a new press, to the owners; true = one took it (keep it from the game)
void own_leak(uint32_t vk, uint32_t controller);  // the game saw this press go down after all: its release reaches it
bool own_hidden(uint32_t vk, uint32_t controller);  // held, and the game has not seen it go down
uint32_t own_hidden_mk();                       // MK_* bits of such mouse buttons (cleared from the game's mouse messages)
uint32_t own_pad_owned(uint32_t controller);    // a controller's owned buttons (KilnUiPadState.owned bits)
void own_focus_lost();                          // window thread
void own_world_poll();                          // the game's UI thread, each frame (game.cpp)
const KilnUiInputApi* input_table();
// input.cpp: the pad view for kiln.ui.input pad_state (any thread)
KilnResult input_pad_state(uint32_t controller, KilnUiPadState* out);
// input.cpp (input_device.h, 0.2.0-dev.32.2): kiln.ui.widgets' input (this overlay frame's snapshot: the device used last,
// the glyph family, triggers, right stick, held buttons; INVALID_ARGUMENT: NULL or size too small) and set_glyphs (the
// player's KILN_UI_PAD_GLYPHS_*; INVALID_ARGUMENT: not one). Any thread; the table's caller rules are widgets_core.cpp's.
KilnResult input_widgets_input(KilnUiWidgetsInput* out);
KilnResult input_set_glyphs(uint32_t family);
// input.cpp: one controller button's transition from the XInput hook (pad_keys.h Tracker's callback): owned presses,
// then the key subscribers. true = keep this press from the game until its release. Polling thread.
bool pad_key(uint32_t controller, uint32_t vk, bool down, uint32_t mods, bool captured);
// input.cpp: a pad's B as Escape while Kiln has the input (the XInput hook, polling thread): its press and release to Kiln's
// own Escape and the key subscribers, never to the owning subscribers (kiln.ui.input: they were offered the B itself).
void input_synth_escape();

// ---- ui.cpp ----
// Builds one ImGui frame (NewFrame, frame callbacks, the fallback menu, Render). Render thread. False = nothing drawn.
bool build_frame(float width, float height, float dpi_scale);
bool imgui_ready();
bool imgui_create(HWND hwnd, float dpi_scale);  // context + Win32 backend + fonts (render thread)
void imgui_destroy();

// ---- wheel.cpp (the radial wheel: native/services/ui/wheel_math.h has its rules) ----
KilnResult wheel_open(KilnOwner owner, const KilnUiWheel* def, KilnUiWheelFn fn, void* user, KilnHandle* out);
KilnResult wheel_close(KilnHandle handle);
void wheel_frame(float width, float height, float dpi);  // render thread, inside the ImGui frame, when wheel_active()
bool wheel_on_key(const KilnUiKey& key);                 // window thread: Esc and the hold key; true = consumed
void wheel_cancel_undrawable();                          // render thread: the overlay is off; cancel an open wheel (fn(-1))

// ---- game.cpp (the game's own UI: screens, menu entries, crafting; docs/re/game-ui.md) ----
bool game_install();   // plugin main: resolve ui.json, hook the game's UI frame and menu-entry renderers
void game_ready();     // on_ready: kiln.craftmenu
bool game_screens_on();
bool game_menu_on(uint32_t menu);
bool game_in_menu();   // no world steps (boot, main menu, loading)
KilnResult game_screen(KilnUiScreen* out);
uint32_t game_screen_target();  // a chest's or factory's entity (play.target) of the last UI frame, else 0
KilnResult game_subscribe_screen(KilnOwner owner, KilnUiScreenFn fn, void* user, KilnHandle* out);
KilnResult game_subscribe_tick(KilnOwner owner, KilnUiTickFn fn, void* user, KilnHandle* out);
KilnResult game_subscribe_frame_tick(KilnOwner owner, KilnUiFrameTickFn fn, void* user, KilnHandle* out);
KilnResult game_menu_add(KilnOwner owner, uint32_t menu, int32_t order, KilnStr text, KilnUiMenuFn fn, void* user, KilnHandle* out);
KilnResult game_menu_set(KilnHandle entry, KilnStr text, uint32_t flags);
void game_menu_shown(uint32_t mode);                                     // KILN_UI_MENU_SHOW_* (menu_rows.h)
uint32_t game_menu_entries(KilnUiMenuEntry* out, uint32_t capacity);   // mods' entries (not Kiln's Mods entry)
KilnResult game_menu_activate(KilnHandle entry);                         // as if chosen in its menu
uint32_t game_menu_mode();                                                 // KILN_UI_MENU_SHOW_* now
size_t game_pause_mods_rows();                                             // visible mods' entries of the pause menu

// ---- menu_scroll.cpp (the pause menu in the game's own scroll view, an experiment: menu_scroll.h) ----
bool scroll_install(bool system_menu_hooked);  // game_install, after the SystemMenuEntry hook
uint32_t scroll_status();                      // KILN_UI_SCROLL_*
bool scroll_on();                              // the pause menu can scroll in this process now
void scroll_entry_next();                      // UI thread, before each call of the game's entry renderer: the top probe
void scroll_entry_drawn(bool chosen);          // UI thread, after each call of the game's entry renderer (`chosen`: it
                                               // returned true): the end probe, Quit chosen
void scroll_rows_drawn(uint32_t n);            // UI thread: Kiln drew n rows of its own in the pause menu (Settings' call)
void scroll_after_frame(uint64_t frame);       // UI thread, after each UI frame: the frame count, the crash guard
void scroll_exit();                            // on_unload (the process exits with code 0): the crash guard's marker goes
bool game_unsubscribe(KilnHandle h);
void game_status_line(char* out, size_t cap);
uint64_t game_frames();                        // UI frames finished so far (any thread)

// ---- menu_footer.cpp (Kiln's line in the main menu's footer: feature ui.menu_footer, menu_footer.h) ----
bool footer_install();                        // game_install: resolve, copy the footer function, hook it
void footer_set(int32_t mods, uint32_t flags);  // any thread: the mods' count (< 0 unknown) and KILN_UI_FOOTER_* (Kiln.Ui)
void footer_after_frame(uintptr_t sys10);     // UI thread, after each UI frame: the canvas metrics for the mark
void footer_overlay();                        // render thread, inside the ImGui frame: the mark
void footer_texts_changed();                  // any thread: Kiln's texts changed (ui_text.h): the line in the new language

// ---- Kiln's own texts (ui_text.h; set_texts) ----
void game_texts_changed();                    // any thread: the Mods entry and the drawing-off caption in the new language
void game_overlay_turned_off();               // any thread, once: the Mods entry shows why the overlay's drawing went off
// overlay_guard.cpp (a pool thread), when Kiln's menu fell back (g_menu_fell_back): the Mods entry's caption says so, and
// the main menu's page, when it was the one asked for, is left for the game's main menu, where the caption shows.
void game_menu_fell_back();

// ---- menu_page.cpp (the Kiln menu as a page of the game's main menu: feature ui.menu_page) ----
bool page_install(bool main_menu_hooked);  // game_install, after the MainMenuEntry hook: resolve, hook Credits
bool page_usable();                        // the feature, its hook and a host (menu_page_host(1)), not given up
bool page_active();                        // opening or shown (any thread)
bool page_open_from_entry(void* entry_state);  // UI thread, MainMenuEntry hook: Kiln's MODS entry activated; true = opened
void page_main_menu_drawn(void* entry_state);  // UI thread, MainMenuEntry hook at the Settings call site, every frame
void page_after_frame(uintptr_t sys10, uint64_t frame);  // UI thread, after each UI frame
bool page_menu_key();                      // window thread: the menu key; true = handled (leave, or the page will open)
bool page_escape();                        // window thread: Escape / gamepad B; true = consumed (leave)
void page_leave();                         // any thread
void page_drawn();                         // render thread: a host drew the page this overlay frame
void page_host(uint32_t on);
KilnResult page_state(KilnUiMenuPage* out);
void page_status_line(char* out, size_t cap);

// ---- the game's popup panels over its UI (popups.cpp, feature ui.popups, GitHub issue 117) ----
bool popups_install();                                    // game_install, after the frame hook: resolve, hook the builder
void popups_frame_begin();                                // UI thread, GameUiFrame hook, before the game's frame
void popups_after_frame(uintptr_t sys10, uint64_t frame);  // UI thread, after each UI frame: publish what it drew
KilnResult popups_state(KilnUiPopups* out);                // any thread (kiln.ui's popups)
bool popup_rect_plausible(const KilnUiPopupRect& r);

namespace textstyle { struct Style; }
const textstyle::Style& style_text(uint32_t id); // render thread only: cached game text style (unavailable means NONE)
bool style_push_font(uint32_t font);       // style.cpp: KILN_UI_FONT_*; false = not loaded (nothing pushed)

// ---- style.cpp (the looks: Kiln's, the game's, the player's, mods' themes; the game's font and colours, mod fonts, images) ----
void style_apply_base(float scale);          // the looks at this scale; windows that push nothing get the player's
void style_push(uint32_t style);             // inside a frame: KILN_UI_STYLE_*
bool theme_push(KilnHandle theme);           // inside a frame; false: no such theme (nothing pushed); style_pop pops it
void style_pop();
size_t style_depth();                        // looks pushed now (render thread)
void style_frame_begin();                    // render thread, before NewFrame: fonts, colours, looks and textures
void style_frame_end();                      // render thread, after the frame: unbalanced pushes
float style_scale();
float user_scale();                          // the player's scale (set_look), any thread
bool style_push_font_handle(KilnHandle font);  // inside a frame: a mod font; false = not in the atlas (nothing pushed)
KilnResult theme_create(KilnOwner owner, const KilnUiThemeDef* def, KilnHandle* out);  // any thread
KilnResult theme_free(KilnHandle theme);                                              // any thread
KilnResult look_set(const KilnUiLook* look);                                           // any thread (the caller is checked in ui.cpp)
KilnResult look_info(KilnUiLookInfo* out);                                             // any thread
KilnHandle font_load(KilnOwner owner, const void* data, size_t len);                   // any thread; 0 refused
void font_free(KilnHandle font);                                                       // any thread
KilnHandle image_load(KilnOwner owner, const void* png, size_t len);
KilnHandle image_load_rgba(KilnOwner owner, const uint8_t* rgba, uint32_t w, uint32_t h);  // w*h*4 bytes, copied
int32_t image_state(KilnHandle h);  // image_budget.h: unknown, waiting, ready, failed
bool image_size(KilnHandle h, uint32_t* w, uint32_t* hgt);
void image_draw(KilnHandle h, float w, float hgt);
bool image_button(const char* id, KilnHandle h, float w, float hgt);
// image_ex: KILN_UI_IMAGE_DRAW_* flags, uv all 0 = whole; id null = an image (false), else a button. Inside a frame.
bool image_draw_ex(const char* id, KilnHandle h, uint32_t flags, float w, float hgt, float u0, float v0, float u1, float v1);
bool image_opaque_rect(KilnHandle h, uint32_t* x, uint32_t* y, uint32_t* w, uint32_t* hgt);  // any thread
void image_free(KilnHandle h);
}  // namespace kui
struct ImTextureRef;
namespace kui {
bool image_texture(KilnHandle h, ImTextureRef* out);  // render thread

// ---- render.cpp (kiln.render: drawing for mods, the game's camera) ----
bool render_install();                 // plugin main: the camera hook (feature render.camera)
const void* render_table();            // the KilnRenderApi

// ---- outline.cpp (kiln.render v2's outlines: the game's highlight on an entity's model; outline_core.h) ----
bool outline_init();                   // plugin main: what sigdb found (feature ui.world_outline); nothing is hooked here
KilnResult KILN_CALL outline_add(KilnOwner owner, KilnEntity entity, const KilnRenderOutline* opts, KilnHandle* out);
KilnResult KILN_CALL outline_info(KilnHandle handle, KilnRenderOutlineInfo* out);
KilnResult KILN_CALL outline_remove(KilnHandle handle);
KilnResult KILN_CALL outline_clear(KilnOwner owner);
KilnResult KILN_CALL outline_status(KilnRenderOutlineStatus* out);
// v5 (0.2.0-dev.32.13): a through-walls request's model shape, and whether shapes work here
KilnResult KILN_CALL outline_shape(KilnHandle handle, KilnRenderOutlineShape* out, void* head, uint32_t cap);
KilnResult KILN_CALL outline_shape_status(KilnRenderShapeStatus* out);

// ---- gate_kind.cpp (the Gate's client-owned kind localRender, lane G15) ----
void gate_attach(const KilnApi* api, KilnOwner owner);  // plugin main, before the game's UI goes in
void gate_game_ui(const char* what);                    // Kiln's own line in the game's menus went in: recorded under kiln.ui
// kiln.render's outline members as the table serves them: outline.cpp's, recorded with the Gate under their caller
KilnResult KILN_CALL gate_outline_add(KilnOwner owner, KilnEntity entity, const KilnRenderOutline* opts, KilnHandle* out);
KilnResult KILN_CALL gate_outline_remove(KilnHandle handle);
KilnResult KILN_CALL gate_outline_clear(KilnOwner owner);

// ---- graphics.cpp (Kiln's own graphics tools: the frame cap, DLSS settings, the readout; docs/kiln/graphics.md) ----
void graphics_start(bool optiscaler, bool streamline);  // plugin main, after overlay_guard_start: kiln.json, what steps aside
bool graphics_wants_load_hook();  // DLSS is to be hooked when NVIDIA's DLSS core loads (the LoadLibraryExW hook must be in)
void graphics_after_load();       // after every library load (load_hook.h; may hold the loader lock): NVIDIA's DLSS core
void graphics_present();          // render thread, right after the game's frame went to vkQueuePresentKHR (no lock held):
                                  // the frame counts, and the frame cap's wait for the game's next slot
extern std::atomic<bool> g_graphics_present;  // graphics_present has work: the cap or the readout is on, or was just
                                              // turned off (its counts are cleared once)
// vk.cpp's present hook, after the game's present: one relaxed load while the frame cap and the readout are off.
inline void graphics_after_present() {
    if (g_graphics_present.load(std::memory_order_relaxed)) graphics_present();
}
void graphics_overlay();          // render thread, inside the ImGui frame: the readout
KilnResult graphics_set(const KilnUiGraphics* settings);  // any thread (Kiln.Ui; ui.cpp refuses native plugins)
KilnResult graphics_status(KilnUiGraphicsStatus* out);     // any thread

// ---- fog_shader.cpp (kiln#203: the fog shader patch; its Vulkan hooks are declared in fog_shader.h, which needs the Vulkan headers) ----
void fog_shader_start();  // plugin main, right after overlay_guard_start: kiln.json ui.fogPatch, KILN_FOG_PATCH, the state files
bool fog_shader_on();     // the patch is on: vk.cpp hands the game its two hooks (never while Kiln's overlay hooks are off)

// ---- upscale.cpp (phase B): declared in upscale.h, which needs the Vulkan headers ----

// ---- vk.cpp ----
bool vk_install();  // called once vulkan-1.dll is loaded (from the LoadLibraryExW hook)
void vk_memory_check_start();  // plugin main, beside fog_shader_start: kiln.json ui.overlayMemoryCheck, KILN_UI_MEMORY_CHECK (the overlay's graphics-memory check)
void vk_extent(uint32_t* width, uint32_t* height);  // the game window's swapchain (any thread; 0 before one exists)
void vk_status(KilnUiStatus* out);
// A window message the display's scale follows (display_scale.h: WM_DPICHANGED, WM_DISPLAYCHANGE, WM_WINDOWPOSCHANGED):
// noted for the next overlay frame, which works the scale out again. The window procedure's thread (input.cpp).
void vk_display_message(HWND hwnd, uint32_t msg, uint64_t wparam);
uint64_t vk_presents();  // frames the game presented through Kiln's present hook (the overlay crash guard)
bool vk_drawing();       // a present call is making the overlay's frame right now (vk.cpp draw(), past its checks)
KilnResult vk_subscribe_pre_overlay(KilnOwner owner, KilnUiPreOverlayFn fn, KilnUiSwapchainGoneFn gone, void* user, KilnHandle* out);
bool vk_unsubscribe(KilnHandle handle);
void vk_set_pre_overlay_demand(uint32_t count);
void vk_add_swapchain_usage(uint32_t usage);

}  // namespace kui
