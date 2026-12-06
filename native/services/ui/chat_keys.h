// SPDX-License-Identifier: MIT
// One narrowly focused window-thread -> UI-thread chat key router.
// Preserves PR #63's history behaviour; completion is inert until the client
// explicitly supplies live suggestions for the focused native chat editor.
#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <deque>
#include <mutex>

#include "key_names.h"
#include "pad_keys.h"

namespace kui::chat_keys {

enum class Action : uint8_t {
    Older = 1, Newer = 2,
    CompleteNext = 3, CompletePrevious = 4,
    SelectOlder = 5, SelectNewer = 6, Dismiss = 7,
    SearchStart = 8, SearchOlder = 9, SearchNewer = 10,
    SearchAccept = 11, SearchCancel = 12, SearchBackspace = 13,
    SearchCharacter = 14,
    Choose = 15,  // Enter (or the pad's A) in a chat line's open choices list (Kiln.Ui ChatActionPopup)
    // The chat log panel (Kiln.Ui ChatLogPanel, #44 S4.2), on a queue of its own (take_log): the panel's binding opened or
    // closed it, or a key or a typed character while it is open.
    LogOpen = 16, LogClose = 17, LogOlder = 18, LogNewer = 19, LogPageOlder = 20, LogPageNewer = 21,
    LogAccept = 22, LogBack = 23, LogCopy = 24, LogFilterNext = 25, LogFilterPrevious = 26,
    LogBackspace = 27, LogCharacter = 28
};

// A binding's key that types a character in a text field (no Ctrl or Alt held): Space, digits, letters, the keypad's
// digits and operators, punctuation. Its WM_CHAR is kept from the field when the press opened or closed the panel.
constexpr bool types_character(uint32_t vk, uint32_t mods) {
    return (mods & 5u) == 0 && (vk == 0x20 || (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
                                (vk >= 0x60 && vk <= 0x6F && vk != 0x6C) || keys::oem(vk));
}

// What ends a history browse: actual typed characters, not the transient
// before/after difference of the game's own chat widget.
constexpr bool inserts_text(uint32_t ch) { return (ch >= 0x20 && ch != 0x7f) || ch == '\t'; }
// Keys changing the text without a character. 1=Ctrl, 2=Shift, 4=Alt.
constexpr bool edits_text(uint32_t vk, uint32_t mods) {
    constexpr uint32_t kBack = 0x08, kDelete = 0x2E, kInsert = 0x2D, kCtrl = 1, kShift = 2;
    return vk == kBack || vk == kDelete || ((mods & kShift) && vk == kInsert) ||
           ((mods & kCtrl) && (vk == 'V' || vk == 'X' || vk == 'Z' || vk == 'Y'));
}

class Router {
    struct LogBinding { uint32_t code, mods; };
public:
    void focus(bool yes) {
        if (!yes) {
            active_.store(false, std::memory_order_release);
            std::lock_guard lock(mu_);
            pending_.clear();
            tab_character_.store(false, std::memory_order_release);
            tab_down_.store(false, std::memory_order_release);
            completion_.store(0, std::memory_order_release);
            searching_.store(false, std::memory_order_release);
            ctrl_r_down_.store(false, std::memory_order_release);
            enter_down_.store(false, std::memory_order_release);
            enter_char_pending_.store(false, std::memory_order_release);
            escape_char_pending_.store(false, std::memory_order_release);
            choice_enter_held_.store(false, std::memory_order_release);
            choice_escape_held_.store(false, std::memory_order_release);
            keyboard_.store(false, std::memory_order_release);  // a pad keyboard request belongs to this focus
            for (auto& held : search_keys_down_) held.store(false, std::memory_order_release);
            log_open_.store(false, std::memory_order_release);  // the chat closed: so did its log panel
            log_chord_down_.store(false, std::memory_order_release);
            log_char_guard_.store(false, std::memory_order_release);
            log_pending_.clear();
        } else {
            active_.store(true, std::memory_order_release);
        }
    }

    bool focused() const { return active_.load(std::memory_order_acquire); }

    // Called from the UI thread after validated native chat input readback.
    // The lower bit enables completion. Never consume Tab with no live
    // candidates unless its list was already activated. Native chat keeps its
    // ordinary Tab behaviour when no candidates exist.
    // `choices`: a clicked chat line's choices list is open (Kiln.Ui ChatActionPopup, 0.2.0-dev.32.13): Up/Down, Tab and
    // Shift+Tab move its selection, Enter picks, Esc closes it; none of them reaches the game's chat field meanwhile.
    void completion(bool enabled, bool suggestions, bool list_open, bool choices = false) {
        constexpr uint8_t kEnabled = 1, kSuggestions = 2, kList = 4, kChoices = 8;
        const uint8_t bits = enabled ? static_cast<uint8_t>(kEnabled |
                                (suggestions ? kSuggestions : 0) | (list_open ? kList : 0) |
                                (choices ? kChoices : 0)) : 0;
        completion_.store(bits, std::memory_order_release);
        if (!enabled) tab_character_.store(false, std::memory_order_release);
    }

    // History and completion are independent user options. Preserve history
    // as enabled in this standalone router's original host tests by default.
    void history(bool enabled) {
        history_.store(enabled, std::memory_order_release);
        if (!enabled) search(false);
    }

    void search_enabled(bool enabled) {
        search_enabled_.store(enabled, std::memory_order_release);
        if (!enabled) search(false);
    }
    bool searching() const { return searching_.load(std::memory_order_acquire); }
    // The UI thread closes search after an accept/cancel. No game input is changed here.
    void search(bool active) {
        searching_.store(active, std::memory_order_release);
        // Keep the paired Enter WM_CHAR guarded until it arrives, even after accept.
    }
    // IME owns the keyboard once a composition starts; native search fails closed.
    void ime_started() {
        std::lock_guard lock(mu_);
        log_char_guard_.store(false, std::memory_order_release);  // committed IME text is no longer the binding's character
        if (log_open_.exchange(false, std::memory_order_acq_rel)) {  // the IME types into the field: the panel closes
            log_pending_.clear();
            log_pending_.push_back({Action::LogClose, 0});
        }
        if (!searching_.exchange(false, std::memory_order_acq_rel)) return;
        pending_.clear();
        pending_.push_back({Action::SearchCancel, 0});
    }
    // Window-thread WM_CHAR, before anything else: the Enter or Esc character paired with a keydown this router took (a
    // search's accept or cancel, a choices list's pick or close) never reaches the game's chat field.
    bool guarded_character(uint32_t ch) {
        if (!focused()) return false;
        if (ch == 0x0d && enter_char_pending_.exchange(false, std::memory_order_acq_rel)) return true;
        if (ch == 0x1b && escape_char_pending_.exchange(false, std::memory_order_acq_rel)) return true;
        return false;
    }
    bool choices_open() const {
        constexpr uint8_t kEnabled = 1, kChoices = 8;
        const uint8_t comp = completion_.load(std::memory_order_acquire);
        return (comp & kEnabled) && (comp & kChoices);
    }

    // Window-thread WM_CHAR. Search is deliberately separate from Enshrouded's edit.
    // The game must not see even a single typed character while this is active.
    bool search_character(uint32_t ch) {
        if (!focused()) return false;
        if (ch == 0x0d && enter_char_pending_.exchange(false, std::memory_order_acq_rel)) return true;
        if (ch == 0x1b && escape_char_pending_.exchange(false, std::memory_order_acq_rel)) return true;
        if (!searching()) return false;
        if (ch == 0x0d) { // legacy WM_CHAR without a preceding native keydown
            if (!enter_down_.exchange(true, std::memory_order_acq_rel)) {
                std::lock_guard lock(mu_);
                if (pending_.size() < 32) pending_.push_back({Action::SearchAccept, 0});
            }
            return true;
        }
        if (ch == 0x09 || ch == 0x1b || ch < 0x20 || ch == 0x7f) return true;
        std::lock_guard lock(mu_);
        if (pending_.size() < 32) pending_.push_back({Action::SearchCharacter, ch});
        return true;
    }

    // Raw/legacy keydown is deduplicated by input.cpp. This method MUST never
    // swallow key releases; native game input needs those to avoid stuck keys.
    // `scan`: the press's scan code (0: none), for a log panel binding on a punctuation key's place (key_names.h).
    bool key(uint32_t vk, uint32_t mods, bool down, uint32_t scan = 0) {
        constexpr uint32_t kUp = 0x26, kDown = 0x28, kTab = 0x09, kEscape = 0x1b;
        constexpr uint32_t kReturn = 0x0d, kBack = 0x08, kCtrl = 1, kShift = 2, kAlt = 4;
        const auto binding = log_binding_.load(std::memory_order_acquire);
        if (!down) {
            if (vk == kTab) tab_down_.store(false, std::memory_order_release);
            if (vk < search_keys_down_.size()) search_keys_down_[vk].store(false, std::memory_order_release);
            if (vk == 'R') ctrl_r_down_.store(false, std::memory_order_release);
            // Keep Escape's paired-character guard across key-up too: Proton
            // can deliver the WM_CHAR after the release, as with Enter.
            if (vk == kReturn) {
                enter_down_.store(false, std::memory_order_release);
                choice_enter_held_.store(false, std::memory_order_release);
                // A delayed WM_CHAR can follow key-up on Proton. Keep its
                // one-character guard until it arrives or another press starts.
            }
            if (vk == kEscape) choice_escape_held_.store(false, std::memory_order_release);
            if (log_matches(vk, scan, binding)) log_chord_down_.store(false, std::memory_order_release);
            return false; // NEVER intercept releases, including search's
        }
        if (!focused()) return false;
        // The character guard of the log panel's binding lasts until the next press of another key.
        if (!log_matches(vk, scan, binding)) log_char_guard_.store(false, std::memory_order_release);
        // The rest of a held Enter or Esc whose press a chat line's choices list took (the key's auto-repeat, with its
        // WM_CHAR) is the list's until the release, also once the pick or the close shut the list: it never sends the
        // line (with the text a "suggest" choice just put in the field) or closes the chat.
        if ((vk == kReturn && choice_enter_held_.load(std::memory_order_acquire)) ||
            (vk == kEscape && choice_escape_held_.load(std::memory_order_acquire))) {
            (vk == kReturn ? enter_char_pending_ : escape_char_pending_).store(true, std::memory_order_release);
            return true;
        }
        // A previous accepted Enter may not have produced WM_CHAR. Disarm
        // that stale guard on the next physical press before native chat can
        // handle a completely new Enter normally.
        if (vk == kReturn && !searching())
            enter_char_pending_.store(false, std::memory_order_release);
        if (vk == kEscape && !searching())
            escape_char_pending_.store(false, std::memory_order_release);
        const bool history_enabled = history_.load(std::memory_order_acquire);
        const bool can_search = history_enabled && search_enabled_.load(std::memory_order_acquire);
        if (can_search && !log_open() && vk == 'R' && (mods == kCtrl || mods == (kCtrl | kShift))) {
            if (!searching() && mods != kCtrl) return false;
            std::lock_guard lock(mu_);
            if (pending_.size() >= 32) {
                // In an active search, a stalled UI thread must never let
                // Ctrl+R escape to the game's editor. Drop only the action.
                ctrl_r_down_.store(true, std::memory_order_release);
                return searching();
            }
            if (!ctrl_r_down_.exchange(true, std::memory_order_acq_rel)) {
                const bool was_open = searching_.exchange(true, std::memory_order_acq_rel);
                if (!was_open) pending_.clear(); // stale history/completion events must not run inside search
                pending_.push_back({!was_open ? Action::SearchStart :
                                    mods == kCtrl ? Action::SearchOlder : Action::SearchNewer, 0});
                completion_.store(0, std::memory_order_release);
            }
            return true;
        }
        if (searching()) {
            // A search is its own text-entry mode: no typing or editing reaches
            // the underlying editor. Alt+Tab/system shortcuts stay with Windows.
            // Alt-only shortcuts belong to Windows. AltGr is Ctrl+Alt on
            // Windows/Proton, so its printable characters must stay in the
            // private search query instead of leaking into the game editor.
            if ((mods & kAlt) && !(mods & kCtrl)) return false;
            Action action{};
            if (mods == 0 && (vk == kReturn || vk == kTab)) action = Action::SearchAccept;
            else if (mods == 0 && vk == kEscape) action = Action::SearchCancel;
            else if (mods == 0 && vk == kBack) action = Action::SearchBackspace;
            else if (mods == 0 && vk == kUp) action = Action::SearchNewer;
            else if (mods == 0 && vk == kDown) action = Action::SearchOlder;
            if (action != Action{}) {
                std::lock_guard lock(mu_);
                if (pending_.size() >= 32) {
                    // Always swallow an active search's keydowns, even when
                    // no more actions can be queued. In particular, Enter
                    // must never reach Enshrouded and send the saved draft.
                    // Keep paired WM_CHAR guards for these dropped presses.
                    if (vk == kTab) {
                        tab_down_.store(true, std::memory_order_release);
                        tab_character_.store(true, std::memory_order_release);
                    } else if (vk == kReturn) {
                        enter_down_.store(true, std::memory_order_release);
                        enter_char_pending_.store(true, std::memory_order_release);
                    } else if (vk == kEscape) {
                        escape_char_pending_.store(true, std::memory_order_release);
                    }
                    return true;
                }
                if (vk == kTab) {
                    if (!tab_down_.exchange(true, std::memory_order_acq_rel))
                        pending_.push_back({action, 0});
                    tab_character_.store(true, std::memory_order_release);
                } else if (vk == kEscape) {
                    escape_char_pending_.store(true, std::memory_order_release);
                    if (vk >= search_keys_down_.size() ||
                        !search_keys_down_[vk].exchange(true, std::memory_order_acq_rel))
                        pending_.push_back({action, 0});
                } else if (vk == kReturn) {
                    if (!enter_down_.exchange(true, std::memory_order_acq_rel))
                        pending_.push_back({action, 0});
                    enter_char_pending_.store(true, std::memory_order_release);
                } else if (vk >= search_keys_down_.size() ||
                           !search_keys_down_[vk].exchange(true, std::memory_order_acq_rel))
                    pending_.push_back({action, 0});
            }
            return true; // every other edit key is swallowed without action
        }

        if (choices_open()) {
            // A chat line's choices list (Kiln.Ui ChatActionPopup) owns these keys while it is open; typing still edits.
            Action pick{};
            if (mods == 0 && vk == kReturn) pick = Action::Choose;
            else if (mods == 0 && vk == kEscape) pick = Action::Dismiss;
            else if (mods == 0 && vk == kUp) pick = Action::SelectOlder;
            else if (mods == 0 && vk == kDown) pick = Action::SelectNewer;
            else if (vk == kTab && (mods == 0 || mods == kShift))
                pick = mods == kShift ? Action::CompletePrevious : Action::CompleteNext;
            if (pick != Action{}) {
                // Enter and Esc are taken once per press (raw and legacy keydowns, auto-repeat) with their paired WM_CHAR,
                // even when the queue is full: a dropped pick must never send the chat line or close the chat.
                bool first = true;
                if (vk == kReturn) {
                    first = !enter_down_.exchange(true, std::memory_order_acq_rel);
                    enter_char_pending_.store(true, std::memory_order_release);
                    choice_enter_held_.store(true, std::memory_order_release);
                } else if (vk == kEscape) {
                    first = !search_keys_down_[vk].exchange(true, std::memory_order_acq_rel);
                    escape_char_pending_.store(true, std::memory_order_release);
                    choice_escape_held_.store(true, std::memory_order_release);
                } else if (vk == kTab) {
                    first = !tab_down_.exchange(true, std::memory_order_acq_rel);
                    tab_character_.store(true, std::memory_order_release);
                }
                std::lock_guard lock(mu_);
                if (first && active_.load(std::memory_order_acquire) && pending_.size() < 32) pending_.push_back({pick, 0});
                return true;
            }
        }

        if (binding.code != 0 && (log_open() || (log_matches(vk, scan, binding) && mods == binding.mods)))
            return log_press(vk, mods, scan, binding);

        constexpr uint8_t kEnabled = 1, kSuggestions = 2, kList = 4;
        const uint8_t comp = completion_.load(std::memory_order_acquire);
        const bool completion_enabled = (comp & kEnabled) != 0;
        const bool list_open = completion_enabled && (comp & kList) != 0;
        const bool has_candidates = completion_enabled && (comp & kSuggestions) != 0;
        Action action{};

        if (vk == kTab && (mods == 0 || mods == kShift) && (has_candidates || list_open)) {
            action = mods == kShift ? Action::CompletePrevious : Action::CompleteNext;
        } else if (vk == kEscape && mods == 0 && list_open) {
            action = Action::Dismiss;
        } else if (vk == kUp || vk == kDown) {
            if (list_open && mods == 0) {
                action = vk == kUp ? Action::SelectOlder : Action::SelectNewer;
            } else if (history_enabled && (mods == 0 || (list_open && mods == kCtrl))) {
                action = vk == kUp ? Action::Older : Action::Newer;
            } else return false;
        } else return false;

        std::lock_guard lock(mu_);
        if (!active_.load(std::memory_order_acquire) || pending_.size() >= 32) return false;
        if (vk == kTab) {
            if (!tab_down_.exchange(true, std::memory_order_acq_rel))
                pending_.push_back({action, 0});
            tab_character_.store(true, std::memory_order_release);
            return true;
        }
        pending_.push_back({action, 0});
        return true;
    }

    // A controller's press or release in the focused chat field (lane chat-pad, #44 phase 5; input.cpp's XInput hook,
    // on the thread the game polls the pad from). `vk`: kiln.ui's pad codes (pad_keys.h, 0x200 + XInput's bit), `mods`:
    // the shoulders and triggers held (pad_keys.h kMod*). The same rules as the keys above, on the pad's buttons:
    // D-pad Up/Down = Up/Down, RB = Tab, LB = Shift+Tab, B = Esc (list open only), and Y asks for the game's own
    // virtual keyboard for the field (pad_keyboard). True takes the press (hidden from the game until its release);
    // releases, chords and every other button are never taken. Nothing is taken while a Ctrl+R search is open.
    bool pad(uint32_t vk, uint32_t mods, bool down) {
        constexpr uint32_t kPadUp = pad::kVkFirst + 0, kPadDown = pad::kVkFirst + 1, kPadLB = pad::kVkFirst + 8,
                           kPadRB = pad::kVkFirst + 9, kPadA = pad::kVkFirst + 12, kPadB = pad::kVkFirst + 13,
                           kPadY = pad::kVkFirst + 15;
        constexpr uint32_t kPadX = pad::kVkFirst + 14;
        if (!down || !focused() || searching()) return false;
        if (mods == 0 && choices_open()) {
            // a chat line's open choices list: D-pad Up/Down and RB/LB move, A picks, B closes
            Action pick{};
            if (vk == kPadUp) pick = Action::SelectOlder;
            else if (vk == kPadDown) pick = Action::SelectNewer;
            else if (vk == kPadRB) pick = Action::CompleteNext;
            else if (vk == kPadLB) pick = Action::CompletePrevious;
            else if (vk == kPadA) pick = Action::Choose;
            else if (vk == kPadB) pick = Action::Dismiss;
            if (pick != Action{}) {
                std::lock_guard lock(mu_);
                if (active_.load(std::memory_order_acquire) && pending_.size() < 32) pending_.push_back({pick, 0});
                return true;
            }
        }
        const auto binding = log_binding_.load(std::memory_order_acquire);
        if (binding.code != 0) {
            // the chat log panel: its binding ("Pad:" and a button) opens it; open, the D-pad moves, LB/RB page, A puts the
            // line in the field, B steps back, X the next filter, the binding again closes it; Y still asks for the keyboard
            const bool chord = pad::is_pad(vk) && vk == binding.code && mods == binding.mods;
            Action action{};
            if (log_open() && mods == 0) {
                if (vk == kPadUp) action = Action::LogOlder;
                else if (vk == kPadDown) action = Action::LogNewer;
                else if (vk == kPadLB) action = Action::LogPageOlder;
                else if (vk == kPadRB) action = Action::LogPageNewer;
                else if (vk == kPadA) action = Action::LogAccept;
                else if (vk == kPadB) action = Action::LogBack;
                else if (vk == kPadX) action = Action::LogFilterNext;
            }
            if (action == Action{} && chord) action = log_open() ? Action::LogClose : Action::LogOpen;
            if (action != Action{}) {
                log_push(action, 0);
                return true;
            }
        }
        if (mods != 0) return false;
        if (vk == kPadY) {
            if (!pad_keyboard_.load(std::memory_order_acquire)) return false;
            keyboard_.store(true, std::memory_order_release);
            return true;
        }
        constexpr uint8_t kEnabled = 1, kSuggestions = 2, kList = 4;
        const uint8_t comp = completion_.load(std::memory_order_acquire);
        const bool list_open = (comp & kEnabled) && (comp & kList);
        const bool has_candidates = (comp & kEnabled) && (comp & kSuggestions);
        Action action{};
        if (vk == kPadUp || vk == kPadDown) {
            if (list_open) action = vk == kPadUp ? Action::SelectOlder : Action::SelectNewer;
            else if (history_.load(std::memory_order_acquire)) action = vk == kPadUp ? Action::Older : Action::Newer;
            else return false;
        } else if (vk == kPadRB || vk == kPadLB) {
            if (!has_candidates && !list_open) return false;
            action = vk == kPadRB ? Action::CompleteNext : Action::CompletePrevious;
        } else if (vk == kPadB) {
            if (!list_open) return false;
            action = Action::Dismiss;
        } else return false;
        std::lock_guard lock(mu_);
        if (!active_.load(std::memory_order_acquire) || pending_.size() >= 32) return false;
        pending_.push_back({action, 0});
        return true;
    }

    // The pad's Y may ask for the game's virtual keyboard (chat_input_probe.cpp: kiln.json ui.chatPad and the sigdb
    // feature chat.ui.padkeyboard).
    void pad_keyboard(bool enabled) {
        pad_keyboard_.store(enabled, std::memory_order_release);
        if (!enabled) keyboard_.store(false, std::memory_order_release);
    }
    // An accepted Y press waits (a cheap check before the scoped hook looks at the field).
    bool keyboard_pending() const { return keyboard_.load(std::memory_order_acquire); }
    // UI thread, in the scoped TextInputProcess for the focused field: one request per accepted Y press.
    bool take_keyboard() {
        if (!focused()) return false;
        return keyboard_.exchange(false, std::memory_order_acq_rel);
    }

    // ---- the chat log panel (Kiln.Ui ChatLogPanel, #44 S4.2) ----
    // Its Kiln key binding (kiln.chat.log, default PageUp), handed over by Kiln.Ui (chat_completion op 6): a key's binding
    // code (key_names.h: a punctuation key's place, else the virtual key) or a pad code (pad_keys.h), with its modifiers
    // (1 Ctrl, 2 Shift, 4 Alt; pad: kMod*). 0: no binding (None, or no chat log): the panel never opens.
    void log_key(uint32_t code, uint32_t mods) {
        log_binding_.store({code, mods}, std::memory_order_release);
        if (code == 0) log_close();
    }
    bool log_enabled() const { return log_binding_.load(std::memory_order_acquire).code != 0; }
    bool log_open() const { return log_open_.load(std::memory_order_acquire); }
    // Kiln.Ui closed the panel (Enter took a line, Esc with an empty search, the Close button): the field's keys are the
    // game's again. A held Enter's or Esc's auto-repeat stays the panel's until its release (choice_*_held_).
    void log_close() {
        std::lock_guard lock(mu_);
        log_open_.store(false, std::memory_order_release);
        log_pending_.clear();
    }
    // Window-thread WM_CHAR: the character of the press of the panel's binding that opened or closed it.
    bool log_guarded_character(uint32_t ch) {
        if (!focused()) return false;
        return ch >= 0x20 && log_char_guard_.exchange(false, std::memory_order_acq_rel);
    }
    // Window-thread WM_CHAR while the panel is open: typed text goes to its search, never to the field behind it. Control
    // characters (Ctrl+C's, Backspace's) are dropped; Enter, Esc and Tab come as keys.
    bool log_character(uint32_t ch) {
        std::lock_guard lock(mu_);
        if (!focused() || !log_open()) return false;
        if (ch < 0x20 || ch == 0x7f) return true;
        if (log_pending_.size() < kLogQueue) log_pending_.push_back({Action::LogCharacter, ch});
        return true;
    }
    // Kiln.Ui (chat_completion op 7, any thread): the panel's next action, with its character for LogCharacter.
    bool take_log(Action& out, uint32_t* character = nullptr) {
        std::lock_guard lock(mu_);
        if (log_pending_.empty()) return false;
        out = log_pending_.front().action;
        if (character) *character = log_pending_.front().character;
        log_pending_.pop_front();
        return true;
    }

    // The game accepts a literal '\t' in WM_CHAR. Only swallow one that is
    // paired with an accepted Tab keydown in this focused chat input.
    bool take_tab_character() {
        if (!focused()) return false;
        return tab_character_.exchange(false, std::memory_order_acq_rel);
    }

    // Called only on the game's UI thread from the scoped TextInputProcess.
    bool take(Action& out, uint32_t* character = nullptr) {
        std::lock_guard lock(mu_);
        if (pending_.empty() || !active_.load(std::memory_order_acquire)) return false;
        out = pending_.front().action;
        if (character) *character = pending_.front().character;
        pending_.pop_front();
        return true;
    }

private:
    static constexpr size_t kLogQueue = 32;

    static bool log_matches(uint32_t vk, uint32_t scan, LogBinding binding) {
        const uint32_t bound = binding.code;
        return bound != 0 && !pad::is_pad(bound) && vk < 0x100 && keys::matches(bound, vk, scan);
    }

    // Queues a panel action (opening and closing switch the panel at once, so the very next key is routed right).
    void log_push(Action action, uint32_t character) {
        std::lock_guard lock(mu_);
        if (!active_.load(std::memory_order_acquire) || !log_enabled()) return;
        if (action == Action::LogOpen) log_open_.store(true, std::memory_order_release);
        if (action == Action::LogClose) {
            log_open_.store(false, std::memory_order_release);
            log_pending_.clear();
        }
        if (log_pending_.size() < kLogQueue) log_pending_.push_back({action, character});
    }

    // A key press while the panel is open, or the press of its binding: always taken (but Alt's system shortcuts), each
    // once per press (raw and legacy keydowns, auto-repeat), Enter's and Esc's WM_CHAR with it.
    bool log_press(uint32_t vk, uint32_t mods, uint32_t scan, LogBinding binding) {
        constexpr uint32_t kUp = 0x26, kDown = 0x28, kTab = 0x09, kEscape = 0x1b, kReturn = 0x0d, kBack = 0x08,
                           kPageUp = 0x21, kPageDown = 0x22, kCtrl = 1, kShift = 2, kAlt = 4;
        const bool open = log_open();
        const bool chord = log_matches(vk, scan, binding) && mods == binding.mods;
        Action action{};
        if (open && mods == 0) {
            if (vk == kUp) action = Action::LogOlder;
            else if (vk == kDown) action = Action::LogNewer;
            else if (vk == kPageUp) action = Action::LogPageOlder;
            else if (vk == kPageDown) action = Action::LogPageNewer;
            else if (vk == kReturn) action = Action::LogAccept;
            else if (vk == kEscape) action = Action::LogBack;
            else if (vk == kBack) action = Action::LogBackspace;
            else if (vk == kTab) action = Action::LogFilterNext;
        } else if (open && mods == kShift && vk == kTab) action = Action::LogFilterPrevious;
        else if (open && mods == kCtrl && vk == 'C') action = Action::LogCopy;
        if (action == Action{} && chord) {
            // the binding: opens, or closes an open panel; its held auto-repeat does nothing more, and a key that types
            // keeps its character out of the field and the search
            const bool first = !log_chord_down_.exchange(true, std::memory_order_acq_rel);
            if (vk < search_keys_down_.size()) search_keys_down_[vk].store(true, std::memory_order_release);
            if (types_character(vk, mods)) log_char_guard_.store(true, std::memory_order_release);
            if (first) log_push(open ? Action::LogClose : Action::LogOpen, 0);
            return true;
        }
        if (action == Action{}) return !((mods & kAlt) && !(mods & kCtrl));  // the rest stays out of the hidden field
        if (vk == kReturn) {
            enter_char_pending_.store(true, std::memory_order_release);
            choice_enter_held_.store(true, std::memory_order_release);  // its auto-repeat after a close: not the game's
        } else if (vk == kEscape) {
            escape_char_pending_.store(true, std::memory_order_release);
            choice_escape_held_.store(true, std::memory_order_release);
        } else if (vk == kTab) {
            tab_character_.store(true, std::memory_order_release);
        }
        if (vk >= search_keys_down_.size() || !search_keys_down_[vk].exchange(true, std::memory_order_acq_rel))
            log_push(action, 0);
        return true;
    }

    std::atomic<bool> active_{false};
    std::atomic<bool> history_{true};
    std::atomic<uint8_t> completion_{0};
    std::atomic<bool> search_enabled_{false};
    std::atomic<bool> searching_{false};
    std::atomic<bool> ctrl_r_down_{false};
    std::atomic<bool> enter_down_{false};
    std::atomic<bool> enter_char_pending_{false};
    std::atomic<bool> escape_char_pending_{false};
    std::atomic<bool> choice_enter_held_{false};   // the held Enter's press was a choices list's pick (until its release)
    std::atomic<bool> choice_escape_held_{false};  // the held Esc's press closed a choices list (until its release)
    std::array<std::atomic<bool>, 256> search_keys_down_{}; // dedupe raw/legacy navigation & Backspace
    std::atomic<bool> tab_character_{false};
    std::atomic<bool> tab_down_{false};
    std::atomic<bool> pad_keyboard_{false};  // the pad's Y may ask for the game's virtual keyboard
    std::atomic<bool> keyboard_{false};      // an accepted Y press waiting for the scoped hook
    std::mutex mu_;
    struct Event { Action action; uint32_t character; };
    std::deque<Event> pending_;
    // the chat log panel
    std::atomic<LogBinding> log_binding_{{0, 0}};  // one snapshot: never mix two rebindings' codes and modifiers
    std::atomic<bool> log_open_{false};
    std::atomic<bool> log_chord_down_{false};  // the binding is held (its auto-repeat does not toggle again)
    std::atomic<bool> log_char_guard_{false};  // the next WM_CHAR is the binding's own character
    std::deque<Event> log_pending_;
};

} // namespace kui::chat_keys
