// SPDX-License-Identifier: MIT
// kiln.content: Kiln's hook on the game's item lookup (ItemRegistryFind, the "Missing mod item" placeholder) goes in only
// when it is needed (GitHub issue 39), on the host: newcontent.cpp's own early_boot, unknown_enable and hk_itemfind over
// a fake kiln.hooks table and a fake lookup whose entry jumps to the hook once it is "installed".
//  - boot: the lookup is not hooked (the placeholder is defined); the lab's early-test file hooks it at boot
//  - a join (no server world in this process): hooked when the client world's item registry finishes loading, with the
//    plain installer (no world runs: dev.28's boot install), and an id the registry lacks answers the placeholder
//  - a host without item mods: never hooked; an item defined while its client world runs: a line, and the next world's
//    registry load hooks it
//  - a host with item mods: hooked at the registry load with the checked installer (a world runs): kiln.hooks'
//    mid2_checked places the detour, the raw link joins it, the placer goes
//  - the checked install refused: no hook, a line, and the next world's registry load hooks it
//  - a join whose client world already steps (early registration off): the checked installer
//  - the handler entered while install() has not returned yet (a job thread on the fresh detour): it answers through the
//    chain and never through an unset pointer
//  - <kiln>/data/content/no-unknown-items: never hooked, and the null item ("Missing mod item") is still defined
//  - the null item is the first definition on every side (a dedicated server too), with Kiln's texts in every language its
//    locale files have and, on a client with the file, Kiln's icon; its id is FNV-1a of its GUID (kNullItemId)
// Each case runs in a child process: the hook and the definitions live as long as the process, as in the game.
#include <windows.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// What newcontent.cpp takes from <windows.h> and <intrin.h> beyond host/windows.h. libstdc++ already defines __try as
// `try` (bits/exception_defines.h), so an SEH guard reads as try / catch (...) here.
inline unsigned long long GetTickCount64() { return 1000; }
inline unsigned long GetExceptionCode() { return 0; }
#define EXCEPTION_EXECUTE_HANDLER 1
#define __except(x) catch (...)
#define __declspec(x)
inline long long _InterlockedOr64(volatile long long* p, long long v) {
    const long long old = *p;
    *p = old | v;
    return old;
}

#include "../newcontent.cpp"

// ============================================================================================= the fake game =====
namespace fake {
bool client = true;              // side()
bool early_test = false;         // <kiln>/data/content/early-test
bool no_unknown = false;         // <kiln>/data/content/no-unknown-items
uintptr_t server_world = 0;      // the session's live server world (0: this game joined someone else's server)
uintptr_t client_world = 0;      // the session's live client world (0: still loading)
bool enter_during_install = false;  // raw_detour calls the new link before it returns (a job thread on the fresh detour)
bool refuse_checked = false;     // mid2_checked: a thread could not be checked
std::vector<std::string> installs;  // raw links' labels, in order
std::vector<std::string> checked;   // mid2_checked calls on the lookup: "placed" or "refused"
bool placed = false;             // the lookup has a physical detour that the checked installer wrote
int unchecked_patches = 0;       // raw links that wrote the lookup's detour themselves (the plain installer)
KilnHandle placer = 0;           // the checked placer's mid link on the lookup
bool placer_revoked = false;
std::vector<std::string> lines;     // kiln.log
KilnHandle next_handle = 1;
std::string kiln_root;              // the fake <game>/kiln folder (the repository's runtime/: locales/ and assets/); empty: the host gives none

constexpr uint32_t kKnown = 0x11112222;  // an item of the registry
uint8_t known_item[64];
std::unordered_map<uint32_t, uintptr_t> registry = {{kKnown, reinterpret_cast<uintptr_t>(known_item)}};
constexpr uintptr_t kReg = 0x5000, kReg2 = 0x6000;  // two client worlds' item registries

using Find = uintptr_t (*)(uint32_t, uintptr_t);
// The game's ItemRegistryFind, and its entry: once hooked, the entry leads to the chain (the hook), whose
// continuation is the real function.
uintptr_t real_find(uint32_t id, uintptr_t) {
    const auto it = registry.find(id);
    return it == registry.end() ? 0 : it->second;
}
Find detour = nullptr;
uintptr_t entry(uint32_t id, uintptr_t reg) { return detour ? detour(id, reg) : real_find(id, reg); }
// RegisterSingleton and ItemRegistryUpdate (distinct addresses; never called here)
uintptr_t other_fn(uintptr_t, uintptr_t, uintptr_t, uintptr_t) { return 0; }
uintptr_t other_fn2(uintptr_t, uintptr_t, uintptr_t, uintptr_t) { return 1; }
uintptr_t entered = 0;  // what the link answered when entered inside raw_detour

KilnResult KILN_CALL raw_detour(KilnOwner, uintptr_t target, const KilnHookOrder* o, void* fn, void** original, KilnHandle* out) {
    installs.emplace_back(o && o->label.ptr ? std::string(o->label.ptr, o->label.len) : "?");
    if (target == reinterpret_cast<uintptr_t>(&entry)) {
        if (!placed && !detour) ++unchecked_patches;      // the first link on the target writes its detour
        *original = reinterpret_cast<void*>(&real_find);  // the continuation is published first, as kiln.hooks does
        detour = reinterpret_cast<Find>(fn);              // from here the link is reachable
        if (enter_during_install) entered = detour(kKnown, kReg);
    } else {
        *original = reinterpret_cast<void*>(&other_fn);
    }
    *out = next_handle++;
    return KILN_OK;
}
// The checked mid installation: places the target's detour, or refuses before writing anything.
KilnResult KILN_CALL mid2_checked(KilnOwner, uintptr_t target, const KilnHookOrder*, KilnMidFn, void*, KilnHandle* out, uint32_t* unchecked) {
    if (target == reinterpret_cast<uintptr_t>(&entry)) checked.emplace_back(refuse_checked ? "refused" : "placed");
    if (refuse_checked) {
        if (unchecked) *unchecked = 1;
        return KILN_HOOKS_ERR_UNCHECKED;
    }
    if (target == reinterpret_cast<uintptr_t>(&entry)) placed = true, placer = next_handle;
    *out = next_handle++;
    return KILN_OK;
}
KilnResult KILN_CALL revoke(KilnHandle h) {
    if (h && h == placer) placer_revoked = true;
    return KILN_OK;
}
uintptr_t KILN_CALL caller(KilnHandle) { return 0; }

KilnHooksApi hooks = [] {
    KilnHooksApi h{};
    h.header.size = sizeof h;
    h.header.version = 2;
    h.raw_detour = &raw_detour;
    h.mid2_checked = &mid2_checked;
    h.revoke = &revoke;
    h.caller = &caller;
    return h;
}();

const void* KILN_CALL service(KilnStr name, uint32_t) {
    return std::string(name.ptr, name.len) == KILN_HOOKS_SERVICE ? &hooks : nullptr;
}
KilnResult KILN_CALL symbol(KilnStr name, uintptr_t* out) {
    const std::string n(name.ptr, name.len);
    *out = n == "content/ItemRegistryFind"     ? reinterpret_cast<uintptr_t>(&entry)
           : n == "RegisterSingleton"          ? reinterpret_cast<uintptr_t>(&other_fn)
           : n == "content/ItemRegistryUpdate" ? reinterpret_cast<uintptr_t>(&other_fn2)
                                               : 0;
    return *out ? KILN_OK : KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL constant(KilnStr name, int64_t* out) {
    const std::string n(name.ptr, name.len);
    *out = n == "world.storage" ? 0x10 : n == "storage.kind" ? 0x8 : 0;
    return KILN_OK;
}
uint32_t KILN_CALL side() { return client ? KILN_SIDE_CLIENT : KILN_SIDE_SERVER; }
uintptr_t KILN_CALL world(uint32_t kind) { return kind == KILN_WORLD_SERVER ? server_world : kind == KILN_WORLD_CLIENT ? client_world : 0; }
bool KILN_CALL on_world_thread(uint32_t) { return false; }
KilnResult KILN_CALL session(KilnSessionInfo* s) {
    const uint32_t size = s->size;
    std::memset(s, 0, size);
    s->size = size;
    s->side = side();
    s->worlds[KILN_WORLD_SERVER] = server_world;
    s->worlds[KILN_WORLD_CLIENT] = client_world;
    s->sessions[KILN_WORLD_SERVER] = server_world ? 1 : 0;
    return KILN_OK;
}

KilnResult KILN_CALL path(int kind, char* out, size_t cap, size_t* n) {
    if (kind != KILN_PATH_KILN || kiln_root.empty() || kiln_root.size() >= cap) return KILN_ERR_NOT_FOUND;
    std::memcpy(out, kiln_root.data(), kiln_root.size());
    *n = kiln_root.size();
    return KILN_OK;
}

KilnApi api = [] {
    KilnApi a{};
    a.size = sizeof a;
    a.path = &path;
    a.service = &service;
    a.symbol = &symbol;
    a.constant = &constant;
    a.side = &side;
    a.world = &world;
    a.on_world_thread = &on_world_thread;
    a.session = &session;
    return a;
}();

bool has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}
bool logged(const std::string& part) {
    for (const auto& l : lines)
        if (l.find(part) != std::string::npos) return true;
    return false;
}
}  // namespace fake

// ============================================================================================= the service's other files
namespace kc {
const KilnApi* g_api = &fake::api;
KilnOwner g_owner = 1;
Engine E;
void logf(int, const char* fmt, ...) {
    char b[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    fake::lines.emplace_back(b);
    if (std::getenv("ITEMFIND_TEST_LOG")) std::printf("  log: %s\n", b);
}
uint32_t fnv1a(const void* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
    return h;
}
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
// the game's order (game.cpp): the first three groups little-endian, so an id is the real FNV-1a of the real GUID bytes
bool guid_parse(const std::string& s, uint8_t out[16]) {
    unsigned d1, d2, d3, b[8];
    if (s.size() != 36 || std::sscanf(s.c_str(), "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &d1, &d2, &d3, &b[0], &b[1], &b[2], &b[3],
                                      &b[4], &b[5], &b[6], &b[7]) != 11)
        return false;
    const uint32_t v1 = d1;
    const uint16_t v2 = static_cast<uint16_t>(d2), v3 = static_cast<uint16_t>(d3);
    std::memcpy(out, &v1, 4);
    std::memcpy(out + 4, &v2, 2);
    std::memcpy(out + 6, &v3, 2);
    for (int i = 0; i < 8; ++i) out[8 + i] = static_cast<uint8_t>(b[i]);
    return true;
}
std::string guid_text(const uint8_t*) { return "00000000-0000-0000-0000-000000000000"; }
bool rd(uintptr_t p, void* out, size_t n) {
    if (!p) return false;
    std::memcpy(out, reinterpret_cast<const void*>(p), n);
    return true;
}
void* near_alloc(uintptr_t, size_t n) { return std::calloc(1, n ? n : 1); }
void StoreMutex::lock() { m_.lock(); }
void StoreMutex::unlock() { m_.unlock(); }
bool StoreMutex::try_lock() { return m_.try_lock(); }
StoreMutex g_store;
StoreMutex& store_mutex() { return g_store; }
PhaseTimer::PhaseTimer(Phase) {}
PhaseTimer::~PhaseTimer() {}
std::string owner_label(KilnOwner o) { return o == 1 ? "kiln" : "mod test-items"; }
std::string data_dir() { return "D:\\kiln\\data"; }
bool path_exists(const std::string& p) {
    if ((fake::early_test && p == "D:\\kiln\\data\\content\\early-test") ||
        (fake::no_unknown && p == "D:\\kiln\\data\\content\\no-unknown-items"))
        return true;
    if (fake::kiln_root.empty() || p.rfind(fake::kiln_root, 0) != 0) return false;  // a file of the fake <game>/kiln folder
    std::string host = p;
    for (char& c : host)
        if (c == '\\') c = '/';
    return std::filesystem::exists(host);
}
const std::string& current_pack_dir() {
    static const std::string none;
    return none;
}
uintptr_t active_world() { return 0; }
uint32_t active_kind() { return KILN_WORLD_CLIENT; }
// Reached from newcontent.cpp's other paths (the clone builder, recipes, loot, the store); never called by these cases.
DropLayout DL;
void boot_late_check() {}
void barber_sync(const std::vector<BarberItem>&) {}
bool build_schema(const char*, const std::vector<std::string>&, Schema*, std::string*) { return false; }
int64_t field_offset(const char*, const char*) { return -1; }
uint32_t type_size(const char*) { return 0; }
bool enum_values(const char*, std::vector<std::pair<std::string, int64_t>>*) { return false; }
bool self_relative_fields(const char*, std::vector<uint32_t>*, std::string*) { return false; }
bool encode(const Field&, const KilnContentValue&, uint8_t*, std::string*) { return false; }
const Field* Schema::find(const std::string&) const { return nullptr; }
const Entry* Registry::lookup(const std::string&) const { return nullptr; }
Registry& reg(uint32_t) {
    static Registry r;
    return r;
}
void drops_apply_rules(const Entry&) {}
void kitbash(const Schema&, const std::string&, const nlohmann::ordered_json&, const ItemFind&, const std::vector<uintptr_t>&,
             KitbashOut*, uintptr_t) {}
void set_kitbash_mod(const std::string*) {}
void set_kitbash_item(const uint8_t*) {}
size_t placeholder_clear_programs(KitbashOut*) { return 0; }  // refs.cpp: no placeholder program here
uint32_t map_count(uintptr_t) { return 0; }
bool map_read(uintptr_t, std::vector<uint32_t>*, std::vector<uint64_t>*) { return false; }
std::string near_alloc_report() { return "-"; }
std::string read_blob_string(uintptr_t) { return ""; }
uint64_t next_code_seq() { return 1; }
bool store_put(KilnOwner, uint64_t, uint32_t, uint32_t, int32_t, int32_t, uintptr_t, uint8_t, const uint8_t*, const std::string&) {
    return false;
}
bool store_drop(KilnOwner, uintptr_t) { return false; }
bool store_original(uintptr_t, uint8_t, uint8_t*) { return false; }
void store_originals(uintptr_t, size_t, uint8_t*) {}
size_t store_flush(std::string*) { return 0; }
// G6: newcontent's drop copies and item clones follow a replayed package's stand-ins (store.cpp); none here
size_t store_follow_stand_ins(uintptr_t, uintptr_t, uint8_t, const uint32_t*) { return 0; }
bool store_game_original(uintptr_t, uint8_t, uint8_t*) { return false; }
// registry_live.cpp: no registry stage here (the test's definitions have no registry id or fields)
bool registry_live_prepare_entry_identities(const registry::json&, std::string*) { return true; }
bool registry_live_initialize_entry(uint32_t, const Entry&, const std::string&, const registry::json&, std::string*, const Schema*) {
    return true;
}
}  // namespace kc

// ============================================================================================= the cases =========
namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failures;
}

const std::string kFind = "content/ItemRegistryFind";
uint8_t tmpl[64];  // Kiln_Unknown_Item's clone in the client world's registry

void boot() {
    kc::N.on = true;  // nc_boot's content.new (a game build with new content)
    kc::L.item.size = sizeof tmpl;
    kc::L.i_id = 0;
    kc::early_boot();
}

// The client world's item registry finished loading (sync_world_pass after its items: newcontent.cpp's unknown_enable).
void registry_loaded(uintptr_t ireg, uint32_t session) {
    kc::reset_ws(kc::g_early_kind, 0x9000 + ireg, session);
    kc::WorldState& ws = kc::g_ws[kc::g_early_kind];
    ws.ireg = ireg;
    if (kc::g_unknown_id) ws.items[kc::g_unknown_id] = reinterpret_cast<uintptr_t>(tmpl);
    kc::unknown_enable(ws);
}
// More definitions went in while the world runs (the next sync pass of the same world).
void synced_again() { kc::unknown_enable(kc::g_ws[kc::g_early_kind]); }

bool define_mod_item() {
    std::string rep;
    return kc::nc_define(7, KILN_CONTENT_ITEMS,
                         R"({"guid":"0b7d2c1e-5a44-4c1b-9e0f-1c2d3e4f5a6b","name":"Test_Sword","base":"Weapon_T1_1H_SwordEpic_01"})",
                         false, "test", &rep) == KILN_OK;
}

uint32_t id_of(uintptr_t item) {
    uint32_t id = 0;
    if (item) std::memcpy(&id, reinterpret_cast<const void*>(item + kc::L.i_id), 4);
    return id;
}

// The null item's definition (every side). The fake <game>/kiln folder is the repository's runtime/: locales/ and assets/.
kc::DefPtr null_def() {
    uint8_t g[16];
    kc::guid_parse(kc::kNullItemGuid, g);
    return kc::find_def(KILN_CONTENT_ITEMS, g);
}

void case_boot() {
    boot();
    check(kc::g_unknown_id != 0, "boot defines the placeholder item Kiln_Unknown_Item");
    check(!fake::has(fake::installs, kFind), "boot does not hook the game's item lookup");
    check(fake::has(fake::installs, "RegisterSingleton") && fake::has(fake::installs, "content/ItemRegistryUpdate"),
          "boot still hooks the registry load (registration at registry load)");
    check(fake::entry(0x0badf00d, fake::kReg) == 0, "an unknown id stays NULL before anything needs the placeholder");
}

void case_join() {
    boot();
    fake::server_world = 0;  // joined someone else's server
    check(!fake::has(fake::installs, kFind), "a join: not hooked before the client world's registry loads");
    registry_loaded(fake::kReg, 1);
    check(fake::has(fake::installs, kFind), "a join: hooked when the client world's item registry finished loading");
    check(fake::checked.empty() && fake::unchecked_patches == 1,
          "a join: the plain installer (no world runs yet), as dev.28's boot install; no checked installation");
    check(fake::logged("item lookup is hooked") && fake::logged("joined") && fake::logged("no world runs yet"),
          "a join: kiln.log says it is hooked, why and how");
    check(fake::logged("self-check through the game's lookup: ok"), "a join: the placeholder's self-check passes");
    const uintptr_t u = fake::entry(0x0badf00d, fake::kReg);
    check(u != 0 && id_of(u) == 0x0badf00d, "a join: an id the registry lacks answers a placeholder with that id");
    check(fake::entry(fake::kKnown, fake::kReg) == reinterpret_cast<uintptr_t>(fake::known_item), "a join: a known id answers the game's item");
    check(fake::entry(0x0badf00d, 0x7777) == 0, "a join: another registry's miss stays NULL");
}

void case_host_plain() {
    boot();
    fake::server_world = 0x4000;  // this game hosts its world
    registry_loaded(fake::kReg, 1);
    check(!fake::has(fake::installs, kFind), "a host without item mods: not hooked at the registry load");
    check(fake::logged("item lookup is not hooked"), "a host without item mods: kiln.log says it is not hooked and why");
    check(fake::entry(0x0badf00d, fake::kReg) == 0, "a host without item mods: an unknown id stays NULL, as without Kiln");
    // a mod defines an item while the client world runs: no hook in this world, a line saying when it starts
    check(define_mod_item(), "a mod item is defined while the world runs");
    synced_again();
    check(!fake::has(fake::installs, kFind), "an item defined while the world runs: still not hooked in this world");
    check(fake::logged("starts with the next world"), "an item defined while the world runs: kiln.log says the placeholder starts with the next world");
    const size_t said = fake::lines.size();
    synced_again();
    check(fake::lines.size() == said, "that line is written once per world");
    // the next world: mods define items now
    registry_loaded(fake::kReg2, 2);
    check(fake::has(fake::installs, kFind), "the next world's registry load hooks it (mods define items now)");
    check(fake::checked.size() == 1 && fake::checked[0] == "placed" && fake::unchecked_patches == 0,
          "the next world (a host: the server world runs): the checked installer placed the detour");
    const uintptr_t u = fake::entry(0x0badf00d, fake::kReg2);
    check(u != 0 && id_of(u) == 0x0badf00d, "the next world answers the placeholder");
}

void case_host_items() {
    boot();
    fake::server_world = 0x4000;
    check(define_mod_item(), "a mod defines an item before the world");
    check(!fake::has(fake::installs, kFind), "a host with item mods: not hooked before the registry loads");
    registry_loaded(fake::kReg, 1);
    check(fake::has(fake::installs, kFind), "a host with item mods: hooked at the registry load");
    check(fake::checked.size() == 1 && fake::checked[0] == "placed" && fake::unchecked_patches == 0,
          "a host with item mods: the checked installer placed the detour (the server world runs); the raw link wrote nothing");
    check(fake::placer_revoked, "a host with item mods: the checked placer's mid link is revoked once the raw link is in");
    check(fake::logged("item lookup is hooked") && fake::logged("define") && fake::logged("checked install: a world runs"),
          "a host with item mods: kiln.log says it is hooked, why and how");
    const uintptr_t u = fake::entry(0x0badf00d, fake::kReg);
    check(u != 0 && id_of(u) == 0x0badf00d, "a host with item mods: an id the registry lacks answers the placeholder");
}

void case_checked_refused() {
    boot();
    fake::server_world = 0x4000;
    fake::refuse_checked = true;
    check(define_mod_item(), "a mod defines an item before the world");
    registry_loaded(fake::kReg, 1);
    check(fake::checked.size() == 1 && fake::checked[0] == "refused", "a host with item mods: the checked installer was asked and refused");
    check(!fake::has(fake::installs, kFind) && fake::unchecked_patches == 0 && !fake::detour,
          "a checked refusal: no hook, and no unchecked install instead");
    check(fake::logged("placeholder is off for this world") && fake::logged("could not be checked") &&
              fake::logged("next world's registry load tries again"),
          "a checked refusal: kiln.log says the placeholder is off for this world and why");
    check(fake::entry(0x0badf00d, fake::kReg) == 0, "a checked refusal: an unknown id stays NULL in this world");
    const size_t said = fake::lines.size();
    synced_again();
    check(fake::lines.size() == said && fake::checked.size() == 1, "a checked refusal: not tried again in the same world, no second line");
    // the next world: the threads can be checked now
    fake::refuse_checked = false;
    registry_loaded(fake::kReg2, 2);
    check(fake::checked.size() == 2 && fake::checked[1] == "placed" && fake::has(fake::installs, kFind) && fake::unchecked_patches == 0,
          "the next world's registry load tries again: hooked with the checked installer");
    const uintptr_t u = fake::entry(0x0badf00d, fake::kReg2);
    check(u != 0 && id_of(u) == 0x0badf00d, "the next world answers the placeholder");
}

void case_join_client_steps() {
    boot();
    fake::server_world = 0;
    fake::client_world = 0x9000 + fake::kReg;  // the client world steps already (its first Pre: early registration off)
    registry_loaded(fake::kReg, 1);
    check(fake::has(fake::installs, kFind) && fake::checked.size() == 1 && fake::checked[0] == "placed" && fake::unchecked_patches == 0,
          "a join whose client world already steps: hooked with the checked installer");
}

void case_enter_during_install() {
    fake::enter_during_install = true;
    boot();
    fake::server_world = 0;
    registry_loaded(fake::kReg, 1);
    check(fake::has(fake::installs, kFind), "hooked (a join)");
    check(fake::entered == reinterpret_cast<uintptr_t>(fake::known_item),
          "the handler entered before install() returned answers through the chain (the hook's published continuation)");
}

void case_early_test() {
    fake::client = false;
    fake::early_test = true;
    boot();
    check(fake::has(fake::installs, kFind), "early-test (a lab server): hooked at boot");
}

void case_opt_out() {
    fake::no_unknown = true;
    boot();
    fake::server_world = 0;
    registry_loaded(fake::kReg, 1);
    check(!fake::has(fake::installs, kFind), "no-unknown-items: a join is not hooked either");
    check(fake::entry(0x0badf00d, fake::kReg) == 0, "no-unknown-items: an unknown id stays NULL");
    check(null_def() && null_def()->internal && kc::g_unknown_id == kc::kNullItemId,
          "no-unknown-items: the null item is still defined (it only reserves its id: no answers)");
}

void case_null_item_server() {
    fake::client = false;  // a dedicated server
    boot();
    uint8_t g[16];
    check(kc::guid_parse(kc::kNullItemGuid, g) && kc::fnv1a(g, 16) == kc::kNullItemId && kc::kNullItemId == 0x851DDCEB,
          "the null item's id is FNV-1a of its GUID's 16 bytes in the game's order (0x851ddceb)");
    const kc::DefPtr d = null_def();
    check(d && d->internal && d->id == kc::kNullItemId && kc::g_unknown_id == kc::kNullItemId,
          "a dedicated server: the null item is defined at boot, internal, with its id");
    check(d && d->name == kc::kNullItemName && d->base == "Weapon_T1_1H_SwordEpic_01" && d->owner == kc::g_owner,
          "the null item: debug name Kiln_Unknown_Item, on a sword's record, Kiln's own");
    check(d && d->texts[0]["*"] == "Missing mod item" && d->texts[0]["en"] == "Missing mod item" &&
              d->texts[0]["de"] == "Fehlender Mod-Gegenstand" && d->texts[0]["ja"] == "見つからないモッドアイテム" &&
              d->texts[0]["zh-cn"] == "缺失的模组物品" && d->texts[0]["zh"] == "缺失的模组物品" && d->texts[0]["pt"] == "Item de mod ausente",
          "the name is in every language Kiln's locale files have (and the primary subtags)");
    check(d && d->texts[2]["fr"].find("serveur") != std::string::npos && d->texts[2]["*"].find("server keeps the real item") != std::string::npos,
          "the description is there too, in French and in English");
    check(d && d->icon_file.empty(), "a server draws no icon: the definition has none");
    check(!fake::has(fake::installs, kFind) && !kc::g_itemfind_hook, "a dedicated server hooks nothing (no client world, nothing to answer)");
    check(kc::mod_items() == 0, "the null item is no mod item (the lookup's need is decided by mods' items alone)");
}

void case_null_item_client() {
    fake::client = true;
    boot();
    const kc::DefPtr d = null_def();
    check(d && d->internal && d->icon_file == fake::kiln_root + "\\assets\\missing-mod-item.png",
          "a client with Kiln's icon file: the definition names it (an absolute path)");
}

void case_null_item_no_files() {
    fake::client = true;
    fake::kiln_root.clear();  // the host gives no <game>/kiln folder: English from the compiled-in table, no icon
    boot();
    const kc::DefPtr d = null_def();
    check(d && d->internal && d->icon_file.empty() && d->texts[0]["*"] == "Missing mod item" && d->texts[0]["en"] == "Missing mod item" &&
              d->texts[0].count("de") == 0,
          "without locale files: still defined, in English, without an icon");
}

void case_null_item_no_icon_file() {
    fake::client = true;
    fake::kiln_root = fake::kiln_root + "/locales";  // a kiln folder without assets/ (the locales folder stands in for one)
    boot();
    const kc::DefPtr d = null_def();
    check(d && d->internal && d->icon_file.empty(), "a client whose kiln folder has no icon file: no icon (the sword's own shows)");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) fake::kiln_root = argv[1];  // the repository's runtime/ folder: <game>/kiln's locales/ and assets/
    const std::pair<const char*, void (*)()> cases[] = {
        {"boot", &case_boot},
        {"join", &case_join},
        {"host without item mods", &case_host_plain},
        {"host with item mods", &case_host_items},
        {"checked install refused", &case_checked_refused},
        {"join, client world already stepping", &case_join_client_steps},
        {"handler entered during install", &case_enter_during_install},
        {"early-test", &case_early_test},
        {"no-unknown-items", &case_opt_out},
        {"the null item on a dedicated server", &case_null_item_server},
        {"the null item on a client", &case_null_item_client},
        {"the null item without locale files", &case_null_item_no_files},
        {"the null item without its icon file", &case_null_item_no_icon_file},
    };
    std::string failed;
    for (const auto& [name, fn] : cases) {
        std::printf("== %s\n", name);
        std::fflush(stdout);
        const pid_t pid = fork();
        if (pid == 0) {
            fn();
            std::fflush(stdout);
            _exit(failures ? 1 : 0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status) || WEXITSTATUS(status) != 0) {
            if (WIFSIGNALED(status)) std::printf("  FAIL the case crashed (signal %d)\n", WTERMSIG(status));
            failed += std::string(failed.empty() ? "" : ", ") + name;
        }
    }
    if (failed.empty()) std::printf("itemfind-test: all %zu cases passed\n", std::size(cases));
    else std::printf("itemfind-test: FAILED: %s\n", failed.c_str());
    return failed.empty() ? 0 : 1;
}
