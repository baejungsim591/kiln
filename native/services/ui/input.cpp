// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.ui: the game window's input (docs/re/client-render.md).
//  - The game registers raw input for mouse + keyboard (usage pages 1/2 and 1/6, flags 0: no RIDEV_NOLEGACY) and reads
//    it with GetRawInputData in its WndProc; it imports no GetAsyncKeyState/GetKeyState. Kiln subclasses the WndProc:
//    keys (from WM_INPUT, or WM_KEYDOWN when no raw keyboard arrives) go to the menu key and the key subscribers; while
//    Kiln captures input, WM_INPUT and the key/mouse messages are kept from the game (key releases always pass, so
//    nothing stays held) and queued for ImGui, which reads them on the render thread before each frame.
//  - While capturing, the game's own SetCursorPos and ClipCursor calls (its import slots) are ignored so the cursor can
//    move freely; ImGui draws the cursor.
//  - subscribe_window_input (kiln_ui.h v5): the window's key, button and focus-loss records go to native subscribers
//    as received, before any of the above decides what the game gets.
//  - subscribe_pointer_press (0.2.0-dev.30): left and right presses over the game's own UI go to native subscribers
//    (the core's slot clicks); one they take is kept from the game like a key binding's press, releases always pass.
//  - The middle and side buttons and the wheel go to the key subscribers that ask for them (subscribe_key_ex with
//    KILN_UI_KEYS_MOUSE, kiln_ui.h v7; Kiln.Ui does), as key presses (mouse_press.h): once per physical input although
//    the window gets each one as a raw record and as a message, a notch per WHEEL_DELTA. A press such a subscriber takes
//    is kept from the game like a bound key (its raw record and its message); releases always pass. Over a Kiln panel
//    the middle button and the wheel stay the panel's. Without such a subscriber none of this runs.
//  - kiln.ui.input (0.2.0-dev.31.13, input_own.cpp / input_own.h): a press an owning subscriber takes (a key, the left,
//    right, middle or a side button, a pad's button) is its own until the release: its repeats and its release go to
//    that subscriber alone and are kept from the game too (the release's message, its raw record or the record's flag),
//    and while it is held the button's MK_* bit is cleared from the game's mouse messages. Where the game saw the press
//    go down after all (a mixed raw record without the GetRawInputData hook, Alt+F4) the release reaches it (own_leak).
//  - Key presses a module of the game's process sends (SendInput, keybd_event: hooked) while a Kiln text field has the
//    keyboard stay out of the field, their key messages and characters (text_keep.h; HadToRegister's "tb", a mod that
//    taps B when its key T goes down). The game and the key subscribers get them as before.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "backends/imgui_impl_win32.h"
#include "imgui.h"
#include "imgui_internal.h"  // the Win32 backend's queued positions (input_new_frame)
#include "input_device.h"
#include "key_hold.h"
#include "pad_slots.h"
#include "pad_view.h"
#include "pointer_space.h"
#include "process_windows.h"
#include "key_names.h"
#include "mouse_press.h"
#include "pad_keys.h"
#include "safetyhook.hpp"
#include "text_keep.h"
#include "theme.h"
#include "ui.h"
#include "raw_input_source.h"
#include "wndproc_chain.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace kui {
namespace {

static_assert(mouse::kVkMiddle == VK_MBUTTON && mouse::kVkX1 == VK_XBUTTON1 && mouse::kVkX2 == VK_XBUTTON2 &&
                  mouse::kVkWheelUp == KILN_UI_VK_WHEEL_UP && mouse::kVkWheelDown == KILN_UI_VK_WHEEL_DOWN &&
                  mouse::kVkWheelLeft == KILN_UI_VK_WHEEL_LEFT && mouse::kVkWheelRight == KILN_UI_VK_WHEEL_RIGHT &&
                  mouse::kNotch == WHEEL_DELTA,
              "mouse_press.h's codes are kiln_ui.h's and Windows'");
static_assert(WM_MOUSEHWHEEL <= WM_MOUSELAST, "is_mouse_msg covers the horizontal wheel");

struct Msg {
    HWND hwnd;
    UINT msg;
    WPARAM w;
    LPARAM l;
    uint32_t time;  // its message time (GetMessageTime): pairs a raw record with its button message (pointer_space.h)
};

std::mutex g_qmu;
std::deque<Msg> g_queue;
// Kiln's place in the game window's procedure chain (wndproc_chain.h). `below` is what wndproc passes messages on to.
chain::State g_chain;
HWND g_attached = nullptr;
bool g_loop_said = false;
bool g_raw_keyboard_seen = false;
hold::Keys g_keys;  // keys held, across a focus loss (key_hold.h; the wheel asks from other threads)
int g_repress_said = 0;
bool g_consumed[256] = {};  // vk consumed by a binding: swallow its legacy messages too
bool g_up_kept[256] = {};   // an owned key's raw release was kept (kiln.ui.input): keep its WM_KEYUP too
// The game got this key's WM_KEYDOWN / WM_SYSKEYDOWN and not yet its up (window thread): an owner that takes a press of
// it later (its first raw record missing, the raw auto-repeat counted as the press) never keeps its up from the game.
bool g_game_down[256] = {};
// Key presses a module of the game's process sent while a Kiln text field had the keyboard (any thread), and the
// window thread's side: which key messages and characters stay out of the field (text_keep.h).
textkeep::Sent g_sent;
textkeep::Field g_text_field;
// The game's chat field (ui.h ChatInputSink, chat_input_probe.cpp): set while chat history runs, null otherwise.
std::atomic<const ChatInputSink*> g_chat_sink{nullptr};
// The game's chat field's controller buttons (ui.h input_set_chat_pad, chat_input_probe.cpp; lane chat-pad): set while
// pad support in the chat runs, null otherwise. Called on the threads the game polls the pad from.
std::atomic<ChatPadFn> g_chat_pad{nullptr};
std::atomic<uint32_t> g_pressed_vk{0}, g_pressed_mods{0};
bool g_was_capturing = false;

// ---- the device the player used last (input_device.h, 0.2.0-dev.32.2): kiln.ui.widgets' hints show its glyphs ----
// Pad polls (the game's polling threads) and key and mouse input (the window thread) report use; the render thread
// latches it into kiln.ui.widgets' input snapshot once per overlay frame (input_replay).
std::mutex g_dev_mu;
kui::device::LastDevice g_dev;                             // protected by g_dev_mu
std::atomic<uint32_t> g_dev_now{KILN_UI_DEVICE_KEYBOARD};  // g_dev's device, read without the lock
bool g_raw_motion_seen = false;                            // window thread: raw relative mouse motion arrives
bool g_move_seen = false;                                  // window thread: the last WM_MOUSEMOVE's place (the fallback)
int32_t g_move_x = 0, g_move_y = 0;

// A key press (not an auto-repeat), a mouse button or a wheel turn: keyboard and mouse are in use.
void device_press() {
    if (g_dev_now.load(std::memory_order_relaxed) == KILN_UI_DEVICE_KEYBOARD) return;
    std::lock_guard lk(g_dev_mu);
    if (g_dev.press()) g_dev_now.store(g_dev.device(), std::memory_order_relaxed);
}

// Relative mouse travel (pixels or raw counts).
void device_motion(int32_t dx, int32_t dy) {
    if (g_dev_now.load(std::memory_order_relaxed) == KILN_UI_DEVICE_KEYBOARD) return;
    std::lock_guard lk(g_dev_mu);
    if (g_dev.motion(dx, dy, now_ms())) g_dev_now.store(g_dev.device(), std::memory_order_relaxed);
}

// One poll of controller `user` as the pad reads (before Kiln hides anything); null: its poll failed (unplugged).
void device_pad(unsigned user, const kiln::ui::PadState* s) {
    std::lock_guard lk(g_dev_mu);
    if (!s) g_dev.pad_lost(user);
    else if (g_dev.pad_poll(user, *s)) g_dev_now.store(g_dev.device(), std::memory_order_relaxed);
}

// A raw mouse record (physical input, never the game's cursor warps): its presses, the wheel and relative motion.
void device_raw_mouse(const RAWMOUSE& ms) {
    constexpr USHORT kPresses = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN |
                                RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN | RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL;
    if (ms.usButtonFlags & kPresses) device_press();
    if (!(ms.usFlags & MOUSE_MOVE_ABSOLUTE) && (ms.lLastX || ms.lLastY)) {
        g_raw_motion_seen = true;
        device_motion(ms.lLastX, ms.lLastY);
    }
}

// A window mouse message: a button press or the wheel. The pointer's motion only when no raw motion ever came, and only
// while Kiln captures input (in play the game moves the cursor itself for mouse look).
void device_mouse_message(UINT m, LPARAM l) {
    switch (m) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: case WM_XBUTTONDBLCLK:
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
            device_press();
            return;
        case WM_MOUSEMOVE: {
            const int32_t x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
            if (g_move_seen && !g_raw_motion_seen && capturing()) device_motion(x - g_move_x, y - g_move_y);
            g_move_seen = true;
            g_move_x = x;
            g_move_y = y;
            return;
        }
        default:
            return;
    }
}

// Raw mouse input as a fallback pointer: while the game has the pointer locked (mouse look), Wine may deliver only
// relative raw motion and no WM_MOUSEMOVE; Kiln then moves its own cursor by the raw deltas.
constexpr UINT kRawMouseMsg = WM_APP + 0x4B1;
// Capture just started: shows the system cursor for one message. During play the game hides it, confines it and warps it,
// and under XWayland that is a pointer lock: the compositor sends relative motion only, so a real mouse works (raw deltas,
// below) but an absolute pointer does nothing. A visible cursor ends the lock; ImGui draws the cursor from then on.
constexpr UINT kShowCursorMsg = WM_APP + 0x4B2;
std::atomic<uint64_t> g_n_move{0}, g_n_raw{0}, g_n_raw_abs{0}, g_n_buttons{0};
uint64_t g_last_legacy_move = 0, g_last_stats = 0;
// Raw mouse buttons stand in for WM_xBUTTON* only until the window has delivered one of those: with both, every
// click would reach ImGui twice (a Button would toggle twice; the game may drain WM_INPUT ahead of the legacy messages).
// The raw wheel likewise stands in for WM_MOUSEWHEEL only until one came (before, a Kiln screen scrolled twice a notch).
bool g_legacy_buttons_seen = false, g_legacy_wheel_seen = false;
float g_vx = -1, g_vy = -1;

// ---- Kiln's pointer on Dear ImGui while a Kiln screen has the mouse (pointer_space.h, since 0.2.0-dev.32.17) ----
// Capture ended: the system cursor Kiln hid at its start comes back (window thread; kShowCursorMsg hid it).
constexpr UINT kRestoreCursorMsg = WM_APP + 0x4B3;  // kiln-game-value: not a game value: Kiln's own window message (WM_APP id)
// The game window's client area in its mouse messages' coordinates (pointer::pack_size; 0 = not known): WM_SIZE on the
// window thread, input_attach once; input_replay and input_new_frame read it on the render thread.
std::atomic<uint64_t> g_client_size{0};
// Render thread.
pointer::RawButtons g_raw_buttons;  // left/right presses from raw records and button messages, paired
bool g_focus_cleared = false;       // a focus loss replayed while capturing: Dear ImGui cleared its pointer (ClearInputMouse)
bool g_move_time_known = false;     // a WM_MOUSEMOVE was replayed this capture, at message time g_move_time
uint32_t g_move_time = 0;
struct CaptureCounts {              // one capture's mouse input, for kiln.log (input_capture_changed)
    uint64_t moves = 0, left_msg = 0, right_msg = 0, left_raw = 0, right_raw = 0, raw_only = 0, leaves = 0, focus_lost = 0,
             backend_dropped = 0, backend_taken = 0, reasserted = 0, deferred = 0;
    int presses_said = 0;
};
CaptureCounts g_cc;
// Window thread: the cursor the window had when Kiln hid the system arrow for a capture, and the capture's lines so far.
HCURSOR g_arrow_saved = nullptr;
bool g_arrow_hidden = false, g_arrow_suspended = false;
std::atomic<bool> g_cursor_released{false};  // drawing failure / shutdown: do not hide again, even before capture updates
int g_capture_events_said = 0;

bool under_wine() {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return wine;
}

// Window thread only. SetCursor changes a thread's cursor, not ShowCursor's visibility counter. Restore only
// a null cursor we own: a cursor the game/another overlay set in the meantime is never overwritten.
void hide_arrow() {
    if (under_wine() || g_arrow_suspended || g_cursor_released.load()) return;
    const HCURSOR was = SetCursor(nullptr);
    if (!g_arrow_hidden) {
        g_arrow_saved = was;
        g_arrow_hidden = true;
    }
}
void restore_arrow() {
    if (!g_arrow_hidden) return;
    g_arrow_hidden = false;
    if (!GetCursor()) SetCursor(g_arrow_saved);
    g_arrow_saved = nullptr;
}

// A leave, focus or activation message that reached the game window while Kiln captured input (up to 16 a capture).
void say_capture_event(HWND h, const char* what) {
    if (g_capture_events_said > 16) return;
    if (++g_capture_events_said > 16) {
        logf(KILN_LOG_INFO, "ui: while capturing: more leave, focus and activation messages (not logged this capture)");
        return;
    }
    logf(KILN_LOG_INFO, "ui: while capturing: %s (game window in the foreground: %s)", what,
         GetForegroundWindow() == h ? "yes" : "no");
}

// A window's class name, UTF-8 (process_windows.h).
std::string class_utf8(HWND w) {
    wchar_t name[256]{};
    char narrow[512]{};
    if (GetClassNameW(w, name, 256) > 0) WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof narrow - 1, nullptr, nullptr);
    return narrow;
}

// The first wheel turn the game window hands on to the game in play: the foreground window and the process's top-level
// windows, once a game (process_windows.h: a mod that reads the wheel with its own low-level mouse hook, such as
// Advanced Terrain Edit, takes it only while the window it picked is the foreground one; Kiln never sees a turn such a
// hook took). Window thread; none of these calls sends a message. Nothing it throws leaves it: no exception crosses
// EnumWindows or the window procedure, and the wheel turn goes on to the game whatever happens here.
bool g_play_wheel_said = false;
void say_first_play_wheel(HWND game) {
    if (g_play_wheel_said) return;
    g_play_wheel_said = true;
    struct Found {
        HWND game;
        std::vector<procwin::Window> all;
    } found{game, {}};
    try {
        EnumWindows(
            [](HWND w, LPARAM p) -> BOOL {
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                if (pid != GetCurrentProcessId()) return TRUE;
                try {
                    auto& f = *reinterpret_cast<Found*>(p);
                    procwin::Window x;
                    x.cls = class_utf8(w);
                    x.shown = IsWindowVisible(w) != FALSE;
                    RECT rc{};
                    if (GetClientRect(w, &rc)) {
                        x.w = rc.right - rc.left;
                        x.h = rc.bottom - rc.top;
                    }
                    x.game = w == f.game;
                    f.all.push_back(std::move(x));
                    return TRUE;
                } catch (...) {
                    return FALSE;  // the windows found so far
                }
            },
            reinterpret_cast<LPARAM>(&found));
        const HWND fg = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fg_pid);
        const procwin::Foreground where = !fg                             ? procwin::Foreground::None
                                          : fg == game                    ? procwin::Foreground::Game
                                          : fg_pid == GetCurrentProcessId() ? procwin::Foreground::Process
                                                                          : procwin::Foreground::Other;
        logf(KILN_LOG_INFO, "ui: %s",
             procwin::describe(found.all, where, where == procwin::Foreground::Process ? class_utf8(fg) : std::string()).c_str());
    } catch (...) {
        logf(KILN_LOG_WARN, "ui: the first wheel turn in play went on to the game; its window list could not be written");
    }
}

// The middle and side buttons and the wheel as key presses (mouse_press.h). Window thread.
mouse::Twins g_twins;            // a raw record or a message that led, for its twin from the other source
mouse::Notches g_notches;        // the part of a wheel notch turned so far
bool g_notches_captured = false; // the notches above were turned while Kiln captured input
bool g_mixed_record_said = false, g_twin_time_said = false;

// The game reads raw input through its own import of user32!GetRawInputData, in its window procedure (no
// GetRawInputBuffer: docs/re/client-render.md). Kiln's import slot hook (input_install_iat) takes the flags of the
// presses a key subscriber took out of the record the game reads, while the window procedure hands that WM_INPUT on:
// motion and the other buttons stay. Null: the slot was not found (the record then reaches the game whole).
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
GetRawInputDataFn g_game_raw_read = nullptr;
bool g_game_raw_read_hooked = false;
struct RawEdit {
    HRAWINPUT handle = nullptr;
    USHORT flags = 0;  // RI_MOUSE_* to take out (a wheel flag takes usButtonData too)
};
thread_local RawEdit t_raw_edit;  // the window thread, around the call down the chain only

// Any WM_INPUT read of the record being handed on loses the taken flags; every other read is untouched (the size query
// too: the record keeps its size).
UINT WINAPI hk_get_raw_input_data(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    const UINT n = g_game_raw_read(h, cmd, data, size, header);
    const RawEdit e = t_raw_edit;
    if (e.flags && h == e.handle && cmd == RID_INPUT && data && header == sizeof(RAWINPUTHEADER) &&
        n != static_cast<UINT>(-1) && n >= sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE)) {
        auto* ri = static_cast<RAWINPUT*>(data);
        if (ri->header.dwType == RIM_TYPEMOUSE) {
            ri->data.mouse.usButtonFlags = static_cast<USHORT>(ri->data.mouse.usButtonFlags & ~e.flags);
            if (e.flags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL)) ri->data.mouse.usButtonData = 0;
        }
    }
    return n;
}

using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
SetCursorPosFn g_real_set_cursor_pos = nullptr;
ClipCursorFn g_real_clip_cursor = nullptr;
RECT g_game_clip{};
bool g_game_clipped = false;

uint32_t current_mods() {
    uint32_t m = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= KILN_UI_MOD_CTRL;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= KILN_UI_MOD_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) m |= KILN_UI_MOD_ALT;
    return m;
}

void enqueue(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!overlay_drawing_on()) return;
    std::lock_guard<std::mutex> lk(g_qmu);
    if (g_queue.size() >= 1024) g_queue.pop_front();
    g_queue.push_back({h, m, w, l, static_cast<uint32_t>(GetMessageTime())});
}

bool is_mouse_msg(UINT m) {
    return (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || m == WM_MOUSELEAVE || m == WM_NCMOUSEMOVE;
}

bool is_key_msg(UINT m) {
    return m == WM_KEYDOWN || m == WM_KEYUP || m == WM_SYSKEYDOWN || m == WM_SYSKEYUP || m == WM_CHAR || m == WM_SYSCHAR ||
           m == WM_UNICHAR;
}

// A new press of a key soon after its last one: what Kiln saw in between, for the log (a few times a game). One press
// that opened a window and shut it again showed as two presses 40 ms apart (Nexus 179900169); this line tells a key
// that bounces (released a few ms before) from one press delivered twice (no release in between).
void say_repress(uint32_t vk, const hold::Down& d, bool raw) {
    if (d.since_press_ms >= 150 || g_repress_said >= 5) return;
    ++g_repress_said;
    char name[32];
    keys::name(vk, name, sizeof name);
    char released[64];
    if (d.since_release_ms == hold::kNone) std::snprintf(released, sizeof released, "no release seen in between");
    else std::snprintf(released, sizeof released, "released %u ms before", d.since_release_ms);
    logf(KILN_LOG_INFO, "ui: key %s went down again %u ms after its last press (%s; %s): Kiln counts a new press. If one "
         "press of a key acted twice, send this line (said up to 5 times)", name, d.since_press_ms, released,
         raw ? "raw input" : "key message");
}

// One key transition: menu key + subscribers. true = keep it from the game. Whether a down is a repeat: key_hold.h (no
// release since the key's last down, handled within the repeat window; or a key message's previous-state bit). A focus
// change does not touch it. A mouse button (mouse_press.h) never repeats (a press while it is down means its release was
// lost) and is not a key for take_pressed_key.
bool on_key(uint32_t vk, uint32_t scan, bool down, bool from_mouse = false, hold::Prev prev = hold::Prev::unknown) {
    if (vk == 0 || vk > 255) return false;
    bool repeat = false;
    if (down) {
        const hold::Down d = g_keys.down(vk, from_mouse ? hold::Prev::unknown : prev, now_ms());
        repeat = !from_mouse && d.repeat;
        if (!repeat && !from_mouse) say_repress(vk, d, prev == hold::Prev::unknown);
        if (!repeat && !from_mouse) device_press();  // the keyboard in use (input_device.h; mouse presses: wndproc)
    } else {
        g_keys.up(vk, now_ms());
    }
    KilnUiKey k{};
    k.size = sizeof(k);
    k.vk = vk;
    k.scan = scan;
    k.mods = current_mods();
    k.down = down ? 1 : 0;
    k.repeat = repeat ? 1 : 0;
    k.text_input = g_text_input.load() ? 1 : 0;
    k.captured = capturing() ? 1 : 0;
    // a press an owning subscriber took (kiln.ui.input): its repeats and its release are its own, before the chat field,
    // Kiln's menu key and Escape and every key subscriber; kept from the game unless the game saw the press after all
    if (own_wanted(from_mouse ? KILN_UI_OWN_MOUSE : KILN_UI_OWN_KEYS)) {
        OwnInput e;
        e.vk = vk;
        e.scan = scan;
        e.mods = k.mods;
        e.time = static_cast<uint32_t>(GetMessageTime());
        e.text_input = k.text_input != 0;
        e.captured = k.captured != 0;
        bool keep = false;
        if (own_route(e, down, repeat, &keep)) {
            g_consumed[vk] = down && keep;
            return keep;
        }
    }
    if (down && !repeat && !from_mouse) {
        g_pressed_mods.store(k.mods);
        g_pressed_vk.store(vk);
    }
    // The game's chat field keeps Up/Down while it has typing focus (chat history, GitHub issue 44); it only queues
    // them for the game's UI thread. Kiln's own keys and the key subscribers get every other transition.
    const ChatInputSink* chat = from_mouse ? nullptr : g_chat_sink.load(std::memory_order_acquire);
    const bool consumed = (chat && chat->key(vk, k.mods, down, k.captured != 0, scan)) || dispatch_key(k, from_mouse);
    // an owner took a press of a key the game holds down (its WM_KEYDOWN reached the game before Kiln saw the press): the
    // stuck-press guard (kiln.ui.input), its release reaches the game
    if (down && consumed && !from_mouse && g_game_down[vk] && own_claimed() && own_hidden(vk, 0)) own_leak(vk, 0);
    if (!down) {
        g_consumed[vk] = false;
        return false;  // releases always reach the game
    }
    g_consumed[vk] = consumed;
    return consumed;
}

// What waiting twins cover of this input (also after the last mouse subscriber left: their decisions stand).
mouse::Twins::Follow follow_twin(mouse::Source s, uint32_t kind, int32_t delta, uint32_t time) {
    if (!g_twins.waiting()) return {};
    const auto f = g_twins.follow(s, kind, delta, time);
    if (f.matched && f.apart_ms && !g_twin_time_said) {
        g_twin_time_said = true;
        logf(KILN_LOG_INFO, "ui: a mouse input's raw record and window message carried message times %d ms apart; Kiln "
             "paired them (it pairs within %u ms). If a mouse key binding still counts a press twice, send this line "
             "(said once)", f.apart_ms, mouse::kTolMs);
    }
    return f;
}

// A middle or side button transition from one source: dispatched once per physical transition, whichever of its raw
// record and its message comes first (mouse_press.h Twins), to the key subscribers that take mouse presses
// (KILN_UI_KEYS_MOUSE, keys.cpp). true = keep this press from the game. No such subscriber: nothing happens.
bool mouse_button(mouse::Source s, uint32_t vk, bool down) {
    const uint32_t kind = mouse::button_kind(vk, down);
    const auto time = static_cast<uint32_t>(GetMessageTime());
    if (const auto twin = follow_twin(s, kind, 0, time); twin.matched) return twin.kept;
    if (!keys_mouse_wanted()) return false;
    const bool kept = on_key(vk, 0, down, true);
    g_twins.lead(s, kind, 0, time, kept);
    return kept;
}

// One wheel turn from one source: a press per notch it completes, with the modifiers held now (mouse_press.h).
// true = keep this turn from the game: a notch a subscriber took, or a part of a notch a subscriber would keep (asked as a
// repeat of the notch's press, so the answer is today's, never a decision carried from an earlier notch). While Kiln
// captures input the notches come with captured 1 (the Keys page's capture) and the screen scrolls. Only key subscribers
// with KILN_UI_KEYS_MOUSE get them; with none, nothing happens (a waiting twin's decision still stands).
bool mouse_wheel(mouse::Source s, int axis, int32_t delta) {
    if (delta == 0) return false;
    const uint32_t kind = mouse::wheel_kind(axis, delta);
    const auto time = static_cast<uint32_t>(GetMessageTime());
    // twins cover it, wholly or in part (a merged WM_MOUSEWHEEL, a record of two notches): only the rest is new input
    const auto twin = follow_twin(s, kind, delta, time);
    if (twin.matched) delta = twin.rest;
    if (delta == 0 || !keys_mouse_wanted()) return twin.kept;
    const bool cap = capturing();
    if (cap != g_notches_captured) {  // a notch begun in a Kiln screen does not end in play, nor the other way
        g_notches.clear();
        g_notches_captured = cap;
    }
    const int n = g_notches.add(axis, delta);
    KilnUiKey k{};
    k.size = sizeof(k);
    k.vk = mouse::wheel_vk(axis, delta);
    k.mods = current_mods();
    k.down = 1;
    k.text_input = g_text_input.load() ? 1 : 0;
    k.captured = cap ? 1 : 0;
    bool kept = false;
    if (n == 0) {
        k.repeat = 1;  // a part of a notch: not a press; a subscriber that would take the notch keeps it from the game
        kept = dispatch_key(k, true);
    }
    for (int i = 0; i < std::min(std::abs(n), mouse::kMaxNotchesPerTurn); ++i) kept = dispatch_key(k, true) || kept;
    g_twins.lead(s, kind, delta, time, kept);
    return kept || twin.kept;
}

// Mouse presses run at all: a key subscriber takes them, or a decision waits for its twin.
bool mouse_presses_wanted() { return keys_mouse_wanted() || g_twins.waiting() != 0; }

constexpr USHORT kRawButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_DOWN |
                                   RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_UP |
                                   RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_DOWN |
                                   RI_MOUSE_BUTTON_5_UP | RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL;

// The presses a raw mouse record carries (middle and side buttons, presses before releases, and the wheel), dispatched.
// Returns the record's flags whose presses Kiln keeps from the game, and the releases an owner keeps (kiln.ui.input).
// Over a Kiln panel the middle button's press and the wheel are the panel's: no press.
USHORT raw_mouse_presses(const RAWMOUSE& ms, bool over_panel) {
    static constexpr struct {
        uint32_t vk;
        USHORT down, up;
    } kButtons[] = {{VK_MBUTTON, RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP},
                    {VK_XBUTTON1, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP},
                    {VK_XBUTTON2, RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP}};
    const USHORT f = ms.usButtonFlags;
    USHORT kept = 0;
    for (const auto& b : kButtons)
        if ((f & b.down) && !(over_panel && b.vk == VK_MBUTTON) && mouse_button(mouse::Source::Raw, b.vk, true)) kept |= b.down;
    for (const auto& b : kButtons)  // an owned press's release is kept too (kiln.ui.input)
        if ((f & b.up) && mouse_button(mouse::Source::Raw, b.vk, false)) kept |= b.up;
    // usButtonData holds one wheel's delta: a record turns one wheel
    const int32_t delta = static_cast<SHORT>(ms.usButtonData);
    if (!over_panel && (f & RI_MOUSE_WHEEL)) {
        if (mouse_wheel(mouse::Source::Raw, 0, delta)) kept |= RI_MOUSE_WHEEL;
    } else if (!over_panel && (f & RI_MOUSE_HWHEEL)) {
        if (mouse_wheel(mouse::Source::Raw, 1, delta)) kept |= RI_MOUSE_HWHEEL;
    }
    return kept;
}

// The presses a mouse message carries (middle and side buttons, the wheel), dispatched. true = a press Kiln keeps from
// the game, or an owned press's release (kiln.ui.input). Over a Kiln panel the middle button and the wheel are the
// panel's: no press.
bool message_mouse_presses(UINT m, WPARAM w, bool over_panel) {
    using mouse::Source;
    switch (m) {
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK: return !over_panel && mouse_button(Source::Message, VK_MBUTTON, true);
        case WM_MBUTTONUP: return mouse_button(Source::Message, VK_MBUTTON, false);  // an owned press's (kiln.ui.input)
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK:
        case WM_XBUTTONUP: {
            const bool down = m != WM_XBUTTONUP;
            bool kept = false;
            if (GET_XBUTTON_WPARAM(w) & XBUTTON1) kept = mouse_button(Source::Message, VK_XBUTTON1, down) || kept;
            if (GET_XBUTTON_WPARAM(w) & XBUTTON2) kept = mouse_button(Source::Message, VK_XBUTTON2, down) || kept;
            return kept;  // a release only when an owner keeps it (kiln.ui.input)
        }
        case WM_MOUSEWHEEL: return !over_panel && mouse_wheel(Source::Message, 0, GET_WHEEL_DELTA_WPARAM(w));
        case WM_MOUSEHWHEEL: return !over_panel && mouse_wheel(Source::Message, 1, GET_WHEEL_DELTA_WPARAM(w));
        default: return false;
    }
}

// The window lost the keyboard. What counts as a key press is not touched (key_hold.h): a press's own key message or a
// held key's repeat after the loss must not count again. Consumption, a pending bind-capture press and the mouse's twins
// and notches are forgotten, without inventing key messages for either subscribers or the game (the v5 focus record
// lets subscribers reset their own state).
void forget_keys() {
    for (uint32_t vk = 0; vk < 256; ++vk) g_consumed[vk] = g_up_kept[vk] = g_game_down[vk] = false;
    g_pressed_vk.store(0, std::memory_order_relaxed);
    g_twins.clear();
    g_notches.clear();
    g_text_field.forget();
    g_sent.clear();
    own_focus_lost();  // kiln.ui.input: every owner hears End Focus; a release that comes back later is the game's
}

// The keyboard is back: a key let go while the game had no focus is no longer held (input_key_held). Presses are not
// touched (key_hold.h).
void keys_back() {
    g_keys.focus_back([](uint32_t vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; });
}

// The repeat window follows the system's key repeat delay (key_hold.h).
void set_repeat_window() {
    UINT delay = 1;
    if (!SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &delay, 0)) delay = 1;
    g_keys.set_window(hold::window_for_delay(delay));
}

// A Kiln panel next to a game screen (set_hover_capture) has the mouse over it: its clicks and wheel are Kiln's.
bool hover_capture() {
    return g_hover_panels.load(std::memory_order_relaxed) > 0 && want_draw() && g_want_mouse.load(std::memory_order_relaxed);
}

bool is_button_up(UINT m) {
    return m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP || m == WM_XBUTTONUP;
}

// ---- the window's input records for native subscribers (kiln_ui.h v5, subscribe_window_input) ----
// Built from the message as the window received it, before Kiln's own handling, so what Kiln keeps from the game reaches
// the subscribers too. Window thread. While nobody subscribed the window procedure reads g_feed_count only.
struct FeedSub : CallbackLifetime {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    KilnUiWindowInputFn fn = nullptr;
    void* user = nullptr;
    // Coalesce the two notifications per subscriber: joining must not rearm another subscriber's loss.
    std::atomic<bool> focus_lost{false};
};
std::mutex g_feed_mu;
std::vector<std::shared_ptr<FeedSub>> g_feed_subs;
std::unordered_map<KilnHandle, std::shared_ptr<FeedSub>> g_feed_retiring;  // unsubscribed, a call may still be in flight
std::atomic<uint32_t> g_feed_count{0};

bool guarded_feed(KilnUiWindowInputFn fn, const KilnUiWindowInput* r, void* user) {
    __try {
        fn(r, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void feed(KilnUiWindowInput r) {
    r.size = sizeof r;
    std::vector<std::shared_ptr<FeedSub>> subs;
    {
        std::lock_guard lk(g_feed_mu);
        subs = g_feed_subs;
    }
    for (const auto& s : subs) {
        std::lock_guard call(s->gate);
        if (!s->active.load(std::memory_order_acquire)) continue;
        if (r.kind == KILN_UI_INPUT_FOCUS_LOST) {
            if (s->focus_lost.exchange(true, std::memory_order_relaxed)) continue;
        } else {
            s->focus_lost.store(false, std::memory_order_relaxed);
        }
        CallbackLifetime::Invocation invocation(s.get());
        auto* outer = t_callback;
        t_callback = s.get();
        const bool ok = guarded_feed(s->fn, &r, s->user);
        t_callback = outer;
        if (!ok) {
            s->active.store(false, std::memory_order_release);
            set_error("a window input callback faulted; removed");
            std::lock_guard lk(g_feed_mu);
            std::erase_if(g_feed_subs, [&](const auto& x) { return x == s; });
            g_feed_count.store(static_cast<uint32_t>(g_feed_subs.size()), std::memory_order_release);
        }
    }
}

KilnUiWindowInput feed_record(uint32_t kind, UINT m, WPARAM w, LPARAM l) {
    KilnUiWindowInput r{};
    r.kind = kind;
    r.message = m;
    r.wparam = static_cast<uint64_t>(w);
    r.lparam = static_cast<int64_t>(l);
    return r;
}

void feed_button(UINT m, WPARAM w, LPARAM l, uint32_t button, bool down) {
    KilnUiWindowInput r = feed_record(KILN_UI_INPUT_MOUSE_BUTTON, m, w, l);
    r.button = button;
    r.down = down ? 1 : 0;
    feed(r);
}

// A raw keyboard record unchanged; a raw mouse record as one record per button flag, presses before releases.
void feed_raw(const RAWINPUT& ri, UINT m, WPARAM w, LPARAM l) {
    if (ri.header.dwType == RIM_TYPEKEYBOARD) {
        KilnUiWindowInput r = feed_record(KILN_UI_INPUT_RAW_KEY, m, w, l);
        r.make_code = ri.data.keyboard.MakeCode;
        r.flags = ri.data.keyboard.Flags;
        r.vkey = ri.data.keyboard.VKey;
        feed(r);
        return;
    }
    if (ri.header.dwType != RIM_TYPEMOUSE) return;
    static constexpr struct {
        uint32_t button;
        USHORT down, up;
    } kButtons[] = {{1, RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP},
                    {2, RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP},
                    {3, RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP},
                    {4, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP},
                    {5, RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP}};
    const USHORT flags = ri.data.mouse.usButtonFlags;
    for (const auto& b : kButtons)
        if (flags & b.down) feed_button(m, w, l, b.button, true);
    for (const auto& b : kButtons)
        if (flags & b.up) feed_button(m, w, l, b.button, false);
}

// WM_[LMR]BUTTON{DOWN,UP,DBLCLK} and WM_XBUTTON*: a double click is the second press.
void feed_button_message(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: return feed_button(m, w, l, 1, true);
        case WM_LBUTTONUP: return feed_button(m, w, l, 1, false);
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: return feed_button(m, w, l, 2, true);
        case WM_MBUTTONUP: return feed_button(m, w, l, 2, false);
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: return feed_button(m, w, l, 3, true);
        case WM_RBUTTONUP: return feed_button(m, w, l, 3, false);
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP: {
            const bool down = m != WM_XBUTTONUP;
            if (GET_XBUTTON_WPARAM(w) & XBUTTON1) feed_button(m, w, l, 4, down);
            if (GET_XBUTTON_WPARAM(w) & XBUTTON2) feed_button(m, w, l, 5, down);
            return;
        }
        default: return;
    }
}

void feed_focus_lost(UINT m, WPARAM w, LPARAM l) {
    feed(feed_record(KILN_UI_INPUT_FOCUS_LOST, m, w, l));
}
void feed_focus_gained() {
    std::lock_guard lk(g_feed_mu);
    for (const auto& s : g_feed_subs) s->focus_lost.store(false, std::memory_order_relaxed);
}

// ---- presses on the game's own UI for native subscribers (subscribe_pointer_press, 0.2.0-dev.30) ----
// The left and right buttons only (the middle and side buttons are key presses, mouse_press.h). One decision per physical
// press: the raw record and the button message are paired through g_twins (kinds VK_LBUTTON / VK_RBUTTON, which the key
// presses never use), the first to arrive leads and asks the subscribers, its twin follows that answer. Window thread.
struct PointerSub : CallbackLifetime {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    KilnUiPointerFn fn = nullptr;
    void* user = nullptr;
};
std::mutex g_ptr_mu;
std::vector<std::shared_ptr<PointerSub>> g_ptr_subs;
std::unordered_map<KilnHandle, std::shared_ptr<PointerSub>> g_ptr_retiring;
std::atomic<uint32_t> g_ptr_count{0};

bool guarded_pointer(KilnUiPointerFn fn, const KilnUiPointerPress* p, void* user, uint32_t* answer) {
    __try {
        *answer = fn(p, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Pointer presses run: a subscriber or an owner (kiln.ui.input) exists, or a twin waits for its decision (also after the
// last one left).
bool pointer_wanted() {
    return g_ptr_count.load(std::memory_order_relaxed) != 0 || g_twins.waiting() != 0 || own_wanted(KILN_UI_OWN_POINTER);
}

// A left/right button's transition for kiln.ui.input: the cursor (at, or where the system says; 0 when it cannot say),
// the client size, the modifiers.
OwnInput pointer_input(HWND h, uint32_t vk, uint32_t time, const POINT* at) {
    OwnInput e;
    e.vk = vk;
    e.mods = current_mods();
    e.time = time;
    POINT pt{};
    if (at) pt = *at;
    else if (!GetCursorPos(&pt) || !ScreenToClient(h, &pt)) pt = {};
    RECT rc{};
    if (GetClientRect(h, &rc)) {
        e.client_width = static_cast<float>(rc.right - rc.left);
        e.client_height = static_cast<float>(rc.bottom - rc.top);
    }
    e.x = static_cast<float>(pt.x);
    e.y = static_cast<float>(pt.y);
    e.text_input = g_text_input.load();
    e.captured = capturing();
    return e;
}

// Asks the subscribers about one press at the cursor. true = keep it from the game.
bool ask_pointer(HWND h, uint32_t button, uint32_t time, const POINT* at) {
    std::vector<std::shared_ptr<PointerSub>> subs;
    {
        std::lock_guard lk(g_ptr_mu);
        subs = g_ptr_subs;
    }
    if (subs.empty()) return false;
    KilnUiPointerPress p{};
    p.size = sizeof p;
    p.button = button;
    p.mods = current_mods();
    p.time = time;
    POINT pt{};
    if (at) pt = *at;
    else if (!GetCursorPos(&pt) || !ScreenToClient(h, &pt)) return false;
    RECT rc{};
    if (!GetClientRect(h, &rc)) return false;
    p.x = static_cast<float>(pt.x);
    p.y = static_cast<float>(pt.y);
    p.client_width = static_cast<float>(rc.right - rc.left);
    p.client_height = static_cast<float>(rc.bottom - rc.top);
    bool take = false;
    for (const auto& s : subs) {
        std::lock_guard call(s->gate);
        if (!s->active.load(std::memory_order_acquire)) continue;
        CallbackLifetime::Invocation invocation(s.get());
        auto* outer = t_callback;
        t_callback = s.get();
        uint32_t answer = KILN_UI_POINTER_PASS;
        const bool ok = guarded_pointer(s->fn, &p, s->user, &answer);
        t_callback = outer;
        if (!ok) {
            s->active.store(false, std::memory_order_release);
            set_error("a pointer press callback faulted; removed");
            logf(KILN_LOG_ERROR, "ui: a subscribe_pointer_press callback faulted; it was removed");
            std::lock_guard lk(g_ptr_mu);
            std::erase_if(g_ptr_subs, [&](const auto& x) { return x == s; });
            g_ptr_count.store(static_cast<uint32_t>(g_ptr_subs.size()), std::memory_order_release);
            continue;
        }
        take = take || answer == KILN_UI_POINTER_TAKE;
    }
    return take;
}

// One left/right press from one source. true = keep it from the game. The owners (kiln.ui.input) are offered it first:
// one that takes it owns its release too (pointer_release); the pointer subscribers are not asked then.
bool pointer_press(HWND h, mouse::Source s, uint32_t button, const POINT* at) {
    const uint32_t vk = button == 1 ? VK_LBUTTON : VK_RBUTTON;
    const uint32_t kind = mouse::button_kind(vk, true);
    const auto time = static_cast<uint32_t>(GetMessageTime());
    if (const auto twin = follow_twin(s, kind, 0, time); twin.matched) return twin.kept;
    const bool owners = own_wanted(KILN_UI_OWN_POINTER);
    if (g_ptr_count.load(std::memory_order_relaxed) == 0 && !owners) return false;
    bool taken = false;
    if (owners) {
        const OwnInput e = pointer_input(h, vk, time, at);
        own_route(e, true, false, nullptr);  // a new press of a claimed button: its release never came (lost)
        taken = own_offer(e);
    }
    if (!taken && g_ptr_count.load(std::memory_order_relaxed) != 0) taken = ask_pointer(h, button, time, at);
    g_twins.lead(s, kind, 0, time, taken);
    return taken;
}

// One left/right release from one source (kiln.ui.input): the release of an owned press goes to its owner (or, its
// owner gone, to nobody) and is kept from the game, once for its raw record and its message (they are twins). true =
// keep it from the game. A release of a press nobody owns: false, and nothing waits for its twin.
bool pointer_release(HWND h, mouse::Source s, uint32_t button, const POINT* at) {
    const uint32_t vk = button == 1 ? VK_LBUTTON : VK_RBUTTON;
    const uint32_t kind = mouse::button_kind(vk, false);
    const auto time = static_cast<uint32_t>(GetMessageTime());
    if (const auto twin = follow_twin(s, kind, 0, time); twin.matched) return twin.kept;
    if (!own_claimed()) return false;
    bool keep = false;
    if (!own_route(pointer_input(h, vk, time, at), false, false, &keep)) return false;
    g_twins.lead(s, kind, 0, time, keep);
    return keep;
}

// The left/right releases of a raw record an owner keeps (their RI_MOUSE_*_UP flags).
USHORT raw_pointer_releases(HWND h, const RAWMOUSE& ms) {
    if (!(ms.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP)) || (!own_claimed() && !g_twins.waiting()))
        return 0;
    USHORT kept = 0;
    if ((ms.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) && pointer_release(h, mouse::Source::Raw, 1, nullptr))
        kept |= RI_MOUSE_LEFT_BUTTON_UP;
    if ((ms.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP) && pointer_release(h, mouse::Source::Raw, 3, nullptr))
        kept |= RI_MOUSE_RIGHT_BUTTON_UP;
    return kept;
}

// The owned presses (kiln.ui.input) among a raw record's downs that reach the game whole after all (no GetRawInputData
// hook to take their flags out): the game saw them, so their releases must reach it too.
void leak_raw_downs(USHORT downs) {
    if (!own_claimed()) return;
    if (downs & RI_MOUSE_LEFT_BUTTON_DOWN) own_leak(VK_LBUTTON, 0);
    if (downs & RI_MOUSE_RIGHT_BUTTON_DOWN) own_leak(VK_RBUTTON, 0);
    if (downs & RI_MOUSE_MIDDLE_BUTTON_DOWN) own_leak(VK_MBUTTON, 0);
    if (downs & RI_MOUSE_BUTTON_4_DOWN) own_leak(VK_XBUTTON1, 0);
    if (downs & RI_MOUSE_BUTTON_5_DOWN) own_leak(VK_XBUTTON2, 0);
}

// A WM_INPUT record handed to the game with `strip` (owned releases, kiln.ui.input) taken out: whole when it holds
// nothing else (no game), else through the GetRawInputData hook; without the hook it reaches the game whole (the release
// of a press the game never saw: nothing is held).
LRESULT pass_raw_without(HWND h, UINT m, WPARAM w, LPARAM l, const RAWMOUSE& ms, USHORT strip) {
    const bool moved = ms.lLastX != 0 || ms.lLastY != 0 || (ms.usFlags & MOUSE_MOVE_ABSOLUTE);
    if (!moved && !(ms.usButtonFlags & kRawButtonFlags & ~strip)) {
        DefWindowProcW(h, m, w, l);  // lets the system clean up the raw input
        return 0;
    }
    if (g_game_raw_read_hooked) {
        const RawEdit outer = t_raw_edit;
        t_raw_edit = {reinterpret_cast<HRAWINPUT>(l), strip};
        const LRESULT r = CallWindowProcW(g_chain.below, h, m, w, l);
        t_raw_edit = outer;
        return r;
    }
    return CallWindowProcW(g_chain.below, h, m, w, l);
}

// The left/right presses of a raw record a subscriber took (their RI_MOUSE_*_DOWN flags).
USHORT raw_pointer_presses(HWND h, const RAWMOUSE& ms) {
    USHORT taken = 0;
    if ((ms.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) && pointer_press(h, mouse::Source::Raw, 1, nullptr))
        taken |= RI_MOUSE_LEFT_BUTTON_DOWN;
    if ((ms.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) && pointer_press(h, mouse::Source::Raw, 3, nullptr))
        taken |= RI_MOUSE_RIGHT_BUTTON_DOWN;
    return taken;
}

bool g_ptr_mixed_said = false;

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    // A loop in the window's procedure chain (another module subclassing over and over) would end the window thread's
    // stack. The message leaves the loop here; input_attach never closes one itself.
    const chain::Depth depth;
    if (depth.looped()) {
        if (!g_loop_said) {
            g_loop_said = true;
            logf(KILN_LOG_ERROR, "ui: the game window's procedures call each other in a loop (message 0x%x, %d levels deep): "
                 "another module subclassed the window in a way that leads back to Kiln's. Kiln stops passing such messages on; "
                 "the game may miss input", m, chain::kMaxDepth);
        }
        return DefWindowProcW(h, m, w, l);
    }
    const bool cap = capturing();
    if (!cap || g_cursor_released.load()) restore_arrow();
    const bool fed = g_feed_count.load(std::memory_order_relaxed) != 0;  // subscribe_window_input: records before Kiln's handling
    switch (m) {
        case kShowCursorMsg:
            g_capture_events_said = 0;  // a capture starts: its own leave, focus and activation lines
            if (!cap) return 0;
            if (under_wine()) {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));  // ends XWayland's pointer lock; WM_SETCURSOR hides it again
            } else {
                // Windows: Kiln's drawn cursor is the only one. The arrow is hidden now, not at the next WM_SETCURSOR:
                // Windows sends none while a window holds the mouse capture, and a second cursor that is not where
                // Kiln's is would be aimed with (since 0.2.0-dev.32.17)
                hide_arrow();
            }
            return 0;
        case kRestoreCursorMsg:
            // capture ended: the cursor the window had comes back, unless the game set its own meanwhile
            if (!cap || g_cursor_released.load()) restore_arrow();
            return 0;
        case WM_NCDESTROY:
            restore_arrow();
            break;
        case WM_SIZE:  // the client area in the coordinates the window's mouse messages use (pointer_space.h)
            if (pointer::usable_size(static_cast<uint32_t>(w), LOWORD(l), HIWORD(l)))
                g_client_size.store(pointer::pack_size(LOWORD(l), HIWORD(l)), std::memory_order_relaxed);
            break;
        case WM_INPUT: {
            UINT size = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
            alignas(8) uint8_t buf[256];
            if (size > 0 && size <= sizeof(buf) &&
                GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == size) {
                const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(buf);
                if (fed) feed_raw(*ri, m, w, l);
                if (ri->header.dwType == RIM_TYPEMOUSE) device_raw_mouse(ri->data.mouse);  // input_device.h
                const bool mouse_record = ri->header.dwType == RIM_TYPEMOUSE;
                // a left/right press a pointer subscriber took (subscribe_pointer_press): kept from the game like a key
                // binding's press; its release and the record's other input still reach it. One an owner took
                // (kiln.ui.input) keeps its release from the game too: owned_up, the releases of owned left/right presses
                // this record holds, decided after the record's presses (a very fast click holds both)
                const bool pointer_record = mouse_record && !cap && pointer_wanted() &&
                                            (ri->data.mouse.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)) &&
                                            !hover_capture();
                USHORT owned_up = mouse_record && !pointer_record ? raw_pointer_releases(h, ri->data.mouse) : 0;
                if (pointer_record) {
                    const RAWMOUSE& ms = ri->data.mouse;
                    const USHORT taken = raw_pointer_presses(h, ms);
                    owned_up = raw_pointer_releases(h, ms);
                    if (taken || owned_up) {
                        constexpr USHORT kPresses = RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
                        const USHORT kept = (ms.usButtonFlags & kRawButtonFlags & ~(RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP |
                                                                                    RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_UP)) &&
                                                    mouse_presses_wanted()
                                                ? raw_mouse_presses(ms, false)
                                                : 0;
                        const USHORT own = taken | owned_up | kept | static_cast<USHORT>((kept & kPresses) << 1);
                        const bool moved = ms.lLastX != 0 || ms.lLastY != 0 || (ms.usFlags & MOUSE_MOVE_ABSOLUTE);
                        if (!moved && !(ms.usButtonFlags & kRawButtonFlags & ~own)) {
                            DefWindowProcW(h, m, w, l);  // lets the system clean up the raw input
                            return 0;
                        }
                        if (g_game_raw_read_hooked) {
                            const RawEdit outer = t_raw_edit;
                            t_raw_edit = {reinterpret_cast<HRAWINPUT>(l), own};
                            const LRESULT r = CallWindowProcW(g_chain.below, h, m, w, l);
                            t_raw_edit = outer;
                            return r;
                        }
                        leak_raw_downs(own);  // an owner's press the game saw after all: its release reaches the game
                        if (!g_ptr_mixed_said) {
                            g_ptr_mixed_said = true;
                            logf(KILN_LOG_INFO, "ui: a raw mouse record held a press a pointer subscriber took and other "
                                 "input (flags 0x%x): with no GetRawInputData import of the game to edit, it reached the "
                                 "game whole (said once)", ms.usButtonFlags);
                        }
                        break;
                    }
                }
                if (ri->header.dwType == RIM_TYPEKEYBOARD) {
                    g_raw_keyboard_seen = true;
                    const RAWKEYBOARD& kb = ri->data.keyboard;
                    const bool down = (kb.Flags & RI_KEY_BREAK) == 0;
                    const uint32_t vk = kb.VKey;
                    const bool consumed = on_key(vk, kb.MakeCode | ((kb.Flags & RI_KEY_E0) ? 0x100u : 0u), down);
                    if (vk < 256) g_up_kept[vk] = consumed && !down;
                    if ((consumed || cap) && down) {
                        DefWindowProcW(h, m, w, l);  // lets the system clean up the raw input
                        return 0;
                    }
                    if (consumed) {  // an owned key's release (kiln.ui.input): the game never saw its press; its WM_KEYUP too
                        DefWindowProcW(h, m, w, l);
                        return 0;
                    }
                } else if (ri->header.dwType == RIM_TYPEMOUSE && !cap && hover_capture() &&
                           (ri->data.mouse.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN |
                                                            RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_WHEEL)) &&
                           !(ri->data.mouse.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP |
                                                             RI_MOUSE_MIDDLE_BUTTON_UP))) {
                    DefWindowProcW(h, m, w, l);  // a click / wheel over a Kiln panel: not the game's
                    return 0;
                } else if (ri->header.dwType == RIM_TYPEMOUSE && cap) {
                    const RAWMOUSE& ms = ri->data.mouse;
                    // middle and side buttons and wheel notches go to the key subscribers with captured 1 (the Keys
                    // page takes one for a binding); a notch taken there does not scroll the screen too
                    const USHORT presses = (ms.usButtonFlags & kRawButtonFlags) && mouse_presses_wanted() ? raw_mouse_presses(ms, false) : 0;
                    const USHORT taken = presses & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL);
                    // a release the game saw the press of (e.g. the click that opened a Kiln screen) still reaches
                    // it, like key releases: nothing stays held
                    constexpr USHORT kUp = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP |
                                           RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
                    constexpr USHORT kDown = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN |
                                             RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN | RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL;
                    const bool release_only = (ms.usButtonFlags & kUp) && !(ms.usButtonFlags & kDown) && ms.lLastX == 0 && ms.lLastY == 0;
                    owned_up |= presses & kUp;  // an owned middle or side press's release (kiln.ui.input): not the game's
                    g_n_raw.fetch_add(1, std::memory_order_relaxed);
                    if (ms.usFlags & MOUSE_MOVE_ABSOLUTE) g_n_raw_abs.fetch_add(1, std::memory_order_relaxed);
                    const WPARAM pw = static_cast<WPARAM>(static_cast<uint32_t>(ms.lLastX)) |
                                      (static_cast<WPARAM>(static_cast<uint32_t>(ms.lLastY)) << 32);
                    const LPARAM pl = static_cast<LPARAM>(ms.usFlags) |
                                      (static_cast<LPARAM>(static_cast<USHORT>(ms.usButtonFlags & ~taken)) << 16) |
                                      (static_cast<LPARAM>(static_cast<uint16_t>(ms.usButtonData)) << 32);
                    enqueue(h, kRawMouseMsg, pw, pl);
                    if (release_only && owned_up) return pass_raw_without(h, m, w, l, ms, owned_up);
                    if (release_only) break;
                    DefWindowProcW(h, m, w, l);
                    return 0;
                } else if (ri->header.dwType == RIM_TYPEMOUSE && (ri->data.mouse.usButtonFlags & kRawButtonFlags) &&
                           mouse_presses_wanted()) {
                    // play: middle and side buttons and wheel notches as key presses. A record holding only presses a
                    // subscriber took is kept from the game whole, as a key's; one that also holds motion or another
                    // button's or the wheel's input reaches the game with only the taken flags taken out (the import hook)
                    const RAWMOUSE& ms = ri->data.mouse;
                    const USHORT kept = raw_mouse_presses(ms, hover_capture());
                    // a kept press's own release in the same record (a very fast click) needs no game either, nor an owned
                    // press's release (kiln.ui.input: kept holds those of the middle and side buttons, owned_up the others)
                    constexpr USHORT kPresses = RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
                    const USHORT own = kept | owned_up | static_cast<USHORT>((kept & kPresses) << 1);  // each *_UP is its *_DOWN << 1
                    owned_up = 0;  // decided here
                    if (own) {
                        const bool moved = ms.lLastX != 0 || ms.lLastY != 0 || (ms.usFlags & MOUSE_MOVE_ABSOLUTE);
                        if (!moved && !(ms.usButtonFlags & kRawButtonFlags & ~own)) {
                            DefWindowProcW(h, m, w, l);  // lets the system clean up the raw input
                            return 0;
                        }
                        if (g_game_raw_read_hooked) {
                            const RawEdit outer = t_raw_edit;
                            t_raw_edit = {reinterpret_cast<HRAWINPUT>(l), own};
                            const LRESULT r = CallWindowProcW(g_chain.below, h, m, w, l);
                            t_raw_edit = outer;
                            return r;
                        }
                        leak_raw_downs(own);  // an owner's press the game saw after all: its release reaches the game
                        if (!g_mixed_record_said) {
                            g_mixed_record_said = true;
                            logf(KILN_LOG_INFO, "ui: a raw mouse record held a press a key binding took and other input "
                                 "(flags 0x%x): with no GetRawInputData import of the game to edit, it reached the game "
                                 "whole (said once)", ms.usButtonFlags);
                        }
                    }
                }
                // the releases of owned presses in a record the branches above passed on
                if (mouse_record && owned_up) return pass_raw_without(h, m, w, l, ri->data.mouse, owned_up);
            }
            break;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (fed) feed(feed_record(KILN_UI_INPUT_WINDOW_KEY, m, w, l));
            const uint32_t vk = static_cast<uint32_t>(w) & 0xFF;
            bool consumed = false;
            if (g_raw_keyboard_seen && !raw_input::registered_for(6, h)) g_raw_keyboard_seen = false;
            // a press a mod sent while a Kiln text field had the keyboard (the next key message of its key, with a raw
            // record or without): it and its characters stay out of the field (text_keep.h)
            const bool text_kept = g_text_field.key_down(vk, g_sent.take(vk, now_ms()));
            if (!g_raw_keyboard_seen)
                consumed = on_key(vk, (static_cast<uint32_t>(l) >> 16) & 0x1FF, true, false, hold::prev_of_lparam(l));
            else {
                consumed = g_consumed[vk];
                // Seeing one raw keyboard record never guarantees that Proton
                // delivers the next key as WM_INPUT. While Ctrl+R search is
                // open, printable keys also belong to chat's private query:
                // sending only Tab/R/Enter/navigation here lets ordinary
                // letters reach the game's underlying chat editor instead.
                // Ask the scoped chat router about every missing legacy down.
                // Outside focused chat/search it returns false; ordinary game
                // keys and key releases still reach Enshrouded unchanged.
                // The router deduplicates raw/legacy twins of control keys.
                if (!consumed && !cap) {
                    if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire))
                        consumed = chat->key(vk, current_mods(), true, false, (static_cast<uint32_t>(l) >> 16) & 0x1FF);
                    if (consumed) g_consumed[vk] = true;
                }
            }
            if (!text_kept) enqueue(h, m, w, l);
            if (cap || consumed) {
                if (m == WM_SYSKEYDOWN && vk == VK_F4) {  // Alt+F4 still closes the game
                    own_leak(vk, 0);  // stuck-press guard (kiln.ui.input): the game saw it, its release reaches it
                    g_game_down[vk] = true;
                    break;
                }
                return 0;
            }
            if (own_claimed() && own_hidden(vk, 0)) own_leak(vk, 0);  // an owned key's down the game gets after all
            g_game_down[vk] = true;
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (fed) feed(feed_record(KILN_UI_INPUT_WINDOW_KEY, m, w, l));
            const uint32_t vk = static_cast<uint32_t>(w) & 0xFF;
            if (g_raw_keyboard_seen && !raw_input::registered_for(6, h)) g_raw_keyboard_seen = false;
            bool owned = false;  // the release of a press an owner took (kiln.ui.input): the game never saw its press
            g_text_field.key_up(vk);  // a kept press's characters have come
            if (!g_raw_keyboard_seen) owned = on_key(vk, (static_cast<uint32_t>(l) >> 16) & 0x1FF, false);
            else {
                // The paired raw release may be missing even for a printable
                // key routed by the legacy fallback above. Clear every key's
                // consumed flag here, not just Tab/R/navigation: otherwise a
                // typed search query can leave that VK stuck as consumed.
                // Releases pass through to Enshrouded, but for an owned key's.
                if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire))
                    chat->key(vk, current_mods(), false, cap, (static_cast<uint32_t>(l) >> 16) & 0x1FF);
                g_consumed[vk] = false;
                // its raw release was kept, or has not come yet (the claim still holds)
                owned = g_up_kept[vk] || own_hidden(vk, 0);
                g_up_kept[vk] = false;
            }
            enqueue(h, m, w, l);
            if (owned && !g_game_down[vk]) return 0;  // never an up whose down the game saw (stuck-press guard)
            g_game_down[vk] = false;
            break;  // releases reach the game
        }
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_UNICHAR: {
            // The game inserts '\\t' from WM_CHAR even if Tab keydown was
            // intercepted. The scoped native chat hook may drop only the
            // character paired with a consumed completion Tab press.
            bool chat_consumed = false;
            // Windows/Proton can send an AltGr-produced character as
            // WM_SYSCHAR (Ctrl+Alt), not only WM_CHAR. The scoped chat sink
            // must see that text while reverse search is open; it returns
            // false outside chat/search. Alt-only system characters remain
            // outside the chat route so OS shortcuts keep working.
            const uint32_t mods = current_mods();
            const bool altgr_syschar = m == WM_SYSCHAR &&
                (mods & (KILN_UI_MOD_CTRL | KILN_UI_MOD_ALT)) ==
                    (KILN_UI_MOD_CTRL | KILN_UI_MOD_ALT);
            if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire);
                chat && !cap && (m != WM_SYSCHAR || altgr_syschar) &&
                !(m == WM_UNICHAR && w == UNICODE_NOCHAR))
                chat_consumed = chat->text(static_cast<uint32_t>(w));
            if (!g_text_field.character()) enqueue(h, m, w, l);  // not a character of a press a mod sent (text_keep.h)
            if (cap || chat_consumed) return 0;
            break;
        }
        case WM_IME_STARTCOMPOSITION:
        case WM_IME_ENDCOMPOSITION:
            if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire))
                chat->ime(m == WM_IME_STARTCOMPOSITION);  // the IME's own Up/Down stay the IME's
            break;
        case WM_SETFOCUS:
            g_arrow_suspended = false;
            if (cap) hide_arrow();
            if (fed) feed_focus_gained();
            if (cap) say_capture_event(h, "WM_SETFOCUS: the game window has the keyboard focus again");
            keys_back();
            enqueue(h, m, w, l);
            break;
        case WM_KILLFOCUS:
            g_arrow_suspended = true;
            restore_arrow();
            if (fed) feed_focus_lost(m, w, l);
            if (cap) {
                char what[96];
                std::snprintf(what, sizeof what, "WM_KILLFOCUS: the keyboard focus went to window %p", reinterpret_cast<void*>(w));
                say_capture_event(h, what);
            }
            if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire)) chat->blur();
            forget_keys();
            enqueue(h, m, w, l);
            break;
        case WM_DPICHANGED:
            vk_display_message(h, m, w);  // Kiln's looks follow at the next overlay frame (ImGui's backend ignores it)
            enqueue(h, m, w, l);
            break;
        case WM_DISPLAYCHANGE:
        case WM_WINDOWPOSCHANGED:
            vk_display_message(h, m, w);  // the desktop's resolution or monitors, or the window on another monitor
            break;
        case WM_ACTIVATEAPP:
            g_arrow_suspended = !w;
            if (!w) restore_arrow();
            else if (cap) hide_arrow();
            if (cap) say_capture_event(h, w ? "WM_ACTIVATEAPP 1: the game became the active application"
                                            : "WM_ACTIVATEAPP 0: another application became the active one");
            if (fed) {
                if (w) feed_focus_gained();
                else feed_focus_lost(m, w, l);
            }
            if (!w) {
                if (const ChatInputSink* chat = g_chat_sink.load(std::memory_order_acquire)) chat->blur();
                forget_keys();
            } else keys_back();
            break;
        case WM_SETCURSOR:
            if (cap && !g_cursor_released.load() && (under_wine() || !g_arrow_suspended) && LOWORD(l) == HTCLIENT) {
                if (under_wine()) SetCursor(nullptr);  // Wine's existing unlock / WM_SETCURSOR path
                else hide_arrow();  // remember the cursor even if WM_SETCURSOR beats the capture-start message
                return TRUE;
            }
            break;
        default:
            if (is_mouse_msg(m)) {
                if (fed) feed_button_message(m, w, l);
                if (cap && m == WM_MOUSELEAVE)
                    say_capture_event(h, "WM_MOUSELEAVE: the system cursor left the game window's client area; Kiln's "
                                         "pointer stays where it is drawn");
                device_mouse_message(m, l);  // input_device.h
                if (m == WM_MOUSEMOVE) g_n_move.fetch_add(1, std::memory_order_relaxed);
                else if (m != WM_MOUSELEAVE && m != WM_NCMOUSEMOVE) g_n_buttons.fetch_add(1, std::memory_order_relaxed);
                // middle and side buttons and wheel notches as key presses (once with their raw records)
                const bool kept = m != WM_MOUSEMOVE && mouse_presses_wanted() && message_mouse_presses(m, w, !cap && hover_capture());
                const bool wheel = m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL;
                if (!(cap && kept && wheel)) enqueue(h, m, w, l);  // a notch the Keys page took does not scroll it too
                if (cap && !is_button_up(m)) return 0;  // releases reach the game (see WM_INPUT), but an owned press's
                if (kept) return (m == WM_XBUTTONDOWN || m == WM_XBUTTONDBLCLK || m == WM_XBUTTONUP) ? TRUE : 0;  // a key binding took it
                // the release of a left/right press an owner took (kiln.ui.input; paired with its raw record)
                if ((m == WM_LBUTTONUP || m == WM_RBUTTONUP) && (own_claimed() || g_twins.waiting())) {
                    const POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    if (pointer_release(h, mouse::Source::Message, m == WM_LBUTTONUP ? 1 : 3, &at)) return 0;
                }
                // a left/right press a pointer subscriber took (subscribe_pointer_press; paired with its raw record)
                if (!cap && (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK || m == WM_RBUTTONDOWN || m == WM_RBUTTONDBLCLK) &&
                    pointer_wanted() && !hover_capture()) {
                    const POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    if (pointer_press(h, mouse::Source::Message, (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) ? 1 : 3, &at))
                        return 0;
                }
                // presses and the wheel over a Kiln panel are Kiln's; releases always reach the game (no stuck drag)
                if ((m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_LBUTTONDBLCLK ||
                     m == WM_RBUTTONDBLCLK || m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL) && hover_capture())
                    return 0;
                if (m == WM_MOUSEWHEEL) say_first_play_wheel(h);  // the turn goes on to the game (process_windows.h)
                // a button an owner holds (kiln.ui.input) is not held for the game: its MK_* bit goes from the message's
                // key state (the low word of wParam for every client mouse message)
                if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST)
                    if (const uint32_t mk = own_hidden_mk()) w &= ~static_cast<WPARAM>(mk);
            }
            break;
    }
    return CallWindowProcW(g_chain.below, h, m, w, l);
}

BOOL WINAPI hk_set_cursor_pos(int x, int y) {
    if (capturing()) return TRUE;  // the game recentres the cursor for mouse look: not while Kiln has it
    return g_real_set_cursor_pos(x, y);
}

BOOL WINAPI hk_clip_cursor(const RECT* r) {
    if (r) {
        g_game_clip = *r;
        g_game_clipped = true;
    } else {
        g_game_clipped = false;
    }
    if (capturing()) return g_real_clip_cursor(nullptr);
    return g_real_clip_cursor(r);
}

// Replaces the game's import slot user32!<name> with `hook`; returns the previous target.
void* patch_iat(HMODULE mod, const char* dll, const char* name, void* hook) {
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), name) != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return nullptr;
            void* prev = reinterpret_cast<void*>(slots->u1.Function);
            slots->u1.Function = reinterpret_cast<ULONGLONG>(hook);
            VirtualProtect(&slots->u1.Function, sizeof(void*), old, &old);
            return prev;
        }
    }
    return nullptr;
}


// ---- gamepad (XInput) while Kiln has the input ----
// The game loads XInput at run time (XInput1_4, else 1_3, else 9_1_0) and polls XInputGetStateEx, ordinal 100 (the
// state with the Guide button); only where that is missing it takes XInputGetState by name (enshrouded.exe
// 0x140fd47c9..0x140fd483f; Windows' and Wine's xinput1_4 and 1_3 both have ordinal 100, so that is what the game polls).
// Kiln hooks both exports in every one of the three libraries that loads. While a Kiln screen or the Kiln menu has the
// input, the game gets an idle pad (no buttons, sticks centred: whatever it held is released), and Kiln feeds the pad to
// ImGui's gamepad navigation (d-pad / left stick move, A activates, LB/RB switch tabs); B goes back like Escape (one
// level, then closes Kiln's menu; from the pause menu's Mods entry the game's pause menu is back, as with Escape).
// A button still held when Kiln lets go of the input stays hidden from the game until let go (pad_keys.h CaptureTail).
// Each user's state, a stick back at centre included, and the pad that last moved (pad_slots.h, kiln#123).
using kiln::ui::PadState;
struct XState {
    DWORD packet;
    PadState pad;
};
constexpr size_t kXinputDlls = 3;  // xinput1_4, xinput1_3, xinput9_1_0 (input_hook_xinput)
constexpr size_t kXinputExports = 2;  // XInputGetState by name, XInputGetStateEx at ordinal 100
SafetyHookInline g_xinput_hooks[kXinputDlls][kXinputExports];  // made once each (input_hook_xinput), never replaced
thread_local int t_xinput_depth = 0;  // inside a hooked poll on this thread: one export that calls the other is one poll
std::mutex g_pad_mu;
kiln::ui::PadSlots g_pads;
WORD g_pad_prev[4] = {}; // protected by g_pad_mu
kui::pad::CaptureTail g_pad_tail[4];  // protected by g_pad_mu: held as Kiln let go of the input, hidden from the game
kui::pad::CaptureTail g_pad_head[4];  // protected by g_pad_mu: held as Kiln took the input, hidden from Kiln's screens
kui::pad::Controllers g_pad_buttons;
kui::pad::View g_pad_views[4];          // kiln.ui.input pad_state: the game's last poll of each (protected by g_pad_mu)
std::atomic<bool> g_xinput_hooked{false};
kui::device::FedPad g_pad_fed;      // render thread: the pad ImGui was given last, and the snapshot's (input_device.h)
kui::device::NavStick g_nav_stick;  // render thread: the left stick as the D-pad for ImGui (input_device.h)

// kiln.ui.widgets' input snapshot (kiln_ui_widgets.h input, input_device.h): latched once per overlay frame.
std::atomic<uint32_t> g_glyph_setting{KILN_UI_PAD_GLYPHS_AUTO};  // the player's choice (set_glyphs)
kui::device::Latch g_dev_latch;   // render thread
uint64_t g_input_frame = 0;       // render thread: overlay frames built (input_replay runs once in each, before ui.cpp
                                  // numbers it: the same count as KilnUiFrame.frame)
std::mutex g_snap_mu;
KilnUiWidgetsInput g_snap{};      // protected by g_snap_mu; size 0 before the first frame

}  // namespace

void input_synth_escape() {
    KilnUiKey k{};
    k.size = sizeof k;
    k.vk = VK_ESCAPE;
    k.scan = 0x01;
    k.down = 1;
    k.text_input = g_text_input.load() ? 1 : 0;
    k.captured = 1;
    const bool outer = keys_synthetic(true);  // never offered to an owner: its release does not come through on_key
    dispatch_key(k);
    k.down = 0;
    dispatch_key(k);
    keys_synthetic(outer);
}

bool pad_key(uint32_t controller, uint32_t vk, bool down, uint32_t mods, bool captured) {
    KilnUiKey k{};
    k.size = sizeof k;
    k.vk = vk;
    k.mods = mods;
    k.down = down ? 1 : 0;
    k.text_input = g_text_input.load() ? 1 : 0;
    k.captured = captured ? 1 : 0;
    // a press an owner took (kiln.ui.input): its release is the owner's alone (the button stays hidden from the game
    // until then, as any kept press: pad_keys.h)
    if (own_wanted(KILN_UI_OWN_PAD)) {
        OwnInput e;
        e.vk = vk;
        e.mods = mods;
        e.controller = controller;
        e.text_input = k.text_input != 0;
        e.captured = captured;
        bool keep = false;
        if (own_route(e, down, false, &keep)) return down && keep;
    }
    // A new owner gets its offer inside keys_dispatch_to, not own_route above (which handles existing claims only).
    // The focused chat gets its buttons after that offer, before the ordinary key subscribers; never during capture.
    const ChatPadFn chat = captured ? nullptr : g_chat_pad.load(std::memory_order_acquire);
    const bool keep = keys_dispatch_to(k, KILN_UI_KEYS_PAD, controller, chat);
    return down && keep;
}

KilnResult input_pad_state(uint32_t controller, KilnUiPadState* out) {
    if (!out || out->size < sizeof(KilnUiPadState) || controller > 3) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t owned = own_pad_owned(controller);
    {
        std::lock_guard<std::mutex> lk(g_pad_mu);
        g_pad_views[controller].fill(controller, owned, out);
    }
    return g_xinput_hooked.load(std::memory_order_acquire) ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

// kiln.ui.widgets input (kiln_ui_widgets.h): this overlay frame's snapshot. Before the first frame: the defaults (the
// keyboard, nothing held, not KILN_UI_INPUT_LIVE) with the setting's glyphs. Any thread.
KilnResult input_widgets_input(KilnUiWidgetsInput* out) {
    if (!out || out->size < sizeof(KilnUiWidgetsInput)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lk(g_snap_mu);
    if (g_snap.size == 0) {
        kui::device::Facts f;
        f.glyph_setting = g_glyph_setting.load(std::memory_order_relaxed);
        kui::device::fill(f, out);
        return KILN_OK;
    }
    std::memcpy(out, &g_snap, sizeof g_snap);
    return KILN_OK;
}

// kiln.ui.widgets set_glyphs: the player's controller glyph setting (KILN_UI_PAD_GLYPHS_*), shown from this frame's snapshot
// on. Any thread.
KilnResult input_set_glyphs(uint32_t family) {
    if (!kui::device::valid_setting(family)) return KILN_ERR_INVALID_ARGUMENT;
    g_glyph_setting.store(family, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(g_snap_mu);
    if (g_snap.size) {
        g_snap.glyph_setting = family;
        g_snap.glyphs = kui::device::resolve(family, KILN_UI_PAD_GLYPHS_AUTO);  // nothing detected yet (latch_snapshot)
    }
    return KILN_OK;
}

namespace {

// The pad's buttons as key presses (0.2.0-dev.30.5, pad_keys.h) for the subscribers with KILN_UI_KEYS_PAD, on the thread
// the game polls the pad from. Each controller has one synchronized tracker across all polling threads.
// Returns the buttons kept from the game (hidden until their release); a kept B is reported in *b_kept. The owners of
// kiln.ui.input (0.2.0-dev.31.13) get the presses first (pad_key).
uint32_t pad_presses(DWORD user, const PadState& pad, bool captured, bool* b_kept, bool connected = true) {
    // nobody listens (no key subscriber, no owner, no chat field's buttons): no presses, nothing kept (a hold that began
    // with a listener ends here)
    if (!keys_pad_wanted() && !g_chat_pad.load(std::memory_order_acquire)) {
        g_pad_buttons.reset(user);
        return 0;
    }
    auto deliver = [&](uint32_t vk, bool down, uint32_t mods) { return pad_key(user, vk, down, mods, captured); };
    const uint32_t kept = connected ? g_pad_buttons.step(user, kui::pad::held(pad.buttons, pad.lt, pad.rt), deliver)
                                    : g_pad_buttons.disconnect(user, deliver);
    *b_kept = (kept & 0x2000u) != 0;
    return kept;
}

// One poll of the pad the game made through a hooked export (`hook`: its trampoline). XInputGetStateEx's state starts as
// XInputGetState's (packet, then the 12-byte XINPUT_GAMEPAD with the Guide button as bit 0x0400, which the key presses
// and ImGui leave alone); nothing past those 16 bytes is read or written.
DWORD xinput_poll(SafetyHookInline& hook, DWORD user, XState* st) {
    if (t_xinput_depth > 0) return hook.call<DWORD>(user, st);  // an export calling the other: the outer call counts
    ++t_xinput_depth;
    const DWORD r = hook.call<DWORD>(user, st);
    --t_xinput_depth;
    if (user >= 4) return r;
    if (r != ERROR_SUCCESS || !st) {
        device_pad(user, nullptr);
        bool ignored = false;
        pad_presses(user, {}, false, &ignored, false); // disconnect is a release, not a permanently held binding
        std::lock_guard<std::mutex> lk(g_pad_mu);
        g_pad_prev[user] = 0;
        g_pad_tail[user] = {};
        g_pad_head[user] = {};
        // unplugged (or no pad there): nothing of it may stay held in Kiln's screens (only this pad's slot goes idle)
        g_pads.clear(user);
        g_pad_views[user].lost(now_ms());
        return r;
    }
    const PadState polled = st->pad;  // what the pad does, before Kiln hides anything (kiln.ui.input pad_state)
    device_pad(user, &polled);        // the controller in use (input_device.h)
    const bool cap = capturing();
    bool b_kept = false;
    const uint32_t kept = pad_presses(user, st->pad, cap, &b_kept);
    const uint32_t held = kui::pad::held(polled.buttons, polled.lt, polled.rt);
    if (!cap) {
        uint32_t tail = 0;
        {
            std::lock_guard<std::mutex> lk(g_pad_mu);
            g_pad_prev[user] = st->pad.buttons;
            // a button held since Kiln had the input (B that closed Kiln's menu) is still not the game's
            tail = g_pad_tail[user].step(false, held);
            g_pad_head[user].step(true, held);  // (all of it, should Kiln take the input at the next poll)
            g_pad_views[user].poll(polled, st->packet, kept | tail, now_ms());
        }
        kui::pad::hide(kept | tail, &st->pad.buttons, &st->pad.lt, &st->pad.rt);  // a kept press never reaches the game
        return r;
    }
    const WORD b = st->pad.buttons;
    bool b_edge = false;
    {
        PadState fed = st->pad;
        std::lock_guard<std::mutex> lk(g_pad_mu);
        // nor Kiln's screens' navigation: a kept press (the Keys page took it), nor a button already held when Kiln took
        // the input (A that chose the pause menu's Mods entry must not choose a row of Kiln's menu as it opens)
        const uint32_t head = g_pad_head[user].step(false, held);
        kui::pad::hide(kept | head, &fed.buttons, &fed.lt, &fed.rt);
        b_edge = (b & 0x2000) && !(g_pad_prev[user] & 0x2000) && !b_kept; // a kept B is not Escape
        g_pad_prev[user] = b;
        g_pad_tail[user].step(true, held);
        g_pads.update(user, fed);
        // the game reads an idle pad while Kiln has the input: everything held is hidden from it
        g_pad_views[user].poll(polled, st->packet, kept | held, now_ms());
    }
    std::memset(&st->pad, 0, sizeof st->pad);  // the game sees an idle pad while Kiln has the input
    if (b_edge) input_synth_escape();
    return r;
}

template <size_t Dll, size_t Export>
DWORD WINAPI hk_xinput(DWORD user, XState* st) {
    return xinput_poll(g_xinput_hooks[Dll][Export], user, st);
}
using XinputHookFn = DWORD(WINAPI*)(DWORD, XState*);
constexpr XinputHookFn kXinputHooks[kXinputDlls][kXinputExports] = {
    {&hk_xinput<0, 0>, &hk_xinput<0, 1>}, {&hk_xinput<1, 0>, &hk_xinput<1, 1>}, {&hk_xinput<2, 0>, &hk_xinput<2, 1>}};

void feed_pad(ImGuiIO& io) {
    PadState p{};
    {
        std::lock_guard<std::mutex> lk(g_pad_mu);
        if (!g_pads.seen()) return;
        p = g_pads.followed();
    }
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    if (!g_pad_fed.take(p)) return;  // ImGui has this state already
    // the left stick moves the focus like the D-pad (the design's controller rules; input_device.h NavStick)
    const uint16_t nav = g_nav_stick.step(p.lx, p.ly);
    auto key = [&](ImGuiKey k, WORD mask) { io.AddKeyEvent(k, ((p.buttons | nav) & mask) != 0); };
    key(ImGuiKey_GamepadDpadUp, 0x0001);
    key(ImGuiKey_GamepadDpadDown, 0x0002);
    key(ImGuiKey_GamepadDpadLeft, 0x0004);
    key(ImGuiKey_GamepadDpadRight, 0x0008);
    key(ImGuiKey_GamepadStart, 0x0010);
    key(ImGuiKey_GamepadBack, 0x0020);
    key(ImGuiKey_GamepadL1, 0x0100);
    key(ImGuiKey_GamepadR1, 0x0200);
    key(ImGuiKey_GamepadFaceDown, 0x1000);
    key(ImGuiKey_GamepadFaceRight, 0x2000);
    key(ImGuiKey_GamepadFaceLeft, 0x4000);
    key(ImGuiKey_GamepadFaceUp, 0x8000);
    key(ImGuiKey_GamepadL3, 0x0040);
    key(ImGuiKey_GamepadR3, 0x0080);
    // Dear ImGui 1.93 scrolls the focused window by its left-stick keys (imgui.cpp NavUpdate, "Manual scroll with
    // LStick"): the right stick goes there, squared for fine control (input_device.h scroll_of), so the right stick
    // scrolls and the left one moves the focus. The right stick's own keys get its tilt as it is.
    auto analog = [&](ImGuiKey k, float v) { io.AddKeyAnalogEvent(k, v > 0.1f, v); };
    const kui::device::Scroll sc = kui::device::scroll_of(p.rx, p.ry);
    analog(ImGuiKey_GamepadLStickLeft, sc.left);
    analog(ImGuiKey_GamepadLStickRight, sc.right);
    analog(ImGuiKey_GamepadLStickUp, sc.up);
    analog(ImGuiKey_GamepadLStickDown, sc.down);
    float rx = 0, ry = 0;
    kui::pad::stick(p.rx, p.ry, kiln::ui::kRightDeadZone, &rx, &ry);
    analog(ImGuiKey_GamepadRStickLeft, rx < 0 ? -rx : 0.0f);
    analog(ImGuiKey_GamepadRStickRight, rx > 0 ? rx : 0.0f);
    analog(ImGuiKey_GamepadRStickUp, ry > 0 ? ry : 0.0f);
    analog(ImGuiKey_GamepadRStickDown, ry < 0 ? -ry : 0.0f);
    // down from a pull of 30, as the key bindings and KILN_UI_KEY_GAMEPAD_LT / RT count it (pad_keys.h)
    io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, p.lt >= kiln::ui::kTriggerThreshold, p.lt / 255.0f);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, p.rt >= kiln::ui::kTriggerThreshold, p.rt / 255.0f);
}

// kiln.ui.widgets' input snapshot of this overlay frame (input_device.h). Render thread, once per frame after feed_pad;
// `feeding`: feed_pad ran this frame (Kiln has the input).
void latch_snapshot(bool pointer_moved, bool feeding) {
    kui::device::Facts f;
    f.frame = ++g_input_frame;
    // the pad exactly as feed_pad gave it to ImGui (settled, kept presses hidden), never a second read of the polls: one
    // that landed in between would show B held here a frame before ImGui's B, and the shell, which reads both, would
    // step back twice
    f.pad = g_pad_fed.snapshot(feeding);
    bool connected = false;
    {
        std::lock_guard<std::mutex> lk(g_pad_mu);
        for (const auto& v : g_pad_views) connected = connected || v.connected;
    }
    f.device = g_dev_now.load(std::memory_order_relaxed);
    f.device_frame = g_dev_latch.frame(f.frame, f.device);
    f.glyph_setting = g_glyph_setting.load(std::memory_order_relaxed);
    f.detected = KILN_UI_PAD_GLYPHS_AUTO;  // the game's own controllerButtonStyle is not read yet (input_device.h)
    f.flags = KILN_UI_INPUT_LIVE | (connected ? KILN_UI_INPUT_PAD_CONNECTED : 0u) |
              (pointer_moved ? KILN_UI_INPUT_POINTER_MOVED : 0u) | (g_text_input.load() ? KILN_UI_INPUT_TEXT_ACTIVE : 0u);
    uint32_t family = KILN_UI_PAD_GLYPHS_XBOX;
    {
        std::lock_guard<std::mutex> lk(g_snap_mu);
        kui::device::fill(f, &g_snap);
        family = g_snap.glyphs;
    }
    kui::theme_set_pad_family(family);  // kiln.ui.theme's CURRENT pad glyph family follows the snapshot's (theme.h)
}

}  // namespace

void input_hook_xinput() {
    // Runs after every library load, on the thread that loaded. Two loads can end at the same moment (they no longer
    // queue behind the LoadLibraryExW hook's mutex), so one thread at a time looks for an XInput library and makes the
    // hook: it is made once and is not replaced while another thread reads it. A thread that finds one at work says
    // "look again" and leaves; the library its own load brought may have come after the other's look, and no later
    // load may follow. Flags, not a mutex: a load made by the working thread itself comes back here and must pass
    // too, and nothing here may wait (the thread can hold the loader lock). The flags keep the default, strictest
    // order: "look again" is written before `busy` is tried and read after `busy` is let go, so one of the two sees it.
    //
    // Every one of the three libraries is looked at, not only the first found: another module may have loaded xinput1_3
    // before the game loads xinput1_4. In each, both exports the game may poll (see the gamepad section above). A
    // library is done once seen loaded; an export that resolves to one already hooked (a forwarder) is not hooked twice.
    static std::atomic<bool> all_done{false}, again{false};
    static std::atomic_flag busy;
    static bool done[kXinputDlls] = {};             // only under `busy`
    static void* targets[kXinputDlls][kXinputExports] = {};  // only under `busy`
    if (all_done.load()) return;
    again.store(true);
    while (again.load() && !all_done.load()) {
        if (busy.test_and_set()) return;
        if (all_done.load()) {  // finished by another thread between this loop's look and the flag: never made twice
            busy.clear();
            return;
        }
        again.store(false);
        static const wchar_t* const dlls[kXinputDlls] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
        bool all = true;
        for (size_t d = 0; d < kXinputDlls; ++d) {
            if (done[d]) continue;
            HMODULE m = GetModuleHandleW(dlls[d]);
            if (!m) {
                all = false;
                continue;
            }
            bool failed = false;
            char name[32];
            std::snprintf(name, sizeof name, "%ls", dlls[d]);
            for (size_t e = 0; e < kXinputExports; ++e) {
                const char* what = e == 0 ? "XInputGetState" : "XInputGetStateEx (ordinal 100)";
                void* fn = reinterpret_cast<void*>(e == 0 ? GetProcAddress(m, "XInputGetState") : GetProcAddress(m, MAKEINTRESOURCEA(100)));
                if (!fn || g_xinput_hooks[d][e].enabled()) continue;  // xinput9_1_0 has no ordinal 100: its XInputGetState is polled
                bool seen = false;
                for (const auto& row : targets)
                    for (void* t : row) seen = seen || t == fn;
                if (seen) continue;
                // made disabled and switched on once in place: a poll from another thread never finds its slot empty
                g_xinput_hooks[d][e] =
                    safetyhook::create_inline(fn, reinterpret_cast<void*>(kXinputHooks[d][e]), SafetyHookInline::StartDisabled);
                const bool ok = g_xinput_hooks[d][e] && g_xinput_hooks[d][e].enable().has_value();
                logf(ok ? KILN_LOG_INFO : KILN_LOG_WARN, "ui: gamepad: %s %s %s", name, what,
                     ok ? "hooked (idle for the game while Kiln has the input)" : "could not be hooked");
                if (!ok) {
                    failed = true;  // the next load tries again
                    continue;
                }
                targets[d][e] = fn;
                g_xinput_hooked.store(true, std::memory_order_release);
            }
            done[d] = !failed;
            all = all && !failed;
        }
        if (all) all_done.store(true);
        busy.clear();
    }
}

namespace {

// ---- key presses a module of the game's process sends (text_keep.h) ----
// While a Kiln text field has the keyboard, each key press sent through SendInput or keybd_event is written down before
// the call goes on, so the window thread can keep it out of the field when it comes (it may come before the call
// returns). The input itself goes on unchanged.
SafetyHookInline g_send_input_hook, g_keybd_event_hook;
thread_local bool t_in_keybd_event = false;  // keybd_event may go through SendInput (older Wine's did): one press, one mark
std::atomic<int> g_sent_said{0};

static_assert(textkeep::kExtendedKey == KEYEVENTF_EXTENDEDKEY && textkeep::kKeyUp == KEYEVENTF_KEYUP &&
                  textkeep::kUnicode == KEYEVENTF_UNICODE && textkeep::kScanCode == KEYEVENTF_SCANCODE,
              "text_keep.h's KEYEVENTF_* are winuser.h's");
static_assert(VK_LSHIFT == 0xA0 && VK_RMENU == 0xA5 && VK_SHIFT == 0x10 && VK_CONTROL == 0x11 && VK_MENU == 0x12,
              "text_keep.h's virtual keys are winuser.h's");

// The key a sent press comes to the window as, 0 = none to write down (a release, a character: text_keep.h sent_key).
uint32_t sent_vk(WORD vk, WORD scan, DWORD flags) {
    return textkeep::sent_key(vk, scan, flags, [](uint32_t code) { return static_cast<uint32_t>(MapVirtualKeyW(code, MAPVK_VSC_TO_VK)); });
}

void note_sent(uint32_t vk, void* caller) {
    if (vk == 0 || vk > 255) return;
    g_sent.add(vk, now_ms());
    if (g_sent_said.fetch_add(1, std::memory_order_relaxed) >= 3) return;
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = {};
    char who[MAX_PATH] = "a module";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(caller), &m) && m && GetModuleFileNameW(m, path, MAX_PATH))
        WideCharToMultiByte(CP_UTF8, 0, path, -1, who, sizeof(who) - 1, nullptr, nullptr);
    char name[32];
    keys::name(vk, name, sizeof name);
    logf(KILN_LOG_INFO, "ui: %s sent a key press (%s) while a Kiln text field had the keyboard: it stays out of the field, "
         "the game and key listeners get it as before (said up to 3 times)", who, name);
}

// The key presses of one SendInput call (a bad array is SendInput's to refuse: nothing is written down).
void note_sent_inputs(UINT n, const INPUT* in, void* caller) {
    __try {
        for (UINT i = 0; i < n; ++i)
            if (in[i].type == INPUT_KEYBOARD) note_sent(sent_vk(in[i].ki.wVk, in[i].ki.wScan, in[i].ki.dwFlags), caller);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

UINT WINAPI hk_send_input(UINT n, LPINPUT in, int size) {
    if (in && n && size == static_cast<int>(sizeof(INPUT)) && !t_in_keybd_event && g_text_input.load(std::memory_order_relaxed))
        note_sent_inputs(n, in, _ReturnAddress());
    return g_send_input_hook.call<UINT>(n, in, size);
}

void WINAPI hk_keybd_event(BYTE vk, BYTE scan, DWORD flags, ULONG_PTR extra) {
    if (g_text_input.load(std::memory_order_relaxed)) note_sent(sent_vk(vk, scan, flags), _ReturnAddress());
    const bool outer = t_in_keybd_event;
    t_in_keybd_event = true;
    g_keybd_event_hook.call<void>(vk, scan, flags, extra);
    t_in_keybd_event = outer;
}

void hook_sent_keys() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    void* send_input = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "SendInput")) : nullptr;
    void* keybd = user32 ? reinterpret_cast<void*>(GetProcAddress(user32, "keybd_event")) : nullptr;
    if (send_input && !g_send_input_hook) g_send_input_hook = safetyhook::create_inline(send_input, reinterpret_cast<void*>(&hk_send_input));
    if (keybd && !g_keybd_event_hook) g_keybd_event_hook = safetyhook::create_inline(keybd, reinterpret_cast<void*>(&hk_keybd_event));
    const bool a = static_cast<bool>(g_send_input_hook), b = static_cast<bool>(g_keybd_event_hook);
    logf(a && b ? KILN_LOG_INFO : KILN_LOG_WARN, "ui: SendInput %s, keybd_event %s (a key press a mod sends while a Kiln "
         "text field has the keyboard stays out of the field)", a ? "hooked" : "not hooked", b ? "hooked" : "not hooked");
}

}  // namespace

void input_set_chat_sink(const ChatInputSink* sink) { g_chat_sink.store(sink, std::memory_order_release); }
void input_set_chat_pad(ChatPadFn fn) { g_chat_pad.store(fn, std::memory_order_release); }

void input_install_iat() {
    HMODULE exe = GetModuleHandleW(nullptr);
    g_real_set_cursor_pos = reinterpret_cast<SetCursorPosFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetCursorPos"));
    g_real_clip_cursor = reinterpret_cast<ClipCursorFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "ClipCursor"));
    void* a = patch_iat(exe, "USER32.dll", "SetCursorPos", reinterpret_cast<void*>(&hk_set_cursor_pos));
    void* b = patch_iat(exe, "USER32.dll", "ClipCursor", reinterpret_cast<void*>(&hk_clip_cursor));
    if (a) g_real_set_cursor_pos = reinterpret_cast<SetCursorPosFn>(a);
    if (b) g_real_clip_cursor = reinterpret_cast<ClipCursorFn>(b);
    // the raw-input read: set before the slot points at the hook (the window thread may call it at once)
    if (!g_game_raw_read)
        g_game_raw_read = reinterpret_cast<GetRawInputDataFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetRawInputData"));
    void* c = g_game_raw_read ? patch_iat(exe, "USER32.dll", "GetRawInputData", reinterpret_cast<void*>(&hk_get_raw_input_data)) : nullptr;
    if (c) {
        g_game_raw_read = reinterpret_cast<GetRawInputDataFn>(c);
        g_game_raw_read_hooked = true;
    }
    hook_sent_keys();  // key presses a mod sends while a Kiln text field has the keyboard (text_keep.h)
    logf(a && b ? KILN_LOG_INFO : KILN_LOG_WARN, "ui: cursor import slots: SetCursorPos %s, ClipCursor %s; GetRawInputData %s",
         a ? "hooked" : "not found", b ? "hooked" : "not found", c ? "hooked (a taken mouse press leaves the record the game reads)" : "not found");
}

namespace {

// `p` belongs to the game's own executable (not to a mod, a system DLL or a thunk handle).
bool games_procedure(WNDPROC p) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(p), &m))
        return false;
    return m && m == GetModuleHandleW(nullptr);
}

// "<file name>+0x<offset>" of a procedure, for the log.
void describe_procedure(WNDPROC p, char* out, size_t cap) {
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = {};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(p), &m) && m && GetModuleFileNameW(m, path, MAX_PATH)) {
        const wchar_t* name = path;
        for (const wchar_t* c = path; *c; ++c)
            if (*c == L'\\' || *c == L'/') name = c + 1;
        char narrow[MAX_PATH] = {};
        WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
        snprintf(out, cap, "%s+0x%llx", narrow,
                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(m)));
    } else {
        snprintf(out, cap, "%p", reinterpret_cast<void*>(p));
    }
}

// The DPI calls of Windows 10 1607 and later (user32; Wine has them too), looked up at run time. A DPI_AWARENESS_CONTEXT
// is a handle.
struct DpiCalls {
    using Ctx = void*;
    Ctx(WINAPI* window_context)(HWND) = nullptr;           // GetWindowDpiAwarenessContext
    Ctx(WINAPI* thread_context)() = nullptr;               // GetThreadDpiAwarenessContext
    Ctx(WINAPI* set_thread_context)(Ctx) = nullptr;        // SetThreadDpiAwarenessContext
    int(WINAPI* awareness_of)(Ctx) = nullptr;              // GetAwarenessFromDpiAwarenessContext
    BOOL(WINAPI* same)(Ctx, Ctx) = nullptr;                // AreDpiAwarenessContextsEqual
    UINT(WINAPI* window_dpi)(HWND) = nullptr;              // GetDpiForWindow
};
const DpiCalls& dpi_calls() {
    static const DpiCalls c = [] {
        DpiCalls d;
        if (HMODULE u = GetModuleHandleW(L"user32.dll")) {
            d.window_context = reinterpret_cast<decltype(d.window_context)>(GetProcAddress(u, "GetWindowDpiAwarenessContext"));
            d.thread_context = reinterpret_cast<decltype(d.thread_context)>(GetProcAddress(u, "GetThreadDpiAwarenessContext"));
            d.set_thread_context = reinterpret_cast<decltype(d.set_thread_context)>(GetProcAddress(u, "SetThreadDpiAwarenessContext"));
            d.awareness_of = reinterpret_cast<decltype(d.awareness_of)>(GetProcAddress(u, "GetAwarenessFromDpiAwarenessContext"));
            d.same = reinterpret_cast<decltype(d.same)>(GetProcAddress(u, "AreDpiAwarenessContextsEqual"));
            d.window_dpi = reinterpret_cast<decltype(d.window_dpi)>(GetProcAddress(u, "GetDpiForWindow"));
        }
        return d;
    }();
    return c;
}

// A DPI awareness context's name for kiln.log.
const char* awareness_name(void* ctx) {
    const DpiCalls& d = dpi_calls();
    if (!ctx || !d.awareness_of) return "unknown";
    if (d.same && d.same(ctx, reinterpret_cast<void*>(static_cast<intptr_t>(-4)))) return "per-monitor v2";
    if (d.same && d.same(ctx, reinterpret_cast<void*>(static_cast<intptr_t>(-5)))) return "unaware (GDI scaled)";
    switch (d.awareness_of(ctx)) {
        case 0: return "unaware";
        case 1: return "system";
        case 2: return "per-monitor";
        default: return "unknown";
    }
}

// The game window's client area as its mouse messages measure it: GetClientRect under the window's own DPI context (the
// calling thread's may differ). WM_SIZE keeps it from then on.
void read_client_size(HWND hwnd) {
    const DpiCalls& d = dpi_calls();
    void* before = nullptr;
    bool switched = false;
    if (d.window_context && d.set_thread_context)
        if (void* c = d.window_context(hwnd)) {
            before = d.set_thread_context(c);
            switched = before != nullptr;
        }
    RECT r{};
    const bool ok = GetClientRect(hwnd, &r) != FALSE;
    if (switched) d.set_thread_context(before);
    if (ok && pointer::usable_size(0, r.right - r.left, r.bottom - r.top))
        g_client_size.store(pointer::pack_size(r.right - r.left, r.bottom - r.top), std::memory_order_relaxed);
}

}  // namespace

void input_attach(HWND hwnd) {
    const WNDPROC above_before = g_chain.hwnd == hwnd ? g_chain.above : nullptr;
    switch (chain::attach(g_chain, hwnd, &wndproc, games_procedure)) {
        case chain::Result::Subclassed:
            read_client_size(hwnd);
            set_repeat_window();
            logf(KILN_LOG_INFO, "ui: game window %p subclassed (a key's down within %u ms of its last, without a release, "
                 "is a repeat)", reinterpret_cast<void*>(hwnd), g_keys.window());
            g_attached = hwnd;
            break;
        case chain::Result::Again:
            logf(KILN_LOG_INFO, "ui: the game set its own window procedure again; game window %p subclassed again",
                 reinterpret_cast<void*>(hwnd));
            read_client_size(hwnd);
            g_attached = hwnd;
            break;
        case chain::Result::Unchanged:
            g_attached = hwnd;
            break;
        case chain::Result::Below:
            // Said once per procedure: this is looked at every second.
            if (g_chain.above != above_before) {
                char who[MAX_PATH + 32];
                describe_procedure(g_chain.above, who, sizeof(who));
                logf(KILN_LOG_INFO, "ui: %s subclassed the game window after Kiln; Kiln's procedure stays in the chain below it", who);
            }
            break;
        case chain::Result::Failed: {
            static HWND said_for = nullptr;  // once per window: this is looked at every second
            if (hwnd && IsWindow(hwnd) && g_attached != hwnd && said_for != hwnd) {
                said_for = hwnd;
                logf(KILN_LOG_WARN, "ui: subclassing window %p failed (%lu)", reinterpret_cast<void*>(hwnd), GetLastError());
            }
            break;
        }
    }
}

// No swapchain surface exists in drawing-off mode. Poll from the game's UI tick,
// at most twice a second; select a visible unowned window of this process only.
void input_poll_window() {
    static uint64_t next = 0;
    const auto now = GetTickCount64();
    if (now < next) return;
    next = now + 500;
    static bool imports = false;
    if (!imports) { imports = true; input_install_iat(); }
    struct Candidate { HWND hwnd = nullptr; int64_t area = 0; } candidate;
    EnumWindows([](HWND h, LPARAM arg) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) ||
            (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        RECT r{};
        if (!GetClientRect(h, &r)) return TRUE;
        const int64_t area = int64_t(r.right - r.left) * (r.bottom - r.top);
        auto& best = *reinterpret_cast<Candidate*>(arg);
        if (area > best.area) best = {h, area};
        return TRUE;
    }, reinterpret_cast<LPARAM>(&candidate));
    if (candidate.hwnd) { g_hwnd.store(candidate.hwnd); input_attach(candidate.hwnd); }
}

bool input_attached() { return g_attached != nullptr; }

bool input_key_held(uint32_t vk) { return g_keys.held(vk); }

namespace {

// A left (0) or right (1) button message's button; -1 for any other message.
int lr_button(UINT m) {
    switch (m) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: return 0;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: return 1;
        default: return -1;
    }
}

// A whole-pixel position as a mouse message's lParam (two signed 16-bit words, as Windows packs them).
LPARAM position_lparam(int32_t x, int32_t y) {
    const auto word = [](int32_t v) { return static_cast<WORD>(static_cast<int16_t>(std::clamp(v, -32768, 32767))); };
    return MAKELPARAM(word(x), word(y));
}

pointer::Space pointer_space(float display_w, float display_h) {
    const uint64_t cs = g_client_size.load(std::memory_order_relaxed);
    return {pointer::size_w(cs), pointer::size_h(cs), display_w, display_h};
}

// The first 8 presses of a capture, for kiln.log: where the press lands (Kiln's pointer: the drawn cursor), the message's
// own position, and whether the game window had the foreground and the system cursor.
void say_press(int button, const Msg* m, uint32_t time, const pointer::Space& space) {
    if (g_cc.presses_said >= 8) return;
    ++g_cc.presses_said;
    char own[112];
    if (m && space.identity())
        std::snprintf(own, sizeof own, "a window message at (%d, %d)", GET_X_LPARAM(m->l), GET_Y_LPARAM(m->l));
    else if (m)
        std::snprintf(own, sizeof own, "a window message at (%d, %d), (%d, %d) on the swapchain", GET_X_LPARAM(m->l),
                      GET_Y_LPARAM(m->l), space.map_px(GET_X_LPARAM(m->l)), space.map_py(GET_Y_LPARAM(m->l)));
    else
        std::snprintf(own, sizeof own, "a raw record only (no window message came)");
    char since[48] = "no window mouse move this capture";
    if (g_move_time_known) std::snprintf(since, sizeof since, "last window mouse move %d ms before", static_cast<int32_t>(time - g_move_time));
    const HWND game = g_attached;
    POINT c{};
    bool over = false;
    if (game && GetCursorPos(&c))
        if (const HWND under = WindowFromPoint(c)) over = under == game || GetAncestor(under, GA_ROOT) == game;
    logf(KILN_LOG_INFO, "ui: press %d while capturing: %s button, %s; it lands at Kiln's pointer (%.0f, %.0f), where Kiln "
         "draws its cursor; %s; game window in the foreground: %s, system cursor over it: %s", g_cc.presses_said,
         button ? "right" : "left", own, g_vx, g_vy, since, game && GetForegroundWindow() == game ? "yes" : "no",
         over ? "yes" : "no");
}

// Raw left/right transitions whose window message never came (pointer_space.h RawButtons), fed where Kiln's pointer was
// when each came.
void feed_raw_presses(ImGuiIO& io, const std::vector<pointer::RawButtons::Press>& raws, const pointer::Space& space) {
    for (const auto& p : raws) {
        if (p.down) {
            ++g_cc.raw_only;
            say_press(p.button, nullptr, p.time, space);
        }
        const bool elsewhere = p.x >= 0 && (p.x != g_vx || p.y != g_vy);
        if (elsewhere) io.AddMousePosEvent(p.x, p.y);
        io.AddMouseButtonEvent(p.button, p.down);
        if (elsewhere) io.AddMousePosEvent(g_vx, g_vy);
    }
}

}  // namespace

void input_replay() {
    std::deque<Msg> q;
    {
        std::lock_guard<std::mutex> lk(g_qmu);
        q.swap(g_queue);
    }
    ImGuiIO& io = ImGui::GetIO();
    const uint64_t t = now_ms();
    const bool cap = capturing();
    if (!g_legacy_buttons_seen)
        for (const auto& m : q)
            if ((m.msg >= WM_LBUTTONDOWN && m.msg <= WM_MBUTTONDBLCLK) || (m.msg >= WM_XBUTTONDOWN && m.msg <= WM_XBUTTONDBLCLK)) {
                g_legacy_buttons_seen = true;
                logf(KILN_LOG_INFO, "ui: the game window delivers mouse button messages; raw buttons stand in only for a "
                     "left or right press whose message does not come");
                break;
            }
    if (!g_legacy_wheel_seen)
        for (const auto& m : q)
            if (m.msg == WM_MOUSEWHEEL) {
                g_legacy_wheel_seen = true;
                logf(KILN_LOG_INFO, "ui: the game window delivers wheel messages; the raw wheel ignored");
                break;
            }
    // A batch with a window cursor position never moves Kiln's cursor by raw deltas as well. After a long frame (a
    // hitch) the raw records queued ahead of the window's coalesced WM_MOUSEMOVE would fling the cursor by the whole
    // unaccelerated motion and back within one frame, and a click between the two landed where the cursor never was.
    for (const auto& m : q)
        if (m.msg == WM_MOUSEMOVE) {
            g_last_legacy_move = t;
            break;
        }
    // Positions in the window's client coordinates go onto the swapchain Kiln draws in (identity when they are the same)
    const pointer::Space space = pointer_space(io.DisplaySize.x, io.DisplaySize.y);
    bool pointer_moved = false;  // kiln.ui.widgets' input snapshot: KILN_UI_INPUT_POINTER_MOVED
    // Dear ImGui cleared its pointer at a focus loss while Kiln had the mouse (ClearInputMouse): Kiln's pointer, still
    // drawn there after it, is Dear ImGui's again, so a press without a move first lands where the cursor shows
    if (g_focus_cleared && cap && g_vx >= 0) {
        io.AddMousePosEvent(g_vx, g_vy);
        ++g_cc.reasserted;
    }
    g_focus_cleared = false;
    bool focus_lost = false;  // a focus loss in this batch while capturing, and no focus since
    if (cap) {
        for (const auto& m : q) {
            if (m.msg == WM_KILLFOCUS) focus_lost = true;
            else if (m.msg == WM_SETFOCUS) focus_lost = false;
        }
        if (focus_lost) {
            // ClearInputMouse at this frame's focus loss erases presses on EITHER side of the loss.
            // Keep the whole mouse sequence together for the next frame (including raw transitions and motion).
            // Keyboard/focus events still run now; ordinary message presses without a loss never wait.
            std::deque<Msg> mouse;
            for (auto it = q.begin(); it != q.end();) {
                if (it->msg == kRawMouseMsg || is_mouse_msg(it->msg)) {
                    mouse.push_back(*it);
                    it = q.erase(it);
                } else ++it;
            }
            if (!mouse.empty()) {
                std::lock_guard<std::mutex> lk(g_qmu);
                g_queue.insert(g_queue.begin(), mouse.begin(), mouse.end());
                ++g_cc.deferred;
            }
        }
    }
    std::vector<pointer::RawButtons::Press> raws;
    for (size_t i = 0; i < q.size(); ++i) {
        const Msg& m = q[i];
        if (m.msg == WM_MOUSEMOVE) g_last_legacy_move = t;
        if (m.msg != kRawMouseMsg) {
            if (cap) {
                // The system cursor left the window (a second monitor, the game's own TrackMouseEvent): Kiln's pointer
                // stays where it is drawn. Dear ImGui would drop it (-FLT_MAX), and its backend would then put the
                // system cursor's place after this batch, behind a press in it.
                if (m.msg == WM_MOUSELEAVE || m.msg == WM_NCMOUSEMOVE) {
                    if (m.msg == WM_MOUSELEAVE) ++g_cc.leaves;
                    // Keep the backend's tracking state current, but not its system-cursor position. Simply
                    // skipping a leave leaves MouseTrackedArea stale, so re-entering would not rearm tracking.
                    ImVector<ImGuiInputEvent>& events = ImGui::GetCurrentContext()->InputEventsQueue;
                    const int before = events.Size;
                    ImGui_ImplWin32_WndProcHandler(m.hwnd, m.msg, m.w, m.l);
                    for (int j = before; j < events.Size;) {
                        if (events[j].Type == ImGuiInputEventType_MousePos) events.erase(events.Data + j);
                        else ++j;
                    }
                    continue;
                }
                // left/right: one press per physical press, from its message or (none came) its raw record. A message
                // carries its button only: the press lands at Kiln's pointer, never at the message's own position
                if (const int b = lr_button(m.msg); b >= 0) {
                    const bool down = m.msg != WM_LBUTTONUP && m.msg != WM_RBUTTONUP;
                    if (down) ++(b ? g_cc.right_msg : g_cc.left_msg);
                    raws.clear();
                    const bool feed = g_raw_buttons.message(b, down, m.time, &raws);
                    feed_raw_presses(io, raws, space);
                    if (!feed) continue;  // its raw record went to Dear ImGui already, alone
                    if (down) say_press(b, &m, m.time, space);
                }
            }
            LPARAM l = m.l;
            int32_t mx = 0, my = 0;
            if (m.msg == WM_MOUSEMOVE) {
                mx = space.map_px(GET_X_LPARAM(m.l));
                my = space.map_py(GET_Y_LPARAM(m.l));
                if (!space.identity()) l = position_lparam(mx, my);
            }
            ImGui_ImplWin32_WndProcHandler(m.hwnd, m.msg, m.w, l);
            if (m.msg == WM_MOUSEMOVE) {
                const float x = static_cast<float>(mx), y = static_cast<float>(my);
                pointer_moved = pointer_moved || x != g_vx || y != g_vy;
                g_vx = x;
                g_vy = y;
                if (cap) {
                    g_move_time = m.time;
                    g_move_time_known = true;
                    ++g_cc.moves;
                }
            } else if (m.msg == WM_KILLFOCUS && cap) {
                focus_lost = g_focus_cleared = true;
                ++g_cc.focus_lost;
            } else if (m.msg == WM_SETFOCUS) {
                focus_lost = g_focus_cleared = false;  // the loss and the return in one frame: Dear ImGui keeps the mouse
            }
            continue;
        }
        const int32_t dx = static_cast<int32_t>(m.w & 0xFFFFFFFF), dy = static_cast<int32_t>(m.w >> 32);
        const uint16_t flags = static_cast<uint16_t>(m.l & 0xFFFF), buttons = static_cast<uint16_t>((m.l >> 16) & 0xFFFF);
        const int16_t data = static_cast<int16_t>((m.l >> 32) & 0xFFFF);
        const float W = io.DisplaySize.x > 0 ? io.DisplaySize.x : 1920, H = io.DisplaySize.y > 0 ? io.DisplaySize.y : 1080;
        if (t - g_last_legacy_move > 250 && (dx || dy || (flags & MOUSE_MOVE_ABSOLUTE))) {
            if (g_vx < 0) {  // from where the cursor is drawn, else the middle
                const bool drawn = ImGui::IsMousePosValid(&io.MousePos);
                g_vx = drawn ? io.MousePos.x : W / 2;
                g_vy = drawn ? io.MousePos.y : H / 2;
            }
            if (flags & MOUSE_MOVE_ABSOLUTE) {
                const bool virt = (flags & MOUSE_VIRTUAL_DESKTOP) != 0;
                const int sx = GetSystemMetrics(virt ? SM_XVIRTUALSCREEN : 0), sy = GetSystemMetrics(virt ? SM_YVIRTUALSCREEN : 0);
                const int sw = GetSystemMetrics(virt ? SM_CXVIRTUALSCREEN : SM_CXSCREEN), sh = GetSystemMetrics(virt ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
                POINT p{sx + static_cast<LONG>(dx / 65535.0 * sw), sy + static_cast<LONG>(dy / 65535.0 * sh)};
                if (ScreenToClient(m.hwnd, &p)) {
                    g_vx = space.map_x(static_cast<float>(p.x));
                    g_vy = space.map_y(static_cast<float>(p.y));
                }
            } else {
                g_vx = std::clamp(g_vx + static_cast<float>(dx), 0.0f, W - 1);
                g_vy = std::clamp(g_vy + static_cast<float>(dy), 0.0f, H - 1);
            }
            io.AddMousePosEvent(g_vx, g_vy);
            pointer_moved = true;
        }
        if (!cap && !g_legacy_buttons_seen) {
            if (buttons & RI_MOUSE_LEFT_BUTTON_DOWN) io.AddMouseButtonEvent(0, true);
            if (buttons & RI_MOUSE_LEFT_BUTTON_UP) io.AddMouseButtonEvent(0, false);
            if (buttons & RI_MOUSE_RIGHT_BUTTON_DOWN) io.AddMouseButtonEvent(1, true);
            if (buttons & RI_MOUSE_RIGHT_BUTTON_UP) io.AddMouseButtonEvent(1, false);
        }
        if (!g_legacy_buttons_seen) {  // the existing middle-button fallback is independent of left/right pairing
            if (buttons & RI_MOUSE_MIDDLE_BUTTON_DOWN) io.AddMouseButtonEvent(2, true);
            if (buttons & RI_MOUSE_MIDDLE_BUTTON_UP) io.AddMouseButtonEvent(2, false);
        }
        if (cap) {
            // left/right from the record: its button message stands for it when one comes (kRawWaitMs), else it does
            static constexpr struct {
                int button;
                uint16_t flag;
                bool down;
            } kLeftRight[] = {{0, RI_MOUSE_LEFT_BUTTON_DOWN, true}, {0, RI_MOUSE_LEFT_BUTTON_UP, false},
                              {1, RI_MOUSE_RIGHT_BUTTON_DOWN, true}, {1, RI_MOUSE_RIGHT_BUTTON_UP, false}};
            for (const auto& e : kLeftRight)
                if (buttons & e.flag) {
                    if (e.down) ++(e.button ? g_cc.right_raw : g_cc.left_raw);
                    g_raw_buttons.raw(e.button, e.down, m.time, t, g_vx, g_vy);
                }
        }
        if ((buttons & RI_MOUSE_WHEEL) && !g_legacy_wheel_seen) io.AddMouseWheelEvent(0, static_cast<float>(data) / WHEEL_DELTA);
    }
    if (cap && !focus_lost) {  // never feed a due raw press into the frame that clears the mouse for focus loss
        raws.clear();
        g_raw_buttons.due(t, &raws);
        feed_raw_presses(io, raws, space);
    }
    const bool feeding = capturing();  // one answer for the feed and the snapshot
    if (feeding) feed_pad(io);
    latch_snapshot(pointer_moved, feeding);
    // one line per capture, 2 s in: which input reaches the overlay (was every 2 s while open)
    static bool capture_was = false, stats_done = false;
    const bool cap_now = capturing();
    if (cap_now && !capture_was) {
        g_last_stats = t;
        stats_done = false;
    }
    capture_was = cap_now;
    if (cap_now && !stats_done && t - g_last_stats >= 2000) {
        stats_done = true;
        logf(KILN_LOG_INFO, "ui: input while capturing: %llu WM_MOUSEMOVE, %llu button msgs, %llu raw mouse (%llu absolute); cursor (%.0f, %.0f)",
             static_cast<unsigned long long>(g_n_move.load()), static_cast<unsigned long long>(g_n_buttons.load()),
             static_cast<unsigned long long>(g_n_raw.load()), static_cast<unsigned long long>(g_n_raw_abs.load()), io.MousePos.x, io.MousePos.y);
    }
}

void input_new_frame(float width, float height, void (*backend_new_frame)()) {
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    const int before = ctx ? ctx->InputEventsQueue.Size : 0;
    if (backend_new_frame) backend_new_frame();
    else ImGui_ImplWin32_NewFrame();
    if (!ctx) return;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(width, height);  // the backend gave the client area's size: Kiln draws on the swapchain
    // The backend's own position (the system cursor, when no WM_MOUSEMOVE tracks the window: its fallback) comes after
    // the replayed input. It is in client coordinates: onto the swapchain. While Kiln has the mouse and its own pointer,
    // it is dropped: Kiln's pointer is the one drawn and hit (a press of this batch would land at Kiln's pointer and the
    // frame after draw the cursor at the system's).
    const bool cap = capturing();
    const pointer::Space space = pointer_space(width, height);
    ImVector<ImGuiInputEvent>& events = ctx->InputEventsQueue;
    for (int i = before; i < events.Size;) {
        ImGuiInputEvent& e = events[i];
        if (e.Type != ImGuiInputEventType_MousePos) {
            ++i;
            continue;
        }
        const bool valid = e.MousePos.PosX > -FLT_MAX && e.MousePos.PosY > -FLT_MAX;
        if (cap && (g_vx >= 0 || !valid)) {
            events.erase(events.Data + i);
            ++g_cc.backend_dropped;
            continue;
        }
        if (valid) {
            e.MousePos.PosX = space.map_x(e.MousePos.PosX);
            e.MousePos.PosY = space.map_y(e.MousePos.PosY);
            if (cap) {  // Kiln had no pointer yet this capture: this one is Kiln's from here on
                g_vx = e.MousePos.PosX;
                g_vy = e.MousePos.PosY;
                ++g_cc.backend_taken;
            }
        }
        ++i;
    }
}

namespace {

// The capture's pointer space for kiln.log: a client area other than the swapchain shows Windows scaling the window
// (a DPI override), and its scale.
void say_pointer_space() {
    const DpiCalls& d = dpi_calls();
    const ImVec2 ds = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2(0, 0);
    const pointer::Space sp = pointer_space(ds.x, ds.y);
    const HWND h = g_attached;
    void* wc = h && d.window_context ? d.window_context(h) : nullptr;
    const UINT dpi = h && d.window_dpi ? d.window_dpi(h) : 0;
    void* tc = d.thread_context ? d.thread_context() : nullptr;
    logf(KILN_LOG_INFO, "ui: pointer space: client %dx%d (window DPI awareness %s, DPI %u), swapchain %.0fx%.0f, render "
         "thread awareness %s: %s", sp.client_w, sp.client_h, awareness_name(wc), dpi, ds.x, ds.y, awareness_name(tc),
         sp.identity() ? "window positions used as they are" : "window positions scaled onto the swapchain");
}

void say_capture_counts() {
    const CaptureCounts& c = g_cc;
    const auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    logf(KILN_LOG_INFO, "ui: this capture's mouse: %llu window moves; left presses %llu as messages, %llu as raw records "
         "(%llu raw only, fed to the menu); right presses %llu as messages, %llu as raw records; %llu leaves, %llu focus "
         "losses, %llu presses a frame later after one, pointer given back %llu times; the backend's positions %llu "
         "dropped, %llu taken", u(c.moves), u(c.left_msg), u(c.left_raw), u(c.raw_only), u(c.right_msg), u(c.right_raw),
         u(c.leaves), u(c.focus_lost), u(c.deferred), u(c.reasserted), u(c.backend_dropped), u(c.backend_taken));
}

}  // namespace

void input_cursor_release() {
    g_cursor_released.store(true);
    if (const HWND h = g_attached) {
        // Cleanup cannot depend on another render frame. On unload the window thread may already be stopping:
        // ask it synchronously with a bounded wait, then leave a queued restore if it was busy.
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(h, kRestoreCursorMsg, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &result))
            PostMessageW(h, kRestoreCursorMsg, 0, 0);
    }
    // No ShowCursor counter or global cursor was changed: process/thread teardown also releases SetCursor(nullptr)
    // after a fatal crash, when neither this cleanup nor a window procedure can run.
}

void input_capture_changed() {
    const bool cap = capturing();
    if (cap == g_was_capturing) return;
    g_was_capturing = cap;
    if (cap) {
        g_cursor_released.store(false);
        // The mouse input of play, still queued, is not the new screen's: during play the game keeps its cursor at the
        // window's centre for mouse look, so an attack click from just before the screen opened (or seconds of them,
        // after a hitch) clicked whatever the screen has there (a Close button, "Clear the list").
        std::lock_guard<std::mutex> lk(g_qmu);
        g_queue.erase(std::remove_if(g_queue.begin(), g_queue.end(),
                                     [](const Msg& x) { return x.msg == kRawMouseMsg || is_mouse_msg(x.msg); }),
                      g_queue.end());
    }
    if (ImGui::GetCurrentContext()) {
        ImGuiIO& io = ImGui::GetIO();
        io.MouseDrawCursor = cap;
        if (cap)  // a button held in play (the game had its press) is up for the screen: its release clicks nothing
            for (int b = 0; b < ImGuiMouseButton_COUNT; ++b) io.AddMouseButtonEvent(b, false);
        if (!cap) {
            io.ClearInputKeys();
            g_pad_fed.reset();
            g_nav_stick.reset();
            // the next screen starts from what the pads do then, not from the press that closed this one
            std::lock_guard<std::mutex> lk(g_pad_mu);
            g_pads.reset();
        }
    }
    if (g_real_clip_cursor) {
        if (cap) g_real_clip_cursor(nullptr);
        else if (g_game_clipped) g_real_clip_cursor(&g_game_clip);
    }
    // SetCursor belongs on the window's thread: the system arrow hidden for the capture (shown under Wine) and back after
    if (g_attached) PostMessageW(g_attached, cap ? kShowCursorMsg : kRestoreCursorMsg, 0, 0);
    if (!cap) say_capture_counts();
    logf(KILN_LOG_INFO, "ui: input capture %s", cap ? "on" : "off");
    g_vx = g_vy = -1;
    g_raw_buttons.clear();
    g_focus_cleared = false;
    if (cap) {
        g_cc = CaptureCounts{};
        g_move_time_known = false;
        say_pointer_space();
    }
}

KilnResult input_feed_subscribe(KilnOwner owner, KilnUiWindowInputFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    auto sub = std::make_shared<FeedSub>();
    sub->owner = owner;
    sub->fn = fn;
    sub->user = user;
    std::lock_guard lk(g_feed_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    sub->handle = next_handle();
    if (out) *out = sub->handle;
    g_feed_subs.push_back(std::move(sub));
    g_feed_count.store(static_cast<uint32_t>(g_feed_subs.size()), std::memory_order_release);
    return KILN_OK;
}

KilnResult input_feed_unsubscribe(KilnHandle h) {
    std::shared_ptr<FeedSub> removed;
    {
        std::lock_guard lk(g_feed_mu);
        const auto it = std::find_if(g_feed_subs.begin(), g_feed_subs.end(), [&](const auto& s) { return s->handle == h; });
        if (it != g_feed_subs.end()) {
            removed = *it;
            removed->active.store(false, std::memory_order_release);
            g_feed_retiring[h] = removed;
            g_feed_subs.erase(it);
            g_feed_count.store(static_cast<uint32_t>(g_feed_subs.size()), std::memory_order_release);
        } else if (const auto r = g_feed_retiring.find(h); r != g_feed_retiring.end()) {
            removed = r->second;
        }
    }
    if (!removed) return KILN_ERR_NOT_FOUND;
    // A call in flight ends first (never waited for under g_feed_mu: the callback may itself unsubscribe). Inside another
    // kiln.ui callback this only tries, so two callbacks cancelling each other cannot deadlock their threads.
    auto drain = removed->drain(t_callback != nullptr);
    if (!drain.owns_lock()) return KILN_ERR_WRONG_THREAD;
    std::lock_guard lk(g_feed_mu);
    g_feed_retiring.erase(h);
    return KILN_OK;
}

void input_owner_retired(KilnOwner owner) {
    {
        std::lock_guard lk(g_feed_mu);
        if (retire_owner_subs(g_feed_subs, owner))
            g_feed_count.store(static_cast<uint32_t>(g_feed_subs.size()), std::memory_order_release);
    }
    std::lock_guard lk(g_ptr_mu);
    if (retire_owner_subs(g_ptr_subs, owner)) g_ptr_count.store(static_cast<uint32_t>(g_ptr_subs.size()), std::memory_order_release);
}

KilnResult input_pointer_subscribe(KilnOwner owner, KilnUiPointerFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    auto sub = std::make_shared<PointerSub>();
    sub->owner = owner;
    sub->fn = fn;
    sub->user = user;
    std::lock_guard lk(g_ptr_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    sub->handle = next_handle();
    if (out) *out = sub->handle;
    g_ptr_subs.push_back(std::move(sub));
    g_ptr_count.store(static_cast<uint32_t>(g_ptr_subs.size()), std::memory_order_release);
    return KILN_OK;
}

KilnResult input_pointer_unsubscribe(KilnHandle h) {
    std::shared_ptr<PointerSub> removed;
    {
        std::lock_guard lk(g_ptr_mu);
        const auto it = std::find_if(g_ptr_subs.begin(), g_ptr_subs.end(), [&](const auto& s) { return s->handle == h; });
        if (it != g_ptr_subs.end()) {
            removed = *it;
            removed->active.store(false, std::memory_order_release);
            g_ptr_retiring[h] = removed;
            g_ptr_subs.erase(it);
            g_ptr_count.store(static_cast<uint32_t>(g_ptr_subs.size()), std::memory_order_release);
        } else if (const auto r = g_ptr_retiring.find(h); r != g_ptr_retiring.end()) {
            removed = r->second;
        }
    }
    if (!removed) return KILN_ERR_NOT_FOUND;
    auto drain = removed->drain(t_callback != nullptr);  // as input_feed_unsubscribe
    if (!drain.owns_lock()) return KILN_ERR_WRONG_THREAD;
    std::lock_guard lk(g_ptr_mu);
    g_ptr_retiring.erase(h);
    return KILN_OK;
}

uint32_t input_take_pressed(uint32_t* mods) {
    const uint32_t vk = g_pressed_vk.exchange(0);
    if (mods) *mods = g_pressed_mods.load();
    return vk;
}

// The names are key_names.h's (the same table as Kiln.Ui's KeyNames: keybinds.json and the Keys page use them).
static_assert(VK_OEM_3 == 0xC0 && VK_OEM_8 == 0xDF && VK_OEM_102 == 0xE2 && VK_OEM_CLEAR == 0xFE && VK_F24 == 0x87 &&
                  VK_NUMPAD0 == 0x60 && VK_LSHIFT == 0xA0 && VK_SNAPSHOT == 0x2C && KILN_UI_VK_WHEEL_UP == 0x100 &&
                  KILN_UI_VK_WHEEL_RIGHT == 0x103,
              "key_names.h's codes are Windows' and kiln_ui.h's");
void key_name(uint32_t vk, char* out, size_t cap) { keys::name(vk, out, cap); }

}  // namespace kui
