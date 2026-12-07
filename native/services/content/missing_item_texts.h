// SPDX-License-Identifier: MIT
// kiln.content: the texts of Kiln's "Missing mod item" (the universal null item, Kiln_Unknown_Item), in every language Kiln
// ships. Item texts follow the GAME's language (the loca hook, newcontent.cpp pick_text), not Kiln UI's, so kiln-content reads
// Kiln's own locale files itself (<game>/kiln/locales/<language>.json, key group "content.missing_item") and does not go through
// KilnText. The English below is compiled in, so the item never shows blank; tests/missing_item_texts_test.cpp checks it
// against runtime/locales/en.json and every other locale file against its placeholders. Plain logic: no Windows, no game.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

namespace kc::missing {

struct Texts {
    std::string name;         // the null item's name
    std::string description;  // the null item's description, and a copy's until its mod is known
    std::string from;         // a copy's description: {item}, {mod}, {id}
    std::string from_unknown; // a copy's description when the server's index has no row for it: {id}
};

// The keys of the four texts in a locale file (the writer's runtime/locales/en.json "content.missing_item" group).
inline constexpr const char* kKeyName = "content.missing_item.name";
inline constexpr const char* kKeyDescription = "content.missing_item.description";
inline constexpr const char* kKeyFrom = "content.missing_item.from";
inline constexpr const char* kKeyFromUnknown = "content.missing_item.from_unknown";

inline const Texts& english() {
    static const Texts t{
        "Missing mod item",
        "From a mod your game could not load. Nothing is lost: the server keeps the real item.",
        "{item} from the mod {mod} (id {id}). Your game could not load it, so it can't be used here. Nothing is lost: the server "
        "keeps the real item.",
        "From a mod your game does not have (id {id}). It can't be used here. Nothing is lost: the server keeps the real item.",
    };
    return t;
}

// "pt_BR" / "pt-BR" -> "pt-br": the language keys of newcontent.cpp (lang_key)
inline std::string lang_of(std::string stem) {
    for (char& c : stem) {
        if (c == '_') c = '-';
        else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return stem;
}

// The value at a dotted key of a locale document, whichever way the file nests it: {"a":{"b":{"c":"x"}}}, {"a.b.c":"x"} or
// {"a":{"b.c":"x"}} (the format of a mod's locale file). nullptr: not there.
inline const nlohmann::json* find_key(const nlohmann::json& node, std::string_view dotted) {
    if (!node.is_object()) return nullptr;
    for (auto it = node.begin(); it != node.end(); ++it) {
        const std::string& k = it.key();
        if (dotted == k) return &*it;
        if (dotted.size() > k.size() && dotted.compare(0, k.size(), k) == 0 && dotted[k.size()] == '.')
            if (const nlohmann::json* r = find_key(*it, dotted.substr(k.size() + 1))) return r;
    }
    return nullptr;
}

// One locale document's four texts; a text the file lacks (a partial translation) is English's. false: the file has none of them.
inline bool read_texts(const nlohmann::json& doc, Texts* out) {
    const Texts& en = english();
    bool any = false;
    const auto take = [&](const char* key, const std::string& fallback) {
        if (const nlohmann::json* v = find_key(doc, key); v && v->is_string() && !v->get<std::string>().empty()) {
            any = true;
            return v->get<std::string>();
        }
        return fallback;
    };
    out->name = take(kKeyName, en.name);
    out->description = take(kKeyDescription, en.description);
    out->from = take(kKeyFrom, en.from);
    out->from_unknown = take(kKeyFromUnknown, en.from_unknown);
    return any;
}

// <dir>/*.json -> language key (the lowercased file stem: pt-br, zh-cn) -> texts. The primary subtag (pt, zh) is added when no file
// has that key, so a zh-tw or pt-pt game finds the nearest language rather than English. "*" and "en" are the compiled-in English
// always. `skipped` (optional) gets one line per file that could not be read. Read once at boot.
inline std::map<std::string, Texts> load_locales(const std::filesystem::path& dir, std::vector<std::string>* skipped = nullptr) {
    std::map<std::string, Texts> out;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".json") files.push_back(it->path());
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        const std::string name = file.filename().string();
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            if (skipped) skipped->push_back(name + ": not readable");
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false, true);  // comments allowed, as in a mod's locale file
        if (doc.is_discarded() || !doc.is_object()) {
            if (skipped) skipped->push_back(name + ": not a JSON object");
            continue;
        }
        Texts t;
        if (!read_texts(doc, &t)) continue;  // none of the four: this file has nothing of ours (not a problem)
        const std::string key = lang_of(file.stem().string());
        if (!key.empty() && key != "en") out.emplace(key, std::move(t));
    }
    std::vector<std::pair<std::string, Texts>> primary;
    for (const auto& [key, t] : out) {
        const size_t dash = key.find('-');
        if (dash != std::string::npos && dash > 0) primary.emplace_back(key.substr(0, dash), t);
    }
    for (auto& [key, t] : primary) out.emplace(std::move(key), std::move(t));  // emplace: a file's own key stays
    out["en"] = english();
    out["*"] = english();
    return out;
}

// `s` cut to at most `max` bytes at a UTF-8 boundary, without control characters (a name from a server is shown in a tooltip).
inline std::string clean(std::string_view s, size_t max = 64) {
    std::string t;
    t.reserve(std::min(s.size(), max));
    for (unsigned char c : s)
        if (c >= 0x20 && c != 0x7f) t += static_cast<char>(c);
    if (t.size() <= max) return t;
    size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;  // t[n] continues a character: back to its start
    t.resize(n);
    return t;
}

// {item}, {mod} and {id} (0x%08x) in `pattern`, each replaced once, in one pass (a value is never read as a placeholder). The
// names are cut to 64 bytes (clean).
inline std::string format(std::string_view pattern, std::string_view item, std::string_view mod, uint32_t id) {
    char hex[16];
    std::snprintf(hex, sizeof hex, "0x%08x", id);
    const std::string i = clean(item), m = clean(mod);
    std::string out;
    out.reserve(pattern.size() + i.size() + m.size() + 16);
    for (size_t at = 0; at < pattern.size();) {
        if (pattern.compare(at, 6, "{item}") == 0) out += i, at += 6;
        else if (pattern.compare(at, 5, "{mod}") == 0) out += m, at += 5;
        else if (pattern.compare(at, 4, "{id}") == 0) out += hex, at += 4;
        else out += pattern[at++];
    }
    return out;
}

}  // namespace kc::missing
