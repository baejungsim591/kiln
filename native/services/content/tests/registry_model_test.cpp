// SPDX-License-Identifier: MIT
// kiln.content registry stage: the model (registry/model.cpp, slice S5) on the host, with ASan/UBSan. Over a fake tree view
// (decoded values, as the boot snapshot or a kiln-backend start serve them): entries and D3 ids of every R1 registry (a clash
// suffix, an unnamed entry, loot keyed by items, drop tables named by the templates that use them, the single balance table),
// values through the repository's regmap rows (int, enum, formula with the balance constants, ref, list of structs,
// stackCount, time, unlock, inventoryWalk, list), what the stage needs (needs_of), the base for compose (a game recipe whose
// input a mod removed is removed with it, reported), the boot back-end's writes (encode), the id table, release(), and the
// GUID of a mod's entry. Then the live bytes (kiln.assets' bytes through a base view, decoded through the game's reflection
// with gd::resolve / gd::node_json) on hand-made types.
#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include "../registry/model.h"
#include "../registry/schema_ir.h"

namespace kc {  // registry_model_fakes.cpp (content.h cannot share a unit with the registry's headers)
std::string guid_text(const uint8_t g[16]);
bool guid_parse(const std::string& s, uint8_t out[16]);
namespace rbtest {
void byte_blob_type(uintptr_t unreadable);
void wrapped_id_type();
void item_type();  // keen::ItemInfo {itemId u32 +0, objectId Guid +4, maxStackSize u16 +0x14, debugName BlobString +0x18}, 40 bytes
void sequence_types();  // keen::actor::ActorSequenceResource with sub-sequences whose events are variants
void config_types();    // test::Buffish {impactValues Configurations}: Sint32, Time and an enum config (variants 0x1001..0x1003)
// 0.2.0-dev.32.2 (client-looks): the client's UI bundle (keen::FbUiBundle, the game's member names) and its bytes
extern const char* const kUiOptions[29];
void ui_bundle_types();
std::vector<uint8_t> ui_bundle_bytes();
std::vector<float> ui_steps(size_t i);
void fog_types();
std::vector<uint8_t> fog_bytes();
void marker_types();
std::vector<uint8_t> marker_bytes(const std::vector<std::pair<uint32_t, bool>>& kinds);
}
}  // namespace kc

namespace {
using namespace kc::registry;
using json = nlohmann::json;
int checks = 0;
void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
    ++checks;
}

std::string g(int n) {  // a test GUID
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

// A view of decoded trees: query "resource:<guid>/<hash>/<part>" -> {"value": ...}.
struct TreeView final : kiln::boot_view::BaseView {
    std::map<std::string, json> values;  // guid -> value
    std::map<std::string, std::vector<std::string>> types;  // type -> guids, archive order
    int reads = 0;
    bool released = false;
    const char* source() const override { return "snapshot"; }
    bool ready(std::string*) override { return true; }
    std::string digest() override { return released ? "" : "d" + std::to_string(reads); }
    KilnResult tree(std::string_view q, size_t cap, size_t, uint64_t, std::string* out, size_t* req, size_t*, std::string* why) override {
        const std::string s(q);
        const std::string guid = s.substr(9, 36);
        const auto it = values.find(guid);
        if (it == values.end()) return *why = "none", KILN_ERR_NOT_FOUND;
        const std::string text = json{{"resourceId", guid}, {"value", it->second}}.dump();
        if (text.size() + 1 > cap) return *req = text.size() + 1, KILN_ERR_BUFFER_TOO_SMALL;
        ++reads;
        *out = text;
        return KILN_OK;
    }
    KilnResult bytes(const KilnAssetKey&, size_t, std::string*, std::string* why) override { return *why = "trees only", KILN_ERR_UNAVAILABLE; }
    void release() override { released = true; }
    void add(const std::string& type, const std::string& guid, json v) {
        types[type].push_back(guid);
        values[guid] = std::move(v);
    }
};

const char* kBalance = "82706b40-61b1-4b8f-8b23-dcec6971bda1";
const char* kLootItems = "3064d35d-7342-40ca-bdc9-aad58f83bf45";  // lootRules' one resource (regmap/common/lootRules.json)

// Every resource of the fixture has a GUID of its own (registry trial merge: three lanes' resources shared g(500) and two
// g(600), and the later one replaced the earlier, so the stations and the skill tree read nothing).
TreeView world() {
    TreeView v;
    auto item = [&](int n, const std::string& name, int stack, const std::string& rarity, double dmg) {
        json j = {{"itemId", 1000 + n}, {"objectId", g(n)}, {"maxStackSize", stack}, {"rarity", rarity}, {"generateRarity", false},
                  {"itemLevelRange", {{"minLevel", 1}, {"maxLevel", 5}}}, {"damageSetup", {{"dmgMod", dmg}, {"speedMod", 1.0}, {"isSet", dmg > 0}}},
                  {"armorSetup", {{"isSet", false}}}, {"perkReferences", json::array({g(900), "none"})}, {"perkIds", json::array({0, 0})}};
        if (!name.empty()) j["debugName"] = name;
        v.add("keen::ItemInfo", g(n), j);
    };
    item(1, "Material_T1_Wood_Logs", 10, "Common", 0);
    item(2, "Sword_T1", 1, "Rare", 1.0);
    item(3, "material_t1_wood_logs", 20, "Common", 0);  // the same name in another case: a clash
    item(4, "", 5, "Epic", 0);                          // no debug name
    v.add("keen::Perk", g(900), {{"debugName", "Perk_Strong"}});
    auto input_item = [](int item, int count) {
        return json{{"itemStack", {{"item", 1000 + item}, {"itemRef", g(item)}, {"count", count}}},
                    {"inputItemCategory", {{"category", 0}, {"categoryRef", "none"}, {"count", 0}}}};
    };
    json recipes = json::array();
    recipes.push_back({{"debugName", "Craft_Planks"}, {"recipeGuid", g(101)}, {"recipeId", 5001}, {"workshopId", 0x4da88f73},
                       {"workshopGuid", "00000000-0000-0000-0000-000000000000"},  // the game names a recipe's station by its id only
                       {"input", json::array({input_item(1, 3)})}, {"output", json::array({{{"item", 1002}, {"itemRef", g(2)}, {"count", 1}}})},
                       {"craftingDuration", 2.5}, {"knowledgeRequirement", {{"knowledgeOrQueryId", 0}, {"compareValue", 0}}}});
    recipes.push_back({{"debugName", "Craft_Stew"}, {"recipeGuid", g(102)}, {"recipeId", 5002}, {"workshopId", 0},
                       {"workshopGuid", "00000000-0000-0000-0000-000000000000"},  // the player's own crafting: no station
                       {"input", json::array({{{"itemStack", {{"item", 0}, {"itemRef", "none"}, {"count", 0}}},
                                               {"inputItemCategory", {{"category", 77}, {"categoryRef", "none"}, {"count", 4}}}}})},
                       {"output", json::array({{{"item", 1004}, {"itemRef", g(4)}, {"count", 2}}})},
                       {"craftingDuration", 10.0}, {"knowledgeRequirement", {{"knowledgeOrQueryId", 99}, {"compareValue", 1}}}});
    v.add("keen::RecipeRegistryResource", g(100), {{"recipes", recipes}, {"inputCategories", json::array({{{"inputCategoryId", 77}}})}});
    // dev.32: the stations (named by the item that builds them; none: station_<id>) and the skill tree's nodes (no names, no GUIDs)
    v.add("keen::WorkshopRegistryResource", g(500),
          {{"workshops", json::array({{{"isNpc", false}, {"workshopGuid", g(501)}, {"workshopId", 0x4da88f73}, {"item", 1002}, {"itemRef", g(2)}},
                                      {{"isNpc", false}, {"workshopGuid", g(502)}, {"workshopId", 0xb326e042}, {"item", 0}, {"itemRef", "none"}},
                                      {{"isNpc", true}, {"workshopGuid", g(503)}, {"workshopId", 0xc86873f9}, {"item", 1004}, {"itemRef", g(4)}}})}});
    v.add("keen::SkillTreeResource", g(610),
          {{"nodes", json::array({{{"id", 0x4475e8dd}, {"costs", 3}, {"maxLevel", 0}, {"type", "ActiveSkill"}, {"classAlignment", "Neutral"},
                                   {"activeSkillUnlock", 1002}, {"activeSkillUnlockRef", g(2)},
                                   {"configValues", {{"0x0a0c87e7", {{"$config", "Sint32ImpactConfig"}, {"value", 30}}}}},
                                   {"incomingLinks", json::array({77})}, {"outgoingLinks", json::array({78})}},
                                  {{"id", 0x8efcc472}, {"costs", 0}, {"maxLevel", 3}, {"type", "Root"}, {"classAlignment", "Mage"},
                                   {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"}, {"configValues", json::object()},
                                   {"incomingLinks", json::array()}, {"outgoingLinks", json::array({77})}},
                                  {{"id", 0xa598792e}, {"costs", 2}, {"maxLevel", 3}, {"type", "PassiveSkill"}, {"classAlignment", "Mage"},
                                   {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"},
                                   {"configValues", {{"0x0a0c87e7", {{"$config", "ScaledFloatImpactConfig"}, {"value", 0.0}, {"scaleFactor", 0.1}}}}},
                                   {"incomingLinks", json::array({{{"value", 78}}})}, {"outgoingLinks", json::array()}}})}});
    v.add("keen::LootableItemsResource", kLootItems,
          {{"globalRarityDropRates", json::array({40.59, 27.35, 17.06, 9.71, 5.29})},
           {"items", json::array({{{"itemId", 1001}, {"stackSizeMin", 1}, {"stackSizeMax", 4}}, {{"itemId", 1002}, {"stackSizeMin", 1}, {"stackSizeMax", 1}}})}});
    // randomLoot's two sources: the label collection's tables (with ids) and the scene resources' tables (without)
    auto table = [](const char* level, double lv, const char* off, double ov, double rmax, const char* rmode, std::vector<double> w) {
        json r = json::array();
        for (double x : w) r.push_back({{"mode", rmode}, {"value", x}});
        return json{{"modifier", {{"level", {{"mode", level}, {"value", lv}}}, {"levelOffset", {{"mode", off}, {"value", ov}}},
                                  {"levelOffsetRangeMin", 0.0}, {"levelOffsetRangeMax", rmax}, {"rarities", r}}}};
    };
    json labels = json::array({table("None", 0, "None", 0, 0, "Set", {59.74, 40.26, 0, 0, 0}), table("None", 0, "None", 0, 3, "None", {0, 0, 0, 0, 0})});
    labels[0]["id"] = 0x80943338u;
    labels[1]["id"] = 0xd76791b1u;
    v.add("keen::DefaultLootLabelCollectionResource", g(540), {{"lootSettings", labels}});
    // a scene resource's tables are named after the smallest node id of the chests that use them (lootContainer), never by
    // their index; table 2 is used by no chest (no stable name: no entry), a chest pointing past the tables is ignored
    auto chest = [](uint32_t node, uint32_t index) { return json{{"nodeId", {{"value", node}}}, {"parentId", {{"value", 1}}}, {"lootSettingsIndex", index}}; };
    v.add("keen::SceneRandomLootResource", g(600), {{"lootSettings", json::array({table("None", 0, "Add", 5, 0, "None", {0, 0, 0, 0, 0}),
                                                                                   table("Set", 12, "None", 0, 0, "None", {0, 0, 0, 0, 0}),
                                                                                   table("None", 0, "None", 0, 0, "None", {0, 0, 0, 0, 0})})},
                                                    {"lootContainer", json::array({chest(0x5000, 0), chest(0x4000, 0), chest(0x9000, 1), chest(0x0300, 1),
                                                                                   chest(0x0001, 7)})}});
    v.add("keen::SceneRandomLootResource", g(601), {{"lootSettings", json::array()}, {"lootContainer", json::array()}});  // the game ships empty ones too
    v.add("keen::ecs::DefaultInventoryResource", g(300),
          {{"rootGroup", {{"stacks", json::array({{{"item", 1001}, {"itemRef", g(1)}, {"countMin", 1}, {"countMax", 2}, {"spawnProbability", 0.5}, {"weight", 1.0}}})},
                          {"groups", json::array({{{"stacks", json::array({{{"item", 1002}, {"itemRef", g(2)}, {"countMin", 1}, {"countMax", 1}, {"spawnProbability", 1.0}, {"weight", 3.0}}})}}})}}}});
    v.add("keen::ecs::DefaultInventoryResource", g(301), {{"rootGroup", {{"stacks", json::array()}}}});  // no template uses it
    v.add("keen::ecs::TemplateResource", g(400), {{"name", "LootContainer_Enemy_A"}, {"components", json::array({{{"$type", "DefaultInventory"}, {"defaultInventory", g(300)}}})}});
    v.add("keen::ecs::TemplateResource", g(401), {{"name", "Chest_B"}, {"components", json::array({{{"$type", "Health"}}})}});
    // dev.32: the buff collection (records named by their 32-bit id) and action sequences (named by their first part; events
    // are variants, {"$type": <brief>, ...} in a tree)
    v.add("keen::BuffTypeCollectionResource", g(520),
          {{"buffs", json::array({{{"buffTypeId", 0xcdbe9c80u}, {"slot", "Rested"}, {"applyType", "ResetTime"}, {"defaultLifeTime", 5.0}, {"isSaved", true},
                                   {"impact", "91715e7c-46b6-4dae-9058-09780481a9bb"}, {"impactValues", json::object()}},
                                  // dev.32 round 2: a burn (its program one regmap/common/buffs.json maps for tick.interval): one Sint32
                                  // amount (its magnitude) and its wait between ticks
                                  {{"buffTypeId", 0x5f425fafu}, {"slot", "Debuff"}, {"applyType", "Invalid"}, {"defaultLifeTime", 10.0}, {"isSaved", false},
                                   {"impact", "51a10f44-8a11-46e4-90a1-ff5abd0b8b9b"},
                                   {"impactValues", {{"0xfe2ff8bc", {{"$config", "Sint32ImpactConfig"}, {"value", 3}}},
                                                     {"0x765574f2", {{"$config", "TimeImpactConfig"}, {"value", 0.9}}},
                                                     {"0xe21b4b72", {{"$config", "TimeImpactConfig"}, {"value", 0.0}}}}}}})}});
    auto seq = [&](int n, const std::string& name, json events) {
        v.add("keen::actor::ActorSequenceResource", g(n), {{"resourceId", g(n)}, {"subSequences", json::array({{{"name", name}, {"length", 2.0}, {"events", events}}})}});
    };
    // dev.32.2 (reg-abilities): the cast's events of each kind as lists: a payment with an ignore mask and a mana cost of its own, one
    // without; a buff event with its own buff time; an impulse with its two pushes; the other entry's hit with its impact's lifetime
    seq(620, "Attack_Player_Staff_FixedAnim_Fireball_fast",
        json::array({{{"$type", "VfxNotifierEvent"}, {"time", 0.63}}, {{"$type", "SpawnEntityEvent"}, {"time", 0.65}},
                     {{"$type", "PayUsageCost"}, {"time", 0.65}, {"ignoreCostMask", json::array({"Mana"})},
                      {"impactValues", {{"0xaf236ece", {{"$config", "Sint32ImpactConfig"}, {"value", 55}}}}}},
                     {{"$type", "PayUsageCost"}, {"time", 0.65}, {"ignoreCostMask", json::array()}, {"impactValues", json::object()}},
                     {{"$type", "ApplyBuffEvent"}, {"time", 0.7}, {"impactValues", {{"0xbee6d4a9", {{"$config", "TimeImpactConfig"}, {"value", 4.0}}}}}},
                     {{"$type", "ImpulseEvent"}, {"time", 0.3}, {"duration", 0.15}, {"uprightImpulse", {{"x", 0.0}, {"y", 0.5}, {"z", 0.0}}},
                      {"orientedImpulse", {{"x", 0.0}, {"y", 0.0}, {"z", -1.5}}}},
                     {{"$type", "SpawnEntityEvent"}, {"time", 0.9}}}));
    seq(621, "npc_turn", json::array());
    seq(602, "NPC_Turn", json::array({{{"$type", "SpawnImpact"}, {"time", 0.25}, {"duration", 0.4}}}));  // the same name in another case: a clash
    v.add("keen::BalancingTable", kBalance,
          {{"experienceNeedPerLevel", json::array({1000, 2000, 3000, 4000, 5000})}, {"playerLevelCap", 50}, {"genericWeaponSeed", 10.0}, {"powerCreepWeapon", 0.15},
           {"armorSetup", {{"offset", 23.0}, {"gradient", 15.0}}}, {"flameLevelMax", 2}, {"altarsPerFlameLevel", json::array({1, 2, 3})},
           // EMBER Q1a: gem salvage, the fishing fight per difficulty (VeryEasy .. VeryHard)
           {"gemCrafting", {{"salvageGainPercentage", 0.5}}},
           {"fishingDifficultySettings", {{"settingsPerDifficulty", json::array({
               {{"isAdvancedMinigameSupported", false}, {"reduceNumberOfRoundsBy", 0}, {"rodStrengthFactor", 1.5}, {"rodEnduranceFactor", 1.5}, {"quickTimeEventFactor", 1.5}},
               {{"isAdvancedMinigameSupported", true}, {"reduceNumberOfRoundsBy", 6}, {"rodStrengthFactor", 1.25}, {"rodEnduranceFactor", 1.25}, {"quickTimeEventFactor", 1.25}},
               {{"isAdvancedMinigameSupported", true}, {"reduceNumberOfRoundsBy", 0}, {"rodStrengthFactor", 1.0}, {"rodEnduranceFactor", 1.0}, {"quickTimeEventFactor", 1.25}},
               {{"isAdvancedMinigameSupported", true}, {"reduceNumberOfRoundsBy", 0}, {"rodStrengthFactor", 0.875}, {"rodEnduranceFactor", 1.0}, {"quickTimeEventFactor", 1.0}},
               {{"isAdvancedMinigameSupported", true}, {"reduceNumberOfRoundsBy", 0}, {"rodStrengthFactor", 0.875}, {"rodEnduranceFactor", 0.75}, {"quickTimeEventFactor", 0.75}}})}}}});
    // R3b: the world scene (positions in 32.32 fixed-point metres) and the difficulty settings' bounds; a menu scene beside it
    auto fx = [](double metres) { return static_cast<int64_t>(metres * 4294967296.0); };
    auto box = [&](const char* lo, const char* hi, double x0, double y0, double z0, double x1, double y1, double z1) {
        return json{{lo, {{"x", fx(x0)}, {"y", fx(y0)}, {"z", fx(z0)}}}, {hi, {{"x", fx(x1)}, {"y", fx(y1)}, {"z", fx(z1)}}}};
    };
    v.add("keen::SceneResource", g(530), {{"noBuildZones", json::array()}, {"resetPlayersOutOfBounds", {{"playableAreas", json::array()}}}});
    json area = box("areaMin", "areaMax", 359.5, 298, 9420.75, 1159.5, 448, 9770.25);
    area["flags"] = json::array({"BigDungeon"});
    v.add("keen::SceneResource", "509feadb-4c60-425f-9c7c-deeefd9b6920",
          {{"noBuildZones", json::array({box("worldBoxMin", "worldBoxMax", -364, -500, 6748, 2636, 1500, 10252)})},
           {"resetPlayersOutOfBounds", {{"marginHorizontal", 10.0}, {"playableAreas", json::array({area})}}}});
    v.add("keen::GameSettingsPresetsResource", "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
          {{"minValues", {{"enemyDamageFactor", 0.25}, {"dayTimeDuration", 120.0}, {"flameLevelFogRemoval", 1}}},
           {"maxValues", {{"enemyDamageFactor", 2.5}, {"dayTimeDuration", 3600.0}, {"flameLevelFogRemoval", 11}}}});
    return v;
}

struct Fixture {
    TreeView view = world();
    map::RegMap rm;
    Schema schema = generated_schema();
    std::unique_ptr<model::Source> src;
    std::unique_ptr<model::Model> m;
    explicit Fixture(const std::string& regmap_dir) {
        std::vector<std::string> errs;
        map::load_dir(regmap_dir, "server", std::string(64, '0'), &rm, &errs);
        src = model::tree_source(view, [this](const std::string& type, std::vector<KilnAssetKey>* out, std::string*) {
            for (const std::string& guid : view.types[type]) out->push_back(key_of(guid, type));
            return true;
        });
        m = std::make_unique<model::Model>(*src, rm, schema);
    }
    Value val(const std::string& reg, const std::string& id, const std::string& field) {
        std::string why;
        const auto* es = m->entries(reg, &why);
        check(es != nullptr, "entries of " + reg + ": " + why);
        for (size_t i = 0; i < es->size(); ++i)
            if ((*es)[i].id == id) {
                auto v = m->value(reg, i, field, &why);
                check(v.has_value(), reg + "." + field + " of " + id + ": " + why);
                return *v;
            }
        throw std::runtime_error("no entry " + id + " in " + reg);
    }
};

std::string ids_of(model::Model& m, const std::string& reg) {
    std::string why, out;
    const auto* es = m.entries(reg, &why);
    if (!es) return "ERR " + why;
    for (const auto& e : *es) out += (out.empty() ? "" : ",") + e.id;
    return out;
}

void client_only_source(const std::string& dir) {
    Fixture f(dir);
    auto& entries = f.rm.registries.at("balance").entries;
    entries.side = "client";
    entries.resource_type = "keen::MissingClientTable";
    std::string why;
    const auto* es = f.m->entries("balance", &why);
    check(es && es->empty(), "a client-only source on the server is intentionally empty: " + why);
    check(why == "client-only: not on this side", "empty source status: " + why);
    why.clear();
    check(f.m->entries("balance", &why) == es && why == "client-only: not on this side", "cached empty source retains its status");
    model::Need need; need.registries.insert("balance");
    BaseModel base; f.m->fill(need, &base);
    check(base.registries.count("balance") && base.registries.at("balance").empty(), "empty registry is present in the base");
    check(f.m->take_notes().empty(), "intentional source absence is not a failed read");
    Fixture client(dir);
    client.rm.side = "client";
    client.rm.registries.at("balance").entries = entries;
    check(!client.m->entries("balance", &why) && why.find("has no") != std::string::npos, "missing applicable client resource still fails: " + why);
}

void client_only_field(const std::string& dir) {
    Fixture f(dir);
    f.schema.registries.at("balance").fields.at("skillPointsPerLevel").side = "client";
    f.schema.registries.at("balance").fields.at("skillPointsPerLevel").joined_client = "localOnly";
    std::string why;
    auto value = f.m->value("balance", 0, "skillPointsPerLevel", &why);
    check(!value && why == "client-only: not on this side", "server does not read a client-owned field: " + why);
    check(!f.m->decoded().count("balance.skillPointsPerLevel"), "skipped fields are not decoded");
    model::Need need; need.fields["balance"] = {"levelCap", "skillPointsPerLevel"};
    BaseModel base; f.m->fill(need, &base);
    check(base.registries.at("balance")[0].fields.count("levelCap") &&
          !base.registries.at("balance")[0].fields.count("skillPointsPerLevel"), "shared fields remain, client fields are absent");
    check(f.m->take_notes().empty(), "client-owned field has no missing-value warning");
    Fixture client(dir); client.rm.side = "client";
    client.schema = f.schema;
    client.view.values[client.rm.registries.at("balance").entries.resource_guid]["skillPointsPerLevel"] = 2;
    check(client.val("balance", "game:balance", "skillPointsPerLevel") == Value::integer(2), "client reads its own field normally");
}

void client_only_list_leaf(const std::string& dir) {
    Fixture f(dir);
    auto& spec = f.schema.registries.at("recipes").fields.at("inputs");
    for (auto& leaf : spec.element_fields) if (leaf.name == "count") leaf.side = "client", leaf.joined_client = "localOnly";
    const auto server = f.val("recipes", "game:craft_planks", "inputs");
    check(server.list.size() == 1 && !server.list[0].leaf("count") && server.list[0].leaf("item"), "shared list does not decode a client-only leaf on server");
    Fixture c(dir); c.rm.side = "client"; c.schema = f.schema;
    const auto client = c.val("recipes", "game:craft_planks", "inputs");
    check(client.list[0].leaf("count") && *client.list[0].leaf("count") == Value::integer(3), "client decodes its local list leaf");
    const auto& map = f.rm.registries.at("recipes");
    std::vector<std::pair<std::string, json>> writes; std::string why;
    check(model::encode(map, map.rows.at("inputs"), spec, client, server, &writes, &why, "server") && writes.empty(),
          "whole-list writes do not write a client-only leaf on server: " + why);
}

void entries_and_ids(const std::string& dir) {
    Fixture f(dir);
    check(ids_of(*f.m, "items") == "game:material_t1_wood_logs,game:sword_t1,game:material_t1_wood_logs~00000003,game:item_000003ec",
          "items: names in lower case, the later of two equal names gets ~<guid8>, an unnamed item item_<id>: " + ids_of(*f.m, "items"));
    check(ids_of(*f.m, "recipes") == "game:craft_planks,game:craft_stew", "recipes from the one resource's array: " + ids_of(*f.m, "recipes"));
    check(ids_of(*f.m, "loot") == "game:material_t1_wood_logs,game:sword_t1", "loot keyed by the item's 32-bit id: " + ids_of(*f.m, "loot"));
    check(ids_of(*f.m, "drops") == "game:lootcontainer_enemy_a,game:drops_0000012d", "drop tables named after the template that uses them, else by GUID: " + ids_of(*f.m, "drops"));
    check(ids_of(*f.m, "balance") == "game:balance", "the one balance table: " + ids_of(*f.m, "balance"));
    check(ids_of(*f.m, "stations") == "game:sword_t1,game:station_b326e042,game:item_000003ec",
          "stations take the id of the item that builds them, else station_<id>: " + ids_of(*f.m, "stations"));
    check(ids_of(*f.m, "skills") == "game:skill_4475e8dd,game:skill_8efcc472,game:skill_a598792e", "skill nodes by their node id: " + ids_of(*f.m, "skills"));
    const auto* station = f.m->find("stations", "game:sword_t1");
    check(station && station->num == 0x4da88f73 && station->guid == g(501), "a station's number is its own 32-bit id (what recipes name), not its item's");
    check(ids_of(*f.m, "buffs") == "game:buff_cdbe9c80,game:buff_5f425faf", "buffs: buff_<32-bit id> (no debug name): " + ids_of(*f.m, "buffs"));
    check(ids_of(*f.m, "abilities") == "game:attack_player_staff_fixedanim_fireball_fast,game:npc_turn,game:npc_turn~0000025a",
          "abilities: the first part's name, a clash gets ~<guid8>: " + ids_of(*f.m, "abilities"));
    check(ids_of(*f.m, "lootRules") == "game:loot", "the one loot rules entry: " + ids_of(*f.m, "lootRules"));
    check(ids_of(*f.m, "randomLoot") == "game:labels_80943338,game:labels_d76791b1,game:world_00000258_00004000,game:world_00000258_00000300",
          "kind arrays: the label tables by their ids, then every scene resource's tables by GUID and the smallest node id of the chests "
          "that use them, never by index (a table no chest uses and an empty resource add none): " + ids_of(*f.m, "randomLoot"));
    {
        std::string why;
        const auto* rl = f.m->entries("randomLoot", &why);
        uint8_t k[16];
        kc::guid_parse(g(600), k);
        check(rl && rl->size() == 4 && (*rl)[0].num == 0x80943338u && (*rl)[0].guid.empty() && (*rl)[2].num == map::element_num(k, 0x4000) &&
                  (*rl)[3].num == map::element_num(k, 0x300) && (*rl)[3].num != (*rl)[2].num && (*rl)[3].place.element == 1,
              "numbers: a label table's id, a scene table's element_num over its resource's GUID bytes and its first chest's node id; no GUID");
        std::map<std::string, std::string> ids;
        std::map<std::string, uint32_t> nums;
        f.m->id_table(&ids, &nums);
        check(nums.at("randomLoot|game:world_00000258_00000300") == map::element_num(k, 0x300) && ids.at("randomLoot|game:labels_d76791b1").empty(),
              "the id table carries the numbers the live back-end finds the tables by");
        check(f.m->id_table_json()["registries"]["randomLoot"]["#" + std::to_string(0xd76791b1u)] == "game:labels_d76791b1", "keyed #<number>");
    }
    const auto* e = f.m->find("items", "GAME:SWORD_T1");
    check(e && e->num == 1002 && e->guid == g(2) && e->name == "Sword_T1", "find: case-insensitive, with GUID, number and name");
}

void values(const std::string& dir) {
    Fixture f(dir);
    f.rm.side = "client";  // this group also reads recipes.unlock, which only a client owns
    check(f.val("items", "game:material_t1_wood_logs", "maxStack") == Value::integer(10), "int");
    check(f.val("items", "game:sword_t1", "rarity") == Value::text("rare"), "enum: the game's name as Kiln's");
    // G11b: items.toolWear is Kiln's value (no game member): every item's base is the game's own one-point debit
    check(f.val("items", "game:sword_t1", "toolWear") == Value::integer(1) && f.val("items", "game:material_t1_wood_logs", "toolWear") == Value::integer(1),
          "toolWear: the game's own 1 per debit: " + f.val("items", "game:sword_t1", "toolWear").text_of());
    check(f.val("items", "game:sword_t1", "power") == Value::integer(11), "formula gear.power with the balance constants (seed 10, creep 0.15 at level 1: 11)");
    check(f.val("items", "game:sword_t1", "perks").text_of() == "[\"game:perk_strong\"]", "refList: perk GUIDs as Kiln ids, empty slots left out: " + f.val("items", "game:sword_t1", "perks").text_of());
    const Value in = f.val("recipes", "game:craft_planks", "inputs");
    check(in.text_of() == "[{\"category\":null,\"count\":3,\"item\":\"game:material_t1_wood_logs\"}]", "list of structs, ref by GUID, stackCount of the item stack: " + in.text_of());
    const Value cat = f.val("recipes", "game:craft_stew", "inputs");
    check(cat.text_of() == "[{\"category\":\"game:category_0000004d\",\"count\":4,\"item\":null}]", "an input category: its Kiln id and its own count: " + cat.text_of());
    check(f.val("recipes", "game:craft_planks", "duration") == Value::number(2.5), "time in seconds");
    check(f.val("recipes", "game:craft_planks", "unlock") == Value::text("always") && f.val("recipes", "game:craft_stew", "unlock") == Value::text("game"), "unlock");
    check(f.val("loot", "game:sword_t1", "stack.max") == Value::integer(1), "loot value");
    const Value walk = f.val("drops", "game:lootcontainer_enemy_a", "entries");
    check(walk.list.size() == 2 && walk.list[0].leaf("item")->t == "game:material_t1_wood_logs" && walk.list[1].leaf("weight")->d == 3.0 &&
              walk.list[0].leaf("chance")->d == 0.5,
          "inventoryWalk: the root's stacks, then each child group's: " + walk.text_of());
    check(f.val("balance", "game:balance", "xpPerLevel").text_of() == "[1000,2000,3000,4000,5000]", "a list of ints");
    check(f.val("balance", "game:balance", "levelCap") == Value::integer(50), "balance int");
    // dev.32: a recipe's station by the station's 32-bit id (the recipe's station GUID is empty); none: null
    check(f.val("recipes", "game:craft_planks", "station") == Value::text("game:sword_t1"), "recipes.station names the stations id");
    check(f.val("recipes", "game:craft_stew", "station").kind == Value::None, "a recipe without a station: none");
    check(f.val("stations", "game:sword_t1", "item") == Value::text("game:sword_t1") && f.val("stations", "game:station_b326e042", "item").kind == Value::None,
          "stations.item: the items id, none without one");
    check(f.val("stations", "game:item_000003ec", "npc") == Value::boolean(true) && f.val("stations", "game:sword_t1", "npc") == Value::boolean(false), "stations.npc");
    check(f.val("skills", "game:skill_4475e8dd", "cost") == Value::integer(3) && f.val("skills", "game:skill_8efcc472", "maxLevel") == Value::integer(3), "skills ints");
    check(f.val("skills", "game:skill_4475e8dd", "kind") == Value::text("active") && f.val("skills", "game:skill_8efcc472", "class") == Value::text("mage"),
          "skills enums: the game's names as Kiln's");
    check(f.val("skills", "game:skill_4475e8dd", "unlocks") == Value::text("game:sword_t1") && f.val("skills", "game:skill_8efcc472", "unlocks").kind == Value::None,
          "skills.unlocks: the ability item's id, none without one");
    check(f.val("buffs", "game:buff_cdbe9c80", "duration") == Value::number(5.0) && f.val("buffs", "game:buff_5f425faf", "duration") == Value::number(10.0), "buffs.duration (time)");
    check(f.val("buffs", "game:buff_cdbe9c80", "stacking") == Value::text("refresh") && f.val("buffs", "game:buff_5f425faf", "stacking") == Value::text("keep"), "buffs.stacking");
    check(f.val("buffs", "game:buff_cdbe9c80", "kind") == Value::text("rested") && f.val("buffs", "game:buff_5f425faf", "saved") == Value::boolean(false), "buffs read-only");
    check(f.val("buffs", "game:buff_5f425faf", "magnitude") == Value::number(3) && f.val("buffs", "game:buff_cdbe9c80", "magnitude").kind == Value::None,
          "buffs.magnitude: the buff's one whole or fractional config, null without one");
    check(f.val("buffs", "game:buff_5f425faf", "tick.interval") == Value::number(0.9), "buffs.tick.interval: the config its program maps (not the other time)");
    check(f.val("buffs", "game:buff_cdbe9c80", "tick.interval").kind == Value::None, "a program the row does not map: null, never a guess");
    check(f.val("abilities", "game:attack_player_staff_fixedanim_fireball_fast", "length") == Value::number(2.0), "abilities.length: the first part's length");
    check(f.val("abilities", "game:attack_player_staff_fixedanim_fireball_fast", "timing.release") == Value::number(0.65), "eventTime: the first spawn's time");
    check(f.val("abilities", "game:attack_player_staff_fixedanim_fireball_fast", "timing.cost") == Value::number(0.65), "eventTime: the first payment's time");
    check(f.val("abilities", "game:npc_turn~0000025a", "timing.hit") == Value::number(0.25), "eventTime of the other entry");
    // dev.32.2 (reg-abilities): each event of a kind as a list in the game's order ("[<Type>#*]"), its leaves from the event
    {
        const std::string fb = "game:attack_player_staff_fixedanim_fireball_fast";
        const Value rel = f.val("abilities", fb, "releases");
        check(rel.text_of() == "[{\"time\":0.65},{\"time\":0.9}]", "abilities.releases: every spawn in the game's order: " + rel.text_of());
        const Value cost = f.val("abilities", fb, "costs");
        check(cost.kind == Value::List && cost.list.size() == 2 && cost.list[0].leaf("ignore") && cost.list[0].leaf("ignore")->text_of() == "[\"mana\"]" &&
                  cost.list[0].leaf("mana") && *cost.list[0].leaf("mana") == Value::number(55) && cost.list[0].leaf("stamina")->kind == Value::None &&
                  cost.list[1].leaf("mana")->kind == Value::None && cost.list[1].leaf("ignore")->text_of() == "[]" && *cost.list[1].leaf("time") == Value::number(0.65),
              "abilities.costs: the ignore mask by Kiln names, a cost of the event's own, null without one: " + cost.text_of());
        const Value buff = f.val("abilities", fb, "buffs");
        check(buff.kind == Value::List && buff.list.size() == 1 && *buff.list[0].leaf("duration") == Value::number(4.0) && *buff.list[0].leaf("time") == Value::number(0.7),
              "abilities.buffs: the event's own buff time: " + buff.text_of());
        const Value imp = f.val("abilities", fb, "impulses");
        check(imp.kind == Value::List && imp.list.size() == 1 && *imp.list[0].leaf("upright.y") == Value::number(0.5) &&
                  *imp.list[0].leaf("oriented.z") == Value::number(-1.5) && *imp.list[0].leaf("duration") == Value::number(0.15),
              "abilities.impulses: the two pushes and the duration: " + imp.text_of());
        check(f.val("abilities", fb, "hits").text_of() == "[]" && f.val("abilities", fb, "effects").text_of() == "[{\"time\":0.63}]",
              "an ability without an event of a kind: an empty list; " + f.val("abilities", fb, "hits").text_of());
        check(f.val("abilities", "game:npc_turn~0000025a", "hits").text_of() == "[{\"duration\":0.4,\"time\":0.25}]",
              "abilities.hits: a hit's impact lifetime: " + f.val("abilities", "game:npc_turn~0000025a", "hits").text_of());
    }
    {
        std::string w;
        const auto* ab = f.m->entries("abilities", &w);
        check(ab && !f.m->value("abilities", 0, "timing.hit", &w) && !f.m->value("abilities", 1, "timing.release", &w),
              "an ability without such a moment has no value of it (an edit of it is refused per entry)");
    }
    check(f.val("lootRules", "game:loot", "rarityWeights.common") == Value::number(40.59) &&
              f.val("lootRules", "game:loot", "rarityWeights.legendary") == Value::number(5.29),
          "a fixed array's elements by index (globalRarityDropRates[i])");
    check(f.val("randomLoot", "game:labels_80943338", "rarity.common.mode") == Value::text("set") &&
              f.val("randomLoot", "game:labels_80943338", "rarity.uncommon.weight") == Value::number(40.26) &&
              f.val("randomLoot", "game:labels_80943338", "rarity.legendary.weight") == Value::number(0),
          "a label table's rarities: the game's mode names as Kiln's, the weights by index");
    check(f.val("randomLoot", "game:labels_d76791b1", "levelOffsetRange.max") == Value::number(3) &&
              f.val("randomLoot", "game:labels_d76791b1", "level.mode") == Value::text("none"),
          "a label table's range and level mode");
    check(f.val("randomLoot", "game:world_00000258_00004000", "levelOffset.mode") == Value::text("add") &&
              f.val("randomLoot", "game:world_00000258_00004000", "levelOffset.value") == Value::number(5) &&
              f.val("randomLoot", "game:world_00000258_00000300", "level.mode") == Value::text("set") &&
              f.val("randomLoot", "game:world_00000258_00000300", "level.value") == Value::number(12),
          "a scene table's offset and level, through the same rows");
    std::string why;
    const auto* items = f.m->entries("items", &why);
    check(!f.m->value("items", 0, "noSuchField", &why) && why.find("not in the schema") != std::string::npos, "an unknown field: " + why);
    (void)items;
}

void needs_and_compose(const std::string& dir) {
    Fixture f(dir);
    // Keep a viable stack in the affected group: removing its only stack is now refused, not guessed safe.
    auto& root = f.view.values[g(300)]["rootGroup"];
    root["stacks"].push_back(root["groups"][0]["stacks"][0]);
    std::vector<ModInput> mods(1);
    mods[0].id = "testmod";
    Batch b;
    std::vector<Refusal> refused;
    std::string err;
    const json doc = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"source", "content/a.json"},
                      {"edits", json::array({{{"registry", "items"}, {"entry", "remove"}, {"select", {{"id", "game:material_t1_wood_logs"}}}},
                                             {{"registry", "items"}, {"select", {{"id", "game:sword_t1"}}}, {"field", "maxStack"}, {"op", {{"mul", 4}}}}})}};
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "the batch parses: " + err);
    mods[0].batches.push_back(b);
    const model::Need need = model::needs_of(f.schema, mods);
    check(need.fields.at("items").count("maxStack") && need.fields.at("recipes").count("inputs") && need.fields.at("recipes").count("outputs") &&
              need.fields.at("drops").count("entries"),
          "needs: the edited field, and every reference field once an entry is removed");
    check(!need.fields.at("items").count("rarity"), "needs: nothing else of items");
    BaseModel base;
    f.m->fill(need, &base);
    check(base.registries.at("recipes").size() == 2 && base.registries.at("recipes")[0].fields.count("inputs"), "the base holds what was needed");
    check(!base.registries.at("items")[0].fields.count("rarity"), "and not more");
    const auto decoded = f.m->decoded();
    check(decoded.count("items.maxStack") && !decoded.count("items.rarity"), "decoded lazily");
    f.m->release();
    check(f.view.released, "release() lets the view go");
    std::string why;
    check(!f.m->value("items", 0, "rarity", &why), "after release nothing more is read: " + why);
    check(f.m->value("items", 1, "maxStack", &why).has_value(), "what was decoded stays");
    const Result r = compose(f.schema, base, {}, mods);
    bool recipe_gone = false, line = false;
    for (const EntryRef& x : r.removed) recipe_gone = recipe_gone || (x.registry == "recipes" && x.id == "game:craft_planks");
    for (const Line& l : r.lines) line = line || l.text.find("recipes game:craft_planks removed: inputs[0].item game:material_t1_wood_logs") != std::string::npos;
    check(recipe_gone && line, "a game recipe whose input the mod removed is removed with it, reported");
    const auto fo = r.fields.find(FieldRef{"items", "game:sword_t1", "maxStack"});
    check(fo != r.fields.end() && fo->second.result == Value::integer(4), "the edit composed over the decoded base (1 x 4)");
    bool drop_gone = false;
    for (const EntryRef& x : r.removed) drop_gone = drop_gone || (x.registry == "drops" && x.id == "game:lootcontainer_enemy_a");
    const auto drops = r.fields.find(FieldRef{"drops", "game:lootcontainer_enemy_a", "entries"});
    check(base.registries.at("drops")[0].drop_groups == std::vector<std::pair<size_t, size_t>>{{0, 2}, {2, 1}},
          "the copied model retains group spans independently of flat author-facing values");
    check(!drop_gone && drops != r.fields.end() && drops->second.result.list.size() == 3 &&
          drops->second.result.list[0].leaf("chance")->as_double() == 0 && drops->second.result.list[0].leaf("weight")->as_double() == 0 &&
          drops->second.result.list[1].leaf("item")->t == "game:sword_t1",
          "the drop table and its indices stay; only the removed item's stack is disabled");
}

void encode_writes(const std::string& dir) {
    Fixture f(dir);
    const auto& reg = f.rm.registries.at("balance");
    const FieldSpec* xp = f.schema.registry("balance")->field("xpPerLevel");
    const Value below = f.val("balance", "game:balance", "xpPerLevel");
    Value now = below;
    now.list[2] = Value::integer(3500);
    std::vector<std::pair<std::string, json>> w;
    std::string why;
    check(model::encode(reg, reg.rows.at("xpPerLevel"), *xp, now, below, &w, &why) && w.size() == 1 && w[0].first == "experienceNeedPerLevel[2]" && w[0].second == 3500,
          "an element of an indexed list: one write: " + why);
    now.list.push_back(Value::integer(1));
    w.clear();
    check(!model::encode(reg, reg.rows.at("xpPerLevel"), *xp, now, below, &w, &why) && why.find("cannot change") != std::string::npos, "a length change is refused: " + why);
    w.clear();
    check(model::encode(reg, reg.rows.at("levelCap"), *f.schema.registry("balance")->field("levelCap"), Value::integer(60), Value::integer(50), &w, &why) &&
              w.size() == 1 && w[0].first == "playerLevelCap" && w[0].second == 60,
          "an int field");
    w.clear();
    check(model::encode(reg, reg.rows.at("levelCap"), *f.schema.registry("balance")->field("levelCap"), Value::integer(50), Value::integer(50), &w, &why) && w.empty(),
          "nothing written where nothing changed");
}

void id_table(const std::string& dir) {
    Fixture f(dir);
    std::string why;
    f.m->entries("loot", &why);
    std::map<std::string, std::string> ids;
    std::map<std::string, uint32_t> nums;
    f.m->id_table(&ids, &nums);
    check(ids.at("items|game:sword_t1") == g(2) && nums.at("items|game:sword_t1") == 1002, "items: GUID and item id");
    check(ids.at("loot|game:sword_t1").empty() && nums.at("loot|game:sword_t1") == 1002, "loot: keyed by the item id");
    const json t = f.m->id_table_json();
    check(t["registries"]["items"][g(1)] == "game:material_t1_wood_logs" && t["decoder"] == model::kDecoderVersion, "the file's shape: " + t.dump().substr(0, 200));
    check(model::added_guid("items", "mymod:lantern") == "a0255f78-9e7f-5439-be52-9f7523f1f236", "a mod entry's GUID: UUIDv5 (Kiln.Blocks' namespace, registry:<registry>:<id>)");
}

// ---- the live bytes, through the game's reflection ----
struct BytesView final : kiln::boot_view::BaseView {
    std::map<std::string, std::string> res;  // guid -> bytes
    bool released = false;
    const char* source() const override { return "live"; }
    bool ready(std::string*) override { return true; }
    std::string digest() override { return released ? "" : "live-digest"; }
    KilnResult tree(std::string_view, size_t, size_t, uint64_t, std::string*, size_t*, size_t*, std::string* why) override { return *why = "bytes only", KILN_ERR_UNAVAILABLE; }
    KilnResult bytes(const KilnAssetKey& k, size_t, std::string* out, std::string* why) override {
        if (released) return *why = "released", KILN_ERR_UNAVAILABLE;
        const auto it = res.find(kc::guid_text(k.guid));
        if (it == res.end()) return *why = "none", KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    }
    void release() override { released = true; }
};

// 0.2.0-dev.32.2 (client-looks): a registry a player's own game owns, read from the client's own bytes (Kiln's live byte reader, as the
// stage reads at resources-ready). On the server its source is intentionally empty (no entry, no error, no read of the bundle); on
// the client its one entry holds what the bytes hold.
struct ClientLook {
    BytesView view;
    map::RegMap rm;
    Schema schema = generated_schema();
    std::unique_ptr<model::Source> src;
    std::unique_ptr<model::Model> m;
    std::vector<KilnAssetKey> keys;
    std::string type;
    int lists = 0;
    ClientLook(const std::string& dir, const std::string& side, const std::string& guid, const std::string& rtype, std::vector<uint8_t> bytes) : type(rtype) {
        std::vector<std::string> errs;
        map::load_dir(dir, side, std::string(64, '0'), &rm, &errs);
        view.res[guid] = std::string(bytes.begin(), bytes.end());
        keys.push_back(key_of(guid, rtype));
        src = model::live_source(view, [this](uint32_t t, std::vector<KilnAssetKey>* out) {
            ++lists;
            if (t == kiln::boot_gd::fnv1a32(type)) *out = keys;
            return true;
        });
        m = std::make_unique<model::Model>(*src, rm, schema);
    }
};

void client_look_server_side(const std::string& dir, const std::string& registry, const std::string& guid, const std::string& type,
                             std::vector<uint8_t> bytes) {
    ClientLook s(dir, "server", guid, type, std::move(bytes));
    std::string why;
    const auto* es = s.m->entries(registry, &why);
    check(es && es->empty() && why == "client-only: not on this side", registry + ": the server's source is empty by design: " + why);
    check(s.lists == 0 && s.src->keys_read().empty(), registry + ": the server never lists or reads the client's resource");
    model::Need need;
    need.registries.insert(registry);
    BaseModel base;
    s.m->fill(need, &base);
    check(base.registries.count(registry) && base.registries.at(registry).empty() && s.m->take_notes().empty(),
          registry + ": an empty registry in the server's base, and no failed read noted");
}

void difficulty_ui_model(const std::string& dir) {
    kc::rbtest::ui_bundle_types();
    const std::string ui = "46e14df6-fb8f-4f66-9463-e23b9e19e48e";
    client_look_server_side(dir, "difficultyUi", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    ClientLook c(dir, "client", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    check(ids_of(*c.m, "difficultyUi") == "game:difficulty_ui", "one entry on the client: " + ids_of(*c.m, "difficultyUi"));
    std::string why;
    for (size_t i = 0; i < 29; ++i) {
        const auto v = c.m->value("difficultyUi", 0, kc::rbtest::kUiOptions[i], &why);
        check(v && v->kind == Value::List, std::string(kc::rbtest::kUiOptions[i]) + ": a list: " + why);
        const std::vector<float> want = kc::rbtest::ui_steps(i);
        bool same = v->list.size() == want.size();
        for (size_t k = 0; same && k < want.size(); ++k) same = v->list[k] == Value::number(want[k]);
        check(same, std::string(kc::rbtest::kUiOptions[i]) + ": the bytes' steps in their order: " + v->to_json().dump());
    }
    check(c.m->take_notes().empty(), "no note on the client");
}

void fog_model(const std::string& dir) {
    kc::rbtest::fog_types();
    const std::string guid = "55ea8659-a6c6-400f-9734-2b392524400c";
    client_look_server_side(dir, "fog", guid, "keen::VolumetricFog3Resource", kc::rbtest::fog_bytes());
    ClientLook c(dir, "client", guid, "keen::VolumetricFog3Resource", kc::rbtest::fog_bytes());
    check(ids_of(*c.m, "fog") == "game:fog", "one entry on the client: " + ids_of(*c.m, "fog"));
    std::string why;
    // each named material is its element of the game's array (decorative 0 .. trees 4), never another's
    for (const auto& [field, want] : std::vector<std::pair<std::string, float>>{
             {"decorative.extinction", 0.1f}, {"decorative.density", 0.3f}, {"dangerous.extinction", 0.35f}, {"dangerous.density", 1.0f},
             {"deadly.extinction", 0.5f}, {"deadly.density", 0.4f}, {"cloud.extinction", 0.5f}, {"cloud.density", 1.0f},
             {"trees.extinction", 0.015f}, {"trees.density", 0.1f}, {"weather.rain", 0.00095f}, {"weather.snow", 0.0018f},
             {"weather.blizzard", 0.0018f}, {"barrier.dangerous", 0.35f}, {"barrier.deadly", 0.5f}, {"height.extinction", 0.15f},
             {"height.density", 0.0012f}}) {
        const auto v = c.m->value("fog", 0, field, &why);
        check(v && *v == Value::number(want), "fog." + field + ": " + (v ? v->to_json().dump() : why));
    }
    check(c.m->take_notes().empty(), "no note on the client");
}

void map_zoom_model(const std::string& dir) {
    kc::rbtest::ui_bundle_types();
    const std::string ui = "46e14df6-fb8f-4f66-9463-e23b9e19e48e";
    client_look_server_side(dir, "mapZoom", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    ClientLook c(dir, "client", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    check(ids_of(*c.m, "mapZoom") == "game:map_zoom", "one entry on the client: " + ids_of(*c.m, "mapZoom"));
    std::string why;
    const auto v = c.m->value("mapZoom", 0, "levels", &why);
    check(v && v->kind == Value::List && v->list.size() == 5, "five zoom levels: " + (v ? v->to_json().dump() : why));
    const float want[5] = {16, 8, 4, 2, 0.7f};
    for (size_t i = 0; v && i < v->list.size() && i < 5; ++i)
        check(v->list[i].leaf("scale") && *v->list[i].leaf("scale") == Value::number(want[i]) && v->list[i].keys.size() == 1,
              "level " + std::to_string(i) + ": its scale, nothing else of it: " + v->list[i].to_json().dump());
    check(c.m->take_notes().empty(), "no note on the client");
}

void intro_model(const std::string& dir) {
    kc::rbtest::ui_bundle_types();
    const std::string ui = "46e14df6-fb8f-4f66-9463-e23b9e19e48e";
    client_look_server_side(dir, "intro", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    ClientLook c(dir, "client", ui, "keen::FbUiBundle", kc::rbtest::ui_bundle_bytes());
    check(ids_of(*c.m, "intro") == "game:intro", "one entry on the client: " + ids_of(*c.m, "intro"));
    std::string why;
    for (const auto& [field, seconds] : std::vector<std::pair<std::string, double>>{{"logoFade", 1.6}, {"logoHold", 1.5}, {"afterLogos", 0.6}, {"menuFade", 1.75}}) {
        const auto v = c.m->value("intro", 0, field, &why);
        check(v && v->numeric() && std::abs(v->as_double() - seconds) < 1e-9, "intro." + field + ": seconds from the nanoseconds: " + (v ? v->to_json().dump() : why));
    }
    check(c.m->take_notes().empty(), "no note on the client");
}

// mapMarkerLooks: one entry per kind of marker, named by its own 32-bit id (game:marker_<8 hex>), never its place in the game's list:
// a reordered list gives the same ids, and each id keeps its own flag
void map_marker_looks_model(const std::string& dir) {
    kc::rbtest::marker_types();
    const std::string guid = "d165e819-f603-42a3-8f7d-827e9e8cb97a";
    const std::vector<std::pair<uint32_t, bool>> kinds = {{0x5f4e9d84u, false}, {0x1095684eu, true}, {0xa17072beu, true}, {0x0000002au, false}};
    client_look_server_side(dir, "mapMarkerLooks", guid, "keen::MapMarkerRegistryResource", kc::rbtest::marker_bytes(kinds));
    for (const bool reversed : {false, true}) {
        auto order = kinds;
        if (reversed) std::reverse(order.begin(), order.end());
        ClientLook c(dir, "client", guid, "keen::MapMarkerRegistryResource", kc::rbtest::marker_bytes(order));
        std::string want;
        for (const auto& [id, fast] : order) {
            char b[32];
            std::snprintf(b, sizeof b, "game:marker_%08x", id);
            want += (want.empty() ? "" : ",") + std::string(b);
        }
        check(ids_of(*c.m, "mapMarkerLooks") == want, "the kinds by their own ids, in the list's order: " + ids_of(*c.m, "mapMarkerLooks"));
        std::string why;
        for (const auto& [id, fast] : kinds) {
            char b[32];
            std::snprintf(b, sizeof b, "game:marker_%08x", id);
            const model::Entry* e = c.m->find("mapMarkerLooks", b);
            check(e && e->num == id, std::string(b) + ": found by its id, its number the kind's id");
            const auto& es = *c.m->entries("mapMarkerLooks", &why);
            const size_t i = static_cast<size_t>(e - es.data());
            const auto v = c.m->value("mapMarkerLooks", i, "fastTravelAction", &why);
            check(v && *v == Value::boolean(fast), std::string(b) + ": its own flag wherever the list puts it: " + (v ? v->to_json().dump() : why));
        }
        check(c.m->take_notes().empty(), "no note on the client");
    }
}

void live_bytes(const std::string& dir) {
    kc::rbtest::item_type();
    BytesView view;
    std::vector<KilnAssetKey> keys;
    auto make = [&](int n, uint16_t stack, const std::string& name) {
        std::string b(40 + name.size(), '\0');
        const uint32_t id = 1000 + n;
        std::memcpy(&b[0], &id, 4);
        kc::guid_parse(g(n), reinterpret_cast<uint8_t*>(&b[4]));
        std::memcpy(&b[0x14], &stack, 2);
        const int32_t rel = 40 - 0x18;
        const uint32_t len = static_cast<uint32_t>(name.size());
        std::memcpy(&b[0x18], &rel, 4);
        std::memcpy(&b[0x1c], &len, 4);
        std::memcpy(&b[40], name.data(), name.size());
        view.res[g(n)] = b;
        keys.push_back(key_of(g(n), "keen::ItemInfo"));
    };
    make(1, 99, "Material_T1_Wood_Logs");
    make(2, 1, "Sword_T1");
    map::RegMap rm;
    std::vector<std::string> errs;
    map::load_dir(dir, "server", std::string(64, '0'), &rm, &errs);
    const Schema schema = generated_schema();
    auto src = model::live_source(view, [&](uint32_t type, std::vector<KilnAssetKey>* out) {
        if (type != kiln::boot_gd::fnv1a32("keen::ItemInfo")) return true;
        *out = keys;
        return true;
    });
    model::Model m(*src, rm, schema);
    check(ids_of(m, "items") == "game:material_t1_wood_logs,game:sword_t1", "live: ids from the bytes' debug names: " + ids_of(m, "items"));
    std::string why;
    auto v = m.value("items", 0, "maxStack", &why);
    check(v && *v == Value::integer(99), "live: a u16 member through the reflection: " + why);
    check(m.find("items", "game:sword_t1")->guid == g(2), "live: the GUID member");
    check(m.digest() == "live-digest", "the base view's digest");
    m.release();
    check(view.released && m.digest() == "live-digest", "released: the view let go; the digest is kept");
}
// dev.32: an ability's timing from live bytes: the regmap's "subSequences[0].events[keen::actor::SpawnEntityEvent#0].time" picks the
// first event of that qualified type (an event of another namespace with the same last name is not it), its time in seconds
void live_event_times(const std::string& dir) {
    kc::rbtest::sequence_types();
    std::string b(0xc0, '\0');
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
    auto put64 = [&](size_t at, int64_t v) { std::memcpy(&b[at], &v, 8); };
    kc::guid_parse(g(700), reinterpret_cast<uint8_t*>(&b[0]));
    put32(0x10, 0x20 - 0x10), put32(0x14, 1);                // subSequences: one at 0x20
    put32(0x20, 0x40 - 0x20), put32(0x24, 4);                // events: four variants at 0x40
    put64(0x28, 2000000000);                                 // length 2 s
    put32(0x34, 0xb0 - 0x34), put32(0x38, 9);                // name "Fire_Cast" at 0xb0
    const uint32_t hashes[4] = {0x4e5c0937u, 0xc089f628u, 0x51e20bf3u, 0x51e20bf3u};  // pay, ds spawn, spawn, spawn
    const int64_t times[4] = {400000000, 500000000, 650000000, 900000000};
    for (size_t i = 0; i < 4; ++i) {
        const size_t v = 0x40 + i * 12, data = 0x70 + i * 0x10;  // 16-byte events at 0x70
        put32(v, hashes[i]), put32(v + 4, static_cast<uint32_t>(data - (v + 4))), put32(v + 8, 16);
        put64(data, times[i]);
    }
    std::memcpy(&b[0xb0], "Fire_Cast", 9);
    BytesView view;
    view.res[g(700)] = b;
    map::RegMap rm;
    std::vector<std::string> errs;
    map::load_dir(dir, "server", std::string(64, '0'), &rm, &errs);
    const Schema schema = generated_schema();
    auto src = model::live_source(view, [&](uint32_t type, std::vector<KilnAssetKey>* out) {
        if (type == kiln::boot_gd::fnv1a32("keen::actor::ActorSequenceResource")) out->push_back(key_of(g(700), "keen::actor::ActorSequenceResource"));
        return true;
    });
    model::Model m(*src, rm, schema);
    check(ids_of(m, "abilities") == "game:fire_cast", "live: an ability named by its first part: " + ids_of(m, "abilities"));
    std::string why;
    auto rel = m.value("abilities", 0, "timing.release", &why);
    check(rel && rel->as_double() > 0.6499 && rel->as_double() < 0.6501, "live: the first keen::actor::SpawnEntityEvent's time, not the other namespace's: " + why +
          (rel ? " " + rel->text_of() : ""));
    auto cost = m.value("abilities", 0, "timing.cost", &why);
    check(cost && cost->as_double() > 0.3999 && cost->as_double() < 0.4001, "live: the first payment's time: " + why);
    check(!m.value("abilities", 0, "timing.hit", &why), "live: no impact: no value");
    // dev.32.2: every event of the qualified type, in the game's order (the other namespace's spawn is none of them)
    auto rels = m.value("abilities", 0, "releases", &why);
    check(rels && rels->kind == Value::List && rels->list.size() == 2 && rels->list[1].leaf("time") && rels->list[1].leaf("time")->as_double() > 0.8999 &&
              rels->list[1].leaf("time")->as_double() < 0.9001,
          "live: abilities.releases are the two keen::actor::SpawnEntityEvent: " + why + (rels ? " " + rels->text_of() : ""));
    auto costs = m.value("abilities", 0, "costs", &why);
    check(costs && costs->kind == Value::List && costs->list.size() == 1, "live: abilities.costs: the one payment: " + why);
}
void byte_array_bounds(const std::string&) {
    std::vector<uint8_t> bytes(65560, 7);
    const int32_t rel = 16;
    uint32_t count = 21;
    std::memcpy(bytes.data(), &rel, 4);
    std::memcpy(bytes.data() + 4, &count, 4);
    kc::rbtest::byte_blob_type(0);
    json out;
    std::string why;
    check(model::bytes_member(bytes.data(), bytes.size(), "test::ByteBlob", "values", &out, &why) && out.size() == 21, "a bounded byte blob reads");
    check(model::bytes_member(bytes.data(), 24, "test::ByteBlob", "values", &out, &why) && out.is_null(), "a byte blob outside the resource is not read");
    count = 65537;
    std::memcpy(bytes.data() + 4, &count, 4);
    check(model::bytes_member(bytes.data(), bytes.size(), "test::ByteBlob", "values", &out, &why) && out.is_null(), "a long byte array is refused, not truncated");
    count = 21;
    std::memcpy(bytes.data() + 4, &count, 4);
    kc::rbtest::byte_blob_type(reinterpret_cast<uintptr_t>(bytes.data()) + 16);
    check(model::bytes_member(bytes.data(), bytes.size(), "test::ByteBlob", "values", &out, &why) && out.is_null(), "a failed guarded byte read is null");
    kc::rbtest::byte_blob_type(0);
    check(model::bytes_member(bytes.data(), bytes.size(), "test::ByteBlob", "", &out, &why) && out["values"].size() == 21, "a nested byte array also reads as numbers");
}
// R3b: the world's lists (single entry by GUID, the menu scene beside it left out), positions in metres, the difficulty bounds
void world_rules(const std::string& dir) {
    Fixture f(dir);
    check(ids_of(*f.m, "world") == "game:world", "the world scene, picked by its GUID among the scenes: " + ids_of(*f.m, "world"));
    check(ids_of(*f.m, "difficulty") == "game:difficulty", "the one settings resource: " + ids_of(*f.m, "difficulty"));
    const Value z = f.val("world", "game:world", "noBuildZones");
    check(z.list.size() == 1 && z.list[0].leaf("min.x")->d == -364 && z.list[0].leaf("min.y")->d == -500 && z.list[0].leaf("min.z")->d == 6748 &&
              z.list[0].leaf("max.x")->d == 2636 && z.list[0].leaf("max.y")->d == 1500 && z.list[0].leaf("max.z")->d == 10252,
          "a no-build zone's corners in metres from 32.32 fixed point: " + z.text_of());
    const Value a = f.val("world", "game:world", "playableAreas");
    check(a.list.size() == 1 && a.list[0].leaf("min.x")->d == 359.5 && a.list[0].leaf("max.z")->d == 9770.25,
          "a playable area's corners, fractions kept: " + a.text_of());
    check(f.val("difficulty", "game:difficulty", "enemyDamageFactor.max") == Value::number(2.5) &&
              f.val("difficulty", "game:difficulty", "enemyDamageFactor.min") == Value::number(0.25),
          "a factor's bounds");
    check(f.val("difficulty", "game:difficulty", "dayTimeDuration.max") == Value::number(3600) &&
              f.val("difficulty", "game:difficulty", "flameLevelFogRemoval.max") == Value::integer(11),
          "a duration's bound in seconds, a whole number's as an int");
    // the boot back-end's leaf values of a position: the game's fixed point, exact; out of the storage's range refused
    const auto& reg = f.rm.registries.at("world");
    const map::Row& px = reg.rows.at("noBuildZones[].min.x");
    const FieldSpec* spec = f.schema.registry("world")->field("noBuildZones[].min.x");
    json out;
    std::string why;
    check(spec && model::encode_leaf(*spec, px, Value::number(10252.5), &out, &why) && out.is_number_integer() &&
              out.get<int64_t>() == static_cast<int64_t>(10252.5 * 4294967296.0),
          "10252.5 m is the game's 32.32 fixed point: " + out.dump());
    check(spec && model::encode_leaf(*spec, px, Value::number(-0.25), &out, &why) && out.get<int64_t>() == -1073741824, "a negative fraction too: " + out.dump());
    check(spec && !model::encode_leaf(*spec, px, Value::number(1e300), &out, &why) && why.find("does not fit the game's storage") != std::string::npos,
          "a value past the storage is refused, never wrapped: " + why);
}
// R3b: a hooks registry (limits): one entry, no resource, its values from Kiln's hooks of the game's code
void hooks_registry(const std::string& dir) {
    model::set_hook_values([](const std::string& n, json* out, std::string* why) {
        if (n == "altarCap") return *out = 16, true;
        if (n == "giftRange") return *out = 50.0, true;
        return *why = "no such hook value", false;
    });
    {
        Fixture f(dir);
        check(ids_of(*f.m, "limits") == "game:limits", "the one limits entry: " + ids_of(*f.m, "limits"));
        check(f.val("limits", "game:limits", "maxAltars") == Value::integer(16) && f.val("limits", "game:limits", "giftingRange") == Value::number(50),
              "the game's values through the hooks' provider");
        const auto* e = f.m->find("limits", "game:limits");
        check(e && e->place.type == model::kHooksType && e->guid == model::added_guid("limits", "game:limits"), "no resource; the id table's GUID is fixed");
    }
    model::set_hook_values(nullptr);
    Fixture g(dir);
    std::string why;
    const auto* es = g.m->entries("limits", &why);
    check(es && es->size() == 1 && !g.m->value("limits", 0, "maxAltars", &why) && why.find("not here") != std::string::npos,
          "without Kiln's hooks: no value, with why: " + why);
}
void single_scalar_structs(const std::string&) {
    const uint32_t raw[3] = {4242, 7, 9};
    kc::rbtest::wrapped_id_type();
    json out;
    std::string why;
    check(model::bytes_member(raw, sizeof raw, "test::Wrapped", "id", &out, &why) && out.is_number() && out.get<uint32_t>() == 4242,
          "a one-scalar struct id reads as its number, not {\"value\": n} (got " + out.dump() + ")");
    check(model::bytes_member(raw, sizeof raw, "test::Wrapped", "pair", &out, &why) && out.is_object() && out["a"] == 7 && out["b"] == 9,
          "a struct of two members still reads as an object");
    check(model::bytes_member(raw, sizeof raw, "test::Wrapped", "", &out, &why) && out["id"] == 4242,
          "nested in the root too");
}
// dev.32 R2a: creatures are the templates with a creature's behaviour, with their template's ids; a field whose component a
// creature lacks is null; kind is the first behaviour it holds; its arsenal a reference by GUID alone; arsenals named after
// the creatures that use them; a perk's value is its one whole or fractional configuration.
void creatures_arsenals_perks(const std::string& dir) {
    Fixture f(dir);
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(410, "Enemy_Vukah_Melee", json::array({{{"$type", "Enemy01BehaviorState"}, {"combatCommitmentSetup", {{"view", {{"range", 18.0}}}}}},
                                                 {{"$type", "Level"}, {"dataStorage", json::array({7, 105})}},
                                                 {{"$type", "Faction"}, {"faction", "Vukah"}},
                                                 {{"$type", "EnemyArsenalReference"}, {"arsenal", g(501)}},
                                                 {{"$type", "DamageSusceptibility"}, {"dataStorage", json::array({0, 1, 1.5, 0.8, 1, 1, 1, 1, 1, 1.2, 2, 0, 0, 0, 0, 1, 1, 1, 1})}}}));
    tmpl(411, "Animal_Wildlife_Wolf", json::array({{{"$type", "Wildlife"}}, {{"$type", "Level"}, {"dataStorage", json::array({3, 10})}},
                                                    {{"$type", "Faction"}, {"faction", "Wildlife"}}, {{"$type", "ScaleComponent"}, {"uniformScale", 1.5}}}));
    tmpl(412, "enemy_vukah_melee", json::array({{{"$type", "ActiveNpcState"}}, {{"$type", "Faction"}, {"faction", "Player"}}}));  // a clash
    tmpl(413, "Prop_Crate", json::array({{{"$type", "Health"}}, {{"$type", "Faction"}, {"faction", "Environment"}}}));  // no creature
    json arsenals = json::array();
    auto attack = [](double chance, double range) { return json{{"guid", "none"}, {"description", {{"selectionChance", chance}, {"maxRange", range}}}}; };
    arsenals.push_back({{"guid", g(500)}, {"attacks", json::array()}});  // no creature uses it
    arsenals.push_back({{"guid", g(501)}, {"attacks", json::array({attack(1.0, 2.5), attack(0.5, 8.0)})}});
    f.view.add("keen::enemy::EnemyArsenalRegistryResource", g(550), {{"arsenals", arsenals}});
    f.view.add("keen::Perk", g(901), {{"debugName", "Perk_Max_Adder_Health_T7"},
                                     {"impactValues", {{"0x0a0c87e7", {{"$config", "Sint32ImpactConfig"}, {"value", 140}}},
                                                       {"0x36f06a47", {{"$config", "AttributeReferenceConfig"}, {"value", g(9)}}}}},
                                     {"perkArmorSetup", {{"isSet", false}, {"distribution", {{"fog", 0.0}}}}}});
    f.view.add("keen::Perk", g(902), {{"debugName", "Perk_Armor_Fog"}, {"impactValues", json::object()},
                                     {"perkArmorSetup", {{"isSet", true}, {"distribution", {{"fog", 0.03}}}}}});
    f.view.add("keen::Perk", g(903), {{"debugName", "Perk_Two_Values"},
                                     {"impactValues", {{"0x0a0c87e7", {{"$config", "FloatImpactConfig"}, {"value", 0.1}}},
                                                       {"0x63d242a0", {{"$config", "keen::impact::Sint32ImpactConfig"}, {"value", 2}}}}}});
    const std::string clash = "game:enemy_vukah_melee~" + g(412).substr(0, 8);
    check(ids_of(*f.m, "templates") == "game:lootcontainer_enemy_a,game:chest_b,game:enemy_vukah_melee,game:animal_wildlife_wolf," + clash + ",game:prop_crate",
          "templates: " + ids_of(*f.m, "templates"));
    check(ids_of(*f.m, "creatures") == "game:enemy_vukah_melee,game:animal_wildlife_wolf," + clash,
          "creatures: the templates with a creature's behaviour, each with its template's id (the clash suffix too): " + ids_of(*f.m, "creatures"));
    check(f.val("creatures", "game:enemy_vukah_melee", "kind") == Value::text("enemy") && f.val("creatures", "game:animal_wildlife_wolf", "kind") == Value::text("wildlife") &&
              f.val("creatures", clash, "kind") == Value::text("villager"), "kind: the behaviour component the template holds");
    check(f.val("creatures", "game:enemy_vukah_melee", "level") == Value::integer(7) && f.val("creatures", "game:enemy_vukah_melee", "levelMax") == Value::integer(105),
          "level and levelMax: the attribute's slots");
    check(f.val("creatures", "game:enemy_vukah_melee", "faction") == Value::text("vukah") && f.val("creatures", clash, "faction") == Value::text("player"), "faction");
    check(f.val("creatures", "game:enemy_vukah_melee", "resist.cut") == Value::number(1.5) && f.val("creatures", "game:enemy_vukah_melee", "resist.skillShot") == Value::number(2.0),
          "resistances by attribute slot");
    check(f.val("creatures", "game:enemy_vukah_melee", "sight.range") == Value::number(18.0), "sight: a template-only component");
    check(f.val("creatures", "game:animal_wildlife_wolf", "scale") == Value::number(1.5), "scale where the creature has one");
    check(f.val("creatures", "game:enemy_vukah_melee", "scale").kind == Value::None && f.val("creatures", clash, "level").kind == Value::None &&
              f.val("creatures", "game:animal_wildlife_wolf", "arsenal").kind == Value::None,
          "a field whose component the creature lacks is null, not an error");
    check(ids_of(*f.m, "arsenals") == "game:arsenal_" + g(500).substr(0, 8) + ",game:enemy_vukah_melee",
          "arsenals: named after the creature templates that use them, else by GUID: " + ids_of(*f.m, "arsenals"));
    check(f.val("creatures", "game:enemy_vukah_melee", "arsenal") == Value::text("game:enemy_vukah_melee"), "a creature's arsenal: a reference by GUID alone");
    const Value attacks = f.val("arsenals", "game:enemy_vukah_melee", "attacks");
    check(attacks.list.size() == 2 && attacks.list[0].leaf("chance")->d == 1.0 && attacks.list[1].leaf("maxRange")->d == 8.0,
          "an arsenal's attacks, a list of structs: " + attacks.text_of());
    check(ids_of(*f.m, "perks") == "game:perk_strong,game:perk_max_adder_health_t7,game:perk_armor_fog,game:perk_two_values",
          "perks keep the ids items.perks names them by: " + ids_of(*f.m, "perks"));
    check(f.val("perks", "game:perk_max_adder_health_t7", "value") == Value::number(140), "a perk's value: its one whole or fractional configuration");
    check(f.val("perks", "game:perk_armor_fog", "value").kind == Value::None, "a perk without one: null");
    check(f.val("perks", "game:perk_armor_fog", "armor.enabled") == Value::boolean(true) && f.val("perks", "game:perk_armor_fog", "armor.shroud") == Value::number(0.03),
          "a perk's armour");
    std::string why;
    const auto* ps = f.m->entries("perks", &why);
    check(ps && !f.m->value("perks", 3, "value", &why) && why.find("more than one value") != std::string::npos, "two candidate values: no guess: " + why);
    // traits: a creature's kind
    std::vector<ModInput> mods;
    model::Need need;
    need.registries.insert("creatures");
    need.traits.insert("creatures");
    BaseModel base;
    f.m->fill(need, &base);
    check(base.registries["creatures"].size() == 3 && base.registries["creatures"][0].traits.count("enemy") && base.registries["creatures"][1].traits.count("wildlife"),
          "a creature's kind is its trait (\"@has\": [\"enemy\"])");
}

// dev.32 TAME review: a wild animal's taming on the creatures registry, from its template's Wildlife: tameable (one bit of
// its features, a flag row), its steps, its favourite bait (a template by GUID alone); a creature with no Wildlife has none.
// dev.32 round 2: impacts are the templates that run an impact program: a projectile (the Projectile component first), an area;
// a lifetime (a dynamic component's time), a push-back (an enum config by its id; null where the configurations do not hold it, as
// the base view gives it, never a note per entry); a buff of a mapped program whose record lacks the time: null
void impacts_and_absent_configs(const std::string& dir) {
    Fixture f(dir);
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(420, "Projectile_Player_Staff_Fireball_1", json::array({{{"$type", "Impact"}}, {{"$type", "Projectile"}}, {{"$type", "LifeTime"}, {"lifeTime", 5.0}},
        {{"$type", "ImpactConfiguration"}, {"configValues", {{"0xe5254945", {{"$config", "PushBackForceConfig"}, {"value", "Small"}}}}}}}));
    tmpl(421, "Explosion_Player_Spell_Fireball_1", json::array({{{"$type", "Impact"}}, {{"$type", "LifeTime"}, {"lifeTime", 1.0}},
        {{"$type", "ImpactConfiguration"}, {"configValues", {{"0xe5254945", nullptr}}}}}));
    tmpl(422, "Prop_Crate", json::array({{{"$type", "Health"}}}));  // no impact program: no entry
    f.view.values[g(520)]["buffs"].push_back({{"buffTypeId", 0x2771d636u}, {"slot", "Debuff"}, {"applyType", "ResetTime"}, {"defaultLifeTime", 0.3},
                                              {"isSaved", false}, {"impact", "11dc1506-843b-4034-8d54-6a17dfc9682a"},
                                              {"impactValues", {{"0xe21b4b72", nullptr}}}});  // the world's buff collection, one record more
    check(ids_of(*f.m, "impacts") == "game:projectile_player_staff_fireball_1,game:explosion_player_spell_fireball_1", "impacts: " + ids_of(*f.m, "impacts"));
    check(f.val("impacts", "game:projectile_player_staff_fireball_1", "kind") == Value::text("projectile") &&
              f.val("impacts", "game:explosion_player_spell_fireball_1", "kind") == Value::text("area"),
          "kind: a projectile when the template holds a Projectile, else an area");
    check(f.val("impacts", "game:projectile_player_staff_fireball_1", "lifetime") == Value::number(5.0), "lifetime: a time");
    check(f.val("impacts", "game:projectile_player_staff_fireball_1", "pushBack") == Value::text("small"), "pushBack: the config's game name as Kiln's");
    check(f.val("impacts", "game:explosion_player_spell_fireball_1", "pushBack").kind == Value::None, "an impact without the config: null");
    check(f.val("buffs", "game:buff_2771d636", "tick.interval").kind == Value::None, "a buff of a mapped program without the time: null");
    for (const std::string& n : f.m->take_notes())
        check(n.find("impacts.pushBack") == std::string::npos && n.find("tick.interval") == std::string::npos, "no note for an absent config: " + n);
}

// dev.32 R2d: a buff's raw map (buffs.configs): every config of its record by id, each with its own kind (an enum config with its
// value names, a reference read as such), the keys that are its magnitude or its tick interval (covers, so a raw edit of them
// composes as that field), the base cache keeping the covers, and a key edit's need decoding the map with the named fields
void raw_map_configs(const std::string& dir) {
    Fixture f(dir);
    f.view.values[g(520)]["buffs"].push_back({{"buffTypeId", 0x2771d636u}, {"slot", "Debuff"}, {"applyType", "ResetTime"}, {"defaultLifeTime", 0.3},
                                              {"isSaved", false}, {"impact", "11dc1506-843b-4034-8d54-6a17dfc9682a"},
                                              {"impactValues", {{"0xe21b4b72", {{"$config", "TimeImpactConfig"}, {"value", 0.2}}},
                                                                {"0xc24ecbbb", {{"$config", "FloatImpactConfig"}, {"value", -0.5}}},
                                                                {"0xe5254945", {{"$config", "PushBackForceConfig"}, {"value", "Small"}, {"$values", {"None", "Small", "Big"}}}},
                                                                {"0x5adb2644", {{"$config", "BuffImpactConfig"}, {"value", "11ba3313-8166-481a-933f-000000000001"}}},
                                                                {"0x0a0c87e7", {{"$config", "Uint32ImpactConfig"}, {"value", 4}}}}}});
    std::string kind;
    Value v;
    std::vector<std::string> names;
    const Value burn = f.val("buffs", "game:buff_5f425faf", "configs");
    check(burn.kind == Value::Struct && burn.keys == std::vector<std::string>{"0x765574f2", "0xe21b4b72", "0xfe2ff8bc"}, "configs: the record's keys, in order");
    check(map_cell(burn, "0xfe2ff8bc", &kind, &v) && kind == "sint32" && v == Value::integer(3), "a Sint32 config: sint32, a whole number");
    check(map_cell(burn, "0x765574f2", &kind, &v) && kind == "time" && v == Value::number(0.9), "a time config: time, in seconds");
    const Value shock = f.val("buffs", "game:buff_2771d636", "configs");
    check(map_cell(shock, "0xc24ecbbb", &kind, &v) && kind == "float" && v == Value::number(-0.5), "a float config");
    check(map_cell(shock, "0xe5254945", &kind, &v, &names) && kind == "enum" && v == Value::text("Small") && names == std::vector<std::string>{"None", "Small", "Big"},
          "an enum config: the game's value name and its value names");
    check(map_cell(shock, "0x5adb2644", &kind, &v) && kind == "reference" && v.kind == Value::Text, "a buff reference config: read as a reference");
    check(map_cell(shock, "0x0a0c87e7", &kind, &v) && kind == "uint32" && v == Value::integer(4), "a Uint32 config: uint32");
    const Value rested = f.val("buffs", "game:buff_cdbe9c80", "configs");
    check(rested.kind == Value::Struct && rested.keys.empty(), "a record without configs: an empty map, never null");
    // a key edit needs the map, and the fill decodes the named fields with it and says which keys are theirs
    Batch b;
    std::vector<Refusal> rf;
    std::string err;
    check(parse_batch(std::string(R"({"ir": 1, "mod": "m", "stage": "alter", "edits": [{"registry": "buffs", "select": {"id": "game:buff_5f425faf"}, "field": "configs.0xfe2ff8bc", "op": 4}]})"),
                      f.schema, &b, &rf, &err) && rf.empty(), "a key edit parses: " + err);
    ModInput m;
    m.id = "m", m.batches = {b};
    const model::Need need = model::needs_of(f.schema, {m});
    check(need.fields.count("buffs") && need.fields.at("buffs").count("configs") && !need.fields.at("buffs").count("configs.0xfe2ff8bc"), "a key edit needs its map");
    BaseModel base;
    f.m->fill(need, &base);
    const BaseModel::Entry* e = nullptr;
    const BaseModel::Entry* sh = nullptr;
    for (const auto& x : base.registries["buffs"]) {
        if (x.id == "game:buff_5f425faf") e = &x;
        if (x.id == "game:buff_2771d636") sh = &x;
    }
    check(e && e->fields.count("configs") && e->fields.count("magnitude") && e->fields.count("tick.interval"), "the map with the named fields it can be");
    check(e && e->covers == std::map<std::string, std::string>{{"configs.0x765574f2", "tick.interval"}, {"configs.0xfe2ff8bc", "magnitude"}},
          "covers: the burn's magnitude (its one Sint32 or float config) and tick interval (its program's config)");
    check(sh && sh->covers == std::map<std::string, std::string>{{"configs.0xc24ecbbb", "magnitude"}, {"configs.0xe21b4b72", "tick.interval"}},
          "the shock: its one float config is its magnitude (a Uint32 config is no amount the row names), its program's wait its tick");
    const Result r = compose(f.schema, base, {}, {m});
    const auto mag = r.fields.find(FieldRef{"buffs", "game:buff_5f425faf", "magnitude"});
    check(mag != r.fields.end() && mag->second.result == Value::number(4) && mag->second.chain.back().raw_map == "configs.0xfe2ff8bc" &&
              !r.fields.count(FieldRef{"buffs", "game:buff_5f425faf", "configs.0xfe2ff8bc"}),
          "the decoded base composes a covered key as its named field");
}

// dev.32 R2d: the model reads a record's configurations from the game's bytes by config id ("0x%08x", never a program's name for
// them), each with its type and an enum config's value names (model_bytes.cpp over gd::configs_at); the raw map's decode
// (configMap) gives each key its kind
void raw_map_live_bytes(const std::string&) {
    kc::rbtest::config_types();
    std::string b(0x80, '\0');
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); };
    auto put64 = [&](size_t at, int64_t v) { std::memcpy(&b[at], &v, 8); };
    put32(0x00, 0x10 - 0x00), put32(0x04, 3);  // simple: three variants at 0x10
    put32(0x08, 0), put32(0x0c, 0);           // scaled: none
    const uint32_t hashes[3] = {0x1001, 0x1002, 0x1003}, sizes[3] = {8, 16, 8};
    const size_t data[3] = {0x40, 0x50, 0x60};
    for (size_t i = 0; i < 3; ++i) {
        const size_t v = 0x10 + i * 12;
        put32(v, hashes[i]), put32(v + 4, static_cast<uint32_t>(data[i] - (v + 4))), put32(v + 8, sizes[i]);
    }
    put32(0x40, 0xfe2ff8bc), put32(0x44, 3);               // Sint32 3
    put32(0x50, 0x765574f2), put64(0x58, 900000000);       // Time 0.9 s
    put32(0x60, 0xe5254945), b[0x64] = 1;                  // PushBackForce Small
    json out;
    std::string why;
    check(model::bytes_member(b.data(), b.size(), "test::Buffish", "impactValues", &out, &why) && out.is_object() && out.size() == 3,
          "the configurations by id: " + out.dump() + " " + why);
    check(out.contains("0xfe2ff8bc") && out["0xfe2ff8bc"]["$config"] == "Sint32ImpactConfig" && out["0xfe2ff8bc"]["value"] == 3,
          "a Sint32 config: its type and value, keyed by its id");
    check(out.contains("0x765574f2") && out["0x765574f2"]["$config"] == "TimeImpactConfig" && out["0x765574f2"]["value"].is_number() &&
              out["0x765574f2"]["value"].get<double>() > 0.899 && out["0x765574f2"]["value"].get<double>() < 0.901,
          "a time config in seconds: " + out.dump());
    check(out.contains("0xe5254945") && out["0xe5254945"]["value"] == "Small" && out["0xe5254945"]["$values"] == json::array({"None", "Small", "Big"}),
          "an enum config: the game's name and every value name of its enum");
    map::RegistryMap rm;
    map::Row row;
    row.field = "configs", row.conv = "configMap", row.paths = {"impactValues"};
    FieldSpec f;
    f.name = "configs", f.type = FieldType::Map;
    model::MemberFn get = [&](const std::string& path, json* o, std::string* w) { return model::bytes_member(b.data(), b.size(), "test::Buffish", path, o, w); };
    const auto v = model::decode(rm, row, f, get, nullptr, {}, &why);
    std::string kind;
    Value cell;
    std::vector<std::string> names;
    check(v && map_cell(*v, "0xfe2ff8bc", &kind, &cell) && kind == "sint32" && cell == Value::integer(3), "decode: a sint32 key");
    check(v && map_cell(*v, "0x765574f2", &kind, &cell) && kind == "time", "decode: a time key");
    check(v && map_cell(*v, "0xe5254945", &kind, &cell, &names) && kind == "enum" && cell == Value::text("Small") && names.size() == 3, "decode: an enum key");
}

// dev.32 J1c: an item's impact configs as items fields (a gem's scaled damage and debuff duration, a food's buff duration, its
// bonus, a potion's heal), read from the config the item holds whatever its kind (the live source gives a config as its struct's
// members, "value" one of them); an item without one reads null, never a note; an impact's sphere radius (its shape's one member,
// the first sphere of its normal collider) and gravity factor, null where the template has none
void item_configs_and_impact_shapes(const std::string& dir) {
    Fixture f(dir);
    f.view.add("keen::ItemInfo", g(30), {{"itemId", 1030}, {"objectId", g(30)}, {"debugName", "T1_Gem_GemOfBleeding"}, {"maxStackSize", 1},
        {"impactValues", {{"0x5e34f09b", {{"$config", "ScaledSint32ImpactConfig"}, {"scaleFactor", 2.6}, {"function", "WeaponPowerCreep"}, {"value", 8}}},
                          {"0x3ff81f2b", {{"$config", "ScaledTimeImpactConfig"}, {"scaleFactor", 0.5}, {"value", 6.0}}}}}});
    f.view.add("keen::ItemInfo", g(31), {{"itemId", 1031}, {"objectId", g(31)}, {"debugName", "Food_T6_dish_hydration_CoffeeBlack"}, {"maxStackSize", 10},
        {"impactValues", {{"0xbee6d4a9", {{"$config", "TimeImpactConfig"}, {"value", 3300.0}}},
                          {"0x6fcbc14e", {{"$config", "Sint32ImpactConfig"}, {"value", 30}}},
                          {"0x0f614860", {{"$config", "FloatImpactConfig"}, {"value", 0.06}}}}}});
    f.view.add("keen::ItemInfo", g(32), {{"itemId", 1032}, {"objectId", g(32)}, {"debugName", "Consumable_Potion_Health_T4"}, {"maxStackSize", 10},
        {"impactValues", {{"0xbbe4bf53", {{"$config", "Sint32ImpactConfig"}, {"value", 800}}}}}});
    // items 0.1.4: the amounts of the buffs items apply (a bandage's heal share, a mana-over-time potion's gain, a spell's whole one)
    f.view.add("keen::ItemInfo", g(33), {{"itemId", 1033}, {"objectId", g(33)}, {"debugName", "Consumable_Bandage_T1"}, {"maxStackSize", 20},
        {"impactValues", {{"0x703d61ca", {{"$config", "FloatImpactConfig"}, {"value", 0.04}}}}}});
    f.view.add("keen::ItemInfo", g(34), {{"itemId", 1034}, {"objectId", g(34)}, {"debugName", "Ammo_T1_Spell_ManaLeechBeam_Channel_lvl5"}, {"maxStackSize", 1},
        {"impactValues", {{"0xec54a581", {{"$config", "Sint32ImpactConfig"}, {"value", 10}}}}}});
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    auto sphere = [](double r) {
        return json{{"$type", "ColliderResourceComponent"}, {"colliders", json::array({{{"dataArray", json::array({
            {{"$type", "keen::ecs::BoxColliderData"}, {"shape", {{"halfSize", {1, 1, 1}}}}},
            {{"$type", "keen::ecs::SphereColliderData"}, {"shape", {{"radius", r}}}}})}}})}};
    };
    tmpl(430, "Projectile_Player_Staff_Fireball_1", json::array({{{"$type", "Impact"}}, {{"$type", "Projectile"}}, sphere(0.25),
        {{"$type", "StaticGravityModifier"}, {"modifier", 0.1}}}));
    tmpl(431, "Explosion_Box_Area", json::array({{{"$type", "Impact"}}, {{"$type", "ColliderResourceComponent"}, {"colliders", json::array({{{"dataArray", json::array({
        {{"$type", "keen::ecs::BoxColliderData"}, {"shape", {{"halfSize", {2, 2, 2}}}}}})}}})}}}));
    check(f.val("items", "game:t1_gem_gemofbleeding", "gem.damage") == Value::number(8), "gem.damage: a scaled whole-number config's value");
    check(f.val("items", "game:t1_gem_gemofbleeding", "gem.debuffDuration") == Value::number(6.0), "gem.debuffDuration: a scaled time config's seconds");
    check(f.val("items", "game:food_t6_dish_hydration_coffeeblack", "buff.duration") == Value::number(3300.0), "buff.duration: a time config");
    check(f.val("items", "game:food_t6_dish_hydration_coffeeblack", "bonus.stamina") == Value::number(30) &&
              f.val("items", "game:food_t6_dish_hydration_coffeeblack", "bonus.meleeDamage") == Value::number(0.06), "a food's bonus amounts");
    check(f.val("items", "game:consumable_potion_health_t4", "restore.health") == Value::number(800), "restore.health: a potion's heal");
    check(f.val("items", "game:consumable_potion_health_t4", "gem.damage").kind == Value::None &&
              f.val("items", "game:t1_gem_gemofbleeding", "buff.duration").kind == Value::None, "an item without the config: null");
    check(f.val("items", "game:consumable_bandage_t1", "restore.healthShare") == Value::number(0.04) &&
              f.val("items", "game:ammo_t1_spell_manaleechbeam_channel_lvl5", "restore.manaGain") == Value::number(10) &&
              f.val("items", "game:consumable_bandage_t1", "restore.manaGain").kind == Value::None, "the amounts of the buffs items apply");
    check(f.val("impacts", "game:projectile_player_staff_fireball_1", "radius") == Value::number(0.25), "radius: the first sphere's");
    check(f.val("impacts", "game:projectile_player_staff_fireball_1", "gravity") == Value::number(0.1), "gravity: the factor of its own");
    check(f.val("impacts", "game:explosion_box_area", "radius").kind == Value::None && f.val("impacts", "game:explosion_box_area", "gravity").kind == Value::None,
          "an impact of another shape, without a gravity factor: null");
    for (const std::string& n : f.m->take_notes())
        check(n.find("gem.") == std::string::npos && n.find("buff.duration") == std::string::npos && n.find("impacts.radius") == std::string::npos &&
                  n.find("impacts.gravity") == std::string::npos, "no note for an absent value: " + n);
}

void creatures_taming(const std::string& dir) {
    Fixture f(dir);
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(420, "FoodBait_T2_Dog", json::array({{{"$type", "FoodBait"}}}));
    tmpl(421, "Animal_Wildlife_Dog_05_white_AG2", json::array({{{"$type", "Wildlife"}, {"enabledFeatures", json::array({"Roaming", "Flee", "Tameable", "RunAway"})},
                                                                 {"tamingSetup", {{"favoriteFood", g(420)}, {"necessaryTamingSteps", 2}}}}}));
    tmpl(422, "Animal_Wildlife_Deer", json::array({{{"$type", "Wildlife"}, {"enabledFeatures", json::array({"Roaming", "Flee"})},
                                                     {"tamingSetup", {{"favoriteFood", "none"}, {"necessaryTamingSteps", 0}}}}}));
    tmpl(423, "Enemy_Vukah_Melee", json::array({{{"$type", "Enemy01BehaviorState"}}}));
    check(f.val("creatures", "game:animal_wildlife_dog_05_white_ag2", "tameable") == Value::boolean(true), "tameable: the Tameable bit of its features");
    check(f.val("creatures", "game:animal_wildlife_deer", "tameable") == Value::boolean(false), "a wild animal without the bit is not tameable");
    check(f.val("creatures", "game:animal_wildlife_dog_05_white_ag2", "tamingSteps") == Value::integer(2), "tamingSteps: its template's steps");
    check(f.val("creatures", "game:animal_wildlife_dog_05_white_ag2", "favoriteBait") == Value::text("game:foodbait_t2_dog"),
          "favoriteBait: the bait's template by GUID: " + f.val("creatures", "game:animal_wildlife_dog_05_white_ag2", "favoriteBait").text_of());
    check(f.val("creatures", "game:animal_wildlife_deer", "favoriteBait").kind == Value::None, "no favourite bait: none");
    check(f.val("creatures", "game:enemy_vukah_melee", "tameable").kind == Value::None && f.val("creatures", "game:enemy_vukah_melee", "tamingSteps").kind == Value::None &&
              f.val("creatures", "game:enemy_vukah_melee", "favoriteBait").kind == Value::None,
          "a creature with no Wildlife has no taming: null");
}

// dev.32 R3c: storage entries are the templates with an inventory or a water source's component, with their template's ids;
// craftingStock and water are whether the template holds the component (never null), areaDeposit a value of the crafting
// stock component (null on a template without it); traits container and station.
void storage_registry(const std::string& dir) {
    Fixture f(dir);
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(430, "Prop_Decoration_T1_Storage_24_Magic", json::array({{{"$type", "InventoryCraftingStock"}, {"canReceiveAreaDeposit", true}},
                                                                   {{"$type", "InventorySetup"}, {"genericSlotCount", 24}}}));
    tmpl(431, "Prop_Decoration_T1_Storage_24", json::array({{{"$type", "InventorySetup"}, {"genericSlotCount", 24}}}));
    tmpl(432, "T1_Charcoal_Kiln_Factory", json::array({{{"$type", "FactoryStation"}}, {{"$type", "InventorySetup"}, {"genericSlotCount", 4}}}));
    tmpl(433, "Prop_NPC_Water_Well_a", json::array({{{"$type", "Fuel"}}, {{"$type", "FuelCraftingStock"}}}));
    tmpl(434, "Prop_Crate_Plain", json::array({{{"$type", "Health"}}}));  // no inventory, no water: no entry
    tmpl(435, "Scatter_Coffeetree_Refill", json::array({{{"$type", "InventoryCraftingStock"}, {"canReceiveAreaDeposit", false}},
                                                         {{"$type", "InventorySetup"}}}));
    check(ids_of(*f.m, "storage") == "game:prop_decoration_t1_storage_24_magic,game:prop_decoration_t1_storage_24,game:t1_charcoal_kiln_factory,"
                                     "game:prop_npc_water_well_a,game:scatter_coffeetree_refill",
          "storage: the templates with an inventory or a water source's component, with their template's ids: " + ids_of(*f.m, "storage"));
    check(f.val("storage", "game:prop_decoration_t1_storage_24_magic", "craftingStock") == Value::boolean(true) &&
              f.val("storage", "game:scatter_coffeetree_refill", "craftingStock") == Value::boolean(true),
          "craftingStock: the template holds the crafting stock component");
    check(f.val("storage", "game:prop_decoration_t1_storage_24", "craftingStock") == Value::boolean(false) &&
              f.val("storage", "game:prop_npc_water_well_a", "craftingStock") == Value::boolean(false),
          "an ordinary chest and a well are no crafting stock: false, never null");
    check(f.val("storage", "game:prop_decoration_t1_storage_24_magic", "areaDeposit") == Value::boolean(true) &&
              f.val("storage", "game:scatter_coffeetree_refill", "areaDeposit") == Value::boolean(false),
          "areaDeposit: the crafting stock's own switch");
    check(f.val("storage", "game:prop_decoration_t1_storage_24", "areaDeposit").kind == Value::None, "areaDeposit of a container that is no crafting stock: null");
    check(f.val("storage", "game:prop_npc_water_well_a", "water") == Value::boolean(true) &&
              f.val("storage", "game:prop_decoration_t1_storage_24_magic", "water") == Value::boolean(false),
          "water: the well holds the water source's component, the chest does not");
    model::Need need;
    need.registries.insert("storage");
    need.traits.insert("storage");
    BaseModel base;
    f.m->fill(need, &base);
    const auto& es = base.registries["storage"];
    check(es.size() == 5 && es[0].traits.count("container") && !es[0].traits.count("station") && es[2].traits.count("container") &&
              es[2].traits.count("station") && !es[3].traits.count("container"),
          "traits: container (an inventory), station (a production station)");
}

// loot-registry (storage 0.1.2, creatures 0.1.3): a loot chest's or loot container's random loot is the template's RandomLootSlotCount and
// RandomLoot (null on a template without them: a station or a villager); loot.slotsCap is the container's slot count (the inventory
// setup's availableSlotCount), also on a container without random loot, null on a template without an inventory (a creature's)
void storage_loot_registry(const std::string& dir) {
    Fixture f(dir);
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(440, "LootChest_Random_silver_noMultiplayerScaling",
         json::array({{{"$type", "InventorySetup"}, {"genericSlotCount", 8}, {"availableSlotCount", 8}},
                      {{"$type", "RandomLootSlotCount"}, {"slotsMin", 1}, {"slotsMax", 4}}, {{"$type", "RandomLoot"}, {"disableRandomLoot", false}}}));
    tmpl(441, "LootContainer_Enemy_Corpse_Goat",
         json::array({{{"$type", "InventorySetup"}, {"genericSlotCount", 8}, {"availableSlotCount", 8}},
                      {{"$type", "RandomLootSlotCount"}, {"slotsMin", 2}, {"slotsMax", 6}}, {{"$type", "RandomLoot"}, {"disableRandomLoot", true}}}));
    tmpl(442, "Prop_Decoration_T1_Storage_24", json::array({{{"$type", "InventorySetup"}, {"genericSlotCount", 24}, {"availableSlotCount", 24}}}));
    tmpl(443, "Prop_NPC_Water_Well_a", json::array({{{"$type", "Fuel"}}, {{"$type", "FuelCraftingStock"}}}));  // a water source: no inventory
    const std::string silver = "game:lootchest_random_silver_nomultiplayerscaling", corpse = "game:lootcontainer_enemy_corpse_goat";
    check(f.val("storage", silver, "loot.slots.min") == Value::integer(1) && f.val("storage", silver, "loot.slots.max") == Value::integer(4) &&
              f.val("storage", silver, "loot.disabled") == Value::boolean(false),
          "a loot chest: its template's two numbers and its switch");
    check(f.val("storage", corpse, "loot.slots.min") == Value::integer(2) && f.val("storage", corpse, "loot.slots.max") == Value::integer(6) &&
              f.val("storage", corpse, "loot.disabled") == Value::boolean(true),
          "a loot container: its own values");
    check(f.val("storage", "game:prop_decoration_t1_storage_24", "loot.slots.min").kind == Value::None &&
              f.val("storage", "game:prop_decoration_t1_storage_24", "loot.slots.max").kind == Value::None &&
              f.val("storage", "game:prop_decoration_t1_storage_24", "loot.disabled").kind == Value::None,
          "the chest fixture rolls no random loot: null, never zero");
    check(f.val("storage", silver, "loot.slotsCap") == Value::integer(8) && f.val("storage", corpse, "loot.slotsCap") == Value::integer(8) &&
              f.val("storage", "game:prop_decoration_t1_storage_24", "loot.slotsCap") == Value::integer(24),
          "loot.slotsCap: the container's slot count, also where it rolls no random loot");
    check(f.val("storage", "game:prop_npc_water_well_a", "loot.slotsCap").kind == Value::None, "a water source holds no inventory: null");
    model::Need need;
    need.registries.insert("storage");
    BaseModel base;
    f.m->fill(need, &base);
    check(base.registries["storage"].size() == 4, "the loot containers are storage entries beside the chests: " + std::to_string(base.registries["storage"].size()));
}

// EMBER Q1a (dev.32 jace-b1): the glider's flight values and the altar slot as items fields; the material a block or terrain
// item places as read-only references to the materials registries, by the one byte the item holds (128..255: a building
// material, game:building_<n - 128>; 1..127: a terrain material, game:terrain_<n>); balance's gem salvage and fishing.
void ember_item_fields(const std::string& dir) {
    Fixture f(dir);
    auto item = [&](int n, const std::string& name, int material, bool building) {
        f.view.add("keen::ItemInfo", g(n),
                   {{"itemId", 7000 + n}, {"objectId", g(n)}, {"maxStackSize", 1}, {"debugName", name},
                    {"equipment", {{"requiresAltarSlot", n == 801}, {"voxelData", {{"isBuildingVoxel", building}, {"placeVoxelMaterialId", material}}},
                                   {"gliderConfig", {{"accelerationForward", 0.8}, {"airResistanceLongitudinal", 0.39}, {"airResistanceLateral", 1.8},
                                                     {"airResistanceVertical", 0.7125}, {"yawAngleSpeed", 90.0}, {"pitchAngleSpeed", 45.0},
                                                     {"rollAngleSpeed", 30.0}}}}}});
    };
    item(801, "Altar_Flame", 0, false);
    item(802, "Build_Block_Wood_Rough", 143, true);
    item(803, "Build_Block_Refined_Stone", 128, true);  // the first building material: id 0 of materials
    item(804, "Build_TerrainMaterial_T2_Ore_Copper", 26, false);
    item(805, "Build_Block_Unknown", 200, true);       // a material the materials registry has no entry of: none
    f.view.add("keen::TerraformingEfficiencyRegistryResource", g(810),
               {{"buildingConfigs", json::array({{{"buildingMaterial", 0}, {"hardness", "Hard"}}, {{"buildingMaterial", 15}, {"hardness", "Soft"}}})},
                {"terrainConfigs", json::array({{{"terrainMaterial", 26}, {"hardness", "VeryHard"}}})}});
    check(f.val("items", "game:altar_flame", "altarSlot") == Value::boolean(true) &&
              f.val("items", "game:build_block_wood_rough", "altarSlot") == Value::boolean(false),
          "altarSlot: the item's own switch");
    check(f.val("items", "game:altar_flame", "glider.acceleration") == Value::number(0.8) &&
              f.val("items", "game:altar_flame", "glider.dragSideways") == Value::number(1.8) &&
              f.val("items", "game:altar_flame", "glider.rollSpeed") == Value::number(30.0),
          "glider: the item's flight values: " + f.val("items", "game:altar_flame", "glider.acceleration").text_of());
    check(f.val("items", "game:build_block_wood_rough", "placedMaterial") == Value::text("game:building_0000000f"),
          "placedMaterial: cell 143 is building material 15: " + f.val("items", "game:build_block_wood_rough", "placedMaterial").text_of());
    check(f.val("items", "game:build_block_refined_stone", "placedMaterial") == Value::text("game:building_00000000"),
          "placedMaterial: cell 128 is building material 0 (a 32-bit id of 0 still names it): " +
              f.val("items", "game:build_block_refined_stone", "placedMaterial").text_of());
    check(f.val("items", "game:build_block_wood_rough", "placedTerrain").kind == Value::None &&
              f.val("items", "game:altar_flame", "placedMaterial").kind == Value::None,
          "a building material is no terrain material, and 0 places nothing: null");
    check(f.val("items", "game:build_terrainmaterial_t2_ore_copper", "placedTerrain") == Value::text("game:terrain_0000001a") &&
              f.val("items", "game:build_terrainmaterial_t2_ore_copper", "placedMaterial").kind == Value::None,
          "placedTerrain: cell 26 is terrain material 26; it is no building material");
    check(f.val("items", "game:build_block_unknown", "placedMaterial").kind == Value::None, "a cell the materials registry has no entry of: null");
    // review of jace-b1: cell 0 is the game's "no material" (docs/re/building.md 1.1), the byte of every item that places none:
    // null, and no "a reference names no entry" note (kiln.log at every start that reads the field)
    f.m->take_notes();
    check(f.val("items", "game:altar_flame", "placedTerrain").kind == Value::None, "cell 0 places no terrain material: null");
    bool zero_noted = false;
    for (const std::string& n : f.m->take_notes()) zero_noted = zero_noted || n.find("names no entry (0)") != std::string::npos;
    check(!zero_noted, "cell 0 is no reference that names no entry: no note");
    check(f.val("balance", "game:balance", "gemSalvage") == Value::number(0.5) &&
              f.val("balance", "game:balance", "fishing.hard.rodStrength") == Value::number(0.875) &&
              f.val("balance", "game:balance", "fishing.veryEasy.advancedMinigame") == Value::boolean(false) &&
              f.val("balance", "game:balance", "fishing.easy.fewerRounds") == Value::integer(6),
          "balance: gem salvage and the fishing fight per difficulty: " + f.val("balance", "game:balance", "fishing.hard.rodStrength").text_of());
}

// EMBER #10 (dev.32 jace-b1): select entries the way a pack needs to without shipping id lists: items by their ammunition
// (read-only, the game's ammunitionType: what an arrow, a spell or a bait is, and what a bow, a staff or a rod shoots), and
// template entries (storage, creatures, impacts, spawns) by the components their template holds or lacks, named by the
// component's Kiln kind name as the template view names it: "has": ["component:inventoryCraftingStock"].
void ember_selectors(const std::string& dir) {
    Fixture f(dir);
    f.view.add("keen::ItemInfo", g(820), {{"itemId", 7820}, {"objectId", g(820)}, {"maxStackSize", 1}, {"debugName", "Weapon_Staff_T1"}, {"ammunitionType", "Spell"},
                                          {"category", "Weapons"}});
    f.view.add("keen::ItemInfo", g(821), {{"itemId", 7821}, {"objectId", g(821)}, {"maxStackSize", 99}, {"debugName", "Ammo_Arrow_T1"}, {"ammunitionType", "Arrow"},
                                          {"category", "Ammunition"}});
    f.view.add("keen::ItemInfo", g(822), {{"itemId", 7822}, {"objectId", g(822)}, {"maxStackSize", 20}, {"debugName", "Material_Stone"}, {"ammunitionType", "Invalid"},
                                          {"category", "Materials"}});
    check(f.val("items", "game:weapon_staff_t1", "ammunition") == Value::text("spell") && f.val("items", "game:ammo_arrow_t1", "ammunition") == Value::text("arrow") &&
              f.val("items", "game:material_stone", "ammunition") == Value::text("none"),
          "ammunition: the game's kind as a Kiln name (none: no ammunition): " + f.val("items", "game:weapon_staff_t1", "ammunition").text_of());
    auto tmpl = [&](int n, const std::string& name, json comps) {
        f.view.add("keen::ecs::TemplateResource", g(n), {{"name", name}, {"components", std::move(comps)}});
    };
    tmpl(830, "Prop_Chest_Magic", json::array({{{"$type", "InventoryCraftingStock"}, {"canReceiveAreaDeposit", false}}, {{"$type", "InventorySetup"}}}));
    tmpl(831, "Prop_Chest_Plain", json::array({{{"$type", "InventorySetup"}}}));
    tmpl(832, "Prop_Chest_Locked", json::array({{{"$type", "InventorySetup"}}, {{"$type", "Lockable"}}}));
    std::vector<ModInput> mods(1);
    mods[0].id = "testmod";
    Batch b;
    std::vector<Refusal> refused;
    std::string err;
    const json doc = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"source", "content/a.json"},
                      {"edits", json::array({
                          {{"registry", "storage"}, {"select", {{"id", "game:prop_chest_*"}, {"has", json::array({"component:inventoryCraftingStock"})}}},
                           {"field", "areaDeposit"}, {"op", true}},
                          {{"registry", "storage"}, {"select", {{"id", "game:prop_chest_*"}, {"has", json::array({"container"})},
                                                                {"hasNot", json::array({"component:inventoryCraftingStock", "component:lockable"})}}},
                           {"field", "craftingStock"}, {"op", true}},
                          {{"registry", "items"}, {"select", {{"id", "*"}, {"where", {{"ammunition", "spell"}}}}}, {"field", "maxStack"}, {"op", 5}}})}};
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "the batch parses: " + err);
    mods[0].batches.push_back(b);
    const model::Need need = model::needs_of(f.schema, mods);
    check(need.traits.count("storage") && need.components.count("storage") &&
              need.components.at("storage") == std::set<std::string>{"inventoryCraftingStock", "lockable"} && need.fields.at("items").count("ammunition"),
          "needs: the storage traits with the two component kinds the selectors name, and the ammunition the where reads");
    BaseModel base;
    f.m->fill(need, &base);
    const Result r = compose(f.schema, base, {}, mods);
    auto has = [&](const std::string& reg, const std::string& id, const std::string& field) { return r.fields.count(FieldRef{reg, id, field}) > 0; };
    check(has("storage", "game:prop_chest_magic", "areaDeposit") && !has("storage", "game:prop_chest_plain", "areaDeposit") &&
              !has("storage", "game:prop_chest_locked", "areaDeposit"),
          "has component: only the template holding it");
    check(has("storage", "game:prop_chest_plain", "craftingStock") && !has("storage", "game:prop_chest_magic", "craftingStock") &&
              !has("storage", "game:prop_chest_locked", "craftingStock"),
          "hasNot component: the plain chest, neither the crafting stock nor the locked one");
    const auto staff = r.fields.find(FieldRef{"items", "game:weapon_staff_t1", "maxStack"});
    check(staff != r.fields.end() && staff->second.result == Value::integer(5) && !has("items", "game:ammo_arrow_t1", "maxStack") &&
              !has("items", "game:material_stone", "maxStack"),
          "where ammunition: the staff (it shoots spells) only");
    // the components named in another case still match (a kind name is the type's last name, lower camel case)
    Batch b2;
    const json doc2 = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"source", "content/b.json"},
                       {"edits", json::array({{{"registry", "items"}, {"select", {{"id", "*"}, {"has", json::array({"component:inventorySetup"})}}},
                                               {"field", "maxStack"}, {"op", 7}}})}};
    check(parse_batch(doc2, f.schema, &b2, &refused, &err) && refused.empty(), "the second batch parses: " + err);
    std::vector<ModInput> mods2(1);
    mods2[0].id = "testmod";
    mods2[0].batches.push_back(b2);
    const model::Need need2 = model::needs_of(f.schema, mods2);
    BaseModel base2;
    f.m->fill(need2, &base2);
    const Result r2 = compose(f.schema, base2, {}, mods2);
    check(!r2.fields.count(FieldRef{"items", "game:weapon_staff_t1", "maxStack"}), "items are no templates: a component selector selects none of them");
}
}  // namespace

// 31.18's kiln.log held 34,207 "items.manaCost/staminaCost is not read on this build (... of game:<item> ...)" lines at every
// start with registry content: one per entry without a value (review of dev.32 R2b). A field many entries have no value of is
// one note per field, with the count and the first entry.
void notes_per_field(const std::string& dir) {
    Fixture f(dir);
    model::Need need;
    need.all = true;
    BaseModel base;
    f.m->fill(need, &base);
    std::map<std::string, size_t> per_field;
    std::string sample;
    for (const std::string& n : f.m->take_notes()) {
        if (n.find("is not read on this build") == std::string::npos && n.find(" has no value in ") == std::string::npos) continue;
        const size_t at = n.rfind("registry: ", 0) == 0 ? 10 : 0;  // the stage adds "registry: " (31.18 wrote it twice)
        ++per_field[n.substr(at, n.find(' ', at) - at)], sample = n;
    }
    check(!per_field.empty(), "the fixture has fields some entries have no value of");
    for (const auto& [field, count] : per_field) check(count == 1, field + ": one note, not one per entry (" + std::to_string(count) + ")");
    check(sample.rfind("registry: ", 0) != 0, "the note does not start with \"registry: \" (the stage adds it once): " + sample);
    check(sample.find(" has no value in ") != std::string::npos && sample.find(" entries on this build (the first: ") != std::string::npos,
          "the note gives the count and the first entry: " + sample);
}

// review of the per-field note: its "N of M entries" counts the entries the field was read for, not every entry of the registry.
// A fill that reads one entry whole (an added entry "like" it, without need.all) says "1 of 1", not "1 of 4".
void notes_count_the_entries_read(const std::string& dir) {
    Fixture f(dir);
    model::Need need;
    need.registries.insert("items");
    need.whole["items"].insert("game:sword_t1");
    BaseModel base;
    f.m->fill(need, &base);
    size_t notes = 0;
    for (const std::string& n : f.m->take_notes()) {
        if (n.find(" has no value in ") == std::string::npos) continue;
        ++notes;
        check(n.find(" has no value in 1 of 1 entries ") != std::string::npos, "only the entry read whole is counted: " + n);
    }
    check(notes > 0, "the entry read whole has fields without a value (an unset armor)");
}

// dev.32: a selector's traits over skills (active: the node unlocks an ability) and a where on recipes.station (a stations id)
// pick the entries a data pack means; composed over the decoded base.
// dev.32 R3c: a node's amount (its amount config's value) and growth (a scaled one's factor), null where it has none; the
// nodes linked with it, either way (a link id in one's outgoing and the other's incoming list); the grows trait
void skill_values_and_links(const std::string& dir) {
    Fixture f(dir);
    check(f.val("skills", "game:skill_4475e8dd", "amount") == Value::number(30) && f.val("skills", "game:skill_a598792e", "amount") == Value::number(0),
          "amount: the config's value (a Sint32 one's 30, a scaled one's base 0)");
    check(f.val("skills", "game:skill_a598792e", "amountPerLevel") == Value::number(0.1) || f.val("skills", "game:skill_a598792e", "amountPerLevel").as_double() == 0.1,
          "amountPerLevel: a scaled config's factor");
    check(f.val("skills", "game:skill_4475e8dd", "amountPerLevel").kind == Value::None && f.val("skills", "game:skill_8efcc472", "amount").kind == Value::None,
          "a simple config does not grow, a root has no amount: null");
    check(f.val("skills", "game:skill_4475e8dd", "links") == Value::of_list({Value::text("game:skill_8efcc472"), Value::text("game:skill_a598792e")}),
          "links: the root links into it, it links on to the passive: " + f.val("skills", "game:skill_4475e8dd", "links").text_of());
    check(f.val("skills", "game:skill_8efcc472", "links") == Value::of_list({Value::text("game:skill_4475e8dd")}) &&
              f.val("skills", "game:skill_a598792e", "links") == Value::of_list({Value::text("game:skill_4475e8dd")}),
          "either way, a link id as a one-value struct too");
    model::Need need;
    need.registries.insert("skills");
    need.traits.insert("skills");
    BaseModel base;
    f.m->fill(need, &base);
    bool grows = false, others = false;
    for (const auto& e : base.registries["skills"]) (e.id == "game:skill_a598792e" ? grows : others) |= e.traits.count("grows") > 0;
    check(grows && !others, "the grows trait: a node whose amount grows with its level");
}

// review of R3c: six of the game's 65 attribute nodes hold no amount config (cost 5, no effect; server f0d824be's skill tree),
// so "where": {"kind": "attribute"} with a relative amount op was refused whole ("amount has no number to change here": an edit
// is all or nothing) and the SkillCosts sample doubled no node. The sample's skills value edits, composed over a tree like the
// game's, change every node that has the value and leave the others alone, refusing nothing.
void skill_value_sample_selects_nodes_with_the_value(const std::string& dir) {
    Fixture f(dir);
    f.view.add("keen::SkillTreeResource", g(610),
               {{"nodes", json::array({{{"id", 0x11111111}, {"costs", 1}, {"maxLevel", 0}, {"type", "Attribute"}, {"classAlignment", "Neutral"},
                                        {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"},
                                        {"configValues", {{"0x0a0c87e7", {{"$config", "Sint32ImpactConfig"}, {"value", 1}}}}}},
                                       {{"id", 0x22222222}, {"costs", 5}, {"maxLevel", 0}, {"type", "Attribute"}, {"classAlignment", "Neutral"},
                                        {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"}, {"configValues", json::object()}},
                                       {{"id", 0x33333333}, {"costs", 1}, {"maxLevel", 3}, {"type", "PassiveSkill"}, {"classAlignment", "Mage"},
                                        {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"},
                                        {"configValues", {{"0x0a0c87e7", {{"$config", "ScaledFloatImpactConfig"}, {"value", 0.0}, {"scaleFactor", 0.1}}}}}},
                                       {{"id", 0x44444444}, {"costs", 0}, {"maxLevel", 0}, {"type", "Root"}, {"classAlignment", "Neutral"},
                                        {"activeSkillUnlock", 0}, {"activeSkillUnlockRef", "none"}, {"configValues", json::object()}}})}});
    // the sample's own edits of skills.amount and amountPerLevel (a data pack's alter list, as the stage lowers it)
    const std::string sample = std::string(__FILE__).substr(0, std::string(__FILE__).rfind("/native/")) + "/mods/samples/SkillCosts/content/skill-costs.json";
    std::ifstream in(sample);
    check(in.good(), "the sample reads: " + sample);
    const json pack = json::parse(in, nullptr, true, true);
    json edits = json::array();
    for (const json& e : pack["registry"]["alter"])
        if (e.value("registry", "") == "skills" && (e.value("field", "") == "amount" || e.value("field", "") == "amountPerLevel")) edits.push_back(e);
    check(edits.size() == 2, "the sample edits amount and amountPerLevel: " + edits.dump());
    std::vector<ModInput> mods(1);
    mods[0].id = "skill-costs";
    Batch b;
    std::vector<Refusal> refused;
    std::string err;
    const json doc = {{"ir", 1}, {"mod", "skill-costs"}, {"stage", "alter"}, {"source", "content/skill-costs.json"}, {"edits", edits}};
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "the batch parses: " + err);
    mods[0].batches.push_back(b);
    BaseModel base;
    f.m->fill(model::needs_of(f.schema, mods), &base);
    const Result r = compose(f.schema, base, {}, mods);
    std::string refusals;
    for (const auto& x : r.refused) refusals += x.registry + "[" + x.id + "]." + x.field + ": " + x.reason + "; ";
    check(r.refused.empty(), "nothing is refused: " + refusals);
    const auto amount = r.fields.find(FieldRef{"skills", "game:skill_11111111", "amount"});
    check(amount != r.fields.end() && amount->second.result.as_double() == 2, "the attribute node with an amount gives twice as much: 1 -> 2");
    check(!r.fields.count(FieldRef{"skills", "game:skill_22222222", "amount"}), "the attribute node without one is not selected");
    const auto growth = r.fields.find(FieldRef{"skills", "game:skill_33333333", "amountPerLevel"});
    check(growth != r.fields.end() && std::abs(growth->second.result.as_double() - 0.15) < 1e-9, "the growing passive grows half as much again: 0.1 -> 0.15");
}

void skills_and_stations_selectors(const std::string& dir) {
    Fixture f(dir);
    std::vector<ModInput> mods(1);
    mods[0].id = "testmod";
    Batch b;
    std::vector<Refusal> refused;
    std::string err;
    const json doc = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"source", "content/a.json"},
                      {"edits", json::array({{{"registry", "skills"}, {"select", {{"id", "*"}, {"has", json::array({"active"})}}}, {"field", "cost"}, {"op", 0}},
                                             {{"registry", "recipes"}, {"select", {{"id", "*"}, {"where", {{"station", "game:sword_t1"}}}}},
                                              {"field", "duration"}, {"op", {{"mul", 0.5}}}}})}};
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "the batch parses: " + err);
    mods[0].batches.push_back(b);
    const model::Need need = model::needs_of(f.schema, mods);
    check(need.traits.count("skills") && need.fields.at("recipes").count("station"), "needs: the skills traits, and the station the where reads");
    BaseModel base;
    f.m->fill(need, &base);
    const Result r = compose(f.schema, base, {}, mods);
    const auto active = r.fields.find(FieldRef{"skills", "game:skill_4475e8dd", "cost"});
    check(active != r.fields.end() && active->second.result == Value::integer(0), "the active node (it unlocks an ability) costs 0");
    check(!r.fields.count(FieldRef{"skills", "game:skill_8efcc472", "cost"}), "the root is not active: untouched");
    const auto planks = r.fields.find(FieldRef{"recipes", "game:craft_planks", "duration"});
    check(planks != r.fields.end() && planks->second.result == Value::number(1.25), "the station's recipe: 2.5 s x 0.5");
    check(!r.fields.count(FieldRef{"recipes", "game:craft_stew", "duration"}), "a recipe of no station: untouched");
}

void knowledge_rewards(const std::string& dir) {
    Fixture f(dir);
    f.view.add("keen::GameKnowledgeResource", g(777), {{"skillPoints", json::array({
        {{"knowledgeId", {{"id", {{"value", 42}}}}}, {"amount", 1}}, {{"knowledgeId", {{"id", {{"value", 99}}}}}, {"amount", 3}}})}});
    check(f.val("knowledge", "game:knowledge_0000002a", "skillPoints") == Value::integer(1), "knowledge ids come from the resource");
    check(f.val("knowledge", "game:knowledge_00000063", "skillPoints") == Value::integer(3), "well reward reads from the table");
    const json doc = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"source", "content/rewards.json"},
        {"edits", json::array({{{"registry", "knowledge"}, {"select", "*"}, {"field", "skillPoints"}, {"op", {{"add", 1}}}}})}};
    Batch b; std::vector<Refusal> refused; std::string err;
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "knowledge edits parse: " + err);
    ModInput mod; mod.id = "testmod"; mod.batches.push_back(b);
    BaseModel base; f.m->fill(model::needs_of(f.schema, {mod}), &base);
    const auto result = compose(f.schema, base, {}, {mod});
    check(result.refused.empty(), "knowledge composition accepts rewards");
    check(result.fields.at({"knowledge", "game:knowledge_0000002a", "skillPoints"}).result == Value::integer(2), "root +1 at registry stage");
    check(result.fields.at({"knowledge", "game:knowledge_00000063", "skillPoints"}).result == Value::integer(4), "well +1 at registry stage");
}

void balance_knowledge_families(const std::string& dir) {
    Fixture f(dir);
    f.view.add("keen::GameKnowledgeResource", g(778), {{"skillPoints", json::array({
        {{"knowledgeId", {{"id", {{"value", 11}}}}}, {"amount", 99}},
        {{"knowledgeId", {{"id", {{"value", 22}}}}}, {"amount", 1}},
        {{"knowledgeId", {{"id", {{"value", 33}}}}}, {"amount", 7}}})}});
    f.view.add("keen::GameKnowledgeQueryResourceDb", g(779), {{"queries", json::array({
        {{"actions", json::array({{{"type", "Knowledge"}, {"name", "additional_skillpoint_01"}, {"query", {{"knowledgeOrQueryId", {{"value", 11}}}}}},
                                  {{"type", "Knowledge"}, {"name", "well_03"}, {"query", {{"knowledgeOrQueryId", {{"value", 22}}}}}}})}}})}});
    check(f.val("knowledge", "game:knowledge_0000000b", "kind") == Value::text("shroudRoot"), "root classification is independent of its changed 99-point amount");
    check(f.val("knowledge", "game:knowledge_00000016", "kind") == Value::text("elixirWell"), "one-point well stays a well");
    check(f.val("knowledge", "game:knowledge_00000021", "kind") == Value::text("shroudRoot"), "unnamed legacy SkillPointUnlock stays a root");
    check(f.val("balance", "game:balance", "skillPoints.shroudRoot") == Value::integer(99), "balance root reward is read from knowledge, not BalancingTable");
    check(f.val("balance", "game:balance", "skillPoints.elixirWell") == Value::integer(1), "balance well reward uses named well flag, not amount");
    Batch b; std::vector<Refusal> refused; std::string err;
    const json doc = {{"ir", 1}, {"mod", "testmod"}, {"stage", "alter"}, {"edits", json::array({
        {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPoints.shroudRoot"}, {"op", 2}},
        {{"registry", "balance"}, {"select", "game:balance"}, {"field", "skillPoints.elixirWell"}, {"op", 4}}})}};
    check(parse_batch(doc, f.schema, &b, &refused, &err) && refused.empty(), "balance reward fields parse");
    ModInput mod; mod.id = "testmod"; mod.batches.push_back(b);
    const auto need = model::needs_of(f.schema, {mod});
    check(need.fields.at("knowledge").count("kind") && need.fields.at("knowledge").count("skillPoints"), "a data-only balance pack prepares knowledge classification and per-entry bases too");
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "regmap";
    int failed = 0;
    const std::pair<const char*, void (*)(const std::string&)> groups[] = {
        {"balance_knowledge_families", balance_knowledge_families}, {"knowledge_rewards", knowledge_rewards}, {"difficulty_ui_model", difficulty_ui_model}, {"fog_model", fog_model}, {"map_zoom_model", map_zoom_model}, {"intro_model", intro_model}, {"map_marker_looks_model", map_marker_looks_model}, {"client_only_list_leaf", client_only_list_leaf}, {"client_only_source", client_only_source}, {"client_only_field", client_only_field}, {"byte_array_bounds", byte_array_bounds}, {"single_scalar_structs", single_scalar_structs}, {"entries_and_ids", entries_and_ids}, {"values", values}, {"needs_and_compose", needs_and_compose},
        {"encode_writes", encode_writes},     {"id_table", id_table}, {"live_bytes", live_bytes}, {"live_event_times", live_event_times},
        {"notes_per_field", notes_per_field}, {"notes_count_the_entries_read", notes_count_the_entries_read},
        {"creatures_arsenals_perks", creatures_arsenals_perks}, {"creatures_taming", creatures_taming}, {"impacts_and_absent_configs", impacts_and_absent_configs}, {"raw_map_configs", raw_map_configs}, {"raw_map_live_bytes", raw_map_live_bytes},
        {"item_configs_and_impact_shapes", item_configs_and_impact_shapes},
        {"skills_and_stations_selectors", skills_and_stations_selectors}, {"world_rules", world_rules}, {"hooks_registry", hooks_registry},
        {"storage_registry", storage_registry}, {"storage_loot_registry", storage_loot_registry}, {"skill_values_and_links", skill_values_and_links}, {"ember_item_fields", ember_item_fields}, {"ember_selectors", ember_selectors},
        {"skill_value_sample_selects_nodes_with_the_value", skill_value_sample_selects_nodes_with_the_value}};
    for (const auto& [name, fn] : groups) {
        try {
            fn(dir);
        } catch (const std::exception& e) {
            ++failed;
            std::printf("registry-model-test: FAIL %s: %s (after %d checks)\n", name, e.what(), checks);
        }
    }
    if (failed) {
        std::printf("registry-model-test: %d group(s) failed, %d checks passed\n", failed, checks);
        return 1;
    }
    std::printf("registry-model-test: %d checks passed\n", checks);
}
