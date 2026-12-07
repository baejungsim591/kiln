// SPDX-License-Identifier: MIT
// Resident balance discovery through the real gamedata resource and world lifecycle code, with host fakes.
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <sanitizer/asan_interface.h>
#include "../gamedata.h"

// Only the diagnostic VirtualQuery in gd_world_ready uses Windows here; the fake has no template resources.
struct MEMORY_BASIC_INFORMATION {
    void* BaseAddress = nullptr;
    void* AllocationBase = nullptr;
    size_t RegionSize = 0;
    unsigned long Protect = 0, Type = 0;
};
constexpr unsigned long MEM_PRIVATE = 0x20000, MEM_IMAGE = 0x1000000;
inline size_t VirtualQuery(const void*, MEMORY_BASIC_INFORMATION*, size_t) { return 0; }
#include "../gamedata_api.cpp"

namespace {
constexpr uint32_t kBalance = 8, kTypeHash = 0x9398e747;
constexpr uintptr_t kWorld = 0xa100, kNextWorld = 0xa200;
constexpr const char* kGuid = "82706b40-61b1-4b8f-8b23-dcec6971bda1";
const uint8_t kGuidBytes[16] = {0x40, 0x6b, 0x70, 0x82, 0xb1, 0x61, 0x8f, 0x4b, 0x8b, 0x23, 0xdc, 0xec, 0x69, 0x71, 0xbd, 0xa1};
std::array<uint8_t, 0x40> registry_bytes;
std::array<uint8_t, 0x2b0> resident_a, resident_next, asset_b;
kc::gd::TType balance_type, item_type;
KilnApi api{};
KilnAssetsApi assets{};
bool singleton_present = true, offset_present = true, type_present = true, pointer_readable = true;
uintptr_t expected_world = kWorld;
unsigned singleton_calls = 0, asset_reads = 0;
int checks = 0;

void check(bool yes, const char* what) {
    ++checks;
    if (!yes) throw std::runtime_error(what);
}
std::string text(KilnStr s) { return std::string(s.ptr, s.len); }
uintptr_t KILN_CALL singleton(uintptr_t world, KilnStr name) {
    if (world != expected_world || text(name) != "BalancingRegistry") throw std::runtime_error("wrong singleton lookup");
    ++singleton_calls;
    return singleton_present ? reinterpret_cast<uintptr_t>(registry_bytes.data()) : 0;
}
KilnResult KILN_CALL constant(KilnStr name, int64_t* value) {
    if (text(name) != "gamedata/balancereg.table") throw std::runtime_error("wrong sigdb constant");
    if (!offset_present) return KILN_ERR_NOT_FOUND;
    *value = 0x20;
    return KILN_OK;
}
KilnResult KILN_CALL resource_data(const KilnAssetKey* key, const void** data, size_t* size) {
    ++asset_reads;
    if (key->type != kTypeHash || std::memcmp(key->guid, kGuidBytes, 16) || key->part != 0) return KILN_ERR_NOT_FOUND;
    *data = asset_b.data();
    *size = asset_b.size();
    return KILN_OK;
}
KilnResult KILN_CALL resource_list(uint32_t, KilnAssetKey*, size_t, size_t* n) {
    *n = 0;
    return KILN_OK;
}
void resident(const void* data) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(data);
    std::memcpy(registry_bytes.data() + 0x20, &p, sizeof p);
}
void fixture() {
    kc::gd_world_reset();
    singleton_present = offset_present = type_present = pointer_readable = true;
    expected_world = kWorld;
    singleton_calls = asset_reads = 0;
    registry_bytes.fill(0);
    resident(resident_a.data());
    balance_type = {};
    balance_type.name = "keen::BalancingTable";
    balance_type.hash = kTypeHash;
    balance_type.size = 0x2b0;
    balance_type.kind = kc::gd::K_STRUCT;
    item_type = {};
    item_type.name = "keen::ItemInfo";
    api.singleton = singleton;
    api.constant = constant;
    api.on_world_thread = [](uint32_t) -> bool { return true; };
    assets.header.size = sizeof assets;
    assets.resource_data = resource_data;
    assets.resource_list = resource_list;
    kc::g_api = &api;
}
kc::gjson status() { return kc::gjson::parse(kc::gd::status_json()); }
void unavailable(const char* diagnostic) {
    kc::gd_world_ready(kWorld, KILN_WORLD_SERVER);
    check(kc::gd::greg(kBalance).entries.empty(), "unavailable balance has no entry");
    check(!kc::gd::greg(kBalance).available, "unavailable balance is not available");
    const auto j = status();
    check(j["detail"] == diagnostic, "status carries the specific balance diagnostic");
    check(j["sections"].contains("balance") && j["sections"]["balance"]["available"] == false,
          "status lists unavailable balance");
    check(j["ready"] == true, "missing balance does not disable the other sections");
    check(asset_reads == 0, "failure never falls back to the asset copy");
}
void resident_not_asset() {
    kc::gd_world_ready(kWorld, KILN_WORLD_SERVER);
    auto& r = kc::gd::greg(kBalance);
    check(r.entries.size() == 1, "one balance entry is discovered");
    const auto& e = r.entries.front();
    check(e.addr == reinterpret_cast<uintptr_t>(resident_a.data()), "the entry points at resident A, not asset B");
    check(singleton_calls == 1, "discovery asks this world's BalancingRegistry");
    check(asset_reads == 0, "discovery does not ask for the asset copy");
    check(kc::gd::res_data(kGuidBytes, kTypeHash) == reinterpret_cast<uintptr_t>(asset_b.data()), "the asset lookup serves B");
    check(e.id == kc::fnv1a(kGuidBytes, 16) && std::memcmp(e.guid, kGuidBytes, 16) == 0, "entry identity is the balance GUID's FNV");
    check(e.name == "Balance" && !e.clone && e.sub == -1, "the entry is named Balance, not a clone or sequence part");
    check(r.type == &balance_type && r.root == kc::gd::Root::Plain && r.available, "the root is the reflected Plain balance type");
    check(r.lookup(kGuid) == &e && r.lookup("Balance") == &e, "entry is found by GUID and name");
    const auto j = status();
    check(j["detail"] == "ready", "successful discovery has no failure diagnostic");
    check(j["sections"].contains("balance") && j["sections"]["balance"]["count"] == 1 &&
              j["sections"]["balance"]["available"] == true, "status includes the one balance entry");
    KilnGdEntry out{};
    out.size = sizeof out;
    check(kc::t_entry_at(kBalance, 0, &out) == KILN_OK && out.address == e.addr && out.section == kBalance,
          "the public gamedata entry reports the resident address");
}
void missing_singleton() { singleton_present = false; unavailable("balance: BalancingRegistry singleton not found"); }
void null_pointer() { resident(nullptr); unavailable("balance: table pointer null"); }
void wrong_hash() { balance_type.hash ^= 1; unavailable("balance: type mismatch"); }
void wrong_size() { --balance_type.size; unavailable("balance: size mismatch"); }
void missing_type() { type_present = false; unavailable("balance: keen::BalancingTable reflection not found"); }
void missing_offset() { offset_present = false; unavailable("balance: resident table offset unavailable"); }
void unreadable_pointer() { pointer_readable = false; unavailable("balance: table pointer unreadable"); }
void new_world() {
    kc::gd_world_ready(kWorld, KILN_WORLD_SERVER);
    check(kc::gd::greg(kBalance).entries.size() == 1, "first world has the entry");
    kc::gd_world_reset();
    check(kc::gd::greg(kBalance).entries.empty() && !kc::gd::greg(kBalance).available, "world end clears the old entry");
    check(!kc::gd::gd_ready() && status()["sections"].empty(), "world end reports no ready sections");
    resident(resident_next.data());
    expected_world = kNextWorld;
    kc::gd_world_ready(kNextWorld, KILN_WORLD_CLIENT);
    auto& r = kc::gd::greg(kBalance);
    check(r.entries.size() == 1 && r.entries.front().addr == reinterpret_cast<uintptr_t>(resident_next.data()),
          "the new client world uses its new resident table");
    check(singleton_calls == 2, "every world resolves its singleton anew");
}
void registry_global_bounds() {
    // Section 8 grew a global array: keep its actual production redzones enabled, not just stack/heap checks.
    const uintptr_t end = reinterpret_cast<uintptr_t>(&kc::gd::greg(kBalance)) + sizeof(kc::gd::GRegistry);
    check(__asan_address_is_poisoned(reinterpret_cast<const void*>(end)), "ASan guards after the balance section registry");
}
void section_identity() {
    check(kc::gd::valid_section(kBalance), "section 8 is valid");
    check(std::strcmp(kc::gd::section_name(kBalance), "balance") == 0, "section 8 is named balance");
    check(kc::gd::section_of("balance") == kBalance, "balance resolves to section 8");
    check(kc::GD_KIND_BASE + kBalance == 24, "balance uses store kind 24, not content kind 16");
    check(kc::gd::section_of("items") == 0 && kc::gd::section_of("itemdata") == KILN_GD_ITEMS,
          "the existing items/itemdata routing is unchanged");
    check(!kc::gd::valid_section(0) && !kc::gd::valid_section(9), "the section range rejects other values");
}
}  // namespace

namespace kc {
const KilnApi* g_api = nullptr;
void logf(int, const char*, ...) {}
void StoreMutex::lock() { m_.lock(); }
void StoreMutex::unlock() { m_.unlock(); }
StoreMutex& store_mutex() { static StoreMutex mu; return mu; }
PhaseTimer::PhaseTimer(Phase) {}
PhaseTimer::~PhaseTimer() {}
uint32_t active_kind() { return KILN_WORLD_SERVER; }
const KilnAssetsApi* assets_api() { return &assets; }
Registry& reg(uint32_t) { static Registry r; return r; }
const Entry* Registry::lookup(const std::string&) const { return nullptr; }
bool rd(uintptr_t at, void* out, size_t n) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(registry_bytes.data());
    if (!pointer_readable || at < base || at - base > registry_bytes.size() || n > registry_bytes.size() - (at - base)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(at), n);
    return true;
}
uint32_t fnv1a(const void* data, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 16777619u;
    return h;
}
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
bool guid_parse(const std::string& s, uint8_t out[16]) {
    if (s != kGuid) return false;
    std::memcpy(out, kGuidBytes, 16);
    return true;
}
std::string guid_text(const uint8_t*) { return kGuid; }
void boot_late_check() {}
// fix-gamedata-gate-writes: a GameData read lands what Gate writes wait that it can see; no mod writes here
bool codefront::settle_read(const char*, const std::string&, uint32_t, uint32_t) { return false; }
namespace gd {
const TType* type_named(const std::string& name) {
    if (name == "keen::BalancingTable") return type_present ? &balance_type : nullptr;
    if (name == "keen::ItemInfo") return &item_type;
    return nullptr;
}
const TField* TType::field(const std::string&) const { return nullptr; }
bool blob_array(uintptr_t, uintptr_t*, uint32_t*) { return false; }
std::string blob_string(uintptr_t) { return {}; }
bool resolve(Root, Node, const std::string&, std::vector<Resolved>*, std::string*, bool*) { return false; }
void ext_world_reset() {}
void changes_world_reset() {}
void clones_world_reset() {}
void clones_world_ready(uintptr_t, uint32_t) {}
void configs_build() {}
uint32_t changed_entries(uint32_t, std::vector<uint32_t>*) { return 0; }
bool entry_modified(uint32_t, uint32_t) { return false; }
std::string externals_json() { return "[]"; }
std::string waiting_json() { return "[]"; }
gjson clones_status() { return gjson::object(); }
}  // namespace gd
}  // namespace kc

int main() {
    const struct { const char* name; void (*run)(); } tests[] = {
        {"resident A, asset B", resident_not_asset}, {"singleton missing", missing_singleton}, {"pointer null", null_pointer},
        {"type hash wrong", wrong_hash}, {"type size wrong", wrong_size}, {"reflection missing", missing_type},
        {"offset unavailable", missing_offset}, {"pointer unreadable", unreadable_pointer}, {"world end and new world", new_world},
        {"section identity and kind", section_identity}, {"section registry global ASan bounds", registry_global_bounds},
    };
    int failed = 0;
    for (const auto& t : tests) {
        try {
            fixture();
            t.run();
            std::printf("ok   %s\n", t.name);
        } catch (const std::exception& e) {
            std::printf("FAIL %s: %s\n", t.name, e.what());
            ++failed;
        }
    }
    kc::gd_world_reset();
    std::printf("balance-section-test: %d check(s), %zu test(s), %d failed\n", checks, std::size(tests), failed);
    return failed ? 1 : 0;
}
