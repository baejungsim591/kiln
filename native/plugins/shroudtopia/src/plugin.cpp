// SPDX-License-Identifier: MIT
// gate: binder hosted (kiln-shroudtopia: loads Shroudtopia mods; their ModContext writes are raw entries of shroudtopia:<mod>, their own code best effort)
// kiln-shroudtopia.dll: a Kiln plugin (<game>/kiln/plugins/) that loads unmodified Shroudtopia mods (Shroudtopia 0.1.1
// and its 1.0 compatibility release; C++ mods exporting CreateModInstance) without Shroudtopia's winmm.dll. It runs
// them the way Shroudtopia's loader does (shroudtopia/dllmain.cpp, mod_loader.h upstream):
//   - one loader thread: wait "bootDelay" ms, then every "updateDelay" ms: reload shroudtopia.json when it changed;
//     while "active", look for new mod DLLs; Load each new mod that supports this side; Activate / Update /
//     Deactivate each loaded mod by "mods.<mod name>.active";
//   - mods: the active profile's "shroudtopia" entries (a mod folder or a DLL), the Shroudtopia module of its "eml"
//     entries (an EML mod may ship one beside its Lua: Skill Search), then <game>/mods/<name>/ folders with
//     a mod.json and <game>/mods/*.dll (compat.h's profile rule). Unlike Shroudtopia, a DLL is loaded only when its
//     file exports CreateModInstance, so other loaders' DLLs in mods/ (Flame, EML packages) are never run by it;
//   - each call into a mod runs under a fault guard: a mod that faults is switched off, the game runs on;
//   - a mod DLL that is already in the process (another loader loaded it: the same file, or a copy with the same bytes)
//     is not loaded or created again: the state file reports it as own-loader (present_in_process).
// Steps aside when Shroudtopia's own loader (shroudtopia.dll, or a Shroudtopia/Shroudweave winmm.dll) runs in this
// process. Settings: <configDir>/shroudtopia/shroudtopia.json. Docs: docs/kiln/engines/shroudtopia.md.
#include <algorithm>
#include <map>
#include <set>
#include <cwctype>

#include "shroudtopia_internal.h"
#include "../../compat/module_watch.h"
#include "../../compat/first_pass.h"
#include "../../compat/export_cache.h"
#include "own_loader.h"

#include <psapi.h>

namespace kshroud {

kcompat::Host H{nullptr, 0, "shroudtopia"};

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using kcompat::path_utf8;
using kcompat::to_utf8;
using kcompat::to_wide;
using CreateModFn = Mod* (*)();

struct Loaded {
    HMODULE module = nullptr;
    bool original_prepared = false;
    fs::path dll;
    std::string origin;  // "profile" or "folder"
    std::string name;    // GetMetaData().name: the key in shroudtopia.json "mods"
    std::string id;      // mod.json id (or file stem)
    std::string version, author, target;
    bool client = false, server = false;
    Mod* mod = nullptr;
    bool loaded = false, active = false;  // snapshots read only under the foreign-code guard
    bool activate_repeats = false;    // the mod left its `active` flag off after Activate: said once (update_mods)
    bool deactivate_repeats = false;  // the mod left it on after Deactivate: said once
    // registered, loaded, active, activating (switched on, the mod does not report itself active), inactive, skipped,
    // faulted, own-loader
    std::string status = "registered";
    std::string reason;
    uint64_t updates = 0;
};

// Upstream Shroudtopia (s0t7x/shroudtopia) calls its mod interface 0.0.x and 0.1.x (the header has not changed since
// 0.0.3; its main branch is 0.1.1), and the 1.0 compatibility release has the same header: those are what Kiln
// provides. Another number is another build of Shroudtopia (the Shroudweave fork calls itself 0.2.x), whose loader may
// hand a mod something Kiln does not.
bool known_target(const std::string& target) {
    return target.empty() || target.rfind("0.0.", 0) == 0 || target.rfind("0.1.", 0) == 0 || target.rfind("1.0", 0) == 0;
}

// Why a mod that is switched on reads "activating" and not "active".
std::string not_active_reason(const Loaded& m) {
    std::string why = "switched on, but the mod does not report itself active: it leaves its own 'active' flag off after "
                      "Activate, so Activate is called again on every update, as Shroudtopia's own loader does. Its "
                      "activation may be failing on this game version";
    if (!known_target(m.target))
        why += "; it says it targets Shroudtopia " + m.target + ", and Kiln provides Shroudtopia " + std::string(kShroudtopiaVersion) +
               "'s mod interface: a mod made for another build of Shroudtopia may need something Kiln does not provide yet";
    return why;
}

ModContext* g_ctx = nullptr;
std::mutex g_mu;  // g_mods, g_seen (the loop thread writes, write_status reads)
std::vector<std::unique_ptr<Loaded>> g_mods;
std::set<std::wstring> g_seen;           // DLL paths already handled (loaded, or refused for this file stamp)
std::map<std::wstring, std::string> g_refused;  // path -> reason, for the status file
std::string g_stepped_aside;
std::string g_idle;  // why this start has nothing to load (under g_mu: on_ready writes it, write_status reads it)
kcompat::EnginePlan g_plan;
// The profile's EML entries: an EML mod may ship a Shroudtopia module beside its Lua (Skill Search draws its search
// box with one, the In Game Ping System its markers). The EML part is EML's (or ShroudForge's); the module is ours.
kcompat::EnginePlan g_eml_plan;
fs::path g_game, g_state;
bool g_server = false;
std::atomic<uint64_t> g_cycles{0};
HANDLE g_stop = nullptr, g_worker = nullptr;
std::atomic<bool> g_unloading{false};
bool g_foreign_started = false;
bool g_handoff = false;
kiln::first_pass::Channel g_first_pass;

std::string own_loader_in_process();
// While standing aside: the profile's entries that kiln-shroudtopia did not register, with what happens to each
// (own-loader: Kiln's copy in <game>/mods/<id>/ runs under Shroudtopia's loader; not-loaded; switched off).
struct AsideLine {
    std::string id, status, reason;
    fs::path path;
};
std::vector<AsideLine> g_aside;  // under g_mu
void report_aside();
// The worker observes the loader every wait slice (up to 20 Hz); the full check enumerates every module, stats paths
// and reads DLL files, wineserver round trips under Wine. Re-check only after a DLL load or a module-list change.
kcompat::ModuleWatch g_loader_watch;
bool observe_own_loader() {
    if (!g_loader_watch.due()) return false;
    const auto reason = own_loader_in_process();
    if (reason.empty()) return false;
    {
        std::lock_guard lock(g_mu);
        g_stepped_aside = reason;
    }
    g_handoff = true;
    g_first_pass.bypass();
    loader_log(KILN_LOG_WARN, "kiln-shroudtopia steps aside: " + reason +
        (g_foreign_started ? "; stopping scheduling; already-installed mod hooks remain mapped" : "; no mod was started"));
    report_aside();
    return true;
}

void write_status() {
    json mods = json::array();
    json refused = json::array();
    std::string stepped_aside, idle;
    {
        std::lock_guard lock(g_mu);
        stepped_aside = g_stepped_aside;
        idle = g_idle;
        for (const auto& m : g_mods)
            mods.push_back({{"name", m->name},     {"id", m->id},         {"version", m->version}, {"author", m->author},
                            {"target", m->target}, {"client", m->client}, {"server", m->server},   {"origin", m->origin},
                            {"status", m->status}, {"reason", m->reason}, {"updates", m->updates}, {"dll", path_utf8(m->dll)}});
        for (const auto& a : g_aside)
            mods.push_back({{"name", a.id}, {"id", a.id}, {"origin", "profile"}, {"status", a.status},
                            {"reason", a.reason}, {"updates", 0}, {"dll", path_utf8(a.path)}});
        for (const auto& [p, why] : g_refused) refused.push_back({{"dll", to_utf8(p)}, {"reason", why}});
    }
    json doc = {{"format", 1},
                {"plugin", kPluginId},
                {"version", kPluginVersion},
                {"shroudtopia", kShroudtopiaVersion},
                {"side", g_server ? "server" : "client"},
                {"steppedAside", !stepped_aside.empty()},
                {"steppedAsideReason", stepped_aside},
                {"settings", path_utf8(config::file())},
                {"cycles", g_cycles.load()},
                {"updatedUnixMs", kcompat::unix_ms()},
                {"mods", mods},
                {"refused", refused}};
    // an idle start writes the file too: without it the report reads the step-aside of an earlier start as the last one's
    if (!idle.empty()) doc["status"] = "idle", doc["reason"] = idle;
    const auto file = g_state / L"shroudtopia.json";
    if (!kcompat::write_status_file(file, doc.dump(2) + "\n")) H.logf(KILN_LOG_WARN, "cannot write %s", path_utf8(file).c_str());
}

// ---- fault guards around every call into a mod ----
template <class F>
bool guarded(F&& f, DWORD* code);

struct Thunk {
    void (*fn)(void*);
    void* arg;
};
bool seh_run(const Thunk* t, DWORD* code) {
    __try {
        t->fn(t->arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *code = GetExceptionCode();
        return false;
    }
}
template <class F>
bool guarded(F&& f, DWORD* code) {
    // C++ exceptions thrown by a mod are caught here; hardware faults by seh_run.
    using Fn = std::remove_reference_t<F>;
    struct Box {
        Fn* f;
        bool threw = false;
    } box{&f};
    Thunk t{[](void* p) {
                auto* b = static_cast<Box*>(p);
                try {
                    (*b->f)();
                } catch (...) {
                    b->threw = true;
                }
            },
            &box};
    const bool ok = seh_run(&t, code);
    if (ok && box.threw) {
        *code = 0xE06D7363;  // MSVC C++ exception code
        return false;
    }
    return ok;
}

std::string fault_text(DWORD code) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "0x%08lX", code);
    return buf;
}

// ---- finding mod DLLs ----
// The DLL of an EML-style mod folder (mods/<name>/mod.json): <id>.dll, else the first DLL that exports
// CreateModInstance. A Flame folder (flame.json) is not Shroudtopia's; one with an EML part (src/mod.lua) may also
// hold a Shroudtopia module.
struct Candidate {
    fs::path dll;
    fs::path root;
    std::string id;
    std::string origin;
};

// Whether a candidate DLL exports CreateModInstance, per version of the file (export_cache.h): the loop looks every
// updateDelay, and a DLL that did not change is not read again.
kcompat::ExportCache g_exports;

bool folder_dll(const fs::path& dir, const std::string& id_hint, Candidate* out, std::string* why) {
    std::string text;
    json manifest = json::object();
    std::string id = id_hint.empty() ? to_utf8(dir.filename().wstring()) : id_hint;
    if (kcompat::read_file(dir / L"mod.json", &text)) {
        try {
            manifest = json::parse(text);
            if (manifest.contains("id") && manifest["id"].is_string()) id = manifest["id"].get<std::string>();
        } catch (...) {
        }
    }
    const fs::path named = dir / to_wide(id + ".dll");
    if (id.empty() || id == "." || id == ".." || id.find_first_of("/\\:") != std::string::npos ||
        id.find('\0') != std::string::npos) {
        if (why) *why = "mod id names a DLL outside its folder";
        return false;
    }
    fs::path dll;
    // CheckedDll::open's checks: the path on every look, the export table once per version of the file
    auto is_mod_dll = [&](const fs::path& f) {
        kcompat::CheckedPath checked;
        return checked.open(dir, f, true) &&
               g_exports.exports(f, "CreateModInstance", [](const fs::path& p, std::string_view name) { return kcompat::pe_exports_name(p, name); });
    };
    if (kcompat::exists(named) && is_mod_dll(named)) {
        dll = named;
    } else {
        std::vector<fs::path> files;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (kcompat::lower(to_utf8(e.path().extension().wstring())) == ".dll") files.push_back(e.path());
        std::sort(files.begin(), files.end());
        for (const auto& f : files)
            if (is_mod_dll(f)) {
                dll = f;
                break;
            }
    }
    if (dll.empty()) {
        if (why) *why = "no DLL exporting CreateModInstance in " + path_utf8(dir);
        return false;
    }
    config::apply_manifest_defaults(id, manifest);
    out->dll = dll;
    out->root = dir;
    out->id = id;
    return true;
}

std::vector<Candidate> scan() {
    std::vector<Candidate> out;
    std::set<std::string> profile_ids;
    for (const auto& r : g_plan.listed) profile_ids.insert(kcompat::lower(r.id));
    auto add_dll_file = [&](const fs::path& f, const fs::path& root, const std::string& id, const char* origin) {
        Candidate c{f, root, id.empty() ? to_utf8(f.stem().wstring()) : id, origin};
        if (std::string_view(origin) == "folder" && profile_ids.count(kcompat::lower(c.id))) return;
        out.push_back(std::move(c));
    };
    for (const auto& r : g_plan.listed) {
        std::error_code ec;
        if (!r.enabled) continue;  // listed but switched off in the profile
        if (fs::is_directory(r.path, ec)) {
            Candidate c;
            std::string why;
            if (folder_dll(r.path, r.id, &c, &why)) {
                c.origin = "profile";
                if (!r.id.empty()) c.id = r.id;  // profile identity does not rename the manifest's DLL/config key
                profile_ids.insert(kcompat::lower(c.id));
                out.push_back(std::move(c));
            } else {
                std::lock_guard lock(g_mu);
                if (!g_refused.count(r.path.wstring())) {
                    g_refused[r.path.wstring()] = why;
                    H.logf(KILN_LOG_WARN, "profile entry %s: %s", r.id.c_str(), why.c_str());
                }
            }
        } else {
            add_dll_file(r.path, r.path.parent_path(), r.id, "profile");
        }
    }
    // the Shroudtopia module of an EML entry of the profile (the folder scan below finds it only with drop-ins on)
    for (const auto& r : g_eml_plan.listed) {
        std::error_code ec;
        if (!r.enabled || !fs::is_directory(r.path, ec) || kcompat::exists(r.path / L"flame.json")) continue;
        Candidate c;
        if (!folder_dll(r.path, r.id, &c, nullptr)) continue;  // an EML mod without a module: nothing of ours
        if (profile_ids.count(kcompat::lower(c.id))) continue;
        c.origin = "profile-eml";
        profile_ids.insert(kcompat::lower(c.id));
        out.push_back(std::move(c));
    }
    if (!g_plan.read_folder) return out;
    const fs::path mods = g_game / L"mods";
    std::vector<fs::path> dirs, files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(mods, ec)) {
        if (e.is_directory(ec)) dirs.push_back(e.path());
        else if (kcompat::lower(to_utf8(e.path().extension().wstring())) == ".dll") files.push_back(e.path());
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    const auto ids = kcompat::listed_ids(g_plan);
    for (const auto& d : dirs) {
        if (!kcompat::contained_path(mods, d)) continue;
        if (!kcompat::exists(d / L"mod.json")) continue;
        // Kiln's copy of a profile entry (for Shroudtopia's own loader): the profile entry is that mod.
        if (const auto id = kcompat::library_copy_of(d, "shroudtopia", ids); !id.empty()) {
            static std::set<std::wstring> told;  // scan() runs every cycle on the loader thread
            if (told.insert(d.wstring()).second)
                H.logf(KILN_LOG_INFO, "%s: Kiln's copy of profile mod %s; the profile entry is used", path_utf8(d).c_str(), id.c_str());
            continue;
        }
        // a Flame mod is Flame's. An EML part (src/mod.lua) does not make the folder another loader's: Skill Search ships
        // its Lua and the Shroudtopia module that draws its search box side by side. folder_dll takes only a DLL that
        // exports CreateModInstance, so an EML package's other DLLs are never loaded here.
        if (kcompat::exists(d / L"flame.json")) continue;
        Candidate c;
        if (folder_dll(d, {}, &c, nullptr)) {
            if (profile_ids.count(kcompat::lower(c.id))) continue;
            c.origin = "folder";
            out.push_back(std::move(c));
        }
    }
    for (const auto& f : files) add_dll_file(f, mods, {}, "folder");
    return out;
}

// Modules kiln-shroudtopia loaded itself (loop thread only).
std::set<HMODULE> g_own_loads;

// This mod DLL, already in the process: `path` is the loaded module's file, `ours` whether kiln-shroudtopia loaded it.
struct Present {
    std::wstring path;
    bool ours = false;
};
// Whether a mod DLL is already loaded in this process, before kiln-shroudtopia runs its CreateModInstance (issue 23:
// EML's runtime loader, through a proxy loader, had loaded a Shroudtopia mod DLL and created its instance before Kiln's
// plugin step; a second CreateModInstance installed its hooks twice). The same file is the one at the same path or
// with the same file identity; a copy elsewhere counts when its size and bytes are the same (the same content hash).
// Only modules that export CreateModInstance are compared, so the scan reads no other module's file.
Present present_in_process(const fs::path& dll) {
    HMODULE modules[2048]{};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) return {};
    const auto count = std::min<size_t>(needed / sizeof(HMODULE), std::size(modules));
    std::error_code ec;
    const auto size = fs::file_size(dll, ec);
    if (ec) return {};
    std::string mine;
    bool read = false;
    for (size_t i = 0; i < count; ++i) {
        if (!GetProcAddress(modules[i], "CreateModInstance")) continue;
        wchar_t p[32768]{};
        const auto n = GetModuleFileNameW(modules[i], p, static_cast<DWORD>(std::size(p)));
        if (!n || n == std::size(p)) continue;
        const fs::path file(p);
        // Wine's builtin of a DLL's name reports a path whose file it does not run (module_image.h).
        if (!kcompat::module_is_file(modules[i], file)) continue;
        bool same = fs::equivalent(file, dll, ec) && !ec;
        if (!same) {
            ec.clear();
            const auto theirs_size = fs::file_size(file, ec);
            if (ec || theirs_size != size) continue;
            if (!read) read = kcompat::read_file(dll, &mine);
            std::string theirs;
            same = read && kcompat::read_file(file, &theirs) && theirs == mine;
        }
        if (same) return {p, g_own_loads.count(modules[i]) > 0};
    }
    return {};
}

// Loads and registers new DLLs (Shroudtopia's CheckAndLoadDlls + LoadAndRegisterMod).
void check_and_load() {
    for (const auto& c : scan()) {
        std::wstring key = c.dll.lexically_normal().wstring();
        std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
        {
            std::lock_guard lock(g_mu);
            if (g_seen.count(key)) continue;
        }
        kcompat::CheckedDll checked;
        if (!checked.open(c.root, c.dll, "CreateModInstance")) {
            std::lock_guard lock(g_mu);
            g_refused[key] = checked.error + " (the DLL was not loaded)";
            continue;
        }
        DWORD code = 0;
        if (WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0 || observe_own_loader()) return;
        if (const Present present = present_in_process(c.dll); !present.path.empty()) {
            auto m = std::make_unique<Loaded>();
            m->dll = c.dll;
            m->origin = c.origin;
            m->id = c.id;
            m->name = c.id;
            const std::string where = to_utf8(present.path);
            if (present.ours) {
                m->status = "skipped";
                m->reason = "a copy of " + where + ", which kiln-shroudtopia already loaded; not created a second time";
            } else {
                m->status = "own-loader";
                m->reason = "already in this process, loaded by another loader from " + where +
                            " before kiln-shroudtopia (EML's runtime loader, a proxy loader or a native mod): it runs under that "
                            "loader, and kiln-shroudtopia does not call its CreateModInstance a second time";
            }
            loader_log(present.ours ? KILN_LOG_INFO : KILN_LOG_WARN, c.id + " (" + path_utf8(c.dll) + "): " + m->reason);
            std::lock_guard lock(g_mu);
            g_seen.insert(key);
            g_refused.erase(key);
            g_mods.push_back(std::move(m));
            continue;
        }
        g_foreign_started = true;
        HMODULE h = checked.load(&code);
        if (!h) {
            const DWORD err = GetLastError();
            loader_log(KILN_LOG_ERROR, "Failed to load DLL: " + path_utf8(c.dll) + " (error " + std::to_string(err) + ")");
            std::lock_guard lock(g_mu);
            if (code) {
                g_seen.insert(key);  // do not repeatedly enter a faulting DllMain
                g_refused[key] = "LoadLibraryExW faulted (" + fault_text(code) + ")";
            }
            continue;
        }
        g_own_loads.insert(h);
        {
            std::lock_guard lock(g_mu);
            g_seen.insert(key);
            g_refused.erase(key);
        }
        if (observe_own_loader()) return;  // the DLL's dependencies may have started the real loader
        auto create = reinterpret_cast<CreateModFn>(GetProcAddress(h, "CreateModInstance"));
        auto m = std::make_unique<Loaded>();
        m->dll = c.dll;
        m->origin = c.origin;
        m->id = c.id;
        Mod* inst = nullptr;
        ModMetaData meta{};
        const bool ok = create && guarded([&] {
            inst = create();
            if (inst) meta = inst->GetMetaData();
        }, &code);
        if (!ok || !inst) {
            const std::string why = !create ? "CreateModInstance not found" : !ok ? "CreateModInstance faulted (" + fault_text(code) + ")" : "Failed to create mod instance";
            loader_log(KILN_LOG_ERROR, why + " for: " + path_utf8(c.dll));
            std::lock_guard lock(g_mu);
            g_refused[key] = why;
            continue;  // never FreeLibrary: its DllMain may have started something
        }
        m->module = h;
        m->mod = inst;
        m->name = meta.name;
        m->version = meta.version;
        m->author = meta.author;
        m->target = meta.targetShroudtopiaVersion;
        m->client = meta.hasClientSupport;
        m->server = meta.hasServerSupport;
        if (!known_target(m->target))
            H.logf(KILN_LOG_WARN, "%s targets Shroudtopia %s; Kiln provides Shroudtopia %s's mod interface", m->name.c_str(),
                   m->target.c_str(), kShroudtopiaVersion);
        loader_log(KILN_LOG_INFO, "Registered mod: " + m->name + " " + m->version + " by " + m->author + " (" + m->origin + ", " +
                                      path_utf8(c.dll) + ")");
        config::ensure_profile_entry(m->name, m->origin == "profile" || m->origin == "profile-eml");
        g_ctx->registeredMods[path_utf8(c.dll)] = inst;  // as Shroudtopia: keyed by the DLL path (only this thread writes)
        std::lock_guard lock(g_mu);
        g_mods.push_back(std::move(m));
    }
}

void prepare_original_code(Loaded& m) {
    if (m.original_prepared) return;
    m.original_prepared = true;
    if (!m.module) return;
    const auto* rules = H.service<kiln::compat::OriginalCodeApi>(kiln::compat::kOriginalCodeService, kshroud::kOriginalCodeNeeded);
    if (!rules) return;
    const std::string rule(kcompat::sv(rules->rule(kcompat::kstr("shroudtopia:" + m.id))));
    if (rule.empty() || !original::install(m.module, rules)) return;
    H.logf(KILN_LOG_INFO, "shroudtopia: %s sees the game's original code when it checks a hooked function (compat rule %s)",
           m.id.c_str(), rule.c_str());
}

void drive(Loaded& m, const char* what, std::function<void()> call) {
    set_current_mod(m.name);
    DWORD code = 0;
    const bool ok = guarded([&] {
        call();
        m.loaded = m.mod->loaded;
        m.active = m.mod->active;
    }, &code);
    set_current_mod({});
    if (!ok) {
        m.status = "faulted";
        m.reason = std::string(what) + " faulted (" + fault_text(code) + "); the mod is switched off until the next start";
        H.logf(KILN_LOG_ERROR, "%s: %s", m.name.c_str(), m.reason.c_str());
    }
}

// Shroudtopia's UpdateMods.
void update_mods() {
    // Status readers must not race strings/counters written by the worker. Mods receive only the API context,
    // so none of their callbacks require this loader bookkeeping mutex.
    std::lock_guard lock(g_mu);
    std::vector<Loaded*> mods;
    for (auto& m : g_mods) mods.push_back(m.get());
    // Not driven: faulted or skipped mods, and mods another loader runs (own-loader: no instance of Kiln's).
    auto idle = [](const Loaded* m) { return m->status == "faulted" || m->status == "skipped" || m->status == "own-loader"; };
    for (Loaded* m : mods) {
        if (idle(m)) continue;
        if (!m->loaded) {
            if ((g_server && !m->server) || (!g_server && !m->client)) {
                m->status = "skipped";
                m->reason = g_server ? "no server support (hasServerSupport false)" : "no client support (hasClientSupport false)";
                loader_log(KILN_LOG_INFO, m->name + ": " + m->reason);
                continue;
            }
            prepare_original_code(*m);
            loader_log(KILN_LOG_INFO, "Loading mod: " + m->name);
            drive(*m, "Load", [&] { m->mod->Load(g_ctx); m->mod->loaded = true; });
            if (m->status == "faulted") continue;
            g_ctx->loadedMods.insert(m->mod);
            m->status = "loaded";
        }
    }
    for (Loaded* m : mods) {
        if (idle(m) || !m->loaded) continue;
        set_current_mod(m->name);
        const json v = config::mod_get(m->name.c_str(), "active");
        const bool should = v.is_boolean() && v.get<bool>();
        // As Shroudtopia's UpdateMods (dllmain.cpp, the same in 0.1.1 and on main): Activate is called whenever the
        // setting is on and the mod's own `active` field is off, Deactivate whenever the setting is off and the field
        // is on, and the loader never writes that field (only `loaded`). A mod that does not keep the field is
        // therefore activated (or deactivated) again on every update, there and here: Kiln keeps the calls, says so
        // once instead of once per update, and does not report such a mod as switched off.
        if (should) {
            if (!m->active) {
                if (!m->activate_repeats) loader_log(KILN_LOG_INFO, "Activating: " + m->name);
                drive(*m, "Activate", [&] { m->mod->Activate(g_ctx); });
                if (m->status == "faulted") continue;
                if (!m->active && !m->activate_repeats) {
                    m->activate_repeats = true;
                    m->reason = not_active_reason(*m);
                    loader_log(KILN_LOG_WARN, m->name + ": " + m->reason);
                }
            }
            if (m->active && m->activate_repeats) {
                m->activate_repeats = false;
                m->reason.clear();
                loader_log(KILN_LOG_INFO, m->name + " reports itself active now");
            }
            m->deactivate_repeats = false;
            drive(*m, "Update", [&] { m->mod->Update(g_ctx); });
            if (m->status == "faulted") continue;
            ++m->updates;
        } else {
            if (m->activate_repeats) {
                m->activate_repeats = false;
                m->reason.clear();
            }
            if (m->active) {
                if (!m->deactivate_repeats) loader_log(KILN_LOG_INFO, "Deactivating: " + m->name);
                drive(*m, "Deactivate", [&] { m->mod->Deactivate(g_ctx); });
                if (m->status == "faulted") continue;
                if (m->active && !m->deactivate_repeats) {
                    m->deactivate_repeats = true;
                    loader_log(KILN_LOG_WARN, m->name + ": switched off, but the mod leaves its own 'active' flag on after "
                                              "Deactivate, so Deactivate is called again on every update, as Shroudtopia's "
                                              "own loader does");
                }
            }
            if (!m->active) m->deactivate_repeats = false;
        }
        m->status = m->active ? "active" : should ? "activating" : "inactive";
        set_current_mod({});
    }
}

int json_int(const char* key, int fallback) {
    const json v = config::get(key);
    try {
        return v.is_null() ? fallback : v.get<int>();
    } catch (...) {
        return fallback;
    }
}

bool json_bool(const char* key, bool fallback) {
    const json v = config::get(key);
    return v.is_boolean() ? v.get<bool>() : fallback;
}

void loop() {
    loader_log(KILN_LOG_INFO, "Thread started.");
    const int boot = json_int("bootDelay", 1000);
    loader_log(KILN_LOG_INFO, "Boot delay set to: " + std::to_string(boot) + " ms");
    auto wait = [](uint64_t delay) {
        const auto start = GetTickCount64();
        for (;;) {
            if (observe_own_loader() || WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) return false;
            const auto elapsed = GetTickCount64() - start;
            if (elapsed >= delay) return true;
            if (WaitForSingleObject(g_stop, static_cast<DWORD>(std::min<uint64_t>(50, delay - elapsed))) == WAIT_OBJECT_0)
                return false;
        }
    };
    if (!wait(static_cast<uint64_t>(std::max(0, boot)))) return;
    uint64_t last_status = 0;
    for (;;) {
        config::reload_if_changed();
        if (WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0 || observe_own_loader()) break;
        if (json_bool("active", false)) {
            check_and_load();
            if (g_handoff || WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) break;
            update_mods();
        }
        g_first_pass.done();
        ++g_cycles;
        const uint64_t now = GetTickCount64();
        if (now - last_status > 5000) {
            last_status = now;
            write_status();
        }
        if (!wait(static_cast<uint64_t>(std::max(10, json_int("updateDelay", 500))))) break;
    }
}

DWORD WINAPI thread_main(void*) {
    DWORD code = 0;
    if (!guarded([] { loop(); }, &code))
        loader_log(KILN_LOG_ERROR, "Loader worker stopped after a fault (" + fault_text(code) + ")");
    g_first_pass.bypass();  // stopped or faulted: no more startup work can complete
    if (g_unloading) stop_memory();
    write_status();
    return 0;
}

std::string own_loader_in_process() { return kshroud::own_loader_in_process(g_game); }

void report_aside() {
    std::set<std::string> registered;
    {
        std::lock_guard lock(g_mu);
        for (const auto& m : g_mods)
            if (m->origin == "profile") registered.insert(kcompat::lower(m->id));
        if (!g_aside.empty()) return;
    }
    std::vector<AsideLine> lines;
    for (const auto& r : g_plan.listed) {
        if (registered.count(kcompat::lower(r.id))) continue;  // started by Kiln before the loader arrived
        // Off in the profile: Shroudtopia's loader still loads the player's own copy of its DLL in <game>\mods (or Kiln's
        // copy left there) while its settings have "active" on (0.2.0-dev.31.12, compat/own_off.h).
        const auto rep = r.enabled
                             ? kcompat::aside_report(r.id, r.path, true, "shroudtopia", g_game / L"mods", "Shroudtopia", "mods")
                             : kcompat::aside_off(kcompat::own_off::shroudtopia(g_game), r.id, kcompat::own_off::dll_keys(r.path));
        lines.push_back({r.id.empty() ? to_utf8(r.path.filename().wstring()) : r.id,
                         rep.state == kcompat::Aside::Off ? "skipped" : kcompat::aside_word(rep.state), rep.reason,
                         rep.copy.empty() ? r.path : rep.copy});
        if (rep.state != kcompat::Aside::Off || rep.reason != "switched off in the profile")
            kcompat::log_aside(H, lines.back().id, rep, !r.enabled);
    }
    std::lock_guard lock(g_mu);
    if (g_aside.empty()) g_aside = std::move(lines);
}

void note_idle_loader() {
    for (const wchar_t* n : {L"shroudtopia.dll", L"winmm.dll"}) {
        const fs::path f = g_game / n;
        if (!kcompat::exists(f)) continue;
        std::string d;
        kcompat::read_file(f, &d);
        const std::string l = kcompat::lower(d);
        if (l.find("shroudtopia") == std::string::npos && l.find("shroudweave") == std::string::npos) continue;
        H.logf(KILN_LOG_INFO, "%s is Shroudtopia's; it did not start in this process (as under Wine without a winmm "
                              "override): kiln-shroudtopia loads the mods",
               path_utf8(f).c_str());
    }
}

// Anything for this plugin to do: profile entries, Shroudtopia's settings file, or a DLL exporting CreateModInstance in
// <game>/mods (top level or one folder down). Without any, the plugin stays idle: no loop thread, no settings file.
bool anything_to_load() {
    if (!g_plan.listed.empty()) return true;
    std::error_code ec;
    auto is_mod_dll = [](const fs::path& f) {
        return kcompat::lower(to_utf8(f.extension().wstring())) == ".dll" && kcompat::pe_exports_name(f, "CreateModInstance");
    };
    for (const auto& r : g_eml_plan.listed) {
        if (!r.enabled || !fs::is_directory(r.path, ec) || kcompat::exists(r.path / L"flame.json")) continue;
        for (const auto& f : fs::directory_iterator(r.path, ec))
            if (is_mod_dll(f.path())) return true;
    }
    if (!g_plan.read_folder) return false;
    if (kcompat::exists(g_game / L"shroudtopia.json")) return true;
    for (const auto& e : fs::directory_iterator(g_game / L"mods", ec)) {
        if (is_mod_dll(e.path())) return true;
        if (!e.is_directory(ec) || !kcompat::exists(e.path() / L"mod.json") || kcompat::exists(e.path() / L"flame.json")) continue;
        for (const auto& f : fs::directory_iterator(e.path(), ec))
            if (is_mod_dll(f.path())) return true;
    }
    return false;
}

void KILN_CALL on_ready(void*) {
    g_first_pass.open(false);
    g_game = H.path(KILN_PATH_GAME);
    g_state = H.state_dir();
    g_server = H.api->side() == KILN_SIDE_SERVER;
    g_plan = kcompat::plan_engine(H, "shroudtopia");
    g_eml_plan = kcompat::plan_engine(H, "eml");
    if (!anything_to_load() && own_loader_in_process().empty()) {
        H.logf(KILN_LOG_INFO, "kiln-shroudtopia %s: no Shroudtopia mods (%s); idle until the next start", kPluginVersion, g_plan.note.c_str());
        {
            std::lock_guard lock(g_mu);
            g_idle = "no Shroudtopia mods (" + g_plan.note + ")";
        }
        write_status();
        return;
    }
    config::init(H.config_dir() / L"shroudtopia" / L"shroudtopia.json", g_game / L"shroudtopia.json");

    g_loader_watch.arm();  // before the startup check, so a DLL loading in between is re-checked
    g_stepped_aside = own_loader_in_process();
    if (!g_stepped_aside.empty()) {
        H.logf(KILN_LOG_WARN, "kiln-shroudtopia steps aside: %s; the Shroudtopia mods are its to load", g_stepped_aside.c_str());
        g_first_pass.bypass();
        report_aside();
        write_status();
        return;
    }
    note_idle_loader();
    if (g_plan.mode == KILN_PROFILE_NO_MODS || g_plan.mode == KILN_PROFILE_INVALID) {
        H.logf(KILN_LOG_INFO, "kiln-shroudtopia: %s", g_plan.note.c_str());
        write_status();
        return;
    }
    KilnBuildInfo bi{};
    bi.size = sizeof bi;
    std::string game_version = "unknown";
    if (H.api->build_info(&bi) == KILN_OK) game_version = std::string("sha256:") + bi.exe_sha256;
    g_ctx = make_context(g_server, game_version, config::file(), H.path(KILN_PATH_LOGS) / L"shroudtopia.log", g_game / L"mods");
    H.logf(KILN_LOG_INFO, "kiln-shroudtopia %s (Shroudtopia %s API) on %s: %s; settings %s; guarded memory helpers", kPluginVersion,
           kShroudtopiaVersion, g_server ? "the server" : "the client", g_plan.note.c_str(), path_utf8(config::file()).c_str());
    // Both the loop and mod-owned threads/hooks can retain pointers into this API after plugin revocation.
    // Pin the plugin before publishing a context/starting a worker; mod modules themselves are never freed.
    if (!kcompat::pin_module(reinterpret_cast<const void*>(&thread_main))) {
        loader_log(KILN_LOG_ERROR, "Cannot pin the compatibility runtime; no mods were started");
        return;
    }
    g_first_pass.begin();
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stop || !(g_worker = CreateThread(nullptr, 0, &thread_main, nullptr, 0, nullptr))) {
        g_first_pass.bypass();
        loader_log(KILN_LOG_ERROR, "Cannot create the loader worker; no mods were started");
        if (g_stop) CloseHandle(g_stop), g_stop = nullptr;
    }
    write_status();
}

void KILN_CALL on_unload(void*) {
    g_unloading = true;
    g_first_pass.stop();
    if (g_stop) SetEvent(g_stop);
    if (g_worker && WaitForSingleObject(g_worker, 1000) != WAIT_OBJECT_0) {
        // A foreign entry point can block indefinitely. Do not unmap its API or revoke its trampolines while it
        // is still running. The pinned worker will finish cleanup when that entry point returns.
        loader_log(KILN_LOG_WARN, "A mod call is still running; retaining the pinned compatibility runtime");
        return;
    }
    stop_memory();
    write_status();
    if (g_worker) CloseHandle(g_worker), g_worker = nullptr;
    if (g_stop) CloseHandle(g_stop), g_stop = nullptr;
}

}  // namespace
}  // namespace kshroud

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    using namespace kshroud;
    if (!api || api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, session) + sizeof(void*))
        return KILN_ERR_UNAVAILABLE;
    H.api = api;
    H.owner = owner;
    info->id = kcompat::kstr(kPluginId);
    info->version = kcompat::kstr(kPluginVersion);
    if (info->size >= offsetof(KilnPluginInfo, on_ready) + sizeof(void*)) info->on_ready = &on_ready;
    info->on_unload = &on_unload;
    return KILN_OK;
}
