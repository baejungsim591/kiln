// SPDX-License-Identifier: MIT
// kiln-shroudforge in a "Play once: Without mods" start (kiln.profile no-mods): restore-only. No Windows code, so the host
// test (tests/test-play-once.sh) builds it on Linux.
//
// Why: a player's "Play once without mods" ran on game data that ShroudForge's startup pass of his last modded start had
// written (93,194 resources against the game's 92,960), and the game crashed. Kiln loaded no plugin in that mode, so
// nothing put the clean data back. Now the core loads kiln-eml and this plugin at its early step in that mode (core
// early_plugins.h), and this plugin runs ShroudForge's startup pass with every package off (the fork's
// shroudforge_host_skip_all_packages): with no startup mod on, after an earlier pass, ShroudForge puts its clean copy of
// the game data back (the fork's run_startup, as when the last startup mod is switched off). No ShroudForge mod runs: no
// runtime is created, no DLL Manager DLL loads, and no package's files change, so the next start with mods applies them
// again as after any profile change.
//
// When there is nothing trustworthy to put back (a pass that failed or refused the clean copy, a runtime that cannot run
// the pass with every package off, ...), the start goes on anyway (owner, 2026-12-06): one kiln.log warning and
// shroudforge.json "playOnce" ({restore, mayBeModified, reason}; the support report carries kiln/state/*.json) say why and
// that the data may still be modified.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"
#include "startup_pass.h"

namespace ksf::play_once {

// kiln_api.h KILN_LOG_WARN, KILN_LOG_INFO (plugin.cpp checks that they match)
constexpr int kWarn = 2, kInfo = 3;

struct Outcome {
    // "restored": the pass ran with every package off and put the clean copy back; "clean": nothing of ShroudForge's to
    // put back (no earlier pass, or an earlier start's pass with no startup mod left the clean copy); "not-restored":
    // ShroudForge's output of an earlier start may still be in the game data, `reason` says why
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

// After shroudforge_prepare_startup with every package off: `prepared` its answer, `pass` startup_pass::classify of the
// records before and after, `after` the record's text after it (for ShroudForge's own words).
inline Outcome after_pass(bool prepared, const startup_pass::Pass& pass, std::optional<std::string_view> after) {
    std::string words;
    if (after) {
        const auto doc = nlohmann::json::parse(after->begin(), after->end(), nullptr, false);
        if (doc.is_object())
            if (const auto a = doc.find("assets"); a != doc.end() && a->is_object())
                for (const char* key : {"recoveryError", "error"})
                    if (const auto e = a->find(key); e != a->end() && e->is_string() && !e->get_ref<const std::string&>().empty()) {
                        words = play_once::one_line(e->get_ref<const std::string&>());
                        break;
                    }
    }
    const auto failed = [&](const char* what) {
        return not_restored(words.empty() ? std::string(what) : std::string(what) + ": " + words);
    };
    if (!prepared) return failed("ShroudForge's startup pass failed (the [sf] lines say why)");
    switch (pass.kind) {
        case startup_pass::Kind::Ran:
            if (pass.status == "failed") return failed("ShroudForge's startup pass failed");
            if (pass.mods == 0)
                return {"restored", "", kInfo,
                        "Play once without mods: ShroudForge's startup pass ran with every mod off and put the clean copy "
                        "of the game data back; no ShroudForge mod runs this start"};
            return not_restored("ShroudForge's record of its pass does not say that it ran with no startup mod");
        case startup_pass::Kind::Reused:
            if (pass.mods == 0)
                return clean("the game data is the clean copy that ShroudForge's pass of " +
                             startup_pass::utc(pass.completed_at) + " put back, and nothing changed since");
            return not_restored("ShroudForge kept the game data of its pass of " + startup_pass::utc(pass.completed_at) +
                                startup_pass::counted(pass.mods));
        case startup_pass::Kind::None: return clean("no startup pass of ShroudForge is on record");
        case startup_pass::Kind::Unknown: break;
    }
    return not_restored("ShroudForge's record of its pass (shroudforge/state.json \"assets\") cannot tell whether the "
                        "clean copy went back");
}

}  // namespace ksf::play_once
