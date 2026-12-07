// SPDX-License-Identifier: MIT
#include "config.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#include "log.h"
#include "nlohmann/json.hpp"

namespace kiln {
namespace {
Config g_config;
nlohmann::json g_doc;  // kiln.json as read, for apply_side
std::filesystem::path g_build_pack;  // the build pack boot chose for this exe (packs.h), empty for none

int parse_level(const std::string& s) {
    if (s == "error") return KILN_LOG_ERROR;
    if (s == "warn" || s == "warning") return KILN_LOG_WARN;
    if (s == "debug") return KILN_LOG_DEBUG;
    if (s == "trace") return KILN_LOG_TRACE;
    return KILN_LOG_INFO;
}
// Old bundles wrote top-level "verified-only" even when nobody chose it. A side section can opt out.
void read_policy(const nlohmann::json& sec, const char* where, bool explicit_policy) {
    const auto it = sec.find("policy");
    if (it == sec.end()) return;
    const std::string p = it->is_string() ? it->get<std::string>() : "";
    if (p == "ask") g_config.policy = BuildPolicy::Ask;
    else if (p == "verified-only") {
        g_config.policy = explicit_policy ? BuildPolicy::VerifiedOnly : BuildPolicy::Ask;
        if (!explicit_policy) KLOG_I("config: the top-level legacy verified-only setting now uses policy ask");
    } else if (p == "any") g_config.policy = BuildPolicy::Any;
    else KLOG_W("config: %s policy '%s' is not ask, verified-only or any; ignored", where, p.c_str());
}

// "native": {"policy": ...}; an unknown value keeps the current one (logged).
void read_native(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("native") || !sec["native"].is_object()) return;
    const auto& n = sec["native"];
    if (!n.contains("policy")) return;
    const std::string p = n["policy"].is_string() ? n["policy"].get<std::string>() : "";
    if (p == "always") g_config.native_policy = NativePolicy::Always;
    else if (p == "verified-only") g_config.native_policy = NativePolicy::VerifiedOnly;
    else if (p == "never") g_config.native_policy = NativePolicy::Never;
    else KLOG_W("config: %s native.policy '%s' is not always, verified-only or never; ignored", where, p.c_str());
}
// "preview": true | "all" | [names]. Present in a section, it replaces what an earlier section said.
void read_preview(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("preview")) return;
    const auto& p = sec["preview"];
    g_config.preview_all = false;
    g_config.preview.clear();
    if (p.is_boolean()) {
        g_config.preview_all = p.get<bool>();
    } else if (p.is_string() && p.get<std::string>() == "all") {
        g_config.preview_all = true;
    } else if (p.is_array()) {
        for (const auto& n : p) {
            if (n.is_string()) g_config.preview.push_back(n.get<std::string>());
            else KLOG_W("config: %s \"preview\" holds an entry that is not a capability name; ignored", where);
        }
    } else {
        KLOG_W("config: %s \"preview\" is not true, false or a list of capability names; ignored", where);
    }
}
// "developer_debugging": true | false. Present in a section, it replaces what an earlier section said.
void read_debugging(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("developer_debugging")) return;
    if (sec["developer_debugging"].is_boolean()) g_config.developer_debugging = sec["developer_debugging"].get<bool>();
    else KLOG_W("config: %s \"developer_debugging\" is not true or false; ignored", where);
}
// "boot": {"testRefuse" | "testFault": {"<mod>": "<collector>"}}: kiln.boot honours them only with policy any (labs).
void read_boot(const nlohmann::json& doc) {
    if (!doc.contains("boot") || !doc["boot"].is_object()) return;
    for (const auto& [key, into] : {std::pair{"testRefuse", &g_config.boot_test_refuse}, std::pair{"testFault", &g_config.boot_test_fault}}) {
        if (!doc["boot"].contains(key)) continue;
        const auto& t = doc["boot"][key];
        if (!t.is_object()) {
            KLOG_W("config: kiln.json boot.%s is not an object of mod id -> collector; ignored", key);
            continue;
        }
        for (const auto& [mod, collector] : t.items())
            if (collector.is_string()) (*into)[mod] = collector.get<std::string>();
            else KLOG_W("config: kiln.json boot.%s.%s is not a collector name; ignored", key, mod.c_str());
    }
}
// "tooltipProbe": true | false | "<key>" (the client session's tooltip probe; a side section replaces it).
void read_tooltip_probe(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("tooltipProbe")) return;
    const auto& p = sec["tooltipProbe"];
    if (p.is_boolean()) g_config.tooltip_probe = p.get<bool>() ? "default" : "";
    else if (p.is_string()) g_config.tooltip_probe = p.get<std::string>();
    else KLOG_W("config: %s \"tooltipProbe\" is not true, false or a key name; ignored", where);
}
// "mapLayersTrace": true | false (kiln.map's map-layer draw-pass trace; a side section replaces it).
void read_map_layers_trace(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("mapLayersTrace")) return;
    const auto& p = sec["mapLayersTrace"];
    if (p.is_boolean()) g_config.map_layers_trace = p.get<bool>();
    else KLOG_W("config: %s \"mapLayersTrace\" is not true or false; ignored", where);
}
// "tasks": {...}: the pool's global knobs (config.h TasksConfig). Present in a section, each valid key replaces the
// value before it; a wrong type or a value out of its bound gives the default and one warning naming the key and bound.
void read_tasks(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("tasks")) return;
    const auto& t = sec["tasks"];
    const TasksConfig defaults;
    if (!t.is_object()) {
        KLOG_W("config: %s \"tasks\" is not an object; the task pool keeps its defaults", where);
        g_config.tasks = defaults;
        return;
    }
    struct Knob {
        const char* key;
        uint32_t TasksConfig::*field;
        uint32_t lo, hi;
    };
    static constexpr Knob kKnobs[] = {{"workers", &TasksConfig::workers, 1, 8},
                                      {"long_running_global", &TasksConfig::long_running_global, 1, 16},
                                      {"watchdog_running_s", &TasksConfig::watchdog_running_s, 5, 600},
                                      {"watchdog_queued_s", &TasksConfig::watchdog_queued_s, 5, 600}};
    for (const Knob& k : kKnobs) {
        if (!t.contains(k.key)) continue;
        const auto& v = t[k.key];
        if (v.is_number_integer() && v.get<int64_t>() >= k.lo && v.get<int64_t>() <= k.hi) {
            g_config.tasks.*k.field = static_cast<uint32_t>(v.get<int64_t>());
        } else {
            g_config.tasks.*k.field = defaults.*k.field;
            KLOG_W("config: %s tasks.%s is not a whole number in %u..%u; the default is used", where, k.key, k.lo, k.hi);
        }
    }
}
// "new_build_backup": {...} (config.h NewBuildBackupConfig): like "tasks", key by key.
void read_new_build_backup(const nlohmann::json& sec, const char* where) {
    if (!sec.contains("new_build_backup")) return;
    const auto& b = sec["new_build_backup"];
    const NewBuildBackupConfig defaults;
    if (!b.is_object()) {
        KLOG_W("config: %s \"new_build_backup\" is not an object; the save backup keeps its defaults", where);
        g_config.new_build_backup = defaults;
        return;
    }
    if (b.contains("enabled")) {
        if (b["enabled"].is_boolean()) {
            g_config.new_build_backup.enabled = b["enabled"].get<bool>();
        } else {
            g_config.new_build_backup.enabled = defaults.enabled;
            KLOG_W("config: %s new_build_backup.enabled is not true or false; the default (true) is used", where);
        }
    }
    struct Knob {
        const char* key;
        uint32_t NewBuildBackupConfig::*field;
        uint32_t lo, hi;
    };
    static constexpr Knob kKnobs[] = {{"max_mib", &NewBuildBackupConfig::max_mib, 1, 1048576}, {"keep", &NewBuildBackupConfig::keep, 1, 50}};
    for (const Knob& k : kKnobs) {
        if (!b.contains(k.key)) continue;
        const auto& v = b[k.key];
        if (v.is_number_integer() && v.get<int64_t>() >= k.lo && v.get<int64_t>() <= k.hi) {
            g_config.new_build_backup.*k.field = static_cast<uint32_t>(v.get<int64_t>());
        } else {
            g_config.new_build_backup.*k.field = defaults.*k.field;
            KLOG_W("config: %s new_build_backup.%s is not a whole number in %u..%u; the default is used", where, k.key, k.lo, k.hi);
        }
    }
}
}  // namespace

const Config& config() { return g_config; }

const char* build_policy_name(BuildPolicy p) {
    switch (p) {
        case BuildPolicy::Any: return "any";
        case BuildPolicy::VerifiedOnly: return "verified-only";
        case BuildPolicy::Ask: return "ask";
    }
    return "ask";
}

void allow_unverified_session() {
    g_config.unverified_allowed = true;
    if (g_config.native_policy == NativePolicy::VerifiedOnly) g_config.native_policy = NativePolicy::Always;
}

bool launcher_allowed_unverified(const std::string& sha256, const std::string& launch_nonce) {
    const auto file = paths().kiln / L"unverified-start.json";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return false;
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const bool removed = std::filesystem::remove(file, ec);
    if (!removed || ec) {
        KLOG_W("start: kiln/unverified-start.json cannot be deleted (%s); ignored, the game asks", ec.message().c_str());
        return false;
    }
    const auto doc = nlohmann::json::parse(text, nullptr, false);
    const auto build = doc.is_object() && doc.contains("build") && doc["build"].is_string() ? doc["build"].get<std::string>() : "";
    const bool hex = build.size() == 64 && std::all_of(build.begin(), build.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    if (!hex || !doc.contains("created") || !doc["created"].is_number_integer()) {
        KLOG_W("start: kiln/unverified-start.json is not {\"build\": <sha256>, \"created\": <unix seconds>}; ignored");
        return false;
    }
    const auto same = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
    if (sha256.size() != build.size() || !std::equal(build.begin(), build.end(), sha256.begin(), same)) {
        KLOG_I("start: kiln/unverified-start.json is for build %.8s, not this one; ignored", build.c_str());
        return false;
    }
    const std::string nonce = doc.contains("nonce") && doc["nonce"].is_string() ? doc["nonce"].get<std::string>() : "";
    if (launch_nonce.size() != 32 || nonce != launch_nonce ||
        !std::all_of(nonce.begin(), nonce.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
        KLOG_I("start: kiln/unverified-start.json is not for this launch; ignored, the game asks");
        return false;
    }
    const long long now = static_cast<long long>(std::time(nullptr));
    const long long created = doc["created"].get<long long>();
    if (created < now - 600 || created > now + 60) {  // compared, never subtracted: any created value is safe
        KLOG_I("start: kiln/unverified-start.json was written at %lld, now is %lld (10 minutes back, 60 s ahead at most); "
               "ignored", created, now);
        return false;
    }
    KLOG_I("start: the player chose to continue on this unverified build in the launcher (kiln/unverified-start.json)");
    return true;
}

const char* native_policy_name(NativePolicy p) {
    return p == NativePolicy::Never ? "never" : p == NativePolicy::VerifiedOnly ? "verified-only" : "always";
}

void load_config() {
    const auto file = paths().kiln / L"kiln.json";
    std::ifstream in(file);
    if (!in) {
        KLOG_I("config: no kiln.json, defaults (policy ask)");
        return;
    }
    try {
        const auto doc = nlohmann::json::parse(in, nullptr, true, true);
        g_doc = doc;
        read_policy(doc, "kiln.json", false);
        g_config.clr = doc.value("clr", true);
        g_config.plugins = doc.value("plugins", true);
        g_config.log_level = parse_level(doc.value("log_level", "info"));
        log::set_level(g_config.log_level);
        read_native(doc, "kiln.json");
        read_preview(doc, "kiln.json");
        read_boot(doc);
        read_tasks(doc, "kiln.json");
        read_new_build_backup(doc, "kiln.json");
        read_tooltip_probe(doc, "kiln.json");
        read_map_layers_trace(doc, "kiln.json");
        read_debugging(doc, "kiln.json");
        KLOG_I("config: policy=%s clr=%d plugins=%d native.policy=%s", build_policy_name(g_config.policy),
               g_config.clr, g_config.plugins, native_policy_name(g_config.native_policy));
    } catch (const std::exception& e) {
        KLOG_E("config: kiln.json unreadable (%s); using defaults", e.what());
    }
}

void apply_side(uint32_t side) {
    const char* name = side == KILN_SIDE_CLIENT ? "client" : "server";
    if (!g_doc.is_object() || !g_doc.contains(name) || !g_doc[name].is_object()) return;
    try {
        const auto& sec = g_doc[name];
        // Apply the gate override even if another side option has the wrong type. In particular, preview:false
        // must not inherit a top-level preview:true because e.g. clr could not be read.
        read_preview(sec, name);
        read_debugging(sec, name);
        read_tooltip_probe(sec, name);
        read_map_layers_trace(sec, name);
        read_policy(sec, name, true);
        g_config.clr = sec.value("clr", g_config.clr);
        g_config.plugins = sec.value("plugins", g_config.plugins);
        if (sec.contains("log_level")) {
            g_config.log_level = parse_level(sec.value("log_level", "info"));
            log::set_level(g_config.log_level);
        }
        read_native(sec, name);
        read_tasks(sec, name);
        read_new_build_backup(sec, name);
        KLOG_I("config: \"%s\" section: policy=%s clr=%d plugins=%d native.policy=%s", name,
               build_policy_name(g_config.policy), g_config.clr, g_config.plugins,
               native_policy_name(g_config.native_policy));
    } catch (const std::exception& e) {
        KLOG_E("config: kiln.json \"%s\" section partly unreadable (%s); readable values stay", name, e.what());
    }
}

void set_build_pack(const std::filesystem::path& dir) { g_build_pack = dir; }

std::filesystem::path build_record_file(uint32_t side, const std::string& sha256) {
    const auto rel = std::filesystem::path(L"builds") / to_wide(side == KILN_SIDE_CLIENT ? "client" : "server") /
                     to_wide(sha256 + ".json");
    return g_build_pack.empty() ? paths().sigdb / rel : g_build_pack / L"sigdb" / rel;
}

bool build_verified(uint32_t side, const std::string& sha256, std::string* note) {
    const auto file = build_record_file(side, sha256);
    std::ifstream in(file);
    if (!in) {
        if (note) *note = "no build record";
        return false;
    }
    try {
        const auto doc = nlohmann::json::parse(in, nullptr, true, true);
        if (doc.value("sha256", "") != sha256) {
            if (note) *note = "build record sha256 mismatch";
            return false;
        }
        if (doc.contains("side") && doc.value("side", "") != (side == KILN_SIDE_CLIENT ? "client" : "server")) {
            if (note) *note = "build record is for the other side";
            return false;
        }
        const bool ok = doc.value("verified", false);
        if (note) *note = ok ? doc.value("note", "verified") : "build record not verified";
        return ok;
    } catch (const std::exception& e) {
        if (note) *note = std::string("build record unreadable: ") + e.what();
        return false;
    }
}

std::vector<BuildHold> build_holds(uint32_t side, const std::string& sha256) {
    static constexpr const char* kNoReason = "Kiln keeps it off on this game build (its build record gives no reason)";
    std::vector<BuildHold> out;
    const char* side_text = side == KILN_SIDE_CLIENT ? "client" : "server";
    const auto file = build_record_file(side, sha256);
    std::ifstream in(file);
    if (!in) return out;
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(in, nullptr, true, true);
    } catch (const std::exception& e) {
        KLOG_W("build record %s is unreadable (%s): its holds are not applied", sha256.c_str(), e.what());
        return out;
    }
    if (!doc.is_object() || !doc.contains("holds")) return out;
    const auto text_of = [](const nlohmann::json& o, const char* key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    if (text_of(doc, "sha256") != sha256) {
        KLOG_W("build record %s names another exe (sha256 %s): its holds are not applied", sha256.c_str(),
               text_of(doc, "sha256").c_str());
        return out;
    }
    if (doc.contains("side") && text_of(doc, "side") != side_text) {
        KLOG_W("build record %s is for the other side: its holds are not applied", sha256.c_str());
        return out;
    }
    const auto& holds = doc["holds"];
    if (!holds.is_array()) {
        KLOG_W("build record %s: \"holds\" is not a list; no feature is held", sha256.c_str());
        return out;
    }
    const char* const sha = sha256.c_str();
    const auto add = [&](size_t i, std::string name, std::string reason, bool capability) {
        for (const BuildHold& o : out)
            if (o.name == name) {
                KLOG_W("build record %s: holds[%zu] holds %s again; its first entry stays", sha, i, name.c_str());
                return;
            }
        out.push_back({std::move(name), std::move(reason), capability});
    };
    for (size_t i = 0; i < holds.size(); ++i) {
        const auto& h = holds[i];
        if (h.is_string() && !h.get<std::string>().empty()) {
            KLOG_W("build record %s: holds[%zu] is a bare name, not {\"feature\", \"reason\"}; feature %s is held all "
                   "the same", sha, i, h.get<std::string>().c_str());
            add(i, h.get<std::string>(), kNoReason, false);
            continue;
        }
        const std::string feature = h.is_object() ? text_of(h, "feature") : std::string();
        const std::string capability = h.is_object() ? text_of(h, "capability") : std::string();
        if (feature.empty() && capability.empty()) {
            KLOG_W("build record %s: holds[%zu] names no feature or capability; skipped", sha, i);
            continue;
        }
        std::string reason = text_of(h, "reason");
        if (reason.find_first_not_of(" \t\r\n") == std::string::npos) {
            KLOG_W("build record %s: holds[%zu] (%s) gives no reason; held with a default one", sha, i,
                   (feature.empty() ? capability : feature).c_str());
            reason = kNoReason;
        }
        if (!feature.empty() && !capability.empty())
            KLOG_W("build record %s: holds[%zu] names a feature and a capability; both are held", sha, i);
        if (!feature.empty()) add(i, feature, reason, false);
        if (!capability.empty()) add(i, capability, reason, true);
    }
    return out;
}

std::vector<BuildQualification> build_qualifications(uint32_t side, const std::string& sha256) {
    std::vector<BuildQualification> out;
    const char* side_text = side == KILN_SIDE_CLIENT ? "client" : "server";
    const auto file = build_record_file(side, sha256);
    std::ifstream in(file);
    if (!in) return out;
    // JSON keeps the last of a key given twice: a name "qualified" gives twice is ambiguous and qualifies nothing, and a
    // record that gives "qualified" itself twice qualifies nothing (the safe side). Its keys sit at depth 2.
    std::string top;
    std::set<std::string> seen, twice;
    int sections = 0;
    const nlohmann::json::parser_callback_t keys = [&](int depth, nlohmann::json::parse_event_t event, nlohmann::json& k) {
        if (event != nlohmann::json::parse_event_t::key || !k.is_string()) return true;
        if (depth == 1) {
            top = k.get<std::string>();
            sections += top == "qualified";
        } else if (depth == 2 && top == "qualified" && !seen.insert(k.get<std::string>()).second) {
            twice.insert(k.get<std::string>());
        }
        return true;
    };
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(in, keys, true, true);
    } catch (const std::exception& e) {
        KLOG_W("build record %s is unreadable (%s): nothing is qualified on it", sha256.c_str(), e.what());
        return out;
    }
    if (!doc.is_object() || !doc.contains("qualified")) return out;
    const auto sha_it = doc.find("sha256");
    const std::string named = sha_it != doc.end() && sha_it->is_string() ? sha_it->get<std::string>() : std::string();
    if (named != sha256) {
        KLOG_W("build record %s names another exe (sha256 %s): nothing is qualified on it", sha256.c_str(), named.c_str());
        return out;
    }
    const auto side_it = doc.find("side");
    if (side_it != doc.end() && !(side_it->is_string() && side_it->get<std::string>() == side_text)) {
        KLOG_W("build record %s is for the other side: nothing is qualified on it", sha256.c_str());
        return out;
    }
    const auto& all = doc["qualified"];
    if (!all.is_object()) {
        KLOG_W("build record %s: \"qualified\" is not an object; nothing is qualified on it", sha256.c_str());
        return out;
    }
    if (sections > 1) {
        KLOG_W("build record %s gives \"qualified\" twice: nothing is qualified on it", sha256.c_str());
        return out;
    }
    // a name: kiln.caps' name rule without '/' (the query qualified/<name>/<value> splits at the first '/')
    const auto name_ok = [](const std::string& s) {
        return !s.empty() && s.size() <= 96 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
                   return std::isalnum(c) || c == '.' || c == '_' || c == '-';
               });
    };
    const auto value_ok = [](const nlohmann::json& v) {
        if (!v.is_string()) return false;
        const auto& s = v.get_ref<const std::string&>();
        return !s.empty() && s.size() <= 256 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
                   return std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ':' || c == '/';
               });
    };
    for (const auto& [name, e] : all.items()) {
        const char* why = nullptr;
        BuildQualification q;
        q.name = name;
        if (!name_ok(name)) {
            why = "is no qualification name (1 to 96 bytes of A-Z a-z 0-9 . _ -)";
        } else if (twice.count(name)) {
            why = "is given twice";
        } else if (!e.is_object()) {
            why = "is not an object";
        } else {
            const auto lv = e.find("level");
            q.level = lv != e.end() && lv->is_string() ? lv->get<std::string>() : std::string();
            if (q.level != "static" && q.level != "lab" && q.level != "seen") why = "has no level static, lab or seen";
            const auto w = e.find("with");
            if (!why && w != e.end()) {
                if (!w->is_array() || !std::all_of(w->begin(), w->end(), value_ok))
                    why = "has a \"with\" that is not a list of values (1 to 256 bytes of A-Z a-z 0-9 . _ - : /)";
                else
                    for (const auto& v : *w) q.with.push_back(v.get<std::string>());
            }
        }
        if (why) {
            KLOG_W("build record %s: qualified \"%s\" %s; it qualifies nothing", sha256.c_str(), name.c_str(), why);
            continue;
        }
        out.push_back(std::move(q));
    }
    return out;
}

}  // namespace kiln
