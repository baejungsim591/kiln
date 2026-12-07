// SPDX-License-Identifier: MIT
// kiln.content, host test: dev.32's registries over kiln.gamedata's sections (creatures, arsenals, perks) in the live back-end
// (registry_live.cpp bind_section and its binders), over the real store, IR and composition, on a made-up gamedata world
// (registry_live_test.cpp's GdSectionFake: entries by GUID, value slots by path, components an entry lacks, a perk's one value).
// Each live field: write, read, revert, a relative op over the value below, another writer, a per-entry refusal in Kiln
// words; a perk's whole-number value refuses a fraction (not_exact) and its tooltip row follows; an arsenal keeps its attacks.
// registry_gd_live_test.sh builds and runs it.
#define main registry_live_baseline_main
#include "registry_live_test.cpp"
#undef main
#include "services/kiln_gamedata.h"
#include <cmath>

namespace {
using namespace kc;

constexpr uint32_t VUKAH = 0xC1, WOLF = 0xC2, ARS = 0xA1, PERK_INT = 0xB1, PERK_FLOAT = 0xB2, PERK_ARMOR = 0xB3, BOLT = 0xD1, BLAST = 0xD2;
// dev.32 round 2 (impacts): a projectile and an explosion (templates with an Impact component): the bolt's lifetime and push-back
// config, the blast has a lifetime and no push-back config of its own
const uint8_t D1[16] = {0xd1, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7}, D2[16] = {0xd2, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8};
constexpr size_t BOLT_AT = 0x53000, BLAST_AT = 0x53100;
const uint8_t C1[16] = {0xc1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, C2[16] = {0xc2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2},
              A1[16] = {0xa1, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3}, B1[16] = {0xb1, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4},
              B2[16] = {0xb2, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5}, B3[16] = {0xb3, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6};
constexpr size_t VUKAH_AT = 0x50000, WOLF_AT = 0x50100, ARS_AT = 0x51000, PERK_INT_AT = 0x52000, PERK_FLOAT_AT = 0x52100, PERK_ARMOR_AT = 0x52200;
// dev.32 R3c: two storage entries (templates too): a Magic chest (crafting stock, takes area deposits) and an ordinary chest
// (the trial merge: their own GUIDs, numbers and addresses; the impacts fixtures above hold D1/D2, 0xD1/0xD2 and 0x53000)
constexpr uint32_t MAGIC = 0xE1, CHEST = 0xE2;
const uint8_t E1[16] = {0xe1, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9}, E2[16] = {0xe2, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10};
constexpr size_t MAGIC_AT = 0x55000, CHEST_AT = 0x55100;
// loot-registry: a loot chest (its template holds RandomLootSlotCount and RandomLoot: the silver chest that gives exactly one
// random item) and a loot container with a range; the chest fixture above holds neither, so its fields are absent (it stands for
// a template without the components: the game's own player chests hold an inert 1..4 count, a station, a villager or a feeder none)
constexpr uint32_t SILVER = 0xE3, CORPSE = 0xE4;
const uint8_t E3[16] = {0xe3, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13}, E4[16] = {0xe4, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14};
constexpr size_t SILVER_AT = 0x55200, CORPSE_AT = 0x55300;
bool g_chest_no_inventory = false;  // cstock-live step 2: the ordinary chest's template has no inventory (a well's shape)
// round 3 (the Gate, G11): a natural spawner (a template with a RandomSpawner): how many may live at once (u8), its shortest wait
// (a time) and whether it respawns
constexpr uint32_t DEN = 0xF1;
const uint8_t F1[16] = {0xf1, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11};
constexpr size_t DEN_AT = 0x56000;
// 0.2.0-dev.32.1 (the movement registry): a player template (the one every player's character is made from): its step heights,
// its fall damage distances and its map discovery range, floats read at use from the template
constexpr uint32_t PLAYER = 0xF2;
const uint8_t F2[16] = {0xf2, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12};
constexpr size_t PLAYER_AT = 0x57000;
// dev.32 R3c: three skill nodes by their 32-bit id: an attribute node (a whole-number amount), a passive with levels (a scaled
// amount: value 0, growth 0.1 a level), a root (no amount)
constexpr uint32_t SK_ATTR = 0x81d8b64f, SK_PASSIVE = 0xa598792e, SK_ROOT = 0x8efcc472;
constexpr size_t SK_ATTR_AT = 0x54000, SK_PASSIVE_AT = 0x54100;
const std::string kAmount = "configValues.0x0a0c87e7";
const char* const kLeaves[] = {"selectionChance", "threat", "minRange", "maxRange", "maxVerticalRange"};

Entry gd_entry(uint32_t id, const char* name, size_t at, const uint8_t g[16]) {
    Entry e;
    e.id = id, e.name = name, e.addr = A(at);
    std::memcpy(e.guid, g, 16);
    return e;
}
void gd_slot_at(uint32_t section, uint32_t id, const std::string& path, size_t at, uint8_t bytes, uint8_t vt, std::shared_ptr<EnumInfo> en = nullptr,
                size_t tip = 0) {
    GdValueSlot s;
    s.addr = A(at), s.kind = 16 + section, s.id = id, s.field = static_cast<int32_t>(g_gd_sections[section].slots.size());
    s.f.path = path, s.f.offset = 0, s.f.bytes = bytes, s.f.vt = vt, s.f.writable = true, s.f.is_signed = vt == KILN_CV_INT;
    if (en) s.f.enum_kind = KILN_CONTENT_ENUM, s.f.en = std::move(en);
    if (tip) s.tip = A(tip), s.tip_format = 0;
    g_gd_sections[section].slots[{id, path}] = s;
}

// the made-up gamedata world, beside registry_live_test's items
void gd_world() {
    world();
    g_gd_sections.clear();
    auto factions = std::make_shared<EnumInfo>();
    factions->values = {{"Environment", 0}, {"Vukah", 3}, {"Wildlife", 5}, {"PlayerAlly", 11}};
    GdSectionFake& T = g_gd_sections[KILN_GD_TEMPLATES];
    T.entries[guid_text(C1)] = gd_entry(VUKAH, "Enemy_Vukah_Melee", VUKAH_AT, C1);
    T.entries[guid_text(C2)] = gd_entry(WOLF, "Animal_Wildlife_Wolf", WOLF_AT, C2);
    gd_slot_at(KILN_GD_TEMPLATES, VUKAH, "Level.dataStorage[0]", VUKAH_AT + 0x0, 4, KILN_CV_INT);
    gd_slot_at(KILN_GD_TEMPLATES, VUKAH, "Faction.faction", VUKAH_AT + 0x4, 1, KILN_CV_INT, factions);
    gd_slot_at(KILN_GD_TEMPLATES, VUKAH, "Enemy01BehaviorState.combatCommitmentSetup.view.range", VUKAH_AT + 0x8, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_TEMPLATES, VUKAH, "DamageSusceptibility.dataStorage[2]", VUKAH_AT + 0xC, 4, KILN_CV_FLOAT);
    T.absent.insert({VUKAH, "ScaleComponent.uniformScale"});  // the Vukah has no size of its own
    gd_slot_at(KILN_GD_TEMPLATES, WOLF, "Level.dataStorage[0]", WOLF_AT + 0x0, 4, KILN_CV_INT);
    gd_slot_at(KILN_GD_TEMPLATES, WOLF, "ScaleComponent.uniformScale", WOLF_AT + 0x4, 4, KILN_CV_FLOAT);
    T.entries[guid_text(E1)] = gd_entry(MAGIC, "Prop_Decoration_T1_Storage_24_Magic", MAGIC_AT, E1);
    T.entries[guid_text(E2)] = gd_entry(CHEST, "Prop_Decoration_T1_Storage_24", CHEST_AT, E2);
    gd_slot_at(KILN_GD_TEMPLATES, MAGIC, "InventoryCraftingStock.canReceiveAreaDeposit", MAGIC_AT, 1, KILN_CV_BOOL);
    T.absent.insert({CHEST, "InventoryCraftingStock.canReceiveAreaDeposit"});  // an ordinary chest is no crafting stock
    mem<uint8_t>(MAGIC_AT, 1);
    T.entries[guid_text(E3)] = gd_entry(SILVER, "LootChest_Random_silver_noMultiplayerScaling", SILVER_AT, E3);
    T.entries[guid_text(E4)] = gd_entry(CORPSE, "LootContainer_Enemy_Corpse_Goat", CORPSE_AT, E4);
    for (const auto& [id, at] : {std::pair{SILVER, SILVER_AT}, {CORPSE, CORPSE_AT}}) {
        gd_slot_at(KILN_GD_TEMPLATES, id, "RandomLootSlotCount.slotsMin", at, 1, KILN_CV_INT);
        gd_slot_at(KILN_GD_TEMPLATES, id, "RandomLootSlotCount.slotsMax", at + 1, 1, KILN_CV_INT);
        gd_slot_at(KILN_GD_TEMPLATES, id, "RandomLoot.disableRandomLoot", at + 4, 1, KILN_CV_BOOL);
        gd_slot_at(KILN_GD_TEMPLATES, id, "InventorySetup.availableSlotCount", at + 8, 1, KILN_CV_INT);  // lane B: the container's slot count
        mem<uint8_t>(at + 8, 8);
    }
    T.absent.insert({VUKAH, "InventorySetup.availableSlotCount"});  // a creature template holds no inventory (nearly all of them)
    gd_slot_at(KILN_GD_TEMPLATES, CHEST, "InventorySetup.availableSlotCount", CHEST_AT + 0x20, 1, KILN_CV_INT);  // an ordinary chest: 24 slots
    mem<uint8_t>(CHEST_AT + 0x20, 24);
    mem<uint8_t>(SILVER_AT, 1), mem<uint8_t>(SILVER_AT + 1, 1), mem<uint8_t>(CORPSE_AT, 1), mem<uint8_t>(CORPSE_AT + 1, 4);
    for (const char* f : {"RandomLootSlotCount.slotsMin", "RandomLootSlotCount.slotsMax", "RandomLoot.disableRandomLoot"})
        T.absent.insert({CHEST, f});  // the chest fixture rolls no random loot
    GdSectionFake& K = g_gd_sections[KILN_GD_SKILLS];
    K.entries["skill-attr"] = gd_entry(SK_ATTR, "skill_81d8b64f", SK_ATTR_AT, E1);
    K.entries["skill-passive"] = gd_entry(SK_PASSIVE, "skill_a598792e", SK_PASSIVE_AT, E2);
    K.entries["skill-root"] = gd_entry(SK_ROOT, "skill_8efcc472", SK_ATTR_AT + 0x80, E1);
    gd_slot_at(KILN_GD_SKILLS, SK_ATTR, kAmount, SK_ATTR_AT, 4, KILN_CV_INT);
    gd_slot_at(KILN_GD_SKILLS, SK_PASSIVE, kAmount, SK_PASSIVE_AT, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_SKILLS, SK_PASSIVE, kAmount + ".scaleFactor", SK_PASSIVE_AT + 4, 4, KILN_CV_FLOAT);
    K.absent.insert({SK_ROOT, kAmount});  // a root has no amount config at all
    mem<int32_t>(SK_ATTR_AT, 1), mem<float>(SK_PASSIVE_AT, 0.0f), mem<float>(SK_PASSIVE_AT + 4, 0.1f);
    mem<uint32_t>(VUKAH_AT, 7), mem<uint8_t>(VUKAH_AT + 4, 3), mem<float>(VUKAH_AT + 8, 18.0f), mem<float>(VUKAH_AT + 0xC, 1.5f);
    mem<uint32_t>(WOLF_AT, 3), mem<float>(WOLF_AT + 4, 1.5f);
    GdSectionFake& R = g_gd_sections[KILN_GD_ARSENALS];
    R.entries[guid_text(A1)] = gd_entry(ARS, "", ARS_AT, A1);
    R.lists[{ARS, "attacks"}] = 2;
    for (int i = 0; i < 2; ++i)
        for (int k = 0; k < 5; ++k)
            gd_slot_at(KILN_GD_ARSENALS, ARS, "attacks[" + std::to_string(i) + "].description." + kLeaves[k], ARS_AT + 0x20 * i + 4 * k, 4, KILN_CV_FLOAT);
    mem<float>(ARS_AT + 0x00, 1.0f), mem<float>(ARS_AT + 0x04, 9.0f), mem<float>(ARS_AT + 0x0C, 2.5f);  // attack 0
    mem<float>(ARS_AT + 0x20, 0.5f), mem<float>(ARS_AT + 0x24, 3.0f), mem<float>(ARS_AT + 0x2C, 8.0f);  // attack 1
    GdSectionFake& P = g_gd_sections[KILN_GD_PERKS];
    P.entries[guid_text(B1)] = gd_entry(PERK_INT, "Perk_Max_Adder_Health_T7", PERK_INT_AT, B1);
    P.entries[guid_text(B2)] = gd_entry(PERK_FLOAT, "Perk_Mana_Cost_Mod_10", PERK_FLOAT_AT, B2);
    P.entries[guid_text(B3)] = gd_entry(PERK_ARMOR, "Perk_Armor_Fog", PERK_ARMOR_AT, B3);
    P.shown[PERK_INT] = "impactValues.0x0a0c87e7", P.shown[PERK_FLOAT] = "impactValues.0x0a0c87e7", P.shown[PERK_ARMOR] = "none";
    gd_slot_at(KILN_GD_PERKS, PERK_INT, "impactValues.0x0a0c87e7", PERK_INT_AT, 4, KILN_CV_INT, nullptr, PERK_INT_AT + 4);
    gd_slot_at(KILN_GD_PERKS, PERK_FLOAT, "impactValues.0x0a0c87e7", PERK_FLOAT_AT, 4, KILN_CV_FLOAT, nullptr, PERK_FLOAT_AT + 4);
    gd_slot_at(KILN_GD_PERKS, PERK_ARMOR, "perkArmorSetup.isSet", PERK_ARMOR_AT, 1, KILN_CV_BOOL);
    gd_slot_at(KILN_GD_PERKS, PERK_ARMOR, "perkArmorSetup.distribution.fog", PERK_ARMOR_AT + 4, 4, KILN_CV_FLOAT);
    mem<int32_t>(PERK_INT_AT, 140), mem<int32_t>(PERK_INT_AT + 4, 140);
    mem<float>(PERK_FLOAT_AT, -0.1f), mem<int32_t>(PERK_FLOAT_AT + 4, -10);
    mem<uint8_t>(PERK_ARMOR_AT, 1), mem<float>(PERK_ARMOR_AT + 4, 0.03f);
    auto pushes = std::make_shared<EnumInfo>();
    pushes->values = {{"None", 0}, {"Small", 1}, {"Normal", 2}, {"Big", 3}, {"VeryBig", 4}, {"VerySmall", 5}, {"PullSmall", 6}, {"PullNormal", 7}};
    T.entries[guid_text(D1)] = gd_entry(BOLT, "Projectile_Player_Staff_Fireball_1", BOLT_AT, D1);
    T.entries[guid_text(D2)] = gd_entry(BLAST, "Explosion_Player_Spell_Fireball_1", BLAST_AT, D2);
    gd_slot_at(KILN_GD_TEMPLATES, BOLT, "LifeTime.lifeTime", BOLT_AT, 8, KILN_CV_TIME);
    gd_slot_at(KILN_GD_TEMPLATES, BOLT, "ImpactConfiguration.configValues.0xe5254945", BOLT_AT + 8, 1, KILN_CV_INT, pushes);
    gd_slot_at(KILN_GD_TEMPLATES, BLAST, "LifeTime.lifeTime", BLAST_AT, 8, KILN_CV_TIME);
    T.absent.insert({BLAST, "ImpactConfiguration.configValues.0xe5254945"});  // no push-back config of its own
    mem<int64_t>(BOLT_AT, 5'000'000'000ll), mem<uint8_t>(BOLT_AT + 8, 1), mem<int64_t>(BLAST_AT, 1'000'000'000ll);
    T.entries[guid_text(F1)] = gd_entry(DEN, "Spawnpoints_Wildbeast_Wolf_Den", DEN_AT, F1);
    gd_slot_at(KILN_GD_TEMPLATES, DEN, "RandomSpawner.maxEntitiesAlive", DEN_AT, 1, KILN_CV_INT);
    gd_slot_at(KILN_GD_TEMPLATES, DEN, "RandomSpawner.minSpawnTimeout", DEN_AT + 8, 8, KILN_CV_TIME);
    gd_slot_at(KILN_GD_TEMPLATES, DEN, "RandomSpawner.allowRespawn", DEN_AT + 16, 1, KILN_CV_BOOL);
    mem<uint8_t>(DEN_AT, 3), mem<int64_t>(DEN_AT + 8, 60'000'000'000ll), mem<uint8_t>(DEN_AT + 16, 1);
    T.entries[guid_text(F2)] = gd_entry(PLAYER, "1_Player", PLAYER_AT, F2);
    gd_slot_at(KILN_GD_TEMPLATES, PLAYER, "MovementColliderConfig.maxStepHeightVoxels", PLAYER_AT, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_TEMPLATES, PLAYER, "MovementColliderConfig.maxStepHeightProps", PLAYER_AT + 4, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_TEMPLATES, PLAYER, "FallDamage.fallDamageStartDistance", PLAYER_AT + 8, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_TEMPLATES, PLAYER, "FallDamage.fallDamageLethalDistance", PLAYER_AT + 12, 4, KILN_CV_FLOAT);
    gd_slot_at(KILN_GD_TEMPLATES, PLAYER, "FogOfWarDiscovery.discoveryRange", PLAYER_AT + 16, 4, KILN_CV_FLOAT);
    mem<float>(PLAYER_AT, 0.9f), mem<float>(PLAYER_AT + 4, 0.51f), mem<float>(PLAYER_AT + 8, 8.0f), mem<float>(PLAYER_AT + 12, 16.0f),
        mem<float>(PLAYER_AT + 16, 300.0f);
}

registry::Value vstruct(std::vector<std::pair<std::string, registry::Value>> kv) {
    registry::Value x;
    x.kind = registry::Value::Struct;
    std::sort(kv.begin(), kv.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [k, v] : kv) x.keys.push_back(k), x.list.push_back(v);
    return x;
}
registry::BaseModel gd_base() {
    using registry::Value;
    registry::BaseModel b = base();
    registry::BaseModel::Entry v;
    v.id = "game:enemy_vukah_melee";
    v.fields["level"] = Value::integer(7), v.fields["faction"] = Value::text("vukah"), v.fields["sight.range"] = Value::number(18);
    v.fields["resist.cut"] = Value::number(1.5), v.fields["scale"] = Value{}, v.fields["kind"] = Value::text("enemy");
    v.fields["arsenal"] = Value::text("game:enemy_vukah_melee");
    v.fields["loot.slotsCap"] = Value{};  // a creature template holds no inventory: null (loot-registry lane B)
    v.traits.insert("enemy");
    registry::BaseModel::Entry w;
    w.id = "game:animal_wildlife_wolf";
    w.fields["level"] = Value::integer(3), w.fields["scale"] = Value::number(1.5), w.fields["kind"] = Value::text("wildlife");
    w.traits.insert("wildlife");
    b.registries["creatures"] = {v, w};
    registry::BaseModel::Entry a;
    a.id = "game:enemy_vukah_melee";
    a.fields["attacks"] = Value::of_list({vstruct({{"chance", Value::number(1)}, {"threat", Value::number(9)}, {"minRange", Value::number(0)},
                                                   {"maxRange", Value::number(2.5)}, {"maxHeight", Value::number(0)}}),
                                          vstruct({{"chance", Value::number(0.5)}, {"threat", Value::number(3)}, {"minRange", Value::number(0)},
                                                   {"maxRange", Value::number(8)}, {"maxHeight", Value::number(0)}})});
    b.registries["arsenals"] = {a};
    registry::BaseModel::Entry p1, p2, p3;
    p1.id = "game:perk_max_adder_health_t7", p1.fields["value"] = Value::number(140);
    p2.id = "game:perk_mana_cost_mod_10", p2.fields["value"] = Value::number(-0.1);
    p3.id = "game:perk_armor_fog", p3.fields["value"] = Value{}, p3.fields["armor.enabled"] = Value::boolean(true), p3.fields["armor.shroud"] = Value::number(0.03);
    b.registries["perks"] = {p1, p2, p3};
    registry::BaseModel::Entry i1, i2;
    i1.id = "game:projectile_player_staff_fireball_1", i1.fields["kind"] = Value::text("projectile"), i1.fields["lifetime"] = Value::number(5);
    i1.fields["pushBack"] = Value::text("small"), i1.traits.insert("projectile");
    i2.id = "game:explosion_player_spell_fireball_1", i2.fields["kind"] = Value::text("area"), i2.fields["lifetime"] = Value::number(1);
    i2.fields["pushBack"] = Value{}, i2.traits.insert("area");
    b.registries["impacts"] = {i1, i2};
    registry::BaseModel::Entry m, c;
    m.id = "game:prop_decoration_t1_storage_24_magic", m.fields["craftingStock"] = Value::boolean(true), m.fields["areaDeposit"] = Value::boolean(true);
    m.traits.insert("container");
    c.id = "game:prop_decoration_t1_storage_24", c.fields["craftingStock"] = Value::boolean(false), c.fields["areaDeposit"] = Value{};
    if (!g_chest_no_inventory) c.traits.insert("container");
    registry::BaseModel::Entry silver, corpse;
    silver.id = "game:lootchest_random_silver_nomultiplayerscaling", corpse.id = "game:lootcontainer_enemy_corpse_goat";
    silver.fields["loot.disabled"] = Value::boolean(false), silver.fields["loot.slots.min"] = Value::integer(1), silver.fields["loot.slots.max"] = Value::integer(1);
    corpse.fields["loot.disabled"] = Value::boolean(false), corpse.fields["loot.slots.min"] = Value::integer(1), corpse.fields["loot.slots.max"] = Value::integer(4);
    for (const char* f : {"loot.disabled", "loot.slots.min", "loot.slots.max"}) c.fields[f] = Value{};  // no random loot here
    // lane B: the container's slot count (read-only, no back-end: the base's own read): 8 on the loot containers, the chest fixture's own
    silver.fields["loot.slotsCap"] = Value::integer(8), corpse.fields["loot.slotsCap"] = Value::integer(8), c.fields["loot.slotsCap"] = Value::integer(24);
    m.fields["loot.slotsCap"] = Value::integer(24);
    silver.traits.insert("container"), corpse.traits.insert("container");
    b.registries["storage"] = {m, c, silver, corpse};
    registry::BaseModel::Entry k1, k2, k3;
    k1.id = "game:skill_81d8b64f", k1.fields["amount"] = Value::number(1), k1.fields["amountPerLevel"] = Value{};
    k2.id = "game:skill_a598792e", k2.fields["amount"] = Value::number(0), k2.fields["amountPerLevel"] = Value::number(0.1);
    k2.traits.insert("grows"), k2.traits.insert("leveled");
    k3.id = "game:skill_8efcc472", k3.fields["amount"] = Value{}, k3.fields["amountPerLevel"] = Value{};
    b.registries["skills"] = {k1, k2, k3};
    registry::BaseModel::Entry den;
    den.id = "game:spawnpoints_wildbeast_wolf_den", den.fields["maxAlive"] = Value::integer(3), den.fields["timeout.min"] = Value::number(60);
    den.fields["respawn"] = Value::boolean(true);
    b.registries["spawns"] = {den};
    registry::BaseModel::Entry player;
    player.id = "game:1_player", player.fields["stepHeight.voxels"] = Value::number(0.9f), player.fields["stepHeight.props"] = Value::number(0.51f);
    player.fields["fallDamage.start"] = Value::number(8), player.fields["fallDamage.lethal"] = Value::number(16);
    player.fields["discoveryRange"] = Value::number(300);
    b.registries["movement"] = {player};
    return b;
}

bool g_vukah_by_num = false;  // the id table names the Vukah by its 32-bit id only (an element entry without a GUID, a skill node's way)

// registry_live_test's stage() with the gamedata registries' entries and ids
void stage_gd(const std::vector<PackFile>& files) {
    const registry::Schema& sc = registry_schema();
    std::vector<registry::ModInput> mods;
    for (const RegistrySection& s : registry_sections(files, sc)) {
        auto it = std::find_if(mods.begin(), mods.end(), [&](const registry::ModInput& m) { return m.id == s.mod; });
        if (it == mods.end()) mods.push_back({}), it = mods.end() - 1, it->id = s.mod;
        for (auto& b : s.batches) it->batches.push_back(b);
        for (auto& r : s.refused) it->refused.push_back(r);
    }
    RegistryLive in;
    in.schema = std::make_shared<const registry::Schema>(sc);
    in.on_world_thread = [](uint32_t) { return true; };
    in.regmap = g_regmap;
    in.base = gd_base();
    in.mods = mods;
    in.result = registry::compose(sc, in.base, {}, mods);
    in.ids = {{"items|game:material_t1_wood_logs", guid_text(G1)}, {"creatures|game:enemy_vukah_melee", guid_text(C1)},
              {"creatures|game:animal_wildlife_wolf", guid_text(C2)}, {"arsenals|game:enemy_vukah_melee", guid_text(A1)},
              {"perks|game:perk_max_adder_health_t7", guid_text(B1)}, {"perks|game:perk_mana_cost_mod_10", guid_text(B2)},
              {"perks|game:perk_armor_fog", guid_text(B3)}, {"impacts|game:projectile_player_staff_fireball_1", guid_text(D1)},
              {"impacts|game:explosion_player_spell_fireball_1", guid_text(D2)}, {"storage|game:prop_decoration_t1_storage_24_magic", guid_text(E1)},
              {"storage|game:prop_decoration_t1_storage_24", guid_text(E2)}, {"spawns|game:spawnpoints_wildbeast_wolf_den", guid_text(F1)},
              {"storage|game:lootchest_random_silver_nomultiplayerscaling", guid_text(E3)}, {"storage|game:lootcontainer_enemy_corpse_goat", guid_text(E4)},
              {"movement|game:1_player", guid_text(F2)}};
    in.nums = {{"items|game:material_t1_wood_logs", WOOD}, {"skills|game:skill_81d8b64f", SK_ATTR}, {"skills|game:skill_a598792e", SK_PASSIVE},
               {"skills|game:skill_8efcc472", SK_ROOT}};
    if (g_vukah_by_num) in.ids["creatures|game:enemy_vukah_melee"] = "", in.nums["creatures|game:enemy_vukah_melee"] = VUKAH;
    for (const char* f : {"creatures.level", "creatures.faction", "creatures.scale", "creatures.sight.range", "creatures.resist.cut", "arsenals.attacks",
                          "perks.value", "perks.armor.enabled", "perks.armor.shroud", "impacts.lifetime", "impacts.pushBack",
                          "storage.areaDeposit", "storage.craftingStock", "storage.loot.disabled", "storage.loot.slots.min", "storage.loot.slots.max", "storage.loot.slotsCap", "creatures.loot.slotsCap", "skills.amount", "skills.amountPerLevel", "spawns.maxAlive", "spawns.timeout.min",
                          "spawns.respawn", "movement.stepHeight.voxels", "movement.stepHeight.props", "movement.fallDamage.start",
                          "movement.fallDamage.lethal", "movement.discoveryRange"})
        in.decoded.insert(f);
    in.report = [](const registry::Result& r, bool) {
        g_last_report = r;
        ++g_reports;
    };
    registry_live_install(std::move(in));
}
std::vector<PackFile> pack(const std::string& edits) {
    g_files = {{"m/content/m.json", R"({"registry": {"alter": )" + edits + "}}"}};
    return files_of({{"m", "m/content/m.json"}});
}
void apply_gd(const std::string& edits) {
    const auto files = pack(edits);
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
}
std::string read(const std::string& reg, const std::string& id, const std::string& field) {
    std::string out;
    return registry_live_read(reg, id, field, &out) == KILN_OK ? out : "ERR";
}
std::string refusals() {
    std::string out;
    for (const registry::Refusal& r : g_last_report.refused) out += "\n  [" + r.registry + "|" + r.id + "|" + r.field + "] " + r.reason;
    return out;
}
bool no_game_names() {
    for (const registry::Refusal& r : g_last_report.refused)
        for (const char* game : {"Level", "dataStorage", "ScaleComponent", "Faction.faction", "impactValues", "selectionChance", "perkArmorSetup", "0x0a0c87e7"})
            if (r.reason.find(game) != std::string::npos) return false;
    return true;
}

// creatures: scalars and an enum on a template's components, write, read, relative over the value below, revert
void creature_fields_write_read_revert() {
    gd_world();
    apply_gd(R"([{"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "level", "op": 12},
                 {"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "faction", "op": "playerAlly"},
                 {"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "sight.range", "op": {"mul": 2}},
                 {"registry": "creatures", "select": "game:animal_wildlife_wolf", "field": "scale", "op": 3}])");
    check(at<uint32_t>(VUKAH_AT) == 12, "creatures.level written to the template's level");
    check(at<uint8_t>(VUKAH_AT + 4) == 11, "creatures.faction: the Kiln name as the game's enum value");
    check(at<float>(VUKAH_AT + 8) == 36.0f, "creatures.sight.range: a relative op over the value below");
    check(at<float>(WOLF_AT + 4) == 3.0f, "creatures.scale where the creature has one");
    check(read("creatures", "game:enemy_vukah_melee", "level") == "12" && read("creatures", "game:enemy_vukah_melee", "faction") == "\"playerAlly\"",
          "read back through the schema: " + read("creatures", "game:enemy_vukah_melee", "faction"));
    check(g_last_report.refused.empty(), "nothing refused");
    apply_registry_files(pack("[]"));  // the section goes: nothing of it stays
    check(at<uint32_t>(VUKAH_AT) == 7 && at<uint8_t>(VUKAH_AT + 4) == 3 && at<float>(VUKAH_AT + 8) == 18.0f && at<float>(WOLF_AT + 4) == 1.5f,
          "every creature field back to the game's value");
}

// a creature without the component a field lives in: an absolute value is refused for that entry alone, in Kiln words, the
// others apply; a relative op has no number to work on there, so composition refuses that edit whole (an edit is all or
// nothing: select the creatures that have one)
void creature_without_the_component() {
    gd_world();
    apply_gd(R"([{"registry": "creatures", "select": "game:*", "field": "scale", "op": 2}])");
    check(at<float>(WOLF_AT + 4) == 2.0f, "the wolf, which has a size, takes the edit" + refusals());
    check(reported("creatures[game:enemy_vukah_melee].scale: this creature has no value of this field (only some creatures have one)"),
          "the Vukah, which has none, is refused alone, named in Kiln words" + refusals());
    check(no_game_names(), "no game member in a refusal");
    apply_gd(R"([{"registry": "creatures", "select": "game:*", "field": "scale", "op": {"mul": 2}}])");
    check(at<float>(WOLF_AT + 4) == 1.5f && reported("scale has no number to change here"), "a relative op over a creature without one: the edit is refused" + refusals());
}

// another writer changed a creature's slot after Kiln's layer: kept, reported with the Kiln place
void creature_another_writer() {
    gd_world();
    const auto files = pack(R"([{"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "level", "op": 20}])");
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
    check(at<uint32_t>(VUKAH_AT) == 20, "applied");
    mem<uint32_t>(VUKAH_AT, 55);  // a ShroudForge run-time write in kiln mode
    apply_registry_files(files);
    check(at<uint32_t>(VUKAH_AT) == 55, "the other writer's value stays");
    check(reported("creatures[game:enemy_vukah_melee].level was written by another writer after Kiln's layer"), "the row names the Kiln place");
    check(no_game_names(), "no game member in a refusal");
}

// a Manual change on a creature: begin, submit, commit, read, revert (all or nothing)
void creature_manual_change() {
    gd_world();
    apply_gd("[]");
    uint64_t h = 0;
    RegistryLiveReply reply;
    check(registry_live_begin(77, "change", 4, &h) == KILN_OK && h, "begin");
    const std::string ir = R"({"ir":1,"mod":"change","stage":"alter","edits":[{"registry":"creatures","select":"game:enemy_vukah_melee","field":"resist.cut","op":0.25}]})";
    check(registry_live_submit(77, h, ir, &reply, nullptr) == KILN_OK, "submit");
    check(registry_live_commit(77, h, &reply) == KILN_OK && reply.outcome == RegistryLiveOutcome::Applied, "commit: " + reply.reason);
    check(at<float>(VUKAH_AT + 0xC) == 0.25f && read("creatures", "game:enemy_vukah_melee", "resist.cut") == "0.25", "written and read back");
    check(registry_live_revert(77, h, &reply) == KILN_OK && at<float>(VUKAH_AT + 0xC) == 1.5f, "revert restores the game's value");
    // Manual is all or nothing: a creature without the component refuses the whole change
    h = 0;
    registry_live_begin(77, "change", 4, &h);
    const std::string both = R"({"ir":1,"mod":"change","stage":"alter","edits":[{"registry":"creatures","select":"game:animal_wildlife_wolf","field":"level","op":9},
        {"registry":"creatures","select":"game:enemy_vukah_melee","field":"scale","op":2}]})";
    registry_live_submit(77, h, both, &reply, nullptr);
    registry_live_commit(77, h, &reply);
    check(reply.outcome == RegistryLiveOutcome::Refused && at<uint32_t>(WOLF_AT) == 3, "a refused entry refuses the Manual change whole: " + reply.reason);
}

// perks.value: the perk's one value (a whole-number or a fractional config), its tooltip row following
void perk_value_and_tooltip() {
    gd_world();
    apply_gd(R"([{"registry": "perks", "select": "game:perk_max_adder_health_t7", "field": "value", "op": 150},
                 {"registry": "perks", "select": "game:perk_mana_cost_mod_10", "field": "value", "op": {"mul": 2}}])");
    check(at<int32_t>(PERK_INT_AT) == 150 && at<int32_t>(PERK_INT_AT + 4) == 150, "a whole-number value and its tooltip row");
    check(std::fabs(at<float>(PERK_FLOAT_AT) + 0.2f) < 1e-6f && at<int32_t>(PERK_FLOAT_AT + 4) == 0, "a fractional value; the row follows its format");
    check(std::stod(read("perks", "game:perk_max_adder_health_t7", "value")) == 150, "read back: " + read("perks", "game:perk_max_adder_health_t7", "value"));
    apply_gd(R"([{"registry": "perks", "select": "game:perk_max_adder_health_t7", "field": "value", "op": 150.5},
                 {"registry": "perks", "select": "game:perk_armor_fog", "field": "value", "op": 2}])");
    check(at<int32_t>(PERK_INT_AT) == 140 && at<int32_t>(PERK_INT_AT + 4) == 140, "a fraction on a whole-number value: not written, never rounded");
    check(reported("not_exact: perks.value of game:perk_max_adder_health_t7 is a whole number on this build"), "refused with not_exact");
    check(reported("perks[game:perk_armor_fog].value: this perk has no value"), "a perk without a value is refused alone");
    check(no_game_names(), "no game member in a refusal");
    apply_registry_files(pack("[]"));
    check(at<int32_t>(PERK_INT_AT) == 140 && std::fabs(at<float>(PERK_FLOAT_AT) + 0.1f) < 1e-6f && at<int32_t>(PERK_FLOAT_AT + 4) == -10, "reverted with its rows");
}

void perk_armor() {
    gd_world();
    apply_gd(R"([{"registry": "perks", "select": "game:perk_armor_fog", "field": "armor.shroud", "op": {"mul": 2}},
                 {"registry": "perks", "select": "game:perk_armor_fog", "field": "armor.enabled", "op": false}])");
    check(std::fabs(at<float>(PERK_ARMOR_AT + 4) - 0.06f) < 1e-6f && at<uint8_t>(PERK_ARMOR_AT) == 0, "a perk's armour share and its switch");
    apply_registry_files(pack("[]"));
    check(at<uint8_t>(PERK_ARMOR_AT) == 1 && std::fabs(at<float>(PERK_ARMOR_AT + 4) - 0.03f) < 1e-6f, "reverted");
}

// the perk damage bonus is unproven (its read time is not traced): refused with the reason, nothing written
void perk_damage_unproven() {
    gd_world();
    // round 3 (G11): the eight kinds a hit adds are traced; healing (and the whole-number kinds) the game never reads from a perk
    apply_gd(R"([{"registry": "perks", "select": "game:perk_armor_fog", "field": "damage.healing", "op": 0.5}])");
    check(reported("Unproven: perks.damage.healing") && reported("never reads this one from a perk"), "refused, with its reason" + refusals());
}

// arsenals.attacks: an element's leaf by its index; the list keeps its attacks
void arsenal_attacks() {
    gd_world();
    apply_gd(R"([{"registry": "arsenals", "select": "game:enemy_vukah_melee", "field": "attacks[1].chance", "op": 0.25},
                 {"registry": "arsenals", "select": "game:enemy_vukah_melee", "field": "attacks[*].maxRange", "op": {"mul": 2}}])");
    check(at<float>(ARS_AT + 0x20) == 0.25f && at<float>(ARS_AT + 0x00) == 1.0f, "attacks[1].chance alone");
    check(at<float>(ARS_AT + 0x0C) == 5.0f && at<float>(ARS_AT + 0x2C) == 16.0f, "attacks[*].maxRange on every attack");
    const std::string list = read("arsenals", "game:enemy_vukah_melee", "attacks");
    check(list.find("\"chance\":0.25") != std::string::npos && list.find("\"maxRange\":16") != std::string::npos, "read back: " + list);
    check(read("arsenals", "game:enemy_vukah_melee", "attacks[1].chance") == "0.25", "an element's leaf read: " + read("arsenals", "game:enemy_vukah_melee", "attacks[1].chance"));
    apply_gd(R"([{"registry": "arsenals", "select": "game:enemy_vukah_melee", "field": "attacks",
                   "list": {"append": [{"chance": 1, "threat": 1, "minRange": 0, "maxRange": 1, "maxHeight": 0}]}}])");
    check(at<float>(ARS_AT + 0x20) == 0.5f && at<float>(ARS_AT + 0x2C) == 8.0f, "an attack appended: nothing written");
    check(reported("an arsenal keeps its attacks (only their values change)"), "refused: an arsenal keeps its attacks" + refusals());
    apply_registry_files(pack("[]"));
    check(at<float>(ARS_AT + 0x0C) == 2.5f, "reverted");
}

// a read-only field (creatures.kind, creatures.arsenal) takes no edit; an unknown creature is refused per entry
void creature_read_only_and_unknown() {
    gd_world();
    const auto files = pack(R"([{"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "kind", "op": "animal"},
                                {"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "arsenal", "op": "game:enemy_vukah_melee"},
                                {"registry": "creatures", "select": "game:no_such_creature", "field": "level", "op": 3}])");
    bool kind = false, arsenal = false;
    for (const RegistrySection& sec : registry_sections(files, registry_schema()))
        for (const registry::Refusal& r : sec.refused) {
            kind = kind || (r.field == "kind" && r.reason.find("read-only") != std::string::npos);
            arsenal = arsenal || (r.field == "arsenal" && r.reason.find("read-only") != std::string::npos);
        }
    check(kind && arsenal, "kind and arsenal are read-only");
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
    check(at<uint32_t>(VUKAH_AT) == 7, "nothing written");
    check(reported("no entry game:no_such_creature in creatures"), "an id that names no creature is refused" + refusals());
}
// registry-followups 1 for the gamedata registries: a code writer through kiln.gamedata's set on a creature's slot is named in
// Kiln words (the mod and creatures[<id>].<field>), never the template's or the member's name
void creature_code_writer_in_kiln_words() {
    gd_world();
    const auto files = pack(R"([{"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "level", "op": 12}])");
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
    set_owner_label(46, "mod creaturetweaks");
    const uint32_t v = 30;
    uint8_t b[4];
    std::memcpy(b, &v, 4);
    const GdValueSlot& s = g_gd_sections[KILN_GD_TEMPLATES].slots[{VUKAH, "Level.dataStorage[0]"}];
    // as gamedata_api.cpp t_set puts it on a template's value
    check(store_put(46, next_code_seq(), s.kind, VUKAH, s.field, -1, s.addr, 4, b, "mod creaturetweaks: templates Enemy_Vukah_Melee.Level.dataStorage[0]"),
          "kiln.gamedata's code layer");
    store_flush(nullptr);
    apply_registry_files(files);
    check(at<uint32_t>(VUKAH_AT) == 30, "code wins over the registry");
    const auto row = json_field({"creatures", "game:enemy_vukah_melee", "level"});
    registry::json code;
    for (const auto& w : row["writers"])
        if (w["kind"] == "code") code = w;
    check(!code.is_null() && code["who"] == "creaturetweaks: creatures[game:enemy_vukah_melee].level" && code["mod"] == "creaturetweaks",
          "the mod and the Kiln place: " + row["writers"].dump());
    check(row.dump().find("Enemy_Vukah_Melee") == std::string::npos && row.dump().find("dataStorage") == std::string::npos,
          "no game template or member name in the row: " + row.dump());
}
// an entry the id table names by its 32-bit id only (no GUID: an element entry such as a skill node) binds by that id
void entry_by_its_number() {
    gd_world();
    g_vukah_by_num = true;
    apply_gd(R"([{"registry": "creatures", "select": "game:enemy_vukah_melee", "field": "level", "op": 21}])");
    g_vukah_by_num = false;
    check(at<uint32_t>(VUKAH_AT) == 21 && g_last_report.refused.empty(), "bound by its 32-bit id" + refusals());
}
// review registry-r2a: in a world a creature without the field, and a perk without a value, read null, as the base reads them
// before a world (a runtime pass reads its cells live: a typed C# read of view.Creatures[...].Scale must not fail the author)
void absent_values_read_null() {
    gd_world();
    apply_gd("[]");
    check(read("creatures", "game:enemy_vukah_melee", "scale") == "null", "a creature without a size reads null: " + read("creatures", "game:enemy_vukah_melee", "scale"));
    check(read("perks", "game:perk_armor_fog", "value") == "null", "a perk without a value reads null: " + read("perks", "game:perk_armor_fog", "value"));
    check(read("creatures", "game:animal_wildlife_wolf", "scale") != "ERR" && std::stod(read("creatures", "game:animal_wildlife_wolf", "scale")) == 1.5,
          "a creature with a size reads it");
    check(read("creatures", "game:no_such_creature", "scale") == "ERR", "an id that names no creature is still no value");
}
// review registry-r2a: a read-only field (a creature's kind and arsenal: what pets and taming read) reads its value in a world
// too; no back-end binds it, so the live read takes the base, as it does before a world
void read_only_fields_read_in_a_world() {
    gd_world();
    apply_gd("[]");
    check(read("creatures", "game:enemy_vukah_melee", "kind") == "\"enemy\"", "kind in a world: " + read("creatures", "game:enemy_vukah_melee", "kind"));
    check(read("creatures", "game:enemy_vukah_melee", "arsenal") == "\"game:enemy_vukah_melee\"",
          "arsenal in a world: " + read("creatures", "game:enemy_vukah_melee", "arsenal"));
    check(read("creatures", "game:no_such_creature", "kind") == "ERR", "an id that names no creature has no kind");
}
// dev.32 R3c: storage.areaDeposit, the crafting stock's own switch in the template (kiln.gamedata's templates section):
// write, read, revert; an ordinary chest (no crafting stock) is refused alone in Kiln words and reads null; another writer
void storage_area_deposit() {
    gd_world();
    apply_gd(R"([{"registry": "storage", "select": "game:prop_decoration_t1_storage_24_magic", "field": "areaDeposit", "op": false}])");
    check(at<uint8_t>(MAGIC_AT) == 0 && g_last_report.refused.empty(), "the Magic chest takes no area deposits now" + refusals());
    check(read("storage", "game:prop_decoration_t1_storage_24_magic", "areaDeposit") == "false", "read back: " + read("storage", "game:prop_decoration_t1_storage_24_magic", "areaDeposit"));
    apply_registry_files(pack("[]"));
    check(at<uint8_t>(MAGIC_AT) == 1, "the section goes: the game's value again");
    apply_gd(R"([{"registry": "storage", "select": {"id": "game:*", "has": ["container"]}, "field": "areaDeposit", "op": true}])");
    check(at<uint8_t>(MAGIC_AT) == 1 && reported("storage[game:prop_decoration_t1_storage_24].areaDeposit: this container has no value of this field (only some containers have one)"),
          "an ordinary chest has no area deposit switch: refused alone, in Kiln words" + refusals());
    check(no_game_names() && !reported("InventoryCraftingStock") && !reported("canReceiveAreaDeposit"), "no game member in a refusal" + refusals());
    check(read("storage", "game:prop_decoration_t1_storage_24", "areaDeposit") == "null", "an ordinary chest reads null: " + read("storage", "game:prop_decoration_t1_storage_24", "areaDeposit"));
    gd_world();
    const auto files = pack(R"([{"registry": "storage", "select": "game:prop_decoration_t1_storage_24_magic", "field": "areaDeposit", "op": false}])");
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
    check(at<uint8_t>(MAGIC_AT) == 0, "applied");
    mem<uint8_t>(MAGIC_AT, 1);  // another writer after Kiln's layer (a mod's own template write)
    apply_registry_files(files);
    check(at<uint8_t>(MAGIC_AT) == 1 && reported("storage[game:prop_decoration_t1_storage_24_magic].areaDeposit was written by another writer after Kiln's layer"),
          "the other writer's value stays, the row names the Kiln place" + refusals());
}

// loot-registry (storage 0.1.2): a loot chest's or loot container's random loot, the templates' RandomLootSlotCount and
// RandomLoot (kiln.gamedata's templates section, the same components the creatures' loot.* writes): write, read, revert, a
// relative op with a ceiling; the chest fixture, which holds neither component, is refused alone in Kiln words (an absolute
// value) or makes the edit refused whole (a relative one: select the loot containers) and reads null; another writer
void storage_loot() {
    gd_world();
    const std::string silver = "game:lootchest_random_silver_nomultiplayerscaling", corpse = "game:lootcontainer_enemy_corpse_goat";
    apply_gd(R"([{"registry": "storage", "select": "game:lootchest_random_silver_nomultiplayerscaling", "field": "loot.slots.min", "op": 2},
                 {"registry": "storage", "select": "game:lootchest_random_silver_nomultiplayerscaling", "field": "loot.slots.max", "op": 2}])");
    check(at<uint8_t>(SILVER_AT) == 2 && at<uint8_t>(SILVER_AT + 1) == 2 && g_last_report.refused.empty(),
          "the silver chest rolls exactly two random items now" + refusals());
    check(at<uint8_t>(CORPSE_AT) == 1 && at<uint8_t>(CORPSE_AT + 1) == 4, "the corpse's numbers as they were");
    check(read("storage", silver, "loot.slots.min") == "2" && read("storage", silver, "loot.slots.max") == "2",
          "read back through the schema: " + read("storage", silver, "loot.slots.min"));
    apply_registry_files(pack("[]"));  // the section goes: nothing of it stays
    check(at<uint8_t>(SILVER_AT) == 1 && at<uint8_t>(SILVER_AT + 1) == 1, "every loot field back to the game's value");
    check(read("storage", silver, "loot.slots.min") == "1", "and read back as such");

    // loot.disabled is held (docs/re/content.md 8.4a: the fill never reads the flag; lab 12-07 on 6 openings): refused with the reason
    // in Kiln words, nothing written
    apply_gd(R"([{"registry": "storage", "select": "game:lootcontainer_enemy_corpse_goat", "field": "loot.disabled", "op": true}])");
    check(at<uint8_t>(CORPSE_AT + 4) == 0 && reported("storage[game:lootcontainer_enemy_corpse_goat].loot.disabled: Unproven") && reported("does not read this flag") &&
              reported("this edit was not applied"),
          "loot.disabled is refused as unproven with the reason, nothing written" + refusals());

    // doubling with a ceiling, over every loot container that rolls (the selector keeps the chest fixture out)
    apply_gd(R"([{"registry": "storage", "select": {"id": "game:loot*", "has": ["container"]}, "field": "loot.slots.min", "op": {"mul": 2, "max": 8}},
                 {"registry": "storage", "select": {"id": "game:loot*", "has": ["container"]}, "field": "loot.slots.max", "op": {"mul": 3, "max": 8}}])");
    check(at<uint8_t>(SILVER_AT) == 2 && at<uint8_t>(SILVER_AT + 1) == 3 && at<uint8_t>(CORPSE_AT) == 2 && at<uint8_t>(CORPSE_AT + 1) == 8,
          "a relative change over the value below, stopped at the ceiling (4 x 3 = 12 gives 8)" + refusals());

    // the chest fixture has no random loot: an absolute value is refused for it alone, a relative op has no number there
    apply_gd(R"([{"registry": "storage", "select": {"id": "game:*", "has": ["container"]}, "field": "loot.slots.min", "op": 3}])");
    check(at<uint8_t>(SILVER_AT) == 3 && at<uint8_t>(CORPSE_AT) == 3 &&
              reported("storage[game:prop_decoration_t1_storage_24].loot.slots.min: this container has no value of this field (only some containers have one)"),
          "the loot containers take the value, the chest fixture is refused alone, in Kiln words" + refusals());
    check(no_game_names() && !reported("RandomLootSlotCount") && !reported("slotsMin") && !reported("disableRandomLoot"), "no game member in a refusal" + refusals());
    check(read("storage", "game:prop_decoration_t1_storage_24", "loot.slots.min") == "null" && read("storage", "game:prop_decoration_t1_storage_24", "loot.disabled") == "ERR",  // a held row is not read
          "the chest fixture reads null: " + read("storage", "game:prop_decoration_t1_storage_24", "loot.slots.min"));
    apply_gd(R"([{"registry": "storage", "select": {"id": "game:*", "has": ["container"]}, "field": "loot.slots.max", "op": {"mul": 2}}])");
    check(at<uint8_t>(SILVER_AT + 1) == 1 && at<uint8_t>(CORPSE_AT + 1) == 4 && reported("loot.slots.max has no number to change here"),
          "a relative op over a selection with the chest fixture: refused whole, nothing written" + refusals());

    // lane B: loot.slotsCap is the container's slot count, read-only: it reads what the template holds (8 here, the chest fixture's own
    // 24), a creature without an inventory reads null, and an edit of it is refused in Kiln words
    check(read("storage", silver, "loot.slotsCap") == "8" && read("storage", corpse, "loot.slotsCap") == "8",
          "the loot containers' slot count: " + read("storage", silver, "loot.slotsCap"));
    check(read("storage", "game:prop_decoration_t1_storage_24", "loot.slotsCap") == "24" && read("creatures", "game:enemy_vukah_melee", "loot.slotsCap") == "null",
          "the chest fixture's own count (it has no random loot to cap) and none on a creature without an inventory: " +
              read("creatures", "game:enemy_vukah_melee", "loot.slotsCap"));
    {
        const auto cap_files = pack(R"([{"registry": "storage", "select": "game:lootchest_random_silver_nomultiplayerscaling", "field": "loot.slotsCap", "op": 16}])");
        bool refused_read_only = false, game_word = false;
        for (const RegistrySection& sec : registry_sections(cap_files, registry_schema()))
            for (const registry::Refusal& r : sec.refused) {
                refused_read_only = refused_read_only || (r.field == "loot.slotsCap" && r.reason.find("read-only") != std::string::npos);
                game_word = game_word || r.reason.find("availableSlotCount") != std::string::npos || r.reason.find("InventorySetup") != std::string::npos;
            }
        stage_gd(cap_files);
        registry_live_world_begin();
        apply_registry_files(cap_files);
        check(refused_read_only && !game_word && at<uint8_t>(SILVER_AT + 8) == 8, "an edit of the slot count is refused as read-only, in Kiln words, nothing written");
    }

    gd_world();
    const auto files = pack(R"([{"registry": "storage", "select": "game:lootchest_random_silver_nomultiplayerscaling", "field": "loot.slots.min", "op": 2}])");
    stage_gd(files);
    registry_live_world_begin();
    apply_registry_files(files);
    check(at<uint8_t>(SILVER_AT) == 2, "applied");
    mem<uint8_t>(SILVER_AT, 5);  // another writer after Kiln's layer (a mod's own template write)
    apply_registry_files(files);
    check(at<uint8_t>(SILVER_AT) == 5 && reported("storage[game:lootchest_random_silver_nomultiplayerscaling].loot.slots.min was written by another writer after Kiln's layer"),
          "the other writer's value stays, the row names the Kiln place" + refusals());
}

// 0.2.0-dev.32.3 (cstock-live step 2): storage.craftingStock is now; a value set after the start reaches the game through kiln-items'
// live crafting-stock overlay (kiln.internal.basestock; a made-up table here). Its store slot is a Kiln cell per template, handed to
// the overlay after each flush (-1 when the layers went, clear() at a world's end); the boot back-end still writes the start's
// values (registry_stage_test, boot_writers_test). A container the overlay makes crafting stock reads areaDeposit false and its
// areaDeposit edit is refused alone, in Kiln words; with only removals possible (the area deposit's guard cannot go in) an entry
// made crafting stock is refused alone and one taken out applies; with the overlay off every such entry is refused; a template
// without an inventory is refused; a value equal to the world's own needs no overlay and is never refused.
struct FakeBaseStock {
    std::map<std::string, int32_t> set;  // template GUID text -> the effective value kiln-items holds
    int clears = 0;
    uint32_t status = KILN_BASESTOCK_READY;
    std::string why = "values apply";
} g_bs;
KilnResult KILN_CALL bs_set(const uint8_t* guid, int32_t value) {
    if (!kitems::basestock::set_accepts(g_bs.status, value)) return KILN_ERR_UNAVAILABLE;
    if (value < 0) g_bs.set.erase(guid_text(guid));
    else g_bs.set[guid_text(guid)] = value;
    return KILN_OK;
}
void KILN_CALL bs_clear() {
    g_bs.set.clear();
    ++g_bs.clears;
}
uint32_t KILN_CALL bs_status(char* why, uint32_t cap) {
    if (why && cap) std::snprintf(why, cap, "%s", g_bs.why.c_str());
    return g_bs.status;
}
const KilnBaseStockInternalApi kFakeBaseStock = {{sizeof(KilnBaseStockInternalApi), KILN_BASESTOCK_INTERNAL_VERSION}, &bs_set, &bs_clear, &bs_status};
size_t g_bs_cells = 0;
int32_t* arena_base_stock_cell() { return reinterpret_cast<int32_t*>(g_arena + 0x7E000 + 4 * g_bs_cells++); }
void storage_crafting_stock_live() {
    g_base_stock.clear();
    g_bs = {};
    g_bs_cells = 0;
    g_base_stock_api = [] { return &kFakeBaseStock; };
    g_base_stock_cell = &arena_base_stock_cell;
    const std::string chest = guid_text(E2), magic = guid_text(E1);
    const std::string cs_edits = R"([{"registry": "storage", "select": "game:prop_decoration_t1_storage_24", "field": "craftingStock", "op": true},
                                     {"registry": "storage", "select": "game:prop_decoration_t1_storage_24_magic", "field": "craftingStock", "op": false}])";
    // an edit after the start binds and reaches the overlay: the ordinary chest made crafting stock, the Magic chest taken out
    gd_world();
    apply_gd(cs_edits);
    check(g_bs.set.size() == 2 && g_bs.set[chest] == 1 && g_bs.set[magic] == 0 && g_last_report.refused.empty(),
          "the overlay holds the chest's true and the Magic chest's false" + refusals());
    check(read("storage", "game:prop_decoration_t1_storage_24", "craftingStock") == "true" &&
              read("storage", "game:prop_decoration_t1_storage_24_magic", "craftingStock") == "false",
          "read back in the world: " + read("storage", "game:prop_decoration_t1_storage_24", "craftingStock") + " " +
              read("storage", "game:prop_decoration_t1_storage_24_magic", "craftingStock"));
    check(at<uint8_t>(MAGIC_AT) == 1 && at<uint8_t>(CHEST_AT) == 0, "no template byte written (the overlay edits the bases' lists)");
    // a container the overlay makes crafting stock has no area deposit switch: it reads false, its edit is refused alone
    check(read("storage", "game:prop_decoration_t1_storage_24", "areaDeposit") == "false",
          "the overlay's chest reads areaDeposit false: " + read("storage", "game:prop_decoration_t1_storage_24", "areaDeposit"));
    apply_registry_files(pack(cs_edits.substr(0, cs_edits.size() - 1) +
                              R"(, {"registry": "storage", "select": "game:prop_decoration_t1_storage_24", "field": "areaDeposit", "op": true}])"));
    check(reported("storage[game:prop_decoration_t1_storage_24].areaDeposit: a container made crafting stock after the start takes no area deposits") &&
              g_bs.set[chest] == 1,
          "its areaDeposit edit is refused alone, the crafting stock stays" + refusals());
    check(no_game_names() && !reported("InventoryCraftingStock") && !reported("canReceiveAreaDeposit"), "no game member in a refusal" + refusals());
    // the section goes: -1 for both (the game's own lists again)
    apply_registry_files(pack("[]"));
    check(g_bs.set.empty(), "the section gone: the overlay holds nothing");
    check(read("storage", "game:prop_decoration_t1_storage_24", "craftingStock") == "false", "the game's value again");
    // removals only (the area deposit's guard cannot go in): the chest made crafting stock is refused alone, the Magic chest's
    // removal applies
    g_bs.status = KILN_BASESTOCK_REMOVALS_ONLY;
    g_bs.why = "the area deposit's guard cannot go in (BaseStockForPlayer is patched by another module)";
    registry_live_world_stop();  // each case in a world of its own
    gd_world();
    apply_gd(cs_edits);
    check(!g_bs.set.count(chest) && g_bs.set.count(magic) && g_bs.set[magic] == 0 &&
              reported("storage[game:prop_decoration_t1_storage_24].craftingStock: a container made crafting stock after the start cannot be listed here"),
          "removals only: the add is refused alone, the removal applies" + refusals());
    // the overlay off: every entry that needs it is refused, a value equal to the world's own is not
    g_bs.status = KILN_BASESTOCK_STOOD_DOWN;
    g_bs.why = "RebuildBaseStock is patched by another module";
    registry_live_world_stop();
    gd_world();
    apply_gd(R"([{"registry": "storage", "select": "game:prop_decoration_t1_storage_24", "field": "craftingStock", "op": true},
                 {"registry": "storage", "select": "game:prop_decoration_t1_storage_24_magic", "field": "craftingStock", "op": true}])");
    check(g_bs.set.empty() && reported("storage[game:prop_decoration_t1_storage_24].craftingStock: crafting stock cannot change after the start here") &&
              !reported("storage[game:prop_decoration_t1_storage_24_magic].craftingStock"),
          "the overlay off: the chest refused alone, the Magic chest's true (its own value) not" + refusals());
    // a template without an inventory cannot be made crafting stock
    g_bs.status = KILN_BASESTOCK_READY;
    g_chest_no_inventory = true;
    registry_live_world_stop();
    gd_world();
    apply_gd(R"([{"registry": "storage", "select": "game:prop_decoration_t1_storage_24", "field": "craftingStock", "op": true}])");
    check(!g_bs.set.count(chest) && reported("only a container (an entry with an inventory) can be crafting stock"), "no inventory: refused" + refusals());
    g_chest_no_inventory = false;
    // a world's end: the overlay forgets the registry's values
    registry_live_world_stop();
    gd_world();
    apply_gd(cs_edits);
    check(g_bs.set.size() == 2, "applied again");
    const int clears = g_bs.clears;
    registry_live_world_stop();
    check(g_bs.set.empty() && g_bs.clears == clears + 1, "a world's end clears the overlay");
    // Registry.Reauthor installs a prepared turn through its own flush path, not apply_changes.
    gd_world();
    stage_gd({});
    registry_live_world_begin();
    apply_registry_files({});
    auto prepared_turn = [&](const std::string& edits, uint64_t previous) {
        const std::string ir = registry::json{{"ir", 1}, {"mod", "change"}, {"stage", "alter"},
                                               {"edits", registry::json::parse(edits)}}.dump();
        uint64_t ticket = 0;
        uint32_t stale = 0;
        std::vector<std::pair<KilnOwner, uint64_t>> replaced;
        if (previous) replaced.emplace_back(77, previous);
        std::vector<RegistryLiveCall> calls;
        if (edits != "[]") calls.push_back({77, "change", KILN_REGISTRY_LIVE_WORLD_LOAD, ir});
        check(registry_live_prepare(calls, replaced, registry_live_epoch(), &ticket, &stale) == KILN_OK && !stale,
              "prepare the crafting stock turn");
        std::vector<RegistryLiveReply> replies;
        std::vector<uint64_t> handles;
        const KilnResult rc = registry_live_install_turn(ticket, 0, &replies, &handles, &stale);
        const auto expected = calls.empty() ? RegistryLiveOutcome::Reverted : RegistryLiveOutcome::Applied;
        check(rc == KILN_OK && !stale && !replies.empty() && replies[0].outcome == expected,
              "land the crafting stock turn: rc=" + std::to_string(rc) + ", stale=" + std::to_string(stale) +
                  (replies.empty() ? ", no reply" : ", outcome=" + std::to_string(static_cast<uint32_t>(replies[0].outcome)) +
                                                       ", reason=" + replies[0].reason));
        return handles.empty() ? 0 : handles[0];
    };
    const uint64_t turn = prepared_turn(cs_edits, 0);
    check(g_bs.set.size() == 2 && g_bs.set[chest] == 1 && g_bs.set[magic] == 0,
          "a prepared crafting stock turn reaches kiln-items after its flush");
    prepared_turn("[]", turn);
    check(g_bs.set.empty(), "a prepared replacement that drops crafting stock clears kiln-items");
    registry_live_world_stop();
    // An allocation refused during binding must remain a per-entry refusal, never a null write in the hand-over.
    g_base_stock.clear();
    g_base_stock_cell = []() -> int32_t* { return nullptr; };
    gd_world();
    apply_gd(cs_edits);
    check(g_bs.set.empty() && reported("Kiln has no memory left for the value"), "a missing cell is refused without a hand-over");
    registry_live_world_stop();
    g_base_stock_api = &base_stock_service;
    g_base_stock_cell = &heap_tool_wear_cell;
    g_base_stock.clear();
}
// dev.32 R3c: skills.amount (the node's amount config: whole numbers on a Sint32 one, a fraction refused not_exact, never rounded)
// and skills.amountPerLevel (a scaled config's growth); a node without the config, or whose config does not grow, is refused
// alone in Kiln words and reads null; a relative op over the value below; the section going takes every write back
void skill_amounts() {
    gd_world();
    apply_gd(R"([{"registry": "skills", "select": "game:skill_81d8b64f", "field": "amount", "op": 2},
                 {"registry": "skills", "select": "game:skill_a598792e", "field": "amountPerLevel", "op": {"mul": 2}}])");
    check(at<int32_t>(SK_ATTR_AT) == 2 && std::fabs(at<float>(SK_PASSIVE_AT + 4) - 0.2f) < 1e-6f && g_last_report.refused.empty(),
          "an attribute node gives 2, the passive grows 0.2 a level" + refusals());
    check(read("skills", "game:skill_81d8b64f", "amount") != "ERR" && std::stod(read("skills", "game:skill_81d8b64f", "amount")) == 2.0 &&
              read("skills", "game:skill_a598792e", "amountPerLevel") != "ERR" && std::fabs(std::stod(read("skills", "game:skill_a598792e", "amountPerLevel")) - 0.2) < 1e-6,
          "read back: " + read("skills", "game:skill_81d8b64f", "amount") + " " + read("skills", "game:skill_a598792e", "amountPerLevel"));
    apply_registry_files(pack("[]"));
    check(at<int32_t>(SK_ATTR_AT) == 1 && std::fabs(at<float>(SK_PASSIVE_AT + 4) - 0.1f) < 1e-6f, "the section goes: the game's values again");
    gd_world();
    apply_gd(R"([{"registry": "skills", "select": "game:skill_81d8b64f", "field": "amount", "op": 1.5}])");
    check(at<int32_t>(SK_ATTR_AT) == 1 && reported("not_exact: skills.amount of game:skill_81d8b64f is a whole number on this build; 1.5 was not written"),
          "a fraction on a whole-number amount is refused, never rounded" + refusals());
    gd_world();
    apply_gd(R"([{"registry": "skills", "select": "game:skill_*", "field": "amountPerLevel", "op": 0.5}])");
    check(std::fabs(at<float>(SK_PASSIVE_AT + 4) - 0.5f) < 1e-6f, "the passive with levels takes it" + refusals());
    check(reported("skills[game:skill_81d8b64f].amountPerLevel: this skill node has no value of this field (only some skills have one)") &&
              reported("skills[game:skill_8efcc472].amountPerLevel: this skill node has no value of this field (only some skills have one)"),
          "a node whose amount does not grow, and a root without one, are refused alone" + refusals());
    // (no_game_names() looks for "Level", which the Kiln field amountPerLevel itself holds: the skill config's own game words here)
    check(!reported("scaleFactor") && !reported("configValues") && !reported("0x0a0c87e7"), "no game member in a refusal" + refusals());
    gd_world();
    apply_gd(R"([{"registry": "skills", "select": "game:skill_8efcc472", "field": "amount", "op": 3}])");
    check(reported("skills[game:skill_8efcc472].amount: this skill node has no value of this field"), "a root has no amount" + refusals());
    gd_world();
    apply_gd("[]");
    check(read("skills", "game:skill_8efcc472", "amount") == "null" && read("skills", "game:skill_81d8b64f", "amountPerLevel") == "null",
          "a root's amount and an attribute node's growth read null: " + read("skills", "game:skill_8efcc472", "amount") + " " +
              read("skills", "game:skill_81d8b64f", "amountPerLevel"));
}
// review of R3c (the uint32 kind's lab, server f0d824be): a negative amount on the ScaledUint32 node was refused, but as "-1 does
// not fit  (32-bit: 0..4294967295)": kiln.gamedata's slot carries no member path, so the live back-end left the encoder's text
// without its Kiln words (and with a hole where the member was). The refusal says the value does not fit the game's storage of
// the field, as every other live refusal does (P45); nothing is written.
void unsigned_amount_refuses_a_negative_in_kiln_words() {
    gd_world();
    GdValueSlot& s = g_gd_sections[KILN_GD_SKILLS].slots[{SK_ATTR, kAmount}];
    s.f.path.clear(), s.f.is_signed = false;  // as gd_value_slot gives it: no member path; the ScaledUint32 value keeps no sign
    apply_gd(R"([{"registry": "skills", "select": "game:skill_81d8b64f", "field": "amount", "op": -1}])");
    check(at<int32_t>(SK_ATTR_AT) == 1, "nothing written: " + std::to_string(at<int32_t>(SK_ATTR_AT)));
    check(reported("-1 does not fit the game's storage of this field (32-bit: 0..4294967295)"),
          "refused for the game's storage, in Kiln words" + refusals());
    check(!reported("fit  ("), "no hole where a member name was" + refusals());
}
}  // namespace

// dev.32 round 2: impacts over the templates that run an impact program: a lifetime (a time on a dynamic component) and a push-back
// (an enum config of the impact's configurations, by its id): write, read back, revert; an impact without the config refuses that
// entry alone (an absolute value) and reads null; nothing of the game's names in a refusal
void impact_fields_write_read_revert() {
    gd_world();
    apply_gd(R"([{"registry": "impacts", "select": "game:projectile_player_staff_fireball_1", "field": "lifetime", "op": {"mul": 1.5}},
                 {"registry": "impacts", "select": "game:*", "field": "pushBack", "op": "veryBig"},
                 {"registry": "impacts", "select": {"id": "game:*", "has": ["area"]}, "field": "lifetime", "op": 2}])");
    check(at<int64_t>(BOLT_AT) == 7'500'000'000ll, "the bolt lives 7.5 s (the game's nanoseconds)" + refusals());
    check(at<int64_t>(BLAST_AT) == 2'000'000'000ll, "areas selected by their trait: the blast lives 2 s");
    check(at<uint8_t>(BOLT_AT + 8) == 4, "pushBack veryBig is the game's VeryBig (4) in the bolt's config");
    check(read("impacts", "game:projectile_player_staff_fireball_1", "pushBack") == "\"veryBig\"" &&
              read("impacts", "game:projectile_player_staff_fireball_1", "lifetime") == "7.5",
          "read back: " + read("impacts", "game:projectile_player_staff_fireball_1", "pushBack"));
    bool blast_refused = false;
    for (const registry::Refusal& r : g_last_report.refused)
        blast_refused |= r.id == "game:explosion_player_spell_fireball_1" && r.field == "pushBack" && r.reason.find("this impact has no value of this field") != std::string::npos;
    check(blast_refused && no_game_names(), "the blast, without a push-back config, is refused alone, in Kiln words:" + refusals());
    check(read("impacts", "game:explosion_player_spell_fireball_1", "pushBack") == "null", "and reads null");
    apply_registry_files(pack("[]"));
    check(at<int64_t>(BOLT_AT) == 5'000'000'000ll && at<int64_t>(BLAST_AT) == 1'000'000'000ll && at<uint8_t>(BOLT_AT + 8) == 1, "the section goes: every value back");
}

// round 3 (the Gate, G11): a natural spawner's values over the templates that hold a RandomSpawner, through the templates section:
// how many may live at once (a whole number in one byte), its shortest wait (a time) and respawn: write, read back, a relative op
// over the value below, revert when the section goes; nothing of the game's names in a refusal
void spawner_fields_write_read_revert() {
    gd_world();
    apply_gd(R"([{"registry": "spawns", "select": "game:spawnpoints_*", "field": "maxAlive", "op": 0},
                 {"registry": "spawns", "select": "game:spawnpoints_wildbeast_wolf_den", "field": "timeout.min", "op": {"mul": 2}},
                 {"registry": "spawns", "select": "game:spawnpoints_wildbeast_wolf_den", "field": "respawn", "op": false}])");
    check(at<uint8_t>(DEN_AT) == 0, "the den keeps no wolf alive: " + std::to_string(at<uint8_t>(DEN_AT)) + refusals());
    check(at<int64_t>(DEN_AT + 8) == 120'000'000'000ll, "its shortest wait doubles to 120 s (the game's nanoseconds)");
    check(at<uint8_t>(DEN_AT + 16) == 0, "and it does not respawn");
    check(read("spawns", "game:spawnpoints_wildbeast_wolf_den", "maxAlive") == "0" && read("spawns", "game:spawnpoints_wildbeast_wolf_den", "timeout.min") == "120.0",
          "read back: " + read("spawns", "game:spawnpoints_wildbeast_wolf_den", "maxAlive") + " " + read("spawns", "game:spawnpoints_wildbeast_wolf_den", "timeout.min"));
    check(no_game_names(), "no game name in a refusal" + refusals());
    apply_registry_files(pack("[]"));
    check(at<uint8_t>(DEN_AT) == 3 && at<int64_t>(DEN_AT + 8) == 60'000'000'000ll && at<uint8_t>(DEN_AT + 16) == 1, "the section goes: every value back");
}

// 0.2.0-dev.32.1: the movement registry's live fields over the player template, through the templates section: the step heights,
// the fall damage distances and the discovery range: write, read back, a relative op over the value below, revert when the section
// goes; the refusals in Kiln words
void movement_fields_write_read_revert() {
    gd_world();
    apply_gd(R"([{"registry": "movement", "select": "game:1_player", "field": "stepHeight.voxels", "op": 1.5},
                 {"registry": "movement", "select": "game:1_player", "field": "stepHeight.props", "op": {"add": 0.49}},
                 {"registry": "movement", "select": "game:1_player", "field": "fallDamage.start", "op": {"mul": 2}},
                 {"registry": "movement", "select": "game:1_player", "field": "fallDamage.lethal", "op": 40},
                 {"registry": "movement", "select": "game:1_player", "field": "discoveryRange", "op": 600}])");
    check(at<float>(PLAYER_AT) == 1.5f, "the player steps up 1.5 m: " + std::to_string(at<float>(PLAYER_AT)) + refusals());
    check(std::fabs(at<float>(PLAYER_AT + 4) - 1.0f) < 1e-6f, "props: 0.51 + 0.49 = 1: " + std::to_string(at<float>(PLAYER_AT + 4)));
    check(at<float>(PLAYER_AT + 8) == 16.0f && at<float>(PLAYER_AT + 12) == 40.0f, "falls hurt from 16 m (8 x 2) and kill from 40 m");
    check(at<float>(PLAYER_AT + 16) == 600.0f, "the map reveals a 600 m circle");
    check(read("movement", "game:1_player", "stepHeight.voxels") == "1.5" && read("movement", "game:1_player", "fallDamage.start") == "16.0",
          "read back: " + read("movement", "game:1_player", "stepHeight.voxels") + " " + read("movement", "game:1_player", "fallDamage.start"));
    check(no_game_names(), "no game name in a refusal" + refusals());
    apply_registry_files(pack("[]"));
    check(at<float>(PLAYER_AT) == 0.9f && at<float>(PLAYER_AT + 4) == 0.51f && at<float>(PLAYER_AT + 8) == 8.0f && at<float>(PLAYER_AT + 12) == 16.0f &&
              at<float>(PLAYER_AT + 16) == 300.0f,
          "the section goes: every value back");
}

int main() {
    std::vector<std::string> errs;
    g_registry_stack_guard = &fake_guard;
    g_regmap = std::make_shared<registry::map::RegMap>();
    if (!registry::map::load_dir(KILN_REGMAP_DIR, "server", "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2", g_regmap.get(), &errs) || !g_regmap->has_build) {
        std::printf("FAIL cannot load the regmap at %s\n", KILN_REGMAP_DIR);
        return 1;
    }
    const std::pair<const char*, void (*)()> tests[] = {
        {"creature_fields_write_read_revert", creature_fields_write_read_revert},
        {"creature_without_the_component", creature_without_the_component},
        {"creature_another_writer", creature_another_writer},
        {"creature_manual_change", creature_manual_change},
        {"perk_value_and_tooltip", perk_value_and_tooltip},
        {"perk_armor", perk_armor},
        {"perk_damage_unproven", perk_damage_unproven},
        {"arsenal_attacks", arsenal_attacks},
        {"creature_read_only_and_unknown", creature_read_only_and_unknown},
        {"creature_code_writer_in_kiln_words", creature_code_writer_in_kiln_words},
        {"entry_by_its_number", entry_by_its_number},
        {"absent_values_read_null", absent_values_read_null},
        {"read_only_fields_read_in_a_world", read_only_fields_read_in_a_world},
        {"impact_fields_write_read_revert", impact_fields_write_read_revert},
        {"storage_area_deposit", storage_area_deposit},
        {"storage_loot", storage_loot},
        {"storage_crafting_stock_live", storage_crafting_stock_live},
        {"spawner_fields_write_read_revert", spawner_fields_write_read_revert},
        {"movement_fields_write_read_revert", movement_fields_write_read_revert},
        {"skill_amounts", skill_amounts}, {"unsigned_amount_refuses_a_negative_in_kiln_words", unsigned_amount_refuses_a_negative_in_kiln_words},
    };
    int failed = 0;
    for (auto& [name, fn] : tests) {
        try {
            fn();
            std::printf("ok   %s\n", name);
        } catch (const std::exception& e) {
            ++failed;
            std::printf("FAIL %s: %s\n", name, e.what());
        }
    }
    std::printf("registry-gd-live-test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
