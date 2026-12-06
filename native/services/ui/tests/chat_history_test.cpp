// SPDX-License-Identifier: MIT
#include "../chat_history.h"
#include "../chat_focus.h"
#include "../chat_sensitive.h"
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
using kui::chat_history::History;
using kui::chat_sensitive::Names;

// op 9's data (chat_sensitive.h): u8 prefix length, prefix, u16 count, (u8 length, name) each.
// `all`: the overflow flag (bit 15 of the count): every command line after the prefix is sensitive.
static std::vector<uint8_t> wire(const std::string& prefix, const std::vector<std::string>& names, bool all = false) {
    std::vector<uint8_t> out{static_cast<uint8_t>(prefix.size())};
    out.insert(out.end(), prefix.begin(), prefix.end());
    out.push_back(static_cast<uint8_t>(names.size() & 0xff));
    out.push_back(static_cast<uint8_t>((names.size() >> 8) | (all ? 0x80 : 0)));
    for (const auto& n : names) {
        out.push_back(static_cast<uint8_t>(n.size()));
        out.insert(out.end(), n.begin(), n.end());
    }
    return out;
}
static Names names_of(const std::string& prefix, const std::vector<std::string>& names, bool all = false) {
    Names n;
    const auto w = wire(prefix, names, all);
    assert(n.replace(w.data(), w.size()));
    return n;
}

// GitHub #44 leftovers (0.2.0-dev.32.25): a command the server marks sensitive, and the built-in list, keep its lines out
// of the history; names that arrive later take the lines already kept out too, from memory and from the persisted list.
static void sensitive_commands() {
    // the built-in list on any server, with or without the server's names
    Names none;
    for (const char* line : {"/login me secret", "/PASSWORD x", "/register a b", "/Auth", "  /login x"})
        assert(none.line(line));
    for (const char* line : {"/loginx", "/help login", "login now", "/", "", "/ login", "/homes"})
        assert(!none.line(line));
    History h(10);
    assert(h.submit("/setpin 1234"));
    assert(h.submit("/home"));
    assert(h.submit("/vault open 99"));
    assert(!h.submit("hello") && h.count() == 4);  // plain chat: kept, nothing to save
    assert(h.count() == 4);
    // the server's names: lines already kept go, from memory and from the persisted list (true: save it)
    assert(h.sensitive_names(names_of("/", {"setpin", "vault"})));
    assert(h.count() == 2);
    assert(h.persisted() == std::vector<std::string>({"/home"}));
    assert(!h.submit("/SetPin 42"));        // any case
    assert(!h.submit("/vault"));            // the command alone
    assert(h.count() == 2);
    assert(h.submit("/setpins 1"));         // another word
    assert(h.submit("/home vault"));        // the name as an argument is not the command
    assert(h.count() == 4);
    assert(h.older("") == "/home vault");
    // the same names again change nothing on disk
    assert(!h.sensitive_names(names_of("/", {"setpin", "vault"})));
    // a server with another prefix: its names after its prefix; the built-ins after both
    History bang(10);
    assert(!bang.sensitive_names(names_of("!", {"setpin"})));
    bang.submit("!setpin 1");
    bang.submit("!login x");
    assert(bang.count() == 0);              // neither kept (submit's result is "save", not "kept": count)
    assert(bang.submit("/setpin 1"));       // "/" is not this server's prefix: not its command
    assert(bang.count() == 1);
    // no server names (a server change, an older server): the lines go in again
    assert(!bang.sensitive_names(Names{}));
    bang.submit("!setpin 2");
    assert(bang.count() == 2);
    // doubled-slash commands (a name with its own leading slash, typed //set)
    History dbl(10);
    dbl.sensitive_names(names_of("/", {"/secretset"}));
    assert(!dbl.submit("//secretset a") && dbl.count() == 0);
    assert(dbl.submit("/secretset a") && dbl.count() == 1);
    // refused buffers keep the old set
    Names n = names_of("/", {"setpin"});
    auto bad = wire("/", {"setpin"});
    bad.push_back(0);                                           // a byte after the last name
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    bad = wire("/", {std::string(49, 'a')});                    // a name over 48 bytes
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    bad = wire("/", {"set pin"});                               // a space in a name
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    bad = wire("/", {""});                                      // an empty name
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    bad = wire("123456789", {"a"});                             // a prefix over 8 bytes
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    bad = wire("/", {"setpin"});
    bad.pop_back();                                             // cut short
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    std::vector<std::string> many(513, "x");
    bad = wire("/", many);                                      // more than 512 names
    assert(!n.replace(bad.data(), bad.size()) && n.line("/setpin 1"));
    assert(n.replace(nullptr, 0) && !n.line("/setpin 1") && n.line("/login 1"));
}

// Review 12-06 (chat-extras-fix): a line names a sensitive command when Kiln.Commands would run it: the command word is
// read as CommandLine.Tokenize reads it (quotes, backslash escapes, any .NET whitespace) and found as Commands.Find finds
// it (name or alias, ASCII case), after the server's prefix. One rule for the history and the chat log (chat_log_test).
static void sensitive_matching() {
    const Names n = names_of("/", {"setpin", "sp", "/secretset"});
    for (const char* line : {"/\"setpin\" 1234", "/set\\pin 1234", "/'setpin' 1234", "/\"set\"pin 1", "/s'et'pin",
                             "/\\setpin 1", "/setpin\t1234", "/setpin\xC2\xA0" "1234", "/setpin\xE3\x80\x80" "1",
                             "/setpin\xE2\x80\xA8" "1", "/setpin\n1", "/SETPIN", "/Sp 1", "/\"SP\"", "//secretset x",
                             "/\"/secretset\" x", "/\"\"setpin", "\xC2\xA0/setpin 1", "\t/login x", "/\"login\" x",
                             "/lo\\gin x"})
        assert(n.line(line));
    // what Kiln.Commands reads as another word, or as no command line at all (IsCommandLine: no space after the prefix)
    for (const char* line : {"/\"setpin 1234", "/\"setpin\"1234", "/set\\ pin", "/setpin\\", "/\"set\\pin\" 1",
                             "/\"set\\\"pin\"", "/ setpin 1", "/\xC2\xA0setpin 1", "/setpin\xC2\xA1", "/setpinx",
                             "/x setpin", "setpin 1", "/secretset x"})
        assert(!n.line(line));
    History h(10);
    assert(!h.sensitive_names(n));
    assert(!h.submit("/\"setpin\" 1234") && !h.submit("/set\\pin 1234") && !h.submit("/SP 1"));
    assert(h.count() == 0);
    assert(h.submit("/\"setpin 1234"));       // an open quote: the word is "setpin 1234", no command of that name
    // the server's own prefix (any length up to 8), aliases and case after it; "/" is not that server's
    const Names bang = names_of("~>", {"setpin", "sp"});
    for (const char* line : {"~>\"setpin\" 1", "~>set\\pin 1", "~>SP", "  ~>'Sp' 1", "/login x", "~>login x"})
        assert(bang.line(line));
    for (const char* line : {"/setpin 1", "/\"setpin\" 1", "~setpin", ">setpin", "~> setpin"}) assert(!bang.line(line));
}

// Review 12-06 (chat-extras-fix, owner decision via work-ac): more sensitive names than message 3 carries (512). The
// server sends the first 512 and the overflow flag (op 9: bit 15 of the count); every line after the server's prefix is
// then sensitive for that link, the built-ins unchanged.
static void sensitive_overflow() {
    const Names all = names_of("!", {"c1"}, true);
    for (const char* line : {"!home", "!\"x\" 1", "  !anything at all", "!c1", "/login x", "!login"}) assert(all.line(line));
    for (const char* line : {"/home", "/setpin 1", "hello", "! home", "!"}) assert(!all.line(line));
    History h(10);
    assert(!h.sensitive_names(names_of("/", {}, true)));  // no names at all, only the flag: accepted
    assert(!h.submit("/home") && !h.submit("/time set 7") && h.count() == 0);
    assert(!h.submit("hello") && h.count() == 1);     // plain chat is no command line
    // lines kept before the flag arrived go
    History g(10);
    assert(g.submit("/home") && g.submit("/tp 1 2 3"));
    assert(g.sensitive_names(names_of("/", {"setpin"}, true)) && g.count() == 0 && g.persisted().empty());
    // the flag with more than 512 names is still refused
    Names n;
    const auto bad = wire("/", std::vector<std::string>(513, "x"), true);
    assert(!n.replace(bad.data(), bad.size()) && !n.line("/home"));
    // without the flag, 512 names are only those names
    const Names full = names_of("/", std::vector<std::string>(512, "x"));
    assert(full.line("/x") && !full.line("/home"));
}

// Review 12-06 (chat-extras-fix): op 9 with no data but a length refuses before it changes anything; no data and no
// length (a zero length with any pointer) is "no server names".
static void sensitive_refusals() {
    Names n = names_of("/", {"setpin"});
    assert(!n.replace(nullptr, 5));
    assert(n.line("/setpin 1") && n.prefix() == "/" && n.size() == 1);  // the old set stays
    const uint8_t byte = 0;
    assert(n.replace(&byte, 0) && !n.line("/setpin 1") && n.size() == 0 && n.line("/login x"));
    n = names_of("/", {"setpin"});
    assert(n.replace(nullptr, 0) && !n.line("/setpin 1"));
}

// The clear-history button (#44 leftovers): Up/Down has nothing left, true when the persisted list had lines (save it).
static void clear_history() {
    History h(10);
    assert(!h.clear());
    assert(!h.submit("chat only") && h.count() == 1);
    assert(!h.clear());                     // nothing was persisted: nothing to write
    assert(h.count() == 0);
    assert(h.submit("/home"));
    assert(h.older("draft") == "/home");    // browsing when cleared
    assert(h.clear());
    assert(h.count() == 0 && h.persisted().empty() && !h.browsing());
    assert(h.older("draft") == "draft");
    assert(h.submit("/home"));              // the history goes on as before
    assert(h.persisted() == std::vector<std::string>({"/home"}));
}

int main() {
    History h(3);
    h.load({"/first", "/second", "/second", "/register abc", "hello"});
    assert(h.count() == 2);
    assert(h.older("unsent") == "/second");
    assert(h.older("/second") == "/first");
    assert(h.older("/first") == "/first");
    assert(h.newer("/first") == "/second");
    assert(h.newer("/second") == "unsent");
    assert(h.newer("unsent") == "unsent");
    assert(!h.submit("/PASSWORD topsecret"));
    assert(!h.submit("/foo --token=abc"));
    assert(!h.submit("/login abc"));
    assert(!h.submit("/bad\nline"));
    assert(!h.submit(std::string(1025, 'a')));
    assert(h.count() == 2);
    assert(!h.submit("normal chat"));
    assert(h.count() == 3);
    assert(h.persisted() == std::vector<std::string>({"/first", "/second"}));
    assert(h.older("draft") == "normal chat");
    h.edited();
    assert(h.older("modified") == "normal chat");
    assert(h.newer("normal chat") == "modified");
    assert(h.submit("/third"));
    assert(h.persisted() == std::vector<std::string>({"/second", "/third"}));
    assert(!h.submit("/third"));  // repeated adjacent command
    assert(h.submit("plain"));  // eviction of a persisted entry changes the disk snapshot
    assert(h.submit("/fourth"));
    assert(h.persisted() == std::vector<std::string>({"/third", "/fourth"}));
    assert(History::valid("/say café"));
    assert(History::valid("/say 你好"));
    // Phase 1b reuses this decoder before UTF-32 cursor accounting and
    // before native game text replacement. Check malformed edge cases.
    assert(!History::valid(std::string("/\xc3", 2)));   // truncated two-byte codepoint
    assert(!History::valid(std::string("/\x80", 2)));   // unexpected continuation
    assert(!History::valid(std::string("/\xe0\x80\x80", 4))); // overlong
    assert(!History::valid(std::string("/\xed\xa0\x80", 4))); // UTF-16 surrogate
    assert(!History::valid(std::string("/\xf4\x90\x80\x80", 5))); // out of Unicode range
    assert(!History::valid("/bad\tinput")); // control characters
    assert(!History::valid("\xc0\x80"));
    assert(!History::valid("\xed\xa0\x80"));
    assert(!History::valid("\xf4\x90\x80\x80"));
    assert(History::sensitive("/key ABC"));
    assert(!History::sensitive("/keyboard"));
    assert(History::sensitive("/set api_key sk-1"));     // '_' and digits split words
    assert(History::sensitive("/admin password123"));
    assert(History::sensitive("/connect --passwd=x"));
    assert(History::sensitive("/auth ABC"));
    assert(History::sensitive("/srv apiKey x"));          // the whole word "apikey", any case
    assert(!History::sensitive("/srv myToken x"));        // camelCase is one word: not caught (documented)
    assert(!History::sensitive("/give monkey"));
    assert(!History::sensitive("/passage"));
    // A normal five-byte slash command must be accepted. In-game issue #44
    // logging showed bytes=5/command=1 but count stayed zero.
    History direct;
    assert(History::valid("/help"));
    assert(!History::sensitive("/help"));
    assert(direct.submit("/help"));
    assert(direct.count() == 1);
    assert(direct.older("") == "/help");

    // Exact shape of the 17 Nov in-game failure: the private edit view
    // contained five bytes with a slash prefix and three control bytes.
    // The caller-owned widget exposed the valid five-byte /help.
    const std::string invalid_private{'/', '\x01', '\x02', '\x03', 'p'};
    assert(invalid_private.size() == 5);
    assert(!History::valid(invalid_private));
    History from_widget;
    assert(!from_widget.submit(invalid_private));
    assert(from_widget.count() == 0);
    assert(from_widget.submit("/help"));
    assert(from_widget.count() == 1);
    assert(from_widget.older("draft") == "/help");
    assert(from_widget.newer("/help") == "draft");

    // Regression (in-game 11:47): Up successfully recalled a line, but a
    // transient widget mismatch / one missing UI focus frame reset browse
    // state, so Down returned changed=0 instead of restoring the draft.
    History navigation;
    assert(navigation.submit("/one"));
    assert(navigation.submit("/two"));
    kui::chat_focus::Grace focus;
    assert(!focus.frame(true));
    assert(navigation.older("draft") == "/two");
    // Native UI's widget representation briefly diverged and one focus
    // frame was absent. Neither observation is a user edit.
    const std::string transient_widget = "stale-widget-buffer";
    assert(transient_widget != "/two");
    assert(!focus.frame(false));
    assert(!focus.frame(true));
    assert(navigation.browsing());
    assert(navigation.newer(transient_widget) == "draft");
    assert(!navigation.browsing());

    // Explicit typing must still cancel the browse cursor.
    assert(navigation.older("second draft") == "/two");
    navigation.edited(); // WndProc observed WM_CHAR, delete or paste
    assert(navigation.newer("manually edited") == "manually edited");

    // Prolonged loss of focus expires the cursor exactly once.
    assert(navigation.older("third draft") == "/two");
    for (unsigned i = 1; i < kui::chat_focus::Grace::kMissingFramesBeforeReset; ++i)
        assert(!focus.frame(false));
    assert(focus.frame(false));
    navigation.edited();
    assert(!focus.frame(false));
    assert(!navigation.browsing());
    assert(navigation.newer("closed chat") == "closed chat");

    // 12:01 in-game reproduction: widget_text() still returns the old
    // unsent draft on the next pre-TextInputProcess call, even though
    // EditSetText("/help") was verified against the widget AFTER that call.
    // Down must issue SetText("draft") despite next == pre-call widget.
    History stale_snapshot;
    assert(stale_snapshot.submit("/help"));
    const std::string old_widget = "draft";
    std::string applied;
    const bool before_first_up = stale_snapshot.browsing();
    const std::string recalled = stale_snapshot.older(old_widget);
    assert(recalled == "/help");
    assert(kui::chat_history::needs_replacement(recalled, old_widget,
                                               applied, before_first_up));
    applied = recalled; // engine accepted the replacement

    // Another Up at the oldest entry is a no-op, even when widget is stale.
    const bool before_repeat_up = stale_snapshot.browsing();
    const std::string repeated = stale_snapshot.older(old_widget);
    assert(before_repeat_up && repeated == "/help");
    assert(!kui::chat_history::needs_replacement(repeated, old_widget,
                                                applied, before_repeat_up));

    // The original bug compared restored == old_widget and skipped SetText.
    const bool before_down = stale_snapshot.browsing();
    const std::string restored = stale_snapshot.newer(old_widget);
    assert(before_down && !stale_snapshot.browsing());
    assert(restored == old_widget);
    assert(kui::chat_history::needs_replacement(restored, old_widget,
                                               applied, before_down));

    // Once restored, further Down is a no-op, using the live widget again.
    applied = restored;
    assert(!kui::chat_history::needs_replacement(restored, old_widget,
                                                applied, stale_snapshot.browsing()));

    // Empty draft is also a real replacement, not skipped by string emptiness.
    stale_snapshot.edited();
    const std::string from_empty = stale_snapshot.older("");
    assert(from_empty == "/help");
    applied = from_empty;
    const bool browsing_to_empty = stale_snapshot.browsing();
    const std::string empty_draft = stale_snapshot.newer("");
    assert(empty_draft.empty());
    assert(kui::chat_history::needs_replacement(empty_draft, "",
                                               applied, browsing_to_empty));

    // 12:06 observed defect: pre-call widget is empty, so old code saved
    // an empty draft even though the UI had shown "draft" before Up.
    // The previous frame's post-TextInputProcess snapshot is authoritative.
    kui::chat_history::DraftCapture hud_capture;
    assert(!hud_capture.valid());
    hud_capture.observe("draft");
    assert(hud_capture.valid());
    History draft_from_widget_after;
    assert(draft_from_widget_after.submit("/help"));
    const std::string stale_before_input; // empty although text was visible
    assert(stale_before_input.empty());
    const auto snapshot = hud_capture.source(stale_before_input);
    assert(snapshot == "draft");
    assert(draft_from_widget_after.older(snapshot) == "/help");
    assert(draft_from_widget_after.newer(stale_before_input) == "draft");
    assert(!draft_from_widget_after.browsing());

    // Blank drafts remain valid and must clear recalled text on Down.
    hud_capture.observe("");
    assert(hud_capture.valid());
    assert(hud_capture.source("stale") == "");
    hud_capture.clear();
    assert(!hud_capture.valid());
    assert(hud_capture.source("fallback") == "fallback");

    // HUD and Social editor snapshots must never contaminate one another.
    kui::chat_history::DraftCapture social_capture;
    hud_capture.observe("HUD draft");
    social_capture.observe("Social draft");
    assert(hud_capture.source("") == "HUD draft");
    assert(social_capture.source("") == "Social draft");
    hud_capture.clear();
    assert(social_capture.source("") == "Social draft");

    sensitive_commands();
    sensitive_matching();
    sensitive_overflow();
    sensitive_refusals();
    clear_history();
}
