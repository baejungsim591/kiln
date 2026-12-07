// SPDX-License-Identifier: MIT
// kiln.content, host test (fix-gamedata-gate-writes): a mod built for the Gate setting GameData one entry at a time
// (GameDataEntry.Set: kiln.gamedata's set_json) paid a whole registry turn per write over every edit it had made (codefront::set,
// O(n^2)), as ContentEntry.Set did before 0.2.0-dev.32.25. Over the real kiln.gamedata table (gamedata_api.cpp, its own translation
// unit, gamedata_api_host.cpp, reached as kiln.content registers it), the real Gate front end (code_frontend.cpp), registry and store
// (registry_live_test.cpp's bench world: items "Bench_0000".., 16 bytes apart, maxStackSize at 0, rarity at 4) and a fake of the rest
// of kiln.gamedata below: its items section is kiln.content's items (as refresh_items), a path is a field of kiln.content's items
// schema at the same place, and its code band (apply_value) is a store layer of that leaf.
//   - n writes land in one registry turn at the next flush point (the step's Post: codefront::settle), the report as before;
//   - a read lands what it can see: Get / GetJson of the written field, a lookup of the written entry (its MODIFIED flag),
//     kiln.content's read of those bytes; Count and a read of another entry or another field land nothing; a GameData read lands a
//     ContentEntry write of what it reads; the last write of a field wins;
//   - a write the registry refuses at its turn ends as today's refusal: "stays a GameDataEntry code write" in kiln.log, then the
//     code band (apply_value); a value the code band cannot take is its own turn now, its errors in the report as before;
//   - a loop that reads as it goes (EntryAt, Get, GetJson, Set, then a read of another field of the entry) lands once.
// KILN_GD_COST_N / KILN_GD_LOOP_N="300,1000,3000" (gate_writes_cost_test.sh, -O2): the numbers for the report, no checks.
#define main registry_live_baseline_main
#include "registry_live_test.cpp"
#undef main
#include "../gamedata.h"

// ============================================================================================= kiln.gamedata, faked =====
namespace kc {
KilnOwner g_owner = 0x6D;  // kiln.content's own owner: the kiln.gamedata table registers as it
uint32_t active_kind() { return KILN_WORLD_SERVER; }
std::string data_dir() { return "."; }
std::string ref_text(const uint8_t*) { return {}; }
void boot_late_check() {}
namespace gd {
namespace {
GRegistry g_sections[KILN_GD_BALANCE + 1];
TType g_root;                                // an entry's root struct: resolve below takes paths from it
std::map<std::string, TType> g_leaf_types;   // a leaf type per kiln.content items field
std::map<const TType*, Field> g_leaves;
}  // namespace
int g_after = 0;                     // after_changes calls
std::vector<std::string> g_applied;  // the code band's writes (apply_value): "<entry>.<path>"
GRegistry& greg(uint32_t s) { return g_sections[s <= KILN_GD_BALANCE ? s : 0]; }
bool valid_section(uint32_t s) { return s >= KILN_GD_TEMPLATES && s <= KILN_GD_BALANCE; }
const char* section_name(uint32_t s) {
    static const char* const names[] = {"?", "templates", "arsenals", "sequences", "buffs", "perks", "skills", "items", "balance"};
    return names[s <= KILN_GD_BALANCE ? s : 0];
}
void GRegistry::clear() {
    entries.clear(), by_id.clear(), by_name.clear(), by_lower.clear();
    available = false;
}
void GRegistry::add(GEntry e) {
    const auto i = static_cast<uint32_t>(entries.size());
    by_id.emplace(e.id, i), by_name.emplace(e.name, i), by_lower.emplace(lower(e.name), i);
    entries.push_back(std::move(e));
}
const GEntry* GRegistry::get(uint32_t id) const {
    const auto it = by_id.find(id);
    return it == by_id.end() ? nullptr : &entries[it->second];
}
const GEntry* GRegistry::lookup(const std::string& key) const {
    if (const auto it = by_name.find(key); it != by_name.end()) return &entries[it->second];
    if (const auto it = by_lower.find(lower(key)); it != by_lower.end()) return &entries[it->second];
    return nullptr;
}
std::vector<const GEntry*> GRegistry::select(const std::string& sel) const {
    if (const GEntry* e = lookup(sel)) return {e};
    return {};
}
const TType* TType::resolved() const { return this; }
const TField* TType::field(const std::string&) const { return nullptr; }
const TType* type_hash(uint32_t) { return nullptr; }
bool blob_array(uintptr_t, uintptr_t*, uint32_t*) { return false; }
bool blob_variant(uintptr_t, uint32_t*, uintptr_t*, uint32_t*) { return false; }
Node root_of(uint32_t, const GEntry& e) { return Node{&g_root, e.addr}; }
// a path: a field of kiln.content's items schema, at its place in the entry (kiln.gamedata reads the same ItemInfo)
bool resolve(Root, Node root, const std::string& path, std::vector<Resolved>* out, std::string* err, bool* first_missing) {
    out->clear(), err->clear();
    if (first_missing) *first_missing = false;
    const Field* f = reg(KILN_CONTENT_ITEMS).schema.find(path);
    if (!f || root.t != &g_root) return *err = "no field " + path, false;
    TType& t = g_leaf_types[f->path];
    t.name = f->path, t.kind = K_U32;
    Field leaf = *f;
    leaf.offset = 0;
    g_leaves[&t] = leaf;
    Resolved r;
    r.node = Node{&t, root.addr + f->offset};
    r.path = f->path;
    out->push_back(r);
    return true;
}
bool leaf_of(const TType* t, Field* f) {
    const auto it = g_leaves.find(t);
    if (it == g_leaves.end()) return false;
    *f = it->second;
    return true;
}
bool identity_field(const std::string& name) { return name == "id" || name == "guid"; }
// numbers (whole, float), {"reset": true}; an unsigned field takes nothing below 0
bool parse_leaf(const Field& f, const gjson& v, const uint8_t*, uint8_t* out, bool* reset, std::string* err) {
    *reset = false;
    std::memset(out, 0, 16);
    if (v.is_object() && v.contains("reset")) return *reset = true, true;
    if (!v.is_number()) return *err = "takes a number", false;
    if (f.vt == KILN_CV_FLOAT) {
        const float x = v.get<float>();
        std::memcpy(out, &x, 4);
        return true;
    }
    const int64_t x = v.get<int64_t>();
    if (!f.is_signed && x < 0) return *err = "takes no value below 0", false;
    std::memcpy(out, &x, f.bytes);
    return true;
}
uint32_t apply_value(KilnOwner owner, uint64_t seq, uint32_t section, const GEntry& e, const std::string& path, const gjson& value,
                     const std::string& source, std::vector<std::string>* errs) {
    std::vector<Resolved> rs;
    std::string err;
    Field f;
    uint8_t b[16];
    bool reset = false;
    const std::string what = std::string(section_name(section)) + " " + e.name + "." + path;
    if (!resolve(greg(section).root, root_of(section, e), path, &rs, &err) || !leaf_of(rs[0].node.t, &f) ||
        !parse_leaf(f, value, nullptr, b, &reset, &err))
        return errs->push_back(what + ": " + err), 0;
    const uintptr_t at = rs[0].node.addr + f.offset;
    if (reset) store_drop(owner, at);
    else if (!store_put(owner, seq, GD_KIND_BASE + section, e.id, 0, -1, at, f.bytes, b, source)) return errs->push_back(what + ": not readable"), 0;
    g_applied.push_back(e.name + "." + path);
    return 1;
}
void after_changes() {
    ++g_after;
    std::string err;
    store_flush(&err);
}
bool reset_path(KilnOwner owner, uint32_t section, const GEntry& e, const std::string& path) {
    std::vector<Resolved> rs;
    std::string err;
    Field f;
    return resolve(greg(section).root, root_of(section, e), path, &rs, &err) && leaf_of(rs[0].node.t, &f) &&
           store_drop(owner, rs[0].node.addr + f.offset);
}
bool entry_modified(uint32_t, uint32_t) { return false; }
uint32_t changed_entries(uint32_t, std::vector<uint32_t>*) { return 0; }
gjson leaf_json(const Field& f, const uint8_t* b, bool) {
    if (f.vt == KILN_CV_FLOAT) {
        float x;
        std::memcpy(&x, b, 4);
        return x;
    }
    uint32_t x;
    std::memcpy(&x, b, 4);
    return x;
}
gjson node_json(const Node&, int) { return gjson::object(); }
void enumerate(Root, Node, const std::string&, size_t, const std::function<void(const std::string&, const Node&, const Field&)>&) {}
std::string entry_key(uint32_t, const GEntry& e) { return e.name; }
const char* res_via() { return "the test"; }
// a world: kiln.gamedata's items are kiln.content's (refresh_items)
bool build_sections(uintptr_t, std::string*) {
    for (GRegistry& r : g_sections) r.clear();
    GRegistry& I = g_sections[KILN_GD_ITEMS];
    I.section = KILN_GD_ITEMS, I.label = "items", I.qtype = "keen::ItemInfo", I.type = &g_root, I.root = Root::Plain;
    for (const Entry& e : reg(KILN_CONTENT_ITEMS).entries) {
        GEntry g;
        g.id = e.id, g.name = e.name, g.addr = e.addr;
        std::memcpy(g.guid, e.guid, 16);
        I.add(std::move(g));
    }
    I.available = true;
    return true;
}
void changes_boot() {}
void changes_tick() {}
void changes_world_reset() {}
void ext_world_reset() {}
void clones_boot() {}
void clones_tick(uint64_t) {}
void clones_world_ready(uintptr_t, uint32_t) {}
void clones_world_reset() {}
void clones_owner_revoked(KilnOwner) {}
void configs_build() {}
gjson configs_json() { return gjson::array(); }
gjson clones_status() { return gjson::object(); }
std::string clones_json() { return "[]"; }
std::string externals_json() { return "[]"; }
std::string waiting_json() { return "[]"; }
KilnResult register_external(const External&) { return KILN_ERR_UNAVAILABLE; }
KilnResult unregister_external(const std::string&) { return KILN_ERR_UNAVAILABLE; }
KilnResult clones_define(KilnOwner, uint32_t, const std::string&, bool, const std::string&, std::string*) { return KILN_ERR_UNAVAILABLE; }
KilnResult define_buff_result(KilnOwner, const std::string&, uint32_t, KilnDefinitionReply*, std::string*) { return KILN_ERR_UNAVAILABLE; }
KilnResult buff_receipt(const uint8_t[16], KilnDefinitionReply*, std::string*) { return KILN_ERR_UNAVAILABLE; }
void buff_budget(KilnCapacityInfo*) {}
}  // namespace gd
}  // namespace kc

// ============================================================================================= the cases =========
namespace {
const KilnGamedataApi* g_gd = nullptr;  // the table kiln.content registers (gd_boot)
KilnResult KILN_CALL fake_register(KilnOwner, KilnStr name, const void* table) {
    if (std::string(name.ptr, name.len) == KILN_GAMEDATA_SERVICE) g_gd = static_cast<const KilnGamedataApi*>(table);
    return KILN_OK;
}
const void* KILN_CALL fake_service(KilnStr, uint32_t) { return nullptr; }
bool KILN_CALL fake_on_world_thread(uint32_t) { return true; }
KilnOwner KILN_CALL fake_owner_create(KilnStr) {  // the registry's own owners (registry_owner, stand-ins), as the null API's
    static KilnOwner next = 0x7E610001;
    return next++;
}
KilnApi g_fake_api = [] {
    KilnApi a{};
    a.size = sizeof a;
    a.owner_create = &fake_owner_create;
    a.register_service = &fake_register;
    a.service = &fake_service;
    a.on_world_thread = &fake_on_world_thread;
    return a;
}();

// A world of n bench items with kiln.gamedata ready over it (its items: kiln.content's, the world's three first; bench item i at 3 + i).
void gd_bench(size_t n) {
    codefront::forget(77), codefront::forget(78);  // what a failed case before left
    bench_world(n);
    kc::gd::g_applied.clear();
    g_fell.clear();
    kc::gd_world_ready(A(0x1000), KILN_WORLD_SERVER);
}
uint32_t bench_id(size_t i) { return 0x70000 + static_cast<uint32_t>(i); }
KilnStr ks(const std::string& s) { return KilnStr{s.data(), s.size()}; }
// GameDataEntry.SetJson as the managed side calls it: rc, and the report it hands back
KilnResult gd_set(KilnOwner owner, size_t i, const std::string& value, const std::string& path = "maxStackSize", std::string* report = nullptr) {
    char rep[8192] = {};
    size_t len = 0;
    const KilnResult rc = g_gd->set_json(owner, KILN_GD_ITEMS, bench_id(i), ks(path), ks(value), rep, sizeof rep, &len);
    if (report) *report = std::string(rep, std::min(len, sizeof rep - 1));
    return rc;
}
int64_t gd_get(size_t i, const std::string& path = "maxStackSize") {
    KilnContentValue cur{}, orig{};
    return g_gd->get(KILN_GD_ITEMS, bench_id(i), ks(path), &cur, &orig) == KILN_OK ? cur.i : -1;
}
kc::gjson gd_get_json(size_t i, const std::string& path = "maxStackSize") {
    char b[4096] = {};
    size_t len = 0;
    const KilnResult rc = g_gd->get_json(KILN_GD_ITEMS, bench_id(i), ks(path), b, sizeof b, &len);
    return rc == KILN_OK ? kc::gjson::parse(std::string(b, len), nullptr, false) : kc::gjson();
}
bool logged(const std::string& text) {
    return std::any_of(g_log_lines.begin(), g_log_lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
}
const std::string kOk = R"({"applied":1,"errors":[]})";

// n GameDataEntry.Set writes of one field per entry: one registry turn at the step's Post (was: n turns, n(n+1)/2 edits composed).
void gd_gate_writes_one_turn() {
    constexpr size_t N = 200;
    gd_bench(N);
    GateCost cost;
    bool reported = true;
    for (size_t i = 0; i < N; ++i) {
        std::string rep;
        reported = gd_set(77, i, std::to_string(100 + i), "maxStackSize", &rep) == KILN_OK && rep == kOk && reported;
        cost.look(77);
    }
    const size_t before = cost.turns;
    const bool waited = bench_at(0) == 10;
    codefront::settle();  // the step's Post (kiln.content's on_post_settle)
    cost.look(77);
    size_t landed = 0;
    for (size_t i = 0; i < N; ++i) landed += bench_at(i) == 100 + i;
    check(reported && before == 0 && waited && cost.turns == 1 && cost.edits == N && landed == N && g_fell.empty() && kc::gd::g_applied.empty(),
          "200 GameDataEntry.Set writes, each reported applied: no turn while they run, one turn of 200 edits at the Post: " + std::to_string(before) +
              " turn(s) before, " + std::to_string(cost.turns) + " turn(s), " + std::to_string(cost.edits) + " edit(s), " + std::to_string(landed) +
              " landed, " + std::to_string(kc::gd::g_applied.size()) + " in the code band");
    codefront::forget(77);
    g_generations.clear();
    g_stage_extra = {};
}

// What a read lands: what it can see, nothing else.
void gd_gate_writes_reads_see() {
    gd_bench(8);
    GateCost cost;
    gd_set(77, 0, "100");
    check(gd_get(0) == 100, "read-after-write: a Get of the written field lands it first (100)");
    cost.look(77);
    const size_t turns = cost.turns;
    gd_set(77, 1, "101");
    KilnGdEntry e{};
    e.size = sizeof e;
    const bool looked_away = g_gd->count(KILN_GD_ITEMS) == 3 + 8 && gd_get(2) == 10 && gd_get(1, "rarity") == 0 &&
                             g_gd->entry_at(KILN_GD_ITEMS, 3 + 3, &e) == KILN_OK && g_gd->find(KILN_GD_ITEMS, ks(bench_name(2)), &e) == KILN_OK &&
                             gd_get_json(4).value("value", 0) == 10;
    cost.look(77);
    check(looked_away && cost.turns == turns && bench_at(1) == 10,
          "Count, reads of other entries and of another field of the written one land nothing: " + std::to_string(cost.turns - turns) + " turn(s), " +
              std::to_string(bench_at(1)));
    check(g_gd->entry_at(KILN_GD_ITEMS, 3 + 1, &e) == KILN_OK && e.id == bench_id(1) && bench_at(1) == 101,
          "a lookup of the written entry (its MODIFIED flag) lands it: " + std::to_string(bench_at(1)));
    cost.look(77);
    const size_t t3 = cost.turns;
    gd_set(77, 3, "50"), gd_set(77, 3, "90");
    check(g_gd->find(KILN_GD_ITEMS, ks(lower(bench_name(3))), &e) == KILN_OK && bench_at(3) == 90 && (cost.look(77), cost.turns == t3 + 1),
          "a Find in another spelling lands it; the last write wins (90), one turn");
    gd_set(77, 4, "44");
    check(gd_get_json(4).value("value", 0) == 44, "a GetJson of the written field lands it (44)");
    gd_set(77, 5, "55");
    const bool content_other = content_read(bench_name(5), 4, 4), content_same = content_read(bench_name(5), 0, 4);
    check(!content_other && content_same && bench_at(5) == 55, "kiln.content's read of those bytes lands a GameData write, of other bytes nothing (55)");
    put(77, bench_name(6), 66);  // ContentEntry.Set
    check(gd_get(6, "rarity") == 0 && bench_at(6) == 10 && gd_get(6) == 66, "a GameData read of what a ContentEntry write changes lands it (66), of other bytes nothing");
    cost.look(77);
    const size_t t0 = cost.turns;
    gd_set(77, 7, "70"), put(77, bench_name(7), 71), gd_set(77, 7, "72");
    codefront::settle();
    cost.look(77);
    check(bench_at(7) == 72 && cost.turns == t0 + 1, "GameDataEntry and ContentEntry writes of one field: the last wins, one turn (72)");
    codefront::forget(77);
    g_generations.clear();
    g_stage_extra = {};
}

// A write the registry refuses at its turn ends as today's refusal of it: kiln.log names it, then the code band (apply_value), the
// write having reported applied; a value the code band cannot take is its own turn at once, its errors in the report as before.
void gd_gate_writes_refusal() {
    gd_bench(8);
    g_log_lines.clear();
    std::string rep;
    // itemLevelRange.minLevel: one to one, refused at its turn (the bench base did not read it); entry 7's place has no neighbour
    const KilnResult rc = gd_set(77, 7, "3", "itemLevelRange.minLevel", &rep);
    const bool waited = at<uint32_t>(BENCH_AT + 16 * 7 + 0x10) == 0 && kc::gd::g_applied.empty();
    gd_set(77, 6, "60");
    codefront::settle();
    check(rc == KILN_OK && rep == kOk && waited && at<uint32_t>(BENCH_AT + 16 * 7 + 0x10) == 3 && bench_at(6) == 60 &&
              kc::gd::g_applied == std::vector<std::string>{"Bench_0007.itemLevelRange.minLevel"} &&
              logged("change (built for the Gate): items Bench_0007.itemLevelRange.minLevel stays a GameDataEntry code write"),
          "a refused write: applied at the write, the code band at its turn, said in kiln.log; the other write landed: " + rep);
    g_log_lines.clear();
    const KilnResult bad = gd_set(77, 5, "-4", "maxStackSize", &rep);  // u32: the code band cannot take it
    const auto r = kc::gjson::parse(rep, nullptr, false);
    check(bad == KILN_ERR_INVALID_ARGUMENT && r.value("applied", -1) == 0 && r.contains("errors") && r["errors"].size() == 1 && bench_at(5) == 10,
          "a value the code band cannot take: its own turn now, refused with its errors in the report as before: " + rep);
    // its code write of a path no Kiln field is (stays the code band at once) lands after what waits of it
    gd_set(77, 4, "40");
    check(gd_set(77, 3, "7", "perkIds[0]", &rep) == KILN_OK && bench_at(4) == 40 && rep == kOk, "its code write lands what waits of it first");
    codefront::forget(77);
    g_generations.clear();
    g_stage_extra = {};
}

// A read-then-write loop over the registry (foreach over GameData.Items: EntryAt, Get, GetJson as GameDataEntry.Get reads an int,
// Set, then a read of another field of the entry): its reads never see a write that waits, one turn.
void gd_gate_writes_read_loop() {
    const char* list = std::getenv("KILN_GD_LOOP_N");
    const std::string ns = list && *list ? list : "300";
    for (size_t at_ = 0; at_ < ns.size();) {
        const size_t comma = ns.find(',', at_);
        const size_t n = std::stoul(ns.substr(at_, comma - at_));
        at_ = comma == std::string::npos ? ns.size() : comma + 1;
        gd_bench(n);
        GateCost cost;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < n; ++i) {
            KilnGdEntry e{};
            e.size = sizeof e;
            g_gd->entry_at(KILN_GD_ITEMS, static_cast<uint32_t>(3 + i), &e);
            const int64_t v = gd_get(i);
            gd_get_json(i);
            gd_set(77, i, std::to_string(v * 10 + static_cast<int64_t>(i % 50)));
            gd_get(i, "rarity");
            cost.look(77);
        }
        codefront::settle();  // the step's Post
        cost.look(77);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        size_t landed = 0;
        for (size_t i = 0; i < n; ++i) landed += bench_at(i) == 100 + i % 50;
        std::printf("gamedata reads-then-writes n=%zu: %.1f ms, %zu registry turn(s), %zu edit(s) serialized, %zu to the code band, %zu landed\n",
                    n, ms, cost.turns, cost.edits, kc::gd::g_applied.size(), landed);
        if (!list)
            check(cost.turns == 1 && cost.edits == n && landed == n && kc::gd::g_applied.empty(),
                  "a loop that reads each entry, then writes it: " + std::to_string(cost.turns) + " turn(s), " + std::to_string(cost.edits) +
                      " edit(s), " + std::to_string(landed) + " of " + std::to_string(n) + " landed");
        codefront::forget(77);
    }
    g_generations.clear();
    g_stage_extra = {};
}

// KILN_GD_COST_N="300,1000,3000" (gate_writes_cost_test.sh, -O2): n writes alone, the numbers; no checks.
void gd_gate_writes_cost() {
    const char* list = std::getenv("KILN_GD_COST_N");
    const std::string ns = list && *list ? list : "300";
    for (size_t at_ = 0; at_ < ns.size();) {
        const size_t comma = ns.find(',', at_);
        const size_t n = std::stoul(ns.substr(at_, comma - at_));
        at_ = comma == std::string::npos ? ns.size() : comma + 1;
        gd_bench(n);
        GateCost cost;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < n; ++i) {
            gd_set(77, i, std::to_string(100 + i % 50));
            cost.look(77);
        }
        const double write_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        codefront::settle();  // the step's Post
        cost.look(77);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        size_t landed = 0;
        for (size_t i = 0; i < n; ++i) landed += bench_at(i) == 100 + i % 50;
        std::printf("gamedata writes n=%zu: %.1f ms (writes %.1f ms, landing %.1f ms), %zu registry turn(s), %zu edit(s) serialized, %zu to the code "
                    "band, %zu landed\n", n, ms, write_ms, ms - write_ms, cost.turns, cost.edits, kc::gd::g_applied.size(), landed);
        codefront::forget(77);
    }
    g_generations.clear();
    g_stage_extra = {};
}
}  // namespace

int main() {
    std::vector<std::string> errs;
    g_regmap = std::make_shared<registry::map::RegMap>();
    if (!registry::map::load_dir(KILN_REGMAP_DIR, "server", "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2", g_regmap.get(), &errs)) return 2;
    kc::g_api = &g_fake_api;
    kc::gd_boot();
    if (!g_gd) return std::printf("gamedata-gate-writes: kiln.gamedata's table was not registered\n"), 2;
    const std::pair<const char*, void (*)()> tests[] = {
        {"gd_gate_writes_one_turn", gd_gate_writes_one_turn},
        {"gd_gate_writes_reads_see", gd_gate_writes_reads_see},
        {"gd_gate_writes_refusal", gd_gate_writes_refusal},
        {"gd_gate_writes_read_loop", gd_gate_writes_read_loop},
        {"gd_gate_writes_cost", gd_gate_writes_cost},
    };
    int failed = 0;
    const char* only = std::getenv("KILN_TEST_ONLY");
    for (auto& [name, fn] : tests) {
        if (only && *only && std::string(name) != only) continue;
        if ((!only || !*only) && std::string(name) == "gd_gate_writes_cost") continue;  // numbers only (gate_writes_cost_test.sh)
        try {
            fn();
            std::printf("ok   %s\n", name);
        } catch (const std::exception& e) {
            ++failed;
            std::printf("FAIL %s: %s\n", name, e.what());
        }
    }
    std::printf("gamedata gate writes: %d checks, %d failed tests\n", checks, failed);
    return failed ? 1 : 0;
}
