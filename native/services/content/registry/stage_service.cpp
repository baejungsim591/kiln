// SPDX-License-Identifier: MIT
// gate: binder definitions (the registry stage and its tables; it registers the definitions kinds and relays the order's generations)
// kiln.content registry stage in kiln-content.dll: the tables kiln.registry v1 (native/core/abi/services/kiln_registry.h) and
// kiln.internal.registry v1 (include/kiln_registry_host.h, Kiln.Host only), and the runner's environment (stage.h): the base
// is kiln.assets' live bytes at resources-ready through a base view of kiln.content's own (boot_archive_view.h LiveView,
// bound the first time the stage reads, inside the resources-ready callback, so it is up at once); the regmap from
// <game>/kiln/regmap; the mods' data sections from their content/*.json; registry.json under state/ (written whole, then
// renamed over the old one); the id table, the plans and the base cache under <data>/content/registry/.
// The stage itself runs from gamedata_bootpatch.cpp's resources-ready apply (one call site, the boot writes in the same copy
// as the old documents).
#include <windows.h>

#include <chrono>
#include <array>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <utility>

#include "../../../core/src/services/boot_archive_view.h"
#include "../content.h"
#include "../pack_lowering.h"
#include "../refs.h"
#include "../registry_entries.h"
#include "../registry_live.h"
#include "../include/kiln_registry_host.h"
#include "../../../core/src/owners_internal.h"
#include "../../../core/src/gate_internal.h"
#include "kiln_boot_collector.hpp"
#include "pristine.h"
#include "archive_base.h"
#include "archive_journal.h"
#include "report_writer.h"
#include "drift.h"
#include "entry_compat.h"
#include "visibility.h"
#include "services/kiln_assets.h"
#include "services/kiln_caps.h"
#include "services/kiln_eml.h"
#include "services/kiln_gate.h"
#include "services/kiln_gate_actions.h"
#include "services/kiln_launch.h"
#include "services/kiln_registry.h"
#include "services/kiln_registry_live.h"
#include "boot_hooks.h"
#include "proof.h"
#include "stage_generation.h"
#include "assets_section.h"
#include "status_fill.h"
#include "../../assets/kiln_assets_internal.h"
#include "stage.h"
#include "stage_owner.h"
#include "live_table.h"
#include "limits.h"
#include "kiln_hook.hpp"
#include "view_service.h"
#include "declared_table.h"

namespace kc {
bool eml_live_generation(std::string* hex, std::string* why);  // gamedata_bootview_eml.cpp
#if KC_GAMEDATA
namespace gd {
uint64_t clones_export_fingerprint();  // gamedata.h (gamedata_clones.cpp)
uint64_t clones_export_changes();
}
#endif

// host10s: sample all native inputs and mutation progress under the store lock. A body changed and restored while the
// managed side copies its document must stay pending even though its final content fingerprint is the same (ABA).
uint64_t content_export_revision() {
    std::lock_guard lock(store_mutex());
    std::array<uint64_t, 5> inputs{store_value_revision(), nc_export_fingerprint(), nc_export_changes(), 0, 0};
#if KC_GAMEDATA
    inputs[3] = gd::clones_export_fingerprint();
    inputs[4] = gd::clones_export_changes();
#endif
    static std::array<uint64_t, 5> previous{};
    static uint64_t revision = 0;
    static bool sampled = false;
    if (!sampled || inputs != previous) {
        previous = inputs;
        sampled = true;
        ++revision;  // unsigned wrap is valid; consumers compare equality, never ordering
    }
    return revision;
}
}  // namespace kc
// This DLL's Kiln build (native/cmake/kiln_build_stamp.cpp, compiled into every kiln_service DLL): version + "+<date>.<git>".
extern "C" const char* KILN_CALL kiln_build_stamp(void);

namespace kc::registry::stage {

namespace {

const KilnOwnersInternalApi* owners() {
    static const auto* table = g_api ? static_cast<const KilnOwnersInternalApi*>(g_api->service(
        KilnStr{KILN_OWNERS_INTERNAL_SERVICE, sizeof(KILN_OWNERS_INTERNAL_SERVICE) - 1}, 2)) : nullptr;
    return table;
}

std::string api_path(int kind) {
    char b[1024];
    size_t n = 0;
    if (!g_api || g_api->path(kind, b, sizeof b, &n) != KILN_OK) return {};
    return std::string(b, n);
}

namespace fs = std::filesystem;

fs::path u8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

const KilnAssetsApi* assets() {
    const auto* a = g_api ? static_cast<const KilnAssetsApi*>(g_api->service(KilnStr{KILN_ASSETS_SERVICE, sizeof(KILN_ASSETS_SERVICE) - 1}, 1)) : nullptr;
    return a && a->header.size >= offsetof(KilnAssetsApi, when_resources_ready) + sizeof(void*) && a->resource_read && a->resource_list ? a : nullptr;
}
kiln::boot_view::LiveView& live_view() {
    static kiln::boot_view::LiveView& v = *new kiln::boot_view::LiveView([]() -> const KilnAssetsApi* { return assets(); });
    return v;
}
// The registry's base view: kiln.assets' live bytes with kiln.content's own store writes taken back out, so a base decoded
// after packs applied is still the game's (review4 NS1). The resident range comes from resource_data (address only).
PristineView& pristine_view() {
    static PristineView& v = *new PristineView(
        live_view(),
        [](const KilnAssetKey& key, uintptr_t* at, size_t* len) {
            const KilnAssetsApi* a = assets();
            if (!a || a->header.size < offsetof(KilnAssetsApi, resource_data) + sizeof(void*) || !a->resource_data) return false;
            const void* p = nullptr;
            size_t n = 0;
            if (a->resource_data(&key, &p, &n) != KILN_OK || !p) return false;
            *at = reinterpret_cast<uintptr_t>(p), *len = n;
            return true;
        },
        [](uintptr_t at, size_t len, uint8_t* bytes) { store_pristine(at, len, bytes); });
    return v;
}

// INT3 (review-gate-g11): the resources another Kiln service serves whole through kiln.assets in this same resources-ready, right
// after the stage (kiln.worldtables' merged keen::TerraformingEfficiencyRegistryResource: the materials and terrainMaterials
// registries' base) are copied now, the game's bytes, so a base read later (a deferred stage's first read, Runner::warm on its
// worker) never decodes the merged copy (Kiln-added materials as game:building_<id> entries, tweaks as the game's values).
void pin_whole_served_bases() {
    const KilnAssetsApi* a = assets();
    if (!a) return;
    for (const uint32_t type : {0xc9ce5b84u}) {  // keen::TerraformingEfficiencyRegistryResource
        size_t n = 0;
        if (a->resource_list(type, nullptr, 0, &n) != KILN_OK && n == 0) continue;
        std::vector<KilnAssetKey> keys(n);
        size_t got = 0;
        if (n && a->resource_list(type, keys.data(), keys.size(), &got) != KILN_OK) continue;
        keys.resize(std::min(got, keys.size()));
        size_t pinned = 0;
        for (const KilnAssetKey& k : keys) {
            size_t len = 0;
            if (a->resource_read(&k, nullptr, 0, &len) != KILN_ERR_BUFFER_TOO_SMALL || !len || len > (size_t{64} << 20)) continue;
            std::string bytes(len, '\0');
            if (a->resource_read(&k, bytes.data(), bytes.size(), &len) != KILN_OK || len != bytes.size()) continue;
            pristine_view().pin(k, std::move(bytes));
            ++pinned;
        }
        if (pinned) LOGD("registry: %zu resource(s) of type 0x%08x pinned for a later base read (served whole by kiln.worldtables)", pinned, type);
    }
}

bool write_whole(const fs::path& p, const std::string& text) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += u8".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) return false;
    }
    if (!MoveFileExW(tmp.wstring().c_str(), p.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}
std::optional<std::string> read_whole(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
fs::path data_root() { return u8(data_dir()) / u8"content" / u8"registry"; }
// The thread that makes live registry reports' JSON and state/registry.json (Env.post_report). Never destroyed, as the
// runner: a DLL detach at process exit never waits for a thread; kiln.content's exit step flushes it (flush_reports).
ReportWriter& report_writer() {
    static ReportWriter& writer = *new ReportWriter([](const char* what) { LOGW("registry: state/registry.json was not written: %s", what); });
    return writer;
}

// The thread that prepares a deferred registry base ahead of its first read (Env.post_work, Runner::warm; dev.32 J1b). Never
// destroyed, as the report writer: a DLL detach at process exit never waits for a thread.
ReportWriter& base_worker() {
    static ReportWriter& worker = *new ReportWriter([](const char* what) { LOGW("registry: the base preparation stopped: %s", what); });
    return worker;
}

bool pin_definition(const EntryRef& ref, const json& body, std::string* why);
// G6 (registry_entries.h): every mod-made entry's back-end (the registry's adds: kiln.content, kiln.gamedata, kiln.skills), its
// registration in a world and its copied values, and the older front-ends' definitions adopted as registry entries.
void wire_entries(RegistryLive& in) {
    in.define_entry = &registry_entry_define_native;
    in.forget_entry = &registry_entry_forget_native;
    in.pin_definition = &pin_definition;
    in.entry_registered = &registry_entry_registered_native;
    in.record_entry = &registry_entry_record_native;
    in.adopt = &registry_entries_adopt_native;
    in.define_links = &registry_skill_links_native;  // G6b: links added between game nodes, into the tree kiln.skills builds
}

// Install-wide compatibility, deliberately outside the per-build cache tree and every save directory.
bool pin_definition(const EntryRef& ref, const json& body, std::string* why) {
    const auto directory = u8(data_dir()) / u8"registry";
    const auto file = directory / u8"entry-compat.json";
    std::error_code ec; fs::create_directories(directory, ec);
    if (ec) return *why = "entry compatibility directory is unavailable; this entry was refused", false;
    const auto lock_file = directory / u8"entry-compat.lock";
    const HANDLE handle = CreateFileW(lock_file.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return *why = "entry compatibility record is locked or unavailable; this entry was refused", false;
    struct Close { HANDLE handle; ~Close() { CloseHandle(handle); } } close{handle};
    const bool exists = fs::exists(file, ec);
    if (ec || (exists && fs::file_size(file, ec) > 32u * 1024 * 1024) || ec)
        return *why = "entry compatibility record is unreadable or oversized; this entry was refused", false;
    const auto stored = exists ? read_whole(file) : std::optional<std::string>{};
    if (exists && !stored) return *why = "entry compatibility record is unreadable; this entry was refused", false;
    auto write = [&](const std::string& text) {
        auto temporary = file; temporary += u8".tmp";
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size())); stream.flush(); stream.close();
        const bool ok = stream && MoveFileExW(temporary.wstring().c_str(), file.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) fs::remove(temporary, ec);
        return ok;
    };
    return registry::pin_entry(stored, ref.id.substr(0, ref.id.find(':')), ref.id, ref.registry,
                               body.value("guid", ""), body.value("base", ""), write, why);
}

std::string version_of(const fs::path& dir) {
    const auto text = read_whole(dir / L"kiln.mod.json");
    const json j = text ? registry::gate::parse_manifest(*text) : json();  // as Kiln.Host reads it (Codex R4-08)
    return j.is_object() && j.contains("version") && j["version"].is_string() ? j["version"].get<std::string>() : std::string();
}

std::string utc_now() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
    gmtime_s(&tm, &t);
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return b;
}

// This start's archive writer and what Kiln knows it from (archive_base.h, registry-followups 2): kiln.launch's backend,
// kiln-eml's state (kiln.eml state_json: the text of kiln/state/eml.json), and whether kiln-eml's ownership receipt and
// ShroudForge's record of its pass exist (their names only; neither is read).
// kiln.launch's ShroudForge backend of this start: "kiln", "hosted", "installed", "none" (also: no kiln.launch).
std::string launch_backend() {
    if (const auto* t = g_api ? static_cast<const KilnLaunchApi*>(g_api->service(KilnStr{KILN_LAUNCH_SERVICE, sizeof(KILN_LAUNCH_SERVICE) - 1}, KILN_LAUNCH_VERSION)) : nullptr;
        t && t->header.size >= offsetof(KilnLaunchApi, status) + sizeof(void*) && t->status) {
        KilnLaunchStatus st{};
        st.size = sizeof st;
        if (t->status(&st) == KILN_OK)
            return st.backend == KILN_LAUNCH_BACKEND_KILN        ? "kiln"
                   : st.backend == KILN_LAUNCH_BACKEND_HOSTED    ? "hosted"
                   : st.backend == KILN_LAUNCH_BACKEND_INSTALLED ? "installed"
                                                                 : "none";
    }
    return "none";
}

registry::ArchiveBase archive_writer() {
    registry::ArchiveBaseInputs in;
    in.backend = launch_backend();
    if (const auto* e = g_api ? static_cast<const KilnEmlApi*>(g_api->service(KilnStr{KILN_EML_SERVICE, sizeof(KILN_EML_SERVICE) - 1}, 1)) : nullptr;
        e && e->header.size >= offsetof(KilnEmlApi, state_json) + sizeof(void*) && e->state_json) {
        size_t len = 0;
        e->state_json(nullptr, 0, &len);
        if (len > 0 && len < (size_t{4} << 20)) {
            std::string text(len, '\0');
            size_t got = 0;
            if (e->state_json(text.data(), text.size(), &got) == KILN_OK || got == len) {
                in.eml_state = json::parse(text.substr(0, std::min(got, len)), nullptr, false);
                in.eml = in.eml_state.is_object();
            }
        }
    }
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n > 0 && n < std::size(exe)) {
        const std::u8string stem = fs::path(exe).stem().u8string();
        in.stem.assign(stem.begin(), stem.end());
    }
    const std::string game = api_path(KILN_PATH_GAME);
    in.exists = [game](const std::string& rel) {
        if (game.empty() || rel.find("..") != std::string::npos) return false;
        std::error_code ec;
        return fs::is_regular_file(u8(game) / u8(rel), ec);
    };
    return registry::archive_base(in);
}
std::string writer_of() { return archive_writer().writer; }

// kiln-eml's change journal of this start (archive_journal.h read_archive_journal): <kiln>/eml/ownership/<exe
// stem>.change-journal.json, only from the game folder itself (no part of the path a symbolic link, a junction or another
// reparse point, as kiln-eml refuses for its own writes), read and closed at once, at most 16 MiB.
std::optional<std::string> archive_journal(std::string* generation, std::string* why) {
    if (!eml_live_generation(generation, why)) return std::nullopt;
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) return *why = "the game's file name is not known", std::nullopt;
    const auto reparse = [](const fs::path& p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    };
    return read_archive_journal(u8(api_path(KILN_PATH_KILN)), fs::path(exe).stem(), reparse, why);
}

// Kiln's hosted ShroudForge's change journal of its pass (archive_journal.h read_hosted_journal): <game>/<exe stem>
// .kfc.change-journal.json, only from the game folder itself (neither it nor the game folder a link or another reparse
// point), bound to the SHA-256 of the live <exe stem>.kfc (hashed only when there is a journal: about 9 MB).
// Its text alone (Env::archive_journal_text: effect replay's check that nothing changed, no hash of the <stem>.kfc).
std::optional<std::string> hosted_journal_text(std::string* why) {
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) return *why = "the game's file name is not known", std::nullopt;
    const std::string game = api_path(KILN_PATH_GAME);
    if (game.empty()) return *why = "the game folder is not known", std::nullopt;
    const auto reparse = [](const fs::path& p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    };
    return read_hosted_journal(u8(game), fs::path(exe).stem(), reparse, why);
}

std::optional<std::string> hosted_journal(std::string* generation, std::string* why) {
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) return *why = "the game's file name is not known", std::nullopt;
    const std::string game = api_path(KILN_PATH_GAME);
    if (game.empty()) return *why = "the game folder is not known", std::nullopt;
    const auto reparse = [](const fs::path& p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    };
    const fs::path stem = fs::path(exe).stem();
    auto text = read_hosted_journal(u8(game), stem, reparse, why);
    if (!text) return std::nullopt;
    if (!hosted_generation(u8(game), stem, reparse, generation, why)) return std::nullopt;
    return text;
}

// The drift probe's suspects (drift.h): the hook map's foreign modules and hosted ShroudForge. Once per world, no lock held.
std::vector<std::string> drift_suspects_now() {
    bool hosted = false;
    if (const auto* t = g_api ? static_cast<const KilnLaunchApi*>(g_api->service(KilnStr{KILN_LAUNCH_SERVICE, sizeof(KILN_LAUNCH_SERVICE) - 1}, KILN_LAUNCH_VERSION)) : nullptr;
        t && t->header.size >= offsetof(KilnLaunchApi, status) + sizeof(void*) && t->status) {
        KilnLaunchStatus st{};
        st.size = sizeof st;
        hosted = t->status(&st) == KILN_OK && (st.backend == KILN_LAUNCH_BACKEND_HOSTED || st.backend == KILN_LAUNCH_BACKEND_INSTALLED);
    }
    json map;
    const auto* hooks = g_api ? static_cast<const KilnHooksApi*>(g_api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 1)) : nullptr;
    if (hooks && hooks->header.size >= offsetof(KilnHooksApi, map_json) + sizeof(void*) && hooks->map_json) {
        size_t len = 0;
        hooks->map_json(nullptr, 0, &len);
        if (len > 0 && len < (size_t{64} << 20)) {
            std::string text(len + 1, '\0');
            size_t got = 0;
            if (hooks->map_json(text.data(), text.size(), &got) == KILN_OK) {
                text.resize(std::min(got, len));
                map = json::parse(text, nullptr, false);
            }
        }
    }
    return drift_suspects(map, hosted);
}

// sfi R3: kiln.assets' run-time write records (loaded_write_records, since 0.2.0-dev.32), each placed where its resource's
// bytes live now (resource_data), for the live back-end's run-time writer rows (runtime_writes.h). Asked under the store's
// lock: both members copy under kiln.assets' own locks and call nothing back. An older kiln.assets: none.
std::vector<RuntimeWrite> runtime_writes_now() {
    const auto* a = g_api ? static_cast<const KilnAssetsApi*>(g_api->service(KilnStr{KILN_ASSETS_SERVICE, sizeof(KILN_ASSETS_SERVICE) - 1}, 1))
                          : nullptr;
    if (!a || a->header.size < offsetof(KilnAssetsApi, loaded_write_records) + sizeof(void*) || !a->loaded_write_records ||
        !a->resource_data)
        return {};
    std::vector<KilnLoadedWriteRecord> records;
    size_t n = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const KilnResult rc = a->loaded_write_records(records.data(), sizeof(KilnLoadedWriteRecord), records.size(), &n);
        if (rc == KILN_OK) {
            records.resize(n);
            return place_runtime_writes(records, [a](const KilnAssetKey& key, uintptr_t* at, size_t* len) {
                const void* p = nullptr;
                if (a->resource_data(&key, &p, len) != KILN_OK || !p) return false;
                *at = reinterpret_cast<uintptr_t>(p);
                return true;
            });
        }
        if (rc != KILN_ERR_BUFFER_TOO_SMALL || n > KILN_LOADED_WRITE_PLACES) return {};
        records.resize(n + 16);  // a few more may come before the next call
    }
    return {};
}

// kiln.assets' registry generation (kiln.internal.assets v1, the same build): 0 without one
uint64_t assets_generation() {
    static std::atomic<const KilnAssetsInternalApi*> table{nullptr};
    static std::atomic<bool> looked{false};  // looked up once (the services are loaded before the first tick and report)
    if (!looked.exchange(true) && g_api) {
        const auto* x = static_cast<const KilnAssetsInternalApi*>(
            g_api->service(KilnStr{KILN_ASSETS_INTERNAL_SERVICE, sizeof(KILN_ASSETS_INTERNAL_SERVICE) - 1}, KILN_ASSETS_INTERNAL_VERSION));
        if (x && x->header.version == KILN_ASSETS_INTERNAL_VERSION && x->header.size >= sizeof(KilnAssetsInternalApi) && x->registry_generation)
            table.store(x);
    }
    const KilnAssetsInternalApi* t = table.load();
    return t ? t->registry_generation() : 0;
}

// The Gate's asset registry (DESIGN 6.1, decision 14; kiln.assets is its binder): kiln.assets' registry_json (every asset with a
// layer, its layers with their owners, the served one, the conflicts) as registry.json's top-level "assets" member, so the one
// report names who layers each asset (G14's Conflicts views read it there). Spliced into the stage's text before its last
// brace, never parsed: the report can be megabytes. An older kiln.assets (no registry_json) or an answer that is no JSON
// object leaves the report as it is. *generation: the registry's generation the rows are of (read before them).
std::string with_assets_section(const std::string& text, uint64_t* generation) {
    *generation = assets_generation();
    const auto* a = g_api ? static_cast<const KilnAssetsApi*>(g_api->service(KilnStr{KILN_ASSETS_SERVICE, sizeof(KILN_ASSETS_SERVICE) - 1}, 1))
                          : nullptr;
    if (!a || a->header.size < offsetof(KilnAssetsApi, registry_json) + sizeof(void*) || !a->registry_json) return text;
    std::string rows;
    size_t n = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        rows.resize(n + 1);
        const KilnResult rc = a->registry_json(rows.data(), rows.size(), &n);
        if (rc == KILN_OK) {
            rows.resize(n);
            break;
        }
        if (rc != KILN_ERR_BUFFER_TOO_SMALL || n > (size_t{256} << 20)) return text;
        rows.clear();
    }
    return assets_section::splice(text, rows);
}

// A text member of a Kiln table (report_json's form: buf, cap, out_len), read whole; false: not there, an error, or past 64 MiB.
bool table_text(KilnResult(KILN_CALL* fn)(char*, size_t, size_t*), std::string* out) {
    if (!fn) return false;
    size_t n = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        out->resize(n + 1);
        const KilnResult rc = fn(out->data(), out->size(), &n);
        if (rc == KILN_OK) return out->resize(n), true;
        if (rc != KILN_ERR_BUFFER_TOO_SMALL || n > (size_t{64} << 20)) return false;
    }
    return false;
}

// The Gate's members of registry.json (report.h gate_members; G14, DESIGN 7.1): kiln.gate's report, kiln.gate.actions'
// records and the declared registries' report, as they are now. A core without kiln.gate: no gate members (declared ones
// still). Called on the report writer's thread (and the thread that writes a report): never on the tick.
registry::json gate_members_now() {
    registry::GateInputs in;
    in.written = utc_now();
    if (g_api) {
        const auto* g = static_cast<const KilnGateApi*>(g_api->service(KilnStr{KILN_GATE_SERVICE, sizeof(KILN_GATE_SERVICE) - 1}, KILN_GATE_VERSION));
        std::string text;
        if (g && g->header.size >= offsetof(KilnGateApi, report_json) + sizeof(void*) && table_text(g->report_json, &text)) {
            in.gate = registry::json::parse(text, nullptr, false);
            if (in.gate.is_discarded() || !in.gate.is_object()) in.gate = nullptr;
        }
        const auto* a = static_cast<const KilnGateActionsApi*>(
            g_api->service(KilnStr{KILN_GATE_ACTIONS_SERVICE, sizeof(KILN_GATE_ACTIONS_SERVICE) - 1}, KILN_GATE_ACTIONS_VERSION));
        if (in.gate.is_object() && a && a->header.size >= offsetof(KilnGateActionsApi, records_json) + sizeof(void*) && table_text(a->records_json, &text)) {
            in.actions = registry::json::parse(text, nullptr, false);
            if (in.actions.is_discarded() || !in.actions.is_object()) in.actions = nullptr;
        }
    }
    in.declared = declared::host().report_json();
    return registry::gate_members(in);
}

// registry.json, one writer at a time (the stage's reports, under its own write lock, and the asset registry's and the Gate's
// rewrites below), each with the asset registry and the Gate's members spliced in, the asset generation and the Gate
// members' key noted (assets_section.h Refresh; report.h GateRefresh, gate_report_tick). stage: the stage's text (shared: a
// Gate refresh writes the file again from the one it got, never a copy); members, key: the Gate's members already read and
// their key (a refresh's), else read now.
std::mutex g_report_file_mu;
std::mutex g_assets_refresh_mu;
assets_section::Refresh g_assets_refresh;  // under g_assets_refresh_mu
std::mutex g_gate_refresh_mu;
registry::GateRefresh g_gate_refresh;  // under g_gate_refresh_mu: the stage text the file got and its members' key
bool write_registry_json(std::shared_ptr<const std::string> stage, const registry::json* members = nullptr, const std::string* key = nullptr) {
    uint64_t gen = 0;
    const registry::json gate = members ? *members : gate_members_now();
    const std::string doc = registry::fit_report_names(registry::splice_members(with_assets_section(*stage, &gen), gate));
    std::string in_file = key ? *key : registry::gate_members_key(gate);
    std::lock_guard l(g_report_file_mu);
    if (!write_whole(u8(api_path(KILN_PATH_STATE)) / u8"registry.json", doc)) return false;
    {
        std::lock_guard r(g_assets_refresh_mu);
        g_assets_refresh.written(gen);
    }
    std::lock_guard r(g_gate_refresh_mu);
    g_gate_refresh.written(std::move(stage), std::move(in_file));
    return true;
}
bool write_registry_json(const std::string& text) { return write_registry_json(std::make_shared<const std::string>(text)); }

// kiln.registry set_names (kiln_registry.h, dev.32): the process's one names callback and its owner, copied out under the lock and
// called outside it (report_name, on the report writer thread).
struct NamesFn {
    KilnOwner owner = 0;
    KilnRegistryNameFn fn = nullptr;
    void* user = nullptr;
};
std::mutex g_names_mu;
NamesFn g_names;
bool owner_alive_now(uint64_t owner) {
    const auto* table = owners();
    uint32_t grants = 0;
    return table && table->header.size >= offsetof(KilnOwnersInternalApi, grants) + sizeof(table->grants) && table->grants &&
           table->grants(owner, &grants) == KILN_OK;
}
bool report_name(const std::string& registry, const std::string& id, std::string* name, std::string* source);  // the C tables

Env make_env() {
    Env e;
    KilnBuildInfo bi{};
    bi.size = sizeof bi;
    if (g_api && g_api->build_info && g_api->build_info(&bi) == KILN_OK) {
        e.exe_sha256 = bi.exe_sha256;
        e.side = bi.side == KILN_SIDE_CLIENT ? "client" : "server";
        if (bi.kiln_version.ptr) e.kiln_version.assign(bi.kiln_version.ptr, bi.kiln_version.len);
    }
    e.owner_alive = &owner_alive_now;
    e.names = &report_name;  // state/registry.json's names (dev.32): kiln.registry set_names' callback
    e.prepare_live = true;
    e.owner_gone = &registry_live_owner_gone;
    e.pid = GetCurrentProcessId();
    e.now = &utc_now;
    e.build = kiln_build_stamp();  // this DLL's own build (cmake/kiln_build_stamp.cpp): part of the plan cache's key
    {
        const registry::ArchiveBase a = archive_writer();
        e.writer = a.writer;
        e.archive = a.archive;
        // hosted or installed ShroudForge has the start (kiln-eml stood aside, or is not installed): Kiln's hosted ShroudForge
        // keeps the journal of its pass beside its record (a player's own installed copy keeps none; a hosted record names
        // its packages only while the <stem>.kfc it is bound to is the live one)
        const std::string backend = launch_backend();
        const bool sf = a.writer == "shroudforge-hosted" || a.writer == "shroudforge-installed" ||
                        ((backend == "hosted" || backend == "installed") && a.writer == "none");
        e.archive_journal = sf ? &hosted_journal : &archive_journal;
        e.archive_journal_writer = sf ? "shroudforge" : "kiln-eml";
        if (sf) e.archive_journal_text = &hosted_journal_text;
    }
    e.source = [](std::string* why) -> std::unique_ptr<model::Source> {
        kiln::boot_view::LiveView& v = live_view();
        v.restart(); // each owned source is a new read generation; the prior stage/ledger source may be released
        pristine_view().restart();
        if (!v.ready(why)) return nullptr;
        return model::live_source(pristine_view(), [](uint32_t type, std::vector<KilnAssetKey>* out) {
            const KilnAssetsApi* a = assets();
            if (!a) return false;
            size_t n = 0;
            if (a->resource_list(type, nullptr, 0, &n) != KILN_OK && n == 0) return n == 0;
            out->resize(n);
            size_t got = 0;
            if (a->resource_list(type, out->data(), out->size(), &got) != KILN_OK) return false;
            out->resize(std::min(got, out->size()));
            // kiln#198: a drop table kiln.assets serves as new is a mod's added entry (an earlier start of the process put it), never a
            // game table of the base
            if (type == kDropTableResourceType)
                std::erase_if(*out, [a](const KilnAssetKey& k) { return !drop_table_listed(a, k); });
            return true;
        });
    };
    const std::string side = e.side, exe = e.exe_sha256;
    e.regmap = [side, exe](map::RegMap* out, std::vector<std::string>* errs) {
        // the active build pack's regmap record stands in when it ranks the same or better (regmap.h record_rank)
        const std::string pack = api_path(KILN_PATH_PACK);
        const bool ok = map::load_dir(api_path(KILN_PATH_KILN) + "\\regmap", side, exe, pack.empty() ? std::string() : pack + "\\regmap", out, errs);
        // review of G4: a Gate mod's data pack buffs and skills sections are lowered to the Kiln fields their members are one to
        // one on this map (the stage's registry_sections and each world's packs read the same); before it, they stay rules
        if (ok) {
            auto rm = std::make_shared<const map::RegMap>(*out);
            packs_set_field_of([rm](const std::string& reg, const std::string& path, const json& v, std::string* field, json* kiln, std::string* why) {
                return registry_one_to_one(*rm, registry_schema(), reg, path, v, field, kiln, why);
            });
        }
        return ok;
    };
    const auto* caps = g_api && g_api->service ? static_cast<const KilnCapsApi*>(
        g_api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, KILN_CAPS_VERSION)) : nullptr;
    if (caps && caps->header.size >= offsetof(KilnCapsApi, report) + sizeof(caps->report) && caps->report) {
        e.report_cap = [caps, owner = g_owner](const std::string& name, uint32_t state, uint32_t reason, const std::string& detail) {
            return caps->report(owner, KilnStr{name.data(), name.size()}, state, reason, KilnStr{detail.data(), detail.size()});
        };
    }
    e.folders = [] {
        std::vector<std::pair<std::string, std::string>> out;
        for (const fs::path& dir : mod_folder_list()) {
            const std::string id = kiln::boot::mod_id_of(dir);
            if (!id.empty()) out.emplace_back(id, version_of(dir));
        }
        return out;
    };
    // the Gate (DESIGN 3.3): without Kiln.Host's order, each mod's generation from its own kiln.mod.json (signals 1-3)
    e.folder_generations = [] {
        std::map<std::string, uint8_t> out;
        for (const fs::path& dir : mod_folder_list()) {
            const std::string id = kiln::boot::mod_id_of(dir);
            if (id.empty()) continue;
            if (const auto text = read_whole(dir / L"kiln.mod.json"); text && registry::gate::manifest_generation(*text) == 1) out[id] = 1;
        }
        return out;
    };
    // the data sections as kiln.content's packs read them (packs.cpp registry_sections over the enabled mods' pack files)
    e.data = [](const Schema& schema) {
        std::vector<Env::DataFile> out;
        std::string signature;
        for (RegistrySection& s : registry_sections(discover_packs(&signature), schema))
            out.push_back({s.mod, s.version, s.rel, std::move(s.batches), std::move(s.refused), s.error, s.side});
        return out;
    };
    e.write_report = [](const std::string& text) { return write_registry_json(text); };
    // a live report's JSON and file on a thread of its own, never on the world tick (owner 11-26)
    e.post_report = [](std::function<void()> fn) { report_writer().post(std::move(fn)); };
    e.post_plan = [](std::function<void()> fn) { report_writer().post(std::move(fn), ReportWriter::Job::Plan); };
    e.post_work = [](std::function<void()> fn) { base_worker().post(std::move(fn), ReportWriter::Job::Base); };
    // 0.2.0-dev.32.17: a read on a thread that steps a world never waits for the deferred base (stage.h Env.on_world_thread)
    e.on_world_thread = [] {
        if (!g_api || !g_api->on_world_thread) return false;
        for (uint32_t kind = 0; kind < KILN_WORLD_KINDS; ++kind)
            if (g_api->on_world_thread(kind)) return true;
        return false;
    };
    e.warm_views = [] { base_worker().post([] { views::warm_catalog(); }, ReportWriter::Job::Views); };  // review of J1d
    e.write_data = [](const std::string& rel, const std::string& text) { return write_whole(data_root() / u8(rel), text); };
    e.read_data = [](const std::string& rel) { return read_whole(data_root() / u8(rel)); };
    e.data_exists = [](const std::string& rel) {
        std::error_code ec;
        return fs::is_regular_file(data_root() / u8(rel), ec);
    };
    // the plans' pruning (registry-fixes item 6): the regular files of a data folder with their last write, and removing one
    e.list_data = [](const std::string& rel) {
        std::vector<Env::DataEntry> out;
        std::error_code ec;
        for (auto it = fs::directory_iterator(data_root() / u8(rel), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code fe;
            if (!it->is_regular_file(fe) || it->is_symlink(fe)) continue;
            const auto when = fs::last_write_time(it->path(), fe);
            if (fe) continue;
            const std::u8string name = it->path().filename().u8string();
            out.push_back({std::string(name.begin(), name.end()), static_cast<int64_t>(when.time_since_epoch().count())});
        }
        return out;
    };
    e.remove_data = [](const std::string& rel) {
        std::error_code ec;
        return fs::remove(data_root() / u8(rel), ec) && !ec;
    };
    e.entry_support = &nc_registry_supports;
    e.stack_guard = [](std::string* why) { return guard_set(true, why); };
    e.level_guard = [](std::string* why) { return level_guard_set(true, why); };
    e.log = [](int level, const std::string& line) {
        if (level >= 2) LOGE("%s", line.c_str());
        else if (level == 1) LOGW("%s", line.c_str());
        else if (level < 0) LOGD("%s", line.c_str());
        else LOGI("%s", line.c_str());
    };
    return e;
}

// The lab's registry proof (proof.h): nothing at all without <data>/content/registry/proof/request.json (one lookup). With
// it, the proof reads the base before the stage runs and before any patch of this start is written (a view that is not
// open is opened for it and released again; the stage then opens its own read generation).
void lab_proof() {
    proof::Env e;
    e.read_data = [](const std::string& rel) { return read_whole(data_root() / u8(rel)); };
    e.exists = [](const std::string& rel) {
        std::error_code ec;
        return fs::is_regular_file(data_root() / u8(rel), ec);
    };
    if (!proof::requested(e)) return;
    Env s = make_env();
    e.write_data = s.write_data;
    e.regmap = s.regmap;
    e.log = s.log;
    e.source = s.source;
    e.side = s.side, e.exe_sha256 = s.exe_sha256, e.writer = s.writer;
    e.schema = &registry_schema();
    // open the view only when it is not open yet, and release it again only then
    kiln::boot_view::LiveView& v = live_view();
    std::string closed;
    const bool reopened = !v.ready(&closed);
    if (reopened) v.restart();
    e.bytes = [&v](const KilnAssetKey& key, std::vector<uint8_t>* out, std::string* why) {
        std::string b;
        if (v.bytes(key, size_t{256} << 20, &b, why) != KILN_OK) return false;
        out->assign(b.begin(), b.end());
        return true;
    };
    e.common_files = [] {
        std::vector<std::pair<std::string, std::string>> out;
        std::error_code ec;
        for (const auto& f : fs::directory_iterator(u8(api_path(KILN_PATH_KILN)) / u8"regmap" / u8"common", ec))
            if (f.path().extension() == L".json")
                if (auto t = read_whole(f.path())) out.emplace_back(f.path().filename().string(), std::move(*t));
        return out;
    };
    proof::run(e);
    if (reopened) v.release();
}

// ---- the C tables ----
#if defined(_MSC_VER) || defined(__clang__) && defined(_WIN32)
// A mod's native callback, guarded: a fault inside it is caught (only plain data in this frame).
bool guarded_stage(KilnRegistryStageFn fn, const KilnRegistryStageInfo* info, void* user) {
    __try {
        fn(info, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guarded_ready(KilnRegistryReadyFn fn, const KilnRegistryReady* r, void* user) {
    __try {
        fn(r, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guarded_name(KilnRegistryNameFn fn, KilnStr reg, KilnStr id, char* buf, size_t cap, size_t* len, uint32_t* source, void* user, KilnResult* rc) {
    __try {
        *rc = fn(reg, id, buf, cap, len, source, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
#else
bool guarded_stage(KilnRegistryStageFn fn, const KilnRegistryStageInfo* info, void* user) { return fn(info, user), true; }
bool guarded_ready(KilnRegistryReadyFn fn, const KilnRegistryReady* r, void* user) { return fn(r, user), true; }
bool guarded_name(KilnRegistryNameFn fn, KilnStr reg, KilnStr id, char* buf, size_t cap, size_t* len, uint32_t* source, void* user, KilnResult* rc) {
    return *rc = fn(reg, id, buf, cap, len, source, user), true;
}
#endif

// An entry's name for state/registry.json (Env::names, report.h add_names): set_names' callback, if its owner is still there.
// A revoked owner's callback and one that faulted are removed (the rows after it have no name; kiln.log says so once).
bool report_name(const std::string& registry, const std::string& id, std::string* name, std::string* source) {
    NamesFn n;
    {
        std::lock_guard l(g_names_mu);
        n = g_names;
    }
    if (!n.fn) return false;
    const auto drop = [&n] {
        std::lock_guard l(g_names_mu);
        if (g_names.owner == n.owner && g_names.fn == n.fn && g_names.user == n.user) g_names = {};
    };
    if (!owner_alive_now(n.owner)) return drop(), false;
    char buf[KILN_REGISTRY_NAME_MAX + 1]{};
    size_t len = 0;
    uint32_t src = UINT32_MAX;
    KilnResult rc = KILN_ERR_UNAVAILABLE;
    if (!guarded_name(n.fn, KilnStr{registry.data(), registry.size()}, KilnStr{id.data(), id.size()}, buf, sizeof buf, &len, &src, n.user, &rc)) {
        drop();
        LOGW("registry: the names callback of owner %llu faulted: registry.json's rows have no names until one is set again",
             static_cast<unsigned long long>(n.owner));
        return false;
    }
    const char* word = registry::name_source_word(src);
    if (rc != KILN_OK || !word || !registry::complete_name(buf, sizeof buf, len)) return false;
    name->assign(buf, len);
    *source = word;
    return true;
}

// The mod id Kiln binds an owner to (kiln_registry.h "Mods"): the core's id of the owner (kiln.internal.owners) without its
// kind prefix ("mod:", "native:", ...), folded to lower case. Empty: no such owner, or an id that is no mod id.
std::string bound_mod(KilnOwner owner, bool* revoked = nullptr) {
    if (revoked) *revoked = false;
    const auto* t = owners();
    if (!t || t->header.version < 2 || t->header.size < offsetof(KilnOwnersInternalApi, owner_id) + sizeof(void*) || !t->owner_id) return {};  // v2: owner_id
    char buf[256];
    size_t len = 0;
    const KilnResult rc = t->owner_id(owner, buf, sizeof buf, &len);
    if ((rc == KILN_ERR_REVOKED || rc == KILN_ERR_NOT_FOUND) && revoked) *revoked = true;  // revoked, or never made
    if (rc != KILN_OK) return {};
    std::string id(buf, len);
    if (const size_t colon = id.find(':'); colon != std::string::npos) id = id.substr(colon + 1);
    for (char& c : id)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    std::string err;
    return mod_id_ok(id, &err) ? id : std::string();
}

// The core's id of an owner as it keeps it ("emf:big_stacks", "mod:bigstacks"), for a code writer's row in registry.json
// (registry_live.cpp name_code_writer). Empty: no such owner (revoked or never made), or an id that is not plain text.
std::string owner_text(KilnOwner owner) {
    const auto* t = owners();
    if (!owner || !t || t->header.version < 2 || t->header.size < offsetof(KilnOwnersInternalApi, owner_id) + sizeof(void*) || !t->owner_id) return {};
    char buf[128];
    size_t len = 0;
    if (t->owner_id(owner, buf, sizeof buf, &len) != KILN_OK || len == 0 || len >= sizeof buf) return {};
    for (size_t i = 0; i < len; ++i)
        if (static_cast<unsigned char>(buf[i]) < 0x20 || buf[i] == 0x7f) return {};
    return std::string(buf, len);
}

KilnResult KILN_CALL t_status(KilnRegistryStatus* out) {
    if (!out || out->size < KILN_REGISTRY_STATUS_SIZE_V1) return KILN_ERR_INVALID_ARGUMENT;
    const Runner::Counts c = runner().counts();
    StatusValues v;
    v.phase = static_cast<uint32_t>(runner().phase());
    v.generation = runner().generation();
    v.edits = c.edits, v.refused = c.refused, v.conflicts = c.conflicts;
    v.flags = c.failed ? KILN_REGISTRY_STATUS_FAILED : 0;
    if (runner().preparing()) v.flags |= KILN_REGISTRY_STATUS_PREPARING;  // 0.2.0-dev.32.17
    v.report = runner().report_number();
    return fill_status(out, v);  // a v1 caller's 40 bytes, never more (status_fill.h)
}
KilnResult KILN_CALL t_schema(char* buf, size_t cap, size_t* out_len) { return copy_out(runner().schema_json(), buf, cap, out_len); }
KilnResult KILN_CALL t_field_info(KilnStr q, KilnRegistryFieldInfo* out) {
    if (!out || out->size < 192 || !str_ok(q, 1024)) return KILN_ERR_INVALID_ARGUMENT;
    Runner::FieldInfo fi;
    if (!runner().field_info(str(q), &fi)) return KILN_ERR_NOT_FOUND;
    out->size = 192;
    out->applies = fi.applies, out->mapping = fi.mapping, out->type = fi.type;
    out->flags = fi.read_only ? KILN_REGISTRY_FIELD_READ_ONLY : 0;
    out->reserved = 0;
    const size_t n = std::min(fi.reason.size(), sizeof out->reason - 1);
    std::memcpy(out->reason, fi.reason.data(), n);
    out->reason[n] = 0;
    return KILN_OK;
}
KilnResult KILN_CALL t_subscribe_stage(KilnOwner owner, KilnRegistryStageFn fn, void* user, KilnHandle* out) {
    if (!owner || !fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    bool revoked = false;
    const std::string m = bound_mod(owner, &revoked);
    if (revoked) return KILN_ERR_REVOKED;
    if (m.empty()) {
        LOGW("registry: owner %llu has no mod id Kiln can bind it to: its stage callback is refused", static_cast<unsigned long long>(owner));
        return KILN_ERR_INVALID_ARGUMENT;
    }
    return runner().subscribe_stage(owner, m, [fn, user, m](Stage s, const View&) {
        KilnRegistryStageInfo info{};
        info.size = sizeof info;
        info.stage = s == Stage::Add ? KILN_REGISTRY_PHASE_ADD : s == Stage::Alter ? KILN_REGISTRY_PHASE_ALTER : KILN_REGISTRY_PHASE_FINAL;
        info.mod = KilnStr{m.data(), m.size()};
        return guarded_stage(fn, &info, user);
    }, out);
}
KilnResult KILN_CALL t_submit(KilnOwner owner, KilnStr ir, KilnRegistrySubmitResult* out, char* report, size_t cap, size_t* out_len) {
    if (!owner || !str_ok(ir, KILN_REGISTRY_MAX_IR_BYTES) || (out && out->size < 16) || (!report && cap)) return KILN_ERR_INVALID_ARGUMENT;
    uint32_t acc = 0, ref = 0;
    std::string rep;
    bool revoked = false;
    const std::string m = bound_mod(owner, &revoked);
    if (revoked) {  // kiln_registry.h: a revoked owner is KILN_ERR_REVOKED
        if (out) out->size = 16, out->accepted = 0, out->refused = 0, out->reserved = 0;
        report_out("{\"accepted\":0,\"refused\":[],\"error\":\"the owner is revoked\"}", report, cap, out_len);
        return KILN_ERR_REVOKED;
    }
    const KilnResult rc = runner().submit(owner, m, str(ir), &acc, &ref, &rep);
    if (out) out->size = 16, out->accepted = acc, out->refused = ref, out->reserved = 0;
    report_out(rep, report, cap, out_len);
    return rc;
}
KilnResult KILN_CALL t_read(uint32_t view, KilnStr reg, KilnStr id, KilnStr field, char* buf, size_t cap, size_t* out_len) {
    if (!str_ok(reg, 1024) || !str_ok(id, 1024) || !str_ok(field, 1024)) return KILN_ERR_INVALID_ARGUMENT;
    std::string text;
    const KilnResult rc = runner().read(view, str(reg), str(id), str(field), &text);
    return rc == KILN_OK ? copy_out(text, buf, cap, out_len) : rc;
}
KilnResult KILN_CALL t_select(uint32_t view, KilnStr reg, KilnStr sel, char* buf, size_t cap, size_t* out_len) {
    if (!str_ok(reg, 1024) || !str_ok(sel, KILN_REGISTRY_MAX_IR_BYTES)) return KILN_ERR_INVALID_ARGUMENT;
    std::string text;
    const KilnResult rc = runner().select(view, str(reg), str(sel), &text);
    return rc == KILN_OK ? copy_out(text, buf, cap, out_len) : rc;
}
KilnResult KILN_CALL t_report(char* buf, size_t cap, size_t* out_len) {
    std::string text;
    const KilnResult rc = runner().report_json(&text);
    return rc == KILN_OK ? copy_out(text, buf, cap, out_len) : rc;
}
KilnResult KILN_CALL t_subscribe_ready(KilnOwner owner, KilnRegistryReadyFn fn, void* user, KilnHandle* out) {
    if (!owner || !fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    return runner().subscribe_ready(owner, [fn, user](Phase p, uint64_t gen) {
        KilnRegistryReady r{};
        r.size = sizeof r;
        r.phase = static_cast<uint32_t>(p);
        r.generation = gen;
        r.world = KILN_WORLD_KINDS;
        return guarded_ready(fn, &r, user);
    }, out);
}
KilnResult KILN_CALL t_unsubscribe(KilnHandle h) { return runner().unsubscribe(h); }
KilnResult KILN_CALL t_set_names(KilnOwner owner, KilnRegistryNameFn fn, void* user) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    if (!owner_alive_now(owner)) return KILN_ERR_REVOKED;
    std::lock_guard l(g_names_mu);
    if (!fn) {
        if (g_names.owner != owner) return KILN_ERR_NOT_FOUND;  // only the owner that set it clears it
        g_names = {};
        return KILN_OK;
    }
    g_names = {owner, fn, user};
    return KILN_OK;
}

const KilnRegistryApi kTable = {
    {sizeof(KilnRegistryApi), KILN_REGISTRY_VERSION},
    &t_status, &t_schema, &t_field_info, &t_subscribe_stage, &t_submit, &t_read, &t_select, &t_report, &t_subscribe_ready, &t_unsubscribe,
    &t_set_names,  // since 0.2.0-dev.32 (96 bytes)
};

// The Gate (DESIGN 3.3): the same order, with each mod's generation, for the Gate's owner table (kiln.internal.gate
// set_mod_order), so the stage, the store's bands and the Gate's turn agree. A core without the Gate: nothing to hand on.
void gate_set_mod_order(const std::string& order) {
    const auto* t = g_api ? static_cast<const KilnGateInternalApi*>(g_api->service(
                                KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof(KILN_GATE_INTERNAL_SERVICE) - 1}, KILN_GATE_INTERNAL_VERSION))
                          : nullptr;
    if (!t || t->header.version != KILN_GATE_INTERNAL_VERSION ||
        t->header.size < offsetof(KilnGateInternalApi, set_mod_order) + sizeof(t->set_mod_order) || !t->set_mod_order)
        return;
    const std::string rows = registry::gate::gate_mod_order(order);
    if (rows.empty()) return;
    const KilnResult rc = t->set_mod_order(KilnStr{rows.data(), rows.size()});
    if (rc != KILN_OK) LOGW("registry: the Gate did not take the load order's generations (rc %d)", static_cast<int>(rc));
}

// v4 (review of G2, the review of G1a's "What G2 must change"): Kiln.Host's hot reload of a mod, its begin and end, handed on to
// the Gate (kiln.internal.gate mod_reload), so a reload slower than one Gate turn is not taken for an unload. The relay keeps the
// managed host's view of the core as it is (no binder table for it, api.cpp unchanged): this is the one Gate call it needs.
KilnResult KILN_CALL h_gate_reload(KilnStr mod, uint32_t phase) {
    if (!str_ok(mod, 256) || mod.len == 0 || (phase != KILN_REGISTRY_GATE_RELOAD_BEGIN && phase != KILN_REGISTRY_GATE_RELOAD_END))
        return KILN_ERR_INVALID_ARGUMENT;
    static_assert(KILN_REGISTRY_GATE_RELOAD_BEGIN == KILN_GATE_RELOAD_BEGIN && KILN_REGISTRY_GATE_RELOAD_END == KILN_GATE_RELOAD_END,
                  "kiln.internal.registry's reload phases are kiln.internal.gate's");
    const auto* t = g_api ? static_cast<const KilnGateInternalApi*>(g_api->service(
                                KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof(KILN_GATE_INTERNAL_SERVICE) - 1}, KILN_GATE_INTERNAL_VERSION))
                          : nullptr;
    if (!t || t->header.version != KILN_GATE_INTERNAL_VERSION ||
        t->header.size < offsetof(KilnGateInternalApi, mod_reload) + sizeof(t->mod_reload) || !t->mod_reload)
        return KILN_ERR_UNAVAILABLE;
    const KilnResult rc = t->mod_reload(mod, phase);
    if (rc == KILN_OK)
        LOGI("registry: the Gate holds mod %.*s's live values through its reload (%s)", static_cast<int>(mod.len), mod.ptr,
             phase == KILN_REGISTRY_GATE_RELOAD_BEGIN ? "the reload begins" : "the reload ended: what its new copy did not take again goes one turn later");
    else LOGW("registry: the Gate did not take the %s of mod %.*s's reload (rc %d)", phase == KILN_REGISTRY_GATE_RELOAD_BEGIN ? "begin" : "end",
                           static_cast<int>(mod.len), mod.ptr, static_cast<int>(rc));
    return rc;
}

KilnResult KILN_CALL h_set_order(KilnStr order) {
    if (!str_ok(order, KILN_REGISTRY_MAX_IR_BYTES)) return KILN_ERR_INVALID_ARGUMENT;
    const KilnResult rc = runner().set_order(str(order));
    if (rc == KILN_OK) LOGI("registry: Kiln.Host gave the runtime load order (the stage runs mods in it)");
    if (rc == KILN_OK) gate_set_mod_order(str(order));
    return rc;
}
KilnResult KILN_CALL h_set_mode(uint32_t mode) { return runner().set_mode(mode); }
KilnResult KILN_CALL h_read_pass(KilnOwner owner, KilnStr reg, KilnStr id, KilnStr field, char* buf, size_t cap, size_t* len) {
    if (!str_ok(reg, 1024) || !str_ok(id, 1024) || !str_ok(field, 1024) || (!buf && cap)) return KILN_ERR_INVALID_ARGUMENT;
    std::string mod;
    const KilnResult own = bound_owner(owner, &mod);
    if (own != KILN_OK) return own;
    std::string text;
    const KilnResult rc = registry_live_read(str(reg), str(id), str(field), &text, mod);
    return rc == KILN_OK ? copy_out(text, buf, cap, len) : rc;
}
// v3 (dev.32 LOOT-2): Registry.Reauthor's turn prepared off the world tick (registry_live.h).
uint64_t KILN_CALL h_epoch() { return registry_live_epoch(); }
KilnResult KILN_CALL h_read_pass_in(KilnOwner owner, uint64_t world, KilnStr reg, KilnStr id, KilnStr field, char* buf, size_t cap, size_t* len) {
    if (!world || !str_ok(reg, 1024) || !str_ok(id, 1024) || !str_ok(field, 1024) || (!buf && cap)) return KILN_ERR_INVALID_ARGUMENT;
    std::string mod;
    const KilnResult own = bound_owner(owner, &mod);
    if (own != KILN_OK) return own;
    std::string text;
    const KilnResult rc = registry_live_read(str(reg), str(id), str(field), &text, mod, world);
    return rc == KILN_OK ? copy_out(text, buf, cap, len) : rc;
}
KilnResult KILN_CALL h_prepare(const KilnRegistryPassCall* calls, size_t call_count, const KilnRegistryTurnItem* replaced, size_t replaced_count,
                               uint64_t epoch, uint64_t* ticket, uint32_t* stale) {
    if (!ticket || !stale || (!calls && call_count) || (!replaced && replaced_count) || call_count > 64 || replaced_count > 1024) return KILN_ERR_INVALID_ARGUMENT;
    std::vector<RegistryLiveCall> in;
    for (size_t i = 0; i < call_count; ++i) {
        RegistryLiveCall c;
        if (!str_ok(calls[i].ir, KILN_REGISTRY_MAX_IR_BYTES)) return KILN_ERR_INVALID_ARGUMENT;
        if (const KilnResult own = bound_owner(calls[i].owner, &c.mod); own != KILN_OK) return own;
        c.owner = calls[i].owner, c.point = calls[i].point, c.ir = str(calls[i].ir);
        in.push_back(std::move(c));
    }
    std::vector<std::pair<KilnOwner, uint64_t>> out;
    for (size_t i = 0; i < replaced_count; ++i) {
        if (const KilnResult own = bound_owner(replaced[i].owner); own != KILN_OK) return own;
        out.emplace_back(replaced[i].owner, replaced[i].handle);
    }
    return registry_live_prepare(in, out, epoch, ticket, stale);
}
void result_out(const RegistryLiveReply& reply, KilnRegistryLiveResult* out) {  // live_table.cpp's live_out
    std::memset(out, 0, sizeof(*out)); out->size = sizeof(*out);
    out->outcome = static_cast<uint32_t>(reply.outcome); out->accepted = reply.accepted;
    out->refused = reply.refused; out->skipped = reply.skipped; out->world = reply.world;
    out->generation = runner().generation();
    size_t n = std::min(reply.reason.size(), sizeof(out->reason) - 1);
    while (n && n < reply.reason.size() && (static_cast<unsigned char>(reply.reason[n]) & 0xc0) == 0x80) --n;
    std::memcpy(out->reason, reply.reason.data(), n);
}
KilnResult KILN_CALL h_install(uint64_t ticket, uint32_t flags, KilnRegistryLiveResult* results, size_t result_count, uint64_t* handles,
                               size_t handle_count, uint32_t* stale) {
    if (!stale || (!results && result_count) || (!handles && handle_count)) return KILN_ERR_INVALID_ARGUMENT;
    for (size_t i = 0; i < result_count; ++i)
        if (results[i].size < sizeof(KilnRegistryLiveResult)) return KILN_ERR_INVALID_ARGUMENT;
    std::vector<RegistryLiveReply> replies;
    std::vector<uint64_t> retained;
    const KilnResult rc = registry_live_install_turn(ticket, flags, &replies, &retained, stale);
    if (rc != KILN_OK) return rc;
    for (size_t i = 0; i < result_count; ++i) {
        if (i < replies.size()) result_out(replies[i], &results[i]);
        else std::memset(reinterpret_cast<char*>(&results[i]) + sizeof(uint32_t), 0, sizeof(KilnRegistryLiveResult) - sizeof(uint32_t));
    }
    for (size_t i = 0; i < handle_count; ++i) handles[i] = i < retained.size() ? retained[i] : 0;
    return result_count < replies.size() || handle_count < retained.size() ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}
KilnResult KILN_CALL h_discard(uint64_t ticket) { registry_live_discard(ticket); return KILN_OK; }
KilnResult KILN_CALL h_build_report() { return registry_live_build_report() ? KILN_OK : KILN_ERR_UNAVAILABLE; }
uint64_t KILN_CALL h_balance_revision() { return store_balance_revision(); }  // v5, live-balance 4d: content sync's per-step read
uint64_t KILN_CALL h_export_revision() { return content_export_revision(); }  // v6, host10s: content sync builds only after it moved
uint64_t KILN_CALL h_missing_state() { return missing_state(); }  // v7, null-item: the client's report of what it lacks
KilnResult KILN_CALL h_missing_index(KilnStr json) { return missing_index_set(json.ptr, json.len); }
KilnResult KILN_CALL h_missing_prepare() { return missing_prepare_ask(); }
KilnResult KILN_CALL h_missing_list(uint32_t* ids, uint32_t cap, uint32_t* count) { return missing_list_ids(ids, cap, count); }
const KilnRegistryHostApi kHostTable = {{sizeof(KilnRegistryHostApi), KILN_REGISTRY_HOST_VERSION}, &h_set_order, &h_set_mode, &h_read_pass,
                                        &h_epoch, &h_read_pass_in, &h_prepare, &h_install, &h_discard, &h_build_report, &h_gate_reload,
                                        &h_balance_revision, &h_export_revision, &h_missing_state, &h_missing_index, &h_missing_prepare,
                                        &h_missing_list};

// ---- the limits registry's hooks (limits.h): installed only when a registry value is not the game's ----
kiln::RawHook g_altar_hook, g_gift_hook;
uint32_t hk_altar_limit(void* registry, uint32_t level) {
    const uint32_t original = g_altar_hook.call<uint32_t>(registry, level);
    return limits::altar_hook_answer(registry, level, original);
}
float hk_gift_range() {
    float squared = 0;
    if (limits::gift_hook_answer(&squared)) return squared;
    return g_gift_hook.call<float>();
}
bool install_limit_hook(const std::string& name, std::string* why) {
    const bool altar = name == "altarCap";
    const char* sym = altar ? "limits/AltarLimit" : name == "giftRange" ? "limits/GiftRange" : nullptr;
    uintptr_t target = 0;
    if (!sym || g_api->symbol(KilnStr{sym, std::strlen(sym)}, &target) != KILN_OK || !target) return *why = "the game's function was not found on this game build", false;
    kiln::RawHook& hook = altar ? g_altar_hook : g_gift_hook;
    void* fn = altar ? reinterpret_cast<void*>(&hk_altar_limit) : reinterpret_cast<void*>(&hk_gift_range);
    if (!hook.install(g_api, g_owner, target, fn, sym)) return *why = hook.error() ? hook.error() : "kiln.hooks refused the hook", false;
    LOGI("registry: limits: Kiln's hook of %s is in", sym);
    return true;
}

// Another mod's or plugin's own hook of a function Kiln's hook of a limits value answers through (limits.h other_hooks;
// coordinator decision, dev.32 review: warn and report, never refuse). Looked at when Kiln's hooks took their values and then
// from kiln.content's tick at most every 2 s, reading kiln.hooks' map only when its links changed (stats): More Flame Altars
// hooks the altar check in its OnLoad, after the stage.
std::mutex g_others_mu;
uint64_t g_others_sig = 0, g_others_next_ms = 0;
bool g_others_seen = false;  // a look ran at least once (the first one always reads the map)
std::set<std::string> g_others_logged;

uint64_t now_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void look_for_other_hooks(bool force) {
    std::lock_guard lk(g_others_mu);
    const uint64_t now = now_ms();
    if (!force && now < g_others_next_ms) return;
    g_others_next_ms = now + 2000;
    const auto taken = limits::answering();
    if (taken.empty()) {
        if (g_others_seen) runner().set_hook_lines({});
        return;
    }
    const KilnHooksApi* h = kiln::hooks_v2(g_api);
    if (!h || !h->stats || !h->map_json || !h->image_base) return;
    KilnHooksStats st{};
    st.size = sizeof st;
    if (h->stats(&st) != KILN_OK) return;
    const uint64_t sig = (uint64_t{st.handlers} << 32) ^ (uint64_t{st.links_used} << 16) ^ st.foreign_over ^ (uint64_t{st.foreign_before} << 8);
    if (g_others_seen && sig == g_others_sig && !force) return;
    size_t len = 0;
    if (h->map_json(nullptr, 0, &len) != KILN_OK && len == 0) return;
    std::string text(len + 1, '\0');
    if (h->map_json(text.data(), text.size(), &len) != KILN_OK) return;  // it grew meanwhile: the next look reads it again
    text.resize(len);
    const json map = json::parse(text, nullptr, false);
    if (!map.is_object()) return;
    g_others_sig = sig;  // only a map read whole counts as seen
    g_others_seen = true;
    const uintptr_t base = h->image_base();
    std::vector<Line> lines;
    for (const auto& [name, vg] : taken) {
        const char* sym = name == "altarCap" ? "limits/AltarLimit" : name == "giftRange" ? "limits/GiftRange" : nullptr;
        uintptr_t target = 0;
        if (!sym || g_api->symbol(KilnStr{sym, std::strlen(sym)}, &target) != KILN_OK || !target || target < base) continue;
        const auto others = limits::other_hooks(map, target - base, "kiln-content");
        const std::string mod = runner().winner_of({"limits", "game:limits", limits::field_of_value(name)});
        for (Line& l : limits::hook_lines(name, others, vg.first, vg.second, mod)) {
            if (g_others_logged.insert(l.text).second) LOGW("registry: %s", l.text.c_str());
            lines.push_back(std::move(l));
        }
    }
    runner().set_hook_lines(std::move(lines));
}

}  // namespace

Runner& runner() {
    static Runner& r = *new Runner(make_env());  // never destroyed: the tables live as long as the process
    return r;
}

// review of G12: an asset layer that changed after the last report (a Gate override, an Assets call in OnLoad, a retexture after
// resources-ready; in a start where no mod uses the registry no later report comes) reaches registry.json: looked at from the
// tick at most every 2 s (one generation read, nothing built), written on the report writer's thread (assets_section.h)
void assets_report_tick() {
    {
        std::lock_guard r(g_assets_refresh_mu);
        if (!g_assets_refresh.look(now_ms())) return;  // every other tick: a clock read and this lock
    }
    const Phase ph = runner().phase();
    const bool started = ph == Phase::Start || ph == Phase::WorldLoad;  // the start's report is written (or being written)
    const uint64_t gen = started ? assets_generation() : 0;
    {
        std::lock_guard r(g_assets_refresh_mu);
        if (!g_assets_refresh.wanted(started, gen)) return;
        g_assets_refresh.posted();
    }
    report_writer().post([] {
        std::shared_ptr<const std::string> stage;
        {
            std::lock_guard r(g_gate_refresh_mu);
            stage = g_gate_refresh.latest_stage();
        }
        if (stage && !write_registry_json(std::move(stage)))
            LOGW("registry: state/registry.json could not be written (the asset registry changed)");
        std::lock_guard r(g_assets_refresh_mu);
        g_assets_refresh.done();
    }, ReportWriter::Job::Assets);
}

// G14: the Gate's members change with every hold, write, removal and action, and no registry report follows them. So the tick
// looks at most every 5 s (a clock read and this lock), and the report writer's thread reads the Gate's members and writes
// registry.json again only when they changed (their key: everything but the read time and the turn counters), from the stage
// text the file got last (report.h GateRefresh: the stage's report is not read again, parsed or dumped; review-gate-g14).
void gate_report_tick() {
    {
        std::lock_guard r(g_gate_refresh_mu);
        if (!g_gate_refresh.look(now_ms())) return;
    }
    const Phase ph = runner().phase();
    if (ph != Phase::Start && ph != Phase::WorldLoad) return;  // the start's report is written (or being written)
    {
        std::lock_guard r(g_gate_refresh_mu);
        g_gate_refresh.posted();
    }
    report_writer().post([] {
        const registry::json members = gate_members_now();
        const std::string key = registry::gate_members_key(members);
        std::shared_ptr<const std::string> stage;
        {
            std::lock_guard r(g_gate_refresh_mu);
            stage = g_gate_refresh.stale(key);
        }
        if (stage && !write_registry_json(std::move(stage), &members, &key))
            LOGW("registry: state/registry.json could not be written (the Gate's live values changed)");
        std::lock_guard r(g_gate_refresh_mu);
        g_gate_refresh.done();
    }, ReportWriter::Job::Gate);
}

void hooks_tick() {
    look_for_other_hooks(false);
    assets_report_tick();
    gate_report_tick();
}

void flush_reports() {
    if (!report_writer().flush(std::chrono::milliseconds(2000)))
        LOGW("registry: the newest report was still being written to state/registry.json at exit (gave up after 2 s)");
}

// The apply's front-end verdicts (boot_hooks.h Hooks::fronts), held from its fronts call to its finish call: both run on the
// resources-ready thread, one right after the other.
static std::vector<FrontEnd>& applied_fronts() {
    static std::vector<FrontEnd> v;
    return v;
}

void bind_service() {
    if (!g_api) return;
    set_op_warning_log([](const std::string& why) { LOGW("registry: %s; this operation was not applied", why.c_str()); });
    const auto* owner_hooks = static_cast<const KilnHooksApi*>(g_api->service(
        KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 1));
    const KilnResult cleanup = bind_owner_cleanup(owner_hooks, g_owner, &runner());
    if (cleanup != KILN_OK) {
        LOGE("registry: owner-retiring notification unavailable (rc %d): the registry service was not registered", cleanup);
        return;  // never retain callbacks into mods without their owner's cleanup
    }
    static const boothook::Hooks hooks{
        [](const std::vector<boothook::OldDoc>& docs) {
            // lab only, nothing without the request file (proof.h). Before the stage: the proof opens its own read generation of
            // the view, which would invalidate the source a deferred stage keeps for first use (lazy_source).
            lab_proof();
            pin_whole_served_bases();
            std::vector<std::pair<KilnAssetKey, std::string>> freeze;
            for (const auto& doc : docs) freeze.emplace_back(doc.res, doc.type);
            // G4: each document's mod's generation as the stage composes it: a mod built for the Gate's documents are its
            // registry edits (boothook::old_writes), never front-ends; they are read at the stage like a front-end's (its fields'
            // values), so they ride with the candidates whatever front-ends.off says
            std::vector<boothook::OldDoc> owned = docs;
            for (auto& doc : owned) doc.generation = runner().generation_of(doc.mod);
            // the front-ends (boot_hooks.h front_end: since G4 every document of a mod built before the Gate): the registry's boot
            // back-end writes them itself where both ways give the same bytes. <data>/content/registry/front-ends.off turns that
            // off for a start (a lab's before/after, support): every one stays a resource patch, as before 0.2.0-dev.32.
            std::vector<std::pair<std::string, std::string>> fronts;
            std::set<std::string> front_ids, edit_ids;
            for (const auto& doc : owned)
                if (boothook::front_end(doc) && front_ids.insert(doc.mod + "/" + doc.key).second) fronts.emplace_back(doc.mod + "/" + doc.key, doc.type);
            std::error_code ec;
            if (!fronts.empty() && fs::is_regular_file(data_root() / u8"front-ends.off", ec)) {
                LOGI("registry: kiln/data/content/registry/front-ends.off: this start's %zu boot document(s) of mods built before the Gate stay resource patches",
                     fronts.size());
                fronts.clear();
                front_ids.clear();
            }
            for (const auto& doc : owned)
                if (doc.generation && edit_ids.insert(doc.mod + "/" + doc.key).second) fronts.emplace_back(doc.mod + "/" + doc.key, doc.type);
            // An unused registry defers decoding, but old writers must still compose over their pre-write bytes.
            // Retain owned documents, never the callback's stack reference.
            Runner::OldWritesFn old;
            if (!owned.empty()) old = [owned, front_ids](model::Model& model) { return boothook::old_writes(owned, model, &front_ids); };
            // the documents' identity: the plan cache (plan_cache.h) keys a start with old paths by it
            return runner().run(old, freeze, fronts, owned.empty() ? std::string() : boothook::docs_key(owned, front_ids));
        },
        &boothook::write,
        [](const std::vector<BootOutcome>& o) {
            // the altar rule's two values (limits.h altar_notes): a table above the cap in effect is said, with what to raise
            json game;
            std::string why;
            const int64_t cap = limits::base_value("altarCap", &game, &why) && game.is_number_integer() ? game.get<int64_t>() : 0;
            for (const std::string& line : limits::altar_notes(o, cap)) LOGW("%s", line.c_str());
            runner().finish(o, std::exchange(applied_fronts(), {}));
        },
        [](const BootResource& rb, std::vector<BootOutcome>* outcomes, std::vector<std::string>* notes) {
            const size_t n = limits::apply(rb, outcomes, notes);
            look_for_other_hooks(true);  // a hook placed before the stage (a plugin's, an early mod's)
            return n;
        },
        [](const std::vector<FrontEnd>& f) { applied_fronts() = f; }, &boothook::reward_copy_refusal};
    // the limits registry: the game's own values from its code (sigdb), Kiln's hooks only where a value is not the game's
    limits::Env lenv;
    lenv.symbol = [](const char* n, uintptr_t* out) { return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out != 0; };
    lenv.constant = [](const char* n, int64_t* out) { return g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; };
    lenv.read = [](uintptr_t a, void* out, size_t n) { return kc::rd(a, out, n); };
    lenv.read_code = [](uintptr_t a, void* out, size_t n) {  // the exe file's code (kiln.hooks read_original, dev.29.19)
        const KilnHooksApi* h = kiln::hooks_v2(g_api);
        return h && h->header.size >= offsetof(KilnHooksApi, read_original) + sizeof(h->read_original) && h->read_original &&
               h->read_original(a, out, n) == KILN_OK;
    };
    lenv.install = &install_limit_hook;
    lenv.log = [](int level, const std::string& line) {
        if (level >= 2) LOGE("%s", line.c_str());
        else if (level == 1) LOGW("%s", line.c_str());
        else LOGI("%s", line.c_str());
    };
    limits::bind(std::move(lenv));
    model::set_hook_values(&limits::base_value);
    boothook::set(&hooks);
    // the live back-end (registry_live.cpp, S9): now and worldLoad fields as store layers at each world load
    runner().set_live([](const LiveHandoff& h) {
        RegistryLive in;
        in.schema = std::make_shared<const Schema>(*h.schema);
        in.regmap = std::make_shared<const map::RegMap>(*h.regmap);
        in.result = *h.result;
        in.ids = *h.ids;
        in.nums = *h.nums;
        in.base = *h.base;
        in.old = *h.old;
        in.mods = *h.inputs;
        if (h.generations) in.generations = *h.generations;
        in.partial_base = h.partial_base;
        in.decoded = *h.decoded;
        in.added_guid = &model::added_guid;
        in.prepare_visibility = [](const Result& result, const std::map<std::string, uint32_t>& nums) {
            static uint64_t generation = 0; // store lock, world's registration thread
            auto view = std::make_shared<Visibility>(); view->generation = ++generation;
            std::map<EntryRef, std::string> failed;
            for (const auto& ref : result.removed) {
                const auto number = nums.find(ref.registry + "|" + ref.id);
                if (number == nums.end() || !number->second) { failed[ref] = "entry visibility has no stable numeric identity on this build"; continue; }
                if (ref.registry == "items") view->items.insert(number->second);
                else if (ref.registry == "recipes") view->recipes.insert(number->second);
                else if (ref.registry == "loot") view->loot.insert(number->second);
            }
            nc_registry_visibility(std::move(view));
            std::string why;
            if (!nc_registry_apply_visibility(&why))
                for (const auto& ref : result.removed)
                    if (ref.registry == "items" || ref.registry == "recipes") failed[ref] = why;
            // A dependent recipe cannot be excluded separately while claiming its item removal succeeded.
            if (std::any_of(failed.begin(), failed.end(), [](const auto& row) { return row.first.registry == "recipes"; }))
                for (const auto& ref : result.removed)
                    if (ref.registry == "items") failed[ref] = "dependent recipe visibility failed; item removal was not applied";
            return failed;
        };
        in.verify_visibility = &nc_registry_verify_visibility;
        in.publish_visibility = &nc_registry_publish_visibility;
        if (h.pre_refused) in.pre_refused = *h.pre_refused;
        if (h.boot_fields) in.boot_fields = *h.boot_fields;
        in.check = h.check;
        in.report = h.report;
        in.changed = h.changed;
        in.prepare = h.prepare;
        in.rollback = h.rollback;
        in.left_out = h.left_out;
        in.on_world_thread = [](uint32_t kind) { return g_api && g_api->on_world_thread && g_api->on_world_thread(kind); };
        in.suspects = &drift_suspects_now;
        in.owner_name = &owner_text;
        in.runtime_writes = &runtime_writes_now;
        wire_entries(in);  // the older front-ends' definitions are adopted at each world's begin (registry_live.cpp), a deferred base's when it is installed
        registry_entries_start(&in);  // the added entries, and the links between game skill nodes (review-gate-g6b: with no entry too)
        Result reconciled = in.result;
        const auto schema = in.schema;
        registry_live_install(std::move(in));
        // the Gate (DESIGN 1.1): the registries are its definitions kinds; a core without the Gate takes none
        if (const auto* gate = g_api ? static_cast<const KilnGateInternalApi*>(g_api->service(
                KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof(KILN_GATE_INTERNAL_SERVICE) - 1}, KILN_GATE_INTERNAL_VERSION)) : nullptr;
            gate && schema)
            registry_live_gate_register(gate, g_owner, *schema);
        if (h.report) h.report(std::move(reconciled), false); // same start generation; failed definitions must never stay reported as added
    });
    const KilnResult a = g_api->register_service(g_owner, KilnStr{KILN_REGISTRY_SERVICE, sizeof(KILN_REGISTRY_SERVICE) - 1}, &kTable);
    const KilnResult b = g_api->register_service(g_owner, KilnStr{KILN_REGISTRY_HOST_SERVICE, sizeof(KILN_REGISTRY_HOST_SERVICE) - 1}, &kHostTable);
    LiveTableEnv live_env;
    live_env.bound_mod = [](KilnOwner owner, bool* revoked) { return bound_mod(owner, revoked); };
    live_env.generation = [] { return runner().generation(); };
    const KilnResult c = g_api->register_service(g_owner, KilnStr{KILN_REGISTRY_LIVE_SERVICE, sizeof(KILN_REGISTRY_LIVE_SERVICE) - 1}, live_table(live_env));
    if (a != KILN_OK || b != KILN_OK || c != KILN_OK) LOGW("registry: kiln.registry rc %d, kiln.internal.registry rc %d, kiln.registry.live rc %d", a, b, c);
    views::bind_view_service();  // kiln.registry.view: one read-only view over every registry and resource type (dev.32 J1)
    declared::bind_service(&bound_mod, &owner_text);  // kiln.registry.declared: mods' and Kiln's own declared registries (G13)
}

}  // namespace kc::registry::stage
