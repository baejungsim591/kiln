// SPDX-License-Identifier: MIT
// kiln.content, host test (dev.32 round 3, lane G6): mod-made entries through the registry (registry_entries.h). Entry add
// lowers into each registry's own definition back-end (kiln.gamedata clones for creatures, impacts, buffs, perks and abilities,
// kiln.skills nodes, an item's own random loot, a workshop of the mod's own), and older front-ends' definitions are adopted as
// registry entries at the stage's hand-over. registry_entries_g6_test.sh builds and runs it over registry_live_test.cpp's fakes.
#define main registry_live_baseline_main
#include "registry_live_test.cpp"
#undef main
#include "../registry_entries.h"
#include "../registry/entry_compat.h"
#include <optional>

using namespace kc;
namespace {
int g6_failures = 0, g6_checks = 0;
void g6(bool yes, const std::string& text) {
    ++g6_checks;
    if (!yes) { ++g6_failures; std::printf("FAIL %s\n", text.c_str()); }
}
using registry::json;
using registry::FieldSpec;
using registry::FieldType;
using registry::FieldOps;
using registry::Applies;

FieldSpec field(const char* name, FieldType type, Applies applies = Applies::Now, const char* ref = "") {
    FieldSpec f;
    f.name = name, f.type = type, f.applies = applies, f.ref = ref;
    f.ops = type == FieldType::List ? FieldOps::List : type == FieldType::Id || type == FieldType::Enum ? FieldOps::Set : FieldOps::Number;
    if (type == FieldType::Int) f.min = 0, f.max = 65535;
    return f;
}
std::shared_ptr<const registry::Schema> g6_schema() {
    registry::Schema s;
    auto reg = [&](const char* name) -> registry::RegistrySpec& { auto& r = s.registries[name]; r.name = name; r.add = true; return r; };
    reg("creatures").fields["level"] = field("level", FieldType::Int);
    s.registries["creatures"].fields["scale"] = field("scale", FieldType::Float);
    s.registries["creatures"].fields["size"] = field("size", FieldType::Int, Applies::Restart);
    reg("impacts").fields["lifetime"] = field("lifetime", FieldType::Float);
    reg("buffs").fields["magnitude"] = field("magnitude", FieldType::Float);
    reg("perks").fields["value"] = field("value", FieldType::Float);
    reg("abilities").fields["length"] = field("length", FieldType::Float);
    auto& skills = reg("skills");
    skills.fields["cost"] = field("cost", FieldType::Int);
    FieldSpec kind = field("kind", FieldType::Enum);
    kind.enum_values = {"root", "attribute", "active", "passive"};
    kind.read_only = true;
    skills.fields["kind"] = kind;
    FieldSpec links = field("links", FieldType::List, Applies::Restart, "skills");
    links.element = FieldType::Id;
    links.read_only = true;  // a game node's links: an added node is given its own (given_at_add)
    links.ops = FieldOps::None;
    skills.fields["links"] = links;
    reg("items").fields["maxStack"] = field("maxStack", FieldType::Int);
    s.registries["items"].fields["maxStack"].min = 1;
    auto& loot = reg("loot");
    loot.fields["stack.min"] = field("stack.min", FieldType::Int);
    loot.fields["stack.max"] = field("stack.max", FieldType::Int);
    FieldSpec sitem = field("item", FieldType::Id, Applies::Restart, "items");
    sitem.read_only = true, sitem.ops = FieldOps::None;
    reg("stations").fields["item"] = sitem;
    auto& recipes = reg("recipes");
    FieldSpec stack = field("inputs", FieldType::List);
    stack.element = FieldType::Struct;
    FieldSpec item = field("item", FieldType::Id, Applies::Now, "items");
    FieldSpec count = field("count", FieldType::Int);
    count.min = 1;
    stack.element_fields = {item, count};
    recipes.fields["inputs"] = stack;
    FieldSpec out = stack;
    out.name = "outputs";
    recipes.fields["outputs"] = out;
    FieldSpec ic = item; ic.name = "inputs[].item"; recipes.fields[ic.name] = ic;
    FieldSpec cc = count; cc.name = "inputs[].count"; recipes.fields[cc.name] = cc;
    FieldSpec oc = item; oc.name = "outputs[].item"; recipes.fields[oc.name] = oc;
    FieldSpec occ = count; occ.name = "outputs[].count"; recipes.fields[occ.name] = occ;
    FieldSpec rstation = field("station", FieldType::Id, Applies::Restart, "stations");
    rstation.read_only = true, rstation.ops = FieldOps::None;
    recipes.fields["station"] = rstation;
    reg("arsenals").add = false;
    return std::make_shared<const registry::Schema>(std::move(s));
}
constexpr const char* G6_WOLF = "aaaaaaaa-0000-4000-8000-000000000001";
constexpr const char* G6_BOLT = "aaaaaaaa-0000-4000-8000-000000000002";
constexpr const char* G6_PERK = "aaaaaaaa-0000-4000-8000-000000000003";
constexpr const char* G6_SEQ = "aaaaaaaa-0000-4000-8000-000000000004";
constexpr const char* G6_WOOD = "aaaaaaaa-0000-4000-8000-000000000005";
constexpr const char* G6_PLANK = "aaaaaaaa-0000-4000-8000-000000000006";
constexpr const char* G6_BENCH = "aaaaaaaa-0000-4000-8000-000000000007";
std::string fake_guid(const std::string& registry, const std::string& id) {
    // a stable, distinct GUID per (registry, id), as model::added_guid's UUIDv5 is
    const uint32_t h = fnv1a(registry + ":" + id);
    char b[40];
    std::snprintf(b, sizeof b, "%08x-1111-5111-8111-%012x", h, static_cast<unsigned>(h ^ 0x5a5a5a5au));
    return b;
}
registry::BaseModel g6_base() {
    registry::BaseModel b;
    auto add = [&](const char* reg, const char* id, std::map<std::string, registry::Value> fields, std::set<std::string> traits = {}) {
        registry::BaseModel::Entry e;
        e.id = id, e.fields = std::move(fields), e.traits = std::move(traits);
        b.registries[reg].push_back(std::move(e));
    };
    add("creatures", "game:wolf", {{"level", registry::Value::integer(5)}, {"scale", registry::Value::number(1)}, {"size", registry::Value::integer(2)}}, {"wildlife"});
    add("impacts", "game:bolt", {{"lifetime", registry::Value::number(2)}});
    add("buffs", "game:buff_5f5d2f5c", {{"magnitude", registry::Value::number(-0.3)}});
    add("perks", "game:perk_poison", {{"value", registry::Value::number(0.1)}});
    add("abilities", "game:attack_throwstone", {{"length", registry::Value::number(1.5)}});
    add("skills", "game:skill_4475e8dd", {{"cost", registry::Value::integer(2)}, {"kind", registry::Value::text("passive")},
                                         {"links", registry::Value::of_list({registry::Value::text("game:skill_00000001")})}});
    add("skills", "game:skill_00000001", {{"cost", registry::Value::integer(0)}, {"kind", registry::Value::text("root")}});
    add("items", "game:wood", {{"maxStack", registry::Value::integer(10)}});
    add("items", "game:bench_item", {{"maxStack", registry::Value::integer(0)}});  // a game value outside Kiln's range (items.maxStack 1..)
    add("loot", "game:wood", {{"stack.min", registry::Value::integer(1)}, {"stack.max", registry::Value::integer(3)}});
    add("stations", "game:craftingstation_workbench", {{"item", registry::Value::text("game:bench_item")}});
    add("recipes", "game:plank_recipe", {{"station", registry::Value::text("game:craftingstation_workbench")}});
    return b;
}
RegistryLive g6_live() {
    RegistryLive in;
    in.schema = g6_schema();
    in.regmap = std::make_shared<const registry::map::RegMap>();
    in.base = g6_base();
    in.ids = {{"creatures|game:wolf", G6_WOLF}, {"impacts|game:bolt", G6_BOLT}, {"perks|game:perk_poison", G6_PERK},
              {"abilities|game:attack_throwstone", G6_SEQ}, {"items|game:wood", G6_WOOD}, {"items|game:bench_item", G6_BENCH},
              {"recipes|game:plank_recipe", G6_PLANK}, {"loot|game:wood", G6_WOOD}};
    in.nums = {{"buffs|game:buff_5f5d2f5c", 0x5f5d2f5cu}, {"skills|game:skill_4475e8dd", 0x4475e8ddu}, {"skills|game:skill_00000001", 1u},
               {"stations|game:craftingstation_workbench", 0xbeef0001u}, {"stations|game:forge", 0xbeef0002u}, {"items|game:wood", 0x10u}, {"loot|game:wood", 0x10u}};
    in.added_guid = &fake_guid;
    in.pin_definition = [](const auto&, const auto&, auto*) { return true; };
    return in;
}
registry::ModInput g6_mod(const RegistryLive& in, const std::string& mod, const json& edits, const char* stage = "add") {
    registry::ModInput m;
    m.id = mod;
    registry::Batch b;
    std::vector<registry::Refusal> refused;
    std::string why;
    g6(registry::parse_batch(json{{"ir", 1}, {"mod", mod}, {"stage", stage}, {"source", "content/g6.json"}, {"edits", edits}}, *in.schema, &b, &refused, &why) &&
           refused.empty(), "the fixture batch parses: " + why + (refused.empty() ? "" : " / " + refused.front().reason));
    m.batches.push_back(std::move(b));
    return m;
}
void compose_into(RegistryLive& in) { in.result = registry::compose(*in.schema, in.base, in.old, in.mods); }
std::string idof(const std::map<std::string, std::string>& m, const std::string& k) { const auto it = m.find(k); return it == m.end() ? std::string() : it->second; }
std::string sv(const json& j, const char* k) { return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); }
double nv(const json& j, const char* k) { return j.is_object() && j.contains(k) && j[k].is_number() ? j[k].get<double>() : -1; }
const json& at(const json& j, const char* k) { static const json none; return j.is_object() && j.contains(k) ? j[k] : none; }
bool refused_with(const registry::Result& r, const std::string& text) {
    return std::any_of(r.refused.begin(), r.refused.end(), [&](const auto& x) { return x.reason.find(text) != std::string::npos; });
}

void lowering() {
    RegistryLive in = g6_live();
    if (g_regmap) in.regmap = g_regmap;  // the committed mapping (items.maxStack is a proven row): what registryFields keeps
    in.mods = {g6_mod(in, "a", {
        {{"registry", "creatures"}, {"entry", "add"}, {"id", "a:frost_wolf"}, {"like", "game:wolf"}, {"fields", {{"level", 12}}}},
        {{"registry", "creatures"}, {"entry", "add"}, {"id", "a:frost_wolf2"}, {"like", "a:frost_wolf"}},
        {{"registry", "impacts"}, {"entry", "add"}, {"id", "a:bolt"}, {"like", "game:bolt"}},
        {{"registry", "buffs"}, {"entry", "add"}, {"id", "a:chill"}, {"like", "game:buff_5f5d2f5c"}, {"fields", {{"magnitude", -0.5}}}},
        {{"registry", "perks"}, {"entry", "add"}, {"id", "a:venom"}, {"like", "game:perk_poison"}},
        {{"registry", "abilities"}, {"entry", "add"}, {"id", "a:throw"}, {"like", "game:attack_throwstone"}},
        {{"registry", "skills"}, {"entry", "add"}, {"id", "a:node1"}, {"like", "game:skill_4475e8dd"}, {"fields", {{"cost", 3}}}},
        {{"registry", "skills"}, {"entry", "add"}, {"id", "a:node2"}, {"like", "game:skill_4475e8dd"},
         {"fields", {{"links", json::array({"game:skill_00000001", "a:node1"})}}}},
        {{"registry", "skills"}, {"entry", "add"}, {"id", "a:rootish"}, {"like", "game:skill_00000001"}},
        {{"registry", "items"}, {"entry", "add"}, {"id", "a:logs"}, {"like", "game:wood"}},
        {{"registry", "loot"}, {"entry", "add"}, {"id", "a:logs"}, {"like", "game:wood"}, {"fields", {{"stack.min", 2}, {"stack.max", 5}}}},
        {{"registry", "loot"}, {"entry", "add"}, {"id", "a:nothing"}, {"like", "game:wood"}},
        {{"registry", "items"}, {"entry", "add"}, {"id", "a:bench_item"}, {"like", "game:bench_item"}},
        {{"registry", "stations"}, {"entry", "add"}, {"id", "a:bench"}, {"like", "game:craftingstation_workbench"}, {"fields", {{"item", "a:bench_item"}}}},
        {{"registry", "stations"}, {"entry", "add"}, {"id", "a:bench_game"}, {"like", "game:craftingstation_workbench"}},
        {{"registry", "recipes"}, {"entry", "add"}, {"id", "a:plank"}, {"like", "game:plank_recipe"},
         {"fields", {{"inputs", json::array({{{"item", "game:wood"}, {"count", 2}}})}, {"outputs", json::array({{{"item", "a:logs"}, {"count", 1}}})}, {"station", "a:bench"}}}},
    })};
    compose_into(in);
    g6(in.result.definitions.size() == 16, "all sixteen adds compose (" + std::to_string(in.result.definitions.size()) + ")");
    // ids as prepare gives them before lowering
    for (const auto& [ref, d] : in.result.definitions) {
        const std::string guid = fake_guid(ref.registry == "loot" ? "items" : ref.registry, ref.id);
        uint8_t g[16];
        guid_parse(guid, g);
        in.ids[ref.registry + "|" + ref.id] = guid, in.nums[ref.registry + "|" + ref.id] = fnv1a(g, 16);
    }
    std::string why;
    auto lower = [&](const char* reg, const char* id) {
        why.clear();
        return registry_entry_definition({reg, id}, in.result.definitions.at({reg, id}), in, &why);
    };
    json c = lower("creatures", "a:frost_wolf");
    g6(c.is_object() && sv(c, "base") == G6_WOLF && sv(c, "guid") == fake_guid("creatures", "a:frost_wolf") && sv(c, "name") == "a.frost_wolf" &&
           at(c, "fields").empty(), "a creature lowers into a template clone of its like, under its stable GUID, its values left to the registry's rows: " + c.dump() + why);
    g6(lower("creatures", "a:frost_wolf2").is_null() && why.find("copy of a game entry") != std::string::npos,
       "a copy of an added creature is refused with its reason: " + why);
    g6(sv(lower("impacts", "a:bolt"), "base") == G6_BOLT, "an impact lowers into a template clone");
    json b = lower("buffs", "a:chill");
    g6(sv(b, "base") == "0x5f5d2f5c", "a buff's base is its 32-bit buff id (a buff has no GUID): " + b.dump());
    g6(sv(lower("perks", "a:venom"), "base") == G6_PERK && sv(lower("abilities", "a:throw"), "base") == G6_SEQ, "perks and abilities lower into clones");
    json n1 = lower("skills", "a:node1");
    g6(sv(n1, "like") == "0x4475e8dd" && at(n1, "from") == json::array({"0x00000001"}) && nv(n1, "cost") == 3,
       "an added skill node is like its game node, inherits its links and takes its cost: " + n1.dump() + why);
    json n2 = lower("skills", "a:node2");
    g6(at(n2, "from") == json::array({"0x00000001", idof(in.ids, "skills|a:node1")}) && at(n2, "registryDependencies").is_array(),
       "an added node's links name game nodes by id and added nodes by GUID: " + n2.dump() + why);
    g6(lower("skills", "a:rootish").is_null() && why.find("root") != std::string::npos, "a node like a root is refused: " + why);
    json item = lower("items", "a:logs");
    g6(at(item, "loot").is_object() && sv(at(item, "loot"), "like") == G6_WOOD && nv(at(item, "loot"), "stackSizeMin") == 2 && nv(at(item, "loot"), "stackSizeMax") == 5,
       "an added item carries its loot entry, like the like item, with its stack sizes: " + item.dump());
    g6(lower("loot", "a:logs").is_object(), "the loot entry lowers when its item is added: " + why);
    if (g_regmap) {
        g6(at(at(item, "registryFields"), "maxStack") == 10, "an inherited value in Kiln's range is the added item's stable value: " + item.dump());
        json bench = lower("items", "a:bench_item");
        g6(bench.is_object() && !at(bench, "registryFields").contains("maxStack"),
           "an inherited game value outside Kiln's range stays the base's bytes, never a refused initialization (lab: an item like the workbench): " + bench.dump());
    }
    g6(lower("loot", "a:nothing").is_null() && why.find("items add a:nothing") != std::string::npos, "a loot entry for an item nobody adds is refused: " + why);
    json st = lower("stations", "a:bench");
    g6(sv(st, "stationItem") == idof(in.ids, "items|a:bench_item") && sv(st, "base") == "0xbeef0001", "an added station names its item: " + st.dump() + why);
    g6(lower("stations", "a:bench_game").is_null() && why.find("stations.item") != std::string::npos, "an added station without an item of its own is refused: " + why);
    json r = lower("recipes", "a:plank");
    g6(sv(r, "station") == "workshop:" + fake_guid("stations", "a:bench") && sv(r, "stationItem") == idof(in.ids, "items|a:bench_item") &&
           !at(r, "registryFields").contains("station"),
       "a recipe at an added station is a recipe of the mod's own workshop: " + r.dump() + why);
    {
        bool station_dep = false, item_dep = false;
        for (const auto& dep : at(r, "registryDependencies")) station_dep |= dep == "stations|a:bench", item_dep |= dep == "items|a:bench_item";
        g6(!station_dep && item_dep, "its dependencies are kiln.content's own (the station's item), never the station, which no kiln.content definition is (lab): " + at(r, "registryDependencies").dump());
    }
    // a recipe at another game station names its workshop id
    auto other = in.result.definitions.at({"recipes", "a:plank"});
    other.constructor_values["station"] = registry::Value::text("game:forge");
    json r2 = registry_entry_definition({"recipes", "a:plank"}, other, in, &why);
    g6(sv(r2, "station") == "0xbeef0002", "a recipe at another game station names that workshop: " + r2.dump() + why);
    other.constructor_values["station"] = registry::Value::text("game:craftingstation_workbench");
    json r3 = registry_entry_definition({"recipes", "a:plank"}, other, in, &why);
    g6(r3.is_object() && !at(r3, "station").is_string(), "a recipe at its like recipe's own station says nothing of it (the copy keeps it): " + r3.dump() + why);
    g6(registry_entry_definition({"arsenals", "a:x"}, other, in, &why).is_null() && why.find("does not support entry add") != std::string::npos,
       "a registry without an entry back-end refuses");
}

// the stage's guard (unmapped.h) and the IR: an add reaches a registry whose schema has entry add; a read-only field is given at
// an add only where its back-end takes it (given_at_add)
void guarding() {
    RegistryLive in = g6_live();
    registry::Batch b;
    std::vector<registry::Refusal> refused;
    std::string why;
    g6(registry::parse_batch(json{{"ir", 1}, {"mod", "a"}, {"stage", "add"}, {"edits", {
        {{"registry", "creatures"}, {"entry", "add"}, {"id", "a:w"}, {"like", "game:wolf"}},
        {{"registry", "buffs"}, {"entry", "add"}, {"id", "a:b"}, {"like", "game:buff_5f5d2f5c"}},
    }}}, *in.schema, &b, &refused, &why) && refused.empty(), "creatures and buffs adds parse");
    registry::map::RegMap rm;
    registry::refuse_unmapped_edits(rm, *in.schema, &b, &refused, true);
    g6(b.edits.size() == 2 && refused.empty(), "the stage's guard keeps adds of every registry with entry add" + (refused.empty() ? std::string() : ": " + refused.front().reason));
    registry::Batch ro;
    refused.clear();
    registry::parse_batch(json{{"ir", 1}, {"mod", "a"}, {"stage", "add"}, {"edits", {
        {{"registry", "skills"}, {"entry", "add"}, {"id", "a:n"}, {"like", "game:skill_4475e8dd"}, {"fields", {{"kind", "attribute"}}}},
    }}}, *in.schema, &ro, &refused, &why);
    g6(ro.edits.empty() && refused.size() == 1 && refused.front().reason.find("skills.kind is read-only") != std::string::npos,
       "a read-only field that is no definition field is refused at an add: " + (refused.empty() ? std::string() : refused.front().reason));
    registry::Batch ar;
    refused.clear();
    registry::parse_batch(json{{"ir", 1}, {"mod", "a"}, {"stage", "add"}, {"edits", {
        {{"registry", "arsenals"}, {"entry", "add"}, {"id", "a:x"}, {"like", "game:x"}},
    }}}, *in.schema, &ar, &refused, &why);
    g6(ar.edits.empty() && refused.size() == 1, "a registry without entry add refuses an add");
    g6(registry::given_at_add("skills", "links") && registry::given_at_add("stations", "item") && registry::given_at_add("recipes", "station") &&
           !registry::given_at_add("skills", "kind") && !registry::given_at_add("items", "station"),
       "given_at_add names the three definition fields only");
}

void preparing() {
    RegistryLive in = g6_live();
    in.mods = {g6_mod(in, "a", {
        {{"registry", "items"}, {"entry", "add"}, {"id", "a:logs"}, {"like", "game:wood"}},
        {{"registry", "loot"}, {"entry", "add"}, {"id", "a:logs"}, {"like", "game:wood"}},
        {{"registry", "creatures"}, {"entry", "add"}, {"id", "a:frost_wolf"}, {"like", "game:wolf"}},
        {{"registry", "creatures"}, {"entry", "add"}, {"id", "a:bad"}, {"like", "game:wolf"}},
    })};
    compose_into(in);
    std::map<registry::EntryRef, json> defined, pinned;
    in.define_entry = [&](const auto& ref, const auto& body, std::string* error) {
        if (ref.id == "a:bad") { *error = "injected clone refusal"; return false; }
        defined[ref] = body;
        return true;
    };
    in.pin_definition = [&](const auto& ref, const auto& body, auto*) { pinned[ref] = body; return true; };
    in.forget_entry = [&](const auto& ref) { defined.erase(ref); };
    registry_entries_prepare(&in);
    g6(idof(in.ids, "loot|a:logs") == idof(in.ids, "items|a:logs") && in.nums.count("loot|a:logs") && in.nums["loot|a:logs"] == in.nums["items|a:logs"],
       "a loot entry has its item's identity (loot ids are item ids)");
    g6(defined.count({"creatures", "a:frost_wolf"}) && defined.count({"loot", "a:logs"}) && defined.count({"items", "a:logs"}),
       "items, loot and creatures go through the definition adapter");
    g6(!in.result.definitions.count({"creatures", "a:bad"}) && refused_with(in.result, "injected clone refusal"),
       "a clone the back-end refuses is refused alone, named");
    g6(sv(pinned[{"loot", "a:logs"}], "guid") == idof(in.ids, "items|a:logs") && sv(pinned[{"loot", "a:logs"}], "base") == idof(in.ids, "items|a:logs"),
       "loot pins its item's identity only (review-gate-g6 F3: what it is like is no structure)");
    g6(in.entry_bodies.count({"items", "a:logs"}) && !in.entry_bodies.count({"creatures", "a:frost_wolf"}),
       "only kiln.content's own definitions keep copied effective values");
}

void adopting() {
    RegistryLive in = g6_live();
    // another mod edits the front-end clones by their Kiln ids at GameStart, before they are registry entries
    in.mods = {g6_mod(in, "b", {
        {{"registry", "creatures"}, {"select", "blocks:frost_wolf"}, {"field", "level"}, {"op", {{"set", 20}}}},
        {{"registry", "creatures"}, {"select", "blocks:frost_wolf"}, {"field", "size"}, {"op", {{"set", 4}}}},
        {{"registry", "buffs"}, {"select", "blocks:chill"}, {"field", "magnitude"}, {"op", {{"mul", 2}}}},
        {{"registry", "creatures"}, {"select", "*"}, {"field", "scale"}, {"op", {{"mul", 2}}}},
    }, "alter")};
    compose_into(in);
    g6(!in.result.fields.count({"creatures", "blocks:frost_wolf", "level"}), "before adoption the clone is no entry");
    std::vector<FrontEndEntry> defs = {
        {true, KILN_GD_TEMPLATES, "bbbbbbbb-0000-4000-8000-000000000001", "blocks.frost_wolf", G6_WOLF, "blocks", "kiln.gamedata define"},
        {true, KILN_GD_BUFFS, "bbbbbbbb-0000-4000-8000-000000000002", "blocks.Chill", "0x5f5d2f5c", "blocks", "kiln.gamedata define"},
        {true, KILN_GD_TEMPLATES, "bbbbbbbb-0000-4000-8000-000000000003", "Projectile_Bolt_Copy", "game_bolt_name_unknown", "blocks", "kiln.gamedata define"},
        {true, KILN_GD_PERKS, "bbbbbbbb-0000-4000-8000-000000000004", "perk_poison", "Perk_Poison", "zed", "kiln.gamedata define"},
        {true, KILN_GD_TEMPLATES, "bbbbbbbb-0000-4000-8000-000000000005", "frost_wolf", G6_BOLT, "blocks", "kiln.gamedata define"},
        {false, KILN_CONTENT_ITEMS, "bbbbbbbb-0000-4000-8000-000000000006", "Blocks.Sword", "wood", "blocks", "NewContent.Register"},
        {true, KILN_GD_BUFFS, "bbbbbbbb-0000-4000-8000-000000000007", "no.mod", "0x5f5d2f5c", "", "kiln.gamedata define"},
    };
    std::vector<std::string> notes;
    const size_t n = registry_entries_adopt(&in, defs, &notes);
    g6(n == 5, "five adoptions (" + std::to_string(n) + ")");
    auto def = [&](const char* reg, const char* id) { return in.result.definitions.find({reg, id}); };
    auto has_def = [&](const char* reg, const char* id) { return def(reg, id) != in.result.definitions.end(); };
    const auto wolf = def("creatures", "blocks:frost_wolf");
    g6(wolf != in.result.definitions.end() && wolf->second.like == "game:wolf" && wolf->second.source == "front-end:kiln.gamedata define" &&
           wolf->second.mod == "blocks" && wolf->second.traits.count("wildlife"),
       "a block's template clone is a creature entry of its mod, like its base, with its traits");
    g6(idof(in.ids, "creatures|blocks:frost_wolf") == "bbbbbbbb-0000-4000-8000-000000000001", "the entry has the clone's own GUID");
    g6(std::find(in.result.added.begin(), in.result.added.end(), registry::EntryRef{"creatures", "blocks:frost_wolf"}) != in.result.added.end(),
       "registry.json lists it as added");
    g6(idof(in.ids, "impacts|blocks:frost_wolf") == "bbbbbbbb-0000-4000-8000-000000000005", "a creature's clone is no impact (its base is none): the impact of that name is the bolt's clone");
    const auto lv = in.result.fields.find({"creatures", "blocks:frost_wolf", "level"});
    g6(lv != in.result.fields.end() && lv->second.result.as_double() == 20, "another mod's GameStart edit of it composes now");
    g6(!in.result.fields.count({"creatures", "blocks:frost_wolf", "size"}) && refused_with(in.result, "RestartRequired: creatures[blocks:frost_wolf].size"),
       "a restart field of an adopted entry is refused for the start, not reported applied");
    g6(!in.result.fields.count({"creatures", "blocks:frost_wolf", "scale"}) && in.result.fields.count({"creatures", "game:wolf", "scale"}),
       "an older mod's wildcard edit keeps its numbers: it reaches the game's creature, not the adopted clone (exact ids only)");
    const auto chill = def("buffs", "blocks:chill");
    g6(chill != in.result.definitions.end() && chill->second.like == "game:buff_5f5d2f5c", "a buff clone named by its base's buff id is adopted");
    const auto mag = in.result.fields.find({"buffs", "blocks:chill", "magnitude"});
    g6(mag != in.result.fields.end() && std::abs(mag->second.result.as_double() + 0.6) < 1e-9, "a relative edit composes on the like's value");
    g6(def("perks", "zed:perk_poison") != in.result.definitions.end(), "a perk named by its base's debug name is adopted; a mod without registry input gets one");
    g6(has_def("impacts", "blocks:frost_wolf") && def("impacts", "blocks:frost_wolf")->second.like == "game:bolt",
       "the bolt's clone named like the wolf's is an impact under the same Kiln id in its own registry");
    g6(def("items", "blocks:sword") != in.result.definitions.end(), "a NewContent.Register item is an items entry");
    g6(std::any_of(notes.begin(), notes.end(), [](const auto& x) { return x.find("Projectile_Bolt_Copy") != std::string::npos; }) == false,
       "a template whose base is in neither registry is left out without a note (it is no creature and no impact)");
    // prepare never defines an adopted entry again
    size_t calls = 0;
    in.define_entry = [&](const auto&, const auto&, auto*) { ++calls; return true; };
    registry_entries_prepare(&in);
    g6(calls == 0 && in.result.definitions.count({"creatures", "blocks:frost_wolf"}), "an adopted entry is never defined again by the registry");
    // the same hand-over again adopts nothing twice
    const size_t again = registry_entries_adopt(&in, defs, &notes);
    g6(again == 0, "a GUID that is already an entry is not adopted again (" + std::to_string(again) + ")");
    g6(front_end_id("blocks", "Blocks.Frost Wolf!") == "blocks:frost_wolf_" && front_end_id("a", "").empty(), "front-end ids are Kiln ids");
}
// J3c's open points: a copy the game reads in a slot's place (an item clone, a drop-table copy) carries the slot's stand-in as a
// layer of the same owner and band, so the replayed value follows the copy and its withdrawal takes it off the copy too
void following() {
    constexpr size_t FROM = 0x70000, TO = 0x70100, OWN = 0x70200;
    mem<uint32_t>(FROM, 10), mem<uint32_t>(TO, 10), mem<uint32_t>(OWN, 99);
    const KilnOwner standin = 0x7E62F001, pack = 0x7E62F002;
    const uint32_t replayed = 25;
    g6(store_put(standin, kStandInSeq, KILN_CONTENT_ITEMS, WOOD, 3, -1, A(FROM), 4, reinterpret_cast<const uint8_t*>(&replayed), "replay/replay.sf.x.json"),
       "a stand-in layer on the game's slot");
    const uint32_t clone_id = 0x991;
    g6(store_follow_stand_ins(A(FROM), A(TO), 4, &clone_id) == 1, "the copy takes the slot's stand-in");
    g6(store_follow_stand_ins(A(FROM), A(OWN), 4, &clone_id) == 0, "a copy whose own value differs keeps its own");
    g6(store_follow_stand_ins(A(TO + 0x40), A(OWN), 4) == 0, "a slot without a stand-in gives nothing");
    std::string err;
    store_flush(&err);
    g6(at<uint32_t>(TO) == 25 && at<uint32_t>(FROM) == 25 && at<uint32_t>(OWN) == 99, "the replayed value is on the copy as on the slot");
    uint8_t orig[4];
    g6(store_original(A(TO), 4, orig) && std::memcmp(orig, &replayed, 4) == 0, "a pack's op on the copy computes on the stand-in, as on the slot");
    const uint32_t doubled = 50;
    store_put(pack, kPackSeqFloor + 1, KILN_CONTENT_ITEMS, clone_id, 3, -1, A(TO), 4, reinterpret_cast<const uint8_t*>(&doubled), "content/x.json");
    store_drop_owner(standin);
    store_flush(&err);
    g6(at<uint32_t>(FROM) == 10 && at<uint32_t>(TO) == 50, "the withdrawal takes it off the copy too (the pack's layer stays)");
    store_drop_owner(pack);
    store_flush(&err);
    g6(at<uint32_t>(TO) == 10, "and the copy's game value is back without either");
}
// Adoption at a world's begin (on a dedicated server the mods' OnLoad, which defines most clones, runs after the stage's hand-over):
// the live back-end composes the adopted entries in before the world binds anything, once
void world_adoption() {
    world();  // (it clears g_stage_extra)
    g_stage_extra = [](RegistryLive& in) {
        in.adopt = [](RegistryLive* l) {
            std::vector<std::string> notes;
            return registry_entries_adopt(l, {{false, KILN_CONTENT_ITEMS, "0b0b0b0b-0000-4000-8000-000000000001", "x.Blade", guid_text(G2), "x", "NewContent.Register"}}, &notes);
        };
    };
    stage({});
    g6(!g.in->result.definitions.count({"items", "x:blade"}), "the hand-over adopts nothing itself");
    registry_live_world_begin();
    const auto d = g.in->result.definitions.find({"items", "x:blade"});
    g6(d != g.in->result.definitions.end() && d->second.like == "game:sword_t2" && g.stage_result->definitions.count({"items", "x:blade"}),
       "a world's begin adopts the front-end's item (like its base), in the live composition's result too");
    g6(g.kiln_by_guid.count("items|0b0b0b0b-0000-4000-8000-000000000001") && g.kiln_by_guid.at("items|0b0b0b0b-0000-4000-8000-000000000001") == "x:blade",
       "the live back-end's GUID index names it");
    const size_t added = g.in->result.added.size();
    registry_live_world_begin();
    g6(g.in->result.added.size() == added, "the next world's begin adopts it once");
    g_stage_extra = nullptr;
}

// ids as registry_entries_prepare gives them (an added entry's stable GUID; a loot entry has its item's)
void prepared_ids(RegistryLive& in) {
    for (const auto& [ref, d] : in.result.definitions) {
        const std::string guid = fake_guid(ref.registry == "loot" ? "items" : ref.registry, ref.id);
        uint8_t g[16];
        guid_parse(guid, g);
        in.ids[ref.registry + "|" + ref.id] = guid, in.nums[ref.registry + "|" + ref.id] = fnv1a(g, 16);
    }
}

// review-gate-g6 F1: an added station is a station of the mod's own that a player places. Its item (one the registry adds) places a
// template of its own, a copy of what the like station's item places, whose Crafting and CraftingInteraction run and show the mod's
// workshop, and the recipes at it are listed in the like station's menu (as Kiln.Blocks' stations do, PropCompiler). Before, nothing
// placed that workshop: the item placed its like's building, which runs the game's workshop, so no station ever offered the recipes.
void stations_placed() {
    RegistryLive in = g6_live();
    {
        registry::BaseModel::Entry npc;
        npc.id = "game:npc_crafter_smith", npc.fields = {{"item", registry::Value::text("game:wood")}, {"npc", registry::Value::boolean(true)}};
        in.base.registries["stations"].push_back(std::move(npc));
        in.nums["stations|game:npc_crafter_smith"] = 0xbeef0003u;
    }
    in.mods = {g6_mod(in, "a", {
        {{"registry", "items"}, {"entry", "add"}, {"id", "a:bench_item"}, {"like", "game:bench_item"}},
        {{"registry", "items"}, {"entry", "add"}, {"id", "a:stall_item"}, {"like", "game:bench_item"}},
        {{"registry", "stations"}, {"entry", "add"}, {"id", "a:bench"}, {"like", "game:craftingstation_workbench"}, {"fields", {{"item", "a:bench_item"}}}},
        {{"registry", "stations"}, {"entry", "add"}, {"id", "a:bench2"}, {"like", "game:craftingstation_workbench"}, {"fields", {{"item", "a:bench_item"}}}},
        {{"registry", "stations"}, {"entry", "add"}, {"id", "a:stall"}, {"like", "game:npc_crafter_smith"}, {"fields", {{"item", "a:stall_item"}}}},
        {{"registry", "recipes"}, {"entry", "add"}, {"id", "a:plank"}, {"like", "game:plank_recipe"},
         {"fields", {{"inputs", json::array({{{"item", "game:wood"}, {"count", 2}}})}, {"outputs", json::array({{{"item", "game:wood"}, {"count", 1}}})}, {"station", "a:bench"}}}},
    })};
    compose_into(in);
    prepared_ids(in);
    std::string why;
    auto lower = [&](const char* reg, const char* id) {
        why.clear();
        const auto d = in.result.definitions.find({reg, id});
        return d == in.result.definitions.end() ? json() : registry_entry_definition({reg, id}, d->second, in, &why);
    };
    uint8_t g[16]{};
    guid_parse(fake_guid("stations", "a:bench"), g);
    const double workshop = fnv1a(g, 16);
    const std::string placed = fake_guid("stations.placed", "a:bench");
    json st = lower("stations", "a:bench");
    const json& p = at(st, "placed");
    g6(sv(p, "guid") == placed && sv(p, "name") == "a.bench.station" && sv(p, "base") == std::string("item:") + G6_BENCH &&
           nv(at(p, "fields"), "Crafting.workshopId") == workshop && nv(at(p, "fields"), "CraftingInteraction.workshopId") == workshop,
       "an added station's placed form is a template of its own, a copy of what its like station's item places, running and showing the mod's workshop: " +
           st.dump() + why);
    json item = lower("items", "a:bench_item");
    g6(sv(at(item, "refs"), "equipment.placedEntity") == placed, "the station's item places that template: " + item.dump() + why);
    json r = lower("recipes", "a:plank");
    g6(sv(r, "station") == "workshop:" + fake_guid("stations", "a:bench") && sv(r, "menu") == "0xbeef0001",
       "a recipe at the added station is listed in its like station's menu (a player's game gives the workshop a menu of its own like it): " + r.dump() + why);
    g6(lower("stations", "a:bench2").is_null() && why.find("places a:bench") != std::string::npos, "one item places one station: " + why);
    g6(lower("stations", "a:stall").is_null() && why.find("villager") != std::string::npos, "a villager's station is no like of a station a player places: " + why);
    {
        // a station refused at its lowering takes nothing of its item: prepare refuses it, composes again and defines the item anew
        RegistryLive p = g6_live();
        p.base.registries["stations"] = in.base.registries["stations"];
        p.nums["stations|game:npc_crafter_smith"] = 0xbeef0003u;
        p.mods = {g6_mod(p, "a", {
            {{"registry", "items"}, {"entry", "add"}, {"id", "a:stall_item"}, {"like", "game:bench_item"}},
            {{"registry", "stations"}, {"entry", "add"}, {"id", "a:stall"}, {"like", "game:npc_crafter_smith"}, {"fields", {{"item", "a:stall_item"}}}},
        })};
        compose_into(p);
        std::map<registry::EntryRef, json> defined;
        p.define_entry = [&](const auto& ref, const auto& body, auto*) { defined[ref] = body; return true; };
        p.forget_entry = [&](const auto& ref) { defined.erase(ref); };
        registry_entries_prepare(&p);
        g6(!p.result.definitions.count({"stations", "a:stall"}) && defined.count({"items", "a:stall_item"}) &&
               !at(defined[{"items", "a:stall_item"}], "refs").is_object(),
           "an item whose station is refused places what its like places: " + defined[{"items", "a:stall_item"}].dump());
    }
    auto adopted = in.result.definitions.at({"items", "a:bench_item"});
    adopted.source = "front-end:NewContent.Register";
    in.result.definitions[{"items", "a:bench_item"}] = adopted;
    g6(lower("stations", "a:bench").is_null() && why.find("no item the registry adds") != std::string::npos,
       "an older front-end's item keeps what it places: no station of the registry's: " + why);
}

// review-gate-g6 F2: an added skill node is its mod's in kiln.skills (the native slots go by mod: mods with few nodes first, then by
// mod id, so one mod's nodes never move for another's). Before, every registry node was defined with no mod: one nameless group
// of all mods' registry nodes, so a node of one mod moved when another mod added or dropped one (a save migration for its players).
void skills_owned() {
    RegistryLive in = g6_live();
    in.mods = {g6_mod(in, "a", {{{"registry", "skills"}, {"entry", "add"}, {"id", "a:node1"}, {"like", "game:skill_4475e8dd"}}})};
    compose_into(in);
    prepared_ids(in);
    std::string why;
    json n = registry_entry_definition({"skills", "a:node1"}, in.result.definitions.at({"skills", "a:node1"}), in, &why);
    g6(sv(n, "mod") == "a", "an added node names its mod for kiln.skills: " + n.dump() + why);
    const json doc = registry_skills_document(n);
    const json& nodes = at(doc, "nodes");
    g6(sv(doc, "mod") == "a" && doc.value("cache", true) == false && nodes.is_array() && nodes.size() == 1 && sv(nodes[0], "guid") == sv(n, "guid") &&
           !nodes[0].contains("registryId") && !nodes[0].contains("mod"),
       "kiln.skills is given the node as its mod's, out of its cache of code definitions (the registry defines it at every start): " + doc.dump());
}

// review-gate-g6 F3: a loot entry is its item's random loot; what it is like (where and how it drops) is no structure any save holds,
// so a mod may change it. Before, the install-wide record pinned the like item as the loot entry's structural base: a mod that
// changed it had its loot refused at every later start ("use a new Kiln id": for loot, a new item, its saved copies lost).
void loot_pin() {
    std::optional<std::string> stored;
    auto start = [&](const char* item_like, const char* loot_like) {
        RegistryLive in = g6_live();
        registry::BaseModel::Entry other;
        other.id = "game:bench_item", other.fields = {{"stack.min", registry::Value::integer(1)}, {"stack.max", registry::Value::integer(1)}};
        in.base.registries["loot"].push_back(std::move(other));
        in.ids["loot|game:bench_item"] = G6_BENCH;
        in.mods = {g6_mod(in, "a", {
            {{"registry", "items"}, {"entry", "add"}, {"id", "a:logs"}, {"like", item_like}},
            {{"registry", "loot"}, {"entry", "add"}, {"id", "a:logs"}, {"like", loot_like}},
        })};
        compose_into(in);
        in.define_entry = [](const auto&, const auto&, auto*) { return true; };
        in.forget_entry = [](const auto&) {};
        in.pin_definition = [&](const registry::EntryRef& ref, const json& body, std::string* why) {
            return registry::pin_entry(stored, ref.id.substr(0, ref.id.find(':')), ref.id, ref.registry, body.value("guid", ""), body.value("base", ""),
                                       [&](const std::string& text) { stored = text; return true; }, why);
        };
        registry_entries_prepare(&in);
        return in;
    };
    const RegistryLive first = start("game:wood", "game:wood");
    g6(first.result.definitions.count({"loot", "a:logs"}) && first.result.definitions.count({"items", "a:logs"}), "the first start pins the item and its loot");
    const RegistryLive later = start("game:wood", "game:bench_item");
    g6(later.result.definitions.count({"loot", "a:logs"}) && !refused_with(later.result, "structural game base"),
       "a later start whose loot entry is like another item keeps it: " + (later.result.refused.empty() ? std::string() : later.result.refused.front().reason));
    const RegistryLive moved = start("game:bench_item", "game:wood");
    g6(!moved.result.definitions.count({"items", "a:logs"}) && refused_with(moved.result, "structural game base"),
       "the item's own base stays pinned (its saved copies are of it)");
}
}  // namespace

// G6b: a link added between two game nodes is given to kiln.skills for the tree it builds at the start (registry_skill_links), by
// the mod of the field's last row; a link the base has, one to an added node or a node's link with itself is none of them
void skill_links_at_start() {
    RegistryLive in = g6_live();
    auto schema = std::make_shared<registry::Schema>(*in.schema);
    auto& links = schema->registries["skills"].fields["links"];
    links.read_only = false, links.ops = FieldOps::List, links.applies = Applies::Now;  // writable since G6b
    in.schema = schema;
    in.nums["skills|game:skill_00000002"] = 2u;
    registry::BaseModel::Entry third;
    third.id = "game:skill_00000002", third.fields = {{"cost", registry::Value::integer(1)}, {"kind", registry::Value::text("passive")},
                                                      {"links", registry::Value::of_list({registry::Value::text("game:skill_00000001")})}};
    in.base.registries["skills"].push_back(third);
    in.mods = {g6_mod(in, "linker", {{{"registry", "skills"}, {"select", {{"id", "game:skill_4475e8dd"}}}, {"field", "links"},
                                      {"list", {{"append", json::array({"game:skill_00000002", "game:skill_00000001"})}}}}}, "alter")};
    compose_into(in);
    const auto docs = registry_skill_links(in);
    g6(docs.size() == 1 && docs.count("linker") && docs.at("linker") == json::array({{{"from", "0x00000002"}, {"to", "0x4475e8dd"}}}),
       "the start's tree gets the one new link, from the named node to the edited one, as the mod's: " + json(docs).dump());
    std::map<std::string, json> given;
    in.define_links = [&](const std::map<std::string, json>& d) { given = d; };
    in.define_entry = [](const auto&, const auto&, auto*) { return true; };
    registry_entries_prepare(&in);
    g6(given == docs, "the start's preparation hands them over (RegistryLive::define_links)");
}

// review-gate-g6b: a start whose mods add no entry (no definitions: the stage service used to call registry_entries_prepare only
// with some) still hands kiln.skills the links its mods add between game nodes; a start with neither hands over none
void skill_links_without_entries() {
    RegistryLive in = g6_live();
    auto schema = std::make_shared<registry::Schema>(*in.schema);
    auto& links = schema->registries["skills"].fields["links"];
    links.read_only = false, links.ops = FieldOps::List, links.applies = Applies::Now;
    in.schema = schema;
    in.nums["skills|game:skill_00000002"] = 2u;
    registry::BaseModel::Entry third;
    third.id = "game:skill_00000002", third.fields = {{"cost", registry::Value::integer(1)}, {"kind", registry::Value::text("passive")}};
    in.base.registries["skills"].push_back(third);
    in.mods = {g6_mod(in, "linker", {{{"registry", "skills"}, {"select", {{"id", "game:skill_4475e8dd"}}}, {"field", "links"},
                                      {"list", {{"append", json::array({"game:skill_00000002"})}}}}}, "alter")};
    compose_into(in);
    g6(in.result.definitions.empty(), "the start adds no entry");
    std::map<std::string, json> given;
    int calls = 0;
    in.define_links = [&](const std::map<std::string, json>& d) { given = d, ++calls; };
    in.define_entry = [](const auto&, const auto&, auto*) { return true; };
    registry_entries_start(&in);
    g6(calls == 1 && given.count("linker") && given.at("linker") == json::array({{{"from", "0x00000002"}, {"to", "0x4475e8dd"}}}),
       "its links between game nodes still go to kiln.skills for the start's tree: " + json(given).dump());
    in.mods.clear();
    compose_into(in);
    given = {{"stale", json::array()}}, calls = 0;
    registry_entries_start(&in);
    g6(calls == 1 && given.empty(), "a start with neither: kiln.skills is told there are none (a mod's earlier links are taken back)");
}

// review-gate-g6b: a link a start adds is its own mod's (the row that put it in the value), not the mod of the field's last row: kiln.skills
// holds it under that mod's owner and takes it back with that mod
void skill_links_by_their_mod() {
    RegistryLive in = g6_live();
    auto schema = std::make_shared<registry::Schema>(*in.schema);
    auto& links = schema->registries["skills"].fields["links"];
    links.read_only = false, links.ops = FieldOps::List, links.applies = Applies::Now;
    in.schema = schema;
    in.nums["skills|game:skill_00000002"] = 2u;
    registry::BaseModel::Entry third;
    third.id = "game:skill_00000002", third.fields = {{"cost", registry::Value::integer(1)}, {"kind", registry::Value::text("passive")}};
    in.base.registries["skills"].push_back(third);
    in.mods = {g6_mod(in, "linker", {{{"registry", "skills"}, {"select", {{"id", "game:skill_4475e8dd"}}}, {"field", "links"},
                                      {"list", {{"append", json::array({"game:skill_00000002"})}}}}}, "alter"),
               g6_mod(in, "cutter", {{{"registry", "skills"}, {"select", {{"id", "game:skill_4475e8dd"}}}, {"field", "links"},
                                      {"list", {{"remove", json::array({"game:skill_00000001"})}}}}}, "alter")};
    compose_into(in);
    const auto docs = registry_skill_links(in);
    g6(docs.size() == 1 && docs.count("linker") && docs.at("linker") == json::array({{{"from", "0x00000002"}, {"to", "0x4475e8dd"}}}),
       "the added link is linker's, though cutter's row is the field's last: " + json(docs).dump());
}

// kiln#198: drops add. A drop table of the mod's own: a copy of the like game table, served by kiln.assets as a new
// DefaultInventoryResource under the entry's stable GUID; the registry's rows on the entry are its values.
namespace fake_assets {
struct Put { KilnOwner owner; KilnAssetKey key; std::vector<uint8_t> bytes; uint32_t flags; };
std::vector<Put> puts;
std::vector<KilnAssetKey> removed;
std::map<std::string, std::vector<uint8_t>> game;  // GUID text -> the game's table bytes
std::string text(const uint8_t g[16]) { return guid_text(g); }
KilnResult KILN_CALL read(const KilnAssetKey* key, void* buffer, size_t capacity, size_t* out_len) {
    if (key->type != kDropTableResourceType) return KILN_ERR_NOT_FOUND;
    const auto it = game.find(text(key->guid));
    if (it == game.end()) return KILN_ERR_NOT_FOUND;
    *out_len = it->second.size();
    if (capacity < it->second.size()) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, it->second.data(), it->second.size());
    return KILN_OK;
}
KilnResult KILN_CALL put(KilnOwner owner, const KilnAssetKey* key, const void* data, size_t len, uint32_t flags) {
    puts.push_back({owner, *key, std::vector<uint8_t>(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len), flags});
    return KILN_OK;
}
KilnResult KILN_CALL remove(KilnOwner, const KilnAssetKey* key) { removed.push_back(*key); return KILN_OK; }
int32_t KILN_CALL is_new(const KilnAssetKey* key) {
    for (const Put& p : puts)
        if (std::memcmp(p.key.guid, key->guid, 16) == 0 && p.key.type == key->type) return 1;
    return 0;
}
KilnAssetsApi api() {
    KilnAssetsApi a{};
    a.header.size = sizeof a;
    a.resource_read = &read, a.resource_put = &put, a.resource_remove = &remove, a.resource_is_new = &is_new;
    return a;
}
}  // namespace fake_assets

void drop_tables() {
    constexpr const char* GENTIAN_SEEDLING = "9d99804b-6349-440c-a457-1a9f79ca31a3";  // game:t5_plant_growth_yellow_gentian_seedling_0 (RE.md 1)
    uint32_t kind = 0;
    g6(registry_entry_backend("drops", &kind) == EntryBackend::DropTable && kind == KILN_CONTENT_DROPS,
       "drops has an entry back-end: a drop table of the mod's own (kiln#198)");
    RegistryLive in = g6_live();
    auto schema = std::make_shared<registry::Schema>(*in.schema);
    auto& drops = schema->registries["drops"];
    drops.name = "drops", drops.add = true;
    drops.fields["weight"] = field("weight", FieldType::Float);  // stands for the table's stacks (the schema's entries list)
    in.schema = schema;
    registry::BaseModel::Entry table;
    table.id = "game:t5_plant_growth_yellow_gentian_seedling_0";
    table.fields = {{"weight", registry::Value::number(100)}};
    in.base.registries["drops"].push_back(table);
    in.ids["drops|game:t5_plant_growth_yellow_gentian_seedling_0"] = "9D99804B-6349-440C-A457-1A9F79CA31A3";
    in.nums["drops|game:t5_plant_growth_yellow_gentian_seedling_0"] = 0x1234u;
    in.nums["drops|game:drops_noguid"] = 0x99u;
    registry::BaseModel::Entry noguid;
    noguid.id = "game:drops_noguid";
    in.base.registries["drops"].push_back(noguid);
    in.mods = {g6_mod(in, "nightcrops", {
        {{"registry", "drops"}, {"entry", "add"}, {"id", "nightcrops:lily_seedling"}, {"like", "game:t5_plant_growth_yellow_gentian_seedling_0"}},
        {{"registry", "drops"}, {"entry", "add"}, {"id", "nightcrops:lily_copy"}, {"like", "nightcrops:lily_seedling"}},
        {{"registry", "drops"}, {"entry", "add"}, {"id", "nightcrops:nothing"}, {"like", "game:drops_noguid"}},
    })};
    compose_into(in);
    g6(in.result.definitions.size() == 3, "the three table adds compose (" + std::to_string(in.result.definitions.size()) + ")");
    for (const auto& [ref, d] : in.result.definitions) {
        const std::string guid = fake_guid(ref.registry, ref.id);
        uint8_t g[16];
        guid_parse(guid, g);
        in.ids[ref.registry + "|" + ref.id] = guid, in.nums[ref.registry + "|" + ref.id] = fnv1a(g, 16);
    }
    std::string why;
    auto lower = [&](const char* id) {
        why.clear();
        const auto d = in.result.definitions.find({"drops", id});
        return d == in.result.definitions.end() ? json() : registry_entry_definition({"drops", id}, d->second, in, &why);
    };
    const json t = lower("nightcrops:lily_seedling");
    g6(sv(t, "guid") == fake_guid("drops", "nightcrops:lily_seedling") && sv(t, "base") == GENTIAN_SEEDLING && sv(t, "registryId") == "nightcrops:lily_seedling" &&
           sv(t, "registryKind") == "drops",
       "an added table lowers into a copy of its like game table under its stable GUID: " + t.dump() + why);
    g6(lower("nightcrops:lily_copy").is_null() && why.find("copy of a game table") != std::string::npos, "a copy of an added table is refused with its reason: " + why);
    g6(lower("nightcrops:nothing").is_null() && why.find("no table GUID") != std::string::npos, "a like without a table GUID is refused: " + why);

    // the native back-end: kiln.assets serves the copy
    fake_assets::puts.clear(), fake_assets::removed.clear(), fake_assets::game.clear();
    std::vector<uint8_t> bytes(76);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i * 7 + 1);
    fake_assets::game[GENTIAN_SEEDLING] = bytes;
    const KilnAssetsApi A = fake_assets::api();
    const KilnOwner owner = 0x51;
    g6(drop_table_put(&A, owner, t, &why) && fake_assets::puts.size() == 1, "the table is put: " + why);
    if (fake_assets::puts.size() == 1) {
        const auto& p = fake_assets::puts[0];
        g6(guid_text(p.key.guid) == fake_guid("drops", "nightcrops:lily_seedling") && p.key.type == 0x3eb1bc48u && p.key.part == 0 && p.bytes == bytes &&
               p.flags == KILN_ASSET_PUT_NEW && p.owner == owner,
           "as a new keen::ecs::DefaultInventoryResource under the entry's GUID, the like table's bytes as they are, by the entry's owner");
    }
    g6(drop_table_put(&A, owner, t, &why) && fake_assets::puts.size() == 1, "the same table again (a later start) is not put again");
    g6(drop_table_served(&A, sv(t, "guid"), &why), "a served table is registered: " + why);
    KilnAssetKey game_key{}, added_key{}, template_key{};
    guid_parse(GENTIAN_SEEDLING, game_key.guid), guid_parse(sv(t, "guid"), added_key.guid), guid_parse(sv(t, "guid"), template_key.guid);
    game_key.type = added_key.type = 0x3eb1bc48u, template_key.type = 0x12345678u;
    g6(drop_table_listed(&A, game_key) && !drop_table_listed(&A, added_key) && drop_table_listed(&A, template_key),
       "the base lists the game's tables, never one served as a mod's (an earlier start's put), and leaves other types alone");
    json gone = t;
    gone["base"] = "00000000-0000-4000-8000-0000000000ff";
    gone["guid"] = fake_guid("drops", "nightcrops:other");
    g6(!drop_table_put(&A, 0x52, gone, &why) && why.find("no drop table the game has") != std::string::npos && fake_assets::puts.size() == 1,
       "a like the game has no table of is refused, nothing put: " + why);
    g6(!drop_table_served(&A, sv(gone, "guid"), &why), "a table never put is not registered: " + why);
    KilnAssetsApi none{};
    g6(!drop_table_put(&none, owner, t, &why) && why.find("kiln.assets") != std::string::npos, "without kiln.assets' resources the add is refused: " + why);
    drop_table_take_back(&A, owner);
    g6(fake_assets::removed.size() == 1 && std::memcmp(fake_assets::removed[0].guid, added_key.guid, 16) == 0,
       "a table not added in a start comes off kiln.assets");
    g6(drop_table_put(&A, owner, t, &why) && fake_assets::puts.size() == 2, "and is put again when it is added again");

    // the start: the definition goes through the adapter and pins its identity (missing content: entry_compat)
    std::map<registry::EntryRef, json> defined, pinned;
    std::optional<std::string> stored;
    in.define_entry = [&](const auto& ref, const auto& body, std::string*) { defined[ref] = body; return true; };
    in.pin_definition = [&](const auto& ref, const auto& body, std::string* why) {
        pinned[ref] = body;
        return registry::pin_entry(stored, ref.id.substr(0, ref.id.find(':')), ref.id, ref.registry, body.value("guid", ""), body.value("base", ""),
                                   [&](const std::string& text) { stored = text; return true; }, why);
    };
    registry_entries_prepare(&in);
    const registry::EntryRef lily{"drops", "nightcrops:lily_seedling"};
    g6(defined.count(lily) && sv(pinned[lily], "guid") == fake_guid("drops", "nightcrops:lily_seedling") && sv(pinned[lily], "base") == GENTIAN_SEEDLING,
       "the added table is defined and pins its GUID and its like table");
    g6(!in.result.definitions.count({"drops", "nightcrops:lily_copy"}) && refused_with(in.result, "copy of a game table") &&
           in.result.definitions.count(lily),
       "a refused table is refused alone, named; the valid one stays");
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    {
        std::vector<std::string> errors;
        g_regmap = std::make_shared<registry::map::RegMap>();
        if (!registry::map::load_dir(KILN_REGMAP_DIR, "server", "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2", g_regmap.get(), &errors)) g_regmap.reset();
    }
    lowering();
    guarding();
    preparing();
    adopting();
    following();
    world_adoption();
    stations_placed();
    skills_owned();
    loot_pin();
    skill_links_at_start();
    skill_links_without_entries();
    skill_links_by_their_mod();
    drop_tables();
    std::printf("registry-entries-g6-test: %d checks, %d failed\n", g6_checks, g6_failures);
    return g6_failures ? 1 : 0;
}
