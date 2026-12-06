// SPDX-License-Identifier: MIT
// Pure host test: native chat history consumes arrows only with its own edit focused.
#include "../chat_keys.h"
#include <cassert>
#include <barrier>
#include <thread>

int main() {
    kui::chat_keys::Router q;
    kui::chat_keys::Action action{};
    assert(!q.key(0x26, 0, true));
    assert(!q.take(action));
    q.focus(true);
    assert(!q.key(0x26, 1, true)); // Ctrl+Up not reserved yet
    assert(!q.key(0x41, 0, true)); // other keys still reach the game
    assert(q.key(0x26, 0, true));
    assert(q.key(0x28, 0, true));
    assert(!q.key(0x26, 0, false)); // release is forwarded
    assert(q.take(action) && action == kui::chat_keys::Action::Older);
    assert(q.take(action) && action == kui::chat_keys::Action::Newer);
    assert(!q.take(action));
    assert(q.key(0x26, 0, true));
    q.focus(false);
    assert(!q.take(action)); // closing discards stale input
    q.focus(true);
    assert(!q.take(action));
    assert(q.key(0x28, 0, true));
    assert(q.take(action) && action == kui::chat_keys::Action::Newer);

    // What ends a browse: typed characters and the keys that edit without one; never Enter, Escape or a selection.
    using kui::chat_keys::edits_text;
    using kui::chat_keys::inserts_text;
    assert(inserts_text('a') && inserts_text(' ') && inserts_text('\t') && inserts_text(0x4f60));
    assert(!inserts_text('\r') && !inserts_text(0x1b) && !inserts_text(0x08) && !inserts_text(0x7f));
    assert(!inserts_text(0x01) && !inserts_text(0x03) && !inserts_text(0x16));  // Ctrl+A, Ctrl+C, Ctrl+V characters
    assert(edits_text(0x08, 0) && edits_text(0x2E, 0) && edits_text(0x2D, 2));    // Backspace, Delete, Shift+Insert
    assert(edits_text('V', 1) && edits_text('X', 1) && edits_text('Z', 1) && edits_text('Y', 1));
    assert(!edits_text('A', 1) && !edits_text('C', 1) && !edits_text(0x2D, 1));  // select all, copy, Ctrl+Insert copy
    assert(!edits_text('V', 0) && !edits_text(0x26, 0) && !edits_text(0x28, 0));

    // Phase 1b: no completion candidates must leave native Tab alone.
    q.completion(true, false, false);
    assert(!q.key(0x09, 0, true));
    assert(!q.key(0x09, 2, true));
    assert(!q.take_tab_character());
    assert(!q.key(0x1b, 0, true)); // Escape remains vanilla with the list closed
    assert(q.key(0x26, 0, true));  // passive suggestion list leaves history active
    assert(q.take(action) && action == kui::chat_keys::Action::Older);

    // An offered completion activates the Tab and Shift+Tab handoff.
    q.completion(true, true, false);
    assert(q.key(0x09, 0, true));
    assert(q.take_tab_character());     // drop only the paired WM_CHAR '\\t'
    assert(!q.take_tab_character());
    assert(q.key(0x09, 0, true)); // duplicate raw/legacy down: swallow, no extra action
    assert(q.take_tab_character());
    assert(!q.key(0x09, 0, false)); // real key-up permits the next press
    assert(q.key(0x09, 2, true));
    assert(q.take_tab_character());
    assert(!q.key(0x09, 0, false));  // never steal Tab key release
    assert(q.take(action) && action == kui::chat_keys::Action::CompleteNext);
    assert(q.take(action) && action == kui::chat_keys::Action::CompletePrevious);
    assert(!q.take(action)); // duplicated down cannot cycle twice

    // When Proton supplies WM_CHAR before any usable Tab keydown, the text
    // fallback routes it via key(). If a delayed raw keydown follows, it
    // must not add a second completion action for the same press.
    assert(q.key(0x09, 0, true));
    assert(q.take_tab_character());
    assert(q.key(0x09, 0, true)); // delayed raw keydown
    assert(q.take_tab_character());
    assert(q.take(action) && action == kui::chat_keys::Action::CompleteNext);
    assert(!q.take(action));
    assert(!q.key(0x09, 0, false));


    // Once Tab activates the panel, arrows navigate it instead of history.
    q.completion(true, true, true);
    assert(q.key(0x26, 0, true));
    assert(q.key(0x28, 0, true));
    assert(q.key(0x26, 1, true));  // Ctrl+Up explicitly means history now
    assert(q.key(0x28, 1, true));  // Ctrl+Down restores history draft
    assert(q.key(0x1b, 0, true));  // Esc dismisses the active panel only
    assert(!q.key(0x1b, 0, false)); // and its release reaches Enshrouded
    assert(q.take(action) && action == kui::chat_keys::Action::SelectOlder);
    assert(q.take(action) && action == kui::chat_keys::Action::SelectNewer);
    assert(q.take(action) && action == kui::chat_keys::Action::Older);
    assert(q.take(action) && action == kui::chat_keys::Action::Newer);
    assert(q.take(action) && action == kui::chat_keys::Action::Dismiss);
    assert(!q.take(action));

    // No Alt/Ctrl Tab interception, and never intercept unfocused gameplay.
    assert(!q.key(0x09, 1, true));
    assert(!q.key(0x09, 4, true));
    assert(!q.key(0x26, 4, true));
    q.focus(false);
    assert(!q.key(0x09, 0, true));
    assert(!q.take_tab_character());
    assert(!q.take(action));
    q.focus(true);
    assert(!q.key(0x09, 0, true)); // stale suggestions were cleared on blur

    // Completion may operate without separately enabling chat history.
    q.history(false);
    q.completion(true, true, true);
    assert(!q.key(0x26, 1, true)); // Ctrl+Up unavailable without history
    assert(q.key(0x26, 0, true));
    assert(q.take(action) && action == kui::chat_keys::Action::SelectOlder);
    q.completion(false, false, false);
    assert(!q.key(0x26, 0, true));
    assert(!q.key(0x09, 0, true));
    q.history(true);

    // 0.2.0-dev.32.13: a chat line's choices list (Kiln.Ui ChatActionPopup) takes Up/Down, Tab, Shift+Tab, Esc and Enter
    // while it is open; Enter and Esc once per press, with their paired WM_CHAR; typing still reaches the field.
    {
        using A = kui::chat_keys::Action;
        kui::chat_keys::Router c;
        c.focus(true);
        assert(!c.choices_open());
        assert(!c.key(0x0d, 0, true));          // no list: Enter sends the chat line as ever
        assert(!c.guarded_character(0x0d));
        assert(!c.key(0x0d, 0, false));
        c.completion(true, true, false, true);
        assert(c.choices_open());
        assert(c.key(0x28, 0, true) && c.key(0x26, 0, true));  // Down, Up
        assert(c.key(0x09, 0, true));                          // Tab
        assert(c.take_tab_character());                        // its WM_CHAR
        assert(!c.key(0x09, 0, false));
        assert(c.key(0x09, 2, true));                          // Shift+Tab
        assert(c.take_tab_character());
        assert(!c.key(0x09, 2, false));
        assert(c.key(0x0d, 0, true));                          // Enter picks ...
        assert(c.key(0x0d, 0, true));                          // ... once per press (raw + legacy, auto-repeat)
        assert(!c.key(0x0d, 0, false));                        // its release reaches the game
        assert(c.guarded_character(0x0d));                    // its WM_CHAR does not: the line is not sent
        assert(!c.guarded_character(0x0d));
        assert(!c.key('A', 0, true) && !c.key('A', 0, false)); // typing still edits the field
        assert(!c.key(0x0d, 2, true));                         // Shift+Enter is not a pick
        assert(c.take(action) && action == A::SelectNewer);
        assert(c.take(action) && action == A::SelectOlder);
        assert(c.take(action) && action == A::CompleteNext);
        assert(c.take(action) && action == A::CompletePrevious);
        assert(c.take(action) && action == A::Choose);
        assert(!c.take(action));
        assert(c.key(0x1b, 0, true) && c.key(0x1b, 0, true));  // Esc closes the list, once per press
        assert(!c.key(0x1b, 0, false));
        assert(c.guarded_character(0x1b));                     // and does not close the chat
        assert(c.take(action) && action == A::Dismiss);
        assert(!c.take(action));
        // a full queue drops the pick but still keeps Enter from the game
        for (int i = 0; i < 40; ++i) assert(c.key(0x28, 0, true));
        assert(c.key(0x0d, 0, true));
        assert(!c.key(0x0d, 0, false));
        assert(c.guarded_character(0x0d));
        int n = 0;
        while (c.take(action)) { assert(action == A::SelectNewer); ++n; }
        assert(n == 32);
        // the pad: D-pad, RB/LB, A picks, B closes
        assert(c.pad(kui::pad::kVkFirst + 12, 0, true) && c.pad(kui::pad::kVkFirst + 13, 0, true));
        assert(c.pad(kui::pad::kVkFirst + 1, 0, true) && c.pad(kui::pad::kVkFirst + 9, 0, true));
        assert(!c.pad(kui::pad::kVkFirst + 12, 0, false));     // releases are never taken
        assert(c.take(action) && action == A::Choose);
        assert(c.take(action) && action == A::Dismiss);
        assert(c.take(action) && action == A::SelectNewer);
        assert(c.take(action) && action == A::CompleteNext);
        // closed (the list's own close, or the chat's): every key is the game's again
        c.completion(true, false, false);
        assert(!c.choices_open());
        assert(!c.key(0x0d, 0, true) && !c.key(0x1b, 0, true) && !c.key(0x09, 0, true));
        assert(!c.pad(kui::pad::kVkFirst + 12, 0, true));
        c.completion(true, true, false, true);
        c.focus(false);
        assert(!c.choices_open());                             // a focus loss drops the list's keys
        assert(!c.guarded_character(0x0d));
    }

    // review-chat-choices: the rest of a held Enter or Esc whose press the choices list took (the key's auto-repeat) is the
    // list's until its release, also once the pick or the close shut the list: it never sends the chat line (with the
    // text a "suggest" choice just put in the field) or closes the chat.
    {
        using A = kui::chat_keys::Action;
        kui::chat_keys::Router h;
        h.focus(true);
        h.completion(true, true, false, true);
        assert(h.key(0x0d, 0, true));                          // the pick
        assert(h.take(action) && action == A::Choose);
        h.completion(true, false, false);                      // the pick ran and closed the list
        assert(h.key(0x0d, 0, true));                          // the held key's auto-repeat: not the game's
        assert(h.guarded_character(0x0d));                     // nor its WM_CHAR
        assert(!h.take(action));                               // and no second pick
        assert(!h.key(0x0d, 0, false));                        // its release reaches the game
        assert(!h.key(0x0d, 0, true));                         // a new press is the game's: it sends the line
        assert(!h.guarded_character(0x0d));
        assert(!h.key(0x0d, 0, false));
        h.completion(true, true, false, true);
        assert(h.key(0x1b, 0, true));                          // Esc closes the list ...
        assert(h.take(action) && action == A::Dismiss);
        h.completion(true, false, false);
        assert(h.key(0x1b, 0, true));                          // ... and its auto-repeat does not close the chat
        assert(h.guarded_character(0x1b));
        assert(!h.take(action));
        assert(!h.key(0x1b, 0, false));
        assert(!h.key(0x1b, 0, true));                         // the next Esc is the game's
        assert(!h.key(0x1b, 0, false));
        h.completion(true, true, false, true);
        assert(h.key(0x0d, 0, true));
        h.focus(false);                                        // the chat closed with Enter held: nothing is kept
        h.focus(true);
        assert(!h.key(0x0d, 0, true));
        assert(!h.key(0x0d, 0, false));
    }

    // Phase 1c: search is gated by history, verified chat focus and its
    // independent feature switch; it never steals gameplay or key releases.
    q.search_enabled(true);
    q.focus(true);
    q.completion(true, true, true);
    assert(q.key('R', 1, true)); // Ctrl+R opens search, even over completion
    assert(q.searching());
    assert(q.key('R', 1, true)); // raw + legacy duplicate, no second action
    assert(!q.key('R', 1, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchStart);
    assert(!q.take(action));
    assert(q.search_character('a'));
    uint32_t cp = 0;
    assert(q.take(action, &cp) && action == kui::chat_keys::Action::SearchCharacter && cp == 'a');

    // Proton may deliver printable keys only as legacy WM_KEYDOWN even after
    // another key had WM_INPUT. input.cpp must route *all* such keydowns to
    // this router: while search owns chat they are consumed rather than
    // reaching the game's editor; WM_CHAR supplies the Unicode query text.
    assert(q.key('P', 0, true));
    assert(!q.key('P', 0, false)); // physical release must pass through
    assert(q.search_character('p'));
    assert(q.take(action, &cp) && action == kui::chat_keys::Action::SearchCharacter && cp == 'p');
    assert(q.key('E', 0, true));
    assert(!q.key('E', 0, false));
    assert(q.search_character('e'));
    assert(q.take(action, &cp) && action == kui::chat_keys::Action::SearchCharacter && cp == 'e');
    // Normal characters remain available outside search, even with history on.
    q.search(false);
    assert(!q.key('P', 0, true));
    assert(!q.key('P', 0, false));
    q.search(true);
    assert(q.key(0x08, 0, true)); // Backspace changes the private query
    assert(q.key(0x26, 0, true)); // Up selects newer, not history
    assert(q.key(0x28, 0, true)); // Down selects older, not history
    assert(q.take(action) && action == kui::chat_keys::Action::SearchBackspace);
    assert(q.take(action) && action == kui::chat_keys::Action::SearchNewer);
    assert(q.take(action) && action == kui::chat_keys::Action::SearchOlder);
    assert(q.key('R', 1, true));
    assert(!q.key('R', 1, false));
    assert(q.key('R', 3, true)); // Ctrl+Shift+R moves newer
    assert(!q.key('R', 3, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchOlder);
    assert(q.take(action) && action == kui::chat_keys::Action::SearchNewer);
    assert(q.key(0x09, 0, true)); // Tab accepts, not completion
    assert(q.key(0x09, 0, true)); // duplicate press still only one action
    assert(q.take_tab_character()); // paired WM_CHAR Tab swallowed
    assert(!q.key(0x09, 0, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchAccept);
    assert(!q.take(action));

    // Enter's paired WM_CHAR must be swallowed even if UI accepted and closed
    // search before that char arrived. Otherwise the game could send a command.
    assert(q.key(0x0d, 0, true));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchAccept);
    q.search(false);
    assert(!q.key(0x0d, 0, false)); // Proton may deliver the character after key-up
    assert(q.search_character(0x0d)); // the accepted Enter must not send
    assert(!q.search_character(0x0d));
    assert(!q.key(0x0d, 0, true)); // a new ordinary Enter remains native
    assert(!q.search_character(0x0d));
    assert(!q.key(0x0d, 0, false));
    assert(!q.key(0x1b, 0, true)); // native chat still owns Esc

    assert(q.key('R', 1, true));
    assert(!q.key('R', 1, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchStart);
    assert(q.key(0x1b, 0, true)); // Esc cancels search
    assert(q.take(action) && action == kui::chat_keys::Action::SearchCancel);
    q.search(false);
    assert(!q.key(0x1b, 0, false)); // paired WM_CHAR may arrive after key-up
    assert(q.search_character(0x1b)); // must not close the game's chat
    assert(!q.search_character(0x1b));
    assert(!q.key(0x1b, 0, true)); // a subsequent native Escape is untouched
    assert(!q.search_character(0x1b));
    assert(!q.key(0x1b, 0, false));

    assert(q.key('R', 1, true));
    assert(!q.key('R', 1, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchStart);
    q.ime_started(); // fail closed, IME owns Enter/Escape
    assert(!q.searching());
    assert(q.take(action) && action == kui::chat_keys::Action::SearchCancel);
    assert(!q.key(0x0d, 0, true));
    assert(!q.key(0x1b, 0, true));
    assert(q.key('R', 1, true));
    assert(!q.key('R', 1, false));
    assert(q.take(action) && action == kui::chat_keys::Action::SearchStart);
    q.focus(false);
    assert(!q.searching() && !q.take(action));
    assert(!q.key('R', 1, true));
    q.focus(true);
    q.search_enabled(false);
    assert(!q.key('R', 1, true));
    q.history(false);
    q.search_enabled(true);
    assert(!q.key('R', 1, true)); // no reverse search when ui.chatHistory is off

    // Review follow-up: a full search queue may drop an action but must NEVER
    // send Enter/Tab/Escape (or printable keys) to Enshrouded. The native
    // WM_CHAR paired with a dropped Enter must also be consumed.
    kui::chat_keys::Router full;
    full.focus(true);
    full.history(true);
    full.search_enabled(true);
    assert(full.key('R', 1, true));
    assert(!full.key('R', 1, false));
    assert(full.take(action) && action == kui::chat_keys::Action::SearchStart);
    for (int i = 0; i < 32; ++i) assert(full.search_character('x'));
    assert(full.searching());
    assert(full.key(0x0d, 0, true)); // Enter consumed with queue full
    assert(full.key(0x09, 0, true)); // Tab consumed with queue full
    assert(full.key(0x1b, 0, true)); // Esc consumed with queue full
    assert(full.key('R', 1, true)); // Ctrl+R consumed with queue full
    assert(full.search_character('\r')); // paired Enter WM_CHAR cannot send
    assert(full.search_character('\t')); // paired Tab WM_CHAR cannot edit
    assert(!full.key(0x0d, 0, false)); // all key releases reach the game
    assert(!full.key(0x09, 0, false));
    assert(!full.key(0x1b, 0, false));
    assert(!full.key('R', 1, false));
    int chars = 0;
    while (full.take(action, &cp)) {
        assert(action == kui::chat_keys::Action::SearchCharacter);
        assert(cp == 'x');
        ++chars;
    }
    assert(chars == 32); // no unexpected action was added at capacity
    assert(full.searching());
    full.search(false);
    assert(!full.key(0x0d, 0, true));
    assert(!full.key('P', 0, true)); // normal chat keys pass after search
    assert(!full.key('P', 0, false));

    // AltGr is Ctrl+Alt. Unlike Alt alone or Alt+Shift (system shortcuts),
    // its printable keys/WM_CHAR must be routed to the search query.
    kui::chat_keys::Router altgr;
    altgr.focus(true);
    altgr.search_enabled(true);
    assert(altgr.key('R', 1, true));
    assert(!altgr.key('R', 1, false));
    assert(altgr.take(action) && action == kui::chat_keys::Action::SearchStart);
    assert(!altgr.key('Q', 4, true)); // Alt only belongs to the OS
    assert(!altgr.key('Q', 6, true)); // Alt+Shift belongs to the OS
    assert(altgr.key('Q', 5, true));  // Ctrl+Alt / AltGr must be consumed
    assert(altgr.search_character('@'));
    assert(altgr.take(action, &cp) &&
           action == kui::chat_keys::Action::SearchCharacter && cp == '@');
    assert(!altgr.key('Q', 5, false));
    altgr.search(false);
    assert(!altgr.key('Q', 5, true)); // AltGr is normal input outside search

    // #44 S4.2: the chat log panel (Kiln.Ui ChatLogPanel) opens on a Kiln key binding (kiln.chat.log, default PageUp) handed
    // over by Kiln.Ui (op 6); while it is open it has the field's keys and its typing, on a queue of its own.
    {
        using A = kui::chat_keys::Action;
        kui::chat_keys::Router r;
        A a{};
        uint32_t ch = 0;
        r.focus(true);
        r.completion(true, false, false);
        r.search_enabled(true);
        assert(!r.log_enabled());
        assert(!r.key(0x21, 0, true));                         // no binding handed over: PageUp is the game's
        assert(!r.key(0x21, 0, false));
        r.log_key(0x21, 0);
        assert(r.log_enabled() && !r.log_open());
        assert(!r.key(0x21, 1, true));                         // Ctrl+PageUp is not the binding
        assert(!r.key(0x21, 1, false));
        assert(r.key(0x21, 0, true));                          // the binding opens the panel
        assert(r.log_open());
        assert(r.take_log(a) && a == A::LogOpen);
        assert(!r.take(a));                                    // never on history's / completion's queue
        assert(r.key(0x21, 0, true));                          // the held key's auto-repeat: nothing more
        assert(!r.take_log(a));
        assert(!r.key(0x21, 0, false));                        // releases always reach the game
        assert(r.key(0x21, 0, true) && r.take_log(a) && a == A::LogPageOlder);  // open: PageUp pages
        assert(!r.key(0x21, 0, false));
        assert(r.key(0x22, 0, true) && r.take_log(a) && a == A::LogPageNewer);
        assert(!r.key(0x22, 0, false));
        assert(r.key(0x26, 0, true) && r.take_log(a) && a == A::LogOlder);      // Up / Down: the panel's, not history's
        assert(!r.key(0x26, 0, false));
        assert(r.key(0x28, 0, true) && r.take_log(a) && a == A::LogNewer);
        assert(!r.key(0x28, 0, false));
        assert(!r.take(a));
        assert(r.key(0x09, 0, true) && r.take_log(a) && a == A::LogFilterNext);  // Tab: the next filter
        assert(r.take_tab_character());                        // its WM_CHAR never reaches the field
        assert(!r.key(0x09, 0, false));
        assert(r.key(0x09, 2, true) && r.take_log(a) && a == A::LogFilterPrevious);
        assert(r.take_tab_character());
        assert(!r.key(0x09, 2, false));
        assert(r.key('C', 1, true) && r.take_log(a) && a == A::LogCopy);        // Ctrl+C copies the line
        assert(!r.key('C', 1, false));
        assert(r.key(0x08, 0, true) && r.take_log(a) && a == A::LogBackspace);
        assert(!r.key(0x08, 0, false));
        assert(r.key('R', 1, true));                           // Ctrl+R: no history search over the panel
        assert(!r.searching() && !r.take(a) && !r.take_log(a));
        assert(!r.key('R', 1, false));
        assert(r.key('A', 0, true) && !r.take_log(a));         // other keys: kept from the hidden field
        assert(!r.key('A', 0, false));
        assert(!r.key(0x09, 4, true));                         // Alt+Tab is Windows'
        assert(!r.guarded_character('a'));
        assert(r.log_character('a'));                          // typing goes to the panel's search
        assert(r.log_character(0x4f60));
        assert(r.log_character(0x03));                         // Ctrl+C's character: dropped, no event
        assert(r.take_log(a, &ch) && a == A::LogCharacter && ch == 'a');
        assert(r.take_log(a, &ch) && a == A::LogCharacter && ch == 0x4f60);
        assert(!r.take_log(a));
        assert(r.key(0x0d, 0, true) && r.take_log(a) && a == A::LogAccept);    // Enter: the line into the field
        assert(r.guarded_character(0x0d));                    // its WM_CHAR does not send the chat line
        r.log_close();                                         // Kiln.Ui closed the panel after the Enter
        assert(!r.log_open());
        assert(r.key(0x0d, 0, true));                          // the held Enter's auto-repeat: still not the game's
        assert(!r.take_log(a) && !r.take(a));
        assert(!r.key(0x0d, 0, false));
        assert(!r.key(0x0d, 0, true));                         // a new Enter sends the line as ever
        assert(!r.key(0x0d, 0, false));
        assert(!r.log_character('b'));                         // closed: typing is the field's again
        assert(!r.key(0x26, 0, true) || r.take(a));            // and Up/Down history's (when on)
        assert(!r.take_log(a));
        assert(r.key(0x21, 0, true) && r.take_log(a) && a == A::LogOpen);
        assert(!r.key(0x21, 0, false));
        assert(r.key(0x1b, 0, true) && r.take_log(a) && a == A::LogBack);       // Esc steps back
        assert(r.guarded_character(0x1b));                    // and does not close the chat
        assert(r.log_open());                                  // Kiln.Ui decides: clear the search, or close
        assert(!r.key(0x1b, 0, false));
        r.log_close();
        assert(!r.key(0x1b, 0, true));                         // closed: Esc closes the chat as ever
        assert(!r.key(0x1b, 0, false));
        assert(r.key(0x21, 0, true) && r.log_open());
        r.focus(false);                                        // the chat closed: so did the panel
        assert(!r.log_open() && !r.take_log(a));
        r.focus(true);
        assert(!r.key(0x21, 0, false));
        // the binding off (None, or no chat log): the key is the game's
        r.log_key(0, 0);
        assert(!r.log_enabled() && !r.key(0x21, 0, true));
        assert(!r.key(0x21, 0, false));
    }

    // A binding that is not a navigation key toggles; one that types keeps its character out of the field and the search;
    // a punctuation binding is the key at its place (scan code), "Key223" is its virtual key.
    {
        using A = kui::chat_keys::Action;
        kui::chat_keys::Router r;
        A a{};
        r.focus(true);
        r.completion(true, false, false);
        r.log_key(0xC0, 0);                                    // "Backquote": the key left of 1
        assert(!r.key(0xC0, 0, true, 0x2B));                   // VK_OEM_3 at another place (scan 0x2B): not it
        assert(!r.key(0xC0, 0, false, 0x2B));
        assert(r.key(0xDC, 0, true, 0x29));                    // a German layout's key left of 1 (VK_OEM_5, scan 0x29)
        assert(r.log_open() && r.take_log(a) && a == A::LogOpen);
        assert(r.log_guarded_character('^'));                 // its character: neither the field's nor the search's
        assert(!r.log_guarded_character('^'));
        assert(!r.key(0xDC, 0, false, 0x29));
        assert(r.key(0xDC, 0, true, 0x29));                    // pressed again: closes
        assert(!r.log_open() && r.take_log(a) && a == A::LogClose);
        assert(r.key(0xDC, 0, true, 0x29) && r.log_open() == false);  // its auto-repeat does not open it again
        assert(!r.key(0xDC, 0, false, 0x29));
        assert(r.log_guarded_character('^'));
        assert(r.key(0xDC, 0, true, 0x29) && r.log_open());
        assert(r.key('A', 0, true));                           // another key first: the guard ends
        assert(!r.log_guarded_character('a'));
        r.log_close();
        kui::chat_keys::Router k;
        k.focus(true);
        k.log_key(223, 0);                                     // "Key223" (VK_OEM_8): its virtual key, any scan code
        assert(k.key(0xDF, 0, true, 0x29) && k.log_open());
        kui::chat_keys::Router c;
        c.focus(true);
        c.log_key('L', 1);                                     // Ctrl+L: no character to guard
        assert(!c.key('L', 0, true) && !c.key('L', 0, false));
        assert(c.key('L', 1, true) && c.log_open());
        assert(!c.log_guarded_character('l'));
    }

    // The panel and the other chat modes: an open Ctrl+R search keeps the binding out; a choices list opened from the panel
    // has its keys first; an IME composition closes the panel; a full queue still keeps Enter from the game.
    {
        using A = kui::chat_keys::Action;
        A a{};
        kui::chat_keys::Router s;
        s.focus(true);
        s.search_enabled(true);
        s.log_key(0x21, 0);
        assert(s.key('R', 1, true) && s.searching());
        assert(s.key(0x21, 0, true));                          // the search swallows it ...
        assert(!s.log_open() && !s.take_log(a));               // ... and the panel stays shut
        kui::chat_keys::Router c;
        c.focus(true);
        c.log_key(0x21, 0);
        assert(c.key(0x21, 0, true) && c.take_log(a) && a == A::LogOpen);
        assert(!c.key(0x21, 0, false));
        c.completion(true, true, false, true);                 // a word's choices list, opened from the panel
        assert(c.key(0x26, 0, true) && c.take(a) && a == A::SelectOlder);
        assert(!c.take_log(a));
        assert(c.key(0x22, 0, true) && c.take_log(a) && a == A::LogPageNewer);  // not the list's: the panel's
        c.completion(true, false, false);
        c.ime_started();
        assert(!c.log_open() && c.take_log(a) && a == A::LogClose);
        kui::chat_keys::Router f;
        f.focus(true);
        f.log_key(0x21, 0);
        assert(f.key(0x21, 0, true));
        for (int i = 0; i < 40; ++i) assert(f.log_character('x'));
        assert(f.key(0x0d, 0, true));                          // full: the Enter is dropped, never the game's
        assert(f.guarded_character(0x0d));
        int n = 0;
        while (f.take_log(a)) ++n;
        assert(n == 32);
    }

    // The pad: a "Pad:" binding opens it; open, the D-pad moves, LB/RB page, A takes the line, B steps back, X the filter.
    {
        using A = kui::chat_keys::Action;
        using kui::pad::kVkFirst;
        A a{};
        kui::chat_keys::Router p;
        p.focus(true);
        p.completion(true, false, false);
        p.log_key(kVkFirst + 14, kui::pad::kModLB);           // "Pad:LB+X"
        assert(!p.pad(kVkFirst + 14, 0, true));                // X alone is not the binding
        assert(p.pad(kVkFirst + 14, kui::pad::kModLB, true) && p.log_open());
        assert(p.take_log(a) && a == A::LogOpen);
        assert(p.pad(kVkFirst + 0, 0, true) && p.take_log(a) && a == A::LogOlder);
        assert(p.pad(kVkFirst + 1, 0, true) && p.take_log(a) && a == A::LogNewer);
        assert(p.pad(kVkFirst + 8, 0, true) && p.take_log(a) && a == A::LogPageOlder);
        assert(p.pad(kVkFirst + 9, 0, true) && p.take_log(a) && a == A::LogPageNewer);
        assert(p.pad(kVkFirst + 14, 0, true) && p.take_log(a) && a == A::LogFilterNext);
        assert(p.pad(kVkFirst + 12, 0, true) && p.take_log(a) && a == A::LogAccept);
        assert(p.pad(kVkFirst + 13, 0, true) && p.take_log(a) && a == A::LogBack);
        assert(!p.pad(kVkFirst + 4, 0, true));                 // Start: the game's
        assert(!p.pad(kVkFirst + 0, 0, false));                // releases: never taken
        assert(p.pad(kVkFirst + 14, kui::pad::kModLB, true));  // the binding again: closes
        assert(!p.log_open() && p.take_log(a) && a == A::LogClose);
        assert(!p.take(a));
    }

    // Rebinding on the render thread must publish a whole chord. Neither Ctrl+L nor Shift+M permits Shift+L.
    {
        kui::chat_keys::Router r;
        r.focus(true);
        r.log_key('L', 1);
        std::atomic<bool> done{false};
        std::thread render([&] {
            for (int i = 0; i < 100000; ++i) {
                r.log_key('M', 2);
                r.log_key('L', 1);
            }
            done.store(true);
        });
        while (!done.load()) {
            assert(!r.key('L', 2, true));
            r.key('L', 2, false);
        }
        render.join();
    }

    // A render-thread close racing the input-thread binding must leave one coherent state: an open panel still has
    // its Open event. A close may not clear that event after the input thread has set log_open back to true.
    {
        using A = kui::chat_keys::Action;
        kui::chat_keys::Router r;
        r.focus(true);
        r.log_key('L', 1);
        constexpr int rounds = 20000;
        std::barrier rendezvous(3);
        std::thread input([&] {
            for (int i = 0; i < rounds; ++i) {
                rendezvous.arrive_and_wait();
                r.key('L', 1, true);
                rendezvous.arrive_and_wait();
            }
        });
        std::thread render([&] {
            for (int i = 0; i < rounds; ++i) {
                rendezvous.arrive_and_wait();
                r.log_close();
                rendezvous.arrive_and_wait();
            }
        });
        for (int i = 0; i < rounds; ++i) {
            r.log_close();
            r.key('L', 1, false);
            rendezvous.arrive_and_wait();
            rendezvous.arrive_and_wait();
            A a{};
            const bool queued = r.take_log(a);
            assert(!r.log_open() || (queued && a == A::LogOpen));
            assert(!queued || r.log_open());
        }
        input.join();
        render.join();
    }
}
