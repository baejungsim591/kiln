// SPDX-License-Identifier: MIT
// Sensitive chat commands (GitHub #44 leftovers, 0.2.0-dev.32.25): a line that runs one is kept nowhere on this client,
// not in the Up/Down history (chat_history.h: memory and chat-history.json) and not in the chat log (chat_log.h: the log
// panel's store). Two sources:
//  - kBuiltIn, the safety net on every server: /login, /password, /register, /auth;
//  - the commands the server marks sensitive (Kiln.Commands: CommandRegistration.Sensitive(), [Command(Sensitive = true)]),
//    which Kiln.Ui learns from the server's command list (kiln:commands message 3, before the index reply) and hands over
//    through kiln.ui's internal chat_lines op 9 (chat_input_probe.cpp). An older server sends none: the built-ins only.
// A line is a command line when it starts with the prefix ("/", or the server's own prefix); its first word (up to a space)
// is the command, compared without ASCII case. Pure and header-only: no Windows, no game memory, no logging (host tests:
// tests/chat_history_test.cpp, tests/chat_log_test.cpp).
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

// The command word of `text` after `prefix` (leading spaces skipped); empty when `text` is no command line of it.
inline std::string_view command(std::string_view text, std::string_view prefix) {
    size_t i = 0;
    while (i < text.size() && text[i] == ' ') ++i;
    text.remove_prefix(i);
    if (prefix.empty() || text.substr(0, prefix.size()) != prefix) return {};
    text.remove_prefix(prefix.size());
    return text.substr(0, text.find_first_of(" \t"));
}

class Names {
public:
    // op 9's data: u8 prefix byte count (0..8), the prefix, u16 count (0..512), then count x (u8 byte count 1..48, the
    // name); no control bytes, no spaces, nothing after the last name. A null or empty buffer: no server names. False
    // refuses the whole buffer and keeps the old set.
    bool replace(const uint8_t* data, size_t len) {
        if (!data || len == 0) {
            prefix_.clear();
            names_.clear();
            return true;
        }
        if (len > kMaxBytes) return false;
        size_t at = 0;
        std::string prefix;
        if (!text(data, len, at, kMaxPrefix, true, &prefix)) return false;
        if (len - at < 2) return false;
        const size_t count = static_cast<size_t>(data[at]) | (static_cast<size_t>(data[at + 1]) << 8);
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
        return true;
    }

    // A line that runs a sensitive command: a built-in name after "/" or the server's prefix, or a server name after the
    // server's prefix.
    bool line(std::string_view text) const {
        for (const std::string_view prefix : {std::string_view("/"), std::string_view(prefix_)}) {
            const std::string_view word = command(text, prefix);
            if (word.empty()) continue;
            for (const auto name : kBuiltIn)
                if (same(word, name)) return true;
            if (prefix != prefix_) continue;
            for (const auto& name : names_)
                if (same(word, name)) return true;
        }
        return false;
    }

    size_t size() const { return names_.size(); }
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
};

}  // namespace kui::chat_sensitive
