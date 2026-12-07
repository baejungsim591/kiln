// SPDX-License-Identifier: MIT
// kiln.ui: the player's chat switches in kiln.json (chat_input_probe.cpp reads them once at start; host test
// tests/overlay_mode_test.cpp). No windows.h.
//
//   "ui": { "chatHistory": true }      Up/Down history in the game's chat field (off by default)
//   "ui": { "chatCompletion": false }  Tab completion of Kiln commands (on by default since 0.2.0-dev.29.22)
//   "ui": { "chatRich": false }        Kiln's rich lines in the game's chat (on by default; chat_rich.cpp)
//   "ui": { "chatClicks": false }      clickable Kiln lines in the game's chat (on by default; chat_click.cpp)
//   "ui": { "chatLog": false }         the chat log, memory only (on by default; chat_log.cpp)
//   "ui": { "chatLogLines": 2000 }     lines the chat log keeps, 200-10000 (chat_log.cpp)
//
// KILN_CHAT_HISTORY / KILN_CHAT_COMPLETION, where they are set, win (chat_input_probe_install).
#pragma once
#include <string_view>

#include "nlohmann/json.hpp"

namespace kui {

// kiln.json's text -> the switch `key` of its "ui" section: its value when it is a boolean; `fallback` (the setting's
// default) for a file, section or key that is missing, not readable or not a boolean. Comments allowed, as the core
// reads kiln.json.
inline bool chat_setting(std::string_view kiln_json, const char* key, bool fallback) {
    try {
        const auto doc = nlohmann::json::parse(kiln_json.begin(), kiln_json.end(), nullptr, false, true);
        if (!doc.is_object()) return fallback;
        const auto ui = doc.find("ui");
        if (ui == doc.end() || !ui->is_object()) return fallback;
        const auto v = ui->find(key);
        return v != ui->end() && v->is_boolean() ? v->get<bool>() : fallback;
    } catch (...) {
        return fallback;
    }
}

// A switch that has an environment variable too (KILN_UI_MEMORY_CHECK, KILN_FOG_PATCH): the variable, where it is set,
// wins over kiln.json. `forced` is chat_env_switch's answer: 1, 0, or -1 for unset (or anything else).
inline bool setting_with_env(int forced, bool from_kiln_json) { return forced >= 0 ? forced == 1 : from_kiln_json; }

// kiln.json's text -> the integer `key` of its "ui" section (chat_log.cpp: "chatLogLines"); `fallback` for a file,
// section or key that is missing, not readable or not an integer.
inline long long chat_setting_number(std::string_view kiln_json, const char* key, long long fallback) {
    try {
        const auto doc = nlohmann::json::parse(kiln_json.begin(), kiln_json.end(), nullptr, false, true);
        if (!doc.is_object()) return fallback;
        const auto ui = doc.find("ui");
        if (ui == doc.end() || !ui->is_object()) return fallback;
        const auto v = ui->find(key);
        return v != ui->end() && v->is_number_integer() ? v->get<long long>() : fallback;
    } catch (...) {
        return fallback;
    }
}

}  // namespace kui
