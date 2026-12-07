// SPDX-License-Identifier: MIT
// kiln.content registry stage: the stage runner (registry/stage.cpp, slice S11) and the boot back-end's bridge
// (registry/boot_bridge.cpp, slice S10) on the host, with ASan/UBSan, over a fake tree view of the game's data and an
// in-memory data folder: a mod's data section in load order, refusals of fields this build does not map (loud, in
// registry.json and the log), an old boot patch below a registry edit of the same field (the registry wins, reported), a
// game recipe removed with the item it needs, registry.json and its phases, the id table and the plan written to the data
// folder, a second start from the cache giving the same registry.json, Kiln.Host's order, a native stage callback's edits,
// the registry's writes on a resource's bytes after the old documents.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>

#include "services/kiln_caps.h"
#include "../registry/boot_hooks.h"
#include "../registry/plan_cache.h"
#include <cstdlib>
#include "../registry/replay.h"
#include "../registry/schema_ir.h"
#include "../registry/stage.h"
#include "../registry/declared.h"
#include "../../../core/src/services/boot_gamedata.h"  // J3c: a record's digest (the join's view)

namespace kc {
std::string guid_text(const uint8_t g[16]);
bool guid_parse(const std::string& s, uint8_t out[16]);
namespace rbtest {
void knowledge_type();
void balance_type();  // keen::BalancingTable {playerLevelCap u32 +0, skillPointsPerLevel u32 +4}, 8 bytes
void scene_type();    // keen::SceneResource {flag +0, noBuildZones BlobArray<Zone {min, max WorldPosition, marker u8}> +8, tail +16}
void template_types();  // keen::ecs::TemplateResource with InventorySetup, InventoryCraftingStock, FuelCraftingStock, Health
void difficulty_preset_types();  // the real root/preset/settings layout, reflected enum identity, a float, enum and time
std::vector<uint8_t> template_bytes(const std::vector<std::tuple<uint32_t, uint32_t, uint8_t>>& comps);  // (hash, size, first byte)
// 0.2.0-dev.32.2 (client-looks): the client's UI bundle's difficulty options (the game's member names) and their steps
extern const char* const kUiOptions[29];
std::vector<float> ui_steps(size_t i);
}
}  // namespace kc

namespace {
using namespace kc::registry;
int checks = 0;
void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
    ++checks;
}
std::string g(int n) {
    char b[40];
    std::snprintf(b, sizeof b, "%08x-0000-4000-8000-%012x", n, n);
    return b;
}
KilnAssetKey key_of(const std::string& guid, const std::string& type) {
    KilnAssetKey k{};
    kc::guid_parse(guid, k.guid);
    k.type = kiln::boot_gd::fnv1a32(type);
    return k;
}
const char* kBalance = "82706b40-61b1-4b8f-8b23-dcec6971bda1";
const std::string kExe = "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2";
const std::string kClientExe = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77";

void registry_caps(const std::string& dir) {
    struct Row {
        uint32_t state, reason;
        std::string detail;
    };
    using Rows = std::map<std::string, Row>;
    constexpr std::string_view name_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/-";
    auto run = [&](const std::string& side, const std::string& exe,
                   const std::function<void(map::RegMap&)>& adjust = {}) {
        Rows rows;
        stage::Env e;
        e.side = side;
        e.exe_sha256 = exe;
        unsigned loads = 0;
        e.regmap = [&](map::RegMap* rm, std::vector<std::string>* errs) {
            ++loads;
            const bool ok = map::load_dir(dir, side, exe, rm, errs);
            if (adjust) adjust(*rm);
            return ok;
        };
        e.report_cap = [&](const std::string& name, uint32_t state, uint32_t reason, const std::string& detail) {
            check(loads == 1, "reports use the loaded regmap");
            check(!name.empty() && name.size() <= KILN_CAP_NAME_MAX && name.find_first_not_of(name_chars) == std::string::npos,
                  "valid kiln.caps name: " + name);
            check(rows.size() < KILN_CAP_OWNER_MAX, "fits kiln.caps owner limit");
            check(rows.emplace(name, Row{state, reason, detail}).second, "row reported once: " + name);
            return KILN_OK;
        };
        stage::Runner runner(std::move(e));
        // Schema queries can load the regmap before resources-ready.
        if (side == "server" && exe == kExe) runner.schema_json();
        runner.run({});
        runner.run({});
        check(rows.size() == std::size(gen::kRegistries) + std::size(gen::kFields), "one capability per registry and field");
        return rows;
    };
    const auto server = run("server", kExe);
    for (const auto& r : gen::kRegistries) {
        // 0.2.0-dev.32.2 (client-looks): a registry every field of which a client owns is the wrong side on a server, not unmapped
        bool client_only = r.count > 0;
        for (size_t i = r.first; i < r.first + r.count; ++i) client_only = client_only && gen::kFields[i].side == gen::Side::Client;
        const auto& row = server.at(std::string("registry.") + r.name);
        if (client_only) check(row.state == KILN_CAP_UNAVAILABLE && row.reason == KILN_CAP_REASON_WRONG_SIDE, "a client's registry on a server: " + std::string(r.name));
        else check(row.state == KILN_CAP_AVAILABLE, "verified registry: " + std::string(r.name));
    }
    for (const auto& f : gen::kFields) {
        std::string path = f.path;
        if (const auto pos = path.find("[]"); pos != std::string::npos) path.erase(pos, 2);
        const auto& row = server.at(std::string("registry.") + f.registry + "." + path);
        const char* applies = f.applies == gen::Applies::Now ? "now" : f.applies == gen::Applies::WorldLoad ? "worldLoad" : "restart";
        check(row.detail.find(std::string("applies: ") + applies) != std::string::npos, "schema applies in " + path + " detail");
    }
    auto expect = [&](const Rows& rows, const char* name, uint32_t reason, const char* detail) {
        const Row& row = rows.at(name);
        check(row.state == (reason == KILN_CAP_REASON_NONE ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE) &&
                  row.reason == reason && row.detail.find(detail) != std::string::npos,
              std::string(name) + " reports " + detail + ": " + row.detail);
    };
    expect(server, "registry.items.power", KILN_CAP_REASON_NONE, "applies: now");
    expect(server, "registry.items.maxStack", KILN_CAP_REASON_NONE, "applies: worldLoad");
    expect(server, "registry.balance.levelCap", KILN_CAP_REASON_NONE, "applies: restart");
    expect(server, "registry.recipes.inputs.count", KILN_CAP_REASON_NONE, "applies: now");
    expect(server, "registry.items.fuel.burnTime", KILN_CAP_REASON_SYMBOL_MISSING, "unverified");
    expect(server, "registry.recipes.unlock", KILN_CAP_REASON_WRONG_SIDE, "client");
    // dev.32: the skills and stations registries' rows, and recipes.station now that it names a stations id
    expect(server, "registry.skills", KILN_CAP_REASON_NONE, "verified");
    expect(server, "registry.skills.cost", KILN_CAP_REASON_NONE, "applies: now");
    expect(server, "registry.skills.unlocks", KILN_CAP_REASON_NONE, "applies: now");
    expect(server, "registry.stations", KILN_CAP_REASON_NONE, "verified");
    expect(server, "registry.stations.npc", KILN_CAP_REASON_NONE, "applies: restart");
    expect(server, "registry.recipes.station", KILN_CAP_REASON_NONE, "applies: restart");
    // review of R2d: a raw map's row says it is raw (its mechanics proven, never a key's meaning); a named field's never does
    expect(server, "registry.buffs.configs", KILN_CAP_REASON_NONE, "raw: what a key means is not proven");
    check(server.at("registry.buffs.magnitude").detail.find("raw") == std::string::npos, "a named field's capability is not raw: " +
                                                                                          server.at("registry.buffs.magnitude").detail);

    const auto client = run("client", kClientExe);
    expect(client, "registry.recipes.unlock", KILN_CAP_REASON_NONE, "applies: now");
    expect(server, "registry.difficultyUi.enemyDamage", KILN_CAP_REASON_WRONG_SIDE, "client only");
    expect(client, "registry.difficultyUi", KILN_CAP_REASON_NONE, "verified");
    expect(client, "registry.difficultyUi.enemyDamage", KILN_CAP_REASON_NONE, "applies: restart");
    const auto missing_client_unlock = run("client", kClientExe, [](map::RegMap& rm) {
        rm.build.rows.erase("recipes.unlock");
    });
    expect(missing_client_unlock, "registry.recipes.unlock", KILN_CAP_REASON_SYMBOL_MISSING, "unmapped");

    const auto unknown = run("server", std::string(64, '0'));
    expect(unknown, "registry.items", KILN_CAP_REASON_POLICY, "unverified");
    expect(unknown, "registry.items.power", KILN_CAP_REASON_POLICY, "unverified");
    const auto unverified_build = run("server", kExe, [](map::RegMap& rm) { rm.build.verified = false; });
    expect(unverified_build, "registry.items.power", KILN_CAP_REASON_POLICY, "unverified");
    // review3 S4: a record proven on another regmap/common enables nothing and is not called a verified one
    const auto other_mapping = run("server", kExe, [](map::RegMap& rm) { rm.build.regmap_digest = std::string(64, 'b'); });
    expect(other_mapping, "registry.items.power", KILN_CAP_REASON_POLICY, "unverified regmap record");
    expect(other_mapping, "registry.items", KILN_CAP_REASON_POLICY, "unverified regmap record");
    const auto incomplete = run("server", kExe, [](map::RegMap& rm) {
        rm.build.rows["items.power"] = map::BuildRow::Changed;
        rm.registries.erase("balance");
    });
    expect(incomplete, "registry.items.power", KILN_CAP_REASON_SYMBOL_MISSING, "unmapped");
    expect(incomplete, "registry.items", KILN_CAP_REASON_NONE, "verified");
    expect(incomplete, "registry.balance", KILN_CAP_REASON_SYMBOL_MISSING, "unmapped");
    expect(incomplete, "registry.balance.levelCap", KILN_CAP_REASON_SYMBOL_MISSING, "unmapped");
}

struct TreeView final : kiln::boot_view::BaseView {
    std::map<std::string, json> values;
    std::map<std::string, std::vector<std::string>> types;
    std::set<std::string> served;
    bool released = false;
    const char* source() const override { return "live"; }
    bool ready(std::string*) override { return true; }
    std::string digest() override {
        std::string d;
        for (const std::string& s : served) d += s + values[s].dump();
        return kiln::boot_gd::hex_of(kiln::boot_gd::sha256(d));
    }
    KilnResult tree(std::string_view q, size_t cap, size_t, uint64_t, std::string* out, size_t* req, size_t*, std::string* why) override {
        const std::string guid(q.substr(9, 36));
        const auto it = values.find(guid);
        if (it == values.end()) return *why = "none", KILN_ERR_NOT_FOUND;
        const std::string text = json{{"value", it->second}}.dump();
        if (text.size() + 1 > cap) return *req = text.size() + 1, KILN_ERR_BUFFER_TOO_SMALL;
        served.insert(guid);
        *out = text;
        return KILN_OK;
    }
    KilnResult bytes(const KilnAssetKey&, size_t, std::string*, std::string* why) override { return *why = "trees", KILN_ERR_UNAVAILABLE; }
    void release() override { released = true; }
    void add(const std::string& type, const std::string& guid, json v) {
        types[type].push_back(guid);
        values[guid] = std::move(v);
    }
};

const char* kLootItems = "3064d35d-7342-40ca-bdc9-aad58f83bf45";  // lootRules' one resource (regmap/common/lootRules.json)
TreeView world() {
    TreeView v;
    auto item = [&](int n, const std::string& name, int stack) {
        v.add("keen::ItemInfo", g(n), {{"itemId", 1000 + n}, {"objectId", g(n)}, {"debugName", name}, {"maxStackSize", stack}, {"rarity", "Common"},
                                       {"damageSetup", {{"dmgMod", 0.0}, {"speedMod", 1.0}, {"isSet", false}}}, {"itemLevelRange", {{"minLevel", 1}, {"maxLevel", 1}}}});
    };
    item(1, "Material_T1_Wood_Logs", 10);
    item(2, "Plank", 20);
    json in = {{"itemStack", {{"item", 1001}, {"itemRef", g(1)}, {"count", 3}}}, {"inputItemCategory", {{"category", 0}, {"categoryRef", "none"}, {"count", 0}}}};
    v.add("keen::RecipeRegistryResource", g(100),
          {{"recipes", json::array({{{"debugName", "Craft_Planks"}, {"recipeGuid", g(101)}, {"recipeId", 5001}, {"input", json::array({in})},
                                     {"output", json::array({{{"item", 1002}, {"itemRef", g(2)}, {"count", 1}}})}, {"craftingDuration", 2.0}}})},
           {"inputCategories", json::array()}});
    v.add("keen::LootableItemsResource", kLootItems, {{"globalRarityDropRates", json::array({40.0, 30.0, 20.0, 8.0, 2.0})},
                                                  {"items", json::array({{{"itemId", 1002}, {"stackSizeMin", 1}, {"stackSizeMax", 2}}})}});
    // the random loot tables (lootRules / randomLoot): one label table by its id, one world table named after its first chest
    auto table = [](const char* mode, double weight) {
        json r = json::array();
        for (int i = 0; i < 5; ++i) r.push_back({{"mode", mode}, {"value", weight}});
        return json{{"modifier", {{"level", {{"mode", "None"}, {"value", 0.0}}}, {"levelOffset", {{"mode", "None"}, {"value", 0.0}}},
                                  {"levelOffsetRangeMin", 0.0}, {"levelOffsetRangeMax", 0.0}, {"rarities", r}}}};
    };
    json labels = json::array({table("Set", 20.0)});
    labels[0]["id"] = 0x80943338u;
    v.add("keen::DefaultLootLabelCollectionResource", g(500), {{"lootSettings", labels}});
    v.add("keen::SceneRandomLootResource", g(600), {{"lootSettings", json::array({table("None", 0.0)})},
                                                    {"lootContainer", json::array({{{"nodeId", {{"value", 0x38db0fdcu}}}, {"lootSettingsIndex", 0}}})}});
    v.add("keen::ecs::DefaultInventoryResource", g(300), {{"rootGroup", {{"stacks", json::array({{{"item", 1002}, {"itemRef", g(2)}, {"countMin", 1}, {"countMax", 1}, {"spawnProbability", 1.0}, {"weight", 1.0}}})}}}});
    v.add("keen::ecs::TemplateResource", g(400), {{"name", "Chest_A"}, {"components", json::array({{{"$type", "DefaultInventory"}, {"defaultInventory", g(300)}}})}});
    v.add("keen::BalancingTable", kBalance, {{"playerLevelCap", 50}, {"skillPointsPerLevel", 2}, {"genericWeaponSeed", 10.0}, {"powerCreepWeapon", 0.15},
                                             {"armorSetup", {{"offset", 23.0}, {"gradient", 15.0}}}, {"durabilityStart", 100.0},
                                             {"buildzoneSizesPerAltarLevel", json::array({{{"x", 40.0}, {"y", 40.0}, {"z", 40.0}},
                                                                                          {{"x", 60.0}, {"y", 60.0}, {"z", 60.0}},
                                                                                          {{"x", 80.0}, {"y", 80.0}, {"z", 80.0}}})}});
    return v;
}

struct Files {
    std::map<std::string, std::string> data;
    std::string report;
    std::vector<std::string> log;
    std::map<std::string, int64_t> times;  // a data file's last write (a clock of this fake: later writes are larger)
    int64_t clock = 1000;
    std::vector<std::string> removed;     // data files the stage removed, in order
};

stage::Env env_of(TreeView* view, Files* files, const std::string& regmap_dir, std::vector<stage::Env::DataFile> (*data)(const Schema&)) {
    stage::Env e;
    e.side = "server", e.exe_sha256 = kExe, e.kiln_version = "0.2.0-test", e.pid = 7;
    e.now = [] { return std::string("2026-11-21T00:00:00Z"); };
    e.source = [view](std::string*) {
        return model::tree_source(*view, [view](const std::string& type, std::vector<KilnAssetKey>* out, std::string*) {
            for (const std::string& gu : view->types[type]) out->push_back(key_of(gu, type));
            return true;
        });
    };
    e.regmap = [regmap_dir](map::RegMap* out, std::vector<std::string>* errs) { return map::load_dir(regmap_dir, "server", kExe, out, errs); };
    e.data = data;
    e.folders = [] { return std::vector<std::pair<std::string, std::string>>{{"oldmod", "1.0.0"}, {"bigmod", "2.0.0"}, {"late", "1.0.0"}}; };
    e.write_report = [files](const std::string& t) { return files->report = t, true; };
    e.write_data = [files](const std::string& rel, const std::string& t) { return files->data[rel] = t, files->times[rel] = ++files->clock, true; };
    e.read_data = [files](const std::string& rel) -> std::optional<std::string> {
        const auto it = files->data.find(rel);
        if (it == files->data.end()) return std::nullopt;
        return it->second;
    };
    e.list_data = [files](const std::string& dir) {
        std::vector<stage::Env::DataEntry> out;
        const std::string prefix = dir + "/";
        for (const auto& [rel, text] : files->data)
            if (rel.rfind(prefix, 0) == 0 && rel.find('/', prefix.size()) == std::string::npos)
                out.push_back({rel.substr(prefix.size()), files->times.count(rel) ? files->times.at(rel) : 0});
        return out;
    };
    e.remove_data = [files](const std::string& rel) {
        files->removed.push_back(rel);
        files->times.erase(rel);
        return files->data.erase(rel) == 1;
    };
    e.log = [files](int level, const std::string& l) { files->log.push_back(std::to_string(level) + " " + l); };
    return e;
}

std::vector<stage::Env::DataFile> sections(const Schema& schema) {
    const std::string big = R"({"registry": {"alter": [
        {"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 4}},
        {"registry": "items", "select": {"id": "game:plank"}, "field": "fuel.burnTime", "op": 30},
        {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60},
        {"registry": "items", "entry": "remove", "select": {"id": "game:material_t1_wood_logs"}}]}})";
    const std::string late = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 2}}]}})";
    auto out = stage::read_sections("bigmod", "2.0.0", {{"content/b.json", big}, {"content/a.json", "{\"items\": {}}"}}, schema);
    auto l = stage::read_sections("late", "1.0.0", {{"content/x.json", late}}, schema);
    out.insert(out.end(), l.begin(), l.end());
    return out;
}

std::vector<boothook::OldDoc> old_patch() {
    boothook::OldDoc d;
    d.mod = "oldmod", d.key = "cap";
    d.res = key_of(kBalance, "keen::BalancingTable");
    d.type = "keen::BalancingTable";
    d.sets = {{"playerLevelCap", 55}, {"skillPointsPerLevel", {{"mul", 2}}}};
    return {d};
}

void client_only_stage(const std::string& dir) {
    auto run = [&](Files& files, const std::string& side, int personal, bool only_client_source = false, bool failed_local = false,
                   const std::string& ownership = "localOnly") {
        TreeView view = world();
        files.data["ids-" + side + "-" + kExe + ".json"] = "{}";
        auto e = env_of(&view, &files, dir, nullptr);
        e.side = side; e.prepare_live = true;
        e.schema = generated_schema();
        auto& field = e.schema->registries.at("balance").fields.at("skillPointsPerLevel");
        field.side = ownership == "localOnly" ? "client" : "both";
        field.joined_client = ownership;
        auto load = e.regmap;
        e.regmap = [=](map::RegMap* rm, std::vector<std::string>* errors) {
            const bool ok = load(rm, errors); rm->side = side;
            if (only_client_source) {
                rm->registries.at("balance").entries.side = "client";
                rm->registries.at("balance").entries.resource_type = "keen::MissingClientTable";
            }
            return ok;
        };
        e.data = [=](const Schema& schema) {
            json edits = json::array();
            if (!only_client_source) edits.push_back({{"registry", "balance"}, {"select", "game:balance"}, {"field", "levelCap"}, {"op", 60}});
            edits.push_back({{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPointsPerLevel"}, {"op", personal}});
            return stage::read_sections("mixed", "1", {{"content/mixed.json", json{{"registry", {{"alter", edits}}}}.dump()}}, schema);
        };
        stage::Runner runner(std::move(e)); runner.set_order(R"([{"mod":"mixed","version":"1","side":"both","registry":true}])");
        const auto boot = runner.run({});
        size_t shared = 0, local = 0;
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& resource : boot) for (const auto& f : resource.fields) {
            const bool own = f.field.field == "skillPointsPerLevel";
            own ? ++local : ++shared;
            outcomes.push_back({f.field, !(own && failed_local), Value::integer(own ? personal : 60), "test: local write failed"});
        }
        runner.finish(outcomes);
        check(local == (side == "client" && !only_client_source ? 1u : 0u), "only the client plans its local field");
        check(shared == (only_client_source ? 0u : 1u), "shared edit survives local skips");
        return json::parse(files.report);
    };
    Files server_files, client_files;
    const json server = run(server_files, "server", 3), client = run(client_files, "client", 3);
    check(server["counts"]["refused"] == 0 && server["counts"]["skipped"] == 1 && server["skipped"].size() == 1,
          "server reports an informational skip, not an error: " + server.dump());
    check(server["skipped"][0]["reason"] == "client-only field: it applies on each player's own game", "client-only skip reason");
    bool info = false;
    for (const auto& line : server_files.log) if (line.find("client-only field:") != std::string::npos) {
        check(line.rfind("0 ", 0) == 0, "client-only skip is INFO: " + line); info = true;
    }
    check(info, "skip appears in kiln.log");
    check(server["bootSync"].is_object() && server["bootSync"] == client["bootSync"], "shared join contract is identical on both processes");
    Files changed;
    const json changed_client = run(changed, "client", 4);
    check(client["fields"] != changed_client["fields"], "local report changes with the personal value");
    check(client["plan"]["hash"] != changed_client["plan"]["hash"], "personal edits remain part of the local plan identity");
    const auto saved = json::parse(client_files.data.at("plans/" + client["plan"]["hash"].get<std::string>() + ".json"));
    check(saved["values"][FieldRef{"balance", "game:balance", "skillPointsPerLevel"}.text()] == 3,
          "rollback plan preserves the personal field value");
    check(client["bootSync"] == changed_client["bootSync"], "personal values change no join values, field digests or contribution/order hashes");
    check(client["bootSync"]["fields"].size() == 1 && client["bootSync"]["fields"].contains("balance.levelCap"), "only the shared field has a join hash");
    const auto warm = run(client_files, "client", 3);
    check(warm["fields"] == client["fields"] && warm["bootSync"] == client["bootSync"], "cold and cached client starts agree");
    bool hit = false;
    for (const auto& line : client_files.log) hit = hit || line.find("plan cache: this start's inputs have a kept plan") != std::string::npos;
    check(hit, "second start actually used the plan cache");
    const auto warm_server = run(server_files, "server", 3);
    check(warm_server["skipped"] == server["skipped"] && warm_server["bootSync"] == server["bootSync"], "cached server preserves skips and shared hashes");
    Files failed;
    check(run(failed, "client", 3, false, true)["bootSync"] == server["bootSync"], "failed personal writes do not suppress the shared join contract");
    Files absent;
    const auto empty = run(absent, "server", 3, true);
    check(empty["counts"]["refused"] == 0 && empty["counts"]["skipped"] == 1, "client-only source is empty, not a server failure");
    for (const auto& line : absent.log) check(line.find("MissingClientTable") == std::string::npos, "no missing source error on server: " + line);
    // Changing effective ownership must invalidate a previously cached base and plan, even with unchanged regmap bytes.
    client_files.log.clear();
    const auto flipped = run(client_files, "client", 3, false, false, "restart");
    check(flipped["bootSync"]["fields"].size() == 2, "ownership flip changes the join contract");
    check(flipped["bootSync"] != client["bootSync"], "ownership is part of cache identity");
    for (const auto& line : client_files.log) check(line.find("inputs have a kept plan") == std::string::npos, "ownership flip does not reuse a cached plan");
}

// A list's element edits compose into its parent outcome, but personal leaves must not re-enter the join through that parent.
void client_only_list_join(const std::string& dir) {
    auto run = [&](const std::string& side, int personal, bool shared_leaf, bool failed_local = false, bool unwritten_local = false) {
        TreeView view = world(); Files files;
        files.data["ids-" + side + "-" + kExe + ".json"] = "{}";
        auto e = env_of(&view, &files, dir, nullptr);
        e.side = side; e.prepare_live = true; e.schema = generated_schema();
        for (auto& [name, f] : e.schema->registries.at("recipes").fields)
            if (name == "inputs" || name.starts_with("inputs[].")) {
                f.applies = Applies::Restart; f.joined_client = "restart";
            }
        auto& local = e.schema->registries.at("recipes").fields.at("inputs[].count");
        local.side = "client"; local.joined_client = "localOnly";
        link_elements(&*e.schema);
        const auto load = e.regmap;
        e.regmap = [=](map::RegMap* rm, std::vector<std::string>* errors) {
            const bool ok = load(rm, errors); rm->side = side;
            for (auto& [name, row] : rm->registries.at("recipes").rows)
                if (name == "inputs" || name.starts_with("inputs[].")) {
                    row.backend = map::Backend::Boot; row.client_needs = true;
                }
            return ok;
        };
        e.data = [=](const Schema& schema) {
            json edits = json::array({{{"registry", "balance"}, {"select", "game:balance"}, {"field", "levelCap"}, {"op", 60}},
                                      {{"registry", "recipes"}, {"select", "game:craft_planks"}, {"field", "inputs[0].count"}, {"op", personal}}});
            if (shared_leaf) edits.push_back({{"registry", "recipes"}, {"select", "game:craft_planks"}, {"field", "inputs[0].item"}, {"op", "game:plank"}});
            return stage::read_sections("mixed", "1", {{"content/mixed.json", json{{"registry", {{"alter", edits}}}}.dump()}}, schema);
        };
        stage::Runner runner(std::move(e));
        runner.set_order(R"([{"mod":"mixed","version":"1","side":"both","registry":true}])");
        const auto boot = runner.run({});
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& resource : boot) for (const auto& f : resource.fields) {
            const bool local_list = f.field.field == "inputs";
            if (local_list && unwritten_local) continue;
            outcomes.push_back({f.field, !(local_list && failed_local), f.rows.back().after, "test: local list write failed"});
        }
        runner.finish(outcomes);
        const auto report = json::parse(files.report);
        check(report["counts"]["refused"] == (failed_local ? 1 : 0), "mixed list edits are admitted: " + report["refused"].dump());
        return report;
    };
    for (bool shared_leaf : {false, true}) {
        const auto server = run("server", 4, shared_leaf), client = run("client", 4, shared_leaf), changed = run("client", 5, shared_leaf);
        check(client["fields"] != changed["fields"], "personal list leaves remain in local reports");
        check(server["bootSync"] == client["bootSync"], "personal list leaves do not rejoin through their shared parent");
        check(client["bootSync"] == changed["bootSync"], "personal list leaves change no values, field or contribution/order hashes");
        check(client["bootSync"]["fields"].contains("recipes.inputs") == shared_leaf, "only shared list edits contribute a parent join field");
    }
    const auto server = run("server", 4, false);
    check(run("client", 4, false, true)["bootSync"] == server["bootSync"], "a failed personal leaf write does not suppress shared joins");
    check(run("client", 4, false, false, true)["bootSync"] == server["bootSync"], "an unwritten personal leaf does not suppress shared joins");
}

// 0.2.0-dev.32.2 (client-looks): a side-both mod with one shared edit (balance.levelCap) and one of a registry a player's own game
// owns, over the shipped schema and mapping. The server applies the shared edit and reports the client-owned one as an informational
// skip (nothing of the client's resource is planned there); the client plans both. The join's registry part (bootSync: values, field
// digests, contribution and order hashes) is the same on both sides and does not change with the client-owned value, which stays in
// the client's local plan.
// `field` is the edit's field, `planned` the field the boot plan writes (a list leaf's edit writes its list)
void client_look_stage(const std::string& dir, const std::string& registry, const std::string& id, const std::string& field, const json& one,
                       const json& two, const std::string& type, const std::function<void(TreeView&)>& add, std::string planned = "") {
    if (planned.empty()) planned = field;
    auto run = [&](Files& files, const std::string& side, const json& value) {
        TreeView view = world();
        add(view);
        files.data["ids-" + side + "-" + kExe + ".json"] = "{}";
        auto e = env_of(&view, &files, dir, nullptr);
        e.side = side;
        e.schema = generated_schema();
        const RegistrySpec* rspec = e.schema->registry(registry);
        check(rspec && rspec->field(planned), registry + "." + planned + ": in the generated schema");
        const FieldSpec spec = *rspec->field(planned);
        auto load = e.regmap;
        e.regmap = [=](map::RegMap* rm, std::vector<std::string>* errors) {
            const bool ok = load(rm, errors);
            rm->side = side;
            return ok;
        };
        e.data = [=](const Schema& schema) {
            json edits = json::array({{{"registry", "balance"}, {"select", "game:balance"}, {"field", "levelCap"}, {"op", 60}},
                                      {{"registry", registry}, {"select", id}, {"field", field}, {"op", value}}});
            return stage::read_sections("looks", "1", {{"content/looks.json", json{{"registry", {{"alter", edits}}}}.dump()}}, schema);
        };
        stage::Runner runner(std::move(e));
        runner.set_order(R"([{"mod":"looks","version":"1","side":"both","registry":true}])");
        const auto boot = runner.run({});
        std::vector<stage::BootOutcome> outcomes;
        size_t mine = 0, shared = 0;
        for (const auto& r : boot)
            for (const auto& f : r.fields) {
                Value written = Value::integer(60);
                if (f.field.registry == registry) {
                    ++mine;
                    std::string err;
                    check(r.type == type && f.field.id == id && f.field.field == planned, registry + ": planned on its own resource: " + r.type + " " + f.field.field);
                    written = Value();
                    if (planned == field) check(value_of(value, spec, false, &written, &err), registry + ": the edit's value: " + err);
                } else {
                    ++shared;
                }
                outcomes.push_back({f.field, true, written, ""});
            }
        runner.finish(outcomes);
        check(mine == (side == "client" ? 1u : 0u), registry + ": only the client plans the client-owned field (" + side + ")");
        check(shared == 1, registry + ": the shared edit is planned on " + side);
        return json::parse(files.report);
    };
    Files server_files, client_files, changed_files;
    const json server = run(server_files, "server", one), client = run(client_files, "client", one), changed = run(changed_files, "client", two);
    check(server["counts"]["refused"] == 0 && server["counts"].value("skipped", 0) == 1 && server.contains("skipped") &&
              server["skipped"].size() == 1 && server["skipped"][0].value("registry", "") == registry &&
              server["skipped"][0].value("field", "").rfind(planned, 0) == 0 &&
              server["skipped"][0].value("reason", "") == "client-only field: it applies on each player's own game",
          registry + ": the server reports an informational skip, not an error: " + server.dump().substr(0, 600));
    check(client["counts"]["refused"] == 0 && client["counts"].value("skipped", 0) == 0 && !client.contains("skipped"),
          registry + ": the client applies it: " + client.dump().substr(0, 600));
    check(server.contains("bootSync") && client.contains("bootSync") && changed.contains("bootSync") && server["bootSync"].is_object() &&
              server["bootSync"] == client["bootSync"], registry + ": the join's registry part is the same on both sides");
    check(client["bootSync"] == changed["bootSync"], registry + ": the client-owned value changes no join value, field digest or contribution/order hash");
    check(client["bootSync"].contains("fields") && !client["bootSync"]["fields"].contains(registry + "." + planned) &&
              client["bootSync"]["fields"].contains("balance.levelCap"),
          registry + ": only the shared field has a join hash: " + client["bootSync"]["fields"].dump());
    check(client.contains("plan") && changed.contains("plan") && client["plan"]["hash"] != changed["plan"]["hash"],
          registry + ": the client-owned value is part of the local plan");
}

void difficulty_ui_stage(const std::string& dir) {
    client_look_stage(dir, "difficultyUi", "game:difficulty_ui", "enemyDamage", json::array({0.5, 1.0, 2.0}), json::array({0.5, 1.0, 2.0, 4.0}),
                      "keen::FbUiBundle", [](TreeView& v) {
                          json options = json::object();
                          for (size_t i = 0; i < 29; ++i)
                              options[kc::rbtest::kUiOptions[i]] = {{"isAvailable", true}, {"steps", kc::rbtest::ui_steps(i)}};
                          v.add("keen::FbUiBundle", "46e14df6-fb8f-4f66-9463-e23b9e19e48e", {{"difficultySettings", {{"settingValues", options}}}});
                      });
}

void fog_stage(const std::string& dir) {
    client_look_stage(dir, "fog", "game:fog", "deadly.density", 0.8, 0.9, "keen::VolumetricFog3Resource", [](TreeView& v) {
        json materials = json::array();
        for (int i = 0; i < 5; ++i) materials.push_back({{"extinction", 0.5}, {"densityScale", 0.4}, {"noiseBlend", 0.0}});
        v.add("keen::VolumetricFog3Resource", "55ea8659-a6c6-400f-9734-2b392524400c",
              {{"materials", materials}, {"rainExtinction", 0.00095}, {"snowExtinction", 0.0018}, {"blizzardExtinction", 0.0018},
               {"heightFogMaterial", {{"extinction", 0.15}, {"densityScale", 0.0012}}}, {"dangerousBarrierFogMaterial", {{"extinction", 0.35}}},
               {"deadlyBarrierFogMaterial", {{"extinction", 0.5}}}});
    });
}

void map_zoom_stage(const std::string& dir) {
    client_look_stage(dir, "mapZoom", "game:map_zoom", "levels[2].scale", 3.5, 3.0, "keen::FbUiBundle", [](TreeView& v) {
        json levels = json::array();
        for (double scale : {16.0, 8.0, 4.0, 2.0, 0.7})
            levels.push_back({{"zoomScale", scale}, {"isolineConfigs", json::array({{{"thickness", 1.0}, {"alpha", 0.5}}})}});
        v.add("keen::FbUiBundle", "46e14df6-fb8f-4f66-9463-e23b9e19e48e", {{"menu", {{"map", {{"zoomConfigs", levels}}}}}});
    }, "levels");
}

void intro_stage(const std::string& dir) {
    client_look_stage(dir, "intro", "game:intro", "logoFade", 0.5, 0.25, "keen::FbUiBundle", [](TreeView& v) {
        v.add("keen::FbUiBundle", "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
              {{"preGame", {{"startUpSequence", {{"logoFadeDuration", 1.6}, {"logoIdleDuration", 1.5}, {"postLogoDelay", 0.6}, {"mainMenuFadeInDuration", 1.75}}}}}});
    });
}

// the tree source reads the kinds through the list's path (a member of a member), as the live bytes do
void map_marker_looks_stage(const std::string& dir) {
    client_look_stage(dir, "mapMarkerLooks", "game:marker_a17072be", "fastTravelAction", false, true, "keen::MapMarkerRegistryResource", [](TreeView& v) {
        json kinds = json::array();
        for (const auto& [id, fast] : std::vector<std::pair<uint32_t, bool>>{{0x5f4e9d84u, false}, {0x1095684eu, true}, {0xa17072beu, true}})
            kinds.push_back({{"markerId", id}, {"isFastTravelDestination", fast}, {"canBeFiltered", true}});
        v.add("keen::MapMarkerRegistryResource", "d165e819-f603-42a3-8f7d-827e9e8cb97a", {{"mapMarkers", {{"keys", json::array()}, {"values", kinds}}}});
    });
}

// EMBER #11 (step 2b): what a personal resource patch document becomes in the registry (a mod built before the Gate: old-path rows
// below every registry edit; a mod built for the Gate: its registry edits, source boot:<key>) applies here as before and stays in
// the local report and plan and keys the plan cache, but counts in no join output (kiln.registry.boot's values, field and order
// hashes, refusal checks): a dedicated server skips the document, so the join takes the chain composed without it.
void personal_docs_join(const std::string& dir) {
    struct Opt {
        std::string side = "client";
        bool docs = true;           // the personal documents are here (a dedicated server skips them: false)
        bool personal = true;       // ...and marked personal (false: the same documents, shared)
        int old_cap = 55;           // generation 0 looks/cap: playerLevelCap, below mod a's levelCap x2
        int gate_points = 1;        // generation 1 looks/points: skillPointsPerLevel +gate_points, above mod a's x3...
        double gate_x = 2;          // ...and buildzoneSizesPerAltarLevel[*].x x gate_x
        double old_z = 3;           // generation 0 looks/zones: buildzoneSizesPerAltarLevel[*].z x old_z, before walls/zones
        int shared_points = 3;      // mod a: skillPointsPerLevel x shared_points
        double shared_y = 45;       // mod a: buildzoneSizesPerAltarLevel[0].y
        double wall_z = 70;         // generation 0 walls/zones (shared): buildzoneSizesPerAltarLevel[1].z
        bool old_packs = false;    // two legacy pack/code multipliers each use the same below-packs value, not each other's result
        Files* files = nullptr;     // a data folder kept across starts (the plan cache); null: a fresh one
        bool* hit = nullptr;        // this start took its composition from a kept plan
    };
    auto docs_of = [](const Opt& o) {
        auto doc = [&](const std::string& mod, const std::string& key, json sets, uint8_t generation, bool personal) {
            boothook::OldDoc d;
            d.mod = mod, d.key = key, d.res = key_of(kBalance, "keen::BalancingTable"), d.type = "keen::BalancingTable";
            for (auto& [path, value] : sets.items()) d.sets.emplace_back(path, value);
            d.generation = generation;
            d.personal = personal;
            return d;
        };
        std::vector<boothook::OldDoc> docs;
        if (o.docs) {
            docs.push_back(doc("looks", "cap", {{"playerLevelCap", o.old_cap}}, 0, o.personal));
            docs.push_back(doc("looks", "zones", {{"buildzoneSizesPerAltarLevel[*].z", {{"mul", o.old_z}}}}, 0, o.personal));
        }
        docs.push_back(doc("walls", "zones", {{"buildzoneSizesPerAltarLevel[1].z", o.wall_z}}, 0, false));
        if (o.docs)
            docs.push_back(doc("looks", "points", {{"skillPointsPerLevel", {{"add", o.gate_points}}}, {"buildzoneSizesPerAltarLevel[*].x", {{"mul", o.gate_x}}}}, 1,
                               o.personal));
        return docs;
    };
    auto run = [&](const Opt& o) {
        Files fresh;
        Files& files = o.files ? *o.files : fresh;
        files.log.clear();
        TreeView view = world();
        files.data["ids-" + o.side + "-" + kExe + ".json"] = "{}";
        auto e = env_of(&view, &files, dir, nullptr);
        e.side = o.side;
        e.prepare_live = true;
        e.data = [o](const Schema& schema) {
            const json edits = json::array({{{"registry", "balance"}, {"select", "game:balance"}, {"field", "levelCap"}, {"op", {{"mul", 2}}}},
                                            {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPointsPerLevel"}, {"op", {{"mul", o.shared_points}}}},
                                            {{"registry", "balance"}, {"select", "game:balance"}, {"field", "buildzoneSizesPerAltarLevel[0].y"}, {"op", o.shared_y}}});
            return stage::read_sections("a", "1", {{"content/a.json", json{{"registry", {{"alter", edits}}}}.dump()}}, schema);
        };
        stage::Runner r(std::move(e));
        r.set_order(R"([{"mod":"walls","version":"1"},{"mod":"a","version":"1","registry":true},{"mod":"looks","version":"1","gate":1}])");
        const auto docs = docs_of(o);
        const auto boot = r.run([docs, o](model::Model& m) {
            auto rows = boothook::old_writes(docs, m);
            if (o.old_packs)
                for (int mul : {2, 3}) {
                    OldWrite w;
                    w.kind = mul == 2 ? WriterKind::OldPack : WriterKind::Code;
                    w.mod = "walls", w.who = "walls/pack" + std::to_string(mul);
                    w.field = {"balance", "game:balance", "levelCap"};
                    w.op.mul = mul;
                    rows.push_back(std::move(w));
                }
            return rows;
        }, {}, {}, boothook::docs_key(docs, {}));
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& resource : boot)
            for (const auto& f : resource.fields) outcomes.push_back({f.field, true, f.rows.back().after, ""});
        r.finish(outcomes);
        if (o.hit) {
            *o.hit = false;
            for (const auto& l : files.log) *o.hit = *o.hit || l.find("registry: plan cache: this start's inputs have a kept plan") != std::string::npos;
        }
        const json report = json::parse(files.report);
        check(report["counts"]["refused"] == 0, "nothing refused: " + report["refused"].dump());
        check(report.contains("bootSync") && report["bootSync"].is_object(), "the registry part is published: " + report.dump().substr(0, 400));
        return report;
    };
    auto with = [](std::function<void(Opt&)> f) { Opt o; f(o); return o; };
    const json server = run(with([](Opt& o) { o.side = "server"; o.docs = false; }));
    const json client = run({});
    check(server["bootSync"]["fields"].contains("balance.levelCap") && server["bootSync"]["fields"].contains("balance.skillPointsPerLevel") &&
              server["bootSync"]["fields"].contains("balance.buildzoneSizesPerAltarLevel"),
          "the shared edits' fields are compared: " + server["bootSync"].dump());
    // a field with shared and personal contributions joins on its shared-only composition (generation 0 below, generation 1 above;
    // a scalar and a list; a personal old document before a shared one on the same list)
    check(client["bootSync"] == server["bootSync"], "personal documents change no join output: " + client["bootSync"].dump() + " vs " + server["bootSync"].dump());
    check(client["fields"] != server["fields"], "they apply here: the local report has their values");
    const json packs_server = run(with([](Opt& o) { o.side = "server"; o.docs = false; o.old_packs = true; }));
    const json packs_client = run(with([](Opt& o) { o.old_packs = true; }));
    check(packs_client["bootSync"] == packs_server["bootSync"],
          "personal projection preserves legacy pack/code base semantics: " + packs_client["bootSync"].dump() + " vs " + packs_server["bootSync"].dump());
    // add, change, remove: the local values follow, the join does not
    const json changed = run(with([](Opt& o) { o.old_cap = 56; o.gate_points = 2; o.gate_x = 3; o.old_z = 4; }));
    check(changed["fields"] != client["fields"], "a changed personal document changes the local values");
    check(changed["bootSync"] == client["bootSync"], "a changed personal document changes no values, field or order hash");
    const json removed = run(with([](Opt& o) { o.docs = false; }));
    check(removed["bootSync"] == client["bootSync"] && removed["fields"] != client["fields"], "a removed personal document: the same join, other local values");
    // the marker is what keeps them out: the same documents shared count, and a shared change still changes the join
    const json shared_docs = run(with([](Opt& o) { o.personal = false; }));
    check(shared_docs["bootSync"]["values"] != server["bootSync"]["values"], "the same documents unmarked count in the join");
    for (const auto& [what, opt] : std::vector<std::pair<std::string, Opt>>{{"a shared registry edit", with([](Opt& o) { o.shared_points = 4; })},
                                                                          {"a shared list leaf", with([](Opt& o) { o.shared_y = 46; })},
                                                                          {"a shared old document", with([](Opt& o) { o.wall_z = 71; })}}) {
        const json s = run(opt);
        check(s["bootSync"]["values"] != client["bootSync"]["values"], what + " changes the join values");
        Opt on_server = opt;
        on_server.side = "server", on_server.docs = false;
        check(s["bootSync"] == run(on_server)["bootSync"], what + ": client and server still agree");
    }
    check(client["bootSync"]["fields"]["balance.levelCap"] == run(with([](Opt& o) { o.wall_z = 71; }))["bootSync"]["fields"]["balance.levelCap"],
          "a shared change of one field leaves another field's digest");
    // the cache identity: the marker keys the old documents, so a start that turns it on or off composes again; a kept plan's
    // start (cold, then cached) gives the same join and the same local report
    {
        Opt o;
        const auto docs = docs_of(o);
        Opt off = o;
        off.personal = false;
        check(boothook::docs_key(docs, {}) != boothook::docs_key(docs_of(off), {}), "docs_key: the personal marker is part of a document's identity");
        Files kept;
        bool hit = true;
        o.files = &kept, o.hit = &hit;
        const json cold = run(o);
        check(!hit, "the first start composes");
        const json cached = run(o);
        check(hit, "the second start takes the kept plan");
        check(cached["bootSync"] == cold["bootSync"] && cached["bootSync"] == server["bootSync"], "cold and cached starts give the same join");
        check(cached["fields"] == cold["fields"], "cold and cached starts give the same local values");
        off.files = &kept, off.hit = &hit;
        const json flipped = run(off);
        check(!hit, "turning the marker off composes again (another plan key)");
        check(flipped["bootSync"] == shared_docs["bootSync"], "...and the documents count again");
    }
}

// A shared scalar edit can apply over a personal zero yet overflow in the join-only chain. That projection keeps its
// input, continues with the next row, and must never warn that an operation the game did apply was not applied.
void personal_join_projection_overflow(const std::string& dir) {
    static std::vector<std::string> warnings;
    struct Reset {
        ~Reset() { set_op_warning_log(nullptr); }
    } reset;
    auto run = [&](bool local) {
        warnings.clear();
        set_op_warning_log([](const std::string& why) { warnings.push_back(why); });
        TreeView view = world();
        Files files;
        auto e = env_of(&view, &files, dir, nullptr);
        e.data = [local](const Schema& schema) {
            const double mul = local ? 1e19 : 1;
            const json edits = json::array({
                {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPointsPerLevel"}, {"op", {{"mul", mul}}}},
                {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPointsPerLevel"}, {"op", {{"mul", mul}}}},
                {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPointsPerLevel"}, {"op", {{"add", 1}}}},
            });
            return stage::read_sections("a", "1", {{"content/a.json", json{{"registry", {{"alter", edits}}}}.dump()}}, schema);
        };
        stage::Runner r(std::move(e));
        r.set_order(R"([{"mod":"a","version":"1","registry":true},{"mod":"looks","version":"1"}])");
        boothook::OldDoc doc;
        doc.mod = "looks", doc.key = "cap", doc.res = key_of(kBalance, "keen::BalancingTable"), doc.type = "keen::BalancingTable";
        doc.sets.emplace_back("skillPointsPerLevel", 0);
        doc.personal = true;
        const std::vector<boothook::OldDoc> docs = local ? std::vector<boothook::OldDoc>{doc} : std::vector<boothook::OldDoc>{};
        const auto boot = r.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
        std::vector<stage::BootOutcome> outcomes;
        bool wrote = false;
        for (const auto& resource : boot)
            for (const auto& f : resource.fields) {
                if (f.field.registry == "balance" && f.field.field == "skillPointsPerLevel") {
                    wrote = true;
                    if (local) check(f.rows.back().after == Value::integer(1), "the shared edits apply over the personal zero, then add one");
                }
                outcomes.push_back({f.field, true, f.rows.back().after, ""});
            }
        check(wrote, "the boot writer receives the projected field");
        r.finish(outcomes);
        std::string all;
        for (const std::string& w : warnings) all += "\n  " + w;
        check(warnings.empty(), "join-only overflow emits no apply warning:" + all);
        for (const std::string& line : files.log)
            check(line.find("this operation was not applied") == std::string::npos, "no false apply warning in the stage log: " + line);
        const json report = json::parse(files.report);
        check(report["counts"]["refused"] == 0, "the real edits were not refused: " + report["refused"].dump());
        check(report.contains("bootSync") && report["bootSync"].is_object(), "the join projection is published");
        return report["bootSync"];
    };
    const json base = run(false);
    check(run(true) == base, "projection overflow keeps the input for each row and continues with the later addition");
}

// An old document's list element or leaf edit whose result overflows (registry: an edit whose result overflows is reported) leaves
// the element as it was and is logged once, naming its registry field, inside EMBER #11's list_rows too: a shared document's step
// runs over this game's list and over the shared one (an overflow only the shared list has is reported as well), a personal one's
// over this game's list only.
void old_list_overflow_names_its_field(const std::string& dir) {
    static std::vector<std::string> warnings;
    struct Reset {
        ~Reset() { set_op_warning_log(nullptr); }
    } reset;
    auto doc = [](const std::string& mod, json sets, bool personal) {
        boothook::OldDoc d;
        d.mod = mod, d.key = "zones", d.res = key_of(kBalance, "keen::BalancingTable"), d.type = "keen::BalancingTable";
        for (auto& [path, value] : sets.items()) d.sets.emplace_back(path, value);
        d.personal = personal;
        return d;
    };
    const json overflow = {{"buildzoneSizesPerAltarLevel[*].x", {{"mul", 1e308}}}, {"altarsPerFlameLevel[1]", {{"mul", 1e19}}}};
    struct Case {
        std::string what;
        std::vector<boothook::OldDoc> docs;
        double x0;    // this game's buildzoneSizesPerAltarLevel[0].x after the documents
        int64_t a1;   // this game's altarsPerFlameLevel[1]
    };
    const std::vector<Case> cases = {
        {"a shared document", {doc("big", overflow, false)}, 40, 2},
        {"a personal document", {doc("big", overflow, true)}, 40, 2},
        {"a shared document over a personal one's lists",
         {doc("looks", {{"buildzoneSizesPerAltarLevel[*].x", {{"mul", 2}}}, {"altarsPerFlameLevel[1]", {{"add", 1}}}}, true), doc("big", overflow, false)}, 80, 3},
        {"a shared document whose overflow only the shared list has",
         {doc("looks", {{"buildzoneSizesPerAltarLevel[*].x", {{"mul", 0}}}, {"altarsPerFlameLevel[1]", {{"mul", 0}}}}, true), doc("big", overflow, false)}, 0, 0},
    };
    for (const Case& c : cases) {
        warnings.clear();
        set_op_warning_log([](const std::string& why) { warnings.push_back(why); });  // also forgets the fields warned about before
        TreeView view = world();
        view.values[kBalance]["altarsPerFlameLevel"] = json::array({1, 2, 3});
        Files files;
        stage::Runner r(env_of(&view, &files, dir, &sections));  // registry content: the stage reads the base and runs the old documents
        std::vector<OldWrite> got;
        r.run([&](model::Model& m) { return got = boothook::old_writes(c.docs, m); });
        check(!got.empty(), c.what + ": the old documents ran");
        std::string all;
        for (const std::string& w : warnings) all += "\n  " + w;
        auto warned = [&](const std::string& text) {
            return std::count_if(warnings.begin(), warnings.end(), [&](const std::string& w) { return w.rfind(text, 0) == 0; });
        };
        check(warnings.size() == 2, c.what + ": one warning per overflowing field:" + all);
        check(warned("balance.buildzoneSizesPerAltarLevel[].x: the result is not a finite number") == 1,
              c.what + ": a list leaf's overflow names its registry field:" + all);
        check(warned("balance.altarsPerFlameLevel: the result ") == 1, c.what + ": a list element's overflow names its registry field:" + all);
        const Value* zones = nullptr;
        const Value* altars = nullptr;
        for (const OldWrite& w : got) {
            if (w.field.registry != "balance" || !w.op.set) continue;
            if (w.field.field == "buildzoneSizesPerAltarLevel") zones = &w.op.value;
            if (w.field.field == "altarsPerFlameLevel") altars = &w.op.value;
        }
        const Value* x0 = zones && zones->kind == Value::List && zones->list.size() == 3 ? zones->list[0].leaf("x") : nullptr;
        check(x0 && x0->as_double() == c.x0, c.what + ": the overflowing leaf keeps its value: " + (zones ? zones->text_of() : "no row"));
        check(altars && altars->kind == Value::List && altars->list.size() == 3 && altars->list[1] == Value::integer(c.a1),
              c.what + ": the overflowing element keeps its value: " + (altars ? altars->text_of() : "no row"));
    }
}

void client_only_report_is_additive() {
    const Schema schema = generated_schema(); Result result; ReportMeta meta;
    Refusal bad{"bad", "content/bad.json", Stage::Alter, 7, "existing refusal", "", "balance", "game:balance", "levelCap"};
    result.refused.push_back(bad);
    const std::string original = report_json(schema, result, meta)["refused"][0].dump();
    check(original == R"({"field":"levelCap","id":"game:balance","mod":"bad","n":7,"reason":"existing refusal","registry":"balance","source":"content/bad.json","stage":"alter"})", "existing refusal serialization fixture");
    Refusal skipped = bad; skipped.reason = "client-only field: it applies on each player's own game";
    result.refused.push_back(skipped);
    const json report = report_json(schema, result, meta);
    check(report["refused"].size() == 1 && report["refused"][0].dump() == original, "existing refused row serializes byte-identically");
    check(report["counts"]["refused"] == 1 && report["counts"]["skipped"] == 1, "new optional skip count does not redefine existing refusal count");
    std::reverse(result.refused.begin(), result.refused.end());
    ReportCaps caps; caps.log = 1;
    check(report_log(result, caps)[0].rfind("registry: refused ", 0) == 0, "informational skips do not crowd real refusals out of the log");
}

void boot_sync(const std::string& dir) {
    // One start of mods a (levelCap) and b (b_field, "" = no mod b) with the join's registry part it publishes; null: none.
    // b_side: "" = both; "order:<side>" = Kiln.Host's set_order names it; "file:<side>" = only its kiln.mod.json (the data file) does.
    struct Opt {
        int cap = 60, points = 3;
        bool reverse = false, needs = true;
        std::string b_side, b_field = "skillPointsPerLevel";
        std::string refused;          // the boot write this game refuses: "levelCap", "skillPointsPerLevel", "*" (both)
        bool cap_unmapped = false;    // this game build's record does not map balance.levelCap
        bool code_fault = false;      // a side-both mod's native stage callback faults
        bool no_base = false;         // the stage cannot read the game's base
        std::string unwritten;        // a boot field no write outcome reaches (the bridge never saw it)
    };
    auto run = [&](const Opt& o) -> json {
        TreeView view = world();
        Files files;
        auto e = env_of(&view, &files, dir, nullptr);
        e.data = [=](const Schema& schema) {
            auto a = stage::read_sections("a", "1", {{"content/a.json", json{{"registry", {{"alter", json::array({
                {{"registry", "balance"}, {"select", "game:balance"}, {"field", "levelCap"}, {"op", o.cap}}
            })}}}}.dump()}}, schema);
            if (o.b_field.empty()) return a;
            auto b = stage::read_sections("b", "1", {{"content/b.json", json{{"registry", {{"alter", json::array({
                {{"registry", "balance"}, {"select", "game:balance"}, {"field", o.b_field}, {"op", o.points}}
            })}}}}.dump()}}, schema);
            if (o.b_side.rfind("file:", 0) == 0)
                for (auto& f : b) f.side = o.b_side.substr(5);
            a.insert(a.end(), b.begin(), b.end());
            return a;
        };
        auto mapping = e.regmap;
        e.regmap = [=](map::RegMap* rm, std::vector<std::string>* errors) {
            bool ok = mapping(rm, errors);
            rm->registries.at("balance").rows.at("skillPointsPerLevel").client_needs = o.needs;
            if (o.cap_unmapped) rm->build.rows["balance.levelCap"] = map::BuildRow::Changed;
            return ok;
        };
        if (o.no_base) e.source = [](std::string* why) -> std::unique_ptr<model::Source> { *why = "test: no base"; return nullptr; };
        stage::Runner r(std::move(e));
        const std::string bj = o.b_side.rfind("order:", 0) == 0 ? R"({"mod":"b","side":")" + o.b_side.substr(6) + R"("})" : R"({"mod":"b"})";
        if (o.b_field.empty()) r.set_order(R"([{"mod":"a"}])");
        else r.set_order(o.reverse ? "[" + bj + R"(,{"mod":"a"}])" : R"([{"mod":"a"},)" + bj + "]");
        uint64_t h = 0;
        if (o.code_fault) r.subscribe_stage(9, "c", [](Stage s, const View&) { return s != Stage::Alter; }, &h);
        auto boot = r.run({});
        std::vector<stage::BootOutcome> outcomes;
        const bool b_last = !o.reverse;  // the later writer of levelCap when both write it
        for (const auto& resource : boot)
            for (const auto& f : resource.fields) {
                const bool cap = f.field.field == "levelCap";
                const int value = cap && o.b_field == "levelCap" ? (b_last ? o.points : o.cap) : cap ? o.cap : o.points;
                const bool refused = o.refused == "*" || o.refused == f.field.field;
                if (o.unwritten == f.field.field) continue;
                outcomes.push_back({f.field, !refused, Value::integer(value), "test refusal"});
            }
        r.finish(outcomes);
        auto report = json::parse(files.report);
        return report.contains("bootSync") ? report["bootSync"] : json();
    };
    auto with = [](std::function<void(Opt&)> f) { Opt o; f(o); return o; };
    auto base = run({});
    check(base.is_object() && base["values"].is_string() && base["values"].get<std::string>().size() == 64, "full resolved values hash in registry.json");
    check(base == run({}), "deterministic across starts");
    check(base["values"] != run(with([](Opt& o) { o.cap = 61; }))["values"], "resolved boot value changes hash");
    // P3x: one digest per Kiln field beside the values hash, so a join that differs can name the registry and field
    check(base["fields"].is_object() && base["fields"].size() == 2 && base["fields"]["balance.levelCap"].is_string() &&
              base["fields"]["balance.levelCap"].get<std::string>().size() == 64 && base["fields"]["balance.skillPointsPerLevel"].is_string(),
          "bootSync.fields: a digest per compared field: " + base.dump());
    auto cap61 = run(with([](Opt& o) { o.cap = 61; }));
    check(cap61["fields"]["balance.levelCap"] != base["fields"]["balance.levelCap"] &&
              cap61["fields"]["balance.skillPointsPerLevel"] == base["fields"]["balance.skillPointsPerLevel"],
          "another value changes that field's digest only");
    check(!run(with([](Opt& o) { o.needs = false; }))["fields"].contains("balance.skillPointsPerLevel"), "a server-only field has no digest");
    auto reverse = run(with([](Opt& o) { o.reverse = true; }));
    check(base["values"] == reverse["values"] && base["order"] != reverse["order"], "same values, other registry order detected");
    check(base["fields"] == reverse["fields"], "the field digests do not depend on the load order");
    check(run(with([](Opt& o) { o.needs = false; })) == run(with([](Opt& o) { o.needs = false; o.points = 9; })), "server-only values and writers excluded");
    // a side server/client mod runs on one side only (kiln.boot leaves such mods out too): the fields it writes take no part
    check(base["values"] != run(with([](Opt& o) { o.points = 9; }))["values"], "a side-both mod's client-needed value takes part");
    for (const char* side : {"order:server", "order:client", "file:server"})
        check(run(with([&](Opt& o) { o.b_side = side; })) == run(with([&](Opt& o) { o.b_side = side; o.points = 9; })),
              std::string("a one-side mod's own field takes no part (") + side + ")");
    check(run(with([](Opt& o) { o.b_side = "order:both"; })) == base, "side both in the order is the default");
    // The part is one hash over both sides' fields, so a field only one side leaves out makes every join differ. A server whose side
    // server mod b writes nothing a shared mod edits equals a client that never runs b...
    const auto shared_only = run(with([](Opt& o) { o.b_field = ""; }));
    check(shared_only.is_object() && run(with([](Opt& o) { o.b_side = "order:server"; })) == shared_only,
          "a server with a one-side mod on its own field sends what a client without that mod sends");
    // ...but one whose one-side mod also writes a field a shared mod edits has no fair counterpart: no part, never a difference
    for (const char* side : {"order:server", "order:client", "file:server"})
        check(run(with([&](Opt& o) { o.b_side = side; o.b_field = "levelCap"; o.points = 70; })).is_null(),
              std::string("a one-side mod on a shared mod's client-held field: no registry part (") + side + ")");
    check(run(with([](Opt& o) { o.b_side = "order:server"; o.b_field = "levelCap"; o.points = 70; o.reverse = true; })).is_null(),
          "the same with the one-side mod first");
    // a shared mod's client-held edit this side could not apply (the other side may have): no part either
    check(run(with([](Opt& o) { o.refused = "levelCap"; })).is_null(), "a client-held boot write this game refused: no registry part");
    check(run(with([](Opt& o) { o.refused = "*"; })).is_null(), "every boot write refused: no registry part");
    check(run(with([](Opt& o) { o.cap_unmapped = true; })).is_null(), "a client-held edit this build's mapping refused: no registry part");
    check(run(with([](Opt& o) { o.code_fault = true; })).is_null(), "a shared mod's stage callback faulted (its edits unknown): no registry part");
    check(run(with([](Opt& o) { o.no_base = true; })).is_null(), "a stage that could not read the base: no registry part");
    check(run(with([](Opt& o) { o.unwritten = "levelCap"; })).is_null(), "a shared mod's client-held boot field no write reached: no registry part");
    check(run(with([](Opt& o) { o.needs = false; o.unwritten = "skillPointsPerLevel"; })) == run(with([](Opt& o) { o.needs = false; })),
          "a server-only boot field no write reached does not stop the part");
    check(run(with([](Opt& o) { o.needs = false; o.refused = "skillPointsPerLevel"; })) == run(with([](Opt& o) { o.needs = false; })),
          "a refused server-only write does not stop the part");
    check(run(with([](Opt& o) { o.b_side = "order:server"; o.refused = "skillPointsPerLevel"; })) == shared_only,
          "a one-side mod's refused write does not stop the part");
}

void one_start(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &sections));
    std::function<void(const Result&, bool)> live_report;
    const Result* live_result = nullptr;
    r.set_live([&](const stage::LiveHandoff& h) { live_report = h.report, live_result = h.result; });
    check(r.phase() == stage::Phase::None, "phase none before the stage");
    const auto docs = old_patch();
    const auto boot = r.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
    check(boot.size() == 1 && boot[0].type == "keen::BalancingTable" && boot[0].fields.size() == 1 && boot[0].fields[0].field.field == "levelCap",
          "the boot back-end gets the balance table's levelCap (restart) only");
    check(view.released, "the base view is released once the base is decoded");
    r.finish({{boot[0].fields[0].field, true, Value::integer(60), ""}});
    check(r.phase() == stage::Phase::Start && r.generation() == 1, "phase start, generation 1");
    const json rep = json::parse(files.report);
    check(json::parse(r.schema_json())["bootSync"] == rep["bootSync"], "small native schema query carries the fingerprint without report-size limits");
    check(json::parse(r.schema_json())["registries"]["items"]["fields"]["maxStack"]["joinedClient"] == "worldLoad", "native schema exposes the joined-client marker");
    check(rep["phase"] == "start" && rep["orderSource"] == "folders" && rep["regmap"]["verified"] == true, "registry.json: phase, order source, the verified record");
    check(rep["order"].size() == 2 && rep["order"][0]["mod"] == "bigmod" && rep["order"][1]["mod"] == "late", "the order: the mod folders' (late after bigmod)");
    const std::string text = rep.dump();  // compact: the file itself is indented
    check(text.find("\"field\":\"maxStack\"") != std::string::npos && text.find("\"result\":160") != std::string::npos, "maxStack: x4 then x2 stack (20 -> 160)");
    check(text.find("fuel.burnTime") != std::string::npos && text.find("Unproven") != std::string::npos, "an unproven field's edit is refused with its reason: " + text.substr(0, 400));
    bool loud = false;
    for (const std::string& l : files.log) loud = loud || (l.rfind("1 ", 0) == 0 && l.find("fuel.burnTime") != std::string::npos);
    check(loud, "and said in the log as a warning");
    // review finding 1 (ruling 2026-11-21): entry add and remove have no back-end in this release: refused per edit, loud, and
    // nothing is removed with them (a game recipe needing the item stays)
    check(text.find("entry add and remove have no back-end in this release") != std::string::npos, "the entry remove is refused with its reason");
    check(rep["removed"].empty() && text.find("recipes game:craft_planks removed") == std::string::npos, "nothing is removed: " + rep["removed"].dump());
    bool warned = false;
    for (const std::string& l : files.log) warned = warned || (l.rfind("1 ", 0) == 0 && l.find("no back-end in this release") != std::string::npos);
    check(warned, "the refused entry edit is a warning in kiln.log");
    bool no_adds = false;
    for (const auto& [k, v] : files.data)
        if (k.rfind("plans/", 0) == 0) no_adds = json::parse(v)["adds"].empty();
    check(no_adds, "the plan adds no entry");
    check(text.find("\"oldPatch\"") != std::string::npos && text.find("oldmod/cap") != std::string::npos, "the old boot patch is a writer of levelCap below the registry");
    bool over = false;
    for (const auto& c : rep["conflicts"]) over = over || (c["kind"] == "overridden" && c["winner"] == "bigmod" && c["field"].get<std::string>().find("levelCap") != std::string::npos);
    check(over, "the registry's set over the old patch wins, reported as overridden: " + rep["conflicts"].dump());
    check(text.find("\"result\":60") != std::string::npos, "levelCap 60 in the report");
    check(files.data.count("ids-server-" + kExe + ".json") && json::parse(files.data["ids-server-" + kExe + ".json"])["registries"]["items"][g(2)] == "game:plank",
          "the id table in the data folder");
    bool plan = false;
    for (const auto& [k, v] : files.data) plan = plan || k.rfind("plans/", 0) == 0;
    check(plan && rep["plan"].is_object(), "the plan is written and named in registry.json");
    // P3x: one kiln.log line times the stage's steps (the lab measures a start with it)
    std::string times;
    for (const std::string& l : files.log)
        if (l.rfind("0 registry: stage times: ", 0) == 0) times = l;
    for (const char* step : {"inputs ", "base ", "old paths ", "compose ", "boot list ", "report and plan ", " in all"})
        check(times.find(step) != std::string::npos, std::string("the stage times line names ") + step + ": " + times);
    check(times.find("(decoded)") != std::string::npos, "the first start decodes its base: " + times);
    std::string out;
    check(r.read(2, "balance", "game:balance", "levelCap", &out) == KILN_OK && out == "60", "read resolved");
    check(r.read(0, "items", "game:plank", "maxStack", &out) == KILN_OK && out == "20", "read base");
    // Codex R4-02: given a limit (a registry view batch's: what its answer has left), the value is measured before any of its text
    // is written: one byte short refuses it, nothing written; its length exactly reads it
    out = "kept";
    check(r.read(2, "balance", "game:balance", "levelCap", &out, 1) == KILN_ERR_BUFFER_TOO_SMALL && out == "kept", "a resolved value over its limit");
    check(r.read(2, "balance", "game:balance", "levelCap", &out, 2) == KILN_OK && out == "60", "a resolved value of its limit exactly");
    check(r.read(0, "items", "game:plank", "maxStack", &out, 1) == KILN_ERR_BUFFER_TOO_SMALL && r.read(0, "items", "game:plank", "maxStack", &out, 2) == KILN_OK,
          "a base value: measured too");
    check(r.select(2, "items", "\"game:*\"", &out) == KILN_OK && out == "[\"game:material_t1_wood_logs\",\"game:plank\"]", "select resolved: the item whose removal was refused is still there: " + out);
    uint32_t a = 0, b = 0;
    std::string rp;
    check(r.submit(1, "x", R"({"ir":1,"mod":"x","stage":"alter","edits":[]})", &a, &b, &rp) == KILN_ERR_UNAVAILABLE, "no submit after the stage");
    check(live_report != nullptr, "the live back-end got its handoff with a report callback");
    const std::string start_report = files.report;
    live_report(*live_result, true);
    check(json::parse(files.report)["bootSync"] == rep["bootSync"], "runtime report preserves the immutable boot fingerprint");
    check(r.phase() == stage::Phase::WorldLoad && r.generation() == 2 && json::parse(files.report)["phase"] == "worldLoad",
          "the live back-end's report: phase worldLoad, generation 2");

    // a second start: the cache gives the same base and the same registry.json
    TreeView view2 = world();
    Files files2;
    files2.data = files.data;
    stage::Runner r2(env_of(&view2, &files2, dir, &sections));
    const auto boot2 = r2.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
    r2.finish({{boot2.at(0).fields.at(0).field, true, Value::integer(60), ""}});
    bool hit = false;
    for (const std::string& l : files2.log) hit = hit || l.find("the cache holds") != std::string::npos;
    check(hit, "the second start takes its base from the cache");
    check(files2.report == start_report, "and writes the same registry.json");
    bool cached_times = false;
    for (const std::string& l : files2.log) cached_times = cached_times || (l.rfind("0 registry: stage times: ", 0) == 0 && l.find("(base cache)") != std::string::npos);
    check(cached_times, "the second start's times say its base came from the base cache");
}

// dev.32 (owner 11-29, option A): state/registry.json names its entries through Env::names (kiln.registry set_names): the start's
// file and every live report's, asked outside the runner's lock, on the report writer's thread when there is one (the start writes
// its file first, then again with the names unless a newer report is in it); kiln.registry's report_json text has none.
void the_file_names_its_entries(const std::string& dir) {
    auto named_rows = [](const json& rep, const std::string& id, std::string* name) {
        size_t n = 0;
        for (const char* list : {"fields", "conflicts", "refused", "added", "removed"})
            for (const json& x : rep[list])
                if (x.value("id", "") == id && x.contains("displayName")) ++n, *name = x.value("displayName", "") + "/" + x.value("displayNameSource", "");
        return n;
    };
    std::map<std::string, int> asked;
    auto names = [&asked](const std::string& reg, const std::string& id, std::string* name, std::string* source) {
        ++asked[reg + "|" + id];
        if (id == "game:plank") return *name = "Plank", *source = "game", true;
        if (id == "game:balance") return *name = "Balance", *source = "derived", true;
        return false;
    };
    {  // no report writer thread: on the writing thread, after the runner's lock
        TreeView view = world();
        Files files;
        stage::Env e = env_of(&view, &files, dir, &sections);
        e.names = names;
        stage::Runner r(std::move(e));
        std::function<void(const Result&, bool)> live_report;
        const Result* live_result = nullptr;
        r.set_live([&](const stage::LiveHandoff& h) { live_report = h.report, live_result = h.result; });
        const auto docs = old_patch();
        const auto boot = r.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
        r.finish({{boot[0].fields[0].field, true, Value::integer(60), ""}});
        const json rep = json::parse(files.report);
        std::string plank, balance;
        check(named_rows(rep, "game:plank", &plank) >= 1 && plank == "Plank/game" && named_rows(rep, "game:balance", &balance) >= 1 && balance == "Balance/derived",
              "names: the start's file names its entries: " + plank + " " + balance);
        std::string other;
        check(named_rows(rep, "game:material_t1_wood_logs", &other) == 0, "names: an entry the callback has no name for has none (readers show its id)");
        std::string text;
        check(r.report_json(&text) == KILN_OK && text.find("displayName") == std::string::npos, "names: kiln.registry's report_json text has none");
        bool once = !asked.empty();
        for (const auto& [k, n] : asked) once = once && n == 1;
        check(once, "names: each entry asked once for the start's file");
        live_report(*live_result, true);
        check(named_rows(json::parse(files.report), "game:plank", &plank) >= 1 && json::parse(files.report)["phase"] == "worldLoad",
              "names: a live report's file names them too");
    }
    {  // a report writer thread (production): the start's file at once without names, then with them on that thread
        TreeView view = world();
        Files files;
        std::vector<std::function<void()>> posted;
        stage::Env e = env_of(&view, &files, dir, &sections);
        e.names = names;
        e.post_report = [&posted](std::function<void()> fn) { posted.push_back(std::move(fn)); };
        stage::Runner r(std::move(e));
        std::function<void(const Result&, bool)> live_report;
        const Result* live_result = nullptr;
        r.set_live([&](const stage::LiveHandoff& h) { live_report = h.report, live_result = h.result; });
        const auto docs = old_patch();
        const auto boot = r.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
        r.finish({{boot[0].fields[0].field, true, Value::integer(60), ""}});
        std::string plank;
        check(!files.report.empty() && named_rows(json::parse(files.report), "game:plank", &plank) == 0 && posted.size() == 1,
              "names: the start writes its file at once, without names, and posts the names to the report writer");
        posted[0]();
        check(named_rows(json::parse(files.report), "game:plank", &plank) >= 1 && json::parse(files.report)["phase"] == "start",
              "names: the report writer writes the start's file again with them");
        // a live report written before the start's names ran: the names never put the older report back
        TreeView view2 = world();
        Files files2;
        std::vector<std::function<void()>> posted2;
        stage::Env e2 = env_of(&view2, &files2, dir, &sections);
        e2.names = names;
        e2.post_report = [&posted2](std::function<void()> fn) { posted2.push_back(std::move(fn)); };
        stage::Runner r2(std::move(e2));
        r2.set_live([&](const stage::LiveHandoff& h) { live_report = h.report, live_result = h.result; });
        const auto boot2 = r2.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
        r2.finish({{boot2[0].fields[0].field, true, Value::integer(60), ""}});
        live_report(*live_result, true);
        check(posted2.size() == 2, "names: the start's names and the live report both wait for the writer");
        posted2[1]();
        posted2[0]();
        check(json::parse(files2.report)["phase"] == "worldLoad" && named_rows(json::parse(files2.report), "game:plank", &plank) >= 1,
              "names: the newer live report stays in the file (named); the start's names do not write over it");
    }
}

void host_order_and_code(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &sections));
    check(r.set_order(R"([{"mod":"late","version":"1.0.0"},{"mod":"bigmod","version":"2.0.0"}])") == KILN_OK, "set_order");
    check(r.set_order("[{\"mod\":\"a\"},{\"mod\":\"a\"}]") == KILN_ERR_INVALID_ARGUMENT, "a mod twice is refused");
    uint64_t h = 0;
    std::string seen;
    check(r.subscribe_stage(9, "codemod", [&](Stage s, const View& v) {
              if (s != Stage::Alter) return true;
              std::string out;
              r.read(1, "items", "game:plank", "maxStack", &out);
              seen = out;
              uint32_t a = 0, b = 0;
              std::string rep;
              r.submit(9, "codemod", R"({"ir":1,"mod":"codemod","stage":"alter","edits":[{"registry":"items","select":{"id":"game:plank"},"field":"maxStack","op":{"add":1}}]})", &a, &b, &rep);
              (void)v;
              return true;
          }, &h) == KILN_OK,
          "a native stage callback");
    uint32_t a = 0, b = 0;
    std::string rep;
    check(r.submit(9, "codemod", R"({"ir":1,"mod":"codemod","stage":"final","edits":[{"registry":"items","select":{"id":"game:plank"},"field":"maxStack","op":{"add":100}}]})", &a, &b, &rep) == KILN_OK && a == 1,
          "a batch submitted before the stage is queued");
    check(r.submit(9, "codemod", R"({"ir":1,"mod":"other","stage":"alter","edits":[]})", &a, &b, &rep) == KILN_ERR_INVALID_ARGUMENT, "a batch naming another mod's id is refused");
    r.run({});
    r.finish({});
    const json rep2 = json::parse(files.report);
    check(rep2["orderSource"] == "kiln.host" && rep2["order"][0]["mod"] == "late" && rep2["order"][1]["mod"] == "bigmod" && rep2["order"][2]["mod"] == "codemod",
          "Kiln.Host's order; a mod it does not name runs after: " + rep2["order"].dump());
    check(seen == "20", "the callback's stage view in alter: the previous stage's resolved view (add: the base 20), never the alters running: " + seen);
    check(rep2.dump().find("\"result\":261") != std::string::npos, "its alter (+1) and its queued final (+100) compose on them: 261");
}

std::vector<stage::Env::DataFile> no_sections(const Schema&) { return {}; }

// The Gate (DESIGN 3.2-3.3): each mod's generation from Kiln.Host's order rows ("gate": 1), else from the folders' manifests;
// a generation-1 mod's edit lies above every generation-0 one whatever the load order (owner answer Q1); the live back-end gets
// every mod's generation; a set without "gate" composes as before.
std::vector<stage::Env::DataFile> gate_sections(const Schema& schema) {
    auto set = [](int v) {
        return std::string(R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": )") + std::to_string(v) + "}]}}";
    };
    auto out = stage::read_sections("newmod", "1.0.0", {{"content/n.json", set(100)}}, schema);
    auto o = stage::read_sections("oldmod", "1.0.0", {{"content/o.json", set(50)}}, schema);
    out.insert(out.end(), o.begin(), o.end());
    return out;
}
// start speed (dev.32 round 3, owner 11-27): a data-only start reads what its edits change, not the whole base; the whole base waits
// for a first use, which composes the same edits over it to the same values. A start with a registry user reads it all, as before.
void data_only_start_reads_what_it_changes(const std::string& dir) {
    TreeView view = world();
    Files files;
    {  // the build's first start writes its id table (it lists every registry for it)
        stage::Runner first(env_of(&view, &files, dir, &no_sections));
        first.run({});
        first.finish({});
    }
    auto start = [&](bool users, std::set<std::string>* served, stage::LiveHandoff* live, std::vector<std::string>* log) {
        view.served.clear();
        stage::Env e = env_of(&view, &files, dir, &gate_sections);
        e.prepare_live = true;
        auto r = std::make_unique<stage::Runner>(std::move(e));
        r->set_order(users ? R"([{"mod":"newmod","version":"1.0.0","registry":true},{"mod":"oldmod","version":"1.0.0"}])"
                           : R"([{"mod":"newmod","version":"1.0.0"},{"mod":"oldmod","version":"1.0.0"}])");
        r->set_live([live](const stage::LiveHandoff& h) { *live = h; });
        files.log.clear();
        r->run({});
        r->finish({});
        *served = view.served;
        *log = files.log;
        return r;
    };
    std::set<std::string> served;
    stage::LiveHandoff live;
    std::vector<std::string> log;
    auto r = start(false, &served, &live, &log);
    bool said = false;
    for (const std::string& l : log) said = said || l.find("a data-only start") != std::string::npos;
    check(said, "kiln.log says the start is data-only");
    // (the balance table is read for its gear constants at any decode: model.cpp balance_constants, one small resource)
    check(!served.count(g(100)) && !served.count(g(300)) && !served.count(g(600)) && !served.count(kLootItems),
          "a data-only start reads none of the recipes, drop tables, random loot or loot items its edits never name");
    check(live.partial_base && bool(live.prepare), "the handoff's base is partial, the whole one waits for a first use");
    const auto f = live.result->fields.find({"items", "game:plank", "maxStack"});
    check(f != live.result->fields.end() && f->second.result.as_double() == 50, "the edits composed over what was read: 50");
    stage::LiveData data;
    std::string why;
    check(live.prepare(&data, &why), "a first use prepares the whole base: " + why);
    check(data.base.registries.count("balance") && data.base.registries.count("items"), "the whole base: every registry");
    const auto whole = data.result.fields.find({"items", "game:plank", "maxStack"});
    check(whole != data.result.fields.end() && whole->second.result.as_double() == 50 && whole->second.chain.size() == f->second.chain.size(),
          "the same edits over the whole base give the same value and chain");
    // a start with a mod whose code uses the registry API reads the whole base at the stage, as before
    auto r2 = start(true, &served, &live, &log);
    check(served.count(g(100)) && served.count(g(600)) && !live.partial_base, "a registry user's start reads the whole base at the stage");
}

// Review of jace-b1 (EMBER #10): a data-only start's component selectors ("component:<kind>") select over the traits its part read;
// the first use composes the same edits over the whole base, which must hold the same component traits, or a hasNot takes every
// template (a live field written where the start did not) and a has none.
std::vector<stage::Env::DataFile> component_sections(const Schema& schema) {
    return stage::read_sections("compmod", "1.0.0",
                                {{"content/c.json", R"({"registry": {"alter": [
                                    {"registry": "storage", "select": {"id": "*", "hasNot": ["component:lockable"]}, "field": "areaDeposit", "op": true},
                                    {"registry": "storage", "select": {"id": "*", "has": ["component:lockable"]}, "field": "craftingStock", "op": false}]}})"}},
                                schema);
}
void data_only_component_selectors_over_the_whole_base(const std::string& dir) {
    TreeView view = world();
    auto chest = [&](int n, const std::string& name, bool locked) {
        json comps = json::array({{{"$type", "InventorySetup"}}, {{"$type", "InventoryCraftingStock"}, {"canReceiveAreaDeposit", false}}});
        if (locked) comps.push_back({{"$type", "Lockable"}});
        view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", comps}});
    };
    chest(410, "Chest_Magic", false);
    chest(411, "Chest_Locked", true);
    Files files;
    {  // the build's first start writes its id table
        stage::Runner first(env_of(&view, &files, dir, &no_sections));
        first.run({});
        first.finish({});
    }
    stage::Env e = env_of(&view, &files, dir, &component_sections);
    e.prepare_live = true;
    stage::Runner r(std::move(e));
    stage::LiveHandoff live;
    r.set_live([&live](const stage::LiveHandoff& h) { live = h; });
    r.run({});
    r.finish({});
    auto picks = [](const Result& res, const std::string& field) {
        std::set<std::string> ids;
        for (const auto& [ref, f] : res.fields)
            if (ref.registry == "storage" && ref.field == field) ids.insert(ref.id);
        return ids;
    };
    check(live.partial_base && bool(live.prepare), "a data-only start: the whole base waits for a first use");
    check(picks(*live.result, "areaDeposit") == std::set<std::string>{"game:chest_magic"} &&
              picks(*live.result, "craftingStock") == std::set<std::string>{"game:chest_locked"},
          "the start: hasNot lockable takes the magic chest, has lockable the locked one");
    stage::LiveData data;
    std::string why;
    check(live.prepare(&data, &why), "a first use prepares the whole base: " + why);
    check(picks(data.result, "areaDeposit") == std::set<std::string>{"game:chest_magic"},
          "the first use over the whole base: hasNot lockable still takes the magic chest only (not the locked one)");
    check(picks(data.result, "craftingStock") == std::set<std::string>{"game:chest_locked"},
          "the first use over the whole base: has lockable still takes the locked chest");
}

// loot-registry (storage 0.1.2): a pack selecting game:lootchest_* edits the random loot of the loot chests and loot containers. The
// selector's "has component:randomLootSlotCount" keeps a station out; the edits compose over a data-only start's partial base
// and over the whole base to the same values (the first use), and a mul with a max never passes its ceiling.
std::vector<stage::Env::DataFile> loot_chest_sections(const Schema& schema) {
    const std::string sel = R"({"id": "game:lootchest_*", "has": ["component:randomLootSlotCount"]})";
    const std::string op = R"({"mul": 2, "max": 8})";
    return stage::read_sections(
        "lootmod", "1.0.0",
        {{"content/l.json", R"({"registry": {"alter": [
            {"registry": "storage", "select": )" + sel + R"(, "field": "loot.slots.min", "op": )" + op + R"(},
            {"registry": "storage", "select": )" + sel + R"(, "field": "loot.slots.max", "op": )" + op + R"(},
            {"registry": "storage", "select": {"id": "game:lootcontainer_*"}, "field": "loot.slots.max", "op": {"add": 1, "max": 8}}]})" + "}"}},
        schema);
}
void data_only_loot_chest_pack(const std::string& dir) {
    TreeView view = world();
    auto add = [&](int n, const std::string& name, bool rolls, int lo, int hi) {
        json comps = json::array({{{"$type", "InventorySetup"}}});
        if (rolls) {
            comps.push_back({{"$type", "RandomLootSlotCount"}, {"slotsMin", lo}, {"slotsMax", hi}});
            comps.push_back({{"$type", "RandomLoot"}, {"disableRandomLoot", false}});
        }
        view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", comps}});
    };
    add(420, "Lootchest_Random_Silver", true, 1, 4);   // 1..4 -> 2..8
    add(421, "Lootchest_Fixed_Five", true, 5, 5);      // 5..5 -> 8..8 (the ceiling)
    add(422, "Lootchest_Plain_Store", false, 0, 0);    // holds no random loot: the selector's has keeps it out
    add(423, "Lootcontainer_Corpse", true, 1, 2);      // a loot container: only its maximum changes (2 -> 3)
    Files files;
    {
        stage::Runner first(env_of(&view, &files, dir, &no_sections));
        first.run({});
        first.finish({});
    }
    stage::Env e = env_of(&view, &files, dir, &loot_chest_sections);
    e.prepare_live = true;
    stage::Runner r(std::move(e));
    stage::LiveHandoff live;
    r.set_live([&live](const stage::LiveHandoff& h) { live = h; });
    r.run({});
    r.finish({});
    auto number = [](const Result& res, const std::string& id, const std::string& field) -> double {
        const auto f = res.fields.find({"storage", id, field});
        return f == res.fields.end() ? -1.0 : f->second.result.as_double();
    };
    auto picked = [](const Result& res, const std::string& field) {
        std::set<std::string> ids;
        for (const auto& [ref, f] : res.fields)
            if (ref.registry == "storage" && ref.field == field) ids.insert(ref.id);
        return ids;
    };
    auto check_values = [&](const Result& res, const std::string& when) {
        check(picked(res, "loot.slots.min") == std::set<std::string>{"game:lootchest_random_silver", "game:lootchest_fixed_five"} &&
                  picked(res, "loot.slots.max") == std::set<std::string>{"game:lootchest_random_silver", "game:lootchest_fixed_five", "game:lootcontainer_corpse"},
              when + ": the pack takes the two loot chests that roll, not the plain one: " + std::to_string(picked(res, "loot.slots.min").size()));
        check(number(res, "game:lootchest_random_silver", "loot.slots.min") == 2 && number(res, "game:lootchest_random_silver", "loot.slots.max") == 8,
              when + ": 1 to 4 doubled is 2 to 8");
        check(number(res, "game:lootchest_fixed_five", "loot.slots.min") == 8 && number(res, "game:lootchest_fixed_five", "loot.slots.max") == 8,
              when + ": 5 doubled stops at the ceiling 8, never 10");
        check(number(res, "game:lootcontainer_corpse", "loot.slots.max") == 3 && number(res, "game:lootcontainer_corpse", "loot.slots.min") == -1.0,
              when + ": the corpse container's maximum 2 plus 1, its minimum untouched");
    };
    check(live.partial_base && bool(live.prepare), "a data-only start: the whole base waits for a first use");
    check_values(*live.result, "the start");
    stage::LiveData data;
    std::string why;
    check(live.prepare(&data, &why), "a first use prepares the whole base: " + why);
    check_values(data.result, "the first use over the whole base");
}

}  // namespace
namespace kc::registry::stage {
std::string cache_family(const Env& env, const map::RegMap& rm, const model::Need& need);
std::string cache_path(const std::string& family);
void prune_partial_caches(const Env& env, const map::RegMap& rm, const std::string& written);
}  // namespace kc::registry::stage
namespace {
// the partial base caches data-only starts keep: the newest 8 (the one just written among them), never the whole base's
void ownership_cache_keys(const std::string& dir) {
    TreeView view = world(); Files files;
    auto e = env_of(&view, &files, dir, &no_sections); e.schema = generated_schema();
    map::RegMap rm; std::vector<std::string> errors; e.regmap(&rm, &errors);
    model::Need need; need.all = true;
    const auto family = stage::cache_family(e, rm, need), schema_key = plan_cache::schema_digest(*e.schema);
    e.schema->registries.at("balance").fields.at("skillPointsPerLevel").side = "client";
    check(stage::cache_family(e, rm, need) != family && plan_cache::schema_digest(*e.schema) != schema_key, "field side invalidates base and plan identity");
    e.schema = generated_schema();
    e.schema->registries.at("balance").fields.at("skillPointsPerLevel").joined_client = "localOnly";
    check(stage::cache_family(e, rm, need) != family && plan_cache::schema_digest(*e.schema) != schema_key, "joinedClient invalidates base and plan identity");
    e.schema = generated_schema();
    rm.registries.at("balance").entries.side = "client";
    check(stage::cache_family(e, rm, need) != family, "source side invalidates cache identity");
    rm.registries.at("balance").entries.side = "both";
    rm.registries.at("randomLoot").entries.sources[0].side = "client";
    check(stage::cache_family(e, rm, need) != family, "nested source side invalidates cache identity");
}

void partial_caches_are_bounded(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Env e = env_of(&view, &files, dir, &no_sections);
    map::RegMap rm;
    model::Need all;
    all.all = true;
    const std::string whole = stage::cache_path(stage::cache_family(e, rm, all));
    files.data[whole] = "{}", files.times[whole] = 1;  // the oldest of all
    for (int i = 0; i < 12; ++i) {
        const std::string rel = "cache/partial" + std::to_string(i) + ".json";
        files.data[rel] = "{}", files.times[rel] = 100 + i;
    }
    const std::string written = std::string(64, 'f'), mine = stage::cache_path(written);
    files.data[mine] = "{}", files.times[mine] = 50;  // just written, though its time reads older (a coarse clock)
    stage::prune_partial_caches(e, rm, written);
    size_t partial = 0;
    for (const auto& [rel, t] : files.data) partial += rel.rfind("cache/partial", 0) == 0;
    check(files.data.count(whole) == 1, "the whole base's cache stays");
    check(files.data.count(mine) == 1, "the one just written stays");
    check(partial == 7 && files.data.count("cache/partial11.json") && !files.data.count("cache/partial4.json"),
          "and the 7 newest others: " + std::to_string(partial));
}

void generations_from_the_order(const std::string& dir) {
    auto start = [&](const std::string& order, bool folders_gate) {
        TreeView view = world();
        Files files;
        stage::Env e = env_of(&view, &files, dir, &gate_sections);
        e.folders = [] { return std::vector<std::pair<std::string, std::string>>{{"newmod", "1.0.0"}, {"oldmod", "1.0.0"}}; };
        if (folders_gate) e.folder_generations = [] { return std::map<std::string, uint8_t>{{"newmod", 1}}; };
        stage::Runner r(std::move(e));
        if (!order.empty()) check(r.set_order(order) == KILN_OK, "set_order with gate rows");
        std::map<std::string, uint8_t> gens;
        std::vector<ModInput> inputs;
        r.set_live([&](const stage::LiveHandoff& h) {
            if (h.generations) gens = *h.generations;
            if (h.inputs) inputs = *h.inputs;
        });
        r.run({});
        r.finish({});
        const json rep = json::parse(files.report);
        int64_t v = -1;
        for (const auto& f : rep["fields"])
            if (f.value("registry", "") == "items" && f.value("id", "") == "game:plank" && f.value("field", "") == "maxStack") v = f.value("result", int64_t{-1});
        return std::make_tuple(v, gens, inputs);
    };
    {
        const auto [v, gens, inputs] = start(R"([{"mod":"newmod","version":"1.0.0","gate":1},{"mod":"oldmod","version":"1.0.0","gate":0}])", false);
        check(v == 100, "a generation-1 mod earlier in load order wins over a generation-0 mod after it: " + std::to_string(v));
        check(gens.size() == 1 && gens.count("newmod") && gens.at("newmod") == 1, "the live back-end gets the generations");
        bool tagged = false;
        for (const ModInput& in : inputs) tagged = tagged || (in.id == "newmod" && in.generation == 1);
        check(tagged, "the inputs carry their mod's generation");
    }
    {
        const auto [v, gens, inputs] = start(R"([{"mod":"newmod","version":"1.0.0"},{"mod":"oldmod","version":"1.0.0"}])", false);
        check(v == 50 && gens.empty(), "no gate rows: the later absolute wins, as before the Gate: " + std::to_string(v));
    }
    {
        const auto [v, gens, inputs] = start(R"([{"mod":"newmod","version":"1.0.0","gate":"1"},{"mod":"oldmod","version":"1.0.0","gate":2}])", false);
        check(v == 50 && gens.empty(), "a gate value other than 1 is generation 0");
    }
    {
        const auto [v, gens, inputs] = start("", true);
        check(v == 100 && gens.count("newmod"), "the folders' order: the generations from the mods' own manifests: " + std::to_string(v));
    }
    {
        const auto [v, gens, inputs] = start(R"([{"mod":"newmod","version":"1.0.0"},{"mod":"oldmod","version":"1.0.0"}])", true);
        check(v == 50, "with Kiln.Host's order the folders' manifests are not read (its rows decide): " + std::to_string(v));
    }
}

void id_table_without_content(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &no_sections));
    r.run({});
    r.finish({});
    const std::string rel = "ids-server-" + kExe + ".json";
    check(files.data.count(rel) && json::parse(files.data[rel])["registries"]["items"][g(2)] == "game:plank" && !view.served.empty(),
          "no registry content, no id table for this build yet: the id table is written");
    check(json::parse(files.report)["fields"].empty(), "and registry.json holds nothing");
    TreeView view2 = world();
    Files files2;
    files2.data = files.data;
    // proof-2 N7: the id table (1.9 MB on a real build) is only looked up, never read whole, to learn that it exists
    stage::Env e2 = env_of(&view2, &files2, dir, &no_sections);
    size_t id_reads = 0, id_lookups = 0;
    auto read = e2.read_data;
    e2.read_data = [read, rel, &id_reads](const std::string& x) { if (x == rel) ++id_reads; return read(x); };
    e2.data_exists = [&files2, rel, &id_lookups](const std::string& x) { if (x == rel) ++id_lookups; return files2.data.count(x) != 0; };
    stage::Runner r2(std::move(e2));
    r2.run({});
    r2.finish({});
    check(view2.served.empty(), "the next start with no registry content reads nothing");
    check(id_lookups == 1 && id_reads == 0, "the id table's existence is one lookup, nothing read: " + std::to_string(id_lookups) + " lookups, " +
                                                std::to_string(id_reads) + " reads");
    // without data_exists (an older host env) the read stays the fallback
    TreeView view3 = world();
    Files files3;
    files3.data = files.data;
    stage::Runner r3(env_of(&view3, &files3, dir, &no_sections));
    r3.run({});
    r3.finish({});
    check(view3.served.empty(), "without data_exists the read decides, as before");
}

void bridge_knowledge_rewards() {
    kc::rbtest::knowledge_type();
    std::vector<uint8_t> bytes(24, 0);
    const int32_t relative = 8; const uint32_t count = 2, root = 42, well = 99;
    std::memcpy(bytes.data(), &relative, 4); std::memcpy(bytes.data() + 4, &count, 4);
    std::memcpy(bytes.data() + 8, &root, 4); bytes[12] = 1;
    std::memcpy(bytes.data() + 16, &well, 4); bytes[20] = 3;
    const auto original = bytes;
    const auto schema = generated_schema();
    map::RegistryMap reg; reg.registry = "knowledge"; reg.entries.kind = map::EntryKind::Array; reg.entries.array = "skillPoints";
    map::Row row; row.field = "skillPoints"; row.paths = {"amount"}; row.conv = "int"; row.backend = map::Backend::Boot;
    reg.rows[row.field] = row;
    stage::BootResource rb; rb.key = key_of(g(777), "keen::GameKnowledgeResource"); rb.type = "keen::GameKnowledgeResource";
    for (int i = 0; i < 2; ++i) {
        ChainRow edit; edit.kind = WriterKind::Registry; edit.mod = "rewards"; edit.op.set = true;
        edit.op.value = Value::integer(i == 0 ? 2 : 5);
        rb.fields.push_back({{"knowledge", i == 0 ? "game:knowledge_0000002a" : "game:knowledge_00000063", "skillPoints"},
            &reg, &reg.rows.at("skillPoints"), *schema.registry("knowledge")->field("skillPoints"), {edit}, i});
    }
    std::vector<stage::BootOutcome> outcomes; std::vector<std::string> notes;
    check(boothook::write(rb.key, rb.type, &bytes, rb, &outcomes, &notes) == 2, "root and well written into served resource copy");
    auto expected = original; expected[12] = 2; expected[20] = 5;
    check(bytes == expected && outcomes.size() == 2 && outcomes[0].ok && outcomes[1].ok, "only the two reward bytes change");
    check(boothook::reward_copy_refusal(rb.type, original.data(), original.size(), bytes, false).empty(),
          "safe root/well edits do not require the wide hook");
    bytes[12] = 127; bytes[20] = 128;
    check(boothook::reward_copy_refusal(rb.type, original.data(), original.size(), bytes, false).empty(), "an exact byte total is safe");
    bytes[20] = 129;
    check(boothook::reward_copy_refusal(rb.type, original.data(), original.size(), bytes, false).find("total 256") != std::string::npos,
          "the combined table is refused before publication without a wide hook");
    check(boothook::reward_copy_refusal(rb.type, original.data(), original.size(), bytes, true).empty(), "an installed hook permits the wider sum");
    check(boothook::reward_copy_refusal(rb.type, bytes.data(), bytes.size(), bytes, false).empty(), "unrelated edits do not replace a pre-existing reward table");
}

void bridge_reward_families_atomic() {
    kc::rbtest::knowledge_type();
    std::vector<uint8_t> bytes(32, 0);
    auto put = [&](size_t at, auto value) { std::memcpy(bytes.data() + at, &value, sizeof value); };
    put(0, int32_t{8}); put(4, uint32_t{3});
    put(8, uint32_t{42}); bytes[12] = 10;
    put(16, uint32_t{43}); bytes[20] = 200;
    put(24, uint32_t{99}); bytes[28] = 1;
    const auto original = bytes;
    const auto schema = generated_schema();
    map::RegistryMap reg; reg.registry = "knowledge"; reg.entries.kind = map::EntryKind::Array; reg.entries.array = "skillPoints";
    map::Row row; row.field = "skillPoints"; row.paths = {"amount"}; row.conv = "int"; row.backend = map::Backend::Boot;
    reg.rows[row.field] = row;
    stage::BootResource rb; rb.key = key_of(g(778), "keen::GameKnowledgeResource"); rb.type = "keen::GameKnowledgeResource";
    ChainRow set; set.kind = WriterKind::Registry; set.mod = "family"; set.op.set = true; set.op.value = Value::integer(2);
    ChainRow add = set; add.mod = "later-family"; add.op.set = false; add.op.add = 1;
    ChainRow override = set; override.mod = "earlier-override"; override.op.value = Value::integer(9);
    rb.fields.push_back({{"knowledge", "game:knowledge_0000002a", "skillPoints"}, &reg, &reg.rows.at("skillPoints"),
        *schema.registry("knowledge")->field("skillPoints"), {override}, 0});
    for (int i = 0; i < 2; ++i) rb.fields.push_back({{"balance", "game:balance", "skillPoints.shroudRoot"}, &reg, &reg.rows.at("skillPoints"),
        *schema.registry("balance")->field("skillPoints.shroudRoot"), {set, add}, i, true});
    auto well = set; well.op.value = Value::integer(4);
    rb.fields.push_back({{"balance", "game:balance", "skillPoints.elixirWell"}, &reg, &reg.rows.at("skillPoints"),
        *schema.registry("balance")->field("skillPoints.elixirWell"), {well}, 2, true});
    std::vector<stage::BootOutcome> outcomes; std::vector<std::string> notes;
    check(boothook::write(rb.key, rb.type, &bytes, rb, &outcomes, &notes) == 4, "family chains then per-entry override write four leaves");
    check(bytes[12] == 9 && bytes[20] == 3 && bytes[28] == 4, "per-entry wins even when its pack and field precede a later family; family packs layer normally");
    rb.fields[0].rows[0].op.set = false; rb.fields[0].rows[0].op.add = 5;
    bytes = original; outcomes.clear(); notes.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &outcomes, &notes) == 4 && bytes[12] == 8 && bytes[20] == 3,
          "an earlier relative per-entry edit reads the later family result");
    rb.fields.erase(rb.fields.begin()); rb.fields.pop_back();
    for (auto& f : rb.fields) { f.rows = {set}; f.rows[0].op.set = false; f.rows[0].op.mul = 2; }
    bytes = original; outcomes.clear(); notes.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &outcomes, &notes) == 0 && bytes == original, "one overflowing member rolls back the entire family, not just that member");
    check(outcomes.size() == 1 && !outcomes[0].ok, "one failure outcome names the family field");
    auto later = rb.fields.front().rows.front(); later.mod = "invalid-later";
    auto earlier = later; earlier.mod = "valid-earlier"; earlier.op.mul.reset(); earlier.op.add = 5;
    auto last = earlier; last.mod = "valid-last"; last.op.add = -1;
    for (auto& f : rb.fields) f.rows = {earlier, later, last};
    outcomes.clear(); notes.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &outcomes, &notes) == 2 && bytes[12] == 14 && bytes[20] == 204,
          "one invalid intermediate must not remove an earlier valid family writer or become the base of a later one");
    check(outcomes.size() == 2 && outcomes.front().rejected_writer && outcomes.front().rejected_writer->mod == "invalid-later" &&
              outcomes.back().writer_values == std::vector<Value>{Value::integer(15), Value::integer(14)},
          "the refused writer is named and the accepted representative history is kept");
}

void balance_reward_family_stage(const std::string& dir) {
    kc::rbtest::knowledge_type();
    Files files;
    for (int run = 0; run < 2; ++run) {
        TreeView view = world();
        view.add("keen::GameKnowledgeResource", g(778), {{"skillPoints", json::array({
            {{"knowledgeId", {{"id", {{"value", 42}}}}}, {"amount", 250}},
            {{"knowledgeId", {{"id", {{"value", 43}}}}}, {"amount", 7}},
            {{"knowledgeId", {{"id", {{"value", 99}}}}}, {"amount", 1}}})}});
        view.add("keen::GameKnowledgeQueryResourceDb", g(779), {{"queries", json::array({{{"actions", json::array({
            {{"type", "Knowledge"}, {"name", "additional_skillpoint_01"}, {"query", {{"knowledgeOrQueryId", {{"value", 42}}}}}},
            {{"type", "Knowledge"}, {"name", "plant_2"}, {"query", {{"knowledgeOrQueryId", {{"value", 43}}}}}},
            {{"type", "Knowledge"}, {"name", "well_03"}, {"query", {{"knowledgeOrQueryId", {{"value", 99}}}}}}})}}})}});
        auto e = env_of(&view, &files, dir, nullptr);
        e.data = [](const Schema& schema) {
            auto out = stage::read_sections("early", "1", {{"content/a.json", R"({"registry":{"alter":[
                {"registry":"knowledge","select":"game:knowledge_0000002a","field":"skillPoints","op":{"add":10}},
                {"registry":"knowledge","select":"game:knowledge_0000002b","field":"skillPoints","op":{"base":"game","add":3}}]}})"}}, schema);
            auto later = stage::read_sections("late", "1", {{"content/b.json", R"({"registry":{"alter":[
                {"registry":"balance","select":"game:balance","field":"skillPoints.shroudRoot","op":2},
                {"registry":"balance","select":"game:balance","field":"skillPoints.elixirWell","op":4},
                {"registry":"knowledge","select":"game:knowledge_0000002b","field":"skillPoints","op":250},
                {"registry":"knowledge","select":"*","field":"skillPoints","op":{"add":10}}]}})"}}, schema);
            out.insert(out.end(), later.begin(), later.end()); return out;
        };
        e.folders = [] { return std::vector<std::pair<std::string, std::string>>{{"early", "1"}, {"late", "1"}}; };
        stage::Runner runner(std::move(e));
        runner.set_order(R"([{"mod":"early","version":"1","registry":true,"gate":1},{"mod":"late","version":"1","gate":0}])");
        const auto boot = runner.run({});
        const auto found = std::find_if(boot.begin(), boot.end(), [](const auto& b) { return b.type == "keen::GameKnowledgeResource"; });
        check(found != boot.end() && found->fields.size() == 6, "cold/cached stage expands both families and entry chains to the knowledge resource");
        std::vector<uint8_t> bytes(32, 0); const int32_t relative = 8; const uint32_t count = 3;
        const uint32_t root = 42, sibling = 43, well = 99;
        std::memcpy(bytes.data(), &relative, 4); std::memcpy(bytes.data()+4, &count, 4); bytes[12]=250; bytes[20]=7; bytes[28]=1;
        std::memcpy(bytes.data()+8, &root, 4); std::memcpy(bytes.data()+16, &sibling, 4); std::memcpy(bytes.data()+24, &well, 4);
        std::vector<stage::BootOutcome> outcomes; std::vector<std::string> notes;
        auto changed = bytes;
        std::memcpy(changed.data()+8, &well, 4); std::memcpy(changed.data()+16, &root, 4); std::memcpy(changed.data()+24, &sibling, 4);
        const auto before = changed;
        check(boothook::write(found->key, found->type, &changed, *found, &outcomes, &notes) == 0 && changed == before,
              "a served table reordered after planning is refused rather than writing rewards to the wrong flag ids");
        outcomes.clear(); notes.clear();
        boothook::write(found->key, found->type, &bytes, *found, &outcomes, &notes);
        check(bytes[12] == 12 && bytes[20] == 10 && bytes[28] == 4,
              "relative edits read the family; explicit game base and Gate generation still win; overflowing wildcard changes nothing");
        runner.finish(outcomes);
        std::string resolved;
        check(runner.read(2, "knowledge", "game:knowledge_00000063", "skillPoints", &resolved) == KILN_OK && resolved == "4",
              "the resolved knowledge view reports an implicit family reward, not its original amount");
        check(runner.read(0, "knowledge", "game:knowledge_00000063", "skillPoints", &resolved) == KILN_OK && resolved == "1",
              "family readback leaves the original knowledge base view unchanged");
        check(runner.read(2, "knowledge", "game:knowledge_0000002a", "skillPoints", &resolved) == KILN_OK && resolved == "12",
              "family readback preserves the explicit per-entry result");
    }
}

void reward_family_join_and_refusal(const std::string& dir) {
    kc::rbtest::knowledge_type();
    auto run = [&](const json& other_amount) {
        TreeView view = world();
        Files files;
        files.data["ids-server-" + kExe + ".json"] = "{}";  // an existing install can defer the full registry view
        view.add("keen::GameKnowledgeResource", g(778), {{"skillPoints", json::array({
            {{"knowledgeId", {{"id", {{"value", 42}}}}}, {"amount", 1}},
            {{"knowledgeId", {{"id", {{"value", 43}}}}}, {"amount", other_amount}}})}});
        view.add("keen::GameKnowledgeQueryResourceDb", g(779), {{"queries", json::array({{{"actions", json::array({
            {{"type", "Knowledge"}, {"name", "plant_1"}, {"query", {{"knowledgeOrQueryId", {{"value", 42}}}}}},
            {{"type", "Knowledge"}, {"name", "plant_2"}, {"query", {{"knowledgeOrQueryId", {{"value", 43}}}}}}})}}})}});
        auto e = env_of(&view, &files, dir, nullptr);
        e.prepare_live = true;
        e.data = [](const Schema& schema) {
            return stage::read_sections("shared", "1", {{"content/a.json", R"({"registry":{"alter":[
                {"registry":"balance","select":"game:balance","field":"skillPoints.shroudRoot","op":{"add":1}}]}})"}}, schema);
        };
        e.folders = [] { return std::vector<std::pair<std::string, std::string>>{{"shared", "1"}}; };
        stage::Runner runner(std::move(e));
        runner.set_order(R"([{"mod":"shared","version":"1"}])");
        const auto boot = runner.run({});
        std::vector<uint8_t> bytes(24, 0);
        const int32_t relative = 8; const uint32_t count = 2, first = 42, second = 43;
        std::memcpy(bytes.data(), &relative, 4); std::memcpy(bytes.data()+4, &count, 4);
        std::memcpy(bytes.data()+8, &first, 4); std::memcpy(bytes.data()+16, &second, 4);
        bytes[12] = 1; bytes[20] = other_amount.is_number_unsigned() || other_amount.is_number_integer() ? other_amount.get<uint8_t>() : 1;
        std::vector<stage::BootOutcome> outcomes; std::vector<std::string> notes;
        for (const auto& b : boot)
            if (b.type == "keen::GameKnowledgeResource") boothook::write(b.key, b.type, &bytes, b, &outcomes, &notes);
        runner.finish(outcomes);
        std::string resolved;
        check(runner.read(2, "balance", "game:balance", "skillPoints.shroudRoot", &resolved) == KILN_OK &&
                  resolved == (other_amount.is_null() ? "1" : "2"),
              "preparing the full view preserves the reward family's boot decision and actual value");
        return std::pair{json::parse(files.report), bytes[12]};
    };
    const auto one = run(1).first, two = run(2).first;
    const auto first_join = one.value("bootSync", json()), second_join = two.value("bootSync", json());
    check(first_join.is_object() && second_join.is_object() && first_join != second_join,
          "join fingerprint changes when a non-representative member of a shared reward family differs");
    const auto [invalid, first] = run(nullptr);
    check(first == 1 && !invalid["refused"].empty(), "an unreadable family member refuses the family, rather than writing its readable siblings");
}

void bridge_write() {
    bridge_knowledge_rewards();
    bridge_reward_families_atomic();
    kc::rbtest::balance_type();
    std::vector<uint8_t> bytes(8, 0);
    const uint32_t cap = 55, sp = 4;
    std::memcpy(bytes.data(), &cap, 4);
    std::memcpy(bytes.data() + 4, &sp, 4);
    const Schema schema = generated_schema();
    map::RegistryMap reg;
    reg.registry = "balance";
    map::Row row;
    row.field = "levelCap", row.paths = {"playerLevelCap"}, row.conv = "int", row.backend = map::Backend::Boot;
    reg.rows["levelCap"] = row;
    stage::BootResource rb;
    rb.key = key_of(kBalance, "keen::BalancingTable");
    rb.type = "keen::BalancingTable";
    ChainRow add;
    add.kind = WriterKind::Registry, add.mod = "bigmod";
    add.op.add = 5;
    rb.fields.push_back({{"balance", "game:balance", "levelCap"}, &reg, &reg.rows["levelCap"], *schema.registry("balance")->field("levelCap"), {add}});
    std::vector<stage::BootOutcome> out;
    std::vector<std::string> notes;
    const size_t n = boothook::write(rb.key, rb.type, &bytes, rb, &out, &notes);
    uint32_t now = 0;
    std::memcpy(&now, bytes.data(), 4);
    check(n == 1 && now == 60 && out.size() == 1 && out[0].ok && out[0].written == Value::integer(60),
          "the registry's +5 over what the old documents left (55) is written: 60");
    rb.fields[0].spec.side = "client";
    rb.fields[0].spec.joined_client = "localOnly";
    rb.side = "server";
    const auto unchanged = bytes;
    out.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &out, &notes) == 0 && bytes == unchanged && out.size() == 1 &&
          !out[0].ok && out[0].why == "client-only field: it applies on each player's own game", "boot bridge refuses an opposite-side planned field without writing");
    rb.side = "client";
    out.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &out, &notes) == 1 && out[0].ok, "applicable client field is still written");
    row.paths = {"noSuchMember"};
    reg.rows["levelCap"] = row;
    out.clear();
    check(boothook::write(rb.key, rb.type, &bytes, rb, &out, &notes) == 0 && out.size() == 1 && !out[0].ok && !out[0].why.empty(), "a member that is not there: not written, with why: " + (out.empty() ? "" : out[0].why));
}
// ---- dev.32 R3c: storage.craftingStock through the boot back-end: the template gains (zeroed) or loses the crafting stock
// component on the copy; only a template with an inventory can be given it (regmap "needs"); the value it has: nothing written ----
void bridge_has_component(const std::string& dir) {
    kc::rbtest::template_types();
    std::vector<std::string> errs;
    map::RegMap rm;
    check(map::load_dir(dir, "server", "", &rm, &errs), "the regmap loads");
    const map::RegistryMap& reg = rm.registries.at("storage");
    const Schema schema = generated_schema();
    constexpr uint32_t SETUP = 0xc24df82au, STOCK = 0xe41a0d1fu, FUEL = 0x560461c1u, HEALTH = 0x48ea1d2fu;
    auto holds = [](const std::vector<uint8_t>& b, const char* comp) {
        json j;
        std::string w;
        return model::bytes_member(b.data(), b.size(), "keen::ecs::TemplateResource", comp, &j, &w);
    };
    struct Wrote {
        size_t n = 0;
        std::vector<stage::BootOutcome> out;
        std::vector<std::string> notes;
    };
    auto set = [&](std::vector<uint8_t>* b, bool to) {
        stage::BootResource rb;
        rb.key = key_of(g(600), "keen::ecs::TemplateResource");
        rb.type = "keen::ecs::TemplateResource";
        ChainRow c;
        c.kind = WriterKind::Registry, c.mod = "stockmod";
        c.op.set = true, c.op.value = Value::boolean(to);
        rb.fields.push_back({{"storage", "game:chest", "craftingStock"}, &reg, &reg.rows.at("craftingStock"), *schema.registry("storage")->field("craftingStock"), {c}});
        Wrote w;
        w.n = boothook::write(rb.key, rb.type, b, rb, &w.out, &w.notes);
        return w;
    };
    // an ordinary chest made crafting stock: the component is there, zeroed (no area deposits), the list sorted by type name
    {
        std::vector<uint8_t> b = kc::rbtest::template_bytes({{SETUP, 4, 24}, {HEALTH, 4, 9}});
        const Wrote w = set(&b, true);
        json flag;
        std::string why;
        check(w.n == 1 && w.out.size() == 1 && w.out[0].ok && w.out[0].written == Value::boolean(true) && holds(b, "InventoryCraftingStock"),
              "the chest holds the crafting stock component now: " + (w.out.empty() ? std::string("no outcome") : w.out[0].why));
        check(model::bytes_member(b.data(), b.size(), "keen::ecs::TemplateResource", "InventoryCraftingStock.canReceiveAreaDeposit", &flag, &why) && flag == false,
              "zeroed: it takes no area deposits until areaDeposit says so: " + flag.dump());
        check(holds(b, "InventorySetup") && holds(b, "Health"), "its other components stay");
        check(!w.notes.empty() && w.notes[0].find("gained a component") != std::string::npos, "kiln.log's line says so");
    }
    // a Magic chest taken out of the base's stock: the component goes, the rest stays
    {
        std::vector<uint8_t> b = kc::rbtest::template_bytes({{STOCK, 1, 1}, {SETUP, 4, 24}});
        const Wrote w = set(&b, false);
        check(w.n == 1 && w.out.size() == 1 && w.out[0].ok && !holds(b, "InventoryCraftingStock") && holds(b, "InventorySetup"),
              "the Magic chest no longer holds it: " + (w.out.empty() ? std::string() : w.out[0].why));
    }
    // a well (no inventory) cannot be crafting stock: refused in Kiln words, nothing written
    {
        std::vector<uint8_t> b = kc::rbtest::template_bytes({{FUEL, 1, 0}});
        const std::vector<uint8_t> was = b;
        const Wrote w = set(&b, true);
        check(w.n == 0 && w.out.size() == 1 && !w.out[0].ok && w.out[0].why == "only a container (an entry with an inventory) can be crafting stock" && b == was,
              "a well is refused, nothing written: " + (w.out.empty() ? std::string() : w.out[0].why));
        check(w.out[0].why.find("InventorySetup") == std::string::npos, "the refusal names no game type");
    }
    // the value the template has: nothing written
    {
        std::vector<uint8_t> b = kc::rbtest::template_bytes({{STOCK, 1, 1}, {SETUP, 4, 24}});
        const std::vector<uint8_t> was = b;
        const Wrote w = set(&b, true);
        check(w.n == 0 && w.out.size() == 1 && w.out[0].ok && b == was, "already crafting stock: ok, nothing written");
    }
}

// ---- 0.2.0-dev.32.1 (the movement registry): a player template's slope angles are restart fields of the boot back-end: a scalar
// inside a template's component (SlopeConfig.slopeDefinition.slidingAngle) is written on the start's copy, a value or a relative op
// over what the copy holds, its neighbours kept; the value the template has writes nothing ----
void bridge_template_scalar(const std::string& dir) {
    kc::rbtest::template_types();
    std::vector<std::string> errs;
    map::RegMap rm;
    check(map::load_dir(dir, "server", "", &rm, &errs), "the regmap loads");
    const map::RegistryMap& reg = rm.registries.at("movement");
    const Schema schema = generated_schema();
    constexpr uint32_t SLOPE = 0x013eaa80u, HEALTH = 0x48ea1d2fu;
    auto player = [=] {  // a player template: its slope config's data is the first component's, at 48 (16-aligned after two list entries)
        std::vector<uint8_t> b = kc::rbtest::template_bytes({{SLOPE, 32, 0}, {HEALTH, 4, 9}});
        const float angles[4] = {45, 55, 65, 10};
        std::memcpy(b.data() + 48, angles, sizeof angles);
        return b;
    };
    auto angle = [](const std::vector<uint8_t>& b, int i) {
        float f;
        std::memcpy(&f, b.data() + 48 + 4 * i, 4);
        return f;
    };
    auto set = [&](std::vector<uint8_t>* b, const char* field, Op op, std::vector<stage::BootOutcome>* out, std::vector<std::string>* notes) {
        stage::BootResource rb;
        rb.key = key_of(g(601), "keen::ecs::TemplateResource");
        rb.type = "keen::ecs::TemplateResource";
        ChainRow c;
        c.kind = WriterKind::Registry, c.mod = "climber";
        c.op = op;
        rb.fields.push_back({{"movement", "game:1_player", field}, &reg, &reg.rows.at(field), *schema.registry("movement")->field(field), {c}});
        return boothook::write(rb.key, rb.type, b, rb, out, notes);
    };
    {
        std::vector<uint8_t> b = player();
        std::vector<stage::BootOutcome> out;
        std::vector<std::string> notes;
        Op op;
        op.set = true, op.value = Value::number(65);
        const size_t n = set(&b, "slope.sliding", op, &out, &notes);
        check(n == 1 && out.size() == 1 && out[0].ok && angle(b, 1) == 65.0f, "the player slides from 65 degrees: " + (out.empty() ? std::string() : out[0].why));
        check(angle(b, 0) == 45.0f && angle(b, 2) == 65.0f && angle(b, 3) == 10.0f && b[80] == 9, "the other angles and components stay");
        check(!notes.empty() && notes[0].find("movement") != std::string::npos, "kiln.log's line names the registry field");
    }
    {
        std::vector<uint8_t> b = player();
        std::vector<stage::BootOutcome> out;
        std::vector<std::string> notes;
        Op op;
        op.mul = 1.5;
        const size_t n = set(&b, "slope.fallDamage", op, &out, &notes);
        check(n == 1 && out[0].ok && angle(b, 2) == 97.5f, "a relative op over the copy's value: 65 x 1.5 = " + std::to_string(angle(b, 2)));
    }
    {
        std::vector<uint8_t> b = player();
        const std::vector<uint8_t> was = b;
        std::vector<stage::BootOutcome> out;
        std::vector<std::string> notes;
        Op op;
        op.set = true, op.value = Value::number(10);
        const size_t n = set(&b, "slope.slidingMaterial", op, &out, &notes);
        check(n == 0 && out[0].ok && b == was, "the value the template has: ok, nothing written");
    }
}

// ---- dev.32.2: an enum-named preset array goes through the real byte reader, stage and boot writer. Hard is last here,
// not at the shipped index 1: all three edits must follow its identity, and the identity itself must stay read-only. ----
void bridge_difficulty_presets(const std::string& dir) {
    kc::rbtest::difficulty_preset_types();
    struct BytesView final : kiln::boot_view::BaseView {
        std::vector<uint8_t> data;
        KilnAssetKey key = key_of("46e14df6-fb8f-4f66-9463-e23b9e19e48e", "keen::GameSettingsPresetsResource");
        const char* source() const override { return "live"; }
        bool ready(std::string*) override { return true; }
        std::string digest() override { return kiln::boot_gd::hex_of(kiln::boot_gd::sha256(std::string(data.begin(), data.end()))); }
        KilnResult tree(std::string_view, size_t, size_t, uint64_t, std::string*, size_t*, size_t*, std::string*) override { return KILN_ERR_UNAVAILABLE; }
        KilnResult bytes(const KilnAssetKey& k, size_t, std::string* out, std::string* why) override {
            if (k.type != key.type || std::memcmp(k.guid, key.guid, 16)) return *why = "not the preset resource", KILN_ERR_NOT_FOUND;
            out->assign(data.begin(), data.end());
            return KILN_OK;
        }
        void release() override {}
    } view;
    view.data.assign(0x128 + 4 * 0x98, 0xa5);
    auto put = [](std::vector<uint8_t>& bytes, size_t at, auto value) { std::memcpy(bytes.data() + at, &value, sizeof value); };
    put(view.data, 0x120, int32_t{8});
    put(view.data, 0x124, uint32_t{4});
    const uint8_t order[] = {3, 0, 1, 2};  // Survival, Default, Relaxed, Hard (shipped: Relaxed, Hard, Default, Survival)
    for (size_t i = 0; i < 4; ++i) {
        const size_t at = 0x128 + i * 0x98;
        put(view.data, at, order[i]);
        put(view.data, at + 8, float(1 + order[i]));
        put(view.data, at + 12, float(10 + order[i]));
        put(view.data, at + 8 + 0x2c, uint8_t{0});
        put(view.data, at + 8 + 0x78, int64_t{1800000000000});
    }
    Files files;
    stage::Env e = env_of(nullptr, &files, dir, nullptr);  // replace the tree source with the real byte reader below
    e.source = [&](std::string*) {
        return model::live_source(view, [&](uint32_t type, std::vector<KilnAssetKey>* out) {
            if (type == view.key.type) out->push_back(view.key);
            return true;
        });
    };
    e.data = [](const Schema& schema) {
        return stage::read_sections("presets", "1", {{"content/presets.json", R"({"registry":{"alter":[
            {"registry":"difficultyPresets","select":"game:hard","field":"playerHealthFactor","op":2.5},
            {"registry":"difficultyPresets","select":"game:hard","field":"tombstoneMode","op":"noTombstone"},
            {"registry":"difficultyPresets","select":"game:hard","field":"dayTimeDuration","op":1234.5},
            {"registry":"difficultyPresets","select":"game:hard","field":"presetId","op":"relaxed"}
        ]}})"}}, schema);
    };
    e.folders = [] { return std::vector<std::pair<std::string, std::string>>{{"presets", "1"}}; };
    stage::Runner r(std::move(e));
    const auto boot = r.run({});
    check(boot.size() == 1 && boot[0].type == "keen::GameSettingsPresetsResource" && boot[0].fields.size() == 3,
          "the preset resource has just the three writable fields");
    for (const auto& f : boot[0].fields)
        check(f.field.id == "game:hard" && f.element == 3 && f.field.field != "presetId", "the Hard identity picks its reordered element, not index 1");
    auto copy = view.data;
    std::vector<stage::BootOutcome> outcomes;
    std::vector<std::string> notes;
    check(boothook::write(boot[0].key, boot[0].type, &copy, boot[0], &outcomes, &notes) == 3, "three values written to the resource copy");
    check(outcomes.size() == 3 && std::all_of(outcomes.begin(), outcomes.end(), [](const auto& o) { return o.ok; }), "all preset writes succeeded");
    auto expected = view.data;
    constexpr size_t hard = 0x128 + 3 * 0x98 + 8;
    put(expected, hard, 2.5f);
    put(expected, hard + 0x2c, uint8_t{2});
    put(expected, hard + 0x78, int64_t{1234500000000});
    check(copy == expected, "only Hard's float, enum and nanoseconds changed; other presets, identities, bounds and neighbours stay byte-identical");
    for (const auto& [field, value] : std::vector<std::pair<std::string, json>>{{"playerHealthFactor", 2.5}, {"tombstoneMode", "NoTombstone"}, {"dayTimeDuration", 1234.5}}) {
        json got;
        std::string why;
        check(model::bytes_member(copy.data(), copy.size(), boot[0].type, "presets[3].settings." + field, &got, &why) && got == value,
              "the written " + field + " round-trips through the reflected reader: " + why);
    }
    r.finish(outcomes);
    const std::string report = json::parse(files.report).dump();
    check(report.find("difficultyPresets.presetId is read-only") != std::string::npos, "the presetId edit is refused with the read-only reason");
}

// ---- dev.32 R3c: a boot patch's component edits are old-path writes of storage.craftingStock (EMBER's copy of the Magic
// chest's crafting stock onto a chest: true; a remove: false), below the registry, named in registry.json ----
void old_component_writes(const std::string& dir) {
    TreeView view = world();
    view.add("keen::ecs::TemplateResource", g(410), {{"name", "Prop_Decoration_T1_Storage_24"}, {"components", json::array({{{"$type", "InventorySetup"}}})}});
    view.add("keen::ecs::TemplateResource", g(411), {{"name", "Prop_Decoration_T1_Storage_24_Magic"},
                                                     {"components", json::array({{{"$type", "InventoryCraftingStock"}, {"canReceiveAreaDeposit", true}},
                                                                                 {{"$type", "InventorySetup"}}})}});
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &sections));
    boothook::OldDoc copy, remove;
    copy.mod = "ember", copy.key = "area-deposit-chest", copy.res = key_of(g(410), "keen::ecs::TemplateResource"), copy.type = "keen::ecs::TemplateResource";
    copy.components = {{'c', "InventoryCraftingStock"}};
    remove.mod = "hardcore", remove.key = "no-linked-storage", remove.res = key_of(g(411), "keen::ecs::TemplateResource"), remove.type = copy.type;
    remove.components = {{'-', "InventoryCraftingStock"}, {'-', "Health"}};
    std::vector<OldWrite> got;
    r.run([&](model::Model& m) { return got = boothook::old_writes({copy, remove}, m); });
    auto find = [&](const std::string& id) -> const OldWrite* {
        for (const OldWrite& w : got)
            if (w.field.registry == "storage" && w.field.id == id && w.field.field == "craftingStock") return &w;
        return nullptr;
    };
    const OldWrite* c = find("game:prop_decoration_t1_storage_24");
    const OldWrite* x = find("game:prop_decoration_t1_storage_24_magic");
    check(c && c->kind == WriterKind::OldPatch && c->who == "ember/area-deposit-chest" && c->op.set && c->op.value == Value::boolean(true),
          "a copy of the crafting stock component is an older write of craftingStock: true");
    check(x && x->who == "hardcore/no-linked-storage" && x->op.set && x->op.value == Value::boolean(false), "a remove of it: false");
    size_t writes = 0;
    for (const OldWrite& w : got) writes += w.field.registry == "storage" && !w.field.field.empty();
    check(writes == 2, "a component no field maps (Health) is no field's write: " + std::to_string(writes));
}

// ---- R3b: the boot back-end gives a "resize" list another length behind the copy (world.noBuildZones), positions in metres ----
namespace r3b {
constexpr double kM = 4294967296.0;  // one metre in the game's 32.32 fixed point
struct Zone { int64_t mn[3], mx[3]; uint8_t marker; };
// the scene's bytes: the 24-byte header, then the zones' data behind it at 32 (16-aligned), as the archive lays them out
std::vector<uint8_t> scene_bytes(const std::vector<Zone>& zs) {
    std::vector<uint8_t> b(32 + zs.size() * 0x38, 0);
    const uint32_t flag = 7, tail = 9, count = static_cast<uint32_t>(zs.size());
    const int32_t rel = zs.empty() ? 0 : 32 - 8;
    std::memcpy(b.data(), &flag, 4), std::memcpy(b.data() + 8, &rel, 4), std::memcpy(b.data() + 12, &count, 4), std::memcpy(b.data() + 16, &tail, 4);
    for (size_t i = 0; i < zs.size(); ++i) {
        uint8_t* at = b.data() + 32 + i * 0x38;
        std::memcpy(at, zs[i].mn, 24), std::memcpy(at + 0x18, zs[i].mx, 24), at[0x30] = zs[i].marker;
    }
    return b;
}
std::vector<Zone> zones_of(const std::vector<uint8_t>& b) {
    int32_t rel = 0;
    uint32_t count = 0;
    std::memcpy(&rel, b.data() + 8, 4), std::memcpy(&count, b.data() + 12, 4);
    std::vector<Zone> out(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* at = b.data() + 8 + rel + i * 0x38;
        std::memcpy(out[i].mn, at, 24), std::memcpy(out[i].mx, at + 0x18, 24), out[i].marker = at[0x30];
    }
    return out;
}
int64_t m(double metres) { return static_cast<int64_t>(metres * kM); }
map::RegistryMap world_map(bool resize) {
    map::RegistryMap reg;
    reg.registry = "world";
    map::Row list;
    list.field = "noBuildZones", list.paths = {"noBuildZones"}, list.conv = "list", list.backend = map::Backend::Boot, list.resize = resize;
    reg.rows["noBuildZones"] = list;
    for (const char* c : {"min", "max"})
        for (const char* a : {"x", "y", "z"}) {
            map::Row r;
            r.field = std::string("noBuildZones[].") + c + "." + a;
            r.paths = {std::string(c[1] == 'i' ? "worldBoxMin." : "worldBoxMax.") + a}, r.conv = "position", r.backend = map::Backend::Boot;
            reg.rows[r.field] = r;
        }
    return reg;
}
// one element value as the schema has it: keys sorted ("max.x" ... "min.z"), metres
Value zone_value(double x0, double y0, double z0, double x1, double y1, double z1) {
    Value v;
    v.kind = Value::Struct;
    v.keys = {"max.x", "max.y", "max.z", "min.x", "min.y", "min.z"};
    v.list = {Value::number(x1), Value::number(y1), Value::number(z1), Value::number(x0), Value::number(y0), Value::number(z0)};
    return v;
}
struct Wrote {
    size_t n = 0;
    std::vector<stage::BootOutcome> out;
    std::vector<std::string> notes;
};
Wrote write(std::vector<uint8_t>* bytes, const map::RegistryMap& reg, ChainRow row) {
    const Schema schema = generated_schema();
    stage::BootResource rb;
    rb.key = key_of("509feadb-4c60-425f-9c7c-deeefd9b6920", "keen::SceneResource");
    rb.type = "keen::SceneResource";
    row.kind = WriterKind::Registry, row.mod = row.who = "anywhere";
    rb.fields.push_back({{"world", "game:world", "noBuildZones"}, &reg, &reg.rows.at("noBuildZones"), *schema.registry("world")->field("noBuildZones"), {row}});
    Wrote w;
    w.n = boothook::write(rb.key, rb.type, bytes, rb, &w.out, &w.notes);
    return w;
}
}  // namespace r3b

void bridge_resize() {
    using namespace r3b;
    kc::rbtest::scene_type();
    const std::vector<Zone> game = {{{m(-364), m(-500), m(6748)}, {m(2636), m(1500), m(10252)}, 3}, {{m(5100), m(828), m(4340)}, {m(5156), m(856), m(4420)}, 4}};
    // clear: EMBER's build anywhere as a registry edit; the header says empty, the bytes around it are the game's
    {
        std::vector<uint8_t> b = scene_bytes(game);
        const map::RegistryMap reg = world_map(true);
        ChainRow clear;
        clear.list = ListOp::Clear;
        const Wrote w = write(&b, reg, clear);
        int32_t rel = -1;
        uint32_t count = 99, flag = 0, tail = 0;
        std::memcpy(&rel, b.data() + 8, 4), std::memcpy(&count, b.data() + 12, 4), std::memcpy(&flag, b.data(), 4), std::memcpy(&tail, b.data() + 16, 4);
        check(w.n > 0 && w.out.size() == 1 && w.out[0].ok && w.out[0].written.kind == Value::List && w.out[0].written.list.empty(),
              "a clear of a resize list is written: " + (w.out.empty() ? std::string("no outcome") : w.out[0].why));
        check(rel == 0 && count == 0 && flag == 7 && tail == 9, "the list's header says empty (no data), the resource's other members are the game's");
    }
    // append: the game's two zones keep their bytes (the marker Kiln has no field for), the new one is zeros plus its corners
    {
        std::vector<uint8_t> b = scene_bytes(game);
        const size_t before = b.size();
        const map::RegistryMap reg = world_map(true);
        ChainRow app;
        app.list = ListOp::Append;
        app.list_values = {zone_value(1, 2, 3, 4.5, 5.25, -6)};
        const Wrote w = write(&b, reg, app);
        const std::vector<Zone> z = zones_of(b);
        int32_t rel = 0;
        std::memcpy(&rel, b.data() + 8, 4);
        check(w.out.size() == 1 && w.out[0].ok && z.size() == 3, "an append makes three zones: " + (w.out.empty() ? std::string() : w.out[0].why));
        check(z.size() == 3 && z[0].marker == 3 && z[1].marker == 4 && z[0].mn[0] == m(-364) && z[1].mx[2] == m(4420), "the game's zones keep their bytes, the marker too");
        check(z.size() == 3 && z[2].marker == 0 && z[2].mn[0] == m(1) && z[2].mn[2] == m(3) && z[2].mx[0] == m(4.5) && z[2].mx[1] == m(5.25) && z[2].mx[2] == m(-6),
              "the new zone: its corners in 32.32 fixed point, the member Kiln has no field for zero");
        check(static_cast<size_t>(8 + rel) >= before && (8 + rel) % 16 == 0 && b.size() >= before + 3 * 0x38, "the new list lies behind the copy's bytes, 16-aligned");
        check(!w.notes.empty() && w.notes[0].find("3 element(s) in a list of another length") != std::string::npos, "kiln.log's line says so: " + (w.notes.empty() ? "" : w.notes[0]));
    }
    // remove the first: the second keeps its bytes (marker 4)
    {
        std::vector<uint8_t> b = scene_bytes(game);
        const map::RegistryMap reg = world_map(true);
        ChainRow rm;
        rm.list = ListOp::Remove;
        rm.list_values = {zone_value(-364, -500, 6748, 2636, 1500, 10252)};
        const Wrote w = write(&b, reg, rm);
        const std::vector<Zone> z = zones_of(b);
        check(w.out.size() == 1 && w.out[0].ok && z.size() == 1 && z[0].marker == 4 && z[0].mn[0] == m(5100),
              "a remove leaves the other zone, its bytes as they were: " + (w.out.empty() ? std::string() : w.out[0].why));
    }
    // a corner in place (same length): one fixed-point value written, nothing moved
    {
        std::vector<uint8_t> b = scene_bytes(game);
        const size_t before = b.size();
        const map::RegistryMap reg = world_map(true);
        ChainRow set;
        set.op.set = true;
        set.op.value = Value::of_list({zone_value(-364, -500, 6748, 2636, 1500, 10252.5), zone_value(5100, 828, 4340, 5156, 856, 4420)});
        const Wrote w = write(&b, reg, set);
        const std::vector<Zone> z = zones_of(b);
        check(w.out.size() == 1 && w.out[0].ok && b.size() == before && z.size() == 2 && z[0].mx[2] == static_cast<int64_t>(10252.5 * kM) && z[0].marker == 3,
              "a corner edited in place: 10252.5 m as 32.32 fixed point, the list where it was: " + (w.out.empty() ? std::string() : w.out[0].why));
    }
    // a list row without "resize" keeps the in-place rule (additive: the shipped registries' lists behave as before)
    {
        std::vector<uint8_t> b = scene_bytes(game);
        const std::vector<uint8_t> was = b;
        const map::RegistryMap reg = world_map(false);
        ChainRow clear;
        clear.list = ListOp::Clear;
        const Wrote w = write(&b, reg, clear);
        check(w.n == 0 && w.out.size() == 1 && !w.out[0].ok && w.out[0].why.find("its length (2) cannot change") != std::string::npos && b == was,
              "without resize a length change is refused, nothing written: " + (w.out.empty() ? std::string() : w.out[0].why));
    }    // elements that hold data of their own (a list in each) cannot move: refused, nothing written
    {
        std::vector<uint8_t> b(32 + 8, 0);
        const int32_t rel = 24, count = 1;
        std::memcpy(b.data(), &rel, 4), std::memcpy(b.data() + 4, &count, 4);
        const std::vector<uint8_t> was = b;
        map::RegistryMap reg = world_map(true);
        reg.rows["noBuildZones"].paths = {"lists"};
        const Schema schema = generated_schema();
        stage::BootResource rb;
        rb.key = key_of("509feadb-4c60-425f-9c7c-deeefd9b6920", "test::Nested");
        rb.type = "test::Nested";
        ChainRow clear;
        clear.kind = WriterKind::Registry, clear.mod = clear.who = "anywhere", clear.list = ListOp::Clear;
        rb.fields.push_back({{"world", "game:world", "noBuildZones"}, &reg, &reg.rows.at("noBuildZones"), *schema.registry("world")->field("noBuildZones"), {clear}});
        std::vector<stage::BootOutcome> out;
        std::vector<std::string> notes;
        const size_t n = boothook::write(rb.key, rb.type, &b, rb, &out, &notes);
        check(n == 0 && out.size() == 1 && !out[0].ok && out[0].why.find("hold data of their own") != std::string::npos && b == was,
              "a list whose elements hold lists is not moved: refused, with why: " + (out.empty() ? std::string() : out[0].why));
    }
}

// ---- registry-rollback: the plan keeps its edits and values, the last good plan is "previous", a rollback starts on it ----
std::string g_stacks = R"({"registry": {"alter": [
    {"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 4}},
    {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";
std::vector<stage::Env::DataFile> stacks(const Schema& schema) { return stage::read_sections("bigmod", "2.0.0", {{"content/b.json", g_stacks}}, schema); }
const char* kGood = R"({"registry": {"alter": [
    {"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 4}},
    {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";
const char* kChanged = R"({"registry": {"alter": [
    {"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 8}},
    {"registry": "items", "select": {"id": "game:material_t1_wood_logs"}, "field": "maxStack", "op": 30},
    {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";

struct PlanStart {
    json report;
    std::vector<std::string> log;
    std::string rollback;  // the live handoff's rolled-back plan
    std::function<void(const Result&, bool)> world;
    Result result;
    bool callback_ran = false;
};
// One start over files; set_order with the given versions; a world load reported with (or without) a refusal.
// The stack guard (stage::Env::stack_guard): available unless a test says not, counting its calls.
bool g_guard_available = true;
int g_guard_calls = 0;
int g_level_calls = 0;
bool g_level_available = true;
PlanStart plan_start(const std::string& dir, Files* files, TreeView* view, const std::string& order = R"([{"mod":"bigmod","version":"2.0.0"}])",
                     bool world_refusal = false, bool with_callback = false) {
    PlanStart out;
    stage::Env env = env_of(view, files, dir, &stacks);
    env.stack_guard = [](std::string* why) {
        ++g_guard_calls;
        if (!g_guard_available) *why = "not on this build";
        return g_guard_available;
    };
    env.level_guard = [](std::string* why) {
        ++g_level_calls;
        if (!g_level_available) *why = "level protection unavailable on this build";
        return g_level_available;
    };
    stage::Runner r(std::move(env));
    if (!order.empty()) check(r.set_order(order) == KILN_OK, "set_order");
    uint64_t h = 0;
    if (with_callback)
        r.subscribe_stage(5, "codemod", [&](Stage, const View&) { out.callback_ran = true; return true; }, &h);
    const Result* live_result = nullptr;
    r.set_live([&](const stage::LiveHandoff& hd) { out.world = hd.report, live_result = hd.result, out.rollback = hd.rollback; });
    files->log.clear();
    const auto boot = r.run({});
    std::vector<stage::BootOutcome> outcomes;
    for (const auto& b : boot)
        for (const auto& f : b.fields) outcomes.push_back({f.field, true, f.rows.empty() ? Value::integer(60) : f.rows.back().after, ""});  // as composed
    r.finish(outcomes);
    out.report = json::parse(files->report);
    if (out.world && live_result) {
        Result world = *live_result;
        if (world_refusal) world.refused.push_back({"bigmod", "content/b.json", Stage::Alter, 9, "a live refusal in this world", ""});
        out.world(world, true);
        out.result = world;
    }
    out.log = files->log;
    return out;
}
std::string plan_hash(PlanStart s) { return s.report["plan"].is_object() && s.report["plan"]["hash"].is_string() ? s.report["plan"]["hash"].get<std::string>() : ""; }
json field_row(json rep, const std::string& id, const std::string& field) {
    for (const auto& f : rep["fields"])
        if (f.value("id", "") == id && f.value("field", "") == field) return f;
    return json::object();  // result: null
}
bool logged(const std::vector<std::string>& log, const std::string& what) {
    for (const std::string& l : log)
        if (l.find(what) != std::string::npos) return true;
    return false;
}

void plans_link_the_last_good_plan(const std::string& dir) {
    Files files;
    TreeView v1 = world();
    g_stacks = kGood;
    PlanStart a = plan_start(dir, &files, &v1);
    const std::string ha = plan_hash(a);
    check(!ha.empty() && files.data.count("plans/" + ha + ".json"), "the first start writes its plan");
    json pa = json::parse(files.data["plans/" + ha + ".json"]);
    check(pa["format"] == 2 && pa["inputs"].is_array() && pa["inputs"].size() == 1 && pa["inputs"][0]["mod"] == "bigmod" &&
              pa["inputs"][0]["version"] == "2.0.0" && pa["inputs"][0]["batches"].size() == 1 && pa["inputs"][0]["batches"][0]["ir"] == 1,
          "the plan keeps the lowered edits of each mod (format 2): " + pa.dump().substr(0, 400));
    check(pa["values"]["items[game:plank].maxStack"] == 80 && pa["values"]["balance[game:balance].levelCap"] == 60,
          "the plan keeps the resolved values, restart fields as written: " + pa["values"].dump());
    check(a.report["plan"]["previous"].is_null(), "no earlier good plan: previous is null");
    check(files.data.count("plans/index.json") && json::parse(files.data["plans/index.json"]).value("good", json::object()).value("plan", "") == ha,
          "a world started on it without refusals: it is the last good plan");
    // the same mods again: the same plan; previous stays empty (there is no other good plan)
    TreeView v2 = world();
    PlanStart a2 = plan_start(dir, &files, &v2);
    check(plan_hash(a2) == ha && a2.report["plan"]["previous"].is_null(), "the same edits give the same plan, and it is not its own previous");
    // changed settings: a new plan, linked to the last good one
    g_stacks = kChanged;
    TreeView v3 = world();
    PlanStart b = plan_start(dir, &files, &v3);
    const std::string hb = plan_hash(b);
    check(!hb.empty() && hb != ha && b.report["plan"]["previous"] == ha, "a changed plan names the last good plan as previous: " + b.report["plan"].dump());
    json idx = json::parse(files.data["plans/index.json"]);
    check(idx["good"]["plan"] == hb && idx["good"]["previous"] == ha && idx["world"]["plan"] == hb, "index: the new good plan and the one before it: " + idx.dump());
    // the same changed plan again: previous is still the one before it
    TreeView v4 = world();
    PlanStart b2 = plan_start(dir, &files, &v4);
    check(plan_hash(b2) == hb && b2.report["plan"]["previous"] == ha, "restarting on the good plan keeps the earlier one as previous");
    // a world with a refusal is not good: previous does not move to it
    g_stacks = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": 21}]}})";
    TreeView v5 = world();
    PlanStart c = plan_start(dir, &files, &v5, R"([{"mod":"bigmod","version":"2.0.0"}])", true);
    json idx2 = json::parse(files.data["plans/index.json"]);
    check(c.report["plan"]["previous"] == hb && idx2["good"]["plan"] == hb && idx2["world"]["plan"] == plan_hash(c),
          "a world with a refusal is not a good plan (the last good one stays): " + idx2.dump());
    // a refused edit at the stage also keeps the plan from being good (fuel.burnTime: no game code reads it on this build, so it stays unproven)
    g_stacks = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "fuel.burnTime", "op": 0.5}]}})";
    TreeView v6 = world();
    plan_start(dir, &files, &v6);
    check(json::parse(files.data["plans/index.json"]).value("good", json::object()).value("plan", "") == hb, "a start with a refused edit is not a good plan");
}

void rollback_starts_on_the_previous_plan(const std::string& dir) {
    Files files;
    g_stacks = kGood;
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = kChanged;
    TreeView v2 = world();
    PlanStart b = plan_start(dir, &files, &v2);
    const std::string hb = plan_hash(b);
    check(field_row(b.report, "game:plank", "maxStack")["result"] == 160, "the changed plan: plank 20 x8 = 160");
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}, {"from", hb}, {"requested", "2026-11-25T20:00:00Z"}, {"by", "test"}}.dump();
    TreeView v3 = world();
    PlanStart r = plan_start(dir, &files, &v3, R"([{"mod":"bigmod","version":"2.0.0"},{"mod":"codemod","version":"1.0.0"}])", false, true);
    check(r.report["rollback"].is_object() && r.report["rollback"]["state"] == "applied" && r.report["rollback"]["plan"] == ha,
          "registry.json: the rollback to the previous plan is applied: " + r.report["rollback"].dump());
    check(field_row(r.report, "game:plank", "maxStack")["result"] == 80, "the start runs on the previous plan's values: plank 80");
    check(field_row(r.report, "game:material_t1_wood_logs", "maxStack")["result"].is_null(), "wood logs: the changed plan's edit is not applied");
    check(plan_hash(r) == ha && !files.data.count("plans/" + std::string(64, '0') + ".json"), "registry.json names the plan it started on");
    json back = r.report["rollback"]["changedBack"];
    bool plank = false, logs = false, cap = false;
    for (const auto& row : back) {
        plank = plank || (row["field"] == "items[game:plank].maxStack" && row["from"] == 160 && row["to"] == 80);
        logs = logs || (row["field"] == "items[game:material_t1_wood_logs].maxStack" && row["from"] == 30 && row["to"] == 10);
        cap = cap || row["field"] == "balance[game:balance].levelCap";
    }
    check(plank && logs && !cap, "it says exactly what changed back (plank 160 -> 80, logs 30 -> 10; levelCap was 60 in both): " + back.dump());
    check(logged(r.log, "rolled back to plan " + ha.substr(0, 12)) && logged(r.log, "items[game:plank].maxStack 160 -> 80"), "and says so in kiln.log");
    bool guarded = false;
    for (const auto& n : r.report["saves"]) guarded = guarded || (n["field"] == "items[game:plank].maxStack" && n["decision"] == "guard");
    check(guarded, "rolling the largest stack back down (160 -> 80) keeps the stacks the save holds whole: the stack guard is on: " + r.report["saves"].dump());
    check(!r.callback_ran, "no mod's stage callback runs on a rolled-back start (the plan holds the edits)");
    check(r.rollback == ha, "the live back-end is told the start runs on a rolled-back plan");
    bool left = false;
    for (const auto& m : r.report["rollback"]["leftOut"]) left = left || m == "codemod";
    check(left, "a mod with registry code that the plan does not hold is named as left out: " + r.report["rollback"].dump());
    check(files.data.count("rollback.json"), "the request stays until it is cleared: the next start runs on the same plan");
    TreeView v4 = world();
    PlanStart r2 = plan_start(dir, &files, &v4);
    check(r2.report["rollback"]["state"] == "applied" && field_row(r2.report, "game:plank", "maxStack")["result"] == 80, "the next start is rolled back too");
    files.data.erase("rollback.json");
    TreeView v5 = world();
    PlanStart n = plan_start(dir, &files, &v5);
    check(n.report["rollback"].is_null() && field_row(n.report, "game:plank", "maxStack")["result"] == 160 && plan_hash(n) == hb,
          "cleared: the mods' current edits again");
}

// review-registry-loot (rollback plans were untested for the loot registries): a plan keeps lootRules and randomLoot edits and
// their values like any live field, and a rollback starts on them, saying what changes back
void rollback_carries_the_loot_registries(const std::string& dir) {
    Files files;
    g_stacks = R"({"registry": {"alter": [
        {"registry": "lootRules", "select": {"id": "game:loot"}, "field": "rarityWeights.legendary", "op": {"mul": 4}},
        {"registry": "randomLoot", "select": {"id": "game:labels_80943338"}, "field": "rarity.epic.weight", "op": 50},
        {"registry": "randomLoot", "select": {"id": "game:world_00000258_38db0fdc"}, "field": "level.mode", "op": "set"},
        {"registry": "randomLoot", "select": {"id": "game:world_00000258_38db0fdc"}, "field": "level.value", "op": 30}]}})";
    TreeView v1 = world();
    PlanStart a = plan_start(dir, &files, &v1);
    const std::string ha = plan_hash(a);
    json pa = json::parse(files.data["plans/" + ha + ".json"]);
    check(pa["values"]["lootRules[game:loot].rarityWeights.legendary"] == 8 && pa["values"]["randomLoot[game:labels_80943338].rarity.epic.weight"] == 50 &&
              pa["values"]["randomLoot[game:world_00000258_38db0fdc].level.mode"] == "set" && pa["values"]["randomLoot[game:world_00000258_38db0fdc].level.value"] == 30,
          "the plan keeps the loot registries' resolved values: " + pa["values"].dump());
    g_stacks = R"({"registry": {"alter": [
        {"registry": "lootRules", "select": {"id": "game:loot"}, "field": "rarityWeights.legendary", "op": {"mul": 10}},
        {"registry": "randomLoot", "select": {"id": "game:world_00000258_38db0fdc"}, "field": "level.value", "op": 45}]}})";
    TreeView v2 = world();
    PlanStart b = plan_start(dir, &files, &v2);
    const std::string hb = plan_hash(b);
    check(!hb.empty() && hb != ha && b.report["plan"]["previous"] == ha, "a changed plan: " + b.report["plan"].dump());
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}, {"from", hb}}.dump();
    TreeView v3 = world();
    PlanStart r = plan_start(dir, &files, &v3);
    check(r.report["rollback"]["state"] == "applied", "the rollback applies: " + r.report["rollback"].dump());
    std::map<std::string, std::pair<json, json>> back;
    for (const auto& row : r.report["rollback"]["changedBack"]) back[row["field"]] = {row["from"], row["to"]};
    check(back.count("lootRules[game:loot].rarityWeights.legendary") && back["lootRules[game:loot].rarityWeights.legendary"].first == 20 &&
              back["lootRules[game:loot].rarityWeights.legendary"].second == 8,
          "changed back: the world-wide legendary weight 20 -> 8: " + r.report["rollback"]["changedBack"].dump());
    check(back.count("randomLoot[game:world_00000258_38db0fdc].level.value") && back["randomLoot[game:world_00000258_38db0fdc].level.value"].first == 45 &&
              back["randomLoot[game:world_00000258_38db0fdc].level.value"].second == 30 && back.count("randomLoot[game:labels_80943338].rarity.epic.weight") &&
              back.count("randomLoot[game:world_00000258_38db0fdc].level.mode"),
          "and the tables' fields the plans differ in: " + r.report["rollback"]["changedBack"].dump());
    check(field_row(r.report, "game:world_00000258_38db0fdc", "level.value")["result"] == 30, "the start runs on the plan's values");
    files.data.erase("rollback.json");
}

void rollback_refused_whole(const std::string& dir) {
    Files files;
    g_stacks = kGood;
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = kChanged;
    TreeView v2 = world();
    const std::string hb = plan_hash(plan_start(dir, &files, &v2));
    auto ask = [&](const std::string& plan) { files.data["rollback.json"] = json{{"format", 1}, {"plan", plan}, {"from", hb}}.dump(); };
    auto refused = [&](PlanStart s, const std::string& why) {
        check(s.report["rollback"].is_object() && s.report["rollback"]["state"] == "refused" &&
                  s.report["rollback"]["reason"].get<std::string>().find(why) != std::string::npos,
              "the rollback is refused (" + why + "): " + s.report["rollback"].dump());
        check(field_row(s.report, "game:plank", "maxStack")["result"] == 160 && field_row(s.report, "game:material_t1_wood_logs", "maxStack")["result"] == 30,
              "and the start runs on the mods' current edits, nothing of the plan half-applied");
        check(logged(s.log, "rollback") && s.rollback.empty(), "said in kiln.log; the live back-end is not rolled back");
    };
    ask(ha);
    TreeView v3 = world();
    refused(plan_start(dir, &files, &v3, R"([{"mod":"bigmod","version":"2.1.0"}])"), "bigmod changed (2.0.0, now 2.1.0)");
    TreeView v4 = world();
    PlanStart gone = plan_start(dir, &files, &v4, R"([{"mod":"othermod","version":"1.0.0"}])");
    check(gone.report["rollback"]["state"] == "refused" && gone.report["rollback"]["reason"].get<std::string>().find("bigmod is gone") != std::string::npos &&
              field_row(gone.report, "game:plank", "maxStack")["result"].is_null() && gone.rollback.empty(),
          "a plan whose mod is gone is refused, nothing of it applied (Kiln.Host did not load bigmod, so neither do its current edits): " +
              gone.report["rollback"].dump());
    ask(std::string(64, 'a'));
    TreeView v5 = world();
    refused(plan_start(dir, &files, &v5), "not in kiln/data/content/registry/plans");
    ask(ha);
    const std::string keep = files.data["plans/" + ha + ".json"];
    json edited = json::parse(keep);
    edited["values"]["items[game:plank].maxStack"] = 9999;
    files.data["plans/" + ha + ".json"] = edited.dump();
    TreeView v6 = world();
    refused(plan_start(dir, &files, &v6), "does not match its name");
    files.data["plans/" + ha + ".json"] = keep;
    files.data["rollback.json"] = "{not json";
    TreeView v7 = world();
    refused(plan_start(dir, &files, &v7), "cannot be read");
    // review: members of another type than Kiln writes (a hand edit) refuse the rollback, never throw into the boot
    files.data["rollback.json"] = json{{"format", "1"}, {"plan", ha}}.dump();
    TreeView v7b = world();
    refused(plan_start(dir, &files, &v7b), "cannot be read");
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}, {"requested", 5}}.dump();
    TreeView v7c = world();
    refused(plan_start(dir, &files, &v7c), "cannot be read");
    files.data["plans/" + ha + ".json"] = json{{"format", "2"}, {"inputs", json::array()}}.dump();
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}}.dump();
    TreeView v7d = world();
    refused(plan_start(dir, &files, &v7d), "cannot be read");
    files.data["plans/" + ha + ".json"] = keep;
    files.data["rollback.json"] = "{not json";  // as before these cases: the next start (plan C below) is no rollback
    // a plan edit that no longer applies on this base (the entry is gone): refused whole, never half-applied
    g_stacks = R"({"registry": {"alter": [
        {"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": 70},
        {"registry": "items", "select": {"id": "game:material_t1_wood_logs"}, "field": "maxStack", "op": 40}]}})";
    TreeView v8 = world();
    const std::string hc = plan_hash(plan_start(dir, &files, &v8));
    g_stacks = kChanged;
    ask(hc);
    TreeView v9 = world();
    v9.types["keen::ItemInfo"].erase(v9.types["keen::ItemInfo"].begin());  // the game build without wood logs
    PlanStart s9 = plan_start(dir, &files, &v9);
    check(s9.report["rollback"]["state"] == "refused" && s9.report["rollback"]["reason"].get<std::string>().find("material_t1_wood_logs") != std::string::npos &&
              field_row(s9.report, "game:plank", "maxStack")["result"] == 160,
          "a plan whose edit is refused on this base is refused whole: plank keeps the current 160, not the plan's 70: " + s9.report["rollback"].dump());
    // the plan rolled back to lowers a max stack and the stack guard is not available here: refused whole
    ask(ha);
    g_guard_available = false;
    TreeView v11 = world();
    refused(plan_start(dir, &files, &v11), "stack guard is not available here");
    g_guard_available = true;
    // a format-1 plan (an older Kiln's) holds no edits to start on
    json old = json::parse(keep);
    old["format"] = 1;
    old.erase("inputs");
    old.erase("previous");
    const std::string ho = kiln::boot_gd::hex_of(kiln::boot_gd::sha256(old.dump()));
    files.data["plans/" + ho + ".json"] = old.dump();
    ask(ho);
    TreeView v10 = world();
    refused(plan_start(dir, &files, &v10), "older Kiln");
}
// ---- registry-rollback, package K: field edits that change what existing saves hold (registry/saves.h) ----
void save_checks_of_restart_fields(const std::string& dir) {
    Files files;
    g_stacks = R"({"registry": {"alter": [
        {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 40},
        {"registry": "balance", "select": {"id": "game:balance"}, "field": "durability.start", "op": 50},
        {"registry": "balance", "select": {"id": "game:balance"}, "field": "buildzoneSizesPerAltarLevel",
         "list": {"replace": [{"x": 40, "y": 40, "z": 40}, {"x": 60, "y": 60, "z": 60}]}}]}})";
    TreeView v = world();
    stage::Runner r(env_of(&v, &files, dir, &stacks));
    const auto boot = r.run({});
    bool cap = false, dur = false, zones = false;
    for (const auto& b : boot)
        for (const auto& f : b.fields) {
            cap = cap || f.field.field == "levelCap";
            dur = dur || f.field.field == "durability.start";
            zones = zones || f.field.field == "buildzoneSizesPerAltarLevel";
        }
    check(cap && dur && !zones, "the boot back-end writes levelCap and durability.start, never the refused shorter build-zone list");
    std::vector<stage::BootOutcome> outcomes;
    for (const auto& b : boot)
        for (const auto& f : b.fields) outcomes.push_back({f.field, true, f.field.field == "levelCap" ? Value::integer(40) : Value::number(50), ""});
    r.finish(outcomes);
    json rep = json::parse(files.report);
    bool refused_zones = false;
    for (const auto& x : rep["refused"])
        refused_zones = refused_zones || (x.value("field", "") == "buildzoneSizesPerAltarLevel" &&
                                          x.value("reason", "").find("shortens the build-zone sizes to 2 altar level(s) from 3") != std::string::npos);
    check(refused_zones, "a shorter build-zone list is refused, with why: " + rep["refused"].dump().substr(0, 600));
    std::map<std::string, std::string> notes;
    for (const auto& n : rep["saves"]) notes[n["field"].get<std::string>()] = n["class"].get<std::string>() + "/" + n["decision"].get<std::string>();
    check(notes["balance[game:balance].levelCap"] == "progressionCap/warn" && notes["balance[game:balance].durability.start"] == "durability/report" && notes.size() == 2,
          "registry.json saves: levelCap lowered warns, durability reports: " + rep["saves"].dump());
    check(logged(files.log, "1 registry: saves: balance[game:balance].levelCap lowers the level cap 50 -> 40") &&
              logged(files.log, "0 registry: saves: balance[game:balance].durability.start"),
          "kiln.log: the warning and the line");
}

void stack_guard_against_the_last_world(const std::string& dir) {
    Files files;
    g_guard_calls = 0;
    g_stacks = kGood;  // plank 20 x4 = 80; a world runs on it
    TreeView v1 = world();
    plan_start(dir, &files, &v1);
    check(g_guard_calls == 0, "raising needs no guard at the stage");
    g_stacks = R"({"registry": {"alter": [{"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";
    TreeView v2 = world();
    PlanStart s = plan_start(dir, &files, &v2);  // the mod's stack edit is gone: plank is the game's 20 again
    std::string row;
    for (const auto& n : s.report["saves"])
        if (n["field"] == "items[game:plank].maxStack") row = n["decision"].get<std::string>() + ": " + n["text"].get<std::string>();
    check(g_guard_calls > 0 && row.rfind("guard: a world already started with the largest stack 80, this start gives 20:", 0) == 0,
          "a start that gives an item a lower max stack than a world already started with turns the stack guard on: " + row);
    check(json::parse(files.data["plans/index.json"])["stacks"]["items[game:plank].maxStack"] == 80,
          "plans/index.json keeps the highest max stack a world started with (never lowered by the later world on 20)");
    g_guard_available = false;
    TreeView v3 = world();
    s = plan_start(dir, &files, &v3);
    row.clear();
    for (const auto& n : s.report["saves"])
        if (n["field"] == "items[game:plank].maxStack") row = n["decision"].get<std::string>() + ": " + n["text"].get<std::string>();
    g_guard_available = true;
    check(row.rfind("warn: ", 0) == 0 && row.find("not available here") != std::string::npos && logged(s.log, "1 registry: saves: items[game:plank].maxStack"),
          "two starts later, and without the guard, still a warning (that save can still hold 80-stacks; nothing can be refused for an edit that is gone): " + row);
}

// review of registry-rollback: the high-water mark (plans/index.json "stacks"). A later world on a lower max stack never
// lowers it, and a start with no registry content at all after a raise still asks the stack guard (the base is read for
// that alone).
void stack_high_water_mark(const std::string& dir) {
    Files files;
    auto plank = [](int v) {
        return R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": )" + std::to_string(v) + "}]}}";
    };
    g_stacks = plank(80);
    TreeView v1 = world();
    plan_start(dir, &files, &v1);
    g_stacks = plank(40);
    TreeView v2 = world();
    plan_start(dir, &files, &v2);
    check(json::parse(files.data["plans/index.json"])["stacks"]["items[game:plank].maxStack"] == 80,
          "a later world on 40 does not lower the mark (80): " + json::parse(files.data["plans/index.json"]).dump());
    g_stacks = plank(50);
    g_guard_calls = 0;
    TreeView v3 = world();
    PlanStart s = plan_start(dir, &files, &v3);
    std::string row;
    for (const auto& n : s.report.value("saves", json::array()))
        if (n["field"] == "items[game:plank].maxStack") row = n["decision"].get<std::string>() + ": " + n["text"].get<std::string>();
    check(g_guard_calls > 0 && row.rfind("guard: a world already started with the largest stack 80, this start gives 50:", 0) == 0,
          "50 is below the 80 a world started with (not the last world's 40): the guard is asked: " + row);
    // no registry content at all: the base is still read for the mark, and the guard asked
    TreeView v4 = world();
    stage::Env env = env_of(&v4, &files, dir, &no_sections);
    g_guard_calls = 0;
    env.stack_guard = [](std::string*) { ++g_guard_calls; return true; };
    stage::Runner r(std::move(env));
    r.run({});
    r.finish({});
    const json rep = json::parse(files.report);
    bool noted = false;
    for (const auto& n : rep.value("saves", json::array())) noted = noted || (n["field"] == "items[game:plank].maxStack" && n["decision"] == "guard");
    check(g_guard_calls > 0 && noted, "a start without registry content after a raise asks the guard: " + rep.value("saves", json::array()).dump());
}

// ---- review of registry-rollback ----
const char* rb_row(const json& rep) { return rep["rollback"].is_object() && rep["rollback"]["state"].is_string() ? "" : "no rollback row"; }
std::string reason_of(const PlanStart& s) {
    return s.report["rollback"].is_object() && s.report["rollback"]["reason"].is_string() ? s.report["rollback"]["reason"].get<std::string>() : std::string();
}

// changedBack lists a value that only the plan rolled back to edits (the plan rolled away from left it at the game's value)
void rollback_changed_back_names_every_value(const std::string& dir) {
    Files files;
    g_stacks = kGood;  // plank x4 = 80, levelCap 60
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 8}}]}})";
    TreeView v2 = world();
    const std::string hb = plan_hash(plan_start(dir, &files, &v2));
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}, {"from", hb}}.dump();
    TreeView v3 = world();
    PlanStart r = plan_start(dir, &files, &v3);
    check(r.report["rollback"].is_object() && r.report["rollback"]["state"] == "applied", std::string(rb_row(r.report)) + r.report["rollback"].dump());
    bool plank = false, cap = false;
    for (const auto& row : r.report["rollback"]["changedBack"]) {
        plank = plank || (row["field"] == "items[game:plank].maxStack" && row["from"] == 160 && row["to"] == 80);
        cap = cap || (row["field"] == "balance[game:balance].levelCap" && row["from"] == 50 && row["to"] == 60);
    }
    check(plank && cap && r.report["rollback"]["changedBackTotal"] == 2,
          "changedBack: plank 160 -> 80 and levelCap 50 (the game's, plan B has no edit of it) -> 60: " + r.report["rollback"].dump());
    check(logged(r.log, "registry: rollback: balance[game:balance].levelCap 50 -> 60"), "and kiln.log names it");
}

// A rollback is judged against the values of the plan it rolls away from (a world ran on them, so its saves can hold them):
// a narrower level range or a shorter build-zone list than that plan's refuses the plan whole; a wider one is applied.
void rollback_judged_against_the_plan_rolled_away_from(const std::string& dir) {
    Files files;
    auto levels = [](int max) {
        return R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "levels.max", "op": )" + std::to_string(max) + "}]}}";
    };
    g_stacks = levels(10);
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = levels(20);
    TreeView v2 = world();
    const std::string hb = plan_hash(plan_start(dir, &files, &v2));
    check(!ha.empty() && !hb.empty() && ha != hb, "two plans");
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}, {"from", hb}}.dump();
    TreeView v3 = world();
    g_level_available = false;
    PlanStart s = plan_start(dir, &files, &v3);
    g_level_available = true;
    check(s.report["rollback"].is_object() && s.report["rollback"]["state"] == "refused" &&
              reason_of(s).find("level protection unavailable") != std::string::npos &&
              reason_of(s).find("stack") == std::string::npos,
          "rolling levels.max back from 20 to 10 without level protection: refused whole with the level reason: " + s.report["rollback"].dump());
    check(field_row(s.report, "game:plank", "levels.max")["result"] == 20 && s.rollback.empty(), "the mods' current edits run (20), not the plan's 10");
    // the other way round widens the range: applied
    g_stacks = levels(10);
    files.data["rollback.json"] = json{{"format", 1}, {"plan", hb}, {"from", ha}}.dump();
    TreeView v4 = world();
    PlanStart w = plan_start(dir, &files, &v4);
    check(w.report["rollback"]["state"] == "applied" && field_row(w.report, "game:plank", "levels.max")["result"] == 20,
          "rolling back to a wider range (10 -> 20) is applied: " + w.report["rollback"].dump());
    // without "from": judged against the plan the last world ran on (plans/index.json "world")
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}}.dump();
    TreeView v5 = world();
    PlanStart nf = plan_start(dir, &files, &v5);
    check(nf.report["rollback"]["state"] == "applied" && field_row(nf.report, "game:plank", "levels.max")["result"] == 10 && g_level_calls > 0,
          "no from: the last world's plan (B, 20) is the reference: " + nf.report["rollback"].dump());
    // the build-zone list: plan D gives a fourth altar level, plan C none (the game's three)
    files.data.erase("rollback.json");
    g_stacks = R"({"registry": {"alter": [{"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";
    TreeView v6 = world();
    const std::string hc = plan_hash(plan_start(dir, &files, &v6));
    g_stacks = R"({"registry": {"alter": [{"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60},
        {"registry": "balance", "select": {"id": "game:balance"}, "field": "buildzoneSizesPerAltarLevel", "list": {"append": [{"x": 99, "y": 99, "z": 99}]}}]}})";
    TreeView v7 = world();
    PlanStart d = plan_start(dir, &files, &v7);
    const std::string hd = plan_hash(d);
    check(d.report["refused"].empty() && hd != hc, "plan D (four build-zone sizes) starts cleanly: " + d.report["refused"].dump().substr(0, 400));
    files.data["rollback.json"] = json{{"format", 1}, {"plan", hc}, {"from", hd}}.dump();
    TreeView v8 = world();
    PlanStart z = plan_start(dir, &files, &v8);
    check(z.report["rollback"]["state"] == "refused" && reason_of(z).find("shortens the build-zone sizes to 3 altar level(s) from 4") != std::string::npos,
          "rolling back to three build-zone sizes would leave a saved level-4 altar without one: refused whole: " + z.report["rollback"].dump());
    // a warning class against that plan is reported (levelCap 70 -> 60; the game's 50 alone would say nothing)
    files.data.erase("rollback.json");
    auto cap = [](int c) {
        return R"({"registry": {"alter": [{"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": )" + std::to_string(c) + "}]}}";
    };
    g_stacks = cap(60);
    TreeView v9 = world();
    const std::string hf = plan_hash(plan_start(dir, &files, &v9));
    g_stacks = cap(70);
    TreeView v10 = world();
    const std::string he = plan_hash(plan_start(dir, &files, &v10));
    files.data["rollback.json"] = json{{"format", 1}, {"plan", hf}, {"from", he}}.dump();
    TreeView v11 = world();
    PlanStart c = plan_start(dir, &files, &v11);
    std::string note;
    for (const auto& n : c.report.value("saves", json::array()))
        if (n["field"] == "balance[game:balance].levelCap") note = n["class"].get<std::string>() + "/" + n["decision"].get<std::string>() + ": " + n["text"].get<std::string>();
    check(c.report["rollback"]["state"] == "applied" && note.rfind("progressionCap/warn: lowers the level cap 70 -> 60", 0) == 0 && note.find("against plan " + he.substr(0, 12)) != std::string::npos,
          "registry.json saves: the rollback lowers the level cap against the plan it rolls away from: " + note);
}

// A start (not a rollback) whose level range is narrower than the last world's: applied with a warning (refusing it would
// leave the game's range, narrower still)
void a_start_below_the_last_worlds_range_warns(const std::string& dir) {
    Files files;
    auto levels = [](int max) {
        return R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "levels.max", "op": )" + std::to_string(max) + "}]}}";
    };
    g_stacks = levels(20);
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    {  // review-lg: an upgrade from an index written before level history existed, with the raising mod removed.
        Files legacy = files;
        json idx = json::parse(legacy.data["plans/index.json"]);
        idx.erase("levels");
        legacy.data["plans/index.json"] = idx.dump();
        TreeView view = world();
        stage::Env e = env_of(&view, &legacy, dir, &no_sections);
        g_guard_calls = g_level_calls = 0;
        e.stack_guard = [](std::string*) { ++g_guard_calls; return true; };
        e.level_guard = [](std::string*) { ++g_level_calls; return true; };
        stage::Runner migrated(std::move(e));
        std::function<void(const Result&, bool)> report_world;
        const Result* live_result = nullptr;
        migrated.set_live([&](const stage::LiveHandoff& h) { report_world = h.report; live_result = h.result; });
        migrated.run({}); migrated.finish({});
        if (report_world && live_result) report_world(*live_result, true);
        check(g_level_calls > 0 && g_guard_calls == 0,
              "a legacy index without levels protects the last world's raised level after mod removal");
        check(json::parse(legacy.data["plans/index.json"])["levels"]["items[game:plank].levels.max"] == 20,
              "the last world's level maximum seeds persistent history when upgrading a legacy index");
    }
    g_stacks = levels(15);
    TreeView v2 = world();
    PlanStart s = plan_start(dir, &files, &v2);
    std::string note;
    for (const auto& n : s.report.value("saves", json::array()))
        if (n["field"] == "items[game:plank].levels.max") note = n["class"].get<std::string>() + "/" + n["decision"].get<std::string>() + ": " + n["text"].get<std::string>();
    check(field_row(s.report, "game:plank", "levels.max")["result"] == 15 && s.report["refused"].empty(), "15 is applied (the game's 1 would be narrower still)");
    check(note.rfind("levelRange/guard: a world already started with the highest item level 20, this start gives 15:", 0) == 0 &&
              note.find("not applied") == std::string::npos,
          "registry.json saves reports level protection against the recorded high-water mark: " + note);
    check(logged(s.log, "1 registry: saves: items[game:plank].levels.max") && g_level_calls > 0, "a kiln.log guard note");
    check(json::parse(files.data["plans/index.json"])["levels"]["items[game:plank].levels.max"] == 20, "level high-water is never lowered");
    TreeView v3 = world();
    stage::Env env = env_of(&v3, &files, dir, &no_sections);
    g_guard_calls = g_level_calls = 0;
    env.stack_guard = [](std::string*) { ++g_guard_calls; return true; };
    env.level_guard = [](std::string*) { ++g_level_calls; return true; };
    stage::Runner r(std::move(env));
    r.run({}); r.finish({});
    check(g_level_calls > 0 && g_guard_calls == 0, "removal of the last level-raising mod enables only the level guard with no registry content");
    TreeView v4 = world();
    g_level_available = false;
    PlanStart absent = plan_start(dir, &files, &v4);
    g_level_available = true;
    bool warned = false;
    for (const auto& n : absent.report.value("saves", json::array()))
        warned = warned || (n["field"] == "items[game:plank].levels.max" && n["decision"] == "warn" && n["text"].get<std::string>().find("level protection unavailable") != std::string::npos);
    check(warned, "unavailable level guard warns using its own reason after a removed raise");
}

// review-registry-r3a: a skill node's cost against the plan the last world ran on. Characters spend their points at the cost their
// world ran with; a start that takes a lowered cost back up (1, then 2) puts such a character over their points, and the game's
// join check resets the whole tree, as a raise over the game's cost does: a skillTree warning against that plan, although against
// the game's 3 the start still lowers it. Keeping or lowering the world's cost says nothing; a start whose own value is warned
// against the game's (5 over 3) is warned once.
void a_start_raising_a_skill_cost_over_the_last_worlds_warns(const std::string& dir) {
    Files files;
    auto view = [] {
        TreeView v = world();
        v.add("keen::SkillTreeResource", g(600),
              {{"nodes", json::array({{{"id", 0x4475e8dd}, {"costs", 3}, {"maxLevel", 0}, {"type", "PassiveSkill"}, {"classAlignment", "Neutral"},
                                       {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"}}})}});
        return v;
    };
    auto cost = [](int c) {
        return R"({"registry": {"alter": [{"registry": "skills", "select": {"id": "game:skill_4475e8dd"}, "field": "cost", "op": )" + std::to_string(c) + "}]}}";
    };
    auto notes = [](const PlanStart& s) {
        std::vector<std::string> out;
        for (const auto& n : s.report.value("saves", json::array()))
            if (n["field"] == "skills[game:skill_4475e8dd].cost")
                out.push_back(n["class"].get<std::string>() + "/" + n["decision"].get<std::string>() + ": " + n["text"].get<std::string>());
        return json(out);
    };
    g_stacks = cost(1);
    TreeView v1 = view();
    PlanStart a = plan_start(dir, &files, &v1);
    const std::string ha = plan_hash(a);
    check(a.report["refused"].empty() && field_row(a.report, "game:skill_4475e8dd", "cost")["result"] == 1 && notes(a).empty(),
          "3 -> 1: applied, nothing a save holds is at stake yet: " + notes(a).dump());
    g_stacks = cost(2);
    TreeView v2 = view();
    PlanStart b = plan_start(dir, &files, &v2);
    const json nb = notes(b);
    check(nb.size() == 1 && nb[0].get<std::string>().rfind("skillTree/warn: raises a skill node's cost 1 -> 2 against plan " + ha.substr(0, 12), 0) == 0,
          "2 after a world that ran on 1: a skillTree warning against that plan: " + nb.dump());
    check(logged(b.log, "1 registry: saves: skills[game:skill_4475e8dd].cost raises a skill node's cost 1 -> 2"), "a kiln.log warning");
    g_stacks = cost(1);
    TreeView v3 = view();
    PlanStart c = plan_start(dir, &files, &v3);
    check(notes(c).empty(), "1 after a world that ran on 2: lower, nothing: " + notes(c).dump());
    g_stacks = cost(5);
    TreeView v4 = view();
    PlanStart d = plan_start(dir, &files, &v4);
    const json nd = notes(d);
    check(nd.size() == 1 && nd[0].get<std::string>().rfind("skillTree/warn: raises a skill node's cost 3 -> 5: ", 0) == 0,
          "5: warned once, against the game's 3: " + nd.dump());
}

// A plan whose max stack is lower than the value under it needs the stack guard at the stage, not per entry at the world's load
// (here the index was deleted, so no highest stack is known, and the request names no plan rolled away from).
void rollback_plan_lowering_a_stack_asks_the_guard_at_the_stage(const std::string& dir) {
    Files files;
    g_stacks = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": 10}]}})";  // 20 -> 10
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = kGood;
    TreeView v2 = world();
    plan_start(dir, &files, &v2);
    files.data.erase("plans/index.json");
    files.data["rollback.json"] = json{{"format", 1}, {"plan", ha}}.dump();
    g_guard_available = false;
    TreeView v3 = world();
    PlanStart s = plan_start(dir, &files, &v3);
    g_guard_available = true;
    check(s.report["rollback"].is_object() && s.report["rollback"]["state"] == "refused" && reason_of(s).find("stack guard is not available") != std::string::npos,
          "the plan lowers plank's max stack 20 -> 10 and the guard is not available: refused whole at the stage: " + s.report["rollback"].dump());
    check(field_row(s.report, "game:plank", "maxStack")["result"] == 80 && s.rollback.empty(), "the mods' current edits run (80)");
    TreeView v4 = world();
    g_guard_calls = 0;
    PlanStart ok = plan_start(dir, &files, &v4);
    check(ok.report["rollback"]["state"] == "applied" && g_guard_calls > 0, "with the guard: applied, the guard asked at the stage: " + ok.report["rollback"].dump());
}

// plans/index.json that cannot be read: kiln.log says so, the file is kept beside it, and since the highest stacks a world
// started with are unknown the stack guard goes on; a hand-edited index naming no plan hash is never passed on as previous.
void an_unreadable_index_is_kept_and_reported(const std::string& dir) {
    Files files;
    g_stacks = kGood;
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    const std::string cut = "{\"format\": 1, \"good\": {\"plan\": \"" + ha + "\"}, \"stacks\": {\"items[game:plank].maxStack\": 8";  // a write cut short
    files.data["plans/index.json"] = cut;
    g_stacks = R"({"registry": {"alter": [{"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60}]}})";
    g_guard_calls = 0;
    TreeView v2 = world();
    PlanStart s = plan_start(dir, &files, &v2);
    check(logged(s.log, "1 registry: kiln/data/content/registry/plans/index.json cannot be read"), "a warning in kiln.log");
    check(files.data.count("plans/index.unreadable.json") && files.data["plans/index.unreadable.json"] == cut, "the unreadable index is kept beside it");
    check(g_guard_calls > 0, "the highest max stacks a world started with are unknown: the stack guard is asked");
    files.data["plans/index.json"] = json{{"format", 1}, {"good", {{"plan", "../../savegame/x"}, {"previous", 7}}}, {"stacks", {{"items[game:plank].maxStack", "big"}}}}.dump();
    TreeView v3 = world();
    PlanStart t = plan_start(dir, &files, &v3);
    check(t.report["plan"]["previous"].is_null(), "an index entry that is no plan hash is not a previous plan: " + t.report["plan"].dump());
}

// The schemas' id migrations inside a GameStart callback's batch are named in registry.json "migrated" like a data section's
// (a synthetic items 0.0.9 -> 0.1.0 step renaming stackSize to maxStack: test fixture only)
void migrated_names_of_a_callback_turn(const std::string& dir) {
    Files files;
    TreeView view = world();
    stage::Env env = env_of(&view, &files, dir, &no_sections);
    Schema m = generated_schema();
    m.registries["items"].migrations = {{"0.0.9", "0.1.0", {}, {{"stackSize", "maxStack"}}}};
    env.schema = m;
    stage::Runner r(std::move(env));
    check(r.set_order(R"([{"mod":"codemod","version":"1.0.0"}])") == KILN_OK, "set_order");
    uint64_t h = 0;
    check(r.subscribe_stage(9, "codemod", [&](Stage s, const View&) {
              if (s != Stage::Alter) return true;
              uint32_t a = 0, b = 0;
              std::string rep;
              r.submit(9, "codemod", R"({"ir":1,"mod":"codemod","stage":"alter","edits":[{"n":7,"registry":"items","select":{"id":"game:plank"},"field":"stackSize","op":30}]})", &a, &b, &rep);
              return true;
          }, &h) == KILN_OK, "a native stage callback");
    r.run({});
    r.finish({});
    const json rep = json::parse(files.report);
    bool named = false;
    for (const auto& x : rep.value("migrated", json::array()))
        named = named || (x.value("mod", "") == "codemod" && x.value("note", "").find("#0: items.stackSize -> items.maxStack") != std::string::npos);
    check(field_row(rep, "game:plank", "maxStack")["result"] == 30, "the old name is read as maxStack (30)");
    check(named, "registry.json migrated names the turn's rename, numbered as the turn's edit: " + rep.value("migrated", json::array()).dump());
}

// A start whose stage had no base to read applied nothing: a world on it does not make it the last good plan
void a_start_without_a_base_is_not_a_good_plan(const std::string& dir) {
    Files files;
    g_stacks = kGood;
    TreeView v1 = world();
    const std::string ha = plan_hash(plan_start(dir, &files, &v1));
    g_stacks = kChanged;
    TreeView v2 = world();
    stage::Env env = env_of(&v2, &files, dir, &stacks);
    env.source = [](std::string* why) -> std::unique_ptr<model::Source> { *why = "the view is not ready"; return nullptr; };
    stage::Runner r(std::move(env));
    check(r.set_order(R"([{"mod":"bigmod","version":"2.0.0"}])") == KILN_OK, "set_order");
    std::function<void(const Result&, bool)> world_report;
    const Result* live_result = nullptr;
    r.set_live([&](const stage::LiveHandoff& h) { world_report = h.report, live_result = h.result; });
    r.run({});
    r.finish({});
    check(bool(world_report) && live_result, "the live back-end is handed over");
    world_report(*live_result, true);
    const json idx = json::parse(files.data["plans/index.json"]);
    check(idx["good"]["plan"] == ha, "the last good plan stays A: " + idx.dump());
}
// registry-fixes item 6 (review-registry-rollback Q5): plans were never pruned, so the plans folder grew by one file per
// changed mod set without bound. At the end of a successful start Kiln keeps the last good plan, its previous, the plan the
// last world ran on, this start's plan, any plan a pending rollback.json names (and its "from"), and the newest 10 others,
// and removes the other plans (only <sha256>.json files: the index, a kept unreadable index, temp files stay). A start that
// failed (no base), whose rollback was refused (its error path) or whose index could not be read removes nothing.
std::string junk_hash(int i) {
    char b[65];
    std::snprintf(b, sizeof b, "%064x", 0xabc000 + i);
    return b;
}
void plan_files(Files& files, int n, int64_t from_time) {
    for (int i = 0; i < n; ++i) {
        const std::string rel = "plans/" + junk_hash(i) + ".json";
        files.data[rel] = json{{"format", 2}, {"values", json::object()}, {"inputs", json::array()}}.dump();
        files.times[rel] = from_time + i;  // junk 0 is the oldest
    }
}
size_t plan_count(const Files& files) {
    size_t n = 0;
    for (const auto& [rel, t] : files.data)
        if (rel.rfind("plans/", 0) == 0 && rel.size() == 6 + 64 + 5 && rel.compare(rel.size() - 5, 5, ".json") == 0) ++n;
    return n;
}
bool has_plan(const Files& files, const std::string& hash) { return files.data.count("plans/" + hash + ".json") != 0; }

void plans_are_pruned_at_the_end_of_a_successful_start(const std::string& dir) {
    Files files;
    plan_files(files, 15, 1);  // 15 plans of earlier starts, junk 0 the oldest
    // the index names three of them: the last good plan (junk 0, the oldest), its previous (junk 1), the last world's (junk 2)
    files.data["plans/index.json"] = json{{"format", 1}, {"good", {{"plan", junk_hash(0)}, {"previous", junk_hash(1)}, {"at", "x"}}},
                                          {"world", {{"plan", junk_hash(2)}, {"at", "x"}}}}.dump();
    files.data["plans/index.unreadable.json"] = "{cut";
    files.data["plans/" + junk_hash(99) + ".json.tmp"] = "{";
    files.data["plans/readme.txt"] = "a person's note";
    g_stacks = kGood;
    TreeView v1 = world();
    const PlanStart a = plan_start(dir, &files, &v1);
    const std::string ha = plan_hash(a);
    check(!ha.empty() && has_plan(files, ha), "the start writes its plan");
    check(has_plan(files, junk_hash(0)) && has_plan(files, junk_hash(1)) && has_plan(files, junk_hash(2)),
          "the last good plan, its previous and the last world's plan stay");
    bool newest = true;
    for (int i = 5; i < 15; ++i) newest = newest && has_plan(files, junk_hash(i));
    check(newest, "the newest 10 other plans stay");
    check(!has_plan(files, junk_hash(3)) && !has_plan(files, junk_hash(4)), "the older others are removed");
    check(plan_count(files) == 1 + 3 + 10, "14 plans are left: " + std::to_string(plan_count(files)));
    check(files.data.count("plans/index.json") && files.data.count("plans/index.unreadable.json") &&
              files.data.count("plans/" + junk_hash(99) + ".json.tmp") && files.data.count("plans/readme.txt"),
          "files that are no plan stay (the index, the kept unreadable one, a temp file, a note)");
    check(logged(a.log, "registry: plans: removed 2 older plan(s)"), "kiln.log says how many it removed");

    // a pending rollback.json names a plan (and the plan it rolls away from): both stay. It is written after this start read the
    // requests (as kilnctl registry rollback does while a game runs), so this start runs on the mods' edits and prunes.
    plan_files(files, 15, 0);  // the junk again, all older than ha now
    for (int i = 0; i < 15; ++i) files.times["plans/" + junk_hash(i) + ".json"] = i;  // junk 0 the oldest
    g_stacks = kChanged;
    TreeView v2 = world();
    stage::Env env = env_of(&v2, &files, dir, &stacks);
    auto read = env.read_data;
    int rollback_reads = 0;
    env.read_data = [&, read](const std::string& rel) -> std::optional<std::string> {
        if (rel == "rollback.json" && ++rollback_reads > 1)  // the pruning's read, after the stage's
            return json{{"format", 1}, {"plan", junk_hash(3)}, {"from", junk_hash(4)}, {"requested", "x"}, {"by", "test"}}.dump();
        return read(rel);
    };
    {
        stage::Runner r(std::move(env));
        check(r.set_order(R"([{"mod":"bigmod","version":"2.0.0"}])") == KILN_OK, "set_order");
        r.set_live([&](const stage::LiveHandoff&) {});
        r.run({});
        r.finish({});
    }
    check(rollback_reads >= 2, "the pruning reads the rollback request again at the end of the start");
    check(has_plan(files, junk_hash(3)) && has_plan(files, junk_hash(4)), "the plans a pending rollback.json names stay");
    check(has_plan(files, ha), "the start's previous (the last good plan) stays");

    // error paths: a start whose rollback was refused, a start with an unreadable index, a start without a base remove nothing
    plan_files(files, 15, 0);
    files.data["rollback.json"] = json{{"format", 1}, {"plan", std::string(64, 'e')}, {"requested", "x"}, {"by", "test"}}.dump();  // no such plan
    size_t before = plan_count(files);
    files.removed.clear();
    TreeView v3 = world();
    const PlanStart refused = plan_start(dir, &files, &v3);
    check(refused.report["rollback"].value("state", "") == "refused", "the rollback is refused (its plan is not there)");
    check(files.removed.empty() && plan_count(files) >= before, "a start whose rollback was refused removes no plan");
    files.data.erase("rollback.json");

    files.data["plans/index.json"] = "{\"format\": 1, \"good\"";  // cut short
    before = plan_count(files);
    TreeView v4 = world();
    plan_start(dir, &files, &v4);
    check(files.removed.empty() && plan_count(files) >= before, "a start whose index could not be read removes no plan");

    files.data["plans/index.json"] = json{{"format", 1}}.dump();
    TreeView v5 = world();
    stage::Env nobase = env_of(&v5, &files, dir, &stacks);
    nobase.source = [](std::string* why) -> std::unique_ptr<model::Source> { *why = "the view is not ready"; return nullptr; };
    {
        stage::Runner r(std::move(nobase));
        check(r.set_order(R"([{"mod":"bigmod","version":"2.0.0"}])") == KILN_OK, "set_order");
        r.set_live([&](const stage::LiveHandoff&) {});
        r.run({});
        r.finish({});
    }
    check(files.removed.empty(), "a start without a base removes no plan");

    // the rule itself: keep set, newest others by time, only plan names
    const std::vector<stage::Env::DataEntry> listing = {{junk_hash(1) + ".json", 5}, {junk_hash(2) + ".json", 9}, {junk_hash(3) + ".json", 1},
                                                        {"index.json", 0}, {junk_hash(4) + ".json.tmp", 0}, {junk_hash(5) + ".json", 7}};
    const auto gone = stage::plans_to_prune(listing, {junk_hash(1)}, 1);
    check(gone == std::vector<std::string>{junk_hash(5) + ".json", junk_hash(3) + ".json"},
          "plans_to_prune keeps the named plans and the newest others, and names only plan files (oldest last)");
}

}  // namespace

// review3 S4: registry.json does not call a record verified when it was proven on another regmap/common (every row is off)
void other_mapping_report(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Env e = env_of(&view, &files, dir, [](const Schema&) { return std::vector<stage::Env::DataFile>{}; });
    e.regmap = [dir](map::RegMap* out, std::vector<std::string>* errs) {
        const bool ok = map::load_dir(dir, "server", kExe, out, errs);
        out->build.regmap_digest = std::string(64, 'b');
        return ok;
    };
    stage::Runner r(std::move(e));
    r.run([](model::Model& m) { return boothook::old_writes({}, m); });
    r.finish({});
    const json rep = json::parse(files.report);
    check(rep["regmap"]["verified"] == false && rep["regmap"]["record"].is_string(), "registry.json: a record of another mapping is not verified");
}

// kiln-eml's change journal of this start names the package that wrote the plank before Kiln (archive_journal.h): its row
// lies below the registry edits, named, and the conflict line says the registry edit wins (D1); a journal of another
// generation names nobody and registry.json says why; without one, base.journal says this start has none.
void archive_journal_writers(const std::string& dir) {
    auto journal = [](const std::string& generation) {
        return json{{"format", 1}, {"stem", "enshrouded_server"}, {"generation", generation}, {"receiptSha256", std::string(64, 'b')},
                    {"dialect", "shroudforge"}, {"attempt", "first"}, {"truncated", false},
                    {"packages", json::array({{{"id", "betterstacks"}, {"version", "1.0.0"}, {"kind", "shroudforge"},
                                               {"contentSha256", std::string(64, '1')}, {"settingsSha256", std::string(64, '2')}, {"truncated", false},
                                               {"changed", json::array({{{"guid", g(2)}, {"typeHash", "8c3dbe3d"}, {"part", 0}, {"createdBy", nullptr}}})},
                                               {"created", json::array()}, {"contents", json::array()}}})},
                    {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}}}
            .dump();
    };
    const std::string live = std::string(64, 'a');
    for (const std::string& written : {live, std::string(64, 'c'), std::string()}) {
        TreeView view = world();
        Files files;
        stage::Env e = env_of(&view, &files, dir, &sections);
        e.writer = "kiln-eml";
        if (!written.empty())
            e.archive_journal = [&](std::string* generation, std::string*) -> std::optional<std::string> { return *generation = live, journal(written); };
        stage::Runner r(std::move(e));
        const auto docs = old_patch();
        const auto boot = r.run([&](model::Model& m) { return boothook::old_writes(docs, m); });
        r.finish({{boot.at(0).fields.at(0).field, true, Value::integer(60), ""}});
        const json rep = json::parse(files.report);
        const json* plank = nullptr;
        for (const json& f : rep["fields"])
            if (f["id"] == "game:plank" && f["field"] == "maxStack") plank = &f;
        check(plank != nullptr, "the plank's maxStack row");
        bool line = false;
        for (const json& c : rep["conflicts"])
            line = line || (c["loser"] == "shroudforge:betterstacks" && c["certainty"] == "named" &&
                            c["text"].get<std::string>().find("betterstacks (ShroudForge package) wrote this entry") != std::string::npos);
        if (written == live) {
            check(rep["base"]["journal"]["state"] == "read" && rep["base"]["journal"]["entries"] == 1, "base.journal: read, one entry named: " + rep["base"].dump());
            check((*plank)["writers"][0]["kind"] == "archiveWriter" && (*plank)["writers"][0]["who"] == "shroudforge:betterstacks" &&
                      (*plank)["writers"][0]["certainty"] == "named" && (*plank)["writers"][0]["value"] == 20 && (*plank)["result"] == 160,
                  "the package is the plank's first writer, named, at the base value; the registry's x4 x2 still give 160: " + plank->dump());
            check(line, "a conflict line names the package and says the registry edit wins: " + rep["conflicts"].dump());
            bool other = false;
            for (const json& f : rep["fields"])
                for (const json& w : f["writers"]) other = other || (f["id"] != "game:plank" && w["kind"] == "archiveWriter");
            check(!other, "no other entry names the package");
        } else {
            check((*plank)["writers"][0]["kind"] == "registry" && !line, "no package is named");
            const std::string state = rep["base"]["journal"]["state"];
            check(written.empty() ? state == "none" : state == "stale", "base.journal says why nothing is named: " + rep["base"].dump());
            bool warned = false;
            for (const std::string& l : files.log) warned = warned || (l.rfind("1 ", 0) == 0 && l.find("another generation") != std::string::npos);
            check(written.empty() || warned, "a stale journal is a warning in kiln.log");
        }
    }
}

// Effect replay (D6, registry/replay.h), opt-in per package. A start whose journal (format 2 of the ShroudForge dialect) says
// betterstacks changed the plank's stack size records that effect for the opted-in package, also with no registry mod at
// all; a later start on another game build whose journal lists it as not applied replays it through the registry, a
// stand-in writer below every mod (relative edits compose on it, an exclusive edit is not refused by it); it is refused
// whole, with the reason, on the build it was recorded on, after the package changed, with residue, or when a value no
// longer fits; a package not opted in is never recorded or replayed.
std::vector<stage::Env::DataFile> exclusive_sections(const Schema& schema) {
    const std::string x = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": 50, "exclusive": true}]}})";
    return stage::read_sections("bigmod", "2.0.0", {{"content/x.json", x}}, schema);
}
std::vector<stage::Env::DataFile> colliding_sections(const Schema& schema) {  // a Kiln mod whose id a replay would use
    const std::string x = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:material_t1_wood_logs"}, "field": "maxStack", "op": 12}]}})";
    return stage::read_sections("replay.sf.betterstacks", "1.0.0", {{"content/x.json", x}}, schema);
}
void effect_replay(const std::string& dir) {
    const std::string live = std::string(64, 'a'), other = std::string(64, 'e');
    const std::string file = "replay/replay.sf.betterstacks.json";
    auto journal = [&](bool ran, const std::string& version) {
        json pkg = {{"id", "betterstacks"}, {"version", version}, {"kind", "shroudforge"}, {"contentSha256", std::string(64, '1')},
                    {"settingsSha256", std::string(64, '2')}, {"truncated", false},
                    {"changed", json::array({{{"guid", g(2)}, {"typeHash", "8c3dbe3d"}, {"part", 0}, {"createdBy", nullptr}, {"paths", {"maxStackSize"}}}})},
                    {"created", json::array()}, {"contents", json::array()}};
        json doc = {{"format", 2}, {"stem", "enshrouded_server"}, {"generation", live}, {"receiptSha256", std::string(64, 'b')},
                    {"dialect", "shroudforge"}, {"attempt", ran ? "first" : "retry"}, {"truncated", false},
                    {"packages", ran ? json::array({pkg}) : json::array()},
                    {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}}};
        doc["notApplied"] = ran ? json::array()
                                : json::array({{{"id", "betterstacks"}, {"version", version}, {"kind", "shroudforge"}, {"contentSha256", std::string(64, '1')},
                                                {"reason", "attempt to index a nil value (field 'maxStackSize')"}}});
        return doc.dump();
    };
    struct Start {
        json rep;
        Files files;
        json snapshot;  // J3c: the start snapshot (Runner::schema_json) the join reads
    };
    auto start = [&](Files files, const std::string& exe, const std::string& journal_text, std::vector<stage::Env::DataFile> (*data)(const Schema&),
                     std::vector<OldWrite> old = {}, bool no_base = false) {
        TreeView view = world();
        Start s;
        s.files = std::move(files);
        stage::Env e = env_of(&view, &s.files, dir, data);
        if (no_base) e.source = [](std::string* why) -> std::unique_ptr<model::Source> { *why = "test: the archive cannot be read"; return nullptr; };
        e.exe_sha256 = exe;
        e.writer = "kiln-eml";
        e.archive_journal = [&](std::string* generation, std::string*) -> std::optional<std::string> { return *generation = live, journal_text; };
        stage::Runner r(std::move(e));
        const auto boot = old.empty() ? r.run({}) : r.run([&](model::Model&) { return old; });
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& res : boot)
            for (const auto& f : res.fields) outcomes.push_back({f.field, true, Value::integer(0), ""});
        r.finish(outcomes);
        s.rep = json::parse(s.files.report);
        s.snapshot = json::parse(r.schema_json());
        return s;
    };
    // J3c: the start snapshot's replaySync (the join's view): the one package of the journal, its state and its record's digest
    auto join_row = [](const Start& s) -> json {
        const json& j = s.snapshot.value("replaySync", json());
        if (!j.is_object() || j.value("format", 0) != 1 || !j.contains("packages") || !j["packages"].is_array() || j["packages"].size() != 1) return json();
        return j["packages"][0];
    };
    // registry.json "replay"'s first row (an empty object when there is none)
    auto row0 = [](const json& rep) -> json {
        return rep.contains("replay") && rep["replay"].is_array() && !rep["replay"].empty() && rep["replay"][0].is_object() ? rep["replay"][0] : json::object();
    };
    auto plank = [](const json& rep) -> const json* {
        for (const json& f : rep["fields"])
            if (f["id"] == "game:plank" && f["field"] == "maxStack") return &f;
        return nullptr;
    };
    Files opted;
    opted.data["replay/opt-in.json"] = R"({"format": 1, "packages": {"shroudforge:betterstacks": true, "shroudforge:quiet": false}})";
    // 1: the package ran: its effect is recorded, with no registry mod in the start
    Start one = start(opted, kExe, journal(true, "1.0.0"), &no_sections);
    check(one.files.data.count(file), "the opted-in package's effect is kept: " + one.rep.dump().substr(0, 400));
    const json d = json::parse(one.files.data[file]);
    check(d["who"] == "shroudforge:betterstacks" && d["exe"] == kExe && d["side"] == "server" && d["version"] == "1.0.0" && d["contentSha256"] == std::string(64, '1') &&
              d["writer"] == "kiln-eml",
          "with its identity and the build it was recorded on: " + d.dump());
    check(d["fields"] == json::array({{{"registry", "items"}, {"id", "game:plank"}, {"field", "maxStack"}, {"value", 20}}}) && d["residue"] == json::array(),
          "the field it changed and the value it left: " + d.dump());
    check(one.rep["replay"].is_array() && one.rep["replay"].size() == 1 && one.rep["replay"][0]["state"] == "recorded" && one.rep["replay"][0]["fields"] == 1 &&
              one.rep["replay"][0]["optIn"] == true && one.rep["replay"][0]["mod"] == "replay.sf.betterstacks",
          "registry.json replay: recorded, opted in, its stand-in mod id (a package the journal does not list and not opted in is not listed): " +
              one.rep.value("replay", json()).dump());
    bool said = false, early = false;
    for (const std::string& l : one.files.log) {
        said = said || l == "0 registry: replay: recorded the effect of 1 ShroudForge/EML package(s) for effect replay after a game update (1 field(s); 0 with parts no proven Kiln field holds)";
        early = early || l.find("recorded from what it changed") != std::string::npos;
    }
    check(said && !early, "kiln.log says what was recorded, once it is kept (not before)");
    const json idx = one.files.data.count("replay/index.json") ? json::parse(one.files.data["replay/index.json"]) : json();
    check(idx.is_object() && idx["generation"] == live && idx["exe"] == kExe && idx["writer"] == "kiln-eml" && idx["packages"]["shroudforge:betterstacks"]["fields"] == 1 &&
              d["generation"] == live,
          "the index says which journal, build and side the records were taken from: " + idx.dump());
    check(join_row(one) == json{{"who", "shroudforge:betterstacks"}, {"state", "ran"}}, "the join's view: its Lua ran: " + one.snapshot.value("replaySync", json()).dump());
    // 2: another build, its Lua not applied: replayed below every mod; the mods' x4 and x2 compose on its value
    Files later = one.files;
    json rec = json::parse(later.data[file]);
    rec["fields"][0]["value"] = 33;  // what the package left on the build it was recorded on
    later.data[file] = rec.dump();
    Start two = start(later, other, journal(false, "1.0.0"), &sections);
    const json* p = plank(two.rep);
    check(p && row0(two.rep).value("state", "") == "replayed" && row0(two.rep).value("fields", 0) == 1, "replayed: " + two.rep.value("replay", json()).dump());
    check(p && (*p)["result"] == 264, "33 x4 x2: the mods' relative edits compose on the replayed value: " + (p ? p->dump() : std::string()));
    check(join_row(two) == json{{"who", "shroudforge:betterstacks"}, {"state", "replayed"}, {"record", kiln::boot_gd::hex_of(kiln::boot_gd::sha256(json::parse(later.data[file])["fields"].dump())).substr(0, 16)}},
          "the join's view: replayed, from the record whose digest it names: " + two.snapshot.value("replaySync", json()).dump());
    // review-j3c: the join compares the recorded effect, never the record's file. Each side keeps its own record (its side, game
    // build, time and Kiln are in it), so a server and a client replaying the same effect named two digests and every such join
    // said "different recorded effects". The same fields and values taken at another time, by another Kiln: the same digest;
    // another value: another
    {
        Files again = later;
        json r2 = json::parse(again.data[file]);
        r2["recorded"] = "2026-11-28T09:00:00Z", r2["kiln"] = "0.2.0-dev.32.9";
        again.data[file] = r2.dump();
        Start b = start(again, other, journal(false, "1.0.0"), &sections);
        const std::string d2 = join_row(two).value("record", ""), db = join_row(b).value("record", "");
        check(row0(b.rep).value("state", "") == "replayed" && d2.size() == 16 && db == d2,
              "the same effect recorded at another time names the same digest: " + d2 + " / " + db);
        r2["fields"][0]["value"] = 34;
        again.data[file] = r2.dump();
        Start c = start(again, other, journal(false, "1.0.0"), &sections);
        check(row0(c.rep).value("state", "") == "replayed" && join_row(c).value("record", "") != d2, "another recorded value, another digest");
    }
    bool first = false;
    if (p)
        for (const json& w : (*p)["writers"])
            if (w["kind"] == "registry") {
                first = w.value("mod", "") == "replay.sf.betterstacks" && !w.contains("who") && w.value("standIn", false) && w.value("value", json()) == 33;
                break;
            }
    check(first, "the replayed package is the first registry writer of the field, marked standIn: " + (p ? p->dump() : std::string()));
    bool warned = false;
    for (const std::string& l : two.files.log) warned = warned || (l.rfind("1 registry: replay: betterstacks (ShroudForge package)", 0) == 0 && l.find("replayed") != std::string::npos);
    check(warned, "kiln.log says so, as a warning");
    check(!two.files.data.count("replay/replay.sf.betterstacks.json") || json::parse(two.files.data[file])["fields"][0]["value"] == 33,
          "a start that replays never records over the description");
    // an exclusive edit of the same field is never refused because of the stand-in writer
    Start ex = start(later, other, journal(false, "1.0.0"), &exclusive_sections);
    const json* q = plank(ex.rep);
    bool refused = false;
    for (const json& x : ex.rep["refused"]) refused = refused || x.value("mod", "") == "bigmod";
    check(q && (*q)["result"] == 50 && !refused && row0(ex.rep).value("state", "") == "replayed", "an exclusive edit wins over the replay, never refused: " + ex.rep.dump().substr(0, 600));
    // the replaying start's plan keeps the stand-in's edits (standIn): a rollback to it brings them back as they were, with no
    // Kiln mod of that id loaded
    const std::string hash = two.rep.contains("plan") && two.rep["plan"].is_object() ? two.rep["plan"].value("hash", "") : "";
    check(!hash.empty() && two.files.data.count("plans/" + hash + ".json"), "the replaying start writes its plan: " + two.rep.value("plan", json()).dump());
    bool kept = false;
    const json plan_doc = two.files.data.count("plans/" + hash + ".json") ? json::parse(two.files.data["plans/" + hash + ".json"]) : json::object();
    if (plan_doc.contains("inputs") && plan_doc["inputs"].is_array())
        for (const json& in : plan_doc["inputs"])
            kept = kept || (in.value("mod", "") == "replay.sf.betterstacks" && in.value("standIn", false));
    check(kept, "its plan marks the replay's input standIn");
    Files back = two.files;
    back.data["rollback.json"] = json{{"format", 1}, {"plan", hash}}.dump();
    Start rb = start(back, other, journal(false, "1.0.0"), &sections);
    const json* rp = plank(rb.rep);
    bool stood = false;
    if (rp)
        for (const json& w : (*rp)["writers"]) stood = stood || (w.value("mod", "") == "replay.sf.betterstacks" && w.value("standIn", false));
    check(rb.rep.contains("rollback") && rb.rep["rollback"].is_object() && rb.rep["rollback"].value("state", "") == "applied" && rp && (*rp)["result"] == 264 && stood,
          "a rollback to the replaying start's plan applies, its stand-in included: " + rb.rep.value("rollback", json()).dump());
    check(row0(rb.rep).value("state", "") == "refused" && row0(rb.rep).value("text", "").find("rollback plan") != std::string::npos,
          "and replays nothing more itself: " + rb.rep.value("replay", json()).dump());
    // refused whole, with why
    auto refused_with =[&](Files f, const std::string& exe, const std::string& text, const std::string& says) {
        Start s = start(std::move(f), exe, text, &sections);
        const json* r = plank(s.rep);
        bool any = false;
        if (r)
            for (const json& w : (*r)["writers"]) any = any || w.value("mod", "") == "replay.sf.betterstacks";
        check(row0(s.rep).value("state", "") == "refused" && row0(s.rep).value("text", "").find(says) != std::string::npos && !any,
              "refused (" + says + "): " + s.rep.value("replay", json()).dump());
    };
    refused_with(later, kExe, journal(false, "1.0.0"), "only after a game update");
    refused_with(later, other, journal(false, "1.1.0"), "the package changed");
    Files residue = later;
    json res = json::parse(residue.data[file]);
    res["residue"] = json::array({"items[game:plank]: named on the whole entry (its record does not say which fields)"});
    residue.data[file] = res.dump();
    refused_with(residue, other, journal(false, "1.0.0"), "no proven Kiln field");
    Files misfit = later;
    json mis = json::parse(misfit.data[file]);
    mis["fields"][0]["value"] = 0;  // below maxStack's minimum on this build
    misfit.data[file] = mis.dump();
    refused_with(misfit, other, journal(false, "1.0.0"), "does not fit");
    // G6 (J3c's open points): a recorded drop list replays onto a table only with the same items in the same order (the live
    // back-end writes counts by position), and a start whose base cannot be read says why nothing is replayed
    {
        auto drops_record = [&](const std::string& item) {
            Files f = later;
            json dr = json::parse(f.data[file]);
            dr["fields"] = json::array({{{"registry", "drops"}, {"id", "game:chest_a"}, {"field", "entries"},
                                         {"value", json::array({{{"item", item}, {"count", {{"min", 5}, {"max", 5}}}, {"chance", 1.0}, {"weight", 1.0}}})}}});
            f.data[file] = dr.dump();
            return f;
        };
        Start moved = start(drops_record("game:material_t1_wood_logs"), other, journal(false, "1.0.0"), &no_sections);
        check(row0(moved.rep).value("state", "") == "refused" &&
                  row0(moved.rep).value("text", "").find("the drop table holds other stacks than when its effect was recorded (stack 0 was game:material_t1_wood_logs") != std::string::npos,
              "a recorded drop list over a table whose stacks changed: refused whole, never counts on other items: " + moved.rep.value("replay", json()).dump());
        Start same = start(drops_record("game:plank"), other, journal(false, "1.0.0"), &no_sections);
        check(row0(same.rep).value("state", "") == "replayed", "the same stacks in the same order: replayed: " + same.rep.value("replay", json()).dump());
        Start blind = start(later, other, journal(false, "1.0.0"), &sections, {}, true);
        check(row0(blind.rep).value("state", "") == "refused" && row0(blind.rep).value("text", "").find("the registry's base could not be read at this start (test: the archive cannot be read)") != std::string::npos,
              "a start whose base cannot be read says why nothing is replayed: " + blind.rep.value("replay", json()).dump());
    }
    {
        Start s = start(later, other, journal(false, "1.0.0"), &colliding_sections);
        const json* r = plank(s.rep);
        bool any = false;
        if (r)
            for (const json& w : (*r)["writers"]) any = any || w.value("mod", "") == "replay.sf.betterstacks";
        check(row0(s.rep).value("state", "") == "refused" && row0(s.rep).value("text", "").find("a Kiln mod has the id") != std::string::npos && !any,
              "a Kiln mod with the replay's id: refused, the mod's own edit kept: " + s.rep.value("replay", json()).dump());
    }
    Files none = later;
    none.data.erase(file);
    refused_with(none, other, journal(false, "1.0.0"), "no effect of it was recorded");
    // review-j3 (coordinator: record every package by default): opted out, or no opt-in file at all, its effect is recorded
    // and listed, never replayed; an unreadable opt-in file opts nothing in and says so
    Files off;
    off.data["replay/opt-in.json"] = R"({"format": 1, "packages": {"shroudforge:betterstacks": false}})";
    Start o = start(off, kExe, journal(true, "1.0.0"), &no_sections);
    check(o.files.data.count(file) && row0(o.rep).value("state", "") == "recorded" && row0(o.rep).value("optIn", true) == false,
          "a package opted out is recorded all the same: " + o.rep.value("replay", json()).dump());
    Files bad;
    bad.data["replay/opt-in.json"] = R"({"format": 1, "packages": {"betterstacks": true}})";
    Start b = start(bad, kExe, journal(true, "1.0.0"), &no_sections);
    check(row0(b.rep).value("state", "") == "refused" && row0(b.rep).contains("who") && row0(b.rep)["who"] == "", "an unreadable opt-in opts nothing in: " + b.rep.value("replay", json()).dump());
    Files nofile;
    Start n = start(nofile, kExe, journal(true, "1.0.0"), &no_sections);
    check(n.files.data.count(file) && n.files.data.count("replay/index.json") && row0(n.rep).value("state", "") == "recorded" && row0(n.rep).value("optIn", true) == false,
          "no opt-in file: the package's effect is recorded, listed not opted in: " + n.rep.value("replay", json()).dump());
    Start n2 = start(nofile, other, journal(false, "1.0.0"), &no_sections);
    check(row0(n2.rep).value("state", "") == "none" && row0(n2.rep).value("text", "").find("not opted in") != std::string::npos,
          "not opted in, its Lua not applied after an update: never replayed, and the row says it could be: " + n2.rep.value("replay", json()).dump());
    check(join_row(n2) == json{{"who", "shroudforge:betterstacks"}, {"state", "failed"}}, "the join's view: its Lua failed and it is not replayed: " + n2.snapshot.dump().substr(0, 300));
    // review-j3: one stand-in id (and one record) per package: ShroudForge ids that differ only in letter case are two packages
    // (A-Z a-z), never one Kiln mod id or one file; and a record that names another package is never replayed for this one
    {
        const std::string upper = replay::mod_id_of("shroudforge:BetterStacks"), lower_id = replay::mod_id_of("shroudforge:betterstacks");
        std::string err;
        check(upper != lower_id && replay::file_of("shroudforge:BetterStacks") != replay::file_of("shroudforge:betterstacks"),
              "two ids that differ in case get two stand-in ids: " + upper + " " + lower_id);
        check(mod_id_ok(upper, &err) && mod_id_ok(lower_id, &err), "each a Kiln mod id: " + err);
        check(mod_id_ok(replay::mod_id_of("eml:" + std::string(80, 'Z')), &err), "a long one too: " + err);
        Files foreign = later;
        json f = json::parse(foreign.data[file]);
        f["who"] = "shroudforge:BetterStacks";
        foreign.data[file] = f.dump();
        refused_with(foreign, other, journal(false, "1.0.0"), "another package's");
    }
    // review-j3: the replayed value stands where the package's archive value stood, below Kiln's older paths (D1: an old boot
    // document's write wins over the archive). One that sets the field absolutely wins as before (the stand-in yields there and
    // the rest of the package is replayed); one that changes it relatively composed on the package's own value, which a
    // replay cannot put under it: the package is refused whole
    {
        auto old_write = [](Op op) {
            OldWrite w;
            w.kind = WriterKind::OldPatch, w.mod = "oldmod", w.who = "oldmod/stacks", w.field = {"items", "game:plank", "maxStack"}, w.op = op;
            return std::vector<OldWrite>{w};
        };
        Op set40;
        set40.set = true, set40.value = Value::integer(40);
        Start a = start(later, other, journal(false, "1.0.0"), &sections, old_write(set40));
        const json* pa = plank(a.rep);
        bool stand = false;
        if (pa)
            for (const json& w : (*pa)["writers"]) stand = stand || w.value("mod", "") == "replay.sf.betterstacks";
        check(pa && (*pa)["result"] == 320 && !stand && row0(a.rep).value("state", "") == "replayed",
              "an old document's absolute value (40) wins over the replayed one, as over the archive's; the mods' x4 x2 compose on it: " + (pa ? pa->dump() : a.rep.dump().substr(0, 600)));
        Op mul2;
        mul2.mul = 2.0;
        Start b2 = start(later, other, journal(false, "1.0.0"), &sections, old_write(mul2));
        const json* pb = plank(b2.rep);
        bool stood = false;
        if (pb)
            for (const json& w : (*pb)["writers"]) stood = stood || w.value("mod", "") == "replay.sf.betterstacks";
        check(row0(b2.rep).value("state", "") == "refused" && row0(b2.rep).value("text", "").find("oldmod/stacks") != std::string::npos && !stood,
              "an old document's relative change of a replayed field: refused whole, named: " + b2.rep.value("replay", json()).dump());
    }    // J3c: a live field's saves check refuses the replayed package whole at the stage (as a restart field's does), never that
    // field alone at the world's load: a narrower level range on one field of it takes its stacks out too
    {
        Files narrow = later;
        json nr = json::parse(narrow.data[file]);
        nr["fields"].push_back({{"registry", "items"}, {"id", "game:plank"}, {"field", "levels.min"}, {"value", 2}});
        narrow.data[file] = nr.dump();
        Start s = start(narrow, other, journal(false, "1.0.0"), &no_sections);
        bool any = false;
        for (const json& f : s.rep["fields"])
            for (const json& w : f["writers"]) any = any || w.value("mod", "") == "replay.sf.betterstacks";
        check(row0(s.rep).value("state", "") == "refused" && row0(s.rep).value("text", "").find("the game makes no item with a level range whose minimum is above its maximum") != std::string::npos && !any,
              "a live field's saves check (a narrower level range) refuses the replayed package whole, its stacks too: " + s.rep.value("replay", json()).dump());
        // the same package without that field replays
        Start ok = start(later, other, journal(false, "1.0.0"), &no_sections);
        check(row0(ok.rep).value("state", "") == "replayed", "without it the package replays: " + ok.rep.value("replay", json()).dump());
    }
    // review-j3c: a package the live back-end took out of a world at its load says there what stays of it (its restart fields keep
    // what the start wrote until the next start): registry.json's replay row gives the live back-end's words, never "nothing of it
    // is replayed" after them
    {
        TreeView view = world();
        Files f = later;
        stage::Env e = env_of(&view, &f, dir, &no_sections);
        e.exe_sha256 = other;
        e.writer = "kiln-eml";
        const std::string jt = journal(false, "1.0.0");
        e.archive_journal = [&](std::string* generation, std::string*) -> std::optional<std::string> { return *generation = live, jt; };
        stage::Runner r(std::move(e));
        std::function<void(const Result&, bool)> world_report;
        const Result* live_result = nullptr;
        r.set_live([&](const stage::LiveHandoff& h) { world_report = h.report, live_result = h.result; });
        const auto boot = r.run({});
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& res : boot)
            for (const auto& bf : res.fields) outcomes.push_back({bf.field, true, Value::integer(0), ""});
        r.finish(outcomes);
        check(world_report && live_result && row0(json::parse(f.report)).value("state", "") == "replayed", "the package is replayed at the start");
        Result w = *live_result;
        const std::string said = "items[game:plank].maxStack: the stack guard is not available; none of its live values is replayed in this world; "
                                 "its 1 restart field(s) keep what this start wrote until the next start";
        w.stand_ins_out["replay.sf.betterstacks"] = said;
        world_report(w, true);
        const json row = row0(json::parse(f.report));
        check(row.value("state", "") == "refused" && row.value("text", "") == "refused in this world: " + said,
              "registry.json's replay row gives the live back-end's words: " + row.dump());
        // review-j3c: a package that stays in a world though a drop table loaded later refused it (taking it off would lower what saves
        // hold without the stack guard): its row stays "replayed" and says what of it is not replayed there
        Result p = *live_result;
        p.stand_ins_out.clear();  // live_result is the runner's last result: the withdrawal above is in it
        const std::string kept = "drops[game:dt_wolf].entries: a drop table keeps its stacks; the package stays replayed in this world as its load put it";
        p.stand_ins_partial["replay.sf.betterstacks"] = kept;
        world_report(p, true);
        const json prow = row0(json::parse(f.report));
        check(prow.value("state", "") == "replayed" && prow.value("text", "").find("; in this world: " + kept) != std::string::npos,
              "a package kept in a world says so in its replay row: " + prow.dump());
    }
}

// review-j3 (coordinator decision 2026-11-27): every ShroudForge/EML package's effect is recorded by default, cached. A start
// whose journal names the generation, build and side the index has, with no package the index lacks, reads no base for it
// (no source is asked for), and with Kiln's hosted ShroudForge not even the proof of the journal's generation (the hash of
// the ~9 MB <stem>.kfc: Env::archive_journal_text); a new generation (a package changed, or its writer published again) or
// a new game build records again. The cost of each kind of start is measured (kiln.log of this test).
void effect_replay_cache(const std::string& dir) {
    const std::string gen1 = std::string(64, 'a'), gen2 = std::string(64, 'c'), other = std::string(64, 'e');
    auto journal = [&](const std::string& generation, const std::string& version) {
        json pkg = {{"id", "betterstacks"}, {"version", version}, {"kind", "shroudforge"}, {"contentSha256", nullptr}, {"settingsSha256", nullptr},
                    {"truncated", false},
                    {"changed", json::array({{{"guid", g(2)}, {"typeHash", "8c3dbe3d"}, {"part", 0}, {"createdBy", nullptr}, {"paths", {"maxStackSize"}}}})},
                    {"created", json::array()}, {"contents", json::array()}};
        return json{{"format", 2}, {"stem", "enshrouded_server"}, {"generation", generation}, {"receiptSha256", generation}, {"dialect", "shroudforge"},
                    {"attempt", "first"}, {"truncated", false}, {"packages", json::array({pkg})},
                    {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}},
                    {"writer", "shroudforge"}, {"notApplied", json::array()}}
            .dump();
    };
    struct Run {
        Files files;
        json rep;
        int sources = 0, proofs = 0;
        double ms = 0;
    };
    // hosted ShroudForge: the journal's text alone is cheap, its proof (archive_journal) hashes the archive
    auto start = [&](Files files, const std::string& exe, const std::string& live, const std::string& text, bool has_journal) {
        TreeView view = world();
        Run x;
        x.files = std::move(files);
        stage::Env e = env_of(&view, &x.files, dir, &no_sections);
        e.exe_sha256 = exe;
        e.writer = "shroudforge-hosted";
        e.archive_journal_writer = "shroudforge";
        auto source = e.source;
        e.source = [&x, source](std::string* why) { ++x.sources; return source(why); };
        e.archive_journal = [&](std::string* generation, std::string* why) -> std::optional<std::string> {
            ++x.proofs;
            if (!has_journal) return *why = "no journal", std::nullopt;
            return *generation = live, text;
        };
        e.archive_journal_text = [&](std::string* why) -> std::optional<std::string> {
            if (!has_journal) return *why = "no journal", std::nullopt;
            return text;
        };
        stage::Runner r(std::move(e));
        const auto t0 = std::chrono::steady_clock::now();
        const auto boot = r.run({});
        x.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        r.finish({});
        x.rep = json::parse(x.files.report);
        return x;
    };
    const std::string file = "replay/replay.sf.betterstacks.json";
    // a start with no journal at all (no ShroudForge or EML package): nothing is read for effect replay
    Run bare = start({}, kExe, gen1, "", false);
    // the first start with the package: recorded (one base read), the index written
    Run first = start(bare.files, kExe, gen1, journal(gen1, "1.0.0"), true);
    check(first.files.data.count(file) && first.files.data.count("replay/index.json") && first.sources >= 1 && first.proofs == 1,
          "the first start records the package (a base read, the journal proven): sources " + std::to_string(first.sources) + ", proofs " + std::to_string(first.proofs));
    // nothing changed: no base read, no proof of the journal (no hash of the archive), the row says the record is current
    Run same = start(first.files, kExe, gen1, journal(gen1, "1.0.0"), true);
    check(same.sources == 0 && same.proofs == 0, "an unchanged start reads no base and proves no journal: sources " + std::to_string(same.sources) + ", proofs " +
                                                     std::to_string(same.proofs));
    check(same.rep.contains("replay") && same.rep["replay"][0]["state"] == "recorded" && same.rep["replay"][0]["text"].get<std::string>().find("is current") != std::string::npos &&
              same.rep["replay"][0]["fields"] == 1,
          "and says its record is current: " + same.rep.value("replay", json()).dump());
    check(same.files.data[file] == first.files.data[file], "the record is not written again");
    // a new generation (its writer published again: a package's files or the set of packages changed): recorded again
    Run next = start(same.files, kExe, gen2, journal(gen2, "1.0.0"), true);
    check(next.sources >= 1 && next.proofs == 1 && json::parse(next.files.data[file])["generation"] == gen2 &&
              json::parse(next.files.data["replay/index.json"])["generation"] == gen2,
          "a new generation records again: " + next.files.data["replay/index.json"]);
    // a new game build with the package running on it: recorded again, on that build
    Run build = start(next.files, other, gen2, journal(gen2, "1.0.0"), true);
    check(build.sources >= 1 && json::parse(build.files.data[file])["exe"] == other, "a new game build records again, on it");
    // a journal that is not this start's (stale: another generation than the live one) records nothing
    Run stale = start(bare.files, kExe, gen1, journal(gen2, "1.0.0"), true);
    check(!stale.files.data.count(file) && stale.proofs == 1, "a stale journal records nothing");
    std::printf("effect replay cost (host fake, 1 package): no journal %.2f ms; first start (records, base read) %.2f ms; unchanged start %.2f ms; new generation %.2f ms\n",
                bare.ms, first.ms, same.ms, next.ms);
}

// Review (registry-writers): the journal lists resources by their key, so only a registry whose entries are each a whole
// resource (items, drops, balance) can be named from it. A recipe is an element of the shared RecipeRegistryResource: its
// recipeGuid is a member, not a resource key, so a package that wrote a resource with that GUID never wrote the recipe,
// and a package that wrote the recipe list cannot be pinned on one recipe. Neither names the recipe; base.journal says so.
std::vector<stage::Env::DataFile> recipe_sections(const Schema& schema) {
    const std::string fast = R"({"registry": {"alter": [{"registry": "recipes", "select": {"id": "game:craft_planks"}, "field": "duration", "op": 1}]}})";
    return stage::read_sections("bigmod", "2.0.0", {{"content/r.json", fast}}, schema);
}
void archive_journal_shared_resources(const std::string& dir) {
    const std::string live = std::string(64, 'a');
    // "other" wrote a resource whose GUID is the recipe's recipeGuid (g(101)); "lists" wrote the recipe list itself (g(100))
    const std::string journal =
        json{{"format", 1}, {"stem", "enshrouded_server"}, {"generation", live}, {"receiptSha256", std::string(64, 'b')}, {"dialect", "shroudforge"},
             {"attempt", "first"}, {"truncated", false},
             {"packages", json::array({{{"id", "other"}, {"version", "1.0.0"}, {"kind", "shroudforge"}, {"contentSha256", std::string(64, '1')},
                                        {"settingsSha256", std::string(64, '2')}, {"truncated", false},
                                        {"changed", json::array({{{"guid", g(101)}, {"typeHash", "01234567"}, {"part", 0}, {"createdBy", nullptr}}})},
                                        {"created", json::array()}, {"contents", json::array()}},
                                       {{"id", "lists"}, {"version", "1.0.0"}, {"kind", "shroudforge"}, {"contentSha256", std::string(64, '3')},
                                        {"settingsSha256", std::string(64, '4')}, {"truncated", false},
                                        {"changed", json::array({{{"guid", g(100)}, {"typeHash", "89abcdef"}, {"part", 0}, {"createdBy", nullptr}}})},
                                        {"created", json::array()}, {"contents", json::array()}}})},
             {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}}}
            .dump();
    TreeView view = world();
    Files files;
    stage::Env e = env_of(&view, &files, dir, &recipe_sections);
    e.writer = "kiln-eml";
    e.archive_journal = [&](std::string* generation, std::string*) -> std::optional<std::string> { return *generation = live, journal; };
    stage::Runner r(std::move(e));
    r.run({});
    r.finish({});
    const json rep = json::parse(files.report);
    const json* duration = nullptr;
    for (const json& f : rep["fields"])
        if (f["id"] == "game:craft_planks" && f["field"] == "duration") duration = &f;
    check(duration != nullptr, "the recipe's duration row: " + rep["fields"].dump());
    for (const json& w : (*duration)["writers"]) check(w["kind"] != "archiveWriter", "no package is named on a recipe: " + duration->dump());
    for (const json& c : rep["conflicts"]) check(c["certainty"] != "named", "no named conflict line on a recipe: " + c.dump());
    check(rep["base"]["journal"]["state"] == "read" && rep["base"]["journal"]["entries"] == 0, "the journal is read and names no entry: " + rep["base"].dump());
    check(rep["base"]["journal"]["text"].get<std::string>().find("recipes") != std::string::npos,
          "base.journal says recipes cannot be named from it: " + rep["base"].dump());
}

// review-registry-loot: lootRules' one entry is the head of the resource the loot registry's entries are elements of (the
// world-wide weights before the items). A journal that lists the resource by its key alone (format 1) does not say whether a
// package wrote the weights or an item's stack sizes, so it names no lootRules field (as loot); one with member paths
// (format 2) names it on the fields its paths reach, never for a write of the items.
std::vector<stage::Env::DataFile> loot_rules_sections(const Schema& schema) {
    const std::string more = R"({"registry": {"alter": [{"registry": "lootRules", "select": {"id": "game:loot"}, "field": "rarityWeights.legendary", "op": {"mul": 4}},
        {"registry": "lootRules", "select": {"id": "game:loot"}, "field": "rarityWeights.common", "op": 10}]}})";
    return stage::read_sections("bigmod", "2.0.0", {{"content/l.json", more}}, schema);
}
void archive_journal_loot_rules_shares_its_resource(const std::string& dir) {
    const std::string live = std::string(64, 'a');
    auto journal = [&](int format, json paths) {
        json changed = {{"guid", kLootItems}, {"typeHash", "0badf00d"}, {"part", 0}, {"createdBy", nullptr}};
        if (format == 2) changed["paths"] = paths;
        return json{{"format", format}, {"stem", "enshrouded_server"}, {"generation", live}, {"receiptSha256", std::string(64, 'b')},
                    {"dialect", format == 2 ? "eml" : "shroudforge"}, {"attempt", "first"}, {"truncated", false},
                    {"packages", json::array({{{"id", "stacks"}, {"version", "1.0.0"}, {"kind", format == 2 ? "eml" : "shroudforge"},
                                               {"contentSha256", format == 2 ? json(nullptr) : json(std::string(64, '1'))},
                                               {"settingsSha256", format == 2 ? json(nullptr) : json(std::string(64, '2'))}, {"truncated", false},
                                               {"changed", json::array({changed})}, {"created", json::array()}, {"contents", json::array()}}})},
                    {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}}}
            .dump();
    };
    auto start = [&](const std::string& text) {
        TreeView view = world();
        Files files;
        stage::Env e = env_of(&view, &files, dir, &loot_rules_sections);
        e.writer = "kiln-eml";
        e.archive_journal = [&](std::string* generation, std::string*) -> std::optional<std::string> { return *generation = live, text; };
        stage::Runner r(std::move(e));
        r.run({});
        r.finish({});
        return json::parse(files.report);
    };
    auto named = [](const json& rep, const std::string& field) {
        for (const json& f : rep["fields"])
            if (f["id"] == "game:loot" && f["field"] == field)
                for (const json& w : f["writers"])
                    if (w["kind"] == "archiveWriter") return true;
        return false;
    };
    const json one = start(journal(1, nullptr));
    check(one["base"]["journal"]["state"] == "read" && !named(one, "rarityWeights.legendary") && !named(one, "rarityWeights.common"),
          "format 1: a package that changed the loot resource is not named on the world-wide weights: " + one["fields"].dump().substr(0, 600));
    check(one["base"]["journal"]["text"].get<std::string>().find("lootRules") != std::string::npos, "base.journal says lootRules cannot be named from it: " + one["base"].dump());
    const json items = start(journal(2, json::array({"items[0].stackSizeMax"})));
    check(!named(items, "rarityWeights.legendary") && !named(items, "rarityWeights.common"), "format 2: a write of an item's stack sizes names no weight");
    const json weights = start(journal(2, json::array({"globalRarityDropRates[4]"})));
    check(named(weights, "rarityWeights.legendary") && !named(weights, "rarityWeights.common"),
          "format 2: a write of the legendary weight names that field only: " + weights["fields"].dump().substr(0, 600));
}

// Review (registry-writers): old_writes marks every entry an old boot document writes (an OldPatch row with no field),
// also where no Kiln field's row covers the path ("[*]" over the recipes, a formula's input): the live drift probe takes a
// change there for Kiln's own patch. Composition skips the marks; an entry no document writes has none.
void old_writes_marks(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &recipe_sections));
    boothook::OldDoc faster;
    faster.mod = "oldmod", faster.key = "faster";
    faster.res = key_of(g(100), "keen::RecipeRegistryResource"), faster.type = "keen::RecipeRegistryResource";
    faster.sets = {{"recipes[*].craftingDuration", {{"mul", 0.5}}}};
    boothook::OldDoc hits;
    hits.mod = "oldmod", hits.key = "hits";
    hits.res = key_of(g(2), "keen::ItemInfo"), hits.type = "keen::ItemInfo";
    hits.sets = {{"damageSetup.dmgMod", 2.0}};
    std::vector<OldWrite> got;
    r.run([&](model::Model& m) { return got = boothook::old_writes({faster, hits}, m); });
    r.finish({});
    auto marked = [&](const std::string& reg, const std::string& id) {
        return std::any_of(got.begin(), got.end(), [&](const OldWrite& w) {
            return w.kind == WriterKind::OldPatch && w.field.registry == reg && w.field.id == id && w.field.field.empty() && w.who.rfind("oldmod/", 0) == 0;
        });
    };
    check(marked("recipes", "game:craft_planks"), "a \"[*]\" document over the recipes marks the recipe");
    check(marked("items", "game:plank"), "a formula input's path marks the item");
    check(!marked("items", "game:material_t1_wood_logs"), "an item no document writes is not marked");
    const json rep = json::parse(files.report);
    for (const json& f : rep["fields"])
        for (const json& w : f["writers"]) check(!(w["kind"] == "oldPatch" && f["field"] == ""), "a mark is never a chain row: " + f.dump());
    check(!rep["fields"].empty() && rep["refused"].empty(), "the recipe edit still composes: " + rep.dump().substr(0, 600));
}

// Review (registry-writers): an old document's element path ("recipes[0]...") names an element of ITS resource. With two
// resources of the registry's type (two recipe lists; the model reads the first one's elements as the registry's entries),
// element 0 of the second list is not the first list's recipe 0: no row of that document lies on game:craft_planks.
void old_writes_element_of_its_resource(const std::string& dir) {
    TreeView view = world();
    json in = {{"itemStack", {{"item", 1001}, {"itemRef", g(1)}, {"count", 1}}}, {"inputItemCategory", {{"category", 0}, {"categoryRef", "none"}, {"count", 0}}}};
    view.add("keen::RecipeRegistryResource", g(110),
             {{"recipes", json::array({{{"debugName", "Craft_Logs"}, {"recipeGuid", g(111)}, {"recipeId", 5002}, {"input", json::array({in})},
                                        {"output", json::array({{{"item", 1001}, {"itemRef", g(1)}, {"count", 1}}})}, {"craftingDuration", 4.0}}})},
              {"inputCategories", json::array()}});
    Files files;
    stage::Runner r(env_of(&view, &files, dir, &recipe_sections));
    boothook::OldDoc slow;
    slow.mod = "oldmod", slow.key = "slow";
    slow.res = key_of(g(110), "keen::RecipeRegistryResource"), slow.type = "keen::RecipeRegistryResource";
    slow.sets = {{"recipes[0].craftingDuration", 9.0}};
    std::vector<OldWrite> got;
    r.run([&](model::Model& m) { return got = boothook::old_writes({slow}, m); });
    r.finish({});
    bool logs = false, planks = false;
    for (const OldWrite& w : got)
        if (w.field.field == "duration") {
            if (w.field.id == "game:craft_logs") logs = true;
            if (w.field.id == "game:craft_planks") planks = true;
        }
    check(!planks, "the second list's recipe 0 is not the first list's: no row on game:craft_planks");
    check(!logs, "the second list's recipes are no registry entries (the first list is read)");
    for (const OldWrite& w : got) check(w.field.id != "game:craft_planks", "nothing of the document is on the other list's recipe: " + w.field.text());
    const json rep = json::parse(files.report);
    for (const json& f : rep["fields"])
        for (const json& w : f["writers"]) check(w["kind"] != "oldPatch", "no old patch row in registry.json: " + f.dump());
}

// R3b: the limits registry's restart fields go to the hook back-end: one BootResource of type kHooksType (no resource), composed
// over the game's values from its code; and they are client-needed boot values of the join's fingerprint
void limits_go_to_the_hooks(const std::string& dir) {
    model::set_hook_values([](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = 16, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    Files files;
    g_stacks = R"({"registry": {"alter": [
        {"registry": "limits", "select": {"id": "game:limits"}, "field": "maxAltars", "op": 24},
        {"registry": "limits", "select": {"id": "game:limits"}, "field": "giftingRange", "op": {"mul": 2}}]}})";
    TreeView v = world();
    stage::Runner r(env_of(&v, &files, dir, &stacks));
    const auto boot = r.run({});
    const stage::BootResource* hooks = nullptr;
    for (const auto& b : boot)
        if (b.type == model::kHooksType) hooks = &b;
    check(hooks && hooks->fields.size() == 2, "one hooks resource with both limits fields: " + std::to_string(boot.size()) + " boot resource(s)");
    std::vector<stage::BootOutcome> outcomes;
    if (hooks)
        for (const auto& f : hooks->fields) {
            const Value v = evaluate(f.rows, f.field.field == "maxAltars" ? Value::integer(16) : Value::number(50), f.spec);
            check(f.field.field == "maxAltars" ? v == Value::integer(24) : v == Value::number(100), f.field.text() + " composes over the game's value: " + v.text_of());
            outcomes.push_back({f.field, true, v, ""});
        }
    r.finish(outcomes);
    const json rep = json::parse(files.report);
    check(rep["refused"].empty(), "nothing refused: " + rep["refused"].dump().substr(0, 400));
    check(field_row(rep, "game:limits", "maxAltars")["result"] == 24 && field_row(rep, "game:limits", "giftingRange")["result"] == 100,
          "registry.json: the values the hooks took");
    check(rep.contains("bootSync") && rep["bootSync"].is_object() && rep["bootSync"].contains("values"),
          "client-needed boot values (limits are clientNeeds): the join fingerprint is published: " + rep.value("bootSync", json()).dump());
    model::set_hook_values(nullptr);
}

// dev.32 review (coordinator decision): More Flame Altars' own hook of the altar check and limits.maxAltars both present:
// a conflict line with an older path in registry.json (and the Conflicts view, which reads it), never a refusal. A line known
// before the start's report is in it; one found later (the mod hooks in its OnLoad, after the stage) writes the report again.
void limits_hook_lines_are_reported(const std::string& dir) {
    model::set_hook_values([](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = 16, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    Files files;
    g_stacks = R"({"registry": {"alter": [{"registry": "limits", "select": {"id": "game:limits"}, "field": "maxAltars", "op": 20}]}})";
    TreeView v = world();
    stage::Runner r(env_of(&v, &files, dir, &stacks));
    const auto boot = r.run({});
    std::vector<stage::BootOutcome> outcomes;
    for (const auto& b : boot)
        if (b.type == model::kHooksType)
            for (const auto& f : b.fields) outcomes.push_back({f.field, true, Value::integer(20), ""});
    const FieldRef ref{"limits", "game:limits", "maxAltars"};
    const std::string mod = r.winner_of(ref);
    check(!mod.empty(), "the registry's writer of limits.maxAltars is named: " + mod);
    Line before;
    before.field = ref, before.kind = LineKind::Overridden, before.winner = "early", before.loser = mod;
    before.text = "limits[game:limits].maxAltars: early hooks the game's altar check too (before the stage)";
    r.set_hook_lines({before});  // found when Kiln's hooks took their values, before the start's report
    r.finish(outcomes);
    json rep = json::parse(files.report);
    auto has = [](const json& rep, const std::string& text) {
        for (const json& c : rep["conflicts"])
            if (c["text"] == text) return true;
        return false;
    };
    check(has(rep, before.text) && rep["counts"]["conflicts"] == 1 && r.counts().conflicts == 1,
          "a line found before the start's report is in it: " + rep["conflicts"].dump());
    // found later: the report is written again with it, after the stage's own lines; the same lines again write nothing new
    Line later;
    later.field = ref, later.kind = LineKind::Overridden, later.winner = mod, later.loser = "more-flame-altars";
    later.text = "limits[game:limits].maxAltars: more-flame-altars hooks the game's altar check too, an older path";
    r.set_hook_lines({later});
    rep = json::parse(files.report);
    bool row_ok = false;
    for (const json& c : rep["conflicts"])
        if (c["text"] == later.text)
            row_ok = c["field"] == "limits[game:limits].maxAltars" && c["registry"] == "limits" && c["id"] == "game:limits" && c["kind"] == "overridden" &&
                     c["winner"] == mod && c["loser"] == "more-flame-altars" && c["certainty"] == "certain";
    check(row_ok && !has(rep, before.text) && rep["counts"]["conflicts"] == 1 && r.counts().conflicts == 1,
          "a line found after the start: the report again, the row as the Conflicts view reads it: " + rep["conflicts"].dump());
    files.report = "(not written again)";
    r.set_hook_lines({later});
    check(files.report == "(not written again)", "the same lines again: no new report");
    r.set_hook_lines({});
    rep = json::parse(files.report);
    check(rep["conflicts"].empty() && rep["counts"]["conflicts"] == 0 && r.counts().conflicts == 0, "the other hook gone: no line");
    model::set_hook_values(nullptr);
}

// review of the per-field note (31.18 wrote one info line per entry without a value: 34,207 at a start with registry content):
// kiln.log at info has one note per field; the entries behind it are in kiln.log at debug level (-1: "log_level": "debug"),
// one line each, so a mod author can still find why one entry has no value
void per_entry_detail_at_debug(const std::string& dir) {
    TreeView view = world();  // its items have no armorSetup: items.armor.blunt has no value in either
    Files files;
    stage::Runner r(env_of(&view, &files, dir, [](const Schema& schema) {
        const std::string a = R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "armor.blunt", "op": 5}]}})";
        return stage::read_sections("bigmod", "2.0.0", {{"content/a.json", a}}, schema);
    }));
    r.run({});
    r.finish({});
    size_t notes = 0, wood = 0, plank = 0;
    std::string said;
    for (const std::string& l : files.log) {
        if (l.find("items.armor.blunt") == std::string::npos) continue;
        said += l + "\n";
        if (l.rfind("0 registry: items.armor.blunt has no value in 2 of 2 entries on this build (the first: ", 0) == 0) ++notes;
        if (l.rfind("-1 registry: items.armor.blunt of game:material_t1_wood_logs: ", 0) == 0) ++wood;
        if (l.rfind("-1 registry: items.armor.blunt of game:plank: ", 0) == 0) ++plank;
    }
    check(notes == 1, "one info note for the field, with the count: " + said);
    check(wood == 1 && plank == 1, "each entry without a value at debug level, once: " + said);
    check(said.find("(each is in kiln.log with \"log_level\": \"debug\")") != std::string::npos, "the note says where the entries are: " + said);
}



// ---- P3x: the plan cache (registry/plan_cache.h) ----
// One start in a data folder that persists across starts (files): its registry.json, its log and its boot writes as text.
struct PlanRun {
    json report;
    std::vector<std::string> log;
    std::string boot;  // every boot resource's fields with their rows
    bool hit = false, miss = false, bypass = false;
    std::string times;
};
struct PlanOpt {
    std::function<std::vector<stage::Env::DataFile>(const Schema&)> data = sections;
    std::vector<boothook::OldDoc> docs = old_patch();
    std::function<void(TreeView&)> view;
    std::function<void(stage::Env&)> env;
    std::string order;                   // Kiln.Host's order (empty: the folders')
    std::string queued;                  // a batch of mod bigmod's submitted before the stage
    bool callback = false;               // a native stage callback of mod late
    int* calls = nullptr;                // counts the callback's alter turns (G2: a kept plan serves it without calling it)
    bool old_key = true;                 // the old documents' identity is given
    // review of G4: bigmod's code uses the registry API (its order row "registry": true), so the start reads the whole base and is
    // keyed; without a registry user, old boot documents beside the data no longer make a whole-base start (a data-only start
    // reads part of the base and takes no plan)
    bool user = true;
};
std::string boot_text(const std::vector<stage::BootResource>& boot) {
    std::string t;
    for (const auto& b : boot) {
        t += kc::guid_text(b.key.guid) + "/" + std::to_string(b.key.type) + " " + b.type + "\n";
        for (const auto& f : b.fields) {
            t += "  " + f.field.text() + " " + f.spec.name + "\n";
            for (const auto& c : f.rows) t += "    " + c.who + " " + c.op.to_json().dump() + " -> " + c.after.to_json().dump() + "\n";
        }
    }
    return t;
}
PlanRun plan_run(Files& files, const std::string& dir, const PlanOpt& o = {}) {
    TreeView view = world();
    if (o.view) o.view(view);
    files.log.clear();
    stage::Env e = env_of(&view, &files, dir, nullptr);
    e.data = o.data;
    e.prepare_live = true;  // as kiln-content.dll: the stage decodes the whole base for the live back-end
    if (o.env) o.env(e);
    stage::Runner r(std::move(e));
    std::string order = o.order;
    if (o.user) {
        json rows = order.empty() ? json::array({{{"mod", "oldmod"}, {"version", "1.0.0"}}, {{"mod", "bigmod"}, {"version", "2.0.0"}},
                                                 {{"mod", "late"}, {"version", "1.0.0"}}})
                                  : json::parse(order);
        for (json& row : rows)
            if (row.value("mod", std::string()) == "bigmod") row["registry"] = true;
        order = rows.dump();
    }
    if (!order.empty()) r.set_order(order);
    if (!o.queued.empty()) {
        uint32_t a = 0, b = 0;
        std::string rep;
        check(r.submit(11, "bigmod", o.queued, &a, &b, &rep) == KILN_OK, "a batch before the stage is queued: " + rep);
    }
    uint64_t h = 0;
    if (o.callback)
        r.subscribe_stage(12, "late", [&r, calls = o.calls](Stage s, const View&) {
            if (s != Stage::Alter) return true;
            if (calls) ++*calls;
            uint32_t a = 0, b = 0;
            std::string rep;
            r.submit(12, "late", R"({"ir":1,"mod":"late","stage":"alter","edits":[{"registry":"items","select":{"id":"game:plank"},"field":"maxStack","op":{"add":1}}]})", &a, &b, &rep);
            return true;
        }, &h);
    const auto docs = o.docs;
    stage::Runner::OldWritesFn old;
    if (!docs.empty()) old = [docs](model::Model& m) { return boothook::old_writes(docs, m); };
    const auto boot = r.run(old, {}, {}, o.old_key && !docs.empty() ? boothook::docs_key(docs, {}) : std::string());
    std::vector<stage::BootOutcome> outcomes;
    for (const auto& b : boot)
        for (const auto& f : b.fields) outcomes.push_back({f.field, true, evaluate(f.rows, Value::integer(55), f.spec), ""});
    r.finish(outcomes);
    PlanRun out;
    out.report = json::parse(files.report);
    out.log = files.log;
    out.boot = boot_text(boot);
    for (const std::string& l : files.log) {
        out.hit = out.hit || l.find("registry: plan cache: this start's inputs have a kept plan") != std::string::npos;
        out.miss = out.miss || l.find("registry: plan cache: no kept plan") != std::string::npos;
        out.bypass = out.bypass || l.find("registry: plan cache: this start composes its edits (") != std::string::npos;
        if (l.find("registry: stage times: ") != std::string::npos) out.times = l;
    }
    return out;
}
std::string plan_line(const PlanRun& r) {
    for (const std::string& l : r.log)
        if (l.find("registry: plan cache: ") != std::string::npos) return l;
    return "(no plan cache line)";
}
size_t plan_files(const Files& files) {
    size_t n = 0;
    for (const auto& [rel, text] : files.data) n += rel.rfind("plan-cache/", 0) == 0 && rel != "plan-cache/index.json";
    return n;
}
// The report of a start without its per-start members (the plan cache must give the same registry.json as composing).
json same_part(json rep) {
    rep.erase("written");
    return rep;
}

std::vector<stage::Env::DataFile> sections_x3(const Schema& schema) {
    auto out = sections(schema);
    auto l = stage::read_sections("late", "1.0.0", {{"content/x.json", R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "field": "maxStack", "op": {"mul": 3}}]}})"}}, schema);
    for (auto& f : out)
        if (f.mod == "late") f = l.at(0);
    return out;
}

void plan_cache_hits_and_gives_the_same_start(const std::string& dir) {
    Files files;
    const PlanRun first = plan_run(files, dir);
    check(first.miss && !first.hit, "the first start composes and keeps its plan: " + plan_line(first));
    check(plan_files(files) == 1 && files.data.count("plan-cache/index.json"), "one plan kept, and the index");
    check(first.times.find("(composed)") != std::string::npos, "the times say it composed: " + first.times);
    const PlanRun second = plan_run(files, dir);
    check(second.hit && !second.miss, "the same inputs: the kept plan: " + plan_line(second));
    check(second.times.find("(base cache)") != std::string::npos && second.times.find("(plan cache)") != std::string::npos,
          "the times say the base came from the base cache and the plan from the plan cache: " + second.times);
    check(same_part(second.report) == same_part(first.report), "the kept plan gives the same registry.json as composing");
    check(second.boot == first.boot && !first.boot.empty(), "and the same boot writes (resource, fields, rows): " + second.boot);
    check(second.report["bootSync"] == first.report["bootSync"], "and the same join part");
    // the start's plan (plans/<hash>.json) is the same plan: a rollback to it finds it
    check(second.report["plan"]["hash"] == first.report["plan"]["hash"], "the plan the start ran on is the same one");
    const PlanRun third = plan_run(files, dir);
    check(third.hit && same_part(third.report) == same_part(first.report), "and again");
}

void plan_cache_misses_on_every_input(const std::string& dir) {
    // each kind of input the composition reads, changed alone: the start composes (never the kept plan), says what differs, and
    // gives what a start without any cache gives
    struct Case {
        const char* name;
        PlanOpt opt;
        const char* differs;  // what the miss names (what_differs), empty: not checked
    };
    auto with = [](std::function<void(PlanOpt&)> f) { PlanOpt o; f(o); return o; };
    std::vector<Case> cases = {
        {"a pack's edit", with([](PlanOpt& o) { o.data = sections_x3; }), "the mods' registry edits"},
        {"the load order", with([](PlanOpt& o) { o.order = R"([{"mod":"late","version":"1.0.0"},{"mod":"bigmod","version":"2.0.0"}])"; }), "the mods' registry edits"},
        {"a mod's version", with([](PlanOpt& o) { o.order = R"([{"mod":"bigmod","version":"2.0.1"},{"mod":"late","version":"1.0.0"}])"; }), "the mods' registry edits"},
        {"a batch before the stage", with([](PlanOpt& o) {
             o.queued = R"({"ir":1,"mod":"bigmod","stage":"alter","edits":[{"registry":"balance","select":{"id":"game:balance"},"field":"levelCap","op":70}]})"; }),
         "the mods' registry edits"},
        {"an old boot document", with([](PlanOpt& o) { o.docs[0].sets[0].second = 56; }), "the older paths' boot documents"},
        // (G2: with a registry user, as the start then reads the whole base; without one and without old documents it is a
        // data-only start, which reads part of the base and composes without the plan cache)
        {"no old boot document", with([](PlanOpt& o) {
             o.docs.clear();
             o.order = R"([{"mod":"bigmod","version":"2.0.0","registry":true},{"mod":"late","version":"1.0.0"}])"; }),
         "the older paths' boot documents"},
        {"the game data", with([](PlanOpt& o) {
             o.view = [](TreeView& v) { v.values[g(2)]["maxStackSize"] = 25; }; }), "the game data the stage read"},
        {"the game data (a new item)", with([](PlanOpt& o) {
             o.view = [](TreeView& v) {
                 v.add("keen::ItemInfo", g(9), {{"itemId", 1009}, {"objectId", g(9)}, {"debugName", "Stone"}, {"maxStackSize", 50}, {"rarity", "Common"},
                                                {"damageSetup", {{"dmgMod", 0.0}, {"speedMod", 1.0}, {"isSet", false}}}, {"itemLevelRange", {{"minLevel", 1}, {"maxLevel", 1}}}});
             }; }), "the game data the stage read"},
        {"the regmap", with([](PlanOpt& o) {
             o.env = [](stage::Env& e) {
                 auto inner = e.regmap;
                 e.regmap = [inner](map::RegMap* rm, std::vector<std::string>* errs) {
                     const bool ok = inner(rm, errs);
                     rm->build.rows["balance.levelCap"] = map::BuildRow::Changed;  // this build no longer proves it
                     return ok;
                 };
             }; }), "the regmap"},
        {"Kiln's build", with([](PlanOpt& o) { o.env = [](stage::Env& e) { e.build = "0.2.0-test+20261127.deadbee"; }; }), "Kiln's build"},
        {"Kiln's version", with([](PlanOpt& o) { o.env = [](stage::Env& e) { e.kiln_version = "0.2.0-test2"; }; }), "Kiln's version"},
        {"the archive writer's packages", with([](PlanOpt& o) {
             o.env = [](stage::Env& e) {
                 e.writer = "kiln-eml";
                 e.archive_journal = [](std::string* generation, std::string*) -> std::optional<std::string> {
                     *generation = std::string(64, 'a');
                     return json{{"format", 1}, {"stem", "enshrouded_server"}, {"generation", std::string(64, 'a')}, {"receiptSha256", std::string(64, 'b')},
                                 {"dialect", "shroudforge"}, {"attempt", "first"}, {"truncated", false},
                                 {"packages", json::array({{{"id", "betterstacks"}, {"version", "1.0.0"}, {"kind", "shroudforge"},
                                                            {"contentSha256", std::string(64, '1')}, {"settingsSha256", std::string(64, '2')}, {"truncated", false},
                                                            {"changed", json::array({{{"guid", g(2)}, {"typeHash", "8c3dbe3d"}, {"part", 0}, {"createdBy", nullptr}}})},
                                                            {"created", json::array()}, {"contents", json::array()}}})},
                                 {"unattributed", {{"truncated", false}, {"changed", json::array()}, {"created", json::array()}, {"contents", json::array()}}}}
                         .dump();
                 };
             }; }), "the archive writer's packages named on the game data"},
    };
    for (const Case& c : cases) {
        Files files;
        const PlanRun kept = plan_run(files, dir);
        check(kept.miss, std::string(c.name) + ": the first start keeps its plan");
        Files fresh;  // the same changed start without any cache: what it must give
        // a start that records an archive-writer package's effect (effect replay) composes once; the next one is keyed
        PlanRun want = plan_run(fresh, dir, c.opt);
        if (want.bypass) want = plan_run(fresh, dir, c.opt);
        PlanRun got = plan_run(files, dir, c.opt);
        if (got.bypass) got = plan_run(files, dir, c.opt);
        check(got.miss && !got.hit, std::string(c.name) + " changed: the kept plan is not taken: " + plan_line(got));
        if (*c.differs) check(plan_line(got).find(c.differs) != std::string::npos, std::string(c.name) + ": the miss names it: " + plan_line(got));
        check(same_part(got.report) == same_part(want.report), std::string(c.name) + ": the start gives what composing gives");
        check(got.boot == want.boot, std::string(c.name) + ": the same boot writes as composing");
        const PlanRun again = plan_run(files, dir, c.opt);
        check(again.hit && same_part(again.report) == same_part(want.report), std::string(c.name) + ": its own plan is kept and taken next time");
        const PlanRun back = plan_run(files, dir);
        check(back.hit && same_part(back.report) == same_part(kept.report), std::string(c.name) + ": back to the first inputs: their plan, still kept");
    }
}

// G2 (DESIGN 3.3, review-p3x "round 3's SDK generation has to go into the key"): each mod's generation is a composition input.
// The same mods, edits and order with one mod built for the Gate compose otherwise (its rows stack above code): never the plan
// of the start that had it as generation 0.
void plan_cache_keys_each_mods_generation(const std::string& dir) {
    // bigmod's code uses the registry API: the stage reads the whole base (a data-only start reads part of it and is not keyed)
    const std::string gen0 = R"([{"mod":"bigmod","version":"2.0.0","registry":true},{"mod":"late","version":"1.0.0"}])";
    const std::string gen1 = R"([{"mod":"bigmod","version":"2.0.0","registry":true},{"mod":"late","version":"1.0.0","gate":1}])";
    PlanOpt o0, o1;
    o0.order = gen0;
    o1.order = gen1;
    Files files;
    const PlanRun first = plan_run(files, dir, o0);
    check(first.miss, "generation 0: the first start keeps its plan: " + plan_line(first));
    const PlanRun again0 = plan_run(files, dir, o0);
    check(again0.hit, "the same order again: its plan: " + plan_line(again0));
    Files fresh;
    const PlanRun want = plan_run(fresh, dir, o1);
    const PlanRun got = plan_run(files, dir, o1);
    check(got.miss && !got.hit, "mod late built for the Gate: the generation-0 plan is not taken: " + plan_line(got));
    check(plan_line(got).find("generations") != std::string::npos, "the miss names the mods' generations: " + plan_line(got));
    check(same_part(got.report) == same_part(want.report) && got.boot == want.boot, "the start gives what composing gives");
    check(plan_run(files, dir, o1).hit, "its own plan next time");
    const PlanRun back = plan_run(files, dir, o0);
    check(back.hit && same_part(back.report) == same_part(first.report), "generation 0 again: the first plan, still kept");
}

// Start speed (owner 11-27): a GameStart stage callback of a mod built for the Gate whose code and inputs fingerprint Kiln.Host
// gives (the order row's "inputs") is keyed by it: a start with the same fingerprint and every other input the same takes the
// kept plan, with the callback's recorded turns, and does not call it. Without a fingerprint, or for a build older than the Gate
// (its callback may read anything, as today), the callback runs at every start.
void plan_cache_serves_gamestart_callbacks(const std::string& dir) {
    auto order = [](const std::string& late) { return R"([{"mod":"bigmod","version":"2.0.0"},{"mod":"late","version":"1.0.0")" + late + "}]"; };
    const std::string fp(64, 'a'), fp2(64, 'b');
    int calls = 0;
    PlanOpt o;
    o.callback = true;
    o.calls = &calls;
    o.order = order(R"(,"gate":1,"inputs":")" + fp + "\"");
    Files files;
    const PlanRun first = plan_run(files, dir, o);
    check(first.miss && !first.bypass, "a fingerprinted callback's start is keyed and keeps its plan: " + plan_line(first));
    check(calls == 1, "the callback ran: " + std::to_string(calls));
    const PlanRun second = plan_run(files, dir, o);
    check(second.hit, "the same fingerprint and inputs: the kept plan: " + plan_line(second));
    check(calls == 1, "the callback is not called on a hit: " + std::to_string(calls));
    check(same_part(second.report) == same_part(first.report), "the kept plan gives the same registry.json (the callback's edit in it)");
    check(second.boot == first.boot, "and the same boot writes: " + second.boot);
    check(second.report.dump().find("\"late\"") != std::string::npos, "registry.json has the callback's edit (items.maxStack is live, no boot row)");
    bool said = false;
    for (const std::string& l : second.log) said = said || (l.find("registry: plan cache: ") != std::string::npos && l.find("late") != std::string::npos &&
                                                            l.find("not called") != std::string::npos);
    check(said, "kiln.log names the callback the plan served");
    // the start's plan (plans/<hash>.json, what the live back-end and a rollback start from) holds the callback's turn
    const std::string hash = second.report["plan"]["hash"].get<std::string>();
    const json plan = json::parse(files.data["plans/" + hash + ".json"]);
    bool turn = false;
    for (const json& m : plan["inputs"])
        if (m["mod"] == "late")
            for (const json& b : m["batches"]) turn = turn || b.dump().find("\"add\":1") != std::string::npos;
    check(turn, "the plan the start ran on holds the callback's turn: " + plan["inputs"].dump().substr(0, 400));
    o.order = order(R"(,"gate":1,"inputs":")" + fp2 + "\"");
    const PlanRun changed = plan_run(files, dir, o);
    check(changed.miss && calls == 2, "another fingerprint (its code, data or configuration changed): it composes and the callback runs: " + plan_line(changed));
    check(plan_line(changed).find("stage callbacks") != std::string::npos, "the miss names the callbacks' code and inputs: " + plan_line(changed));
    o.order = order(R"(,"gate":1)");
    const PlanRun none = plan_run(files, dir, o);
    check(none.bypass && calls == 3 && plan_line(none).find("fingerprint") != std::string::npos, "no fingerprint: the callback runs: " + plan_line(none));
    o.order = order(R"(,"inputs":")" + fp + "\"");
    const PlanRun old = plan_run(files, dir, o);
    check(old.bypass && calls == 4 && plan_line(old).find("older than the Gate") != std::string::npos,
          "a build older than the Gate: its callback runs at every start, as today: " + plan_line(old));
}

// Review of G2: a kept plan serves a GameStart callback only for the mods and versions it was kept with. A callback's edits may
// depend on which other mods are there (a compat mod adds recipes when Busy Hands is installed); a mod without registry content is
// no composition input of its own, so the load order (every mod and version Kiln.Host loads) is a key part when a callback is keyed.
void plan_cache_keys_the_load_order_for_callbacks(const std::string& dir) {
    const std::string fp(64, 'a');
    auto order = [&](const std::string& extra) {
        return R"([{"mod":"bigmod","version":"2.0.0"},{"mod":"late","version":"1.0.0","gate":1,"inputs":")" + fp + "\"}" + extra + "]";
    };
    int calls = 0;
    PlanOpt o;
    o.callback = true;
    o.calls = &calls;
    o.order = order("");
    Files files;
    const PlanRun first = plan_run(files, dir, o);
    check(first.miss && calls == 1, "the first start composes and keeps its plan: " + plan_line(first));
    check(plan_run(files, dir, o).hit && calls == 1, "the same mods: the kept plan, the callback not called");
    o.order = order(R"(,{"mod":"busy-hands","version":"0.2.8"})");
    const PlanRun added = plan_run(files, dir, o);
    check(added.miss && !added.hit && calls == 2, "another mod installed (no registry content of its own): the callback runs again: " + plan_line(added));
    check(plan_run(files, dir, o).hit && calls == 2, "and that set's own plan next time");
    o.order = order(R"(,{"mod":"busy-hands","version":"0.2.9"})");
    const PlanRun updated = plan_run(files, dir, o);
    check(updated.miss && calls == 3, "that mod updated: the callback runs again: " + plan_line(updated));
    // without a keyed callback the load order is no key part (P3x's keys stay as they were: data edits compose the same)
    PlanOpt d;
    d.order = R"([{"mod":"bigmod","version":"2.0.0","registry":true}])";
    Files f2;
    check(plan_run(f2, dir, d).miss, "no callback: the first start keeps its plan");
    d.order = R"([{"mod":"bigmod","version":"2.0.0","registry":true},{"mod":"busy-hands","version":"0.2.8"}])";
    const PlanRun data = plan_run(f2, dir, d);
    check(data.hit, "no callback: a mod without registry content does not move the key: " + plan_line(data));
}

void plan_cache_never_trusts_a_damaged_entry(const std::string& dir) {
    Files files;
    const PlanRun first = plan_run(files, dir);
    std::string rel;
    for (const auto& [k, v] : files.data)
        if (k.rfind("plan-cache/", 0) == 0 && k != "plan-cache/index.json") rel = k;
    check(!rel.empty(), "the kept plan's file");
    const std::string good = files.data[rel];
    auto damaged = [&](const std::string& how, std::string text) {
        files.data[rel] = std::move(text);
        const PlanRun r = plan_run(files, dir);
        check(!r.hit && same_part(r.report) == same_part(first.report), how + ": ignored, the start composes and gives the same: " + plan_line(r));
        bool said = false;
        for (const std::string& l : r.log) said = said || (l.rfind("1 registry: plan cache: ", 0) == 0 && l.find("is ignored") != std::string::npos);
        check(said, how + ": a warning names the file and why");
        check(files.data[rel] == good, how + ": the plan is kept again, whole");
        check(plan_run(files, dir).hit, how + ": and taken by the next start");
    };
    damaged("cut short", good.substr(0, good.size() / 2));
    damaged("not JSON", "\x01\x02 not a plan");
    // an entry is its header line (format, key, parts, the digest and length of the plan's text), then the plan's text
    const size_t nl = good.find('\n');
    check(nl != std::string::npos, "an entry is a header line and the plan");
    const json header = json::parse(good.substr(0, nl));
    const json plan = json::parse(good.substr(nl + 1));
    auto entry_of = [](json h, const std::string& text, bool recheck) {
        if (recheck) h["check"] = kiln::boot_gd::hex_of(kiln::boot_gd::sha256(text)), h["bytes"] = text.size();
        return h.dump() + "\n" + text;
    };
    {
        json pl = plan;  // a value changed after Kiln wrote it: the digest no longer matches
        pl["result"]["fields"][0][1]["r"] = {{"i", 999}};
        damaged("a value changed", entry_of(header, pl.dump(), false));
    }
    {
        json h = header;  // a well-formed entry of another key under this key's name
        h["key"] = std::string(64, 'f');
        damaged("another start's plan", entry_of(h, good.substr(nl + 1), false));
    }
    {
        json pl = plan;  // the digest made to match, but a member of another type: never half read
        pl["result"]["fields"][0][1]["c"] = "rows";
        damaged("a member of another type", entry_of(header, pl.dump(), true));
    }
    {
        json pl = plan;  // the digest made to match, a chain row naming a row its chain does not have
        pl["result"]["fields"][0][1]["s"] = json::array({7, -1, -1, -1});
        damaged("a summary past its chain", entry_of(header, pl.dump(), true));
    }
    files.data["plan-cache/index.json"] = "{ damaged";
    check(plan_run(files, dir).hit, "a damaged index loses nothing: the plan is found by its key");
}

// review-p3x: a header or index that is JSON with a member of another type (a hand edit, another tool's file) is damaged like
// any other: ignored with a warning, never thrown out of the stage (resources-ready has no handler: the start would end there)
void plan_cache_header_of_another_type(const std::string& dir) {
    Files files;
    const PlanRun first = plan_run(files, dir);
    std::string rel;
    for (const auto& [k, v] : files.data)
        if (k.rfind("plan-cache/", 0) == 0 && k != "plan-cache/index.json") rel = k;
    check(!rel.empty(), "the kept plan's file");
    const std::string good = files.data[rel];
    const size_t nl = good.find('\n');
    const json header = json::parse(good.substr(0, nl));
    auto start = [&](const std::string& how) {
        PlanRun r;
        try {
            r = plan_run(files, dir);
        } catch (const std::runtime_error&) {
            throw;  // a check of plan_run
        } catch (const std::exception& e) {
            check(false, how + ": the stage threw (" + e.what() + ")");
        }
        return r;
    };
    for (const auto& [member, value] : std::vector<std::pair<std::string, json>>{{"format", 1}, {"key", 7}, {"format", nullptr}, {"key", json::array()}}) {
        json h = header;
        h[member] = value;
        files.data[rel] = h.dump() + good.substr(nl);
        const std::string how = "the header's " + member + " is " + value.dump();
        const PlanRun r = start(how);
        check(!r.hit && same_part(r.report) == same_part(first.report), how + ": ignored, the start composes and gives the same: " + plan_line(r));
        bool said = false;
        for (const std::string& l : r.log) said = said || (l.rfind("1 registry: plan cache: ", 0) == 0 && l.find("is ignored") != std::string::npos);
        check(said, how + ": a warning names the file and why");
        check(files.data[rel] == good, how + ": the plan is kept again, whole");
    }
    // the index: read at a miss (what differs), after a start keeps its plan and after a hit
    for (const json& idx : {json{{"format", 1}, {"kept", json::array()}}, json{{"format", "kiln-plan-cache 1"}, {"kept", json::array({{{"key", std::string(64, 'a')}, {"bytes", 1}, {"parts", 5}}})}}}) {
        files.data["plan-cache/index.json"] = idx.dump();
        files.data.erase(rel);  // a miss: the index is read for what differs
        const std::string how = "the index " + idx.dump();
        const PlanRun miss = start(how + " at a miss");
        check(miss.miss && same_part(miss.report) == same_part(first.report), how + ": the start composes: " + plan_line(miss));
        check(files.data.count(rel) && files.data[rel] == good, how + ": its plan is kept");
        files.data["plan-cache/index.json"] = idx.dump();
        const PlanRun hit = start(how + " at a hit");
        check(hit.hit, how + ": a damaged index loses no plan: " + plan_line(hit));
        check(plan_cache::read_index(files.data["plan-cache/index.json"]).size() >= 1, how + ": the index is written again");
    }
}

// review-p3x: a hooks registry's base (limits: the game's own value Kiln reads from its code, limits.h) is no resource the base's
// digest covers. A start whose code value differs (another sigdb, the exe's code read another way) never takes a plan composed
// over the old one: its chain's base and a relative edit's result are the start's own.
void plan_cache_keys_the_hook_values(const std::string& dir) {
    int altars = 16;
    model::set_hook_values([&altars](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = altars, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    PlanOpt o;
    o.data = [](const Schema& schema) {
        return stage::read_sections("bigmod", "2.0.0", {{"content/b.json", R"({"registry": {"alter": [
            {"registry": "limits", "select": {"id": "game:limits"}, "field": "maxAltars", "op": {"mul": 2}}]}})"}}, schema);
    };
    auto altars_of = [](const PlanRun& r) {
        for (const json& f : r.report.value("fields", json::array()))
            if (f.value("registry", "") == "limits" && f.value("field", "") == "maxAltars") return f["base"].value("value", json());
        return json();
    };
    Files files;
    const PlanRun first = plan_run(files, dir, o);
    check(first.miss && altars_of(first) == 16 && first.boot.find("-> 32") != std::string::npos,
          "the game's 16 altars, doubled: " + altars_of(first).dump() + " " + first.boot + plan_line(first));
    check(plan_run(files, dir, o).hit, "the same start takes its kept plan");
    altars = 20;
    for (auto it = files.data.begin(); it != files.data.end();)  // the base decoded again (its cache gone: a support step, a damaged file)
        it = it->first.rfind("cache/", 0) == 0 ? files.data.erase(it) : std::next(it);
    Files fresh;
    const PlanRun want = plan_run(fresh, dir, o);
    check(altars_of(want) == 20 && want.boot.find("-> 40") != std::string::npos, "composed over the game's 20: " + altars_of(want).dump() + " " + want.boot);
    const PlanRun got = plan_run(files, dir, o);
    check(!got.hit, "another value of the game's code: the kept plan is not taken: " + plan_line(got));
    check(same_part(got.report) == same_part(want.report) && got.boot == want.boot, "the start gives what composing gives: " + altars_of(got).dump());
    model::set_hook_values(nullptr);
}

// review-p3x: the regmap's part of the key (stage.cpp regmap_digest, also the base cache's family) holds every member the model
// reads to list a registry's entries: which templates are creatures (withComponent), which member names a station (keyMember).
// Another value of one lists other entries over the same resources: neither the base cache nor a kept plan may stand in.
void plan_cache_keys_every_entry_source_member(const std::string& dir) {
    auto with_map = [](std::function<void(map::RegMap&)> f) {
        PlanOpt o;
        o.env = [f](stage::Env& e) {
            auto inner = e.regmap;
            e.regmap = [inner, f](map::RegMap* rm, std::vector<std::string>* errs) {
                const bool ok = inner(rm, errs);
                f(*rm);
                return ok;
            };
        };
        return o;
    };
    const std::vector<std::pair<std::string, PlanOpt>> cases = {
        {"creatures' withComponent", with_map([](map::RegMap& rm) { rm.registries["creatures"].entries.with_component.push_back("keen::ecs::DefaultInventoryComponent"); })},
        {"stations' keyMember", with_map([](map::RegMap& rm) { rm.registries["stations"].entries.key_member = "otherItemId"; })},
        {"regmap/common's digest without a build record", with_map([](map::RegMap& rm) {
             rm.has_build = false;
             rm.common_digest = std::string(64, 'c');
         })},
        // TM2 (P3x x R2c): a row's programs (buffs.tick.interval: the config id per buff program) decide what the base reads,
        // and a list row's resize what the boot back-end writes; neither was in the digest
        {"buffs.tick.interval's programs", with_map([](map::RegMap& rm) {
             rm.registries["buffs"].rows["tick.interval"].programs["00000000-0000-0000-0000-000000000001"] = "0x12345678";
         })},
        {"a list row's resize", with_map([](map::RegMap& rm) {
             map::Row& r = rm.registries["world"].rows["noBuildZones"];
             r.resize = !r.resize;
         })},
    };
    for (const auto& [name, opt] : cases) {
        Files files;
        PlanOpt before = opt;
        if (name.find("without a build record") != std::string::npos)
            before = with_map([](map::RegMap& rm) { rm.has_build = false; });  // the same start before regmap/common changed
        else
            before = PlanOpt{};
        check(plan_run(files, dir, before).miss, name + ": the first start keeps its plan");
        check(plan_run(files, dir, before).hit, name + ": and takes it again");
        const PlanRun got = plan_run(files, dir, opt);
        check(!got.hit, name + " changed: the kept plan is not taken: " + plan_line(got));
        bool base_cache = false;
        for (const std::string& l : got.log) base_cache = base_cache || l.find("the cache holds") != std::string::npos;
        check(!base_cache, name + " changed: the base is not the cached one either");
    }
}

void plan_cache_is_bounded(const std::string& dir) {
    Files files;
    files.data["plan-cache/stray.json"] = "{}";  // a file no index names (another Kiln's, a lost index)
    for (int i = 0; i < 12; ++i) {
        PlanOpt o;
        o.queued = R"({"ir":1,"mod":"bigmod","stage":"alter","edits":[{"registry":"balance","select":{"id":"game:balance"},"field":"levelCap","op":)" +
                   std::to_string(60 + i) + "}]}";
        check(plan_run(files, dir, o).miss, "start " + std::to_string(i) + " keeps its own plan");
    }
    check(plan_files(files) == plan_cache::kKeep, "at most kKeep plans: " + std::to_string(plan_files(files)));
    check(!files.data.count("plan-cache/stray.json"), "a file no index names goes");
    const json idx = json::parse(files.data["plan-cache/index.json"]);
    check(idx["kept"].size() == plan_cache::kKeep, "the index lists the kept plans");
    // the newest are kept: the last start's inputs hit, the first's miss
    PlanOpt last;
    last.queued = R"({"ir":1,"mod":"bigmod","stage":"alter","edits":[{"registry":"balance","select":{"id":"game:balance"},"field":"levelCap","op":71}]})";
    check(plan_run(files, dir, last).hit, "the newest plan is kept");
    PlanOpt oldest;
    oldest.queued = R"({"ir":1,"mod":"bigmod","stage":"alter","edits":[{"registry":"balance","select":{"id":"game:balance"},"field":"levelCap","op":60}]})";
    check(plan_run(files, dir, oldest).miss, "the oldest went");
    // the pruning rule itself: newest first, within the bytes, and one plan over half the bytes is never kept
    std::vector<plan_cache::Kept> kept, now;
    std::vector<std::string> gone;
    for (int i = 0; i < 3; ++i) kept.push_back({std::string(63, 'a') + char('0' + i), json::object(), plan_cache::kMaxBytes / 3});
    plan_cache::keep(kept, {std::string(64, 'b'), json::object(), plan_cache::kMaxBytes / 3}, &now, &gone);
    check(now.size() == 3 && now[0].key == std::string(64, 'b') && gone.size() == 1 && gone[0] == kept[2].key, "within kMaxBytes: the oldest goes");
    plan_cache::keep(kept, {std::string(64, 'c'), json::object(), plan_cache::kMaxBytes / 2 + 1}, &now, &gone);
    check(now.size() == 3 && gone.size() == 1 && gone[0] == std::string(64, 'c'), "a plan over half the limit is not kept");
}

void plan_cache_bypasses_what_it_cannot_key(const std::string& dir) {
    struct Case {
        const char* name;
        std::function<void(Files&, PlanOpt&)> setup;
        const char* why;
    };
    const std::vector<Case> cases = {
        {"plan-cache.off", [](Files& f, PlanOpt&) { f.data["plan-cache.off"] = ""; }, "plan-cache.off"},
        {"a rollback request", [](Files& f, PlanOpt&) { f.data["rollback.json"] = R"({"format": 1, "plan": ")" + std::string(64, 'e') + "\"}"; }, "rollback request"},
        {"a stage callback", [](Files&, PlanOpt& o) { o.callback = true; }, "stage callback"},
        {"old paths without an identity", [](Files&, PlanOpt& o) { o.old_key = false; }, "no identity"},
        {"a raw member edit", [](Files&, PlanOpt& o) {
             o.data = [](const Schema& schema) {
                 return stage::read_sections("bigmod", "2.0.0", {{"content/b.json",
                     R"({"registry": {"alter": [{"registry": "items", "select": {"id": "game:plank"}, "raw": {"damageSetup.dmgMod": 1.5}}]}})"}}, schema);
             }; }, "raw member paths"},
    };
    for (const Case& c : cases) {
        Files files;
        PlanOpt o;
        c.setup(files, o);
        Files plain;  // the same start in a folder that never kept a plan, for comparison
        PlanOpt po = o;
        c.setup(plain, po);
        const PlanRun want = plan_run(plain, dir, po);
        const PlanRun first = plan_run(files, dir, o);
        const PlanRun second = plan_run(files, dir, o);
        check(first.bypass && second.bypass && !second.hit && plan_line(second).find(c.why) != std::string::npos,
              std::string(c.name) + ": the start composes and says why: " + plan_line(second));
        check(plan_files(files) == 0, std::string(c.name) + ": no plan is kept");
        check(same_part(second.report) == same_part(want.report), std::string(c.name) + ": as before");
    }
    {  // review of G4: data beside old boot documents with no registry user is a data-only start once the build's id table is
       // there (the build's first start lists every registry for it): part of the base, no plan
        Files f;
        PlanOpt po;
        po.user = false;
        plan_run(f, dir, po);
        const PlanRun s = plan_run(f, dir, po);
        check(s.bypass && !s.hit && plan_line(s).find("read only part of the game data") != std::string::npos,
              "no registry user beside old documents: a data-only start, it composes and says why: " + plan_line(s));
    }
    // a start whose base the stage could not read has no plan to key
    Files files;
    PlanOpt o;
    o.env = [](stage::Env& e) { e.source = [](std::string* why) -> std::unique_ptr<model::Source> { *why = "test: no base"; return nullptr; }; };
    plan_run(files, dir, o);
    check(plan_files(files) == 0, "no base: no plan kept");
}

// The plan's own round trip, every kind of member: a composed result with element rows, entry adds and removals, lines and
// refusals comes back equal (a hit's result is the composed one, field for field).
void plan_cache_round_trip(const std::string& dir) {
    TreeView view = world();
    Files files;
    stage::Env e = env_of(&view, &files, dir, nullptr);
    e.prepare_live = true;
    e.entry_support = [](const std::string&, bool, std::string*) { return true; };
    e.data = [](const Schema& schema) {
        return stage::read_sections("bigmod", "2.0.0", {{"content/b.json", R"({"registry": {
            "add": [{"registry": "items", "entry": "add", "id": "bigmod:stone", "like": "game:plank", "fields": {"maxStack": 30}}],
            "alter": [
              {"registry": "recipes", "select": {"id": "game:craft_planks"}, "field": "inputs[0].count", "op": {"mul": 2}},
              {"registry": "balance", "select": {"id": "game:balance"}, "field": "levelCap", "op": 60},
              {"registry": "items", "select": "game:*", "field": "maxStack", "op": {"mul": 2, "max": 9999}},
              {"registry": "items", "select": {"id": "game:nothing_here"}, "field": "maxStack", "op": 5}]}})"}}, schema);
    };
    stage::Runner r(std::move(e));
    const auto docs = old_patch();
    r.run([&](model::Model& m) { return boothook::old_writes(docs, m); }, {}, {}, boothook::docs_key(docs, {}));
    std::string kept;
    for (const auto& [k, v] : files.data)
        if (k.rfind("plan-cache/", 0) == 0 && k != "plan-cache/index.json") kept = v;
    check(!kept.empty(), "the plan is kept");
    const json j = {{"plan", json::parse(kept.substr(kept.find('\n') + 1))}};
    plan_cache::Plan p;
    std::string why;
    check(plan_cache::plan_in(j["plan"], generated_schema(), &p, &why), "the plan reads back: " + why);
    check(plan_cache::plan_json(p) == j["plan"], "and writes the same JSON again (no member lost)");
    // default members are left out of the text (a plan of thousands of fields is read at every start that takes it)
    const std::string body = kept.substr(kept.find('\n') + 1);
    for (const char* member : {"\"af\"", "\"si\"", "\"raw\"", "\"x\"", "\"lv\"", "\"es\":null", "\"mul\":null"})
        check(body.find(member) == std::string::npos, std::string("a default member is left out: ") + member);
    bool element = false, added = false, line = false;
    for (const auto& [ref, fo] : p.result.fields)
        for (const auto& c : fo.chain) element = element || (c.element.on && c.element_spec && c.element_spec->name == "inputs[0].count");
    added = !p.result.added.empty() && p.result.definitions.count({"items", "bigmod:stone"});
    line = !p.result.lines.empty();
    check(element && added && line && !p.old.empty() && !p.places.empty(), "element rows with their spec, entry adds, lines, old rows, places: " +
                                                                              j["plan"].dump().substr(0, 600));
}

// Review of G2: a kept plan's rows keep their generation and a "base": "game" row its game value. A hit takes the plan's result
// and the live back-end binds each row by its generation (the registry band or the stack band) and evaluates a "base": "game" row
// on the value the stage saw; the plan's text had neither, so a cached start put a mod built for the Gate's rows in the old
// stack (the lab: wood logs 1000 under BigStacks' code instead of the new mod's 500) and computed its "base": "game" op on the
// value beneath.
void plan_cache_keeps_each_rows_generation_and_game_base(const std::string&) {
    plan_cache::Plan p;
    FieldOutcome fo;
    fo.base = Value::integer(250);
    ChainRow old;
    old.kind = WriterKind::Registry, old.mod = old.who = "oldmod", old.op.set = true, old.op.value = Value::integer(2000), old.after = Value::integer(2000);
    ChainRow fresh;
    fresh.kind = WriterKind::Registry, fresh.mod = fresh.who = "newmod", fresh.generation = 1;
    fresh.op.mul = 4, fresh.op.base_game = true, fresh.game_base = Value::integer(250), fresh.after = Value::integer(1000);
    fo.chain = {old, fresh};
    fo.result = Value::integer(1000);
    fo.winner = "newmod";
    p.result.fields[{"items", "game:plank", "maxStack"}] = fo;
    const json text = plan_cache::plan_json(p);
    plan_cache::Plan back;
    std::string why;
    check(plan_cache::plan_in(text, generated_schema(), &back, &why), "the plan reads back: " + why);
    const auto it = back.result.fields.find({"items", "game:plank", "maxStack"});
    check(it != back.result.fields.end() && it->second.chain.size() == 2, "both rows come back");
    if (it == back.result.fields.end() || it->second.chain.size() != 2) return;
    const ChainRow& a = it->second.chain[0];
    const ChainRow& b = it->second.chain[1];
    check(a.generation == 0 && b.generation == 1, "each row keeps its generation (the stack band for the new mod's): " + text.dump().substr(0, 400));
    check(b.op.base_game && b.game_base.kind != Value::None && b.game_base.as_double() == 250, "the base-game row keeps the game value it computed on");
    check(a.game_base.kind == Value::None, "a row without it has none");
    const std::string body = text.dump();
    check(body.find("\"g\":0") == std::string::npos, "generation 0 is left out of the text (the default)");
}

// base3 (R2d x P3x): a kept plan keeps a raw map key's chain as composing gave it: the key's own spec (its kind on the entry: the
// back-ends type the chain with it, registry.json's "applies" reads it) and each row's and line's raw map key (registry.json
// "rawMap"). Without them a start that took a kept plan named a buff's config a restart field and dropped every rawMap.
void plan_cache_keeps_a_raw_map_keys_chain(const std::string&) {
    plan_cache::Plan p;
    FieldOutcome own;  // a config only the raw map names: the key's own chain, typed by its kind on the entry
    own.base = Value::number(2.0);
    ChainRow a;
    a.kind = WriterKind::Registry, a.mod = a.who = "a", a.op.mul = 2, a.after = Value::number(4.0);
    own.chain = {a};
    own.result = Value::number(4.0), own.winner = "a";
    own.raw_spec = std::make_shared<const FieldSpec>(kc::registry::map_key_spec("configs.0x33333333", "enum", {"low", "high"}, kc::registry::Applies::Now));
    p.result.fields[{"buffs", "game:buff_burn", "configs.0x33333333"}] = own;
    FieldOutcome named;  // a named field another mod wrote as the raw map key that is its place on this entry
    named.base = Value::number(1.0);
    ChainRow b;
    b.kind = WriterKind::Registry, b.mod = b.who = "b", b.op.set = true, b.op.value = Value::number(0.5), b.after = Value::number(0.5);
    b.raw_map = "configs.0x765574f2";
    named.chain = {b};
    named.result = Value::number(0.5), named.winner = "b";
    p.result.fields[{"buffs", "game:buff_burn", "tick.interval"}] = named;
    Line l;
    l.kind = LineKind::Overridden, l.field = {"buffs", "game:buff_burn", "tick.interval"}, l.winner = "b", l.loser = "a", l.text = "x";
    l.raw_map = "configs.0x765574f2";
    p.result.lines.push_back(l);
    const json text = plan_cache::plan_json(p);
    plan_cache::Plan back;
    std::string why;
    check(plan_cache::plan_in(text, generated_schema(), &back, &why), "the plan reads back: " + why);
    const auto o = back.result.fields.find({"buffs", "game:buff_burn", "configs.0x33333333"});
    const auto n = back.result.fields.find({"buffs", "game:buff_burn", "tick.interval"});
    check(o != back.result.fields.end() && n != back.result.fields.end(), "both chains come back");
    if (o == back.result.fields.end() || n == back.result.fields.end()) return;
    const FieldSpec* ks = o->second.raw_spec.get();
    check(ks && ks->name == "configs.0x33333333" && ks->type == kc::registry::FieldType::Enum && ks->applies == kc::registry::Applies::Now &&
              ks->ops == kc::registry::FieldOps::Set && ks->enum_values == std::vector<std::string>{"low", "high"},
          "the key's own chain keeps its spec (kind enum, applies now): " + text.dump().substr(0, 600));
    check(!n->second.raw_spec, "a named field's chain has none (the schema's spec is its)");
    check(n->second.chain.size() == 1 && n->second.chain[0].raw_map == "configs.0x765574f2", "the row keeps the raw map key it was written as");
    check(back.result.lines.size() == 1 && back.result.lines[0].raw_map == "configs.0x765574f2", "the line keeps the raw map key it names");
    check(plan_cache::plan_json(back) == text, "and the plan writes the same JSON again");
    const std::string body = text.dump();
    check(body.find("\"rm\":\"\"") == std::string::npos, "an empty raw map key is left out of the text (the default)");
}

// review-base3 (P3x, named open in base3's report): a kept plan keeps a raw member's own chain ("raw:<path>": an old path's write
// of a member no Kiln field covers, an old gamedata section's creature member) as composing gave it: the path as first written
// (FieldOutcome::raw, registry.json's "field") and the member's spec on this build (raw_spec: its type, read-only, applies; the
// live back-end and registry.json's "applies" read it). The plan's text kept a raw map key's spec only, so a start that took a
// kept plan named such a member of a live registry a restart field, where the start that composed it said now.
void plan_cache_keeps_a_raw_members_chain(const std::string&) {
    plan_cache::Plan p;
    FieldOutcome fo;
    fo.base = Value::number(14.0);
    ChainRow old;
    old.kind = WriterKind::OldPack, old.mod = "oldmod", old.who = "oldmod: content/creatures.json", old.op.set = true;
    old.op.value = Value::number(27.0), old.after = Value::number(27.0);
    fo.chain = {old};
    fo.result = Value::number(27.0), fo.winner = "oldmod";
    fo.raw = "Enemy01BehaviorState.combatCommitmentSetup.view.range";
    FieldSpec member;
    member.name = fo.raw, member.type = kc::registry::FieldType::Float, member.applies = kc::registry::Applies::Now;
    fo.raw_spec = std::make_shared<const FieldSpec>(member);
    const FieldRef ref{"creatures", "game:enemy_vukah_melee", "raw:enemy01behaviorstate.combatcommitmentsetup.view.range"};
    p.result.fields[ref] = fo;
    const json text = plan_cache::plan_json(p);
    plan_cache::Plan back;
    std::string why;
    check(plan_cache::plan_in(text, generated_schema(), &back, &why), "the plan reads back: " + why);
    const auto it = back.result.fields.find(ref);
    check(it != back.result.fields.end(), "the raw member's chain comes back");
    if (it == back.result.fields.end()) return;
    const FieldSpec* spec = it->second.raw_spec.get();
    check(it->second.raw == fo.raw, "it keeps the path as first written: " + it->second.raw);
    check(spec && spec->name == fo.raw && spec->type == kc::registry::FieldType::Float && spec->applies == kc::registry::Applies::Now && !spec->read_only,
          "and the member's spec on this build (a float, applies now): " + text.dump().substr(0, 600));
    // registry.json says the same of it from the kept plan as from the composing start
    auto row_of = [&](const Result& r) {
        const json doc = report_json(generated_schema(), r, ReportMeta{});
        for (const json& f : doc["fields"])
            if (f.value("registry", "") == "creatures" && f.value("raw", false)) return f;
        return json();
    };
    const json composed = row_of(p.result), kept = row_of(back.result);
    check(composed.value("applies", "") == "now" && kept.value("applies", "") == "now" && kept.value("field", "") == composed.value("field", "?"),
          "registry.json's row is the same: composed " + composed.dump() + ", kept " + kept.dump());
    check(plan_cache::plan_json(back) == text, "and the plan writes the same JSON again");
}

// P3x: the join's registry part over dev.32's registries. difficulty and world (boot back-end) and limits (Kiln's hooks) are
// restart fields every joining client must hold the same of (joinedClient "restart", regmap clientNeeds): each takes part and has
// its own digest. The live dev.32 registries (creatures, arsenals, perks, skills, buffs, abilities, lootRules, randomLoot) never
// reach the boot back-end: ContentSync carries what a client needs of them, or only the server reads them; like items and
// recipes, they take no part.
void boot_sync_dev32_registries(const std::string& dir) {
    model::set_hook_values([](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = 16, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    struct Opt {
        double damage = 10;
        int altars = 24;
        bool zones = true;  // clear the world's no-build zones
    };
    auto run = [&](const Opt& o) -> json {
        TreeView view = world();
        auto fx = [](double metres) { return static_cast<int64_t>(metres * 4294967296.0); };
        view.add("keen::SceneResource", "509feadb-4c60-425f-9c7c-deeefd9b6920",
                 {{"noBuildZones", json::array({{{"worldBoxMin", {{"x", fx(-364)}, {"y", fx(-500)}, {"z", fx(6748)}}},
                                                 {"worldBoxMax", {{"x", fx(2636)}, {"y", fx(1500)}, {"z", fx(10252)}}}}})},
                  {"resetPlayersOutOfBounds", {{"marginHorizontal", 10.0}, {"playableAreas", json::array()}}}});
        view.add("keen::GameSettingsPresetsResource", "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
                 {{"minValues", {{"enemyDamageFactor", 0.25}}}, {"maxValues", {{"enemyDamageFactor", 2.5}}}});
        Files files;
        auto e = env_of(&view, &files, dir, nullptr);
        e.data = [=](const Schema& schema) {
            json alter = json::array({
                {{"registry", "difficulty"}, {"select", "game:difficulty"}, {"field", "enemyDamageFactor.max"}, {"op", o.damage}},
                {{"registry", "limits"}, {"select", "game:limits"}, {"field", "maxAltars"}, {"op", o.altars}},
                {{"registry", "items"}, {"select", "game:plank"}, {"field", "maxStack"}, {"op", 99}},
                {{"registry", "recipes"}, {"select", "game:craft_planks"}, {"field", "duration"}, {"op", {{"mul", 0.5}}}},
                {{"registry", "lootRules"}, {"select", "*"}, {"field", "rarityWeights.legendary"}, {"op", {{"mul", 2}}}}});
            if (o.zones) alter.push_back({{"registry", "world"}, {"select", "game:world"}, {"field", "noBuildZones"}, {"list", {{"clear", true}}}});
            return stage::read_sections("a", "1", {{"content/a.json", json{{"registry", {{"alter", alter}}}}.dump()}}, schema);
        };
        stage::Runner r(std::move(e));
        r.set_order(R"([{"mod":"a"}])");
        const auto boot = r.run({});
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& resource : boot)
            for (const auto& f : resource.fields) {
                Value below = f.field.registry == "difficulty" ? Value::number(2.5) : f.field.registry == "limits" ? Value::integer(16) : Value::of_list({});
                outcomes.push_back({f.field, true, evaluate(f.rows, below, f.spec), ""});
            }
        r.finish(outcomes);
        const json rep = json::parse(files.report);
        check(rep["refused"].empty(), "nothing refused: " + rep["refused"].dump().substr(0, 600));
        return rep.contains("bootSync") ? rep["bootSync"] : json();
    };
    json base = run({});
    check(base.is_object() && base["fields"].is_object(), "the join part is published: " + base.dump());
    json fields = base["fields"];
    for (const char* f : {"difficulty.enemyDamageFactor.max", "limits.maxAltars", "world.noBuildZones"})
        check(fields.contains(f), std::string("a dev.32 restart field every client needs takes part: ") + f + " in " + fields.dump());
    for (const char* f : {"items.maxStack", "recipes.duration", "lootRules.rarityWeights.legendary"})
        check(!fields.contains(f), std::string("a live field takes no part: ") + f);
    check(fields.size() == 3, "exactly the three restart fields: " + fields.dump());
    json more_damage = run([] { Opt o; o.damage = 12; return o; }());
    check(more_damage["values"] != base["values"] && more_damage["fields"]["difficulty.enemyDamageFactor.max"] != fields["difficulty.enemyDamageFactor.max"] &&
              more_damage["fields"]["limits.maxAltars"] == fields["limits.maxAltars"] && more_damage["fields"]["world.noBuildZones"] == fields["world.noBuildZones"],
          "another difficulty bound: the values and that field's digest differ, the others' stay");
    json more_altars = run([] { Opt o; o.altars = 30; return o; }());
    check(more_altars["values"] != base["values"] && more_altars["fields"]["limits.maxAltars"] != fields["limits.maxAltars"],
          "another hook value (Kiln's own hook, no resource): it differs too");
    json zones = run([] { Opt o; o.zones = false; return o; }());
    check(zones["values"] != base["values"] && !zones["fields"].contains("world.noBuildZones"), "the world's list left as the game has it: no part");
    model::set_hook_values(nullptr);
}

// TM2 (P3x review x OWNER-CALLS x SET-NOLIMITS): a settings-bounds layer (source kiln.settings: Kiln.Host's for a Kiln mod, kiln-set's
// kiln-set.<folder> for a SET mod) is this process's own store, never the other side's, so it stays out of the join's registry part
// as a one-side mod's writes do: a field only it writes takes no part (the join part is the one a peer without the layer
// publishes); a field a side-both mod edits too is not compared at all (the two sides' values differ by design), said in kiln.log
void boot_sync_leaves_the_settings_layer_out(const std::string& dir) {
    model::set_hook_values([](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = 16, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    struct Opt {
        bool layer = false;       // lab-mod's widened enemyDamageFactor bound, submitted before the stage as kiln.settings' layer
        bool mod_damage = false;  // mod a (side both) edits the same bound
        std::string layer_mod = "lab-mod";
    };
    auto run = [&](const Opt& o, std::vector<std::string>* log) -> json {
        TreeView view = world();
        view.add("keen::GameSettingsPresetsResource", "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
                 {{"minValues", {{"enemyDamageFactor", 0.25}}}, {"maxValues", {{"enemyDamageFactor", 2.5}}}});
        Files files;
        auto e = env_of(&view, &files, dir, nullptr);
        e.data = [=](const Schema& schema) {
            json alter = json::array({{{"registry", "limits"}, {"select", "game:limits"}, {"field", "maxAltars"}, {"op", 24}}});
            if (o.mod_damage) alter.push_back({{"registry", "difficulty"}, {"select", "game:difficulty"}, {"field", "enemyDamageFactor.max"}, {"op", 5}});
            return stage::read_sections("a", "1", {{"content/a.json", json{{"registry", {{"alter", alter}}}}.dump()}}, schema);
        };
        e.log = [log](int, const std::string& line) { if (log) log->push_back(line); };
        stage::Runner r(std::move(e));
        r.set_order(R"([{"mod":"a"},{"mod":"lab-mod"}])");  // kiln-set's mods are not in Kiln.Host's order
        if (o.layer) {
            uint32_t a = 0, b = 0;
            std::string rep;
            const std::string doc = R"({"ir":1,"mod":")" + o.layer_mod + R"(","stage":"final","source":"kiln.settings","edits":[{"registry":"difficulty","select":"game:difficulty","field":"enemyDamageFactor.max","op":{"min":8,"raiseOnly":true}}]})";
            check(r.submit(21, o.layer_mod, doc, &a, &b, &rep) == KILN_OK, "the settings layer is queued before the stage: " + rep);
        }
        const auto boot = r.run({});
        std::vector<stage::BootOutcome> outcomes;
        for (const auto& resource : boot)
            for (const auto& f : resource.fields) {
                Value below = f.field.registry == "difficulty" ? Value::number(2.5) : f.field.registry == "limits" ? Value::integer(16) : Value::of_list({});
                outcomes.push_back({f.field, true, evaluate(f.rows, below, f.spec), ""});
            }
        r.finish(outcomes);
        const json rep = json::parse(files.report);
        check(rep["refused"].empty(), "nothing refused: " + rep["refused"].dump().substr(0, 600));
        return rep.contains("bootSync") ? rep["bootSync"] : json();
    };
    const json peer = run({}, nullptr);  // the other side: no settings store, so no layer
    check(peer.is_object() && peer["fields"].contains("limits.maxAltars"), "the peer publishes its join part: " + peer.dump());
    for (const std::string who : {"lab-mod", "kiln-set.healer"}) {
        Opt o;
        o.layer = true, o.layer_mod = who;
        const json own = run(o, nullptr);
        check(own.is_object() && !own["fields"].contains("difficulty.enemyDamageFactor.max"),
              who + "'s settings layer takes no part in the join: " + own.dump());
        check(own == peer, who + ": the join part is the peer's, so a client without the store joins: " + own.dump() + " vs " + peer.dump());
    }
    // a side-both mod's edit of the same field: the two sides' values differ by design, so this process compares no registry values
    Opt both;
    both.layer = true, both.mod_damage = true;
    std::vector<std::string> log;
    const json shared = run(both, &log);
    check(shared.is_null(), "a field the settings layer and a side-both mod both write: no join part: " + shared.dump());
    bool said = false;
    for (const std::string& l : log) said = said || (l.find("not compared at joins") != std::string::npos && l.find("kiln.settings") != std::string::npos);
    check(said, "kiln.log says why, naming the settings layer");
    model::set_hook_values(nullptr);
}

void declared_live_item_references(const std::string& dir) {
    declared::Host host;
    std::vector<std::string> errors;
    const std::string decl = R"({"registrySchema":1,"registry":"bigmod:bins","declaredBy":"bigmod","version":"1.0.0",
        "doc":"Storage bins.","applies":"now","fields":{"item":{"type":"ref","registry":"items","ops":"set"}},
        "entries":{"bigmod:bin":{"item":"game:plank"}}})";
    check(host.declare_text(decl, "bigmod", "bins.json", 0, false, generated_schema(), &errors), "declare an item reference");
    TreeView view = world();
    Files files;
    auto env = env_of(&view, &files, dir, nullptr);
    env.declared = &host;
    env.entry_support = [](const std::string& reg, bool add, std::string*) { return reg == "items" && add; };
    env.data = [](const Schema& schema) {
        return stage::read_sections("bigmod", "1.0.0", {{"items.json", R"({"registry":{"add":[
            {"registry":"items","entry":"add","id":"bigmod:stone","like":"game:plank"}]}})"}}, schema);
    };
    stage::Runner runner(std::move(env));
    runner.run({});
    runner.finish({});
    std::string out;
    auto change = [&](const std::string& item) {
        json edit = {{"registry", "bigmod:bins"}, {"select", "bigmod:bin"}, {"field", "item"}, {"op", item}};
        json batch = {{"ir", 1}, {"mod", "bigmod"}, {"stage", "alter"}, {"edits", json::array({edit})}};
        uint64_t handle = 0;
        std::string report;
        check(host.change(7, "bigmod", batch.dump(), &handle, &report) == KILN_OK, "submit the live item edit");
        return json::parse(report);
    };
    check(change("bigmod:stone").at("accepted") == 1, "a live reference can name an item added at the stage");
    const json refused = change("bigmod:missing");
    check(refused.at("accepted") == 0 && refused.at("refused").dump().find("bigmod:missing") != std::string::npos,
          "a live reference refuses a missing mod item");
    check(runner.read(2, "bigmod:bins", "bigmod:bin", "item", &out) == KILN_OK && out == R"("bigmod:stone")",
          "a refused live edit preserves the valid item reference");
}

void declared_live_load_order(const std::string& dir) {
    for (const bool live_first : {true, false}) {
        declared::Host host;
        std::vector<std::string> errors;
        check(host.declare_text(R"({"registrySchema":1,"registry":"bigmod:bins","declaredBy":"bigmod","version":"1.0.0",
            "doc":"Storage bins.","applies":"now","fields":{"slots":{"type":"int","ops":"number","min":0,"max":16}},
            "entries":{"bigmod:bin":{"slots":1}}})", "bigmod", "bins.json", 0, false, generated_schema(), &errors), "declare bins");
        TreeView view = world();
        Files files;
        auto env = env_of(&view, &files, dir, nullptr);
        env.declared = &host;
        env.data = [](const Schema& schema) {
            return stage::read_sections("bigmod", "1.0.0", {{"slots.json", R"({"registry":{"alter":[
                {"registry":"bigmod:bins","select":"bigmod:bin","field":"slots","op":4}]}})"}}, schema);
        };
        stage::Runner runner(std::move(env));
        const json live = {{"mod", "late"}, {"gate", 1}}, staged = {{"mod", "bigmod"}, {"gate", 1}};
        runner.set_order((live_first ? json::array({live, staged}) : json::array({staged, live})).dump());
        runner.run({});
        runner.finish({});
        std::string report, value;
        uint64_t handle = 0;
        check(host.change(7, "late", R"({"ir":1,"mod":"late","stage":"alter","edits":[
            {"registry":"bigmod:bins","select":"bigmod:bin","field":"slots","op":{"add":2}}]})", &handle, &report) == KILN_OK && handle,
              "apply a live edit from a mod with no stage edits");
        check(runner.read(2, "bigmod:bins", "bigmod:bin", "slots", &value) == KILN_OK, "read composed slots");
        check(value == (live_first ? "4" : "6"), "live edits keep the mod's original load rank, got " + value);
    }
}

// G13 (DESIGN 6.2): a mod-declared registry is a registry of the stage. busy-hands declares busy-hands:workshops (a file
// registries/workshops.json, through the Host); a second mod's data pack edits it, the declaring mod's own pack too; the
// composition stacks them, registry.json has the field row with both writers and the conflict line, the resolved values are
// the Host's (Runner::read routes them there), the plan cache keys the declarations, and nothing of the declared registry
// is decoded from the game or handed to the boot back-end.
void declared_registries(const std::string& dir) {
    declared::Host host;
    std::vector<std::string> errs;
    const std::string decl = R"({"registrySchema": 1, "registry": "busy-hands:workshops", "declaredBy": "busy-hands", "version": "0.1.0",
        "doc": "Busy Hands' workshops.", "applies": "now",
        "fields": {"speed": {"type": "float", "min": 0.1, "max": 100, "ops": "number", "default": 1},
                   "slots": {"type": "int", "min": 1, "max": 16, "ops": "number", "default": 2}},
        "entries": {"busy-hands:sawmill": {"speed": 1.5}, "busy-hands:anvil": {"speed": 0.8}}})";
    check(host.declare_text(decl, "busy-hands", "registries/workshops.json", 0, false, generated_schema(), &errs), "declared");
    auto run = [&](Files* files, int mul, std::vector<std::string>* pushed) {
        TreeView view = world();
        auto e = env_of(&view, files, dir, nullptr);
        e.declared = &host;
        // kiln-content's entry backend (nc_registry_supports) takes items and recipes only: a declared registry's adds are Kiln's
        // (lab: "workshop-sample:workshops add has no complete visibility backend on this build")
        e.entry_support = [](const std::string& r, bool add, std::string* why) {
            if (add && (r == "items" || r == "recipes")) return true;
            return *why = r + (add ? " add" : " remove") + " has no complete visibility backend on this build", false;
        };
        e.data = [mul](const Schema& schema) {
            auto a = stage::read_sections("busy-hands", "1.0.0", {{"content/own.json", R"({"registry": {"alter": [
                {"registry": "busy-hands:workshops", "select": {"id": "busy-hands:sawmill"}, "field": "speed", "op": {"add": 0.5}}]}})"}}, schema);
            auto b = stage::read_sections("faster-saws", "1.0.0", {{"content/saws.json", json{{"registry", {{"add", json::array({
                {{"registry", "busy-hands:workshops"}, {"entry", "add"}, {"id", "faster-saws:kiln-saw"}, {"fields", {{"speed", 3}}}}})},
                {"alter", json::array({{{"registry", "busy-hands:workshops"}, {"select", {{"id", "busy-hands:sawmill"}}}, {"field", "speed"}, {"op", {{"mul", mul}}}},
                                      {{"registry", "busy-hands:workshops"}, {"select", {{"id", "*"}}}, {"field", "colour"}, {"op", 1}}})}}}}.dump()}}, schema);
            a.insert(a.end(), b.begin(), b.end());
            return a;
        };
        stage::Runner r(std::move(e));
        r.set_order(R"([{"mod":"busy-hands"},{"mod":"faster-saws"}])");
        const uint64_t sub = host.subscribe(0, "busy-hands:workshops", [pushed](const std::string&, const std::string& t, uint64_t) { pushed->push_back(t); });
        const auto boot = r.run({});
        for (const auto& res : boot)
            for (const auto& f : res.fields) check(f.field.registry.find(':') == std::string::npos, "no declared field goes to the boot back-end");
        r.finish({});
        host.unsubscribe(sub);
        std::string out;
        check(r.read(2, "busy-hands:workshops", "busy-hands:sawmill", "speed", &out) == KILN_OK && out == std::to_string(2 * mul) + ".0",
              "resolved through the runner: (1.5 + 0.5) x mul, got " + out);
        check(r.read(0, "busy-hands:workshops", "busy-hands:sawmill", "speed", &out) == KILN_OK && out == "1.5", "the base through the runner");
        check(r.read(2, "busy-hands:workshops", "faster-saws:kiln-saw", "slots", &out) == KILN_OK && out == "2", "an added entry with the default");
        check(r.select(2, "busy-hands:workshops", R"({"id": "faster-saws:*"})", &out) == KILN_OK && out == R"(["faster-saws:kiln-saw"])", "select");
        stage::Runner::FieldInfo fi;
        check(r.field_info("busy-hands:workshops.speed", &fi) && fi.mapping == 0, "a declared field is mapped");
        return json::parse(files->report);
    };
    Files files;
    std::vector<std::string> pushed;
    const json rep = run(&files, 2, &pushed);
    bool row = false, line = false, refused_colour = false, added = false;
    for (const json& f : rep["fields"])
        if (f.value("registry", "") == "busy-hands:workshops" && f.value("id", "") == "busy-hands:sawmill" && f.value("field", "") == "speed") {
            row = f["writers"].size() == 2 && f["result"] == 4.0;
        }
    for (const json& c : rep["conflicts"]) line = line || (c.dump().find("busy-hands:workshops") != std::string::npos && c.dump().find("faster-saws") != std::string::npos);
    for (const json& x : rep["refused"]) refused_colour = refused_colour || x.dump().find("colour") != std::string::npos;
    for (const json& a : rep["added"]) added = added || a.dump().find("faster-saws:kiln-saw") != std::string::npos;
    check(row, "registry.json: the sawmill's speed row with both writers and the result 4: " + rep["fields"].dump().substr(0, 600));
    check(line, "registry.json: a conflict line names the registry and the second mod");
    check(refused_colour, "an edit of a field the declaration lacks is refused and reported");
    check(added, "registry.json: the entry the second mod added");
    check(pushed.size() == 1 && json::parse(pushed[0])["entries"]["busy-hands:sawmill"]["speed"] == 4.0, "the Host's subscriber got the stage's values once");
    // the plan cache keys the declarations: another declaration's entries miss the kept plan
    Files again = files;
    again.report.clear();
    std::vector<std::string> p2;
    const json rep2 = run(&again, 2, &p2);
    check(rep2.dump().find("busy-hands:workshops") != std::string::npos, "a second start reports the declared registry too");
}

// review-gate-g13 R7, R8 (G13 INT3 "the stale stage refusal row"): after the stage. A binder registry's entries come after
// the stage: the stage refused the edits of busy-hands:north and busy-hands:south (no such entry yet); the binder gives north,
// the Host recomposes and applies the waiting edit, and registry.json says so (north's refusal goes, its field row with its
// writer comes; south's stays). A mod built for the Gate with nothing at the stage changes it live in the Gate's stack: over
// faster-saws' x3 (Gate) it adds 1: 2 x 3 + 1 = 7 (in the older mods' stack it composed as (2 + 1) x 3 = 9).
void review_declared_after_the_stage(const std::string& dir) {
    declared::Host host;
    std::vector<std::string> errs;
    const std::string yards = R"({"registrySchema": 1, "registry": "busy-hands:yards", "declaredBy": "busy-hands", "version": "0.1.0",
        "doc": "Busy Hands' yards.", "applies": "now", "backend": "binder", "entry": {"add": false},
        "fields": {"size": {"type": "int", "min": 1, "max": 64, "ops": "number", "default": 1}}})";
    check(host.declare_text(yards, "busy-hands", "registries/yards.json", 0, false, generated_schema(), &errs), "declared");
    TreeView view = world();
    Files files;
    auto e = env_of(&view, &files, dir, nullptr);
    e.declared = &host;
    e.data = [](const Schema& schema) {
        return stage::read_sections("faster-saws", "1.0.0", {{"content/yards.json", R"({"registry": {"alter": [
            {"registry": "busy-hands:yards", "select": {"id": "busy-hands:north"}, "field": "size", "op": {"mul": 3}},
            {"registry": "busy-hands:yards", "select": {"id": "busy-hands:south"}, "field": "size", "op": {"mul": 2}}]}})"}}, schema);
    };
    stage::Runner r(std::move(e));
    r.set_order(R"([{"mod":"busy-hands"},{"mod":"faster-saws","gate":1},{"mod":"late-mod","gate":1}])");
    r.run({});
    r.finish({});
    auto refused = [&](const std::string& id) {
        const json rep = json::parse(files.report);
        for (const json& x : rep["refused"])
            if (x.dump().find(id) != std::string::npos) return true;
        return false;
    };
    check(refused("busy-hands:north") && refused("busy-hands:south"), "setup: at the stage the binder gave no entries: both edits refused");
    std::string why;
    check(host.provide("busy-hands:yards", "busy-hands", false, json::parse(R"({"busy-hands:north": {"size": 2}})"), &why), "the binder's entries after the stage: " + why);
    std::string out;
    check(r.read(2, "busy-hands:yards", "busy-hands:north", "size", &out) == KILN_OK && out == "6", "the waiting edit applies: 2 x 3, got " + out);
    check(!refused("busy-hands:north"), "registry.json no longer refuses the edit the recompose applied");
    check(refused("busy-hands:south"), "the edit whose entry is still missing stays refused");
    bool row = false;
    const json after = json::parse(files.report);  // kept: a range-for over a temporary's member reads freed memory (C++20)
    for (const json& f : after["fields"])
        if (f.value("registry", "") == "busy-hands:yards" && f.value("id", "") == "busy-hands:north" && f.value("field", "") == "size")
            row = f["result"] == 6 && f["writers"].size() == 1;
    check(row, "registry.json has north's field row with its writer");
    uint64_t hd = 0;
    std::string rep;
    check(host.change(77, "late-mod", R"({"ir": 1, "mod": "late-mod", "stage": "alter", "edits": [{"registry": "busy-hands:yards", "select": {"id": "busy-hands:north"}, "field": "size", "op": {"add": 1}}]})", &hd, &rep) == KILN_OK && hd,
          "late-mod's live change: " + rep);
    check(r.read(2, "busy-hands:yards", "busy-hands:north", "size", &out) == KILN_OK && out == "7", "in the Gate's stack: 2 x 3 + 1 = 7, got " + out);
    // INT3b G11 9.4: registry.json shows the live change's layer (the Gate mod's Gems.AllowSockets is one), and its revert
    // (the mod's unload) takes it out again
    auto north = [&](size_t* writers, bool* late) {
        const json doc = json::parse(files.report);
        *writers = 0, *late = false;
        for (const json& f : doc["fields"])
            if (f.value("registry", "") == "busy-hands:yards" && f.value("id", "") == "busy-hands:north" && f.value("field", "") == "size") {
                *writers = f["writers"].size();
                *late = f.dump().find("late-mod") != std::string::npos && f["result"] == 7;
            }
    };
    size_t writers = 0;
    bool late = false;
    north(&writers, &late);
    check(writers == 2 && late, "registry.json has late-mod's live layer of north.size (result 7): " + std::to_string(writers) + " writer(s)");
    check(host.revert(77, hd) == KILN_OK, "late-mod's change taken back");
    north(&writers, &late);
    check(writers == 1 && !late, "registry.json drops the reverted live layer: " + std::to_string(writers) + " writer(s)");
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "regmap";
    int failed = 0;
    const std::pair<const char*, std::function<void()>> groups[] = {
        {"the_file_names_its_entries", [&] { the_file_names_its_entries(dir); }},
        {"difficulty_ui_stage", [&] { difficulty_ui_stage(dir); }}, {"fog_stage", [&] { fog_stage(dir); }}, {"map_zoom_stage", [&] { map_zoom_stage(dir); }}, {"intro_stage", [&] { intro_stage(dir); }}, {"map_marker_looks_stage", [&] { map_marker_looks_stage(dir); }}, {"client_only_stage", [&] { client_only_stage(dir); }}, {"client_only_list_join", [&] { client_only_list_join(dir); }}, {"personal_docs_join", [&] { personal_docs_join(dir); }}, {"personal_join_projection_overflow", [&] { personal_join_projection_overflow(dir); }}, {"old_list_overflow_names_its_field", [&] { old_list_overflow_names_its_field(dir); }}, {"client_only_report_is_additive", [] { client_only_report_is_additive(); }}, {"boot_sync", [&] { boot_sync(dir); }}, {"boot_sync_dev32_registries", [&] { boot_sync_dev32_registries(dir); }}, {"boot_sync_leaves_the_settings_layer_out", [&] { boot_sync_leaves_the_settings_layer_out(dir); }},

        {"plan_cache_hits_and_gives_the_same_start", [&] { plan_cache_hits_and_gives_the_same_start(dir); }},
        {"plan_cache_misses_on_every_input", [&] { plan_cache_misses_on_every_input(dir); }},
        {"plan_cache_never_trusts_a_damaged_entry", [&] { plan_cache_never_trusts_a_damaged_entry(dir); }},
        {"plan_cache_header_of_another_type", [&] { plan_cache_header_of_another_type(dir); }},
        {"plan_cache_keys_the_hook_values", [&] { plan_cache_keys_the_hook_values(dir); }},
        {"plan_cache_keys_every_entry_source_member", [&] { plan_cache_keys_every_entry_source_member(dir); }},
        {"plan_cache_is_bounded", [&] { plan_cache_is_bounded(dir); }},
        {"plan_cache_bypasses_what_it_cannot_key", [&] { plan_cache_bypasses_what_it_cannot_key(dir); }},
        {"plan_cache_round_trip", [&] { plan_cache_round_trip(dir); }}, {"plan_cache_keeps_each_rows_generation_and_game_base", [&] { plan_cache_keeps_each_rows_generation_and_game_base(dir); }}, {"plan_cache_keeps_a_raw_map_keys_chain", [&] { plan_cache_keeps_a_raw_map_keys_chain(dir); }}, {"plan_cache_keeps_a_raw_members_chain", [&] { plan_cache_keeps_a_raw_members_chain(dir); }},
        {"plan_cache_keys_each_mods_generation", [&] { plan_cache_keys_each_mods_generation(dir); }},
        {"plan_cache_serves_gamestart_callbacks", [&] { plan_cache_serves_gamestart_callbacks(dir); }}, {"plan_cache_keys_the_load_order_for_callbacks", [&] { plan_cache_keys_the_load_order_for_callbacks(dir); }}, {"one_start", [&] { one_start(dir); }}, {"host_order_and_code", [&] { host_order_and_code(dir); }}, {"id_table_without_content", [&] { id_table_without_content(dir); }}, {"balance_reward_family_stage", [&] { balance_reward_family_stage(dir); }}, {"reward_family_join_and_refusal", [&] { reward_family_join_and_refusal(dir); }}, {"bridge_write", [] { bridge_write(); }}, {"bridge_resize", [] { bridge_resize(); }}, {"bridge_has_component", [&] { bridge_has_component(dir); }}, {"bridge_template_scalar", [&] { bridge_template_scalar(dir); }}, {"bridge_difficulty_presets", [&] { bridge_difficulty_presets(dir); }}, {"old_component_writes", [&] { old_component_writes(dir); }}, {"limits_go_to_the_hooks", [&] { limits_go_to_the_hooks(dir); }}, {"limits_hook_lines_are_reported", [&] { limits_hook_lines_are_reported(dir); }},
        {"registry_caps", [&] { registry_caps(dir); }}, {"other_mapping_report", [&] { other_mapping_report(dir); }},
        {"plans_link_the_last_good_plan", [&] { plans_link_the_last_good_plan(dir); }},
        {"rollback_starts_on_the_previous_plan", [&] { rollback_starts_on_the_previous_plan(dir); }},
        {"rollback_refused_whole", [&] { rollback_refused_whole(dir); }},
        {"rollback_carries_the_loot_registries", [&] { rollback_carries_the_loot_registries(dir); }},
        {"archive_journal_loot_rules_shares_its_resource", [&] { archive_journal_loot_rules_shares_its_resource(dir); }},
        {"save_checks_of_restart_fields", [&] { save_checks_of_restart_fields(dir); }},
        {"stack_guard_against_the_last_world", [&] { stack_guard_against_the_last_world(dir); }},
        {"stack_high_water_mark", [&] { stack_high_water_mark(dir); }},
        {"rollback_changed_back_names_every_value", [&] { rollback_changed_back_names_every_value(dir); }},
        {"rollback_judged_against_the_plan_rolled_away_from", [&] { rollback_judged_against_the_plan_rolled_away_from(dir); }},
        {"a_start_below_the_last_worlds_range_warns", [&] { a_start_below_the_last_worlds_range_warns(dir); }},
        {"a_start_raising_a_skill_cost_over_the_last_worlds_warns", [&] { a_start_raising_a_skill_cost_over_the_last_worlds_warns(dir); }},
        {"rollback_plan_lowering_a_stack_asks_the_guard_at_the_stage", [&] { rollback_plan_lowering_a_stack_asks_the_guard_at_the_stage(dir); }},
        {"an_unreadable_index_is_kept_and_reported", [&] { an_unreadable_index_is_kept_and_reported(dir); }},
        {"migrated_names_of_a_callback_turn", [&] { migrated_names_of_a_callback_turn(dir); }},
        {"a_start_without_a_base_is_not_a_good_plan", [&] { a_start_without_a_base_is_not_a_good_plan(dir); }},
        {"plans_are_pruned_at_the_end_of_a_successful_start", [&] { plans_are_pruned_at_the_end_of_a_successful_start(dir); }},
        {"archive_journal_writers", [&] { archive_journal_writers(dir); }},
        {"archive_journal_shared_resources", [&] { archive_journal_shared_resources(dir); }},
        {"effect_replay", [&] { effect_replay(dir); }},
        {"effect_replay_cache", [&] { effect_replay_cache(dir); }},
        {"old_writes_marks", [&] { old_writes_marks(dir); }},
        {"old_writes_element_of_its_resource", [&] { old_writes_element_of_its_resource(dir); }},
        {"per_entry_detail_at_debug", [&] { per_entry_detail_at_debug(dir); }},
        {"generations_from_the_order", [&] { generations_from_the_order(dir); }},
        {"data_only_start_reads_what_it_changes", [&] { data_only_start_reads_what_it_changes(dir); }},
        {"data_only_component_selectors_over_the_whole_base", [&] { data_only_component_selectors_over_the_whole_base(dir); }},
        {"data_only_loot_chest_pack", [&] { data_only_loot_chest_pack(dir); }},
        {"ownership_cache_keys", [&] { ownership_cache_keys(dir); }}, {"partial_caches_are_bounded", [&] { partial_caches_are_bounded(dir); }},
        {"declared_live_item_references", [&] { declared_live_item_references(dir); }},
        {"declared_live_load_order", [&] { declared_live_load_order(dir); }},
        {"declared_registries", [&] { declared_registries(dir); }},
        {"review_declared_after_the_stage", [&] { review_declared_after_the_stage(dir); }}};
    // KILN_TEST_ONLY=<group>[,<group>...]: only those groups (a lane's red and green runs); unset: every group
    const char* only = std::getenv("KILN_TEST_ONLY");
    for (const auto& [name, fn] : groups) {
        if (only && *only && ("," + std::string(only) + ",").find("," + std::string(name) + ",") == std::string::npos) continue;
        try {
            fn();
        } catch (const std::exception& e) {
            ++failed;
            std::printf("registry-stage-test: FAIL %s: %s (after %d checks)\n", name, e.what(), checks);
        }
    }
    if (failed) {
        std::printf("registry-stage-test: %d group(s) failed, %d checks passed\n", failed, checks);
        return 1;
    }
    std::printf("registry-stage-test: %d checks passed\n", checks);
}
