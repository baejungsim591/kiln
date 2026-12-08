# The world map's markers in the game data

Where the in-game map's markers, place names and the world objects a map shows (chests, grapple points, lore notes, …)
live in a client's KFC4 data, and how Kiln reads them offline. Client Steam 26430625, data build 1287369
(`enshrouded.exe` sha256 `5d9ef2f1…`). Sources: the game's own reflection (`tools/kfc types`), `tools/kfc decode` of the
resources named below, and whole-world scans (scratch scripts over `tools/kfc`; the shipped reader is
`tools/kfc/kfc/mapmarkers.py` and its Rust port `crates/kiln-manage/src/gameart/map/markers.rs`). No kfc-parser code or
docs were used. Tags: **[refl]** reflection, **[data]** decoded and checked across the whole data set, **[cmp]**
compared with the Enshrouded Interactive Map's third-party data.

Relief, Shroud zones and the map tiles are in docs/kiln/launcher/gameart.md (`UiTextureResource` parts).

## Short answers
- **A map marker is an ECS component on a placed entity.** `keen::ecs::MapMarker {markerId: LocaTagReference,
  markerType: MapMarkerTypeReference, dungeonId: LocaTagId, isInBigDungeon}` (40 B) sits in an `ecs::TemplateResource`;
  753 of the 12,269 templates have one **[data]**. The marker's name is `markerId`'s loca text.
- **Marker types** are one `MapMarkerRegistryResource` (`d165e819…`, 4,652 B): a `MapMarkerMap {entries, keys:
  BlobArray<MapMarkerTypeId>, values: BlobArray<MapMarkerType>}` with 49 types **[refl] [data]**.
  `MapMarkerTypeId` = FNV-1a-32 over the type GUID's 16 bytes (every one of the 33 non-null types the templates use
  matches a registry key) **[data]**.
- **Placements** are `SceneEntityChunkResource` entities of the world scene; every map marker (999 placements, 611
  templates) is in the scene's **global chunk** (part 1600), world objects in the 1,600 regular chunks **[data]**.
- **Positions** are absolute world metres in 16.16 fixed point, split in two u16 (`X = (X1 << 16 | X0) / 65536`), the
  same frame as the admin API's player positions and the Interactive Map's data (Thornhold 4592.7, 3153.4 vs 4593, 3153) **[cmp]**.
- **Names** come from `LocaTagCollectionResource` (one resource, `163bb0a2…`): per language a content blob of sorted
  24-byte `LocaTagResource {LocaTagId id, string text, arguments, genericArguments}`; a reference's tag id = FNV-1a-32
  of its GUID bytes (741 of 753 marker names resolve; the rest are null or debug markers) **[data]**.

## 1. Marker types (`keen::MapMarkerType`, 80 B) **[refl]**
`typeName: LocaTagReference` +0 (null for 44 of 49), `markerId: MapMarkerTypeId` +0x10, `sortingCategory:
MarkerTypeSorting` +0x14 (None, Locations, Dungeons, FlameRelated, CustomMarker), `sortingWeight` +0x15,
`isHighlightable` +0x16, `canBeFiltered` +0x17, `isFastTravelDestination` +0x18, `isCustomMarkerType` +0x19 (the
player's own pins), `icon: UiTexture {image: UiImageReference}` +0x1c (a `UiTextureResource` GUID), `mutedIcon` +0x2c,
`iconDisplaySize` +0x3c, `showAboveFogOfWar` +0x40, `showLabel` +0x41, `showRange` +0x42, `minimizeAboveZoomStep`
+0x43, `hideAboveZoomStep` +0x44, `minimizedColor` +0x48, `scaleWithZoom` +0x4c.

The icon texture's `debugName` identifies the type in practice (`mapmarker_village`, `mapmarker_tower`, …). Types
without an icon are either invisible helpers (`77997dbc…`: teleport platforms, dragon braziers' range markers; 160
placements) or **labels** (`showLabel`): area names (lakes, peaks, biome entries, the capital's districts).

| icon (type GUID) | placements | game names (examples) |
|---|---|---|
| `mapmarker_investigation` (`fffa09d9…`) | 111 | "Hand Drum Location", "Scavenger Stash": quest search areas |
| `mapmarker_special_enemy_camp` (`fe05bfcd…`) | 92 | "Treetop Vukah Settlement", "Scavenger Camp" |
| `mapmarker_well_plant` (`8cc3aae1…`) | 76 | "Shroud Root" (55, `FogWellPlant` labels), "Elixir Well" (21) |
| `mapmarker_village` (`8e313547…`) | 67 | "Thornhold", "Springlands Sky Port" |
| `mapmarker_flame_essence` (`d486f2ce…`) | 63 | "Flame Shrine", "Flame Sanctum" |
| `mapmarker_cave` (`a9ea4318…`) | 55 | "Cave Passage", "Grind Teeth Grotto" |
| `mapmarker_survivorcamp` (`c85fd053…`) | 44 | "Hero's Grave", "Northern Caravan Camp" |
| `mapmarker_farm`, `_dungeon`, `_nighttemple`, `_challenge_chamber`, `_shroudforge`, `_mine`, `_fognest`, `_obelisk`, `_balefire`, `_tower`, `_tower_locked`, `_bigDungeon`, `_tomb`, `_fastTravel` | 37, 37, 30, 26, 21, 21, 15, 14, 9, 8, 8, 6, 4, 2 | |
| no icon, label (`58c32c26…`, `61342e2e…`, `0d43c5d0…`, `526637e1…`) | 26 | "Howling Peak", "Umber Hollow", "Pike's Port" |

The locked (`mapmarker_tower_locked`) and unlocked (`mapmarker_tower`, fast travel) Ancient Spire markers stand at the
same spot (1-2 m apart, different heights). `PlaceholderMapMarker` templates and the type `77997dbc…` are logic helpers the game
never draws. A `_noUI` name is not one of those by itself: the client's marker list (`replicate_map_markers_for_ui`, [`0x3161b0`]) filters by marker type and visibility, not by name, and 26 of the
journal's step markers have that name with the investigation type. What they lack is the `Location` component, which is what names an area when a player walks in **[dis] [data]**.

## 2. Templates (`keen::ecs::TemplateResource`, 24 B) **[refl]**
`name: string` +0, `family` +8, `predictEntity` +9, `farCulling` +0xa, `omitTransformReplication` +0xb,
`proxyModelId` +0xc, `components: BlobArray<BlobVariant<ecs::Component>>` +0x10. A `BlobVariant` is 12 B
`{u32 type hash, i32 offset (from +4), u32 size}`; the type hash is FNV-1a of the component's qualified name
(`keen::ecs::MapMarker` 0x8af070c5), so a scan reads only the 12-byte headers (12,269 templates in 0.2 s, Python).

Other components the map uses: `ecs::LocaTagComponent {locaTag}` (16 B; a second name on most marker templates),
`ecs::LoreReading {description, entryName, unlockMapMarker: LocaTagReference, voiceover, displayedItem}` (80 B; the
lore note's title is `entryName`), `ecs::Location`, `ecs::MapMarkerUnlockRequirements` / `RuntimeMapMarkerUnlockRequirements`
(knowledge queries for hint / visible / completed; not needed for an admin map that shows everything).

## 3. The world scene and its chunks **[refl] [data]**
- `keen::SceneResource` (208 B; 5 in the client): the world is the one with the largest `entityChunkCount: uint2`
  (+0x6c) = 40 x 40 (`509feadb…`); the other four are 1 x 1 menu/character scenes. `resetPlayersOutOfBounds.worldMax`
  is `{10240, 2560, 10240}` m in 32.32 fixed point (43980465111040 = 10240 << 32): a 10,240 m world of 256 m chunks.
  `playableAreas[]` lists the big dungeons' boxes with their `mapMarkerId`.
- `keen::SceneEntityChunkResource` (140 B): parts 0..1599 are the world's chunks (part = z * 40 + x, 256 m;
  1,616,195 regular-chunk entities). Corrected 2026-11 (dev.28 RE terrain, server 26430253 `f0d824be…` / client
  26430625 `5d9ef2f1…`) **[data]**: 17 placements are 0.0000305–0.0002441 m below a lower chunk boundary;
  “all inside” was too strict. Use quantization tolerance, not reassigning their parts (dossier chapter 19f).
  Part 1600 is the
  global chunk (1,300 entities, 618 templates: every map marker, area labels, teleporters). 1,617,495 entities in all.
  - `templates: BlobArray<TemplateReference>` +0 (16-byte GUIDs), `templatesDoNotSave` +8, `hasPersistentData` +0x10,
    `entities: BlobArray<SceneEntityChunkSpawnEntry>` +0x18, `chunkPersistenceInfo` +0x20, `spawnData` +0x34.
  - `SceneEntityChunkSpawnEntry` (20 B): `u16 templateIndex` (into `templates`), `SceneEntityTransform` (18 B:
    `positionX0, X1, Y0, Y1, Z0, Z1: u16`, `orientation0, 1: u16`, `scale: u16`). Position = `(P1 << 16 | P0) /
    65536` m; chunk 5's entities have X in [1280, 1536): absolute, not chunk-relative.
- `spawnData: SceneEntityChunkSpawnData` (88 B): `entries[]` (one `{spawnMask: Bitmask16<EntitySpawnValue>,
  u16 spawnIndexStart}` per entity), `components: BlobArray<BlobVariant<SpawnComponent>>`, `triggerRanges`, `levels:
  BlobArray<{s32 level, s32 levelOffset}>`, `jumps`, `enemySettings`, `randomSpawnerSettings`, `enemyMarkerTags`,
  `locaTags`, `testFlags`, `indices: BlobArray<u8>`.
- **The index bytes** of an entity start at `indices[spawnIndexStart]`: a u8 count of spawn components, a u16 first
  component when the count is not 0, then one index per `EntitySpawnValue` group set in the mask, in bit order:
  TriggerRange/2/3 (bits 0-2) share **one u16** index into `triggerRanges`, EnemySettings (3) u8,
  RandomSpawnerSetting_* (4-6) share one u8, EnemyTestFlags (7) u8, Level (8) u8 into `levels`, EnemyMarkerTag (9) u8,
  TeleporterId (10) u8, TeleportTargetId (11) u8, JumpParameters (12) u8, Npc/AnimalTestFlags (13, 14) u8. The widths
  are fixed (not sized by the array): this rule consumes exactly up to the next entity's start for **all 686,371
  entities with spawn data** (0 mismatches); an array-length-sized rule fails 59,635 of them **[data]**.
- A chest's level is its Level spawn value: monotonic with the map data's chest levels, which are coarser bands of it
  (game 11-15 -> 13 or 15, 21-27 -> 20 or 27, 46-48 -> 45 or 50; 2,653 of the map data's 2,654 chests have a game chest within 2 m) **[cmp]**.

## 4. Loca **[refl] [data]**
`LocaTagCollectionResource` (40 B): `keenglishData: ResourceContentReference` +0 (the source language), `languages:
BlobArray<LocaTagCollectionResourceLanguage {LanguageId language (s32), ResourceContentReference data}>` +0x20: 15
languages in 1287369 (en-US, de, fr, it, es, ru, pl, ja, ko, pt-BR, th, tr, zh-CN, zh-TW, uk; 1.6-3.9 MB each). The
blob is a `LocaTagCollectionResourceData {tags: BlobArray<LocaTagResource>}` (16,740 tags, sorted by id). Texts carry
markup (`<location>Thornhold</location>`, `<b>`, `<lorename>`), stripped for a map. docs/re/content.md §8.1 has the
runtime side (the language slot, `LanguageId` values).

## 5. What the admin map makes of it (recipe: docs/kiln/launcher/gameart.md "Map markers")
- POI categories from the marker types (by icon name), place labels from the label types plus every location marker
  whose name is used at most twice (villages tier 1; camps, farms, mines, dungeons, vaults, balefires, tombs tier 2;
  caves, enemy camps tier 3): all 276 distinct place names of the map data are game marker names **[cmp]**.
- World-object categories by template name: `LootChest_Random_*` (gold / silver / wood / shell), `LoreText_*`,
  `Loot_Node_Well_Core_Object_SkillPointPlant*` (Shroud Roots: 78, map data 78), `Hookshot_Target*`,
  `Upstream_Zone*`, `Zone_ThrowIntoAir_JumpPad*`, `Door_Secret*` / `Shelf_Secret*`, `Prop_Logic_Puzzle_Solved_Notifier`,
  `_FishingLocation*`, `LootPickup_Collections_Fossils*`, `*DragonBrazier*`.
- Not found as such in the data (open): the map data's "Bosses" (131, mostly "Fell" elite spawns: spawners reference the
  creature template through `TriggerSpawner.entityTemplate` / `RandomSpawner.spawnEntries`; 54 templates carry
  `ecs::Boss` / `BossHealthBar {displayName}`), its collectibles (music sheets, cyclops skeletons, Drak reliefs, dragon
  map pieces, statues, tapestries, flame mosaics), "Treasure Clues" and "Unique Finds" (item pickups), and the finder
  data (creature spawn points, gatherables, ore volumes, chest loot tables).

## 5b. Places: the named spaces (0.2.0-dev.31.35, `Places`; static, server 26430253 / client 26430625) **[refl] [data]**
- **What names an area.** The 568 templates with `keen::ecs::Location` (an empty tag component, 1 B) are the
  `8kMapLabel_*` labels: every one also has `MapMarker`, `LocaTagComponent`, `KnowledgeTriggerRange` (1 B, a tag) and
  `IsPlayerInRange` (all 542 with a range), most `RuntimeMapMarkerUnlockRequirements`. The world's global chunk (part 1600)
  places them 803 times (one more in chunk 700). `MapMarker` is `{markerId: LocaTagReference +0, markerType +0x10,
  dungeonId: LocaTagId +0x20, isInBigDungeon +0x24}` (40 B; `dungeonId` and `isInBigDungeon` are 0 in every placement).
- **Their space** is each placement's `TriggerRange` spawn value (bits 0-2 of `spawnMask`; the u16 index after the spawn
  component count and first component, as `spawn_level` walks; docs/re/map.md section 3): `SceneEntitySpawnEntryTriggerRange`
  (52 B) `{triggerRange +0, triggerRange2 +4, triggerRange3 +8: f32, triggerOffset: ecs::Offset {localOffset float3 +0xc,
  worldOffset float3 +0x18, orientationOffset Quaternion +0x24}}`. 769 of 804 have one: 531 a radius alone (12-290 m), 238
  three sizes (a box: Pike's Port 89.2 x 40 x 59.9, the capital Pikemead's Reach 175.7 x 84.3 x 200.7, read as half sizes),
  174 an offset (the label is not in the middle). `orientationOffset` is the identity in all but one. Answered here: the
  investigation markers' radius (open question below) is this spawn value. The game's test of it (sphere or cylinder; a
  box, an ellipsoid or a cylinder for three sizes; the box's frame) was not disassembled: Kiln reads a radius as a sphere
  and the sizes as a box turned as the placement. The sizes are half sizes: so read, the capital's box holds the markers
  of its four districts (harbor, slums, market, Highborn) and 235 of the 238 box labels stand inside their own box; read as
  full sizes, only Highborn and 146 (lane review, 2026-11-29, over the 804 placements).
- **The placement's turn** (`SceneEntityTransform.orientation0 | orientation1 << 16`, 32 bits) fits a "smallest three"
  quaternion: the largest component's index in bits 31-30, the other three in order (bits 29-20, 19-10, 9-0), each a
  **sign bit (bit 9) and a 9-bit magnitude** over 1/√2. `(0, 49152)` is the identity, `(511, 16384)` 90° about the up axis.
  Evidence (lane review, 2026-11-29): so read, all 804 placements are valid packings (the dropped component is the largest)
  and 790 are a turn about the up axis alone, the other 14 tilted 1-23° (traversal caves, fog-well plants, dragon
  skeletons: things on slopes); the packings hold a "-0" (`0x200`, a sign with no magnitude, as float noise gives) 267
  times. The first reading here, two's complement (`-512..511`), made 106 placements invalid packings, read 90 (the elixir
  wells' labels, `(1023, 24584)`: really a quarter turn the other way) as standing upside down, and gave every negative
  component a wrong angle (98 boxes or offsets turned wrong); under it 2 dungeon markers (the Barber's night door, the
  Blacksmith's soul) also fell outside their dungeon's box. The rotation is applied as a standard (Hamilton) quaternion;
  its handedness was not cross-checked against a rendered model.
- **The kind** is the marker type (`MapMarkerTypeId` = FNV-1a of `markerType`'s GUID bytes): the client's
  `MapMarkerRegistryResource` (no server has it; it is UI data) gives its icon, `sortingCategory` and `showLabel`. The places
  use 31 types; Kiln ships their ids (`PlaceTable.Types`): no icon and `showLabel` (5 types) = Region, `sortingCategory`
  Dungeons (`bigDungeon`, `dungeon`, `challenge_chamber`, `tomb`, `fognest`, `well_plant`) = Dungeon, the other icons = point of
  interest; `investigation` (quest search areas) and `d1b00909` (no icon, no label) are not places.
- **The big dungeons** are also `SceneResource.resetPlayersOutOfBounds.playableAreas` (+0x88 +0x38): 14
  `ScenePlayableAreaBox` (56 B: `areaMin`, `areaMax` `WorldPosition` (sint64 32.32), `flags` (`BigDungeon` in all),
  `mapMarkerId: LocaTagId` +0x34): 13 "Hollow Halls" boxes, one "Event Honor Hall".
- Result on 26430253: 706 places (enemy-camp 92, elixir-well 76, village 67, flame-shrine 63, area 58, cave 55, camp 43,
  farm 37, dungeon 37, night-sanctum 30, ancient-vault 26, gem-forge 21, mine 21, hollow-halls 20 (6 markers and 14 boxes),
  ancient-spire 16, shroud-lair 15, ancient-obelisk 14, balefire 9, tomb 4, fast-travel 2). Names: the marker's tag (else
  the `LocaTagComponent`'s); a placement without either (104, e.g. `Teleport_Platform_*`, `location_zone_castle`) is no place.

## 6. Open questions
- Which spawner/template chain makes a "Fell" boss spawn (for a Bosses category with the game's own names).
- Lore categories: The map data splits lore into 13 journal categories (`journal_lore_category_*` textures exist); the
  link from a `LoreReading` to its journal category was not looked for (`JournalRegistryResource`).
- Answered in 5b: the investigation (search area) markers' radius is the `triggerRanges` spawn value.
- The game's own in-range test for a three-size trigger range (box, cylinder or ellipsoid) and whether its box turns with the
  placement; the handedness of the `SceneEntityTransform.orientation0/1` turn (5b: its packing is settled by the data).

## 7. Runtime markers, waypoints and compass (dev.28; server 26430253 / client 26430625)

S `f0d824be…`, C `5d9ef2f1…`. Source: dev.28 dossier chapter 04, markers REPORT/NOTES/VERIFY and client sessions
1/2/4/5. VERIFY: 24 confirmed, two corrected (marker lookup identity and null-GUID hashing), incorporated below.
The offline census above was independently confirmed; it is not a server component/relevance guarantee.

### Three different pin paths [static] [refl] [lab]

- **World marker:** template MapMarker (40 B), markerId LocaTagReference GUID `+0`, type GUID `+0x10`, dungeonId
  u32 `+0x20`, inBigDungeon bool `+0x24`. A server-spawned shipped HintMarker existed, but live server MapMarker
  storage was absent even after an explicit extra-component override. Client reconstruction from a known template
  is distinct from component replication.
- **Waypoint:** PlayerWaypoint 32 B, enabled bool `+0`, signed 32.32 XYZ `+8`. WaypointAction 32 B, position `+0`,
  enable `+0x18`, isPing `+0x19`, version `+0x1c`. Program `player_waypoint_selection` S `0xd64f0` / C `0x2ea550`
  reads PlayerInput, writes waypoint/consumed input and emits UiPingEvent. Client `player_waypoints_ui=0x314000`
  copies position/enabled to player UI record `+0x50/+0x68`; records at UiPlayData `+0x4642c0`, count `+0x4642c8`,
  stride 0x240. This is one waypoint per player, not the many-pin collection.
- **Custom pins:** client MapMarkerRegistry, copied by `custom_map_markers_ui=0x3087f0` when generation `+0x38`
  changes. Head accessor `0xe8ecb0` returns registry `+0x80`; generation getter `0xe8ecc0`. Nodes: position `+0`,
  color `+0x18`, type `+0x1c`, inline text[128] `+0x20`, length byte `+0xa0`, handle `+0xa8`, next `+0xb8`.
  Decoder `0xdecf20` rebuilds 0xa8-byte save records; exact save-file ownership/mutation ABI remains unqualified.

Late live registry bits [lab]: MapMarker/BossHealthBar neither saved nor replicated; PlayerWaypoint/BossDisplay
replicated, not saved; CustomPlayerString saved and replicated. These are not delivery or relevance observations.

### Client ECS-to-UI copy and storage [static], capacities also [seen]

`replicate_map_markers_for_ui` C `0x3161b0` is **not a network sender**. Dedicated descriptor has null update.
It is CHUNKED, flags `0x201`, requires MapMarker+RenderTransform, optionally reads CustomPlayerString, visibility,
NetworkLevel, SpawnTime, TriggerShape, UsedItem; template reads EntityTagContainer/LocaTagComponent; reads string
system/other entity strings and writes G38UiPlayData. Hidden visibility is skipped; absent visibility defaults to
Visible 2. Visibility component 24 B: enum `+0` (Hidden 0 / Hint 1 / Visible 2 / Completed 3), Time `+8`, u16 counter
`+0x10`. Runtime unlock requirements hold three 12-byte KnowledgeQueryData records.

`clear_map_markers_for_ui=0x304470` clears the three per-step lists, **not** the custom cache:

| Header relative to G38UiPlayData | List | Refresh |
|---|---|---|
| `+0x36ea00` | normal | per step |
| `+0x396a28` | custom-pin cache | generation change |
| `+0x3bea50` | label/type | per step |
| `+0x3e6a78` | special/type | per step |

Each header `{data,count,capacity,grow,allocator}` is 40 B; **data=header+0x28**, inline 1024×0xa0 payload.
Capacity stores C `0x83761d/3d/5d/7d` set 1024, not EMF's 0x4000 corruption-screen ceiling. Grow callback
`0x840d40` → `0x86b070` refuses because allocator `+0x20=0`. `MapEntry* append(MapList*)` C `0x302970` returns null
when full, increments count on success, and does not zero every byte. Mod-owned appends must initialize the whole
entry and synchronize after completed client jobs, not in a render callback/parallel copier, and at every client
SimStep, not only the ticked ones ("The list in a frame" below).

MapEntry 0xa0 B: entity u32 `+0`, opaque second key `+4`, **marker loca ID** u32 `+8`, signed 32.32 XYZ
`+0x10/+0x18/+0x20`, range floats `+0x28/+0x2c`, typeId u32 `+0x30`, visibility byte `+0x34`, LocaTagComponent
hash `+0x38`, visibility lastChange/SpawnTime `+0x40`, grouping byte `+0x48`, text ptr/u64 length/hash
`+0x50/+0x58/+0x60`, separate custom-pin text view/hash `+0x68/+0x70/+0x78`, color byte `+0x80`, custom handle
`+0x84` with presence `+0x88`, level `+0x8c/+0x90`, dungeon `+0x94/+0x98`.

Corrected by VERIFY [static]: `+8` is FNV-1a-32 of **MapMarker.markerId**, not a generic tag. markerId/type GUID
hashing uses unsigned bytes in Windows GUID order, **except null GUID→0** (not FNV32(zero16)=`0x69691905`).
A present LocaTagComponent GUID has no null special case; absent component→0. String hashes instead sign-extend
**each byte** (MOVSX) into wrapping u64 FNV, seed `0xcbf29ce484222325`, multiplier `0x100000001b3`.
UTF-8 `c3 a9` yields `0x080d7307b4cc3001`, unlike unsigned FNV. Text views are borrowed; neither removal nor a
guessed frame delay establishes that native UI has finished reading their bytes.

Custom cache is reset and fully rebuilt on each generation change; entries above 1024 drop silently. [seen, session 1]
Counts were normal/label/special 833/6/1; custom 0→528 on opening map→529 after adding a pin. Initial zero was lazy
cache state, not an empty save. [seen, session 2] Local append produced a copied icon and yellow diamond, removed
within 3 s after stopping injection; no hover-name tooltip (its text view was empty: "The tooltip's name" below).
Existing Render world label stayed world-locked.

### The list in a frame (GitHub #159; client 26430625 `5d9ef2f1…`) [static]

Read 2026-11-28 from the client exe (objdump and a .pdata/xref scan, never run), for cykel-far's report that Kiln's map
icons flickered. Pinned by `tools/sigport/tests/test_markers_map_steps.py`. In one frame, on the main thread:

1. **The client world update** `0xa1fae0` (reached from `0xa1fad0` for a world in state 2; the client frame `0x87a290`
   calls it at `0x87a8f9`, docs/re/client.md): `ticked = step counter [world+0xe17e9c] != previous [world+0xe17ea0]`
   (`0xa1fb2e`). When ticked it steps the prediction world first (`0xa00de0`). Then `SimStep(storage, ticked)` at
   `0xa1fc9e`, **on frames without a new step too** (ticked 0); only when byte `[world+0x15f55cc]` is set is that
   SimStep skipped (`0xa1fc8d`; the byte's meaning was not followed).
2. **SimStep** `0xa2c660` uses ticked once: the input apply `0x9653e0` (`0xa2c6a5`), a server-world function. The
   programs run when the world's byte `+0xe17959` is set (`0xa2c6c7`, as storage `+0xe17031`), which createWorld copies
   from its config `+0x44` (`0x983213`) and the client world's config sets to 1 (`0x84d064`). StepPrograms `0x9ade50`
   runs until it returns true (`0xa2c87a`) when SimStep's storage byte `+0x518` is still set (`0xa2c85f`, else
   `0x9af3d0`): SimStep sets it at entry (`0xa2c699`) and none of its direct callees before the test writes it.
3. **StepPrograms** selects programs by their flags (client bit `0x1`; SYSTEM always; the others when an archetype
   matches) with no clock or interval test. clear_map_markers_for_ui (`0x304470`, flags 5, CLIENT | SYSTEM) and
   replicate_map_markers_for_ui (`0x3161b0`, flags `0x201`, CLIENT | CHUNKED: slices on the world's task queue) both
   sys-write G38UiPlayData, so they never overlap. Before its only return StepPrograms of the client world waits for
   the whole queue (`WaitTaskGroup` `0x8f0b30` at `0x9ae686`, on `world+0xe17960`, the queue WaitWorldJobs waits for):
   the wait is taken when a flag made from the storage's kind byte is set, 1 for the client world (kind 2) and 0 for
   the prediction world (kind 1; `0x9ade72..0x9adeeb`, read back at `0x9ae642`).
4. **Kiln's Post** of the client world runs when SimStep returns, and only for a ticked step: the core's tick link
   passes the others through without Pre or Post (`native/core/src/tick.cpp`, `hk_sim_step`). The client clock is
   60 Hz.
5. **The UI frame** runs outside SimStep on the same thread: the GameUiSystem update `0xa4fb40` calls GameUiFrame
   `0xbd0f90` through `[system+0xf60]` (registered at `0x85333d`). UI code reaches the list through UiApp `0x283f4a8`
   (`+0xd0` GameUiData, its `+0x38` the G38UiPlayData). PlayStateUi `0xc603d0` → the HUD screen dispatcher `0xbe87d0`
   → the map tab `0xc2e190` (reads count and data at `0xc2e418`, `0xc2e5c7`, `0xc2e9c0`) → the map canvas `0xc36070`.
   There, when the normal count grew past the largest it saw (`0xc36280`), `0xd76830` walks the normal, special and
   label lists; the **marker layer** `0xda4770` (called at `0xc362db`) is rebuilt only when one of the four list counts
   or the custom-pin generations (`+0x36e9f8`, `+0x36e9fc`) differ from the ones it was built from (`0xda47a4..0xda47fd`),
   and it keeps **pointers to the entries** (`0xda4a43`): positions are read from the slots each frame. Other readers
   in the UI frame: `0xd24f50` and `0xd61370` (HUD), the compass lookup `0xd3cbf0` (by entry `+8`, so Kiln's id-0 rows
   never match).

So above 60 fps most frames ran a SimStep that cleared and refilled the list without Kiln's rows, and no Post followed.
The normal count went N+k at a ticked step and N at the next, the marker layer was rebuilt each time, and Kiln's icons
were in some frames only (cykel-far's count check, N against N+2, is what this predicts). It was not a race inside a
step: the Post was right after the refill, but it skipped most of the steps. Kiln's own compass strip and world labels
do not share this: they draw from a snapshot that lasts until the next Post.

**The fix (0.2.0-dev.31.28):** kiln.markers keeps the rows its last Post wrote and writes them again after every client
SimStep returns: a kiln.hooks link on SimStep before the core's own (sigdb feature `markers.client_map_steps`), so after
the step's join and before a UI frame can read the list again. The count stays N+k, the layer's entry pointers stay on Kiln's slots while N
is stable, and a moved marker's slot is written again at every step. At a ticked step the link finds the Post's rows at
the list's end and `append_rows` writes them over in place, so they are never there twice; the same holds for a step
whose clear did not run. A ticked step without Kiln's Post (the core removes a tick subscriber that faults) drops the
kept rows, so they never outlive the Post that would move or remove them. Without the feature the rows are written at
the Post only.

### The tooltip's name (GitHub #160; client 26430625 `5d9ef2f1…`) [static]

Read 2026-11-28 from the client exe (capstone over `.pdata` and call/rip xrefs, never run), for cykel-far's request that
`MapLabel.NativeTooltip` show a marker's `Text` when the map's cursor is on it. Pinned by
`tools/sigport/tests/test_markers_map_text.py`; sigdb feature `markers.map_tooltip_text`
(`sigdb/symbols/client.d/dev31-markers-map-text.json`). All of it runs in the UI frame, on the main thread.

1. **The hover.** The map canvas `0xc36070` rebuilds its marker layer `0xda4770` when a list count changed (`0xc362db`),
   then clears the hovered entry (canvas `+0x28` and `+0x20`, `0xc36566`) and hit-tests the layer's items again
   (`0xd9ee20`, `0xc3656e`), every frame. So the hovered entry is a slot below the list's current count. Later it calls
   the **crosshair window** `0xc2eea0` ("CrosshairWindow", `0xc37b6b`) with it.
2. **The tooltip.** The crosshair window takes the entry's title and the line under it from `TooltipTexts` `0xd1df80`
   (`0xc2f4f7`) and draws **no tooltip when the title is empty** (`0xc2f4fc` to `0xc2fabc`). The title is a native text
   line (`ui/NativeTextLine` `0xb1da10` at `0xc2f74c`, the view at `rbp-0x80`), the line under it another (`0xc2fa77`).
   `TooltipTexts` starts from the name resolver (`0xd1dfb4`) and changes it for a few types only:
   - Ancient Spire (`0xa17072be` fast travel, `0x98b2d65d` locked, `mapmarker_tower_locked`): the type's own name
     ("Ancient Spire") is the title and the entry's name goes to the line under it (`0xd1e007..0xd1e060`).
   - Water Source (`0x4293eae5`, `mapmarker_playerWaterSource`): always the type's own name; the entry's name is not
     shown (`0xd1e062`).
   - A Hint-visibility or investigation (`0xafce0c5f`) entry can take its quest's text by marker id (`+8`); id 0 finds
     none (`0xd3a1f0` returns null for 0, `0xd39cc0` an empty view).
3. **The name resolver** `0xd3d350` (`void(Name* out, const MapEntry*)`, `Name` = `{ptr, u64 len, fnv64}`), in this
   order:
   1. **the entry's text view**: when `+0x58` (length) is not 0, `PlayerText(&tmp, entry + 0x50)` (`0xd3d394`), its
      result when its status byte is 0, else an empty name;
   2. the custom-pin text view (`+0x70` length not 0): `{+0x68, +0x70, +0x78}` as it is (`0xd3d3f0`);
   3. the attention marker (`0xeb250f27`) at the entity and position of the record at GameUiData `+0x14020`: the loca
      text at `+0x4d30`;
   4. byte `+0x9c` set: a name by the entity (`0xd44530`, `0xd44230`);
   5. the type (`0xd3cf90`): a custom-pin type (`isCustomMarkerType`, `+0x19`) is the loca text at `+0xaea0`
      ("Custom marker"; `0xd3d4e8`);
   6. the LocaTagComponent hash `+0x38`: 0 is an empty name (`0xd3d529`); Hint or investigation entries the quest's
      name (above), else the loca text of `+0x38`.
   The layer calls it too (four sites) and keeps the result in its items (`+0x18`), but the canvas does not draw that
   copy (`0xc34650` reads the item's flags, type and icon); the hover path calls the resolver again every frame.
4. **PlayerText** `0xd28af0` (`Result*(Result* out, const StringView* text)`, 40 call sites in 36 UI functions: the
   game's path for text players write). `0xa49b40` copies the bytes into a 1 KiB buffer (the heap beyond), through the
   platform's text filter when the game has one (UiApp `+0x10` → `+0x110`, `0x1091f30`: a virtual call; more than
   1024 bytes refused there), else as they are; then `"%k"` is formatted into the **UI's
   string buffer** (`0x11b0da0`: UiApp `+0x18`, its array at `+0x6b10`; "!!! String buffer out of memory !!!" when it
   is full) with the escape argument `0x89a9e0`: a `\` before every `\` and `<` (`0xd28b85`, `0xd28bc9`), so a text
   carries no markup. Byte by byte: UTF-8's lead and continuation bytes are never `\` or `<`. The result is that copy
   with its 64-bit FNV-1a of sign-extended bytes.
5. **The game's writers of the two views.** The append `0x302970` clears `+0x50`, `+0x58`, `+0x60` and `+0x68`,
   `+0x70`, `+0x78` of every entry it adds. `replicate_map_markers_for_ui` fills `+0x50` (view) and `+0x60` (hash) only
   from the entity's CustomPlayerString (its string id through `0xe8ecd0`; no string, no write: `0x3167d7`), the hash
   a wrapping 64-bit FNV-1a over each byte sign-extended (`0x316830`). `custom_map_markers_ui` `0x3087f0` fills
   `+0x68`/`+0x78` from the registry node's inline text (`+0x20`, length byte `+0xa0`): **the player's own pins carry
   their own names** in that second view, and an unnamed one falls to "Custom marker" (step 5 above).

So the normal list already has a per-row text field the tooltip honours first: route (a). A row's text view is its name
everywhere the game names a map entry (the tooltip, the locator lists `0xbb9b80`/`0xcf1fd0`/`0xcf2900`, the panel
`0xc2fb40`), through the same filter and escaping as a name another player wrote. What kiln.markers makes of it is
below; for modders: docs/kiln/services/markers.md, "The map tooltip".

**The tooltip text (0.2.0-dev.31.30, GitHub #160).** A marker with `MarkerMapLabel.NativeTooltip` and `markers.map_text`
on gets its text into its own entry's view: `+0x50` the record's bytes, `+0x58` their length, `+0x60` the game's hash of
them (`map_list.cpp` `map_row`, `encode_entry`); everything else in the entry is as before, and `MapLabel.None` rows are
byte for byte the rows of 31.29. `markers.map_text` is on when `markers.map` is and the sigdb feature
`markers.map_tooltip_text` resolved with the text view at `+0x50`/`+0x58`/`+0x60`; else it is off with its reason, kiln.log
says so once, and `Set` keeps refusing NativeTooltip. What that rests on:
- **Lifetime.** The view points into kiln.markers' text arena: interned once, in 64 KiB chunks that never move and are
  never freed while the process lives. A removed marker's or an old text's bytes stay valid, so a view the game still
  holds is never a dangling pointer. The game copies the bytes (PlayerText) each time it names the entry and keeps only
  its copy, in its own string buffer.
- **Encoding.** Both sides are UTF-8 bytes with a length, no terminator. Kiln's text rule (at most 128 bytes, strict
  UTF-8, no control characters) is inside PlayerText's 1 KiB buffer and the filter's 1024-byte limit; the escaping can at
  most double it. CJK goes through as bytes; the game draws it with its own font group (its default group carries Noto
  Serif SC and KR), not with Kiln's overlay fonts of 0.2.0-dev.31.24.
- **Thread.** Kiln writes the entries at the client Post and after every client SimStep (MapKeep, "The list in a frame"),
  on the main thread after the step's jobs joined; the UI frame that names the hovered entry runs on the same thread
  outside SimStep. The two never overlap.
- **No stale text.** The text, position and type of a row come from the same Post's snapshot and are written together,
  whole (the entry is cleared first). The hover is a slot below the current count, hit-tested again every frame, and the
  tooltip names it from the slot each frame (step 1). A removed marker is in no row the next Post writes; the slot it
  had is then another Kiln row (with that row's text), a game row (the append cleared the view) or beyond the count.
  Turning NativeTooltip off (or the row going off) writes the row without a view from the next Post on.
- **Game rows untouched.** Kiln writes only beyond the game's count, as before; the game's own rows get their views from
  the append (cleared) and replicate (an entity's CustomPlayerString), never from Kiln.
- **Cost.** Kiln: one 64-bit FNV over at most 128 bytes per NativeTooltip row and Post; the steps in between copy the
  kept rows as before. The game: per frame while the cursor is on the icon, one copy, filter and escape of at most 128
  bytes (what it does for any named entry).

**The layer keeps a slot's icon (0.2.0-dev.31.30).** The marker layer `0xda4770` is rebuilt only when one of
the four list counts or the custom-pin generation (`+0x36e9fc`) changed, or the map's filter and locator menus ask for
it (the writers of canvas `+0xc1b4`; the canvas constructor `0xb20760` sets it too). The rebuild looks up each entry's
type (`0xd32e90`) and keeps it in the item (`+8`); the canvas draws the item through `0xb20a40` with that kept type and
the entry's live position (`+0x10`, `+0x20`). So a slot shows the icon of the row it held at the last rebuild. Until
this review Kiln wrote its map rows best first (priority, then camera distance), so two rows of different icon types
swapped slots, and icons, whenever the camera or a followed marker changed which was nearer, while the tooltip (named
from the slot every frame) followed the row. Since 0.2.0-dev.31.30 the map's rows go into the list in a slot order
without priority or distance (source, namespace, generation, key; `select.cpp` `admit`), so a slot keeps its row while
the set of admitted rows stays the same. Still open (pre-existing, not changed): a marker set again with another icon,
or one marker replaced by another in the same Post, at the same count, keeps the old icon on an open map until the next
rebuild; the tooltip follows at once. A fix would have to make the layer rebuild (a count change or one of the game's
own triggers), which is not a small change for a 31.x patch.

### The pin colour (GitHub #162; client 26430625 `5d9ef2f1…`, data build 1287369) [static] [refl] [data]

Read 2026-11-28 from the client exe (capstone and objdump over `.pdata` and call/rip xrefs, never run) and the client's
UI bundle (`tools/kfc decode`, read only), for cykel-far's request that a Map marker's icon take one of the game's 8
custom-marker colours. Pinned by `tools/sigport/tests/test_markers_map_color.py`; sigdb feature `markers.map_pin_color`
(`sigdb/symbols/client.d/dev31-markers-map-color.json`). All of it runs in the UI frame, on the main thread.

1. **The byte.** MapEntry `+0x80` is a u8 `keen::CustomMapMarkerColorScheme` [refl]: White 0, Red 1, Green 2, Blue 3,
   Yellow 4, Purple 5, Turquoise 6, Black 7 (Count 8). The game's only writer is `custom_map_markers_ui` `0x3087f0`: for
   each registry node it writes the type (`+0x1c` to `+0x30`) and the colour (`+0x18` to `+0x80`, `0x30891e`) into the
   **custom-pin list** (`+0x396a28`), never into the normal list. The append `0x302970` does not clear `+0x80`, and
   `replicate_map_markers_for_ui` (`0x3161b0` and its slice) never writes it: in the normal list a game row's byte is
   whatever the slot held.
2. **The draw.** The map canvas's item draw `0xc34650` (called by the canvas, `0xc36a1f` and four other sites, with the
   draw item `0xb20a40` makes from a layer item: the entry at `+8`, the type the layer kept at `+0x10`) calls the pin
   draw **`0xd7a4c0`** `void(canvas, const MapEntry* entry, const ItemDraw* item)` at `0xc34dfc`. There, with the kept
   type first in the item:
   - **a custom-pin type** (`MapMarkerType.isCustomMarkerType`, type `+0x19`, `0xd7a5fb`) reads the entry's byte
     (`movzx edx, byte [r14+0x80]`, `0xd7a619`) and looks it up in the UI bundle's colour schemes: UiApp `0x283f4a8`
     `+0xc8` is the `FbUiBundle`, its `menu.map.customMarkers.colors` at `+0xef70` (`0xea10 + 0x3b0 + 0x1b0`), 8 rows of
     20 bytes (`FbUiCustomMarkerColorScheme {colorSchemeType u8 +0, baseColor UiColor +4, iconColor UiColor +0xc}`), a
     linear search by `colorSchemeType` (`0xd7a683`: compare, stride `0x14`, 8 rows). The pin's base (the bundle's
     `markerBase` texture, `+0xf010`) is drawn in `baseColor` (`0xd7a6f3`), the type's icon over it in `iconColor`
     (`0xd7a74c`, its alpha scaled by the item's fade). **A byte not in the table** draws a black base (`0xff000000`,
     `0xd7a62a`) under a white or the bundle's `+0xef60` icon colour.
   - **any other type** jumps to `0xd7a7ff` and never reads the byte: it is drawn in its own colours (white, the
     type's `minimizedColor`) as before. No other access to a map entry's `+0x80` exists in the
     function (`0xd7a4c0`..`0xd7ae91`, seven unwind chunks); a scan of every byte read at `+0x80` in the UI code found no
     other reader of a map entry's byte (the compass `0xbe34c0` finds entries by marker id, which never matches Kiln's id-0
     rows).
3. **What the layer caches.** The type, at its rebuild (the slot's icon, "The layer keeps a slot's icon" above); **not
   the colour**: the draw reads `+0x80` through the entry pointer from the slot every frame. A new colour in a slot shows
   the next frame; a slot whose kept type is not a custom-pin type shows no colour until the next rebuild.
4. **The palette** [data]. `FbUiBundle` `46e14df6-fb8f-4f66-9463-e23b9e19e48e` (the client's only one), field
   `menu.map.customMarkers.colors`, as the game draws it (`keen::Color` is `0xAABBGGRR`: red in the low byte; every
   intensity 1.0). The custom-marker window `0xb84d00` uses the same table; cykel-far's list of the picker's colours has
   the table's order:

   | Row | Scheme (byte) | Looks | Base (sRGB) | Icon (sRGB) | Rgba for it (0xRRGGBBAA) |
   |---|---|---|---|---|---|
   | 0 | White (0) | white | `#E7E7E7` | `#444444` | `0xE7E7E7FF` |
   | 1 | Green (2) | green | `#8EAF7F` | `#2F4B24` | `0x8EAF7FFF` |
   | 2 | Red (1) | pink | `#F2C4C4` | `#532828` | `0xF2C4C4FF` |
   | 3 | Blue (3) | lavender | `#C6CAF5` | `#222543` | `0xC6CAF5FF` |
   | 4 | Yellow (4) | gold | `#9A732B` | `#F7E1C8` | `0x9A732BFF` |
   | 5 | Purple (5) | purple | `#6E4B86` | `#DCC7E2` | `0x6E4B86FF` |
   | 6 | Turquoise (6) | teal | `#4B8683` | `#BDF2EF` | `0x4B8683FF` |
   | 7 | Black (7) | grey | `#57575B` | `#C3C3CA` | `0x57575BFF` |

   The same bundle holds the map's own player colours (`currentPlayerColor` `#FF5E41`, `otherPlayerColor` `#97DEA0`,
   `npcColor` `#6AABEC`), which are not the pins'.
5. **Which types.** 10 of the registry's 49 types are custom-pin types (`isCustomMarkerType`, Kiln's catalog flag
   `KILN_MARKER_ICON_CUSTOM`, 16: `icon_chest`, `icon_combat` and the other `icon_*` pins); no world template's
   MapMarker uses one [data], so the normal list's game rows never take the colour path and their stale `+0x80` bytes
   are never read.

So the colour of a map icon is one byte of the entry, honoured for the custom-pin types only. What kiln.markers makes of
it is below; for modders: docs/kiln/services/markers.md, "Map colours".

**The pin colour (0.2.0-dev.31.32, GitHub #162).** No new API: with `markers.map_color` on, a Map row's existing `Rgba`
becomes the scheme byte of the nearest base colour above (CIELAB, CIE76, sRGB with the D65 white; alpha ignored; a tie
takes the earlier row; `map_list.cpp` `nearest_pin_color`), written at `+0x80` of its own entry (`encode_entry`).
`markers.map_color` is on when `markers.map` is and the sigdb feature `markers.map_pin_color` resolved with the byte at
`+0x80`, apart from every other field Kiln writes, and 8 schemes; else it is off with its reason, kiln.log says so once,
and the byte stays 0. What that rests on:
- **Default and off.** White (`0xFFFFFFFF`, the default) is scheme 0, and the colour off writes nothing: either way the
  entry is byte for byte the one of 0.2.0-dev.31.31 (Kiln clears the whole entry first, so its byte was always 0, White).
- **Kiln's rows only.** The byte is written in Kiln's own entries beyond the game's count, with the rest of the row, at the
  client Post and after every client SimStep (MapKeep, "The list in a frame"), on the main thread outside the UI frame.
  The game's rows keep their bytes; a game row that later takes one of Kiln's old slots keeps Kiln's old byte, which its
  (non-custom) type never reads. One exception, the known icon issue above: when the game's count grows by as many rows
  as Kiln's shrinks in the same step, the layer does not rebuild, so a slot it kept with one of Kiln's custom-pin types
  draws that pin, in Kiln's old colour, at the game row's position until the next rebuild. The byte is one of the 8
  either way (Kiln never writes another), so no pin is ever drawn on the black base.
- **Only the custom-pin types show it.** The draw reads the byte for a custom-pin type only, so the colour shows on the
  10 `icon_*` types and nowhere else; on the others the byte is written and ignored.
- **No stale colour.** The colour is read from the slot every frame, so a new `Rgba` shows at the next Post. The icon
  type is the layer's kept one (the known issue above): a marker set again from another type to a custom-pin type, at
  the same count, draws without the colour until the next rebuild.
- **Cost.** Kiln: one sRGB-to-CIELAB conversion and 8 distances per Map row and Post (the palette's Lab values are
  computed once). The game: none beyond what it does for a player's pin.

### Compass, projection and names [static] [refl]

`void doHudCompass(const void* buildInput)` C `0xbe34c0`, sole caller `0xbe510f` in `0xbe4f40`, does not draw all
map entries. Selected-marker loop calls `const MapEntry* lookup(u32 markerLocaId)` C `0xd3cbf0`, searching normal/
special/label lists by **entry+8**; ID 0 returns null. It also requires that ID in a selected-u32 set whose producer
is not mapped, skips horizontal distance<40 m and keeps at most 16 bearings. Thus the ID-0 injection is unreachable
through native compass; moving it farther is not a meaningful test. Player waypoints use a separate player loop.

`bool worldToUi(UiState*,out16*,view,projection,const float point[3],const Margins*)` C `0xa52450`, caller
`0xcf23be`: state viewport pointer `+0x10`, view/projection at UiPlayData `+0x1d20/+0x1d60`. Output x/y floats
`+0/+4`, visible/clamped bytes `+8/+9`, angle float `+0xc`; margins four floats plus enabled byte `+0x10` (20 B).
Point is float XYZ, not fixed-point. MapCanvasDraw C `0xd7c690` is `void(UiScope*,const void* view)`; full ownership/
clip ABI is unqualified. FogSample S `0xa484b0` / C `0x1222180` returns out80 from `(out,fogQuery,const s64 XYZ[3])`:
**Shroud weights, not map exploration**. showAboveFogOfWar is type `+0x40`; explored-mask reader remains unmapped.

Boss programs `boss_display` S `0x891c0` / C `0x277310`, `boss_health_bar_display` S `0xc13c0` / C `0x2d5420`,
all `void(ProgramContext*)`. BossDisplay 16 B: queryId `+0`, entityId `+4`, visible/engaged `+8/+9`, locaId `+0xc`;
BossHealthBar 20 B: loca GUID `+0`, distance float `+0x10`. Client health copier `0x30bd70` assigns health-row `+8`
name only for selected visible boss. Boss name is recomputed each program run. Cached widget draw `0xb6d5b0` uses
0x300-byte entries/count byte `+0xc000`; entry renderer `0xba7230` consumes text view `+0x1a0/+0x1a8/+0x1b0`.
CustomPlayerString is **u64 ID**, not text pointer; lookup C `0xe8ecd0` returns status/ptr/len at `+0/+8/+0x10`
(status 0 hit, 0x1f miss). These paths do not establish arbitrary NPC rename or text synchronization to vanilla.

### Vanilla results and bounds [seen], remaining distinctions

Session 4: actual server-written waypoint appeared as a vanilla compass diamond at 304–321 m. Exact component
readback matched; restoration was not logged, and the map well/root icon was ambiguous. The three server program
hooks also ran [lab], waypoint/boss selection on workers, boss-health on world thread; never assume arbitrary program
detours own Pre/Post or fabricate their contexts.

Session 5: **new** shipped HintMarker_Castle (`a0e7c47e-4c75-4653-88c8-92a7e1da275a`) at (3800,905,1100)
produced a new vanilla red crossed-swords camp icon and destroy removed it. No waypoint was written; nearest shipped
marker was 154.59 m away. Basic known-template map appearance/removal is proved; global range, all-peer/per-player
control and spawned-marker compass inclusion are not. Unknown cloned templates still require client data.

[data] Dedicated archives contain **zero** MapMarkerRegistryResource/UiTextureResource assets; the client has
49 type rows, 43 non-null icon images (six fast-travel). Do not bootstrap server icon metadata by traversing nonexistent
server UI resources. Full scratch signatures, catalog, explicit-world entity-incarnation watcher and protocol designs
remain in dossier chapter 04; no native persistent-pin API is implied here.

### World-aware anchor identity (same dev.28 builds) [static] [lab] [refl]

GetComponent S `0x64ed50` / C `0x9b2ec0` takes **World**, not Storage; copy CurrentTransform 56 B on server or
RenderTransform 176 B first pose on client in the owning world's completed Post. The public server-bound wrapper
is not a joined-client reader. CreateEntity S `0x623ce0` / C `0x987e50` reconstructs as
`u32(Storage*,u32 requestedId,const SpawnRequest*,const void* mask)`: zero id allocates, nonzero requests exact id;
return zero refuses. Observer hooks forward opaque request/mask unchanged, not fabricate spawn calls.
Dedicated probe destroyed/recreated **the same id without SpawnTime**, proving that field is not a unique incarnation.

Client network-create call C **`0x961d07`** reaches template helper `0x987910`, not the canonical immediate-create
path in the bounded traced graph. At this MID, entity/parent are u32 `[RBP+0x3cb0]/[RBP+0x3cc0]`; read-only
observation must coexist with the unknown-template guard, including skipped creates. A watcher relying only on
canonical CreateEntity can miss this reuse. Runtime client watcher coverage was not proved; lifecycle reuse and
serial/handle designs are in chapter 04, not an engine-owned generation-field claim.

## 8. The map screen: view, cursor and context menu (GitHub issue 154; client 26430625, static only)

C `5d9ef2f1…`. Capstone and Ghidra 12 headless decompiles (no auto-analysis) of a copied exe; nothing of it was run.
Kiln's use: `native/core/src/services/ui_map.cpp` (kiln.map, `sigdb/symbols/client.d/map-view.json`, anchors in
`native/core/tests/map_view_sigdb_test.py`) and Kiln.Map. EMF 0.6.9 (MIT, `src/core/marker_capture.cpp`,
`map_click.cpp`) reads the same two rectangles live through its HUD editor's hook on every `UiScopeOpen`; Kiln reads them
at two cold sites instead **[dis] [emf]**.

### The chain **[dis] [decomp]**
- The in-game menu (`0xbe87d0`) calls the map menu `0xc2e190` (once, `0xbe93d5`): "mapRoot", "[GameUi] Map Menu opened".
  Its state blocks live in the UI's hash-keyed store: the **map screen** (key `0x5fdfdfa7d03d1b65`, 0x58318 bytes) and
  the **view block** (key `0x5fd5fba7d034f674`, 0x270 bytes; the screen's `+8` points at it).
- `UiScopeOpen` `0xa3cb10(scope, {name, len, fnv64})`: `scope[0]` = the UI's context (`[[UiGlobal] + 0x18]`, the object
  whose open-node stacks at `+0x4690` / `+0x4cb8` the node finder walks and the scope's close `0xa40080` pops through
  `0x11c28d0`; not a node: corrected in the kiln#184 review, all four clients), `scope+8` = the node `0x11c4c60` finds or makes for the
  name's hash (it lives from frame to frame) as a child of the open node; `UiNodeRect` `0x11b67d0` is `node+0x114`, the
  laid-out `{x, y, w, h}` in UI units of the frame before.
- The map menu opens **"MapCenteringFrame"** at `rsp+0x58` (`0xc2eca8`), places it at the view's `+0x1f0/+0x1f4`, then
  calls **MapCanvas** `0xc36070(mapScreen*)` (`0xc2ece9`, its only caller) and closes the frame (`0xc2ecf3`). Its
  rectangle is where the map shows: Kiln's mid `ui/MapCenteringOpen` (`0xc2ecad`, right after the open) reads it.
- MapCanvas opens "mouseZoomPivot" (placed at the view's `+0x18c/+0x190`) and inside it **"mapScaled"**: placed at minus
  the pan (`+0x1f8/+0x1fc`), sized `zoom * size` (`+0x10 * +0x38`, `+0x10 * +0x3c`), then calls **MapCanvasDraw**
  `0xd7c690(scope*, view*)` with that scope (`0xc36410`, its only caller). So the previous frame's rectangle of mapScaled
  is the whole world: x from 0 at its left edge to `size.x` metres at its right, z from 0 at its bottom to `size.z` at
  its top. Kiln's raw link on MapCanvasDraw reads the node rect and the view block.

### The view block (0x270 bytes) **[decomp]**
| Offset | Field |
|---|---|
| `+0x10` | zoom: UI units per metre (interpolated between zoom steps; `+0x238` the target) |
| `+0x20/+0x24` | the gamepad cursor on the map (metres, y down), used while the pad drives the UI (`0xa4dc00`) |
| `+0x28/+0x2c` | the mouse cursor on the map (metres, y down) |
| `+0x38/+0x3c` | the map's size in metres (from G38UiPlayData `+0x36e9d0/+0x36e9d4`; the map menu returns at once while either is 0) |
| `+0x40…`, count byte `+0x54` | zoom steps; `+0x58` = the fit scale (a constant / min(size)); the step index at `*(+0x258)` |
| `+0x18c/+0x190` | the zoom pivot (mouseZoomPivot's place) |
| `+0x1f0/+0x1f4` | MapCenteringFrame's place; `+0x1f8/+0x1fc` the pan |

The map screen's `+0x48/+0x50/+0x58` is the world point under the cursor as the game keeps it, signed 32.32 metres:
`x = cursor.x * 2^32`, `z = (cursor.y - size.z) * -1 * 2^32` (MapCanvas `0xc36497`; zero while the cursor is off the map).
On close the map menu stores the view's `+0x20/+0x24` back into the play UI block (`+0x31f40`), the centre it reopens at.

### The game's own context menu: the "(Waypoint)" menu and a marker's menu **[decomp] [owner's client]**
Corrected in the dev.32 review (2026-11-27), after the owner's screenshot from a real client: a plain right-click on empty
map, in the in-game menu's WORLD tab, opens a popup titled "(Waypoint)" with three buttons, **Send Ping**, **Create
Marker** and **Set Waypoint**. The lane's first reading ("the game opens no menu at all on plain ground") was wrong: the
ground is the map screen's own **free target** at `+0x38`, and the game opens its ContextActions for it.

- The map screen's `+0xf8` is its open sub-menu: 0 None, 1 MarkerLocator, 2 MarkerTypeFilter, 3 **ContextActions**,
  4 CustomMarker ("[GameUi] Map: Open %k", `0xd51080`).
- A **target** is a record: `[0]` an id, `+0x10/+0x18/+0x20` its position (signed 32.32 metres), `+0x30` its type hash,
  `+0x34`, `+0x9c` flags. The screen's `+0x28` is the hovered target, `+0x38` the free target (type `0xeb250f27`; its
  position is the world point under the cursor, written by MapCanvas `0xc364c2` while no context target is set), and
  `+0x542e8` the **context target**: while it is set the map's input handler `0xc2fb40` builds and draws ContextActions
  for it (sub-menu 3, `0xc2fde5`), and a choice or a click outside clears it again (`0xc30970`).
- **What sets the context target** (every write to `+0x542e8` in `.text`): a marker's button (`0xc34650`, MapCanvas's per
  target widget: its `0xa471b0(widget, &state, 1, …)` click, `0xc356c5`), the input handler's controller path
  (`0xc30780`: `0xa4dc00` is true while a controller drives the UI, input action 0 then targets the hovered target or the
  free one), and input action 0x4f with nothing hovered (`0xc3011a`). On empty map with the mouse, the canvas's second
  button (`0xd4f390`: `0xa47170(scope, …, 2, …)` clicked without a drag) answers 5 from `0xd4e6f0`, and the input handler
  then places the free target at the cursor (`+0x48/+0x50/+0x58`) and hovers it (`+0x28 = +0x38`, `0xc2fef9`); the
  menu that opens is the free target's. Which mouse button each of the UI's indices 1 and 2 is, and the frame order on
  the way to the open, were not proven statically; the owner's client shows the open on one plain right-click.
- **The entries** (`0xd1dc50(list, screen, target)`, at most 16 input-action descriptors of 0x48 bytes): 0x50 for every
  target but the player's own: **Send Ping** (its handler queues event 0x47 with the target's position, `0xc30297`);
  0x4a for the free target type only: **Create Marker** (opens CustomMarker, sub-menu 4); 0x4f unless the free target
  is empty: **Set Waypoint** (its label is the UI text at `+0x2430`, `+0x2450` when the target is the current waypoint,
  `+0x2440` for a marker; the exe's text keys `mapSetWaypoint`, `mapRemoveWaypoint` and `mapSetAsWaypoint` are in the
  same table, `0x16c9330`); 0x4b for a custom marker (edit or remove); 0x4c for target types the type table marks; 0x4d
  for three target types (a travel action: `FastTravel`). So the free target gets exactly the three buttons of the
  screenshot. The title comes from `0xd1df80(target, …)`; for the free target it is most likely the text key
  `freeWaypointLabel` (`0x1c8a828`), not traced.
- A chosen entry is the game's input action of that id; the menu is drawn through `0xb7bab0` ("ContextMenuWindow", the
  window the inventory's item menu shares, PopupWindowBegin `0xb1c880`).
- **The mouse input it rides on:** the UI's buttons read the mouse through its input state (`0xa47170`/`0xa471b0` →
  `0x11b7160`), which is fed from the game window's mouse messages. Kiln's kiln.ui.input sees those messages first and
  can keep a press, and its release, from the game (an owning listener, kiln_ui_input.h). A right press the game never
  sees is no click, so no menu opens. The mask `0xd4f390` passes to `0xa47170` (bits 0, 3, 4, 6) was not decoded:
  whether the game opens its menu with Ctrl, Shift or Alt held is for a client to show.
- Correction: docs/re/game-ui.md called `0xcc0b20` "the map's context menu". That address is inside the Social menu
  (`0xcbe6d0`, "SocialMenuBase", the players list): its ContextMenuWindow is the player list's menu, not the map's.

### What Kiln builds on it (kiln.map v1, Kiln.Map)
- **The view:** the two rectangles, the zoom, the size, the mouse cursor, and the UI system's viewport and pixels per unit
  (the slot mapping, game-ui.md "Inventory slots"), published after each UI frame; a frame that did not draw the map
  publishes "closed". Screen-to-world: `x = (u - map.x) / map.w * size.x`, `z = (1 - (v - map.y) / map.h) * size.z`.
- **The menu: a Kiln popup at the cursor, not rows in the game's ContextActions.** The game's entries are input
  actions with fixed ids that its own handler checks; a mod's entry has none. Rows in that menu would need a mid inside
  the shared `0xb7bab0` (also the backpack's and the chest's item menu) scoped by return address, and native entry rows
  as kiln.ui.chest draws them; their look, focus and activation could not be checked without a game client. Kiln's own
  popup needs no game state and is tested on the host.
- **The game's menu stays the game's (owner, 11-27):** Kiln takes a right-click from it only where a mod asked: a
  cancelled `MapGameMenu.Opening`, or `MapGameMenu.Rebind` to another trigger (Shift+right-click in the sample). That is a
  decision at the press in Kiln's listener; nothing of the game is hooked or written for it. Kiln's popup takes a plain
  right-click only where the game does not get it.
- **Not read:** the explored-map (fog) mask, the sub-menu byte. A later minimap, fog or canvas reads more of this block;
  nothing in v1 has to change for that. The game's own marker under the cursor is read since 0.2.0-dev.32.12 (section 10).

## 9. Closing, opening and the menu's tabs (GitHub issue 178; clients 26430625, 27054636, 27063612, static only)

C `5d9ef2f1…` / `9dc2f50d…` / `20f1d447…`, RVAs in that order. Capstone over each exe read as a file; nothing of it was run.
Kiln's use: kiln.map v2 (`native/core/src/services/ui_map.cpp`, `sigdb/symbols/client.d/map-control.json`), Kiln.Map's
`Map.State`, `Map.Close`, `Map.Open`, `Map.SwitchTab`, `Map.CenterOn`. Proofs: `native/core/tests/map_control_sigdb_test.py`
(162 checks on the three exes).

### One menu draws both maps **[dis]**
- The **HUD menu** `0xbe87d0` / `0xbf2f60` / `0xbf2f00` (window "HudMenuStateHolder"; four callers, PlayStateUi's among them)
  draws every *tabbed* HUD screen: `0xd65cb0(type)` is true for keen::HudScreenType 4..10 and 44 (InGameMenu, Map, Journal,
  Character, PlayerCrafting, Backpack, SkillTree, Social). Its tab is a u64 in GameUiData (`+0x31e88` / `+0x323f0`): the
  menu switches on it (`movzx eax, byte [rcx]; cmp eax, 6; ja`, a jump table) and **tab 1 calls the map menu** `0xc2e190` /
  `0xc3b1a0` / `0xc3b130` (its only caller), which draws the map (section 8). When the menu's state block is new, the HUD
  type picks the tab (Map 1, Journal 2, PlayerCrafting 3, Backpack 4, Character 5, SkillTree 6, Social 0; InGameMenu keeps
  the last tab). So the **map key's map** is HUD Map and the **map tab** is any other tabbed HUD on tab 1: the same code.
  Runtime (section 2 of game-ui.md): the tabbed menu stays HUD 4 on every tab, the map key opens HUD 5.
- **Tab keys** `0xbea2f0` / `0xbf4b00` / `0xbf4aa0` (one caller, the menu; not while a pad drives the UI): per tab key
  input action, `mov ecx, <tab>`: Backpack 4, Character 5, Crafting 3, Journal 2, Map 1, SkillTree 6 (none 7); Social is
  `xor ebx, ebx` behind play `+0x464162` / `+0x467732`. The tab already shown answers true (the menu closes: M on the map
  closes it); another tab is written to GameUiData's tab (`mov [rdi], rbx`, "Open/Close Character Screen Tab" logged for
  the character tab). **The game's tab switch is that write**; there is no tab function.

### The game's own close **[dis]**
- At the end of the menu's frame: `bl = backPressed(scope, input, 0)` (`0xbea110`, one caller; inlined in the newer
  builds: the UI's cancel action 0x10 through `0xda6830` / `0xdbff50`, consumed) when the tab's content returned 0 (a map
  sub-menu open returns 2: Escape closes the sub-menu first), then `bl |= tabKeys(scope)` when the menu is a tabbed
  screen and no pad drives the UI, then **`test bl, bl`** (`0xbe9ed6` / `0xbf48d8` / `0xbf4878`).
- Set: the menu's state `{+8 shown = 0, +9 closing = 1}` (`mov word [r14 | r15 + 8], 0x100`), `+0` = now, the menu's close
  sound, `0xd9a3f0`. Later frames fade the menu (it still draws and takes input); at the fade's end (`0x8a2930`)
  `toggleHudScreen(UiApp, play+0x1cd9 return screen, else InGame)` and, while the HUD is still a menu, a reset of the menu's
  UI state (GameUiData `+0x31ec8` = 1, `+0x31f08` = 0, `+0x32cc0`.. `+0x32e20`).
- `toggleHudScreen` `0xd74850` / `0xd8dca0` / `0xd8db90` appends `{1, type}` to the UI's command list (`*(GameUiData +
  0x33ce0)`, "[GameUi] toggleHudScreen to %k"); the app applies it after the frame (`0x85c7f0` case 1): with a client world
  an OpenHudScreenEvent {player, play `+0x2c50`, type} for the player-UI program, which calls the HUD setter; without one
  the setter `0x1221d00` (`play+0x1cd8` current, `+0x1cd9` return screen) directly. A bare toggle skips the menu's own
  close (state, sound, fade, reset): the "additional UI-state updates" of the report.
- The map key in a world: the client's key program `0x2489b0` calls the setter (play, Map) for its input action; UI paths
  use toggleHudScreen (83 callers; the pause menu's Resume = toggleHudScreen(InGame)).

### What Kiln does with it
- **Close**: a mid at `test bl, bl` sets `bl = 1` for one frame (the frame must draw the map, and no mouse button be held):
  the game runs everything above. When the game set it itself that frame (the player's Escape), Kiln sets nothing.
  Window: `test, je, mov rcx [rip], lea` (18 bytes), whole instructions, nothing in the menu branches into it.
- **Tabs**: a mid at the tab read (`rcx` = the tab) reads it and makes a requested switch first (the tab keys' write);
  window `movzx, cmp, ja rel32, lea rip` (19 bytes).
- **Open**: `toggleHudScreen(*UiApp, Map | InGameMenu)` from GameUiFrame's insertion point (ui.confirm's mid site, UiApp
  published), only from the InGame HUD; HudScreenType values by name from kiln.types.

### Centre and zoom (map-178-center) **[dis] [decomp]**
Ghidra 12 headless decompiles (no auto-analysis) and Capstone of copies of the three exes; nothing was run. Proofs:
`native/core/tests/map_control_sigdb_test.py` section 7 (each build).
- **The view's centre differs by build.** 26430625's view update `0xd950a0` pans from `+0x1b0` (the centre in the map's
  metres, y down; the pan `+0x1f8 = zoom * +0x1b0`), with `+0x20` the pad cursor and `+0x30` a base; the newer builds'
  `0xdae6e0` / `0xdae5d0` pan from `+0x20` (`+0x1d0 = zoom * +0x20`). Both glide `+0x20 = +0x30 + offset * (1 - t)` from a
  time at `+0x1a0` (650 ms), animate the centre from `+0x1a8` during a zoom, and clamp it to `0..size`. The zoom pivot
  (mouseZoomPivot's place: `+0x18c` / `+0x188`) shifts what the frame's middle shows by `pivot / zoom`.
- **The map's own focus** `0xd91440` / `0xdaab40` / `0xdaaa30` `(view, const float2* point, bool cursor)` hides that: unless a
  pad drives the UI it calls the recentre leaf `0xb377b0` / `0xb3e140` / `0xb3e0e0` (centre = `+0x20 - pivot / zoom`, written
  to every centre field of the build: `+0x20`, `+0x30`, `+0x1a8` and on 26430625 `+0x1b0`; pivot 0), makes the centre
  fields agree, sets the glide's offset (old centre - point) and base `+0x30 = point` (and the cursor `+0x28` when
  `cursor`), and stamps `+0x1a0` with the UI time. Its callers: the map's input handler `0xc2fb40` / `0xc3cb30` /
  `0xc3cac0` (a marker's locate, twice), the marker buttons, MapCanvas on 26430625, and screens with map widgets. Every
  caller builds the point as `(x / size.x * size.x, (1 - z / size.z) * size.z)`, the map's metres, y down. The map
  menu's centring at open (`0xc2e6d2` / `0xc3b6c4`: from a pending marker request, the newest entry of a list in the play
  data, an entity of the play data when play `+0x741` / `+0x749` is set, else the stored centre GameUiData `+0x31f40` /
  `+0x324b0`; those sources were not traced further) writes the same fields directly.
- **Zoom steps.** The scales are floats at the view's `+0x40` (count byte `+0x54`, room for 5; `+0x58` the fit, 2048 /
  min(size)); the zoom is `scale * fit` UI units per metre. The zoom buttons `0xd51ff0` / `0xd6aec0` / `0xd6ad70` (UI input
  actions 0x12 and 0x13, called by the canvas input `0xd4e6f0` / `0xd67580` / `0xd67430`) do nothing with fewer than 2
  scales; while the wheel's free zoom runs (mode byte `+0x250` / `+0x228` = 0) they keep the index nearest the zoom; a
  press steps the u64 behind the pointer at `+0x258` / `+0x230` (GameUiData `+0x31f38` / `+0x324a8`: kept for the next
  opening) by one within `0..count - 1`, sets the mode to 1, and starts the animation: `+0x8` = now, `+0x238` / `+0x210` =
  the zoom. At the ends it bumps (`+0x240` / `+0x248` and `+0x218` / `+0x220`; on 26430625 x1.05 at index 0, x0.98 at the
  last: index 0 is the closest when the scales run down, which the game data decides). The view update then animates the zoom to
  `scale[min(index, count - 1)] * fit` over 650 ms (900 ms on the opening frame).
- **What Kiln does with it** (`Map.CenterOn`): in its MapCanvasDraw link, after the game drew the map (inside MapCanvas,
  where the game's own marker buttons call the focus), it calls the focus with the position kept on the map, as the
  game's callers build the point, `cursor` false. With a zoom step it orders the scales (Kiln's 0: the smallest, the
  widest view), and makes the buttons' writes: the index, mode 1, `+0x8` = the time the focus just stamped, the
  animation's start = the zoom. Nothing else is written; the game glides, clamps and zooms itself. Features `map.center`
  (the focus and its time field) and `map.zoom` (the zoom's fields), each with its measured-build qualification.

### Not proven without a game client
The close's fade length and whether a press during the fade acts on the map; that the toggle from GameUiFrame's insertion
point lands in the same frame order as the game's own; the pad's B with Kiln's close; HUD Map vs InGameMenu's look; that
the glide and a zoom step look as a marker's locate and a zoom button press do; which way the game data orders the scales
(Kiln does not depend on it).

## 10. The marker under the cursor (0.2.0-dev.32.12, lane ge-map-bits; clients 26430625, 27054636, 27063612, static only)

C `5d9ef2f1…` / `9dc2f50d…` / `20f1d447…`, RVAs in that order. Capstone over each exe read as a file; nothing of it was
run. Kiln's use: kiln.map's hover read (`native/core/src/services/ui_map.cpp`, `sigdb/symbols/client.d/map-hover.json`,
feature `map.hover`), Kiln.Map's `MapView.GameMarker`. Proofs: `native/core/tests/map_hover_sigdb_test.py` (18 checks per
exe). Greeneye's gap row 5 (Embervale Teleport's pin-height landing); GreeneyeDS's The Worst Map Mod (MIT) reads the same
hovered marker (its `MarkerTitleTextHook` and `MapHoveredIcon` export: position with height, 0 for y <= 0).

### The hover **[dis]**
- **MapCanvas** `0xc36070` / `0xc43340` / `0xc432d0` (`rcx` = the map screen, kept in `rbx`; the one caller of
  ui/MapCanvasDraw) draws the map, then clears the screen's **tooltip entry** `+0x28` and **hovered entry** `+0x20`
  (`mov [rbx+0x28], rsi; mov [rbx+0x20], rsi`, `rsi` 0: `0xc36566` / `0xc43836` / `0xc437c6`) and calls the map's **hit
  test** `0xd9ee20` (equivalents in the newer builds) with `rcx = rbx`. The hit test walks the marker layer's items (each
  a pointer to a MapEntry of the list, section 7), the special list and the attention record at GameUiData `+0x14020`,
  reads each entry's x at `+0x10` and z at `+0x20` (32.32 fixed point), and writes the nearest under the cursor to
  `[rbx+0x20]`.
- **The icon pass** `0xc34650` / `0xc418c0` / `0xc41850` (MapCanvas calls it five times, once per layer, `r13` = the
  screen) compares each entry it draws with `[r13+0x20]` and writes the one it drew hovered to `[r13+0x28]`.
- **The crosshair window** `0xc2eea0` (called with `rcx = rbx`, `0xc37b6b`; section 7's hover card) reads `[rsi+0x28]`
  first: the entry the game's hover card names.
- **The name** (section 7, "The tooltip's name"): the name resolver's last step tests the entry's loca tag (`dword
  +0x38`) for 0 and passes it as `edx` to the loca lookup (`0xd3d529` / `0xd55b49` / `0xd559f9`).

### What Kiln does with it
- `ui/MapHoverTest` remains a static evidence anchor for the clear and hit test, not an installed hook. The installed
  mid is `ui/MapHoverRead`, the crosshair window's function entry (`0xc2eea0` / `0xc3be90` / `0xc3be20`). Its caller
  passes the live screen in `rcx`. The first three instructions (`mov rax, rsp; push rbp; push rbx`) total 5 bytes;
  the long-jump window is also whole position-independent prologue instructions, with no branch into it. The static
  test proves the unique pattern, caller/register provenance, tooltip read and both relocation windows on all three builds.
- At that mid, before the game's own use: `[screen + map/screen.tooltip]`, and when it is not null the entry's x, y, z
  (`markers/entry.position`, `markers/entry.z`), type (`markers/entry.type`), marker id (`markers/entry.tag`) and loca tag
  (`map/entry.loca`), each a fault-safe read. No entry index is computed or walked: the game's tooltip selects a normal
  or special list entry or the attention record. No text pointer is read; only a loca tag goes to Kiln's existing text
  service. Type 0 or a position outside Kiln's marker bounds (x, z in [-1000, 12000], y in [-1000, 5000]) drops the hover.
  The collector retains only copied numbers and their client session until publication; a session change discards them.
  Closing the map or retiring/reusing a screen/list later in the frame cannot cause a post-frame pointer read. The fields
  are measured per build (the same on all three); feature `map.hover` is qualified for the three SHAs only.
- Kiln's own map rows have zero marker id and loca tag (`encode_entry` clears them). Kiln.Map deduplicates only an
  anonymous entry with a Kiln row's icon within a 0.5 m x/z radius; nonzero game ids/tags are never hidden. Anonymous
  game entries in that radius remain ambiguous.

### Not proven without a game client
That the tooltip entry is set in every frame the hover card shows (a pad-driven map has no mouse hover); that the
attention record and the special list's entries carry the same fields as the list's (they share the MapEntry shape in the
hit test, which reads the same offsets); the height the game keeps for each marker kind (a pin set on the map may keep 0).
## 11. The explored map, zoom steps and hidden markers (0.2.0-dev.32.13, lane gel-native-map; clients 26430625, 27054636, 27063612, static only)

Guided by Worst Map (GreeneyeDS, `worst-map-mod-enshrouded`, MIT): its fog reader (`IsPositionExploredByCharacter`), its
reveal and range hook on the discover (`FogRevealHook`), its zoom-step window (`ApplyMapZoomSteps`) and its patch of the
marker list's fill (patch site 1). Kiln read the same places again on the three measured clients and pinned each one in
`sigdb/symbols/client.d/map-native.json`; `native/core/tests/map_native_sigdb_test.py` checks them on every build. No
running client was used.

### The explored map **[dis]**
- The object is the client world's ECS system data `FogOfWar` (docs/re/creative-mode-146.md Part 3 section 1): the map's
  size in metres (`map/fog.depth`: the north extent, a float), the tile counts (`map/fog.tiles`, two u32) and the texel
  block (`map/fog.texels`, a pointer). Kiln reads these offsets from `FogDiscover`'s own code per build (`@map/FogDiscover.head`:
  the loads of the tile counts and the depth; `@map/FogDiscover.tile`: the tile index, `edge_shift` and `tile_shift`, the
  block load), not from compiled-in values; all three builds measure 8, 4, 5, 10, 0x18.
- A tile is `2^edge_shift` (32) texels a side, `2^tile_shift` (1 KiB) bytes, one byte a texel (0 unexplored .. 255,
  painted with soft edges), tiles row by row. The texel's side is `1 / map/FogTexelScale` metres (the discover's own
  `0.125` in `.rdata`: 8 m). Texel column = `x / 8`, row = `(depth - z) / 8`: row 0 is the north edge.
- `FogDiscover(FogOfWar*, const float2* xz, float range)` has one caller, the `fog_of_war` system, once a client step for
  the local player; `range` is a diameter. Tiles once painted stay painted and the client saves them with the character
  ("[fog_of_war]" log lines): **the explored map is the player's progress, on the client only**; a dedicated server has
  no `FogOfWar`.
- What Kiln does with it (`MapFog`): reads the header at kiln.ui's UI tick and copies tiles on the main thread under
  guards; for a reveal and the range, a raw link (innermost) on `FogDiscover` scales the range and, after the game's own
  call, calls the game's discover once more on the same object for one queued disc (range = 2 x radius). The game marks,
  uploads and saves the tiles; Kiln writes nothing into `FogOfWar`.

### Zoom steps **[dis]**
- The map's view block (section 9) holds the zoom scales (`map/view.steps`, f32), their count (`map/view.step_count`, a
  byte; room for 5 scales on the measured builds) and the index behind a pointer (`map/view.zoom_index`). The game's own
  scales are 16, 8, 4, 2 (the list runs down).
- What Kiln does with it (`Map.SetZoomSteps`): in its MapCanvasDraw link it keeps the game's own scales, writes a window
  of the mod's list into the steps in the game's order with the count, and slides the window by one when the index
  reaches its first or last step and the list has more, moving the index with it so the zoom stays (Worst Map's sliding
  window). The game's scales and count go back when the list goes.

### Hidden markers **[dis]**
- `replicate_map_markers_for_ui` fills the map's normal list from the client's markers. For a marker with a visibility
  component it tests the visibility and skips a Hidden one (`markers/ReplicateHiddenTest`: `mov rax, [rsp + x]`; `test
  rax, rax`; `je` (no visibility component); `cmp byte [rax], 0`; `je` (Hidden)); a marker without one takes the first
  `je` to the fill, which copies the entry's visibility byte as it is.
- What Kiln does with it (`MapGameMarkerRule.Show`, feature `markers.game_hidden`): a mid on the test's first instruction
  (5 bytes, nothing branches into it), active only while a Show rule is set, sends every marker down the no-visibility
  path (rip = the site + 10 + `markers/replicate.no_state`, the first `je`'s target), so hidden markers are listed with
  visibility Hidden (0); after the step kiln-markers keeps only the Show types' hidden rows and gives them the rule's
  visibility. The game's other uses of the visibility (the compass, the world labels, the other lists) are not touched.

### Shared marker-layer invalidation and visibility (review-gel-native-map) **[dis] [host]**

Worst Map supplies the reference (`RefreshMapMarkers`, `RebuildPinListsHook`, the canonical rebuild prologue and its
unique tail, `fnDrawPinTail`, `GameShowsMarker`): no additional REA or runtime client was used. The rebuild entry is
`0xda4770` / `0xdbdc70` / `0xdbdb60` on clients 26430625 / 27054636 / 27063612. Its own dirty-byte set and test agree on
`map/cache.dirty` (all three: `0xc1b4`); `map/cache.dirty_value` is captured from its set (1). Setting that byte on the
live argument before the original makes it rebuild even at an unchanged list count. Kiln uses this one-byte mechanism,
not a kept map pointer or Worst Map's additional map-state reset. `map.markers.refresh` qualifies both names per build.

The optional `KilnMapApi.invalidate_markers` tail (since 0.2.0-dev.32.13) queries readiness or requests a revision. Every
map drawn in a pending UI frame receives the named byte; the revision is consumed only after a rebuild was reached.
kiln-markers requests this after a changed rule presentation, including restoration after clear/unload; unchanged looks
are not invalidated every step. A missing/unqualified name, failed hook or guarded write fault refuses rule writes and
is visible in `markers.game_rules` / `map.markers.refresh`. The read-only rows have an independent guard.

`markers.game_visibility` qualifies named game bytes in public-ordinal order. Hidden is captured at the replicate's
skip test, Hint at Worst Map's pin tail, Visible at the replicate's entry default, and Completed at the reference's
marker-icon draw reader. All four are captured from each executable and pinned in its measured-build record. `GameVisibility` translates both writes and snapshots; an unresolved,
duplicate or unknown byte refuses before any write. A host build with deliberately different game bytes covers both
directions. Source-row and presentation caches clear on a new client world or UI object, and mark/drop versus check/set
share the same owner mutex. No game enum number or refresh offset is compiled into this runtime path.

### Not proven without a game client
That the invalidation updates every open-map icon and tooltip on the next frame, and a reveal's tiles upload and draw at once and save with the character as the game's own discover's do; how a
scaled range looks while walking; that the zoom window's slide feels like the game's own step at the ends; that a hidden
marker Shown as Hint or Visible draws and tooltips as the game's own markers of that visibility; the list's 1024-entry
room with every hidden marker listed.

### Not covered (Worst Map shows them, Kiln does not have them yet)
Drawing into the map's own layer under its icons (its canvas sub-layers), a minimap on the map's renderer, the map's
texture budget at closer zooms (`RaiseMapTextureBudget`), the pan clamp (Worst Map's pattern matches client 26430625
only), the terrain-draw skip, the explored map's colour and alpha (its two mid sites were found on the three builds but
need a colour API first), and the game's other marker lists (labels, special markers).

## 12. The game's delete of a custom pin (0.2.0-dev.32.16, GitHub issue 163; clients 26430625, 27054636, 27063612, 27093864, static only)

C `5d9ef2f1…` / `9dc2f50d…` / `20f1d447…` / `12360f80…`, RVAs in that order. Capstone and kiln-fptool over each exe read
as a file; nothing of it was run. Kiln's use: kiln.markers' Remove read (`native/services/markers/surfaces.cpp`,
`sigdb/symbols/client.d/markers-map-delete.json`, feature `markers.map_delete`), Kiln.Markers' `PlayerDeleted` cause.
Proofs: `native/services/markers/tests/map_delete_sigdb_test.py` (17 checks per exe).

### The Remove **[dis]**
- **The menu.** The entries builder (section 8) adds input action 0x4b (26430625; 0x4e on the three later builds) for a
  target whose marker type is a custom-pin type (`MapMarkerType.isCustomMarkerType`, `+0x19`): the game's "edit or
  remove". Kiln's map rows with an `icon_*` type are such targets: the menu offers Remove for them as for the player's
  own pins. The context target (`+0x542e8`) is the map entry the click picked: the first entry at that exact position in
  the normal list, the custom list, the special list or the label list.
- **The action.** The map input handler `0xc2fb40` / `0xc3cb30` / `0xc3cac0` / `0xc3d0c0` keeps the context target in
  `r14` (`mov r14, qword [rdx+0x542e8]`) and, for Remove, at the site `0xc301cd` / `0xc3d20d` / `0xc3d19d` / `0xc3d79d`:
  `mov ebx, [r14+0x84]` (the entry's **custom-pin handle**, `markers/entry.custom_handle`), `call` the UI command push
  (`0xb106a0` / `0xb16ac0` / `0xb16a30` / `0xb16f80`; it writes command id 0x43, 0x47 on the later builds),
  `test rax, rax; je` over the fill when the queue had no room, `mov [rax+0x20], ebx; mov byte [rax+0x28], 0` (remove,
  not create); then the menu sound (`0xc301e5` / `0xc3d225` / `0xc3d1b5` / `0xc3d7b5`, the `je`'s target). The code
  there sets `rcx` and `rax` before it reads them. Nothing in the handler branches into the site's 7 bytes.
- **The command.** The UI command handler calls `pins/Remove(registry, [cmd+0x20])` on the branch where `[cmd+0x28]` is
  0 (`0x85d1e7` / `0x863637` / `0x8635f7` / `0x8636f7`); that is `pins/Remove`'s only caller on each build
  (`0xeb0370` / `0xed01c0` / `0xed0ca0` / `0xed1330`, section 7's personal pins). So the map's Remove removes a registry
  pin by the handle in the entry, nothing else.
- **The handle.** `custom_map_markers_ui` (`0x3087f0` on 26430625; `@markers/CustomPins.handle`) marks a player pin's
  entry present and writes its registry handle (the node's `+0xa8`) into the entry's `+0x84`. Kiln's rows are the
  game's entry layout with every field Kiln does not write zero (`encode_entry`), so their handle is 0: **through
  0.2.0-dev.32.15 the game's Remove on a Kiln row queued the removal of the player's pin in slot 0** (when slot 0 held
  one; `pins/Remove` logs and returns for an empty slot), and the Kiln row came back at the next step.

### What Kiln does with it
- A mid at the site (`markers/MapDeleteRead`, a 7-byte `mov`). The pattern starts at the menu's action-list scan before
  it and captures the handle offset (2 votes with the copier's write: they must agree) and the `je`'s displacement
  (`markers/delete.skip`, 7); the feature is qualified per SHA with both values. The site contract (`"site"`,
  [sigport.md](../kiln/sigport.md)) is `r14` read from `mov r14, qword [rdx+?]` and `rbx` killed by the site's own
  `mov ebx, dword [r14+?]` on every build.
- The handler answers only on the client world's thread and only for its own rows: the entry `r14` points at is one of
  the rows Kiln appended at the list's tail this step (the same position check as the tooltip's, section 7, "The list in
  a frame", plus a byte-equal compare of the row). For such a row it does the `mov` itself and continues at the `je`'s
  target (the push's own "no room" path): no command is queued, no pin is touched. The row leaves Kiln's kept list at
  once (it is not written again at the step's end), and the marker is removed at the next client Post with
  `KILN_MARKER_PLAYER_DELETED`. A received marker's delete is sent to the server over the marker link (MAP_DELETE,
  capability bit 32); with a server that does not take it, the `mov` and the jump still run (the player's pin in slot 0
  stays safe) but the marker stays.
- Every other entry (the player's pins, the game's markers) runs the game's code unchanged. With the feature off, the
  mid is not installed and the game's Remove runs as before.

### Not proven without a game client
That the input handler runs on the client world's thread (the UI thread is the game's main thread, which also steps the
client world: [game-ui.md](game-ui.md) **[rt]**; Kiln lets the game's code run elsewhere, and says so once);
that the menu's Remove on a Kiln row reaches the site with the row as the context target (the click picks the first
entry at that exact position: a player's pin exactly under a Kiln marker would be the target instead); that slot 0's
pin was really removed by the old path in a running game (static reading of the command and `pins/Remove`).

## 13. Map layers (kiln#184; clients 26430625, 27054636, 27063612, 27093864, static only)

Where a mod's tiles go inside the game's own world map, and the game calls Kiln makes to draw them. Disassembly of copies
of the four exes; nothing was run. The full RE with every address is the design's `RE.md` (dev32 wave,
out/map-layer-design); the records are `sigdb/symbols/client.d/map-layers.json` (feature `map.layers`, qualified static
on the four builds) and the proofs `native/core/tests/map_layers_sigdb_test.py` (176 checks, all four builds).

### The draw order **[dis]**
- The UI sorts its batches by a u16 key, `(layer order << 8) | sub-layer`, then in record order. `SubLayerScope(scratch,
  dl = sub)` (`ui/SubLayerPush`) pushes a sub-layer on the global UI's context (`[[ui/UiGlobal] + ui/owner.ctx]`; the
  scratch is only returned) and `SubLayerPop` (`ui/SubLayerPop`, a tail jump on the same context; its argument is never
  read) restores the key.
- The map draws on one path for the M screen (HUD screen 5) and the in-game menu's map tab (4): the HUD menu, the map
  menu, MapCanvas, MapCanvasDraw, each with one caller. In it: the terrain in sub-layer 0x80 (`map/layer.terrain`,
  inside MapCanvasDraw), the fog in 0x82 (`map/layer.fog`, inside MapCanvasDraw), and, once MapCanvasDraw returned,
  MapCanvas pushes 0x81 (`map/layer.below_fog`, `ui/MapCanvasDrawReturn`) for its under-fog markers; DrawPin draws the
  marker icons at 0x83 (`map/layer.icons`). The four numbers are read from the code on each build; the test checks
  `terrain < below_fog < fog < icons`.
- The map pushes no clip rect: the visible map is the `MapCenteringFrame` node rect (kiln.map's `map.view.clip`), so Kiln
  clips each tile on the CPU and crops its UVs to match.

### What Kiln does with it
- Kiln's existing raw link on `ui/MapCanvasDraw` (`map.view`) runs its layers after the game's draw returned, in every
  call of the frame whose UI context records draws: `ctx = [[[scope + ui/scope.node] + ui/node.owner] + ui/owner.ctx]`,
  not 0, `[ctx + ui/ctx.kind] == ui/ctx.kind_draw` and the draw list `[ctx + ui/ctx.draw_list]` not 0 (the gate
  DrawImageSubUv's own prologue checks, plus the draw list it hands on unchecked). A layout pass draws nothing.
- **BelowFog** layers: `SubLayerScope(scratch, below_fog)`, their quads, pop. They sort after the terrain and before the
  fog; inside 0x81 they come before MapCanvas's own under-fog markers (lower record order), which stay on top.
- **AboveFog** layers: the same in `map/layer.fog`: after the fog (recorded earlier, inside MapCanvasDraw) and before
  every icon.
- Each quad: `DrawImageSubUv(scope, rect {x, y, w, h}, image id, uv0, uv1, colour)` with the scope as the widget,
  the tile projected with the map's own numbers (`ux = map_x + x * map_w / world_w`, `uy = map_y + (world_d - z) *
  map_h / world_d`), cut at the visible map, the UVs cropped (row 0 the north edge) and white with the layer's alpha
  (`round(255 * (1 - transparency))`). The image ids come from Kiln's native images (kiln-ui's internal
  `kiln.ui.native_image`).
- Every game call runs under a structured-exception guard; a fault turns `map.layers` off for the session (kiln.log
  says which call) and a pushed sub-layer is still popped.

### The visible map's rectangle: MapCenteringFrame is a zero-size anchor **[dis]** (after kiln#184's first game run)
- The first real run of map layers (32.25, bisdat) saw `HasVisibleFrame` false in every frame, so no layer was ever called.
  Reading the map menu on all four clients explains it: after `UiScopeOpen("MapCenteringFrame")` the menu **places** the
  node (call sites `0xc2ecca` / `0xc3bcac` / `0xc3bc3c` / `0xc3c23c`, from the view block's centre; on 27093864 the setter
  `0x11fde10` stores a packed {x, y} at `node + 0x70`) and **sizes** it with `movaps xmm0, xmm8; unpcklps xmm0, xmm8` into
  the size setter (call sites `0xc2ece1` / `0xc3bcc3` / `0xc3bc53` / `0xc3c253`; on 27093864 `0x11fda60` stores `max(0, w),
  max(0, h)` at `node + 0x78 / 0x80 / 0x88` and clears the relative size at `+0x90`). `xmm8` is only ever written by one `xorps xmm8, xmm8` in that function (`0xc2e3dc` /
  `0xc3b3c9` / `0xc3b359` / `0xc3b959`) before the call. So the frame is a point at the view's centre with a fixed size
  of 0 x 0, and MapCanvas then opens `mouseZoomPivot` and `mapScaled` inside it.
- **[I]** its laid-out rectangle (`node + 0x114`) is then `{x, y, 0, 0}`: Kiln's validity check (`w > 0 && h > 0`) refuses
  it, so `map.view.clip` never produced a clip on the game. The layout code that turns a node's fixed size into its
  rectangle was not read; kiln.map's trace (`kiln.map trace ... 2 clip`) prints the rectangle the node really held, so
  the next report settles it.
- **What Kiln does about it** (owner's decision on kiln#184, host-tested only): `Map.View` and `HasVisibleFrame` keep
  meaning the game's own frame, so they stay false here. Map layers get a clip of their own in their frame's view (the
  `KILN_MAP_VIEW_CLIP` flag and `clip_*`, as the ABI header says): the nearest ancestor node that has an area, its
  parent first, up the nodes' own parent pointers where sigdb gives them (the optional constant `ui/node.parent`); and
  when there is none, the game window in UI units. The trace's `clip` line names which one (`source=parent|ancestor|
  window`, `used=`). **No build has `ui/node.parent` in sigdb yet**, so on the real game layers clip to the game window.
- **The parent pointer (review of the kiln#184 fix) [dis], all four clients:** the first version of this fix read the
  parent from the centering scope object's `[0]`. That is not a node: `UiScopeOpen` (`0xa3cb10` / `0xa43160` /
  `0xa430d0` / `0xa43620`) stores `[[UiGlobal] + 0x18]` there, the UI's context, and passes the same pointer to the node
  finder (`0x11c4c60` / `0x11f3600` / `0x11f40e0` / `0x11f3660`), which uses it as the owner of the open-node stacks at
  `+0x4690` / `+0x4698` and `+0x4cb8` / `+0x4cc0` (on 26430625 the scope's close `0xa40080` pops them through
  `0x11c28d0([scope], [scope + 8])`). Its `+0x114` is
  no rectangle, so the review took that read out. The real parent pointer is the node's own `[0]`: the finder's
  "child of the open node" helper (`0x11bf2e0` / `0x11edc80` / `0x11ee760` / `0x11edce0`) does `cmp [child], parent;
  je; mov [child], parent`, then links the child in (parent `+0x18` first child, `+0x20` last child, child `+0x10` next
  sibling, `+8` the one before it). So `ui/node.parent` would be `0x0` on all four; it is not in sigdb (a data change
  for the owner: the build records, a definition and a proof), and until it is, the walk does nothing. **[I]** that the
  parent of `MapCenteringFrame` has an area that matches where the map shows (the trace's `parent=` will say once the
  constant is in).
- The window formula is the ABI's mapping (`kiln_map.h`: a client pixel `px` is UI unit `(px - viewport_x * k) / (ppu *
  k)` with `k = client size / (viewport size + 2 * viewport origin)`), solved for the client's edges: x from
  `(0 - viewport_x) / ppu`, width `(viewport_w + 2 * viewport_x) / ppu`, the same for y (the trace's `window=`). **[I]**
  that clipping layers to it covers what the game shows (next bullet).
- What the game draws with is not a clip rectangle either: nothing in the map's draw pushes a UI clip, and the terrain
  quad is `mapScaled` itself (section 13 above), so the picture that shows is the part of it inside the game window, with
  whatever the menu draws at sub-layer 0x87 right after MapCanvas (a sub-layer push with 0x87 follows it; what is drawn
  there was not read) on top (**[I]**). Kiln cuts every layer tile at mapScaled's rectangle as well as at the clip
  (`visible_rect` is their intersection), so with the window as the clip, layers show exactly where the game's own
  terrain shows, under the same menu parts that cover it.
- The `ui/DrawImageSubUv` prologue (`0x11d8ed0` on 27093864) reads `[[[widget + 8] + 0x50] + 0x18]`, requires `[ctx + 8] == 4`
  and takes the draw list from `[ctx + 0x6ce0]`: the same path and values as Kiln's `drawing_context` (**[dis]**, checked
  again on 27093864).

### Not proven without a game client
That the sub-layers sort as read with Kiln's batches in them (the order inside one sub-layer is record order on
27093864's BatchSort; the other builds have the same layout at the same offsets); the colour's channel order and
whether the UI image shader premultiplies (Kiln passes white plus alpha, tiles are straight-alpha RGBA8); that the
menu tab's first frame is told apart from the M map's when the tab read runs after the map draws (Kiln uses this frame's
tab read, else the last frame's HUD screen); a renderer change (no static evidence that one replaces the UI image
registry; Kiln's native images treat a changed render-graph owner as one).

## 14. Kiln-owned native images (kiln#184; clients 26430625, 27054636, 27063612, 27093864, static only)

C `5d9ef2f1…` / `9dc2f50d…` / `20f1d447…` / `12360f80…`, RVAs in that order. From the map-layer design's research
(research-184 and its RE notes); nothing of it was run. Kiln's use: `kiln.ui.native_image` (Kiln-internal,
`native/services/ui/native_images.cpp`, [render.md](../kiln/render.md#kiln-owned-native-images-internal-kiln184)),
`sigdb/symbols/client.d/native-images.json`, feature `ui.native_images`. Proofs:
`native/services/ui/tests/native_images_sigdb_test.py`.

### The game's images **[dis]**
| | ImageAllocate | ImageRelease | Upload | allocateDynamicUploadMemory | upload heap |
|---|---|---|---|---|---|
| 26430625 | 0x102cc50 | 0x102ed30 | 0x1032130 | 0xfc6c60 | device+0x5d0 |
| 27054636 | 0x10530b0 | 0x1055190 | 0x1058590 | 0xfe9610 | device+0x5d8 |
| 27063612 | 0x1053b90 | 0x1055c70 | 0x1059070 | 0xfea0f0 | device+0x5d8 |
| 27093864 | 0x1054420 | 0x1056500 | 0x1059900 | 0xfea980 | device+0x5d8 |

- **ImageAllocate(scratch, owner, desc[0x30]) → ImageRef\*.** The ImageRef is `{u64 owner, u64 index}` (a 16-bit
  texture index shared with the whole game, the owner's `+0x178` table). The owner is the render-graph owner,
  `[[application + preview/app.target_renderer] + render/renderer.graph_owner]`, as the character preview's. The
  description: width +4, height +8, depth +0xc (1), flags +0x10 (0x1010001), byte +0x14 (1), format +0x15, usage byte
  +0x16. Tiles use format 0x25 (`VK_FORMAT_R8G8B8A8_UNORM`) and usage 0x46.
- **The usage byte**, as VulkanCreateTexture (27093864 0x1009a30+0x28c..+0x2f0) translates it: 0x01 transfer src,
  0x02 transfer dst, 0x04 sampled, 0x08 colour attachment, 0x10 or 0x20 depth-stencil, 0x40 storage. The character
  preview's 0x4c has no transfer dst, so an image made like a preview target cannot take an upload; 0x46 (transfer dst,
  sampled, storage) can.
- **Upload(result, owner, &ref, 7, &access 0x400) → a 0x40-byte result block** (layout below; its first three qwords
  are `{u8\* mapped, u64 bytes, u64 pitch}`). The caller copies rows at `pitch`. The copy is queued for the frame being built, after all earlier GPU work, and replaces the whole image. At
  +0xaf it calls allocateDynamicUploadMemory, which takes the staging memory from the device's upload heap
  `[device + render/device.upload_heap]`; the heap's allocator compares a request with `[heap + render/heap.limit]`
  (+0x10) and logs `[graphics] cannot allocate` past it (whether that field is free room or a size limit is open: Kiln
  treats it as a limit and stays at a quarter of it a frame). On failure Upload still queues a copy with a null buffer.
- **ImageRelease(owner, &ref)** frees the 16-bit index at once; the engine destroys the GPU image after the frame
  slot's fence. Any later draw or upload of that reference or of its UI id is a bug, so Kiln unregisters the UI id and
  releases the image only after the GPU frame clock (render.gpu_frames) says the last frame that drew it finished.
- These run where the character preview already calls ImageAllocate and ImageRelease (its RecordFrame link, the render
  thread); Upload queues its copy on the device's pending-copy list under the device's lock.

### Upload's result block **[dis]** (all four clients, the same stores at the same offsets)
Upload fills the whole block through its first argument (`rcx`, kept in `rsi` from +0x29 on). Its stores, at
Upload+0x227..+0x269 on every client (the largest is the byte at +0x38, so the block is 0x40 bytes; the game's own
caller, read at 27093864 0xa551fe, gives it about 0x78 bytes):

| result + | size | what |
|---|---|---|
| +0x00 | u64 | `mapped`: where to write the rows (null when the upload heap had no room) |
| +0x08 | u64 | `bytes`: the size of the staging memory at `mapped` (Kiln bounds its copy by it; the first 16 bytes of the block are copied from a local the heap-allocation step fills, so the meaning of +8 is read from Kiln's use, not proven in a game) |
| +0x10 | u64 | row pitch, the first of the pitch helper's three qwords (0x8902f0 on 27093864: row pitch, slice pitch, total) |
| +0x18 | u64 | slice pitch (row pitch x height) |
| +0x20 | u64 | total bytes (slice pitch x depth) |
| +0x28 / +0x2c / +0x30 | u32 each | width, height, depth: copied from the image's description in the owner's table |
| +0x34 | u8 | description byte +0x14 (the kind byte, 1 for the tiles) |
| +0x35 | u8 | description byte +0x15 (the format) |
| +0x36 | u16 | description word +0x10 (flags) |
| +0x38 | u8 | description byte +0x12 (flags, third byte) |
| +0x39..+0x3f | | never written (padding) |

Kiln reads the first three (+0, +8, +0x10), which it checks Upload stores. **The buffer is the lesson of kiln#184:**
0.2.0-dev.32.27's `seh_upload` gave Upload 24 bytes, three qwords. The stores through +0x38 then overwrote the rest of
Kiln's frame (the spilled out pointer, the saved RBP, the low byte of the return address), and the first tile upload
after any `MapLayer.Supply` crashed the game on the render thread, on Windows and under Proton alike. Kiln now gives
Upload `kUploadRoom` (0x80) bytes, sigdb `ui/upload.result_bytes` records the block (0x40), `ready()` leaves native images
off with a logged reason when that value is missing or larger than the room, and `native_images_sigdb_test.py` check 7
reads Upload's stores on each recorded client and requires the buffer, the recorded value and the three fields to
agree. The other wrappers' buffers (ImageAllocate's 16-byte result, ImageRelease's 16-byte reference, the preview
factory's 0x20 result, Render's 16-byte target read) were checked the same way and fit.

### The UI image registry **[dis]**
| | UiImageRegister | UiImageUnregister | UiRegistryDestroy | BindImage | bind count / base |
|---|---|---|---|---|---|
| 26430625 | 0x11a2ab0 | 0x11a6180 | 0x11a5e30 | 0x10345a0 | +0x35304 / +0x35300 |
| 27054636 | 0x11d1450 | 0x11d4b20 | 0x11d47d0 | 0x105aa00 | +0x35304 / +0x35300 |
| 27063612 | 0x11d1f30 | 0x11d5600 | 0x11d52b0 | 0x105b4e0 | +0x35304 / +0x35300 |
| 27093864 | 0x11d14b0 | 0x11d4b80 | 0x11d4830 | 0x105bd70 | +0x35304 / +0x35300 |

- **From a widget.** MapCanvasDraw's `scope` (`ui/scope.node` = 8): the UI context is
  `[[[scope + 8] + 0x50] + 0x18]` (`ui/node.ui`, `ui/ui.ctx`, read off DrawImageSubUv's head); it draws when its dword
  `+8` is 4 (`ui/ctx.kind`, `ui/ctx.kind_draw`, GetUiDrawList); its draw list is `[ctx + 0x6ce0]` (`ui/ctx.draw_list`)
  and the registry is the draw list's first qword.
- **UiImageRegister(registry, &ref, u64 origin, u64 size, u8 bind) → u32 id**, 0 when the pool (`+0x35360`, 0x38-byte
  entries) is full. The id is `(generation << 20) | index`. The entry keeps the reference, a UV rect (origin and size
  over the image's size) and the size. **origin and size pack x / width in the low dword and y / height in the high
  one** (as the game's image size reads `{u32 width, u32 height}`); the design notes had `w << 32 | h`, which square
  tiles cannot tell apart **[dis; the lab check confirms it with a non-square tile]**.
- With `bind` set and `[registry + 0x35304] > 0` it calls `BindImage([registry + 0x10], [registry + 0x35300] +
  (id & 0xfffff), &ref)`, which writes the texture into the bindless table and takes no reference. Kiln registers with
  `bind` 0 and binds the same way itself on every frame it draws the image (as Worst Map does).
- **UiImageUnregister(registry, id)** frees the id and clears its slot. **UiRegistryDestroy** has one caller chain
  (27093864: 0x11d49f0+0xd9 ← 0xa4cc50 ← the vtable method at 0x1da4ac8 that logs `[app] start destruction step %s`):
  the registry lives until the app shuts down; a resolution change does not replace it. Kiln observes it (entry link)
  and forgets that registry's ids.

### Not proven without a game client
That the UI may run a frame ahead of the render thread (Kiln stamps `next + 1` and waits for `completed`); that a
display or graphics change replaces the render-graph owner (Kiln forgets its images without a game call then; their UI
ids stay registered); the registry's size packing (above); the upload heap limit's meaning; that Upload's null-buffer
path is never reached at Kiln's pace; that the result block's +8 is the mapping's size (Kiln's use, above); that
calling Upload from the render thread at RecordHook (between the engine's BeginFrame and EndFrame, where Upload takes
the device's copy lock) is safe: no tile upload has ever run in a game, because the result-block overflow (above)
crashed the first one.

What the static read narrows (27093864; review-map-upload-result): Upload's own locks are the engine's spinning
reader/writer words (writer try at 0x8bef70, back-off at 0x8c17c0; not re-entrant), taken and released inside the call:
`owner + 0x2d0` (0x10518d0, at Upload+0xde), `owner + 0x258` (0x1051050, which 0x10518d0 calls) and the device's pending-copy
lock `device + 0x7a0` (0x102cb90, under the enqueue at +0x154). A re-entry would hang the render thread, not crash it.
The functions that take `device + 0x7a0` directly (0xfff850, 0x100fd40, 0x102c370, 0x102cb90 and EndFrame's flush
0x1044fd0) release it before they return and call only list helpers, copies, the list's growth callback and (the flush)
command recording while they hold it. RecordFrame, its caller 0x867610 and that one's callers 0x865eb0 (a vtable
method) and 0x866050 take no lock. The game's own preview Render, which the character preview already calls at
RecordHook, reaches Upload by direct calls (Render+0x6e3 -> 0xf7da0+0x105 -> 0xf4e90+0xcbc -> 0x10c450, when its view's
flag 0x8000 is set -> 0x834d0, which uploads a 16-bit table with two Upload calls whose result blocks sit 0x40 bytes apart).
Still open: the virtual calls between the engine's frame (0x90e5f0) and 0x865eb0 were not followed, and the users that
reach `device + 0x7a0` through a pointer (0x10371a0, 0x1037430 and 0x1041820 into 0x1016890; the device vtable slots
0xfe9440 and 0x1028cb0) were not traced.

## 15. The playable area and the shroud at a point (kiln#142 G2; server 27094742, client 27093864, static only)
The two reads kiln-emf's `ground_at` was missing ([emf-parity.md](../kiln/emf-parity.md#part-4-stopped-native-prerequisites)),
qualified in `sigdb/symbols/server.d/queries-ground.json` and answered by kiln.queries' `playable_bounds` and
`shroud_sample` ([queries.md](../kiln/services/queries.md#the-playable-area-and-the-shroud-kiln142-g2)). The sites are
EMF's (matenm and the EMF contributors, MIT; EMF 0.6.23 `src/common/signatures.cpp`, `src/core/ground_glue.cpp`).

### The reset-box setter **[dis]**
`void* ResetBoundsSet(Manager* m, const keen::SceneResetPlayersOutOfBounds* source, ...)` S `0x96d160` / C `0xed47b0`
(S `0x95b460` / C `0xeb37f0` on EMF's previous build). `lea rbx, [rcx + 0xb0]` is the manager's growable box list
(data `+0`, count `+8`, capacity `+0x10`, a grow callback `+0x18`); the count is zeroed, then box 0 is built on the
stack from the source's `worldMin` (`movups xmm1, [rdx + 8]`, `movsd xmm2, [rdx + 0x18]`) and `worldMax`
(`movups xmm0, [rdx + 0x20]`, `movsd xmm3, [rdx + 0x30]`) and pushed (`call` S `0x964940`). Then, for each of the
source's `playableAreas` (a self-relative BlobArray at `+0x38`, count `+0x3c`, 0x38-byte `keen::ScenePlayableAreaBox`
entries), one more 0x38-byte box when the entry's byte `+0x30` has bit 0 set. Both exes' reflection give
`keen::SceneResetPlayersOutOfBounds` as 64 bytes: `marginHorizontal` +0, `marginVertical` +4, `worldMin` +8,
`worldMax` +32 (`keen::WorldPosition`: sint64 `x`, `y`, `z` at +0/+8/+16, 32.32 fixed metres), `playableAreas` +56
(`keen::BlobArray<keen::ScenePlayableAreaBox>`): the setter's reads are that layout (the `keen::ds::` twin is 96 bytes
with a DsArray and is not what the setter reads). So box 0 is exactly `worldMin`/`worldMax`, with no margin applied in
the setter. Not read: the further boxes, where the margins are applied, the caller (which world or realm a set
serves), and when the game calls it relative to Kiln's hooks.

### FogSample **[dis]**
`void FogSample(Answer* out, const FogQuery* q, const s64 position[3])` S `0xa5a6f0` / C `0x1251130` (EMF's previous
build: S `0xa484b0` / C `0x1222180`, above). It keeps `q` in r14; it reads the fog world at `[q + 8]` (+0x84) and the
fog's voxel mapping at `[q + 0x10]` (+0x140 and at every level read). Where the fog is not loaded (+0x110 to +0x12e)
it zeroes `out + 8` to `out + 0x50`, the dword `out + 4`, and sets the byte `out + 0` to 1: the answer is 0x50 bytes,
the not-loaded byte, then 18 floats from +8 (EMF's research: `[0]` no fog, `[1]` to `[16]` fog levels 0 to 15, `[17]`
removed fog). Both exes' code is the same at these offsets. `keen::ecs::ServerProgressSystem.progressLevel` is a u32 at
+20 in both exes' reflection. Not read: what the dword at +4 holds when the fog is loaded, and how the game itself
classifies a sample (kiln-emf uses EMF's classifier).

### Not proven without a game run
That the setter runs after kiln.queries' hook goes in on a world load (a world that loaded before it answers NotSet),
that box 0 is the area the game resets players from, that FogSample may be called on the tick thread between steps
(EMF calls it on the server world's thread after a step), and the weights against places whose shroud is known.
