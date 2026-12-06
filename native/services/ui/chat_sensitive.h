// SPDX-License-Identifier: MIT
// Sensitive chat commands (GitHub #44 leftovers, 0.2.0-dev.32.24): a line that runs one is kept nowhere on this client,
// not in the Up/Down history (chat_history.h: memory and chat-history.json) and not in the chat log (chat_log.h: the log
// panel's store). Two sources:
//  - kBuiltIn, the safety net on every server: /login, /password, /register, /auth;
//  - the commands the server marks sensitive (Kiln.Commands: CommandRegistration.Sensitive(), [Command(Sensitive = true)]),
//    which Kiln.Ui learns from the server's command list (kiln:commands message 3, before the index reply) and hands over
//    through kiln.ui's internal chat_lines op 9 (chat_input_probe.cpp). An older server sends none: the built-ins only.
// One rule for both (command() below): a line runs a command the way Kiln.Commands reads it (Commands.IsCommandLine, then
// CommandLine.Tokenize, then Commands.Find): after leading whitespace, the prefix ("/", or the server's own prefix) and no
// whitespace right after it; the command is the first word as the tokenizer reads it ("double" or 'single' quotes group,
// a backslash escapes, any .NET whitespace separates), compared without ASCII case (command names are ASCII; .NET's
// OrdinalIgnoreCase folds no other character onto them). With the server's overflow flag (more sensitive names than
// message 3 carries) every command line after the server's prefix is sensitive. Pure and header-only: no Windows, no game
// memory, no logging (host tests: tests/chat_history_test.cpp, tests/chat_log_test.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kui::chat_sensitive {

inline constexpr std::string_view kBuiltIn[] = {"login", "password", "register", "auth"};
// op 9's caps (Kiln's own, the Kiln.Chat side's: CommandIndexSensitive): a command name is at most 48 bytes, a prefix 8
inline constexpr size_t kMaxNames = 512, kMaxName = 48, kMaxPrefix = 8;
inline constexpr size_t kMaxBytes = 1 + kMaxPrefix + 2 + kMaxNames * (1 + kMaxName);

constexpr char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

inline bool same(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

// The bytes of a character .NET's char.IsWhiteSpace knows at text[i] (UTF-8), 0 for any other.
inline size_t space(std::string_view t, size_t i) {
    const auto at = [&](size_t k) { return i + k < t.size() ? static_cast<uint8_t>(t[i + k]) : 0; };
    const uint8_t c = at(0), c1 = at(1), c2 = at(2);
    if (c == ' ' || (c >= 0x09 && c <= 0x0d)) return 1;
    if (c == 0xc2 && (c1 == 0x85 || c1 == 0xa0)) return 2;                               // U+0085, U+00A0
    if ((c == 0xe1 && c1 == 0x9a && c2 == 0x80) || (c == 0xe3 && c1 == 0x80 && c2 == 0x80) ||  // U+1680, U+3000
        (c == 0xe2 && c1 == 0x80 && ((c2 >= 0x80 && c2 <= 0x8a) || c2 == 0xa8 || c2 == 0xa9 || c2 == 0xaf)) ||
        (c == 0xe2 && c1 == 0x81 && c2 == 0x9f))                                          // U+2000-200A/2028/2029/202F/205F
        return 3;
    return 0;
}

// Whether `text` is a command line of `prefix`; its command word (CommandLine.Tokenize's first token, at most kMaxName + 1
// bytes: longer is no name) goes to `word`.
inline bool command(std::string_view text, std::string_view prefix, std::string* word) {
    word->clear();
    size_t i = 0;
    for (size_t n; (n = space(text, i)) != 0;) i += n;
    if (prefix.empty() || text.substr(i, prefix.size()) != prefix) return false;
    i += prefix.size();
    if (i >= text.size() || space(text, i)) return false;
    char quote = 0;
    for (; i < text.size() && word->size() <= kMaxName; ++i) {
        const char c = text[i];
        if (quote) {
            if (c == quote) quote = 0;
            else if (c == '\\' && i + 1 < text.size() && (text[i + 1] == quote || text[i + 1] == '\\')) word->push_back(text[++i]);
            else word->push_back(c);
        } else if (space(text, i)) {
            break;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else {
            word->push_back(c == '\\' && i + 1 < text.size() ? text[++i] : c);
        }
    }
    return true;
}

class Names {
public:
    // op 9's data: u8 prefix byte count (0..8), the prefix, u16 count (0..512; bit 15: the overflow flag, every command
    // line after the prefix), then count x (u8 byte count 1..48, the name); no control bytes, no spaces, nothing after the
    // last name. An empty buffer (len 0): no server names. False (also no data with a length) refuses the whole buffer
    // and keeps the old set.
    bool replace(const uint8_t* data, size_t len) {
        if (len == 0) {
            prefix_.clear();
            names_.clear();
            all_ = false;
            return true;
        }
        if (!data || len > kMaxBytes) return false;
        size_t at = 0;
        std::string prefix;
        if (!text(data, len, at, kMaxPrefix, true, &prefix)) return false;
        if (len - at < 2) return false;
        const bool all = (data[at + 1] & 0x80) != 0;
        const size_t count = static_cast<size_t>(data[at]) | (static_cast<size_t>(data[at + 1] & 0x7f) << 8);
        at += 2;
        if (count > kMaxNames) return false;
        std::vector<std::string> names;
        names.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            std::string name;
            if (!text(data, len, at, kMaxName, false, &name)) return false;
            for (char& c : name) c = lower(c);
            names.push_back(std::move(name));
        }
        if (at != len) return false;
        prefix_ = std::move(prefix);
        names_ = std::move(names);
        all_ = all;
        return true;
    }

    // A line that runs a sensitive command: a built-in name after "/" or the server's prefix, or a server name after the
    // server's prefix (with the overflow flag: any command line after it).
    bool line(std::string_view text) const {
        std::string word;
        for (const std::string_view prefix : {std::string_view("/"), std::string_view(prefix_)}) {
            if (!command(text, prefix, &word)) continue;
            if (all_ && prefix == prefix_) return true;
            for (const auto name : kBuiltIn)
                if (same(word, name)) return true;
            if (prefix != prefix_) continue;
            for (const auto& name : names_)
                if (same(word, name)) return true;
        }
        return false;
    }

    size_t size() const { return names_.size(); }
    bool all() const { return all_; }
    const std::string& prefix() const { return prefix_; }

private:
    static bool text(const uint8_t* data, size_t len, size_t& at, size_t cap, bool may_be_empty, std::string* out) {
        if (at >= len) return false;
        const size_t n = data[at++];
        if (n > cap || n > len - at || (n == 0 && !may_be_empty)) return false;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t c = data[at + i];
            if (c <= 0x20 || c == 0x7f) return false;
        }
        out->assign(reinterpret_cast<const char*>(data + at), n);
        at += n;
        return true;
    }

    std::string prefix_;
    std::vector<std::string> names_;  // ASCII-lowercased, as Kiln.Commands keeps them
    bool all_ = false;                // the overflow flag
};

}  // namespace kui::chat_sensitive
