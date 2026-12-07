// SPDX-License-Identifier: MIT
// <game>/kiln/kiln.json (all keys optional):
//   { "policy": "ask" | "verified-only" | "any", "clr": true, "plugins": true, "log_level": "info",
//     "native": { "policy": "always" | "verified-only" | "never" },
//     "preview": true | ["<capability>", ...],
//     "server": { ...same keys... }, "client": { ...same keys... } }
// The "server" / "client" section, when present, overrides the top-level keys on that side (apply_side, once the
// exe's identity is known), so one kiln.json can say e.g. verified-only for servers and any for a test client.
// policy "ask" (default): on an unverified build, the client asks and the dedicated server warns and continues. A
// launcher start whose Continue the player already pressed says so in kiln/unverified-start.json: no second question.
// "any" continues without asking. "verified-only" in a side section keeps Kiln idle on an unverified build.
// Top-level "verified-only" is treated as "ask".
// native.policy (docs/kiln/native-mods.md): "always" (default), "verified-only" (follows an allowed unverified
// session), or "never". An idle session loads no native mods.
// preview: lifts the client gate (gates.h): true (or "all") for every capability that is held until its game test, or
// a list of their names. A side section's "preview" replaces the top-level one.
// developer_debugging: true writes kiln/state/debug/<pid>.json and serves the debugger's control pipe (debug_descriptor.h); default false, a side section's value replaces the top-level one.
// "tasks": { "workers": 1..8, "long_running_global": 1..16, "watchdog_running_s": 5..600, "watchdog_queued_s": 5..600 }:
// kiln.tasks' pool (TasksConfig below); also in a side section.
// "tooltipProbe": true | "<key>": the tooltip probe of the guided client session (kiln.ui.values, a client test build's
// switch; also in the "client" section; the environment variable KILN_TOOLTIP_PROBE does the same): a fixed test block
// in the game's item detail view, stepped through with the key (default F3), and "tooltip-probe:" lines in kiln.log.
// "mapLayersTrace": true (a side section replaces it; the environment variable KILN_MAP_LAYERS_TRACE=1 does the same): kiln.map
// writes, per map screen and rate-limited, what each stage of its map-layer draw pass saw ("kiln.map trace:" lines in
// kiln.log; docs/kiln/services/map.md "Diagnosing a layer that never draws"). Off by default.
// "new_build_backup": { "enabled": true, "max_mib": 4096, "keep": 3 } (since 0.2.0-dev.32.14; save_backup.h): the copy of the
// saves and Kiln's world records at the first start of a game build Kiln has no verified record of. enabled false: none;
// max_mib 1..1048576: a bigger backup is not made (kiln.log says so); keep 1..50: the newest automatic backups kept in
// <game>/kiln/backups/new-build. Also in a side section (key by key, as "tasks").
// "boot": { "testRefuse": { "<mod id>": "<collector>" } }: labs only (policy any, ignored otherwise): kiln.boot hands that
// collector an unreadable document of that mod, so the collector refuses it and the mod is dropped from the boot generation
// (the forced-drop proof of chapter 08; a release never sets it).
// "boot": { "testFault": { "<mod id>": "content" } }: labs only, the same rules: the world refuses that mod's first boot item or
// recipe at registration (its late-fault proof: a required mod stops the start at that load, an optional one runs without it).
#pragma once
#include <map>
#include <string>
#include <vector>

#include "common.h"

namespace kiln {

enum class BuildPolicy { Ask, VerifiedOnly, Any };
enum class NativePolicy { Always, VerifiedOnly, Never };

// kiln.json "tasks" (kiln.tasks' pool; docs/kiln/services/tasks.md): the global knobs only. The per-owner limits are
// part of the contract mods see (kiln_tasks.h) and are not configurable. An absent key keeps the value before it (the
// default, or the top-level one for a side section); a wrong type or a value out of its bound gives the default and
// one kiln.log warning naming the key and the bound.
struct TasksConfig {
    uint32_t workers = 0;              // 1..8; 0 = the default clamp(cores / 4, 1, 4)
    uint32_t long_running_global = 8;  // 1..16
    uint32_t watchdog_running_s = 30;  // 5..600
    uint32_t watchdog_queued_s = 30;   // 5..600
};

// kiln.json "new_build_backup" (see above): an absent key keeps the value before it; a wrong type or a value out of its
// bound gives the default and one kiln.log warning naming the key and the bound.
struct NewBuildBackupConfig {
    bool enabled = true;
    uint32_t max_mib = 4096;  // 1..1048576
    uint32_t keep = 3;        // 1..50
};

struct Config {
    BuildPolicy policy = BuildPolicy::Ask;
    bool policy_any() const { return policy == BuildPolicy::Any; }
    bool unverified_allowed = false;  // the session decision, separate from the kiln.json choice
    bool clr = true;
    bool plugins = true;
    int log_level = KILN_LOG_INFO;
    NativePolicy native_policy = NativePolicy::Always;
    bool preview_all = false;           // "preview": true
    std::vector<std::string> preview;   // "preview": [names]
    bool developer_debugging = false;   // "developer_debugging": true
    std::map<std::string, std::string> boot_test_refuse;  // "boot": {"testRefuse": {mod: collector}} (labs, policy any)
    std::map<std::string, std::string> boot_test_fault;   // "boot": {"testFault": {mod: collector}} (labs, policy any)
    TasksConfig tasks;                                    // "tasks": {...} (a side section overrides key by key)
    std::string tooltip_probe;                            // "tooltipProbe": "" off, "default" (true) or a key name
    bool map_layers_trace = false;                        // "mapLayersTrace": true (kiln.map's draw-pass trace)
    NewBuildBackupConfig new_build_backup;                // "new_build_backup": {...} (a side section overrides key by key)
};

const char* build_policy_name(BuildPolicy p);
const char* native_policy_name(NativePolicy p);  // "always" | "verified-only" | "never"

const Config& config();
void load_config();
void allow_unverified_session();  // the effective policy for this process only
// kiln/unverified-start.json {"build": "<exe sha256>", "created": <unix seconds>, "nonce": "<32 hex>"}: written when the player
// pressed Continue on its unverified-build question for the start it makes (kiln_manage::launch). Read and deleted
// whenever it is there (the client asks at every start); true when it names `sha256` (any case) and was written at
// most 10 minutes ago, at most 60 s ahead (play-once.ini's rule), AND its nonce matches this process's command line.
// A file that cannot be deleted never counts. A plain Steam Play start has no nonce and always asks.
bool launcher_allowed_unverified(const std::string& sha256, const std::string& launch_nonce);
void apply_side(uint32_t side);  // KILN_SIDE_*: applies the side's section of kiln.json
// The build pack boot chose for the running exe (packs.h select, docs/kiln/build-packs.md, since 0.2.0-dev.32.15): its
// folder, or empty for none. Set once by boot before the record is read; from then on the readers below read the
// pack's record of the exe in place of the release's (the pack stands in for the release's data of that exe).
void set_build_pack(const std::filesystem::path& dir);
// kiln/sigdb/builds/<side>/<sha256>.json, or the same path inside the build pack set above.
std::filesystem::path build_record_file(uint32_t side, const std::string& sha256);
bool build_verified(uint32_t side, const std::string& sha256, std::string* note);

// One entry of a build record's "holds" (docs/kiln/sigport.md "Holds", since 0.2.0-dev.32.6): something Kiln keeps off
// on that exe although its names resolve, and the player-facing reason. A feature hold names a sigdb feature
// ({"feature": ...}), a capability hold a kiln.caps row that is no sigdb feature ({"capability": ...}: a service's own
// row, a managed row).
struct BuildHold {
    std::string name;
    std::string reason;
    bool capability = false;
};
// The holds of kiln/sigdb/builds/<side>/<sha256>.json, in the record's order, each name once. Read whatever "verified"
// says (policy any applies them too). Where the list is not as written the safe side wins: an entry that names
// something holds it (a bare name is a feature; one with both keys holds both names), without a reason it gets a
// default one; an entry that names nothing is skipped; a name held twice keeps its first entry. Each such entry is one
// kiln.log warning naming its index. No record, or no "holds": none, silently. A "holds" that is not a list, or a
// record that is unreadable or for another exe or side: none, with a warning (under policy any no other line would say
// the holds were not applied). Whether a feature hold names a sigdb feature is sigdb's to say (set_holds).
std::vector<BuildHold> build_holds(uint32_t side, const std::string& sha256);

// One entry of a build record's "qualified" (docs/kiln/sigport.md "Qualified on this build", since 0.2.0-dev.32.15):
// something Kiln qualified on that exe beyond its names resolving (a layout read off it, a frame description checked in
// a lab, a pairing with a peer build), by name, as data instead of a list of exe hashes in a service. `with`: the
// values it holds with (a peer build's exe sha256 and a catalog digest, "<a>/<b>"), in the record's order; often none.
struct BuildQualification {
    std::string name;
    std::string level;  // "static", "lab" or "seen": what it rests on (sigdb/builds/README.md)
    std::vector<std::string> with;
};
// The "qualified" of kiln/sigdb/builds/<side>/<sha256>.json: {"<name>": {"level", "date", "evidence", "with"?}, ...}.
// Read whatever "verified" says (policy any applies them too; a service that needs a verified build asks for that too).
// The safe side wins: an entry that is not as written (a name with '/' or outside the capability name rule, a name
// given twice, a level that is none of the three, a "with" that is not a list of non-empty value strings) qualifies
// nothing, one kiln.log warning each; the others still qualify. No record, or no "qualified": none, silently. A
// "qualified" that is not an object or is given twice, or a record that is unreadable or for another exe or side: none,
// with a warning.
std::vector<BuildQualification> build_qualifications(uint32_t side, const std::string& sha256);

}  // namespace kiln
