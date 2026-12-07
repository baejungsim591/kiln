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
//  - the answers' kinds: with the server's item index, a copy is built on the item's root game base (kind bytes), with the
//    null item's GUID, name tag and perks, no caption, lore or hints, the asked id; a tool or NPC base gives the template; a
//    failed allocation answers the template record, never NULL; no more than 8192 copies
//  - the index (@kilnItems): bad rows ignored, names cut, an identical index publishes nothing
//  - the lacking set: the index's ids the registry lacks plus the ids the game asked for, without the probe and the game's own;
//    the generation moves only on change; 2048 ids at most, then the overflow bit; per-id texts in every language
//  - g_answering: false before the self-check, true after it, false again at a new registry and when the world stops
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
inline unsigned long long g_fake_now = 1000;
inline unsigned long long GetTickCount64() { return g_fake_now; }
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
std::map<std::string, kc::Field> fields;  // the reflected fields of keen::ItemInfo (layout()); empty: none, as in the first cases
bool fail_alloc = false;            // near_alloc finds no memory
bool languages = false;             // keen::LanguageId is in the game's reflection (layout_languages())

constexpr uint32_t kKnown = 0x11112222;  // an item of the registry
uint8_t known_item[0x140];  // as long as an ItemInfo of the layout the later cases use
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

// kiln.client.game_input (v2): the handler kiln-content subscribes while the lacking set is not empty
int input_subs = 0, input_unsubs = 0;
KilnGameInputFn input_fn = nullptr;
bool input_available = true;
KilnResult KILN_CALL gi_subscribe(KilnOwner, KilnGameInputFn fn, void*, KilnHandle* out) {
    input_fn = fn;
    ++input_subs;
    *out = 77;
    return KILN_OK;
}
KilnResult KILN_CALL gi_unsubscribe(KilnHandle h) {
    if (h != 77) return KILN_ERR_NOT_FOUND;
    input_fn = nullptr;
    ++input_unsubs;
    return KILN_OK;
}
KilnClientGameInputApi game_input = [] {
    KilnClientGameInputApi a{};
    a.header.size = sizeof a;
    a.header.version = KILN_CLIENT_GAME_INPUT_VERSION;
    a.subscribe = &gi_subscribe;
    a.unsubscribe = &gi_unsubscribe;
    return a;
}();

const void* KILN_CALL service(KilnStr name, uint32_t version) {
    const std::string n(name.ptr, name.len);
    if (n == KILN_CLIENT_GAME_INPUT_SERVICE) return input_available && version <= KILN_CLIENT_GAME_INPUT_VERSION ? &game_input : nullptr;
    return n == KILN_HOOKS_SERVICE ? &hooks : nullptr;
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
void* near_alloc(uintptr_t, size_t n) { return fake::fail_alloc ? nullptr : std::calloc(1, n ? n : 1); }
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
bool enum_values(const char* type, std::vector<std::pair<std::string, int64_t>>* out) {
    if (!fake::languages || std::string(type) != "keen::LanguageId") return false;
    *out = {{"En_Us", 0}, {"De_De", 1}, {"Fr_Fr", 2}, {"Ja_Jp", 3}, {"Zh_Cn", 4}, {"Pt_Br", 5}, {"Xx_Xx", 6}, {"Count", 7}};
    return true;
}
bool self_relative_fields(const char*, std::vector<uint32_t>*, std::string*) { return false; }
bool encode(const Field&, const KilnContentValue&, uint8_t*, std::string*) { return false; }
const Field* Schema::find(const std::string& path) const {
    const auto it = fake::fields.find(path);
    return it == fake::fields.end() ? nullptr : &it->second;
}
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
constexpr size_t kRec = 0x140;  // a record of layout()
uint8_t tmpl[kRec];  // Kiln_Unknown_Item's clone in the client world's registry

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


// ============================================================================================= the answers' kinds ====
// A keen::ItemInfo of kRec bytes: 0x00 id, 0x04 objectId (16), tags (16 each) at 0x20 name, 0x30 caption, 0x40 description, 0x50
// lore, 0x60 acquisitionHint, 0x70 / 0x80 / 0x90 the three uiActionHints, 0xA0 flags (4), 0xB0 perkReferences[0..4], 0x100
// perkIds[0..4], 0x118 maxStackSize (4), and 0x120-0x13F "kind" bytes (model, slot, damage ...): what a copy takes from its root.
void layout() {
    kc::L.item.size = kRec;
    kc::L.i_id = 0;
    kc::L.i_guid = 4;
    const auto add = [](const std::string& path, uint32_t offset, uint8_t bytes) {
        kc::Field f;
        f.path = path;
        f.offset = offset;
        f.bytes = bytes;
        fake::fields[path] = f;
    };
    add("name", 0x20, 16), add("caption", 0x30, 16), add("description", 0x40, 16), add("lore", 0x50, 16);
    add("acquisitionHint", 0x60, 16), add("uiActionHints.primaryAction", 0x70, 16);
    add("uiActionHints.secondaryAction", 0x80, 16), add("uiActionHints.tertiaryAction", 0x90, 16);
    add("flags", 0xA0, 4), add("maxStackSize", 0x118, 4);
    for (uint32_t i = 0; i < 5; ++i) add("perkReferences[" + std::to_string(i) + "]", 0xB0 + 16 * i, 16), add("perkIds[" + std::to_string(i) + "]", 0x100 + 4 * i, 4);
}
void record(uint8_t* r, uint32_t id, uint8_t seed, uint32_t flags, uint32_t stack) {
    for (size_t i = 0; i < kRec; ++i) r[i] = static_cast<uint8_t>((seed ^ (i * 7)) | 0x80);  // no zero byte anywhere
    std::memcpy(r, &id, 4);
    std::memcpy(r + 0xA0, &flags, 4);
    std::memcpy(r + 0x118, &stack, 4);
}
const uint8_t* rec(uintptr_t p) { return reinterpret_cast<const uint8_t*>(p); }
bool same(const uint8_t* a, const uint8_t* b, size_t off, size_t n) { return std::memcmp(a + off, b + off, n) == 0; }
bool zeroed(const uint8_t* a, size_t off, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (a[off + i]) return false;
    return true;
}
uint32_t u32_at(const uint8_t* a, size_t off) {
    uint32_t v = 0;
    std::memcpy(&v, a + off, 4);
    return v;
}

constexpr uint32_t kChest = 0x00C0FFEE, kWand = 0xD115F667, kGameOnly = 0x00ABCDEF;
uint8_t chest[kRec];

// A client that joined a server: layout, the template and a chest base record, the registry loaded and answering.
void answering_client(bool languages = false) {
    fake::languages = languages;
    boot();
    layout();
    record(tmpl, kc::kNullItemId, 0x10, 0, 65535);
    record(chest, kChest, 0x40, 0, 99);
    fake::registry[kChest] = reinterpret_cast<uintptr_t>(chest);
    fake::server_world = 0;
    registry_loaded(fake::kReg, 1);
}

void case_copy_kinds() {
    answering_client();
    check((kc::missing_state() & 1) == 1, "a join: the probe passed, so the client answers unknown ids");
    // the index: the wand (a chest piece's base), a tool-based item, an item with no mod and no known base
    const std::string index = R"({"format":1,"mods":[{"id":"kiln-shaper","name":"Kiln Shaper"}],"items":[
        [3507877479,0,"Frost Wand",12648430],[40961,0,"Builder Gadget",12245933],[40962,-1,"Odd Thing",0]]})";
    uint8_t tool[kRec];
    record(tool, 0x00BADBAD, 0x20, 0x08, 5);  // IsBlueprint
    fake::registry[0x00BADBAD] = reinterpret_cast<uintptr_t>(tool);
    check(kc::missing_index_set(index.data(), index.size()) == KILN_OK, "the index is taken");
    const uintptr_t u = fake::entry(kWand, fake::kReg);
    const uint8_t* c = rec(u);
    check(c && u != reinterpret_cast<uintptr_t>(chest) && u != reinterpret_cast<uintptr_t>(tmpl) && u32_at(c, 0) == kWand,
          "(d) an id the registry lacks answers its own record, with the asked id");
    check(c && same(c, chest, 0x14, 0x0C) && same(c, chest, 0x120, 0x20) && same(c, chest, 0x00 + 0x1C, 4),
          "(d) the copy has its root base's kind bytes (the chest's), as the game's own record");
    check(c && same(c, tmpl, 4, 16), "(d) objectId is the null item's: Kiln's icon");
    check(c && same(c, tmpl, 0x20, 16), "(d) the name tag is the null item's: Missing mod item");
    check(c && same(c, tmpl, 0x40, 16), "(d) the description tag is the null item's until the texts are made");
    check(c && zeroed(c, 0x30, 16) && zeroed(c, 0x50, 32) && zeroed(c, 0x70, 48), "(d) caption, lore, acquisitionHint and the 3 hints are zero");
    check(c && same(c, tmpl, 0xB0, 0x50) && same(c, tmpl, 0x100, 20), "(d) perkReferences and perkIds are the null item's: inert");
    check(c && u32_at(c, 0x118) == 65535, "(d) maxStackSize is 65535, not the base's");
    check(c && u32_at(c, 0xA0) == 0 && u32_at(rec(reinterpret_cast<uintptr_t>(chest)), 0) == kChest, "(d) flags come from the base; the base itself is untouched");
    check(fake::entry(kWand, fake::kReg) == u, "(d) the same id answers the same record");
    // (e) a base that is a blueprint, a building tool or an NPC is not used
    const uint8_t* t = rec(fake::entry(40961, fake::kReg));
    check(t && u32_at(t, 0) == 40961 && same(t, tmpl, 0x120, 0x20), "(e) a root with IsBlueprint answers the template's kind (a sword), not the tool");
    for (const uint32_t bit : {0x10u, 0x20u, 0x40u, 0x100u}) {
        record(tool, 0x00BADBAD, 0x20, bit, 5);
        const uint8_t* x = rec(fake::entry(0x00600000 + bit, fake::kReg));  // unindexed: the template's anyway; the next lines index it
        (void)x;
    }
    const std::string index2 = R"({"format":1,"mods":[],"items":[[7001,-1,"A",12245933],[7002,-1,"B",12245933],[7003,-1,"C",12245933],[7004,-1,"D",12245933],[7005,-1,"E",12648430]]})";
    uint32_t flag_of[] = {0x10, 0x20, 0x40, 0x100};
    record(tool, 0x00BADBAD, 0x20, 0x10, 5);
    check(kc::missing_index_set(index2.data(), index2.size()) == KILN_OK, "a second index replaces the first");
    for (int i = 0; i < 4; ++i) {
        record(tool, 0x00BADBAD, 0x20, flag_of[i], 5);
        const uint8_t* y = rec(fake::entry(7001 + static_cast<uint32_t>(i), fake::kReg));
        check(y && same(y, tmpl, 0x120, 0x20), "(e) flag bit " + std::to_string(flag_of[i]) + ": the template's kind");
    }
    const uint8_t* ok = rec(fake::entry(7005, fake::kReg));
    check(ok && same(ok, chest, 0x120, 0x20), "(e) a base without those flags is used");
    // an id without a row, an item with no mod and no known base: the template's kind
    const uint8_t* none = rec(fake::entry(0x0BADF00D, fake::kReg));
    check(none && u32_at(none, 0) == 0x0BADF00D && same(none, tmpl, 0x120, 0x20), "an id the index does not name answers the template's kind, as dev.29");
}

void case_copy_failures() {
    answering_client();
    fake::fail_alloc = true;
    const uintptr_t u = fake::entry(0x0BADF00D, fake::kReg);
    check(u == reinterpret_cast<uintptr_t>(tmpl), "(f) a copy that cannot be made answers the template's record, not NULL");
    check(fake::logged("the template's record answers instead"), "(f) kiln.log says so");
    fake::fail_alloc = false;
    const uintptr_t v = fake::entry(0x0BADF00D, fake::kReg);
    check(v != reinterpret_cast<uintptr_t>(tmpl) && id_of(v) == 0x0BADF00D, "(f) the failure is not kept: the next lookup makes the copy");
    // the cap: 8192 copies (the probe's is one of them); then the template's record, and the earlier answers stay
    uintptr_t at_cap = 0;
    for (uint32_t i = 0; i < 8300; ++i) {
        const uintptr_t r = fake::entry(0x00200000 + i, fake::kReg);
        if (r == reinterpret_cast<uintptr_t>(tmpl) && !at_cap) at_cap = r, check(i >= 8180 && i <= 8192, "(f) the 8192nd copy is the last: " + std::to_string(i));
        if (!r) {
            check(false, "(f) never NULL for an unknown id");
            break;
        }
    }
    check(at_cap != 0, "(f) the cap is reached and answers the template's record");
    check(fake::entry(0x0BADF00D, fake::kReg) == v, "(f) an id that has its copy keeps it at the cap");
}

// ============================================================================================= the index ===========
void case_index_rows() {
    answering_client();
    const std::string bad = "not json";
    check(kc::missing_index_set(bad.data(), bad.size()) == KILN_ERR_INVALID_ARGUMENT, "an index that is no JSON is refused");
    const std::string v2 = R"({"format":2,"mods":[],"items":[]})";
    check(kc::missing_index_set(v2.data(), v2.size()) == KILN_ERR_INVALID_ARGUMENT, "an index of another format is refused");
    const std::string long_name(200, 'x');
    const std::string rows = R"({"format":1,"mods":[{"id":"m","name":")" + long_name + R"("}],"items":[
        [100,0,")" + long_name + R"(",0],[101,0,"three",1,9],"junk",[102,"x","bad",0],[103,5,"mod index out of range",0],[0,0,"zero id",0],[4294967296,0,"id too big",0],[104,0,"ok",0]]})";
    check(kc::missing_index_set(rows.data(), rows.size()) == KILN_OK, "an index with bad rows is taken (the bad rows are ignored)");
    const kc::IndexMap* m = kc::g_missing_index.load();
    check(m && m->size() == 3 && m->count(100) && m->count(103) && m->count(104), "only the rows that are [id, mod, name, root] stay");
    check(m && m->at(100).item.size() == 64 && m->at(100).mod_name.size() == 64, "names are cut to 64 bytes");
    check(m && m->at(103).mod_id.empty() && m->at(103).mod_name.empty(), "a mod index out of range is no mod");
    const kc::IndexMap* before = kc::g_missing_index.load();
    kc::g_prepare_wanted.store(false);
    check(kc::missing_index_set(rows.data(), rows.size()) == KILN_OK && kc::g_missing_index.load() == before && !kc::g_prepare_wanted.load(),
          "an identical index publishes nothing (a content resend sends it again)");
    std::string many = R"({"format":1,"mods":[],"items":[)";
    for (uint32_t i = 1; i <= 20100; ++i) many += (i > 1 ? "," : "") + std::string("[") + std::to_string(i + 1000) + ",-1,\"n\",0]";
    many += "]}";
    check(kc::missing_index_set(many.data(), many.size()) == KILN_OK && kc::g_missing_index.load()->size() == 20000, "an index holds 20,000 rows at most");
}

// ============================================================================================= the lacking set ======
std::vector<uint32_t> lacking() {
    uint32_t ids[4096], n = 0;
    const KilnResult rc = kc::missing_list_ids(ids, 4096, &n);
    return rc == KILN_OK ? std::vector<uint32_t>(ids, ids + n) : std::vector<uint32_t>{0xFFFFFFFF};
}
uint32_t generation() { return static_cast<uint32_t>(kc::missing_state() >> 32); }
void step() {  // the client world's Pre, a second later than the last
    g_fake_now += 1100;
    kc::missing_prepare_step();
}

void case_lacking_set() {
    answering_client();
    kc::g_game_items.store(new kc::IdSet{kGameOnly});
    check(lacking().empty() && generation() == 0, "(g) before the first step nothing is lacking");
    const std::string index = R"({"format":1,"mods":[{"id":"kiln-shaper","name":"Kiln Shaper"}],"items":[
        [3507877479,0,"Frost Wand",12648430],[40962,-1,"Odd Thing",0],[287454020,0,"A game item",0],[286335522,0,"A known item",0],[1263094862,0,"the probe",0]]})";
    // 287454020 = 0x11223344 is made a game id below; 286335522 = 0x11112222 is the registry's own item; 1263094862 = kUnknownProbe
    kc::g_game_items.store(new kc::IdSet{kGameOnly, 0x11223344});
    check(kc::missing_index_set(index.data(), index.size()) == KILN_OK, "(g) the index is taken");
    fake::entry(0x0BADF00D, fake::kReg);  // the game asks for an id that no index row explains
    fake::entry(0x11223344, fake::kReg);  // and for a game item outside the registry: NULL as without Kiln
    step();
    const std::vector<uint32_t> want = {40962, 0x0BADF00D, kWand};
    check(lacking() == want, "(g) lacking = the index's ids this registry lacks + the ids asked for; not the probe, not a game id, not a known item");
    check(generation() == 1, "(g) the first set is generation 1");
    kc::g_prepare_wanted.store(true);
    step();
    check(generation() == 1 && lacking() == want, "(g) the same set again: the generation stays");
    // content arrives for one of them (the registry has it now): it leaves the set
    fake::registry[40962] = reinterpret_cast<uintptr_t>(chest);
    kc::missing_prepare_ask();
    step();
    check(generation() == 2 && lacking() == std::vector<uint32_t>({0x0BADF00D, kWand}), "(g) an id the registry has leaves the set; the generation moves");
    // at most once a second
    fake::registry.erase(40962);
    kc::missing_prepare_ask();
    kc::missing_prepare_step();  // the clock has not moved
    check(generation() == 2, "(g) the step does nothing within the second");
    // small buffer
    uint32_t two[1], n = 0;
    check(kc::missing_list_ids(two, 1, &n) == KILN_ERR_BUFFER_TOO_SMALL && n == 2, "(g) a short buffer: BUFFER_TOO_SMALL and the count");
    check(kc::missing_list_ids(nullptr, 0, &n) == KILN_ERR_BUFFER_TOO_SMALL && n == 2, "(g) a count-only call works");
    check(kc::missing_list_ids(two, 1, nullptr) == KILN_ERR_INVALID_ARGUMENT, "(g) no count: invalid");
    // a copy was built on the chest base for the wand and carries its own description tag
    const uint8_t* c = rec(fake::entry(kWand, fake::kReg));
    check(c && same(c, chest, 0x120, 0x20) && !same(c, tmpl, 0x40, 16), "(g) the wand's copy is on the chest's kind and has its own description tag");
}

// ---- Part 6: the input release ----
uint32_t sample_release(uint32_t held_item, uint32_t release = 0) {
    KilnGameInputSample s{};
    s.size = sizeof s;
    s.held_item = held_item;
    s.release = release;
    if (fake::input_fn) fake::input_fn(&s, nullptr);
    return s.release;
}

void case_input_release() {
    answering_client();
    kc::g_game_items.store(new kc::IdSet{kGameOnly});
    check(!fake::input_fn && fake::input_subs == 0, "(P6) nothing is subscribed while nothing is lacking");
    fake::entry(0x0BADF00D, fake::kReg);
    step();
    check(fake::input_subs == 1 && fake::input_fn, "(P6) the handler is subscribed when the lacking set is not empty");
    check(sample_release(0x0BADF00D) == kc::missing::kAttackActions, "(P6) holding a lacking item releases the primary and secondary attack");
    check(sample_release(0x0BADF00D, 1u << KILN_GAME_ACTION_JUMP) == (kc::missing::kAttackActions | (1u << KILN_GAME_ACTION_JUMP)),
          "(P6) a bit another subscriber set stays");
    check(sample_release(0x1234) == 0 && sample_release(0) == 0, "(P6) another item, or none in hand: nothing is released");
    kc::g_prepare_wanted.store(true);
    step();
    check(fake::input_subs == 1, "(P6) the same set again subscribes nothing more");
    // the item arrives: the set empties and the handler goes
    fake::registry[0x0BADF00D] = reinterpret_cast<uintptr_t>(chest);
    kc::missing_prepare_ask();
    step();
    check(fake::input_unsubs == 1 && !fake::input_fn, "(P6) an empty set unsubscribes the handler");
    // and again, then the world stops with the set not empty
    fake::registry.erase(0x0BADF00D);
    kc::missing_prepare_ask();
    step();
    check(fake::input_subs == 2 && fake::input_fn, "(P6) a set again: subscribed again");
    kc::missing_reset(true);
    kc::input_sync();
    check(fake::input_unsubs == 2 && !fake::input_fn, "(P6) the world's stop unsubscribes");
}

void case_input_release_unavailable() {
    fake::input_available = false;  // no kiln.client.game_input (an older Kiln, a build without its row)
    answering_client();
    kc::g_game_items.store(new kc::IdSet{kGameOnly});
    fake::entry(0x0BADF00D, fake::kReg);
    step();
    check(fake::input_subs == 0 && !fake::input_fn, "(P6) without the input service nothing is subscribed");
    check(kc::g_lacking.load() && !kc::g_lacking.load()->empty(), "(P6) the lacking set is made all the same (the server's refusal holds)");
    check(fake::logged("input service is not available here"), "(P6) a line says the server's refusal alone holds");
}

// A game that hosts the world (a server world in this process) is its own server: MissingItemsGate gates only clients that report,
// and a host never reports, so its server allows what its client world lacks; holding the attack back there would refuse a real item.
void case_input_release_hosted() {
    answering_client();
    kc::g_game_items.store(new kc::IdSet{kGameOnly});
    fake::server_world = 0x7000;  // this game hosts: a definition failed in its client world alone
    fake::entry(0x0BADF00D, fake::kReg);
    step();
    check(kc::g_lacking.load() && !kc::g_lacking.load()->empty(), "(P6) a host makes the lacking set all the same (its copies and texts)");
    check(fake::input_subs == 0 && !fake::input_fn, "(P6) a host holds no input back: its own server allows what its client world lacks");
    fake::server_world = 0;  // no server world here: the set's next look holds the attack back again
    kc::missing_prepare_ask();
    step();
    check(fake::input_subs == 1 && fake::input_fn && sample_release(0x0BADF00D) == kc::missing::kAttackActions,
          "(P6) without a server world here the handler is subscribed");
}

void case_lacking_cap() {
    answering_client();
    std::string many = R"({"format":1,"mods":[],"items":[)";
    for (uint32_t i = 0; i < 2100; ++i) many += (i ? "," : "") + std::string("[") + std::to_string(5000 + i) + ",-1,\"n\",0]";
    many += "]}";
    check(kc::missing_index_set(many.data(), many.size()) == KILN_OK, "(g) an index of 2100 ids");
    step();
    check((kc::missing_state() & 2) == 2, "(g) more than 2048 lacking: the overflow bit is set");
    const std::vector<uint32_t> ids = lacking();
    check(ids.size() == 2048 && ids.front() == 5000 && ids.back() == 5000 + 2047, "(g) the set holds the first 2048 ids, sorted");
    uint32_t n = 0;
    uint32_t small[10];
    check(kc::missing_list_ids(small, 10, &n) == KILN_ERR_BUFFER_TOO_SMALL && n == 2048, "(g) the count is reported");
}

// ============================================================================================= per-id texts =========
void case_texts() {
    answering_client(true);
    kc::g_loca_lang_off = 8;
    const std::string index = R"({"format":1,"mods":[{"id":"kiln-shaper","name":"Kiln Shaper"}],"items":[[3507877479,0,"Frost Wand",12648430],[40962,-1,"Odd Thing",0]]})";
    check(kc::missing_index_set(index.data(), index.size()) == KILN_OK, "(h) the index is taken");
    fake::entry(0x0BADF00D, fake::kReg);  // asked for by the game, no index row
    step();
    const auto text_of = [&](uint32_t id, uint32_t lang) -> std::string {
        const uint8_t* c = rec(fake::entry(id, fake::kReg));
        uint8_t pool[32] = {};
        std::memcpy(pool + 8, &lang, 4);
        const kc::TextView* v = c ? kc::text_for(kc::fnv1a(c + 0x40, 16), pool) : nullptr;
        return v ? std::string(v->p, v->n) : std::string("<none>");
    };
    const std::string en = text_of(kWand, 0);
    check(en == "Frost Wand from the mod Kiln Shaper (id 0xd115f667). Your game could not load it, so it can't be used here. Nothing is lost: "
                "the server keeps the real item.",
          "(h) English: the item, its mod and the hex id are filled in");
    const std::string de = text_of(kWand, 1), ja = text_of(kWand, 3), zh = text_of(kWand, 4), pt = text_of(kWand, 5);
    for (const auto& [lang, tx] : {std::pair<const char*, std::string>{"de", de}, {"ja", ja}, {"zh-cn", zh}, {"pt-br", pt}}) {
        check(tx.find("Frost Wand") != std::string::npos && tx.find("Kiln Shaper") != std::string::npos && tx.find("0xd115f667") != std::string::npos &&
                  tx.find('{') == std::string::npos && tx != en,
              std::string("(h) ") + lang + ": translated, with the item, mod and id and no placeholder left");
    }
    check(text_of(kWand, 6) == en, "(h) a language Kiln has no file for gets English");
    check(text_of(kWand, 2).find("Frost Wand") != std::string::npos && text_of(kWand, 2) != en, "(h) French is its own text");
    const std::string odd = text_of(40962, 0);
    check(odd == "From a mod your game does not have (id 0x0000a002). It can't be used here. Nothing is lost: the server keeps the real item.",
          "(h) an item with no mod (or no row) gets the text that only has the id");
    check(text_of(0x0BADF00D, 0).find("0x0badf00d") != std::string::npos, "(h) an id asked for with no row gets the id text too");
    // the same item named differently: the description is made again, and the copy is rebuilt
    const std::string index2 = R"({"format":1,"mods":[{"id":"kiln-shaper","name":"Kiln Shaper"}],"items":[[3507877479,0,"Ice Wand",12648430]])" "}";
    check(kc::missing_index_set(index2.data(), index2.size()) == KILN_OK, "(h) a changed index");
    step();
    check(text_of(kWand, 0).find("Ice Wand") != std::string::npos, "(h) a renamed item's copy has the new text");
}

// ============================================================================================= g_answering ==========
void case_answering() {
    boot();
    layout();
    record(tmpl, kc::kNullItemId, 0x10, 0, 65535);
    fake::server_world = 0;
    check((kc::missing_state() & 1) == 0, "(i) before the client world's registry is complete nothing is answered");
    registry_loaded(fake::kReg, 1);
    check((kc::missing_state() & 1) == 1, "(i) after the self-check passes the client answers");
    check(generation() == 0, "(i) the lacking set is not made yet: generation 0 (a report waits for a generation above 0)");
    step();
    check(generation() == 1 && lacking().empty(), "(i) the first set the step makes bumps the generation even when it is empty");
    const std::string index = R"({"format":1,"mods":[],"items":[[9001,-1,"X",0]]})";
    kc::missing_index_set(index.data(), index.size());
    step();
    check(lacking() == std::vector<uint32_t>({9001}), "(i) the lacking set is made");
    kc::early_bind(0x9100, fake::kReg2);  // the game sets up the next world's registry
    check((kc::missing_state() & 1) == 0 && lacking().empty(), "(i) a new registry: not answering, nothing lacking");
    check(kc::g_missing_index.load() && kc::g_missing_index.load()->count(9001), "(i) the server's index stays (its document may be here before the world)");
    step();
    check(lacking().empty(), "(i) the step does nothing while the registry is not complete");
    registry_loaded(fake::kReg2, 2);
    check((kc::missing_state() & 1) == 1, "(i) the new registry answers again");
    step();
    check(lacking() == std::vector<uint32_t>({9001}), "(i) and its lacking set is made again");
    KilnWorldEvent ev{sizeof ev, KILN_WORLD_STOPPING, KILN_WORLD_CLIENT, 2, kc::g_ws[KILN_WORLD_CLIENT].world};
    kc::on_world(&ev, nullptr);
    check((kc::missing_state() & 1) == 0 && lacking().empty(), "(i) the client world stops: not answering, nothing lacking");
    check(kc::g_missing_index.load() && kc::g_missing_index.load()->empty(), "(i) the world's server's index goes with it");
}

void case_answering_off() {
    fake::no_unknown = true;
    boot();
    fake::server_world = 0;
    registry_loaded(fake::kReg, 1);
    check((kc::missing_state() & 1) == 0, "(i) no-unknown-items: never answering");
    step();
    check(lacking().empty() && generation() == 0, "(i) no-unknown-items: no lacking set");
}

void case_answering_refused() {
    boot();
    fake::server_world = 0x4000;
    fake::refuse_checked = true;
    check(define_mod_item(), "a mod defines an item before the world");
    registry_loaded(fake::kReg, 1);
    check((kc::missing_state() & 1) == 0, "(i) the hook could not be installed: not answering");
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
        {"copies on the real item's base", &case_copy_kinds},
        {"copies that cannot be made, and the cap", &case_copy_failures},
        {"the server's item index", &case_index_rows},
        {"the lacking set", &case_lacking_set},
        {"the lacking set's cap", &case_lacking_cap},
        {"the input release", &case_input_release},
        {"the input release without the input service", &case_input_release_unavailable},
        {"no input release on a host", &case_input_release_hosted},
        {"per-id texts", &case_texts},
        {"answering", &case_answering},
        {"answering off (no-unknown-items)", &case_answering_off},
        {"answering off (hook refused)", &case_answering_refused},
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
