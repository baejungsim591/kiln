// SPDX-License-Identifier: MIT
// kiln#130: an item tag reference (ItemInfo.tags[i].tag, an ItemTagReference) through gd::parse_leaf, the leaf encoder of
// every itemdata rule and data-pack item path. The game data cooks no keen::ItemTag resource: the tags it knows are the
// item registry's list (ItemRegistryResource.itemTags {tagGuid, labelId}). So a tag the list holds is accepted, any other
// GUID (a root item's identity among them) is refused by name, and the list is read through the reflection only.
// Voxel models (equipment.voxelObject, equipment.terrainVoxelObject): both editor types are cooked as one
// keen::VoxelModelResource {size, data, isTerrain} under the item's GUID, and the game data never mixes them (144 items
// name 67 shape models, isTerrain clear; 11 name 11 terrain models, isTerrain set). So each field takes only its own
// kind, read through the reflection. Drop tables (kiln#198: DefaultInventory.defaultInventory on a template clone): a GUID or a
// drops registry id, checked against what kiln.assets has (tables load on demand, so not against what is loaded); a game
// template keeps its table (drop_table_refusal). Hand-made types and bytes on the host; no game.
#include "../gamedata_walk.cpp"

#include <cstdarg>
#include <cstdio>
#include <stdexcept>

namespace kc {
const KilnApi* g_api = nullptr;
void logf(int, const char*, ...) {}
bool rd(uintptr_t address, void* out, size_t n) {
    if (!address) return false;
    std::memcpy(out, reinterpret_cast<const void*>(address), n);
    return true;
}
std::string read_blob_string(uintptr_t) { return {}; }
std::string data_dir() { return {}; }
bool path_exists(const std::string&) { return false; }
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
bool guid_parse(const std::string& s, uint8_t out[16]) {
    unsigned a, b, c, d[8];
    if (s.size() != 36 || std::sscanf(s.c_str(), "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]) != 11) return false;
    const uint32_t aa = a;
    const uint16_t bb = static_cast<uint16_t>(b), cc = static_cast<uint16_t>(c);
    std::memcpy(out, &aa, 4), std::memcpy(out + 4, &bb, 2), std::memcpy(out + 6, &cc, 2);
    for (int i = 0; i < 8; ++i) out[8 + i] = static_cast<uint8_t>(d[i]);
    return true;
}
std::string guid_text(const uint8_t g[16]) {
    char t[40];
    std::snprintf(t, sizeof t, "%02x%02x%02x%02x", g[3], g[2], g[1], g[0]);
    return t;
}
uint32_t fnv1a(const void* data, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 16777619u;
    return h;
}
// the scalar half of parse_leaf: not reached by a reference
const Field* Schema::find(const std::string&) const { return nullptr; }
KilnContentValue decode(const Field&, const uint8_t*) { return {}; }
bool encode(const Field&, const KilnContentValue&, uint8_t*, std::string* e) { if (e) *e = "scalar"; return false; }
double as_double(const KilnContentValue&) { return 0; }
const Entry* Registry::lookup(const std::string&) const { return nullptr; }
Registry& reg(uint32_t) { static Registry r; return r; }
namespace gd {
const TType* TType::resolved() const { auto* t = this; for (int i = 0; i < 16 && t && t->kind == K_TYPEDEF; ++i) t = t->inner(); return t; }
const TType* TType::inner() const { return reinterpret_cast<const TType*>(inner_rec); }
const TType* TField::type() const { return reinterpret_cast<const TType*>(type_rec); }
const TField* TType::field(const std::string& n) const {
    for (const TField& f : fields)
        if (f.name == n) return &f;
    return nullptr;
}
const GEntry* GRegistry::get(uint32_t) const { return nullptr; }
const GEntry* GRegistry::lookup(const std::string&) const { return nullptr; }
GRegistry& greg(uint32_t) { static GRegistry r; return r; }
bool buff_guid(uint32_t, uint8_t[16]) { return false; }
}  // namespace gd
}  // namespace kc

namespace {
using namespace kc::gd;
int checks = 0;
void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
    ++checks;
}
uintptr_t rec(const TType& t) { return reinterpret_cast<uintptr_t>(&t); }
// The client's reflection (26430625): ItemTagReference -> ObjectReference<ItemTag>; ItemRegistryResource.itemTags at +8,
// a BlobArray of 20-byte ItemTagInfo {tagGuid +0, labelId +16}.
TType guid_t, u32, item_tag, obj_ref, tag_ref, info, info_list, item_registry;
// keen::VoxelModelResource (client 26430625): size uint3 +0, data BlobArray<uint8> +12, isTerrain bool +20; 24 bytes.
TType u8, uint3, bytes_t, model, shape_def, terrain_def, shape_ref, terrain_ref;
// keen::ecs::DefaultInventoryReference -> ObjectReference<keen::ecs::DefaultInventorySetup> (server 27094742; cooked as
// keen::ecs::DefaultInventoryResource under the same GUID)
TType drop_setup, drop_obj_ref, drop_ref;
std::vector<uint8_t> shape_model(24, 0), terrain_model(24, 0);
const uint8_t shape_key[16] = {0x5a, 1}, terrain_key[16] = {0x7e, 2};
std::vector<uint8_t> resource(4096, 0);
bool registry_listed = true;
const uint8_t registry_key[16] = {0x72, 0xab, 0x1c, 0xb6};
void types() {
    guid_t.name = "keen::Guid", guid_t.kind = K_GUID, guid_t.size = 16;
    u32.name = "keen::LocaTagId", u32.kind = K_U32, u32.size = 4;
    item_tag.name = "keen::ItemTag", item_tag.kind = K_STRUCT, item_tag.size = 16;
    obj_ref.name = "keen::ObjectReference<keen::ItemTag>", obj_ref.kind = K_REF, obj_ref.size = 16, obj_ref.inner_rec = rec(item_tag);
    tag_ref.name = "keen::ItemTagReference", tag_ref.kind = K_TYPEDEF, tag_ref.size = 16, tag_ref.inner_rec = rec(obj_ref);
    info.name = "keen::ItemTagInfo", info.kind = K_STRUCT, info.size = 20, info.fields = {{"tagGuid", rec(guid_t), 0}, {"labelId", rec(u32), 16}};
    info_list.name = "keen::BlobArray<keen::ItemTagInfo>", info_list.kind = K_BLOBARRAY, info_list.size = 8, info_list.inner_rec = rec(info);
    item_registry.name = "keen::ItemRegistryResource", item_registry.kind = K_STRUCT, item_registry.size = 72, item_registry.hash = 0x72ab1cb6u;
    item_registry.fields = {{"itemRefs", rec(info_list), 0}, {"itemTags", rec(info_list), 8}};
    u8.name = "keen::bool", u8.kind = K_BOOL, u8.size = 1;
    uint3.name = "keen::uint3", uint3.kind = K_STRUCT, uint3.size = 12;
    bytes_t.name = "keen::BlobArray<keen::uint8>", bytes_t.kind = K_BLOBARRAY, bytes_t.size = 8, bytes_t.inner_rec = rec(u8);
    model.name = "keen::VoxelModelResource", model.kind = K_STRUCT, model.size = 24, model.hash = 0xe53afbafu;
    model.fields = {{"size", rec(uint3), 0}, {"data", rec(bytes_t), 12}, {"isTerrain", rec(u8), 20}};
    shape_def.name = "keen::VoxelObjectDefinition", shape_def.kind = K_STRUCT;
    terrain_def.name = "keen::TerrainVoxelObjectDefinition", terrain_def.kind = K_STRUCT;
    shape_ref.name = "keen::ObjectReference<keen::VoxelObjectDefinition>", shape_ref.kind = K_REF, shape_ref.size = 16, shape_ref.inner_rec = rec(shape_def);
    terrain_ref.name = "keen::ObjectReference<keen::TerrainVoxelObjectDefinition>", terrain_ref.kind = K_REF, terrain_ref.size = 16,
    terrain_ref.inner_rec = rec(terrain_def);
    terrain_model[20] = 1;
    drop_setup.name = "keen::ecs::DefaultInventorySetup", drop_setup.kind = K_STRUCT;
    drop_obj_ref.name = "keen::ObjectReference<keen::ecs::DefaultInventorySetup>", drop_obj_ref.kind = K_REF, drop_obj_ref.size = 16,
    drop_obj_ref.inner_rec = rec(drop_setup);
    drop_ref.name = "keen::ecs::DefaultInventoryReference", drop_ref.kind = K_TYPEDEF, drop_ref.size = 16, drop_ref.inner_rec = rec(drop_obj_ref);
}
// itemTags: three tags (vanilla Overgrowth's brush tag among them), labels after each GUID
void lay_out(uint32_t n) {
    std::fill(resource.begin(), resource.end(), 0);
    const int32_t rel = 64 - 8;
    std::memcpy(resource.data() + 8, &rel, 4);
    std::memcpy(resource.data() + 12, &n, 4);
    const char* tags[] = {"dbb7fc02-04c8-43ad-acc3-0fa22233d71d", "ee3b266d-83e7-4239-8bdd-8e58fe12e9d1", "08aea6cf-e0e8-4d6c-8a29-a21f4693e006"};
    for (uint32_t i = 0; i < n && i < 3; ++i) {
        kc::guid_parse(tags[i], resource.data() + 64 + 20 * i);
        const uint32_t label = 0x69691905u;
        std::memcpy(resource.data() + 64 + 20 * i + 16, &label, 4);
    }
}
}  // namespace

namespace kc::gd {
const TType* type_hash(uint32_t h) { return h == item_registry.hash ? &item_registry : nullptr; }
const TType* type_named(const std::string& n) {
    for (const TType* t : {&item_registry, &tag_ref, &obj_ref, &info, &item_tag, &model, &shape_def, &terrain_def, &shape_ref, &terrain_ref, &drop_setup, &drop_obj_ref,
                          &drop_ref})
        if (t->name == n) return t;
    return nullptr;
}
bool res_list(uint32_t type, std::vector<std::array<uint8_t, 16>>* out) {
    out->clear();
    if (type != item_registry.hash || !registry_listed) return true;
    std::array<uint8_t, 16> k{};
    std::memcpy(k.data(), registry_key, 16);
    out->push_back(k);
    return true;
}
uintptr_t res_data(const uint8_t g[16], uint32_t type, uint64_t* size) {
    if (type == model.hash) {  // a loaded (or served) voxel model of either kind; nothing else answers for that type
        std::vector<uint8_t>* m = !std::memcmp(g, shape_key, 16) ? &shape_model : !std::memcmp(g, terrain_key, 16) ? &terrain_model : nullptr;
        if (!m) return 0;
        if (size) *size = m->size();
        return reinterpret_cast<uintptr_t>(m->data());
    }
    if (type != item_registry.hash || std::memcmp(g, registry_key, 16)) return 0;  // no keen::ItemTag resource exists
    if (size) *size = resource.size();
    return reinterpret_cast<uintptr_t>(resource.data());
}
}  // namespace kc::gd

namespace {
std::string err;
bool encode(const std::string& value, uint8_t out[16]) {
    kc::Field f;
    f.path = "tags[0].tag", f.type_name = "keen::ItemTagReference", f.bytes = 16, f.vt = KILN_CV_GUID, f.ref = true;
    const uint8_t original[16] = {};
    bool reset = false;
    err.clear();
    return parse_leaf(f, kc::gjson(value), original, out, &reset, &err) && !reset;
}
// The 36-character text guid_parse above reads (its first three groups little-endian, as the game's GUIDs).
std::string guid36(const uint8_t g[16]) {
    char t[40];
    std::snprintf(t, sizeof t, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", unsigned(g[0] | g[1] << 8 | g[2] << 16 | unsigned(g[3]) << 24),
                  unsigned(g[4] | g[5] << 8), unsigned(g[6] | g[7] << 8), g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return t;
}
bool encode_model(const char* field, const uint8_t g[16], uint8_t out[16]) {
    kc::Field f;
    f.path = std::string("equipment.") + field, f.bytes = 16, f.vt = KILN_CV_GUID, f.ref = true;
    f.type_name = std::string(field) == "terrainVoxelObject" ? terrain_ref.name : shape_ref.name;
    const uint8_t original[16] = {};
    bool reset = false;
    err.clear();
    return parse_leaf(f, kc::gjson(guid36(g)), original, out, &reset, &err) && !reset;
}
void voxel_models() {
    uint8_t out[16];
    check(encode_model("terrainVoxelObject", terrain_key, out) && !std::memcmp(out, terrain_key, 16),
          "a terrain shape's model (isTerrain set) is a terrainVoxelObject (it was refused as an unloaded editor type)");
    check(encode_model("voxelObject", shape_key, out) && !std::memcmp(out, shape_key, 16), "a shape's model (isTerrain clear) is a voxelObject");
    check(!encode_model("terrainVoxelObject", shape_key, out) && err.find("isTerrain") != std::string::npos,
          "a shape's model is no terrain model: refused, saying why");
    check(!encode_model("voxelObject", terrain_key, out) && err.find("isTerrain") != std::string::npos,
          "a terrain model is no shape's model: refused, saying why");
    const uint8_t nobody[16] = {0x11};
    check(!encode_model("terrainVoxelObject", nobody, out) && !encode_model("voxelObject", nobody, out), "a model nobody loads or serves is refused");
    model.fields = {{"size", rec(uint3), 0}, {"data", rec(bytes_t), 12}};
    check(!encode_model("terrainVoxelObject", terrain_key, out), "a build whose model type has no isTerrain field: refused, no offset guessed");
    model.fields = {{"size", rec(uint3), 0}, {"data", rec(bytes_t), 12}, {"isTerrain", rec(u8), 20}};
}
// What kiln.assets has as keen::ecs::DefaultInventoryResource: the gentian seedling's game table (9d99804b) and a mod's added
// copy (nightcrops:lily_seedling); the registry knows both ids.
uint8_t gentian_table[16], lily_table[16];
const uint32_t kDropResource = kc::fnv1a(std::string("keen::ecs::DefaultInventoryResource"));
bool drop_table_exists(const uint8_t g[16], uint32_t type) {
    return type == kDropResource && (!std::memcmp(g, gentian_table, 16) || !std::memcmp(g, lily_table, 16));
}
bool drop_table_guid(const std::string& id, uint8_t out[16], std::string* why) {
    if (id == "game:t5_plant_growth_yellow_gentian_seedling_0") return std::memcpy(out, gentian_table, 16), true;
    if (id == "nightcrops:lily_seedling") return std::memcpy(out, lily_table, 16), true;
    if (why) *why = "no drops entry " + id;
    return false;
}
bool encode_drop(const char* type_name, const std::string& value, uint8_t out[16]) {
    kc::Field f;
    f.path = "defaultInventory", f.type_name = type_name, f.bytes = 16, f.vt = KILN_CV_GUID, f.ref = true;
    const uint8_t original[16] = {};
    bool reset = false;
    err.clear();
    return parse_leaf(f, kc::gjson(value), original, out, &reset, &err) && !reset;
}
void drop_tables() {
    kc::guid_parse("9d99804b-0d3f-4b3c-9a1e-5f2b7c6d8e01", gentian_table);
    kc::guid_parse("3c1f0a77-5e2d-5b8a-8c44-0e9d1a2b3c4d", lily_table);
    uint8_t out[16];
    // red before kiln#198: no hook is consulted and the editor type is no loaded resource, so every value was refused
    kc::gd::res_exists = &drop_table_exists;
    kc::registry_drop_table_guid = &drop_table_guid;
    for (const TType* t : {&drop_ref, &drop_obj_ref}) {
        check(encode_drop(t->name.c_str(), guid36(gentian_table), out) && !std::memcmp(out, gentian_table, 16),
              t->name + ": a game table's GUID is accepted (kiln.assets has it, loaded or not)");
        check(encode_drop(t->name.c_str(), "game:t5_plant_growth_yellow_gentian_seedling_0", out) && !std::memcmp(out, gentian_table, 16),
              t->name + ": a game table's drops id is written as its GUID");
        check(encode_drop(t->name.c_str(), "nightcrops:lily_seedling", out) && !std::memcmp(out, lily_table, 16),
              t->name + ": a table a mod added, by its drops id, is written as its served GUID");
    }
    check(!encode_drop(drop_ref.name.c_str(), "nightcrops:no_such_table", out) && err.find("is no drop table") != std::string::npos &&
              err.find("no drops entry nightcrops:no_such_table") != std::string::npos,
          "an id the drops registry lacks is refused, saying why");
    check(!encode_drop(drop_ref.name.c_str(), "lily_seedling", out) && err.find("drops registry id") != std::string::npos,
          "a bare name (no namespace) is no drops id: refused, saying what to give");
    check(!encode_drop(drop_ref.name.c_str(), guid36(shape_key), out) && err.find("is no drop table the game or a mod has") != std::string::npos,
          "a GUID kiln.assets has no table for is refused");
    check(encode_drop(drop_ref.name.c_str(), "none", out) && !std::any_of(out, out + 16, [](uint8_t b) { return b != 0; }), "none clears the reference");
    kc::registry_drop_table_guid = nullptr;
    check(!encode_drop(drop_ref.name.c_str(), "nightcrops:lily_seedling", out), "no registry stage: an id cannot be resolved, refused");
    kc::gd::res_exists = nullptr;
    check(!encode_drop(drop_ref.name.c_str(), guid36(gentian_table), out), "no kiln.assets: nothing to check a GUID against, refused");
    // where a table may be set: a template clone only
    kc::Field f;
    f.path = "DefaultInventory.defaultInventory", f.type_name = drop_ref.name, f.bytes = 16, f.vt = KILN_CV_GUID, f.ref = true;
    const kc::gjson id = "nightcrops:lily_seedling";
    check(drop_table_refusal(f, KILN_GD_TEMPLATES, true, id).empty(), "a template clone takes a drop table");
    const std::string why = drop_table_refusal(f, KILN_GD_TEMPLATES, false, id);
    check(why.find("a game template keeps its table") != std::string::npos && why.find("drops registry") != std::string::npos,
          "a game template is refused a drop table, saying what to do instead");
    check(drop_table_refusal(f, KILN_GD_TEMPLATES, false, kc::gjson::parse(R"({"reset": true})")).empty() &&
              drop_table_refusal(f, KILN_GD_TEMPLATES, false, kc::gjson::parse(R"({"mul": 1})")).empty(),
          "going back to the game template's own table stays allowed");
    kc::Field other = f;
    other.type_name = shape_ref.name;
    check(drop_table_refusal(other, KILN_GD_TEMPLATES, false, id).empty(), "other references on game templates are not touched");
}
void tags() {
    uint8_t out[16], want[16];
    lay_out(3);
    check(encode("08aea6cf-e0e8-4d6c-8a29-a21f4693e006", out) && kc::guid_parse("08aea6cf-e0e8-4d6c-8a29-a21f4693e006", want) && !std::memcmp(out, want, 16),
          "a tag the item registry lists is accepted and written as its GUID (it was refused as an unloaded keen::ItemTag resource)");
    check(encode("dbb7fc02-04c8-43ad-acc3-0fa22233d71d", out), "and so is the first one");
    check(!encode("c585cd2f-1111-4222-8333-444455556666", out) && err.find("is not an item tag the game knows") != std::string::npos,
          "a root item's GUID is no tag of the registry: refused, saying why");
    check(encode("none", out) && !std::any_of(out, out + 16, [](uint8_t b) { return b != 0; }), "none clears the reference");
    lay_out(2);
    check(!encode("08aea6cf-e0e8-4d6c-8a29-a21f4693e006", out), "only the entries the list counts: a third GUID past its count is not read");
    registry_listed = false;
    lay_out(3);
    check(!encode("08aea6cf-e0e8-4d6c-8a29-a21f4693e006", out), "no item registry resource: nothing to check against, refused");
    registry_listed = true;
    item_registry.fields = {{"itemRefs", rec(info_list), 0}};
    check(!encode("08aea6cf-e0e8-4d6c-8a29-a21f4693e006", out), "a build whose registry has no itemTags field: refused, no offset guessed");
    item_registry.fields = {{"itemRefs", rec(info_list), 0}, {"itemTags", rec(info_list), 8}};
}
}  // namespace

int main() {
    types();
    try {
        tags();
        voxel_models();
        drop_tables();
        std::printf("itemtag-test: %d checks passed, 0 failed\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "itemtag-test: FAIL: %s\n", e.what());
        return 1;
    }
}
