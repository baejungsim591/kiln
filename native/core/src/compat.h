// SPDX-License-Identifier: MIT
// Closed-source DLL mods (docs/kiln/engines/README.md): the overlap report and the compatibility rules in kiln-core.
//  - overlaps: where another module's hook and a Kiln-hosted hook meet (foreign-before / foreign-over from the hook map,
//    refused from ShroudForge's state), added to state/hooks.json as "overlaps" with one kiln.log warning each;
//  - rules (schema/compat-rules.schema.json, compat_rules.h): evaluated whenever the map is written (boot end, first
//    world, changes), reported as "rules"; a `disable` of a mod the profile lists is applied before anything reads the
//    profile (apply_early); `late` and `disable` of chain entries belong to the launcher (it writes chain.ini) and are
//    reported as not applied. A `disable` of a dllmain native mod the proxy loaded already is not applied either (its DLL
//    runs); a `late` of EMF's loader, or of a DLL another loader started first, is not applied (it cannot be deferred).
//    A `before` (dev.29: the launcher loads the target late and keeps the subject early) is reported as applied when the
//    rows show that order.
#pragma once
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "compat_rules.h"
#include "../../plugins/compat/original_code_service.h"
#include "nlohmann/json.hpp"

namespace kiln::compat {

using ojson = nlohmann::ordered_json;

// A chain entry as the proxy and the late phase left it.
struct ChainRow {
    std::string path;    // the proxy's canonical path (UTF-8, Windows form)
    std::string file;    // its file name
    std::string source;  // chain | emf | profile
    std::string status;  // loaded | failed | missing | refused | duplicate | skipped | late (not loaded yet)
    bool late = false;   // named in chain.ini [late]: the proxy left it to the core
    // [late] had no effect: the DLL was in the process before the late phase (another loader started it). The row is
    // `loaded`, not a late entry.
    bool late_ignored = false;
    // EMF's own loader (a [chain] entry): it starts EMF itself, which kiln-emf has to see when the plugins start, so the
    // proxy never defers it and a `late` for it cannot apply.
    bool loader = false;
    // A dinput8-chain.ini entry while EMF's loader is chained: that loader starts the DLL itself, before [late] can.
    bool started_by_loader = false;
    // dev.29, for `before` rules: the engine word of the loaded DLL when its exports name one the core knows
    // ("ultimate-asi-loader": IsUltimateASILoader, as the launcher's engines table), else empty; and for a [profile] entry
    // the dllmain native mod whose DLL it is ("kiln:<id>"), else empty.
    std::string engine;
    std::string mod;
    bool on() const { return status == "loaded" || status == "duplicate" || status == "late"; }
};

// A hook ShroudForge could not place (its state/shroudforge.json "native" status: `game_thread=unavailable(<hook>:<reason>)`).
struct Refused {
    std::string hook, reason;
};

// Owner names in the report: the registry's `service:` / `plugin:` prefix, a leading `kiln-` and `.dll` are dropped.
std::string normalize_owner(std::string_view owner);
// The refused hooks in <state>/shroudforge.json's text; sf_running: its mode is hosted or self-hosted.
std::vector<Refused> parse_sf_status(std::string_view text);
bool sf_running(std::string_view text);

// A string member of a JSON object: empty when `obj` is no object, has no such key or the value is not a string (null
// included). The reports are built from files and maps other modules shape; a `.value(key, std::string())` throws on null.
std::string json_text(const ojson& obj, const char* key);
// True only for a boolean true member.
bool json_flag(const ojson& obj, const char* key);
// What identifies an overlap for "log it once": kind, symbol (else hook), the other side's module and offset. Never throws.
std::string overlap_key(const ojson& overlap);

// The "overlaps" array for a hook map document (hooks.json: "targets", "foreign") with the chain entries and refusals.
// Pure: no process state is read.
ojson compute_overlaps(const ojson& map, const std::vector<ChainRow>& chain, const std::vector<Refused>& refused);

// dev.30.3, `known` rules: an overlap whose foreign module a fired `known` rule's subject names (a module pattern) is a
// known, harmless one. It gets "known": <rule id> and "fix": "none", and its message says so with the rule's message; kiln.log
// logs it as info, not a warning. Returns how many were marked. Pure.
size_t mark_known(ojson& overlaps, const std::vector<const Rule*>& fired);

// Whether `bytes` holds `text` as 8-bit or UTF-16LE text, ASCII case ignored (as crates/kiln-manage/src/pe.rs
// contains_text, which the launcher's engine table reads DLLs with). Pure.
bool contains_text(std::string_view bytes, std::string_view text);

// What a rule became in this start (the "rules" section of hooks.json): applied, and a note saying what was done or why not.
struct Outcome {
    bool applied = true;
    std::string note;
};
// What the report needs to know beyond the chain rows and the facts.
struct RuleContext {
    std::vector<std::pair<std::string, std::string>> early;  // rule id -> what apply_early() did for it
    std::set<std::string> rule_off;                          // "<engine>:<id>" a rule switched off (still part of this start)
    std::set<std::string> proxy_loaded;                      // ids of the `disable` rules whose mod's DLL the proxy loaded already
};
// Pure: nothing of the process is read. A `before` rule (dev.29) is judged on the rows' order: the proxy's rows load in
// list order, a row the late phase loaded after every early one; applied when each subject row loaded before each target row.
Outcome outcome_of(const Rule& rule, const std::vector<ChainRow>& rows, const Facts& facts, const RuleContext& ctx);

// Boot, in order (boot.cpp): init() after the profile is read (rule files, hook-map extension); apply_early() before the
// native loader and the plugins read the profile; boot_done() after hooks.json was first written.
void init();
// fix-emf-beside (0.2.0-dev.32.24): EMF's own loader in this process anyway, under any file name (emf_loader.h): one
// kiln.log warning in the player's words, and its file for kiln-emf's in-game notice and kiln-eml's eml.json (the
// private emf_loader::kRunningVar; unset when there is none). After the proxy's chain, before the early plugins
// (boot.cpp log_proxy). Returns the loader's file, empty when none.
std::string note_emf_loader();
void apply_early();
// Current profile facts (without entries disabled by a rule), and a copy of the wait rules. Boot only.
std::vector<Rule> native_wait_rules(Facts* facts);
const OriginalCodeApi* original_code_table();
void boot_done();

}  // namespace kiln::compat
