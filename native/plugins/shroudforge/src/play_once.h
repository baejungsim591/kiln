// SPDX-License-Identifier: MIT
// kiln-shroudforge in a "Play once: Without mods" start (kiln.profile no-mods): restore-only. No Windows code.
//
// Why: a player's "Play once without mods" ran on game data that ShroudForge's startup pass of his last modded start had
// written (93,194 resources against the game's 92,960), and the game crashed. Kiln loaded no plugin in that mode, so
// nothing put the clean data back. Now the core loads kiln-eml and this plugin at its early step in that mode (core
// early_plugins.h), and this plugin calls the fork's restore-only entry, shroudforge_restore_clean (its
// kiln/abi/restore_clean.h), instead of ShroudForge's startup preparation: ShroudForge puts its clean copy of the game
// data back only over the output it can prove its last startup pass left, and runs nothing else (no settings, migrations,
// updater, controller or package scan). No runtime is created and no package's files change, so the next start with
// mods runs the pass again.
//
// Only a proven, completed restore is "restored". Anything ShroudForge leaves as it is (output it cannot prove is its
// own, a pass that did not finish or failed, an interrupted change, a clean copy it cannot use), a restore that did not
// complete, or a start that does not reach the entry: the start goes on anyway (owner, 2026-12-06), with one kiln.log
// warning and shroudforge.json "playOnce" ({restore, mayBeModified, reason}; the support report carries
// kiln/state/*.json) saying why and that the data may still be modified.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace ksf::play_once {

// kiln_api.h KILN_LOG_WARN, KILN_LOG_INFO (plugin.cpp checks that they match)
constexpr int kWarn = 2, kInfo = 3;

struct Outcome {
    // "restored": ShroudForge proved its last pass's output and put the clean copy back; "clean": nothing of ShroudForge's
    // to put back (no pass on record, or the game data is its clean copy already); "not-restored": ShroudForge's output
    // of an earlier start may still be in the game data, `reason` says why
    std::string restore;
    std::string reason;  // "" unless not-restored
    int level = kInfo;   // kiln.log level of `line`
    std::string line;    // kiln.log's one line for it
    bool may_be_modified() const { return restore == "not-restored"; }
};

// shroudforge.json "playOnce"
inline nlohmann::json json(const Outcome& o) {
    nlohmann::json j{{"restore", o.restore}, {"mayBeModified", o.may_be_modified()}};
    if (!o.reason.empty()) j["reason"] = o.reason;
    return j;
}

// Did ShroudForge run a startup pass in an earlier start (its state.json "assets" status applied, preparing or failed:
// legacy_wanted's test in plugin.cpp)? `state_json`: the file's text, std::nullopt when it is not there. A file that is
// there but cannot be read says nothing: true, and ShroudForge's own pass decides.
inline bool earlier_pass(std::optional<std::string_view> state_json) {
    if (!state_json) return false;
    const auto doc = nlohmann::json::parse(state_json->begin(), state_json->end(), nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return true;
    const auto assets = doc.find("assets");
    if (assets == doc.end()) return false;
    if (!assets->is_object()) return true;
    const auto status = assets->find("status");
    if (status == assets->end() || !status->is_string()) return true;
    const auto& s = status->get_ref<const std::string&>();
    return s == "applied" || s == "preparing" || s == "failed";
}

// ShroudForge's own words, on one line and at most 300 characters (sf_startup.rs MAX_ERROR)
inline std::string one_line(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (out.size() >= 300) return out + "...";
        out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    return out;
}

inline Outcome clean(std::string why) {
    return {"clean", "", kInfo,
            "Play once without mods: " + why + ", so ShroudForge has nothing to put back; no ShroudForge mod runs this start"};
}

inline Outcome not_restored(const std::string& why) {
    return {"not-restored", why, kWarn,
            "Play once without mods: ShroudForge could not put the clean game data back (" + why + "); the game starts "
            "anyway, and its data may still be modified by the ShroudForge mods of an earlier start. Steam's \"Verify "
            "integrity of game files\" puts the original files back"};
}

// The start does not run ShroudForge's pass (`why`): nothing is lost when no earlier pass is on record.
inline Outcome not_run(std::optional<std::string_view> state_json, const std::string& why) {
    if (!earlier_pass(state_json)) return clean("no startup pass of ShroudForge is on record");
    return not_restored(why);
}

// kiln/abi/restore_clean.h's answers
constexpr int32_t kRestored = 1, kNothing = 0, kUntouched = -1, kFailed = -2;

// After shroudforge_restore_clean: `code` its answer, `reason` its words.
inline Outcome after_restore(int32_t code, std::string_view reason) {
    const std::string words = one_line(reason);
    switch (code) {
        case kRestored:
            return {"restored", "", kInfo,
                    "Play once without mods: ShroudForge put its clean copy of the game data back over the output of its "
                    "last startup pass; no ShroudForge mod runs this start"};
        case kNothing: return clean(words.empty() ? std::string("ShroudForge found nothing of its own in the game data") : words);
        case kUntouched:
            return not_restored(words.empty() ? std::string("ShroudForge could not prove the game data is its own output")
                                              : words);
        case kFailed:
            return not_restored("ShroudForge's restore did not complete" + (words.empty() ? std::string() : ": " + words));
        default: return not_restored("ShroudForge's restore answered " + std::to_string(code));
    }
}

}  // namespace ksf::play_once
