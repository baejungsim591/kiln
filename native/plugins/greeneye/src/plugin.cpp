// SPDX-License-Identifier: MIT
// gate: binder hosted (kiln-greeneye: Greeneye mods as Gate sub-owners greeneye:<id>; their hook-site jumps as raw entries; their own code best effort, D13)
// kiln-greeneye.dll: a Kiln plugin (<game>/kiln/plugins/) that loads unmodified Greeneye Loader mods (GreeneyeHost
// API 2, Greeneye Loader 1.2.2) without Greeneye's own dbgcore.dll. In on_ready, after every service is up and before
// the game's entry point (the moment Greeneye Loader starts its mods):
//   1. step aside when Greeneye's own loader runs in this process (it holds its per-process claim), otherwise take
//      that claim, so a copy of the loader that arrives later stays idle, as two copies of Greeneye Loader do;
//   2. find the mods: the active profile's "greeneye" entries, then <game>/greeneye/<id>/ (compat.h's profile rule);
//   3. decide each mod as Greeneye Loader does (mod.json "enabled", "side", "api"), load its DLL and call
//      GreeneyeModStart with a GreeneyeHost whose hooks, leases and reloads are the ported hook owner (hot.cpp);
//   4. write <state>/greeneye.json.
// Docs: docs/kiln/engines/greeneye.md.
#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#include "../../compat/compat.h"
#include "../../compat/gate_owner.h"
#include "kiln_hook.hpp"
#include "bridge.h"
#include "chain_place.h"
#include "greeneye_internal.h"
#include "greeneye_json.h"
#include "own_off_greeneye.h"

namespace kgreeneye {
namespace {

namespace fs = std::filesystem;
using kcompat::path_utf8;
using kcompat::to_utf8;
using kcompat::to_wide;

kcompat::Host H{nullptr, 0, "greeneye"};
uint32_t g_side = KILN_SIDE_SERVER;
std::mutex g_file_mu;
FILE* g_file = nullptr;  // logs/greeneye-loader.log: the loader.log Greeneye's mod authors ask for, in Kiln's logs
std::mutex g_mod_ids_mu;
std::vector<std::string> g_mod_ids;  // ModLog index -> id
std::string g_stepped_aside;
bool g_hot = false;

// G5b: each Greeneye mod's Gate sub-owner "greeneye:<id>" (kiln.gate bind_foreign under kiln-greeneye's owner), and the hook
// sites' jumps the hook owner wrote for it as its raw entries (KEEP: code is behaviour, D7; the hook map still shows the
// detours). The mods' own code beyond the host API is best effort (code_state, the hook map, drift), as before the Gate.
// The sub-owner lives as long as the plugin: the jumps it records are shared by every generation of the mod and stay for
// the life of the process. What a generation registers with Kiln through kiln_greeneye_bridge is under that generation's
// own owner instead (generation_owner, bugs-1206), revoked when the generation stops.
std::mutex g_gate_mu;
std::map<std::string, KilnOwner> g_gate_owners;
KilnOwner gate_owner_of(const std::string& id) {
    std::lock_guard lock(g_gate_mu);
    auto it = g_gate_owners.find(id);
    if (it == g_gate_owners.end()) it = g_gate_owners.emplace(id, kcompat::gate::sub_owner(H.api, H.owner, "greeneye", id)).first;
    return it->second;
}
void note_jump(const std::string& id, uintptr_t at, const uint8_t* before, const uint8_t* after, size_t n) {
    static const KilnHooksApi* hooks = kcompat::gate::hooks_with_note(H.api);
    if (const KilnOwner o = hooks ? gate_owner_of(id) : 0)
        kcompat::gate::note_write(hooks, o, at, before, after, n, KILN_GATE_REMOVAL_KEEP, "greeneye hook site");
}

// greeneye-chain: a hook at a function's start is a raw link of the mod's Gate sub-owner in kiln.hooks' chain (chain_place.h; the
// hook owner's side is hot.cpp ChainHook). The loader's own safe point (mod id "") is kiln-greeneye's own.
const KilnHooksApi* g_chain_hooks = nullptr;
KilnResult chain_place(const std::string& id, uintptr_t target, void* fn, void** original, KilnHandle* link, const char** why) {
    KilnOwner owner = id.empty() ? 0 : gate_owner_of(id);
    return PlaceLink(g_chain_hooks, owner ? owner : H.owner, id, target, fn, original, link, why);
}
void chain_revoke(KilnHandle link) { g_chain_hooks->revoke(link); }
const hot::ChainFns g_chain_fns{&chain_place, &chain_revoke};

// bugs-1206 (owner go 12-06): a generation's own Kiln owner (kiln_greeneye_bridge, bridge.h). A plain core owner with the
// sub-owner's name "greeneye:<id>": kiln.gate takes it as that hosted package by its name (generation 0, the same mod for
// its rows and reports), and logs and saved data see the same id. Not the sub-owner itself: bind_foreign gives one owner per
// package while it lives, and the next generation starts (and asks) while the one it replaces still runs.
KilnOwner generation_owner(const std::string& id) { return kcompat::gate::plain_owner(H.api, "greeneye", id); }

bridge::IdleRevokes g_idle_revokes;  // greeneye-run-idle: revokes a live world held back, tried again in the main menu
void retry_idle() { g_idle_revokes.retry(H.owner); }  // hot.cpp RetireDue: every safe point, after the retirements

// A stopped generation's owner (hot.cpp RetireDue): the hooks and patches it installed through kiln.hooks now, the owner
// with everything else it registered on Kiln's tick where Kiln runs mods (bridge.h release: the server world's tick thread,
// or on a client without a server world the client world's step; at once while on_ready runs or in the main
// menu (KilnApi.run_idle)).
// `successor` (a hot reload's swap: the mod's active generation) gets its own owner first, if it has none yet: a live
// owner named greeneye:<id> is how kiln.gate tells a reload from an unload (gate_core.cpp live_owner_of), so the values
// the mod wrote once stay with the generation that took over, even one that never calls the bridge (as for a Kiln mod's
// reload). A failed start names none: its values go back unless the mod's running generation has an owner.
const char* revoke_generation(KilnOwner owner, const void* successor, bool direct) {
    static const KilnHooksApi* const hooks = [] {
        if (!H.api || !H.api->service) return static_cast<const KilnHooksApi*>(nullptr);
        const auto* h = static_cast<const KilnHooksApi*>(H.api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 1));
        return h && h->header.size >= offsetof(KilnHooksApi, revoke_owner) + sizeof(h->revoke_owner) ? h : nullptr;
    }();
    if (successor) {
        KilnOwner next = 0;
        hot::OwnerOfToken(successor, &next, &generation_owner);
    }
    switch (bridge::release(H.api, hooks, H.owner, owner, direct, &g_idle_revokes)) {
        case bridge::Revoked::now: return "its Kiln owner was revoked (what it registered with Kiln is released)";
        case bridge::Revoked::at_tick:
            return "its kiln.hooks hooks were removed; its Kiln owner is revoked at Kiln's next tick (the server world's; on a "
                   "client without one, the client world's next step, or the next UI frame in the main menu), and what else it "
                   "registered with Kiln is released then";
        case bridge::Revoked::kept:
            return "its kiln.hooks hooks were removed; its Kiln owner could not be handed to Kiln's tick and stays";
        case bridge::Revoked::none: break;
    }
    return "its Kiln owner stays (no Kiln API)";
}
fs::path g_state;

struct Entry {
    std::string id, manifest_id, name, version, side, origin, status, reason;
    int api = 1;
    fs::path dir, dll;
};
std::vector<Entry> g_entries;

void file_line(const std::string& text) {
    std::lock_guard lock(g_file_mu);
    if (!g_file) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_file, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text.c_str());
    std::fflush(g_file);
}

// mod.json: greeneye_json.h (FindKey, JsonString, JsonBool, JsonInt, the reader Greeneye Loader uses).

// Greeneye Loader's own claim: "Local\Greeneye-Loader-<pid>" (greeneye.h ClaimProcess). Held for the process life.
bool claim_loader(bool* already) {
    wchar_t name[96];
    swprintf_s(name, L"Local\\Greeneye-Loader-%lu", GetCurrentProcessId());
    HANDLE claim = CreateMutexW(nullptr, FALSE, name);
    *already = false;
    if (!claim) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(claim);
        *already = true;
        return false;
    }
    return true;
}

// Greeneye Loader files in the game folder that did not start (under Wine its proxy names are not loaded): worth a
// line, so the player knows Kiln runs the mods instead.
void note_idle_loaders(const fs::path& game) {
    for (const wchar_t* n : {L"dbgcore.dll", L"umpdc.dll", L"cfgmgr32.dll"}) {
        const fs::path f = game / n;
        if (!kcompat::exists(f) || !kcompat::file_contains(f, "Greeneye")) continue;
        if (kcompat::module_in_dir(n, game))
            Log("%s is Greeneye Loader and is loaded, but did not claim this process: kiln-greeneye loads the mods",
                path_utf8(f).c_str());
        else
            Log("%s is Greeneye Loader; it did not start in this process (as under Wine): kiln-greeneye loads the mods",
                path_utf8(f).c_str());
    }
}

std::wstring with_slash(fs::path p) {
    std::wstring w = p.make_preferred().wstring();
    if (w.empty() || w.back() != L'\\') w += L'\\';
    return w;
}

// Reads one mod folder into an entry (status "candidate", or "disabled"/"skipped"/"rejected" with a reason).
Entry read_mod(const fs::path& dir, const std::string& profile_id, bool profile_enabled, const std::string& origin) {
    Entry e;
    e.dir = dir;
    e.origin = origin;
    std::string json;
    const std::string folder = to_utf8(dir.filename().wstring());
    if (!kcompat::read_file(dir / L"mod.json", &json)) {
        e.id = profile_id.empty() ? folder : profile_id;
        e.name = e.id;
        e.status = "rejected";
        e.reason = "no mod.json in " + path_utf8(dir);
        return e;
    }
    const std::string manifest_id = JsonString(json, "id", folder);
    e.manifest_id = manifest_id;
    e.id = profile_id.empty() ? manifest_id : profile_id;
    e.name = JsonString(json, "name", e.id);
    e.version = JsonString(json, "version", "?");
    e.side = JsonString(json, "side", "client");
    e.api = JsonInt(json, "api", 1);
    e.dll = dir / to_wide(JsonString(json, "dll", manifest_id + ".dll"));
    kcompat::CheckedDll checked;
    const char* side_name = g_side == KILN_SIDE_SERVER ? "server" : "client";
    if (!profile_enabled) {
        e.status = "disabled";
        e.reason = "switched off in the profile";
    } else if (!JsonBool(json, "enabled", true)) {
        e.status = "disabled";
        e.reason = "disabled in mod.json";
    } else if (e.side != "both" && e.side != side_name) {
        e.status = "skipped";
        e.reason = e.side + " only";
    } else if (e.api > static_cast<int>(kGreeneyeApiVersion)) {
        e.status = "rejected";
        e.reason = "needs a newer Greeneye Loader (API " + std::to_string(e.api) + ", this is " +
                   std::to_string(kGreeneyeApiVersion) + ")";
    } else if (!kcompat::exists(e.dll)) {
        e.status = "rejected";
        e.reason = "its DLL is missing (" + path_utf8(e.dll) + ")";
    } else if (!checked.open(dir, e.dll, "GreeneyeModStart")) {
        // Greeneye Loader would load the DLL and then find no entry; Kiln checks the file first and never runs it.
        e.status = "rejected";
        e.reason = checked.error.find("GreeneyeModStart") != std::string::npos
                       ? "no GreeneyeModStart in " + path_utf8(e.dll)
                       : "DLL must stay inside the mod folder without symlinks: " + checked.error;
    } else {
        e.status = "candidate";
    }
    return e;
}

// While Greeneye Loader runs: a folder in greeneye\ that is not Kiln's copy but holds this profile mod (the same manifest
// id in its mod.json; the folder name does not matter to Greeneye Loader) is a copy the player put there, and Greeneye
// Loader runs it. The launcher leaves such a folder alone (engine_mods::place, "own"), so "not-loaded, activate the
// profile again" would be wrong for it. A folder named like the entry that holds another mod blocks Kiln's copy: say so.
void player_copy(const fs::path& folder, const Entry& e, kcompat::AsideReport* rep) {
    if (!kcompat::exists(folder)) return;
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (const auto& d : fs::directory_iterator(folder, ec))
        if (d.is_directory(ec) && d.path().filename().wstring()[0] != L'.') dirs.push_back(d.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& d : dirs) {
        std::string kind, marker_id, json;
        if (kcompat::read_library_marker(d, &kind, &marker_id) && kind == "greeneye") continue;  // Kiln's copy of an entry
        // a linked folder is refused before anything in it is read
        if (!kcompat::contained_path(folder, d) || !kcompat::read_file(d / L"mod.json", &json)) continue;
        const std::string name = to_utf8(d.filename().wstring());
        const std::string id = JsonString(json, "id", name), version = JsonString(json, "version", "?");
        if (kcompat::lower(id) == kcompat::lower(e.manifest_id) && !JsonBool(json, "enabled", true)) {
            rep->reason = "Greeneye's own loader runs this start and reads only <game>\\greeneye, where greeneye\\" + name +
                          " (a copy that is not Kiln's) is switched off in its mod.json";
            return;
        }
        if (kcompat::lower(id) == kcompat::lower(e.manifest_id)) {
            rep->state = kcompat::Aside::OwnLoader;
            rep->copy = d;
            rep->reason = "runs under Greeneye's own loader from greeneye\\" + name + ", a copy that is not Kiln's (put there by " +
                          "hand), version " + version + (version == e.version ? "" : " (the profile has " + e.version + ")") +
                          "; the profile's Library copy is not used while that folder is there";
            return;
        }
        if (kcompat::lower(name) == kcompat::lower(e.id))
            rep->reason = "Greeneye's own loader runs this start and reads only <game>\\greeneye, and greeneye\\" + name +
                          " is a folder that is not Kiln's holding another mod (" + id + "), so Kiln cannot copy this one " +
                          "there: rename or remove that folder, then activate the profile again in the Kiln launcher";
    }
}

void write_status() {
    using json = nlohmann::json;
    json mods = json::array();
    std::map<std::string, hot::ModState> live;
    for (auto& st : hot::Describe()) live[st.id] = st;
    for (const auto& e : g_entries) {
        json j = {{"id", e.id},          {"name", e.name},     {"version", e.version}, {"side", e.side},
                  {"api", e.api},        {"origin", e.origin}, {"status", e.status},   {"reason", e.reason},
                  {"folder", path_utf8(e.dir)}};
        if (!e.dll.empty()) j["dll"] = path_utf8(e.dll);
        if (auto it = live.find(e.id); it != live.end()) {
            j["generation"] = it->second.generation;
            j["generations"] = it->second.generations;
            j["hooks"] = it->second.hooks;
            j["chained"] = it->second.chained;  // of them, the links in Kiln's hook chain
            j["hotReloadApi"] = it->second.hotApi;
        }
        mods.push_back(std::move(j));
    }
    // The engine's word for the launcher's Engines page, the in-game Mods page and the support report (EngineStatus.tsx
    // headline, ModCatalog.Headline, report::engine_headline): without it they showed nothing or "?".
    size_t started = 0, failed = 0;
    for (const auto& e : g_entries) {
        started += e.status == "started";
        failed += e.status == "failed" || e.status == "rejected";
    }
    const char* status = !g_stepped_aside.empty() ? "stepped aside" : started ? "running" : failed ? "failed" : "idle";
    json doc = {{"format", 1},
                {"plugin", kPluginId},
                {"version", kPluginVersion},
                {"greeneyeApi", kGreeneyeApiVersion},
                {"greeneyeLoader", kUpstreamVersion},
                {"side", g_side == KILN_SIDE_SERVER ? "server" : "client"},
                {"status", status},
                {"pid", static_cast<uint64_t>(GetCurrentProcessId())},  // the start it is of: boot.json's pid
                {"started", started},
                {"failed", failed},
                {"steppedAside", !g_stepped_aside.empty()},
                {"steppedAsideReason", g_stepped_aside},
                {"hotReload", g_hot},
                {"updatedUnixMs", kcompat::unix_ms()},
                {"mods", mods}};
    const auto file = g_state / L"greeneye.json";
    if (!kcompat::write_file_atomic(file, doc.dump(2) + "\n")) Log("cannot write %s", path_utf8(file).c_str());
}

void KILN_CALL on_client_pre(const KilnTickInfo*, void*) { hot::PollFromKiln(); }

// Kiln's verified view of the exe file's code (kiln.hooks read_original, since 0.2.0-dev.29.19): find's code when the
// plugin cannot read the exe itself (kiln#157).
const KilnHooksApi* g_hooks = nullptr;
bool kiln_code(uintptr_t at, void* out, size_t n) { return g_hooks->read_original(at, out, n) == KILN_OK; }

bool (*kiln_code_reader())(uintptr_t, void*, size_t) {
    const KilnHooksApi* h = kiln::hooks_v2(H.api);
    if (!h || h->header.size < offsetof(KilnHooksApi, read_original) + sizeof(void*) || !h->read_original) return nullptr;
    g_hooks = h;
    return &kiln_code;
}

void KILN_CALL on_ready(void*) {
    const fs::path game = H.path(KILN_PATH_GAME);
    const fs::path folder = game / L"greeneye";
    g_state = H.state_dir();
    {
        std::error_code ec;
        fs::create_directories(H.path(KILN_PATH_LOGS), ec);
    }

    // 1. one loader per process
    bool already = false;
    if (!claim_loader(&already)) {
        g_stepped_aside = already ? "Greeneye Loader runs in this process (it holds its claim) and starts the Greeneye mods"
                                  : "could not take Greeneye Loader's per-process claim";
        Log("kiln-greeneye steps aside: %s", g_stepped_aside.c_str());
        // The profile's Greeneye mods live in Kiln's Library, which Greeneye Loader never reads: say for each whether
        // it runs there (Kiln copied it into greeneye/<id>/) or not at all.
        const kcompat::EnginePlan plan = kcompat::plan_engine(H, "greeneye");
        std::set<std::string> seen;
        for (const auto& r : plan.listed) {
            Entry e = read_mod(r.path, r.id, r.enabled, "profile");
            if (!seen.insert(kcompat::lower(e.id)).second) continue;
            if (e.status == "candidate") {
                auto rep = kcompat::aside_report(r.id, r.path, r.enabled, "greeneye", folder, "Greeneye", "greeneye");
                if (rep.state == kcompat::Aside::NotLoaded) player_copy(folder, e, &rep);
                e.status = kcompat::aside_word(rep.state);
                e.reason = rep.reason;
                if (!rep.copy.empty() && rep.copy != e.dir) {
                    if (!e.dll.empty()) e.dll = rep.copy / e.dll.lexically_relative(e.dir);
                    e.dir = rep.copy;
                }
                kcompat::log_aside(H, e.id, rep);
            } else if (!r.enabled && e.status == "disabled") {
                // Off in the profile: Greeneye Loader still runs the player's own folder of it in greeneye\ (or Kiln's
                // copy left there) while that folder's mod.json lets it (0.2.0-dev.31.12, own_off_greeneye.h).
                const auto rep = kcompat::aside_off(
                    greeneye_own_loader(game, g_side == KILN_SIDE_SERVER, static_cast<int>(kGreeneyeApiVersion)), r.id,
                    {kcompat::lower(e.manifest_id)});
                e.status = kcompat::aside_word(rep.state);
                e.reason = rep.reason;
                if (!rep.copy.empty()) {
                    if (!e.dll.empty()) e.dll = rep.copy / e.dll.lexically_relative(e.dir);
                    e.dir = rep.copy;
                }
                if (rep.reason != "switched off in the profile") kcompat::log_aside(H, e.id, rep, true);
            }
            g_entries.push_back(std::move(e));
        }
        write_status();
        return;
    }
    note_idle_loaders(game);

    // 2. find
    const kcompat::EnginePlan plan = kcompat::plan_engine(H, "greeneye");
    std::set<std::string> seen;
    for (const auto& r : plan.listed) {
        Entry e = read_mod(r.path, r.id, r.enabled, "profile");
        if (!seen.insert(kcompat::lower(e.id)).second) continue;
        g_entries.push_back(std::move(e));
    }
    if (plan.read_folder && kcompat::exists(folder)) {
        std::vector<fs::path> dirs;
        std::error_code ec;
        for (const auto& d : fs::directory_iterator(folder, ec))
            if (d.is_directory(ec) && d.path().filename().wstring()[0] != L'.' &&
                kcompat::contained_path(folder, d.path())) dirs.push_back(d.path());
        std::sort(dirs.begin(), dirs.end());  // Greeneye Loader takes FindFirstFile order: by name on NTFS
        const auto ids = kcompat::listed_ids(plan);
        for (const auto& d : dirs) {
            if (!kcompat::exists(d / L"mod.json")) continue;
            // Kiln's copy of a profile entry (for Greeneye Loader's own use): the profile entry is that mod.
            if (const auto id = kcompat::library_copy_of(d, "greeneye", ids); !id.empty()) {
                Log("%s: Kiln's copy of profile mod %s; the profile entry is used", path_utf8(d).c_str(), id.c_str());
                continue;
            }
            Entry e = read_mod(d, {}, true, "folder");
            if (!seen.insert(kcompat::lower(e.id)).second) {
                Log("%s: also in the profile, the profile's copy is used (%s skipped)", e.id.c_str(), path_utf8(d).c_str());
                continue;
            }
            g_entries.push_back(std::move(e));
        }
    }

    if (g_entries.empty()) {
        Log("kiln-greeneye %s: no Greeneye mods (%s)", kPluginVersion, plan.note.c_str());
        write_status();
        return;
    }

    // 3. start
    {
        std::lock_guard lock(g_file_mu);
        g_file = _wfsopen((H.path(KILN_PATH_LOGS) / L"greeneye-loader.log").c_str(), L"w", _SH_DENYWR);
    }
    g_hot = kcompat::exists(folder / L"hotreload.enable");
    Log("kiln-greeneye %s (GreeneyeHost API %u, as Greeneye Loader %s) on %s: %s; %zu mod(s)%s", kPluginVersion,
        kGreeneyeApiVersion, kUpstreamVersion, g_side == KILN_SIDE_SERVER ? "the server" : "the client",
        plan.note.c_str(), g_entries.size(), g_hot ? "; hot reload on (greeneye\\hotreload.enable)" : "");
    hot::Init(g_side == KILN_SIDE_SERVER ? kGreeneyeServer : kGreeneyeClient, with_slash(game), g_hot, kiln_code_reader(),
              KILN_HOOKS_CODE_RANGE_MAX);
    hot::SetNote(&note_jump);  // G5b
    g_chain_hooks = kiln::hooks_v2(H.api);  // greeneye-chain
    if (g_chain_hooks && g_chain_hooks->raw_detour && g_chain_hooks->revoke) hot::SetChain(&g_chain_fns);
    hot::SetRevoke(&revoke_generation);  // bugs-1206
    hot::SetRetry(&retry_idle);  // greeneye-run-idle
    size_t started = 0;
    for (auto& e : g_entries) {
        if (e.status != "candidate") {
            Log("%s %s: %s", e.name.c_str(), e.version.c_str(), e.reason.c_str());
            continue;
        }
        hot::ModInfo m;
        m.id = e.id;
        m.name = e.name;
        m.version = e.version;
        m.dir = with_slash(e.dir);
        m.dll = e.dll.wstring();
        {
            std::lock_guard lock(g_mod_ids_mu);
            m.index = g_mod_ids.size();
            g_mod_ids.push_back(e.id);
        }
        bool ok = false;
        const std::string line = hot::StartMod(m, &ok);
        e.status = ok ? "started" : "failed";
        if (!ok) e.reason = line;
        started += ok;
        Log("%s %s (%s): %s", e.name.c_str(), e.version.c_str(), e.origin.c_str(), line.c_str());
    }
    hot::InstallSafePoint();
    hot::StartWatcher();
    if (g_hot && g_side == KILN_SIDE_CLIENT) {
        KilnHandle h = 0;
        if (H.api->subscribe_world_tick(H.owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &h) == KILN_OK)
            Log("hot reload: also a safe point at each client-world step");
    }
    Log("kiln-greeneye: %zu of %zu Greeneye mod(s) started", started, g_entries.size());
    write_status();
}

void KILN_CALL on_unload(void*) {
    hot::Stop();
    write_status();
    std::lock_guard lock(g_file_mu);
    if (g_file) std::fclose(g_file), g_file = nullptr;
}

}  // namespace

void Log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const std::string s = kcompat::vformat(fmt, ap);
    va_end(ap);
    H.log(KILN_LOG_INFO, s);
    file_line(s);
}

void ModLog(size_t index, const char* line) {
    std::string id;
    {
        std::lock_guard lock(g_mod_ids_mu);
        id = index < g_mod_ids.size() ? g_mod_ids[index] : std::string("?");
    }
    H.mod_log(KILN_LOG_INFO, id, line);
    file_line("  " + id + ": " + line);
}

std::string Narrow(const std::wstring& w) { return to_utf8(w); }
std::wstring Wide(const std::string& s) { return to_wide(s); }

}  // namespace kgreeneye

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    using namespace kgreeneye;
    if (!api || api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, session) + sizeof(void*))
        return KILN_ERR_UNAVAILABLE;
    if (!kcompat::pin_module(reinterpret_cast<const void*>(&kiln_plugin_main))) return KILN_ERR_UNAVAILABLE;
    H.api = api;
    H.owner = owner;
    g_side = api->side();
    info->id = kcompat::kstr(kPluginId);
    info->version = kcompat::kstr(kPluginVersion);
    if (info->size >= offsetof(KilnPluginInfo, on_ready) + sizeof(void*)) info->on_ready = &on_ready;
    info->on_unload = &on_unload;
    return KILN_OK;
}

// Kiln's way in for Greeneye mods (0.2.0-dev.32.17; kiln_greeneye.h, docs/kiln/engines/greeneye.md): a mod hands its own
// GreeneyeHost token and gets the Kiln API and its generation's own owner greeneye:<id> (bugs-1206: revoked when that
// generation stops; a stopped generation's token is refused with KILN_ERR_REVOKED). Unknown tokens are refused. The Gate
// sub-owner is no longer bound here (note_jump binds it for the hook sites): a live owner of the mod's name makes kiln.gate
// keep a stopped generation's rows as the same mod's, so a start that failed after asking would keep its Kiln writes. Any
// thread: the token table's lock only.
extern "C" __declspec(dllexport) KilnResult KILN_CALL kiln_greeneye_bridge(const void* token, KilnGreeneyeBridge* out) {
    using namespace kgreeneye;
    return bridge::answer(token, out, H.api, &hot::ModOfToken, [](const void* t, const std::string&, KilnOwner* o) {
        return hot::OwnerOfToken(t, o, &generation_owner);
    });
}

// Conformance hooks for native/plugins/compat/tests (the host calls them through GetProcAddress): Greeneye's find and
// read as a mod sees them.
extern "C" __declspec(dllexport) uint8_t* kiln_greeneye_test_find(const char* pattern) { return hot::FindForTest(pattern); }
extern "C" __declspec(dllexport) void kiln_greeneye_test_read(const void* p, void* out, size_t n) { hot::ReadForTest(p, out, n); }
