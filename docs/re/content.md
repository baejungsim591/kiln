# Content registries on the dedicated server (svn 1285601): evidence for kiln.content

Build: dedicated server Steam 26404334 / svn 1285601, exe sha256 `c5c9fe50…`, image base `0x140000000`, RVAs below.
Cross-checked against the old server build 1273043 and the client `enshrouded.exe`
Steam 26404966 (sha256 `ce6fdba6…`, analysed from a scratch copy). Sources: EMF 0.3.3 docs (MIT:
`engine_parts/re_content.md`, `inventory_crafting.md`, `re_templates.md`, `ENGINE_MAP.md`), the EMF `big_stacks` and
`loot_scale` samples, `docs/re/items.md`, `docs/re/settings.md` (the reflection record layout), capstone over the PE
image (`tools/sigport/peimg.py`), and runtime checks in lab `content` (a copied world, no player). Nothing
from `kfc-parser/`. Evidence tags: **[dis]** disassembly, **[cap]** typed-hole capture in
`sigdb/symbols/server.d/content.json`, **[refl]** the game's own reflection, **[rt]** runtime (kiln.log quoted).

## Short answers
- **Layouts come from the game itself.** `TypeByHash(fnv1a(qualified name))` (`0x7e15d0`) returns the static
  reflection record of any `keen::` type: name, size, kind, fields `{name, type, offset}`, enum values. kiln.content
  flattens `keen::ItemInfo` (2088 B → 345 scalar paths), `keen::RecipeInfo` (168 B → 31), `keen::LootableItemInfo`
  (36 B → 13) and `keen::ecs::ItemStackInfoResource` (40 B → 7) at run time; no struct offset is hard-coded except
  the registries' hash maps. **[refl] [rt]** "reflection: keen::ItemInfo 2088 bytes, 345 fields; keen::RecipeInfo 168
  bytes, 31 fields (inputs +0x28 x48 B, outputs +0x30 x24 B); keen::LootableItemInfo 36 bytes, 13 fields;
  keen::ecs::ItemStackInfoResource 40 bytes, 7 fields"
- **Item, recipe and random-loot data live in one read-only allocation.** **[rt]** "memory: items data at
  …63763CB0: protect 0x2, MEM_PRIVATE, region …63763000 + 382.9 MB (allocation 000000005CC50000)", recipes and loot in
  the same allocation. Writes need `VirtualProtect` (EMF saw the same on the client: `ENGINE_MAP.md`).
- **The game reads these values live**: `maxStackSize` in addItems / validateItemStack (docs/re/items.md), recipe
  inputs/outputs in applyRecipe at every craft, `LootableItemInfo` stack sizes through `LootFind` at every random roll,
  drop-table stacks at every default-inventory application. A write takes effect at the next use; nothing is cached.
- **The registries are ready ~0.3 s after the server world's first step, ~11 s before the save is read and the world
  runs** (players cannot join before that). **[rt]** "registries ready at step 12 (334 ms after the server world's
  first step): 4213 items, 2542 recipes (22 input categories), 4213 random-loot items" … "lifecycle: the game reports
  the world running (step 272)"; game log "Savegame deserialization took 1.11 s" at 12.4 s.
- **The game cuts oversized stacks.** validateItemStack (`0x1b7f10`) clamps `count` to `ItemInfo.maxStackSize` and logs
  "[inventory] Deleted %k items from stack of %k." Lowering a raised max stack therefore deletes items at the next
  transaction that touches the stack. kiln.content's stack guard turns that `jbe` into a `jmp` (`0x1b80d3`, 76 → EB).

## 1. Functions and layout constants (MS x64)

| sigdb name | 1285601 | 1273043 | client 26404966 | what |
|---|---|---|---|---|
| `content/TypeByHash` | `0x7e15d0` | `0x7d7ed0` | `0x8de780` | `TypeRecord* (u32 hash)`: static reflection (same pattern as `settings/TypeByHash`) |
| `content/ItemRegistryFind` | `0x93b5c0` | `0x9315d0` | `0xe94390` | `ItemInfo* (u32 id, ItemRegistry*)`; map at `+0x38` **[cap items.map]** |
| `content/ItemRegistryUpdate` | `0x96abc0` (historical build only) | | resolves | loading/started `+0x320/+0x321`; **current dev.28 S entry is 0x96abb0, not +0x10** (correction below) **[cap] [static]** |
| `content/RecipeFind` | `0x940a30` | `0x936a30` | `0xe99700` | `RecipeInfo* (u32 id, RecipeRegistry*)`: count `+0x9c`, cap `+0x58`, bits `+0x50`, keys `+0x70`, values `+0x88` **[cap]** |
| `content/RecipeFinishLoading` | `0x96df10` | `0x963ab0` | `0xec5f80` | resource `+0x20` **[cap]**, maps `+0x48` (id → RecipeInfo*) **[cap]**, `+0xA0` input categories, `+0xF8` workshop lists (`0x1008`-byte `SmallDynamicArray<RecipeInfo*,512>`, u16 count `+0x1000`) **[dis]** |
| `content/LootFind` | `0x92f950` | `0x925970` | `0xe886c0` | `LootableItemInfo* (LootRegistry*, u32 itemId)`: count `+0x94`, cap `+0x50`, bits `+0x48`, keys `+0x68`, values `+0x80` **[cap]** (captured as the call target of the roll at `0x16b6de`) |
| `@content/LootRoll.fields` | `0x16b6ca` | `0x16625a` | resolves | `mov rcx,[rcx+0x18]` before `call LootFind`: LootGenerationSystem `+0x18` = the loot registry **[cap]** |
| `content/DefaultInventoryAcquire` | `0x19d9b0` | `0x1981a0` | `0x3fc5f0` | `Handle* (Handle* out, ResourceSystem*, const Guid*)`, type `0x3eb1bc48` = fnv1a("keen::ecs::DefaultInventoryResource"); after the call `out+8` = the resource data (0 while loading), `out+0x10` its size **[dis]** |
| `content/StackClamp` | `0x1b80d3` | `0x1b28d3` | `0x417e33` | the `jbe` (76 7C) after `movzx ecx,word [r13+0x14]; mov eax,[r14+4]; cmp eax,ecx` in validateItemStack **[dis] [cap clamp.max_stack = 0x14]** |

The three hash maps are the same engine HashMap type (`bits +0x08, capacity +0x10, keys +0x28, values +0x40, count
+0x54` from the map): the service checks that every captured member of the recipe and loot maps sits at those
distances (`recipes.count - recipes.map == 0x54`, …) before it reads them. The same signatures resolve on 1273043 and
on the client exe (the offline `sigdb_check.py` reports `@content/LootFind.fields` as failed because it does not
resolve rel32-captured scope symbols before scoped searches; the core does, and the bytes at LootFind are identical
on all three builds).

### Where each registry comes from (ServerWorldSetup `0x233ee0`, singleton registrations at `0x235370..0x23649f`) **[dis]**
| object | systems offset | world singleton |
|---|---|---|
| ItemRegistry (`0x328` B, created `0x925700`) | `+0x1d8` | `g38_items::ItemRegistry` |
| RecipeRegistry | `+0x1e0` | `g38_items::RecipeRegistry` |
| loot registry (`0xF0` B, created `0x925980`, requests `LootableItemsResource` type `0x2bd83360`; maps `+0x40` id → LootableItemInfo*, `+0x98`) | `+0x210` | none: reached through `g38_loot::LootGenerationSystem` (`+0x220`, ctor `0x16a440` stores the registry at `+0x18`) |
| LootShufflebag (ctor `0x925af0` gets the loot registry) | `+0x218` | `g38_loot::LootShufflebag` |
| DefaultLootLabelRegistry | `+0x208` | `DefaultLootLabelRegistry` |

## 2. The reflection record **[refl] [rt]**
Layout as in docs/re/settings.md: `+0x20/+0x28` qualified name, `+0x38` inner type (typedef target, enum underlying
type, array / BlobArray element, bitmask enum), `+0x40` u32 size, `+0x48` u32 field / enum-value / array-element
count, `+0x4C` u32 kind (low byte; upper bits are flags, e.g. structs read `0x612`), `+0x50` hash, `+0x58` fields
(stride `0x30`: name, len, type `+0x10`, offset `+0x18`), `+0x60` enum values (stride `0x28`: name, len, value `+0x10`).
Kinds seen: 1 bool, 2 u8, 3 s8, 4 u16, 5 s16, 6 u32, 7 s32, 8 u64, 9 s64, 0xA f32, 0xB f64, 0xC enum, 0xD–0x10
Bitmask8..64 (inner = the flag enum), 0x11 typedef, 0x12 struct, 0x13 StaticArray (count `+0x48`), 0x18 BlobArray
`{i32 self-relative offset, u32 count}`, 0x19 BlobString, 0x1C ObjectReference (16-byte GUID), 0x1D Guid.
`keen::Time` is a struct `{s64 value}` in nanoseconds; `keen::HashKey32` a struct `{u32 value}`.

Layouts used for lists (all from reflection at run time):
- `RecipeInfo` +0x28 `input: BlobArray<RecipeInputResource>` (48 B: `itemStack` RecipeItemStackResource {itemRef
  GUID, item +0x10, count +0x14}, `inputItemCategory` +0x18 {categoryRef GUID, category +0x10, count +0x14}); +0x30
  `output: BlobArray<RecipeItemStackResource>` (24 B); +0x38 `craftingDuration` Time; +0x50 `knowledgeRequirement`
  KnowledgeQueryData (the unlock: id, compareValue, operator, type, isExplicitPlayerKnowledgeQuery); +0x78 debugName.
- `DefaultInventoryResource` = `rootGroup` DefaultInventoryGroupResource (36 B: isSelector, `stacks` +4
  BlobArray<ItemStackInfoResource>, `groups` +0xC BlobArray<group>, lootLabels); `ItemStackInfoResource` 40 B: itemRef,
  item +0x10, countMin +0x14, countMax +0x18, spawnProbability +0x1C, weight +0x20, lootLabelsId +0x24.
- `LootableItemInfo` 36 B: itemId, rarities (Bitmask8<ItemRarity>), useUiRarity, uiRarity, labelGroups, stackSizeMin
  +0x18, stackSizeMax +0x1A, stackSizeMaxScaled +0x1C, stackSizeScalable +0x1E, shufflebagType, …
- The roll (`0x16b5f0`) reads `+0x1E` (scalable) and then `+0x18/+0x1A` (min/max) and, when scalable, scales by
  `+0x1C` through `0x16db30` **[dis]**: stack sizes are read at every roll. (An earlier guess here, that rarity masks feed
  pools built at load, does not hold: every roll reads the mask after LootFind, section 11.)

## 3. Writing
- Item, recipe and loot structs are in a `PAGE_READONLY` `MEM_PRIVATE` allocation of ~450 MB **[rt]**. kiln.content
  writes in sorted batches: per cluster of neighbouring pages (at most 16 pages, only pages that hold a write) it
  re-checks the region (`VirtualQuery`: committed, read-only, private), makes it `PAGE_READWRITE`, copies, restores.
  Image, mapped and other memory is refused. **[rt]** BigStacks: "2252 change(s) … (writes since boot: 0 writable,
  2257 read-only pages, 746 VirtualProtect pairs)", about 16 ms once at world load.
- One write batch per applied document (since 0.2.0-dev.32.1, EMBER #3): an item config value of an `items` rule
  (`"impactValues.ManaCost": 5`, what a content state carries for kiln.gamedata's item values) used to flush the store
  before it was resolved, so each value was a batch of its own on the main thread (EMBER's report on 0.2.0-dev.29.17: a
  joining game froze 7.2 to 8.5 s on 10,997 changes; "2583 change(s) ... 2310 VirtualProtect pairs" took 3.4 s). Now it flushes first only when a change that can
  move a path is pending (a list header, a reset; `store_layout_pending`), and the values land with the document's
  one flush, neighbouring pages sharing a pair. kiln.log's apply line gives the application's own cost: `server sync:
  N change(s), 0 error(s) in X ms: B write batch(es), P VirtualProtect pair(s) (writes since boot: ...)`.
- Recipe lists of a different length: the BlobArray header (8 bytes in the RecipeInfo) is pointed at a copy in
  Kiln's memory, allocated within 2 GB of the recipe so the self-relative i32 offset reaches it (§10). The RecipeInfo
  keeps its address, so the registry map and the workshop lists need no change; revert = the original 8 bytes.
- Drop tables are loaded on demand: the DefaultInventoryAcquire hook (worker threads, under the store lock) registers
  a table the first time its data pointer appears and applies pending pack rules before the caller reads the stacks.
  **[rt]** a spawned `LootContainer_Enemy_Scavenger_Melee01` (no player): "drop tables 0 -> 1; inventory
  Material_T1_Metal_Scraps x24" and "table a20e8eae-7833-462e-9ea9-59d1e17a1b98 registered on first use, pack rule x2
  applied before the roll: Material_T1_Metal_Scraps 6..6 -> 12..12 p1" (24 = 12 × the lab world's own Loot Amount 2).

## 4. Lab results (lab `content`, a copied world, no player) **[rt]**
```
PASS dashboard catalog: 4206 known, debug name equal 4206, original max stack equal 4206, category equal 4206
PASS data pack: Material_T1_Twigs.maxStackSize 600 (original 250)
PASS data pack: Ammo_Arrow_T1_Flint outputs Ammo_T1_Arrow_Flint_lvl5 x100 (x2 of 50)
PASS code: Material_T1_Wood_Logs.MaxStack 2000 (original 250), entry marked modified
PASS give 1500 Material_T1_Wood_Logs (vanilla max 250) into 1042:3: Done 1500/1500 in 1 slot(s) [1042:3+1500]
PASS read back: 1042:3 holds 1500 x Material_T1_Wood_Logs as one stack
PASS still one stack of 1500 five steps later (no clamp)
PASS conflict reported: items Material_T1_Resin.maxStackSize: content-test/content/test-pack.json: items Material_T1_Resin sets 400, mod content-test: … sets 500
PASS recipe: Tool_basic_FishingRod_T0_PK inputs now Material_T1_Twigs x1, Material_T1_String x1, Material_T1_Wood_Logs x3, Material_T1_Resin x4, duration 5s
PASS recipe: charcoal kiln duration 120s -> 30s, inputs category 0xee5ae93f x12, category 0x4da53a1c x3
PASS loot: Material_T1_Wood_Logs random stacks 5..20 (originally 1..1)
content-test done: 34 PASS, 0 FAIL
```
Unload / reload / restart (content-observer logs every change):
```
[host] control: unload content-test
[service:kiln-content.dll] mod content-test reverted: 7 field(s) put back
OBSERVE items Material_T1_Wood_Logs.maxStackSize: 2000 -> 250
OBSERVE recipes Tool_basic_FishingRod_T0_PK.inputs: … Material_T1_Resin x4 -> Material_T1_Twigs x2, Material_T1_Metal_Scraps x2, Material_T1_String x1
OBSERVE recipes Material_T1_Factory_03_Charcoal.craftingDuration: 30s -> 120s
data packs of content-test skipped: the mod is not loaded
OBSERVE items Material_T1_Twigs.maxStackSize: 600 -> 250
OBSERVE status: … generation 2, packs 0, changed 0, conflicts 0 …
PASS after reload: Material_T1_Wood_Logs.maxStackSize back to 250 (the old instance's 2000 came off)
PASS after reload: the data pack stayed (the mod is loaded again): twigs 600
PASS after restart: the data pack was applied at world load (generation 1): twigs 600, Ammo_Arrow_T1_Flint x100; code values not yet (wood 250)
PASS after restart: code changes re-applied in OnReady (wood 2000, rod 5 s)
reload-test content-test 10: "10 reloads, 0 failures, avg 8.07 ms, max 16.85 ms, 0 leaked context(s)"
[mod:bigstacks] raised the max stack size of 2252 of 2252 stackable items (x4, at most 9999); wood logs 250 -> 1000; stack guard on
```
Tick cost: Kiln Pre p50 0.03 ms (the service polls readiness every 4 steps until ready, owners every 25, pack files
every 50); a dump stalls one step for ~0.5 s.

## 5. Multiplayer (EMF `re_content.md` §3, applied to each change)
Every process builds its own registries from its own data; the network carries item ids, counts and recipe ids,
not definitions; there is no data-hash handshake. The client exe has the same registries, reflection and code
(every content signature resolves on `enshrouded.exe` 26404966), so the same pack JSON can be applied there.

| change | server-only result | what an unmodded client shows | client needs it? |
|---|---|---|---|
| item `maxStackSize` | authoritative: stacks merge to the new size, saved as they are | counts display (u32 in the replicated Inventory); its own prediction / UI split and merge with the vanilla size: drag-merge may look refused or split until the server state arrives; its prediction world may run its own clamp (cosmetic) | yes, for a clean UI |
| recipe inputs / outputs | the server consumes / gives what the server's recipe says | the crafting UI lists the vanilla ingredients and result and checks the player's materials against them: a cheaper recipe may stay greyed out, a dearer one is offered and the server silently does less | yes |
| `craftingDuration` | factory stations finish on the server's time | the station's progress shows vanilla | yes (display) |
| unlock (`knowledgeRequirement`) | the server does not check knowledge (EMF) | the client's UI decides what is listed | yes (client-only) |
| item stats (damage, armor, fuel, comfort) | the server computes impacts | tooltips show vanilla | yes (display) |
| random loot, drop tables | rolled on the server | nothing to show before the loot appears | no |

## 6. Open questions
- Client side (needs a joined player): the UI and prediction effects in the table above.
- Label groups of `LootableItemInfo`: whether the shufflebag picks up a change without a restart (rarity masks: read at
  every roll, section 11).
- The 1273043 `ItemRegistryUpdate` pattern was not checked (the `items.loading` flag only gates readiness; the
  service also waits for a stable item count).
- New items in random-loot pools and drop tables (section 7 covers registries, names, icons, crafting).

## 7. New items and recipes at run time (EMF §2.4, done) **[dis] [refl] [rt]**
Server 1285601 RVAs, client 26404966 in brackets. Code: `native/services/content/newcontent.cpp`; usage:
docs/kiln/services/content.md "New items and recipes".

### Item registry insert
- `ItemRegistryFind` → `HashMap::find` `0x92d900` [client: same shape]: `slot = key & (cap-1)`, test the bitset bit,
  compare `keys[slot]`, `slot+1` with wrap-around, stop at the first clear bit; no tombstones **[dis]**.
- ItemRegistryUpdate phase 1 (`0x96ac9d..0x96acfd`) inserts each loaded ItemInfo exactly so: slot finder `0x94fb10`,
  `bts` the bit, `inc [map+0x54]`, key = `ItemInfo+0` (itemId), value = the ItemInfo pointer (captured as
  `content/items.map2` = `items.map` = 0x38) **[dis] [cap]**. kiln.content writes value, key, then the bit
  (`lock or`) and the count, in Pre on the world's own thread, and keeps the game's load factor (refuses beyond
  cap/2: the game reserves 2 x next_pow2(n), 16384 slots for 4213 items).
- The other maps of the registry, filled from the resource (phase 0 `0x96ae3a..`): `+0xe8` load entries (GUID →
  resource handle, 0x30-byte entries at `+0x128`), `+0x90` (sized by itemRefs), `+0x1f0` / `+0x248` (sized by the
  resource's second / third arrays), and two side maps phase 1 fills only for voxel (`+0x140`, key = byte
  `ItemInfo+0x454`) and overgrowth items (`+0x198`, byte `+0x4e0`). New items go into `+0x38` only: lookups by id
  (`ItemRegistryFind`, 341 callers on the client per EMF) find them; the voxel / overgrowth item of a material stays
  the base item's; the `+0xe8` entries own resource handles and are left alone (EMF's advice).
- validateItemStack keeps a stack when `ItemRegistryFind(id)` is non-null, so stacks of a registered new item pass
  every transaction; the lab never logged "Removed invalid Item from Stack" across a save and restart **[rt]**.
- Without the definition (a restart without the mod) the stacks are already gone right after the world loads: lab,
  a sword and 7 ingots saved in container 1042 read back as empty slots before any transaction, no game log line
  **[rt]**. The game drops unknown ids while loading the save, so the insert has to happen before it (it does: 0.3 s
  after the first step, the save is read ~11 s later).

### Cloning an ItemInfo
- `self_relative_fields("keen::ItemInfo")` walks the reflected struct (nested structs and static arrays): its inline
  part holds 20 BlobArrays and 1 BlobString (debugName) and no other self-relative kind (kinds 0x12, 0x13, 0x18,
  0x19, 0x1c, 0x1d and scalars only; offline walk over the exe's static reflection records, client identical)
  **[refl]**. The clone is the 2088-byte struct copied into memory within 2 GB of the base (§10; each i32 offset
  rebased to keep pointing at the base's blob data), then `itemId`, `objectId`, the `name` / `description` / `lore`
  LocaTag references (new GUIDs derived from the item GUID; tag id = FNV-1a of the GUID), `debugName` (a BlobString
  into the clone's tail) and the definition's field values. **[rt]** "keen::ItemInfo 2088 bytes (21 blob fields
  rebased per clone)"; a Bronze Sword clone with dmgMod 1.75 / Rare was given as gear (level 5, item entity) and read
  back; flags (HasPIDE, IsSalvageable) and category come from the base.
- One clone per base ItemInfo pointer, shared by the worlds that load the same resource (EMF: both worlds share the
  item data); a new session whose base moved gets a new clone. Old clones are never freed.

### Recipe registry insert
- RecipeFinishLoading (`0x96df10`) builds `+0x48` id → RecipeInfo* (same HashMap insert) and `+0xF8` workshop id →
  `SmallDynamicArray<RecipeInfo*, 512>`: values of 0x1008 bytes (`imul rdx, r8, 0x1008`), u16 count at `+0x1000`,
  limit `cmp ax, 0x200` → "SmallDynamicArray is out of elements" (captured: `content/recipes.workshops` 0xF8,
  `ws_stride` 0x1008, `ws_count` 0x1000, `ws_max` 0x200; the workshop map is reserved with capacity 0x40)
  **[dis] [cap]**. A new RecipeInfo (168 B) lives in Kiln's memory with its input (48 B each), output (24 B), props
  arrays and debugName right behind it (self-contained BlobArrays), and is appended to its workshop's array. Taking a
  recipe off (owner gone) shifts the array down; its id stays in `+0x48`.
- Server craft (`handle_crafting_events` `0x8ad90`, "[crafting] Invalid recipe id '%k'" at `0x8af2a`) looks the
  recipe up with RecipeFind (`0x940a30`), so the id map entry is what the server needs.

### Client: crafting UI **[dis client]**
- `unlocked_recipes_ui` (descriptor `0x1e32f40`, update `0x31b650`, flags 0x5; sys-read G38Knowledge, NpcRegistry,
  ItemKnowledgeDatabase, RecipeRegistry, WorkshopRegistry; sys-write G38UiPlayData; events-out KnowledgeGained)
  iterates **the RecipeRegistryResource array** (`RecipeAll` `0xe9a0b0`: `{resource+8 data, count}`, stride 0xa8),
  not the maps: a recipe only in the maps is never listed. (EMF's data-patched recipe was in that array and still
  hidden; **[inf]** its copied requirement failed the knowledge check below, not verified.) Per recipe: knowledge requirement (`0x2fc800`;
  `knowledgeOrQueryId == 0` → unlocked, no error **[dec]**), then for requirement-less recipes "is any input item
  known" (`0xe76f30(itemId, ItemKnowledgeDatabase)`: `+0x98` is the ItemRegistry, so an unregistered item
  is not known; a registered item without a knowledge record, or whose record lacks the lock flag (`& 8`), is known,
  else the player's knowledge decides **[dec]**; corrected in 8.4), then
  workshop lookup (`0xe89bb0`); the recipe id goes into a per-workshop
  list in G38UiPlayData (`+0x60` / `+0xb8` / `+0x110`, 0x818-byte arrays of u32, 512 max).
- `RecipeAll` has two callers, both client UI and read-only (`0x31b6fb` this loop, `0x2c51cb` a cooking lookup). The
  hook returns a copy of the array (each copy's 4 self-relative fields rebased) plus the new RecipeInfos, cached
  until the source or the set changes.
- The loop runs only when G38UiPlayData's cached versions (`+0x3018` / `+0x301c`, captured `content/ui.version_a/b`)
  differ from the player's knowledge versions: after adding or removing recipes in the client world the service sets
  `+0x3018` to 0xFFFFFFFF (a u16 version can never match), so the lists are rebuilt at the next UI update.

### Client: the crafting menu **[dec client]**
- The menu (builder `0xb80050`) reads the unlocked list of the station's workshop from G38UiPlayData, but what it
  shows comes from its UI configuration: `0xd5ade0(lists, …, workshopId, …)` takes `cfg = *(*(0x283f4a8) + 0xc8)`,
  finds the workshop id in the u32 BlobArray at `cfg+0xf098` (48 workshops, id 0 = the player's own menu) and its
  category BlobArray in the parallel 8-byte array at `cfg+0xf0a0`; `0xd5abf0` walks the 0x38-byte categories,
  `0xd5ee20` their subcategories (BlobArray at category `+0x30`, 0x28 bytes each, name tag at `+0`, recipe-id
  BlobArray at `+0x20`) and keeps a recipe id when RecipeFind finds it and `0xd662d0` (unlocked) agrees. A recipe in
  no subcategory is never shown: this, not the knowledge check, is why EMF's data-patched recipe stayed hidden.
  `*(0x283f4a8)` is only valid while the UI builds (null in a client-world Pre), so the service patches the lists from
  a hook on `0xd5ade0` (captured as `content/CraftMenuCategories`, `content/UiApp`, `ui.app_config` 0xc8,
  `ui.menu_workshops` 0xf098; the strides are fixed constants). **[rt]** "crafting menu config …: 48 workshop(s), 48
  category list(s); workshops: 0 56d94f8 …" → "the crafting menu lists 3 new recipe(s) (1 of 1 subcategory list(s)
  rewritten)".

### Client: a station's screens and a workshop of a mod's own **[dec client 26430625]**
- A factory station's screen (`0xb9d0f0`) offers, while the station has no recipe chosen, the first entry of the unlocked
  list (G38UiPlayData `+0x2238`, a 0x818-byte u32 list) of the workshop in the station's `ClientCraftingInteraction`
  (`+0xc`, copied from the template's `CraftingInteraction.workshopId`). Its recipe picker ("Change recipe", `0xbb46e0`)
  calls CraftMenuCategories with the workshop at `+4` of G38UiPlayData `+0x2cc0` (the station's own) and titles the list
  with the name (`+0x18`) of that workshop's record in `workshop::WorkshopRegistry` (lookup `0xe89c90`), else with a
  fallback that shows "[INVALID UI STRING]".
- `workshop::WorkshopRegistry`: a game hash map at `+0x40` (bits `+0x48`, capacity `+0x50`, keys `+0x68`, values `+0x80`,
  count `+0x94`) of inline `keen::WorkshopResource` records (0x38 B). **[rt]** lab server 26430253: capacity 256, 51
  records; Kiln's records go in at 52.. and the server runs on.
- `unlocked_recipes_ui` (`0x31b730`) skips a recipe whose workshop has no registry record; with one, the recipe goes into a
  per-workshop list in a growable map (`+0x2240`, `0x2febb0`).
- So kiln.content gives a station's own workshop a registry record (a copy of its menu workshop's, named after the station's
  item) and an entry of its own in the menu configuration's workshops and trees (copied arrays; the tree takes the tabs and
  subcategories of the menu workshop that its recipes are placed in), and the station's template points
  `CraftingInteraction.workshopId` at it.
- "Special item acquired!" (`hudStrings.messages.specialLootAcquired`, FbUiBundle `+0x4380`): the pickup notice
  (`0xc22c80`) shows it for an item with item tag `dbb7fc02-04c8-43ad-acc3-0fa22233d71d` (`0xd53370` walks
  `ItemInfo.tags`, `+0x5e0`) when the stack's flag at `+0x39` is set, and for a Legendary weapon or gem. 151 game items
  carry the tag: production stations made at NPCs (Drying Rack, Charcoal Kiln, Smelter, Alchemy Station, ...), gems,
  the glider and grappling hooks, Shroud cores, NPC items. The Forge doesn't.

### Client: names and icons **[dis client]**
- LocaPool_lookup `0x12168e0` (EMF's pattern; absent on the dedicated server) `Result* (Result* out, LocaPool*, u32
  id)`: `Result = {u8 error; u32 @+4; const char* text @+8; u64 len @+0x10}`; id 0 → error 0x12, id == `pool+0x18`
  (0x69691905 = FNV-1a of the zero GUID) → a constant, then the three language slots (binary search over 24-byte
  `LocaTagResource`s, `0x12161b0`). The hook answers the definitions' tag ids first (an immutable map swapped
  atomically; strings never freed: the UI keeps the views).
- The UI's text getter (`0xaff910`) first asks `0x1216580` → **LocaRecord** `0x12165f0` `Result{u8 err; u32;
  const LocaTagResource* @+8}* (out, pool, id)` for the tag's record (24 B: id, text BlobString `+4`, arguments
  BlobArray `+0xc`, genericArguments `+0x14`) to check argument counts, and returns an empty string when there is no
  record, before it ever calls LocaPool_lookup. **[rt]** with only the text hook the item names stayed blank and the
  loca hook saw none of the new tags (2 M lookups, 0 answered); the item tooltip builder `0xb20020` did compute the
  new tag (`0xe94600` name, `0xe93540` description, `0xe94460` lore: FNV-1a of `ItemInfo+0x48/+0x68/+0x78` unless the
  item-knowledge record overrides). With a record hook (a synthesized 24-byte record + text per tag) the names show:
  "loca hook 2045566 lookup(s), 44972 answered with new texts".
- The UI texture cache get `0xa4e5f0` `(cache, key*, u8)`: key = `{guid[16], type u32 @+0x10, part u32 @+0x14}`
  (callers build 32 bytes with type 0xf9e86997 = UiTextureResource, part 0), FNV-style hash into a map at
  `cache+0x3550..0x3570`; a missing key is fatal: "corrupted game ui texture: %k" (`0xa4e93b`). Ten call sites in five
  UI functions. The hook copies the key and replaces a new item's GUID with its base item's before the lookup.

### Runtime (client 26404966) **[rt]**
```
new content on (workshop lists +0xf8, 512 x 4104 B); client parts: loca on, item icons on, crafting UI on (+ refresh)
new content: item Kiln_Sample_FrostEdge (0xdc853d25, …) added to the server world's registry (clone of Weapon_T1_1H_SwordEpic_01 at 000002001EA00840)
new content: item Kiln_Sample_FrostEdge (0xdc853d25, …) added to the client world's registry (clone of Weapon_T1_1H_SwordEpic_01 at 000002001EA00840)
new content: the crafting UI sees 2545 recipe(s) (2542 of the game's + 3 new)
NewItems: starter kit for … (entity 1): Done 1/1 x 0xdc853d25 @ 1; Done 3/3 x 0xfaa382cf @ 1; Done 6/6 x 0x6b356a28 @ 1
(joined the lab)  new content: client world: 3 item(s), 3 recipe(s) added, 3 recipe(s) listed at their station
(joined the lab)  registries ready at step 4200 (159 ms after the client world's first step): 4216 items, 2545 recipes
```
The server and client worlds of a hosted game got the same clone address: they share the base ItemInfo memory (EMF).
Screens: names, descriptions, icons and stats in the backpack; the three recipes under "Supplies — Utility";
crafting consumed the inputs and gave the outputs, hosted and on the dedicated lab server.

### Runtime (lab newcontent, server 1285601, no player)
```
new content on (workshop lists +0xf8, 512 x 4104 B); client parts: loca off, item icons off, crafting UI off
new content: keen::ItemInfo 2088 bytes (21 blob fields rebased per clone), keen::RecipeInfo 168 bytes (4), input 48 B, output 24 B
new content: item Kiln_Test_Emberblade (0x496358d0, 59a6d47d-0b55-4211-bfd0-16e9bb6e12c9) added to the server world's registry (clone of Weapon_T1_1H_SwordEpic_01 at 000000007CAF0000)
new content: server world: 3 item(s), 2 recipe(s) added, 2 recipe(s) listed at their station, 0 taken off (definition version 7)
registries ready at step 12 (335 ms after the server world's first step): 4216 items, 2544 recipes ...
PASS world load: recipe Kiln_Test_Emberblade_Recipe 0xd881b050 at the hand station: Material_T1_Wood_Logs x5, Kiln_Test_Ingot x2 -> Kiln_Test_Emberblade x1
PASS kiln.items catalog has Kiln_Test_Emberblade; items: 4216 in kiln.content, 4216 in kiln.items
PASS give 1 Kiln_Test_Emberblade (gear, level 5 Rare) into 1042: Done 1/1 x 0x496358d0 @ 1042 -> 1042:3 item entity 2542
PASS save requested: saved revision 3007 in 21 ms
(restart)
PASS after the restart: the new sword survived the save: 1042:3 item 0x496358d0 level 5 rarity Rare entity 1043
PASS after the restart: the 7 new ingots survived the save: 1050:0 x7
newcontent-test done: 24 PASS, 0 FAIL
```

## 8. References, languages, distribution, missing content

### 8.1 The loca language slot (client 26404966) **[dis]**
- `LocaPool_lookup` `0x12168e0` `(Result* out, LocaPool* pool, u32 id)`: id 0 → error 0x12; id == `pool+0x18`
  (0x69691905) → a constant; else it searches `pool+0xe0` (the **selected** language's slot, when its table `+0x20` is
  loaded), then `pool+0x40` (keenglish) **if `[pool+0xd8] == 0`**, then `pool+0x90` (the **fallback** language's slot,
  En_Us), then `pool+0x40` as the final fallback (error 3 "Loading" when keenglish is not loaded, 0x1f "Unknown Tag Id"
  when no slot has it). `LocaRecord` `0x12165f0` has the same slot order (`+0xe0`, `+0x90`, `+0x40`). Corrected
  0.2.0-dev.32.17 (client 26430625 **[dis]**, matching EMF's reading): this page called `+0xe0` an override slot and
  `+0x90` the current language's; the slot loader (`0x1216ff9`.., `0x1217097`) fills the slot `+0xe0` with the table
  whose language equals `+0xd8` (the selected language) and `+0x90` with the one whose language equals `+0x88` (the
  fallback language, En_Us, written when the pool is made). A selected language with no table leaves `+0xe0+0x20` null:
  the player then sees the fallback language's texts. The per-slot search the lookup calls, `LocaSlotFind`
  (`0x1216280` on 26430625) `bool (StringView{const char*, u64}* out, Slot*, u32 tag)`, reads one slot's table.
- `pool+0xd8` is the current **keen::LanguageId**. `0x1216b60` `(pool, u32 lang)` sets it (`cmp [rcx+0xd8], edx; je;
  mov [rcx+0xd8], edx`) and reloads the language slot; its only caller `0x850d45` passes the user's choice
  (`[settings+0x1d8]`, 0 = the system language from `0x907be0`). The pool constructor `0x1215d20` writes it from its
  4th argument. The slot loader (`0x1216e00`, `mov r9d, [rdi+0xd8]` at `0x1216fc7`) walks the
  `LocaTagCollectionResource.languages` BlobArray (`keen::LocaTagCollectionResourceLanguage`, 0x28 B: language id
  `+0`, content reference `+8`) for the entry whose id equals `+0xd8`.
- **One pool per process** (client 26430625, **[dis]**): the constructor (`0x1215df0` there, `0x1215d20` on 26404966) has
  one call site, `0x852b01` in the app's start-up, which stores the pool at `gameApp+0x352b8`; the UI reads it as
  `GameUiData+0x33ce8` (docs/re/game-ui.md). `LocaPool_lookup` (`0x12169b0` on 26430625) and `LocaRecord` (`0x12166c0`) are
  each reached through three small wrappers. So kiln.content's `text()` (0.2.0-dev.29.18) keeps the pool its loca hooks
  see and calls the lookup on the game client's main thread only, where the game also switches the language (`0x1216b60`,
  from the settings) and its UI looks texts up every frame.
- Sigdb: `@content/LocaLookup.language` (scope LocaLookup, `48 8D 6E 40 39 BE {content/loca.language:d32} 75`),
  feature `content.loca_language`. Since 0.2.0-dev.32.17 feature `content.loca_tables` (kiln.content's text_language()
  and item_name()): `@content/LocaLookup.tables` and `@content/LocaLookup.fallback` (scope LocaLookup: the two slot
  searches, capturing `content/loca.active_slot` 0xe0, `content/loca.fallback_slot` 0x90, `content/loca.slot_table`
  0x20 and `content/LocaSlotFind`), `@content/LocaLoad.languages` and `@content/LocaLoad.slots` (the loader: second votes
  for `content/loca.language` and the slots, and `content/loca.fallback_language` 0x88). Same values on 26430625,
  27054636, 27063612 and 27093864; the dedicated server has no text pool.
- `keen::LanguageId` from the game's reflection (server and client the same) **[refl] [rt]**: 0 none, 1 en-us, 2 en-gb,
  3 de-de, 4 nl-nl, 5 fr-fr, 6 it-it, 7 es-es, 8 es-mx, 9 ru-ru, 10 pl-pl, 11 ja-jp, 12 id-id, 13 ko-kr, 14 ms-my,
  15 pt-pt, 16 pt-br, 17 th-th, 18 tr-tr, 19 vi-vn, 20 zh-cn, 21 zh-tw, 22 fr-ca, 23 es-419, 24 bg-bg, 25 cs-cz,
  26 da-dk, 27 fi-fi, 28 el-gr, 29 hu-hu, 30 no-no, 31 nb-no, 32 ro-ro, 33 sv-se, 34 uk-ua (35 = count).
- The hooks read `[pool + loca.language]` on every lookup and answer the definition's text for that language (per
  tag a table indexed by LanguageId, built when the texts are set; fallback: primary language, `en`, `*`).

### 8.2 Reference fields of `keen::ItemInfo` **[refl] [rt]**
- 60 16-byte fields are references (reflection kind 0x1C ObjectReference or a typedef of one / 0x1D): 27 distinct
  types among the values the game data uses. The pools kiln.content builds from every loaded ItemInfo (lab, 4222
  items): `keen::ObjectReference<keen::Model>`, `keen::ecs::TemplateReference`, `keen::PerkReference`,
  `keen::WeaponCategoryReference`, `keen::ImpactProgramReference`, `keen::SoundContainerReference`, ... .
- Weapons and tools: `equipment.visualEntity` (template; Bronze Sword `fc562683…`) + `equipment.equipmentEntityModelSetup.model`
  (`9c38c7f0…`, `isSet` true, offsets), `iconModel` = the same model. Armour: `equipment.visualModel` (the worn
  model, e.g. Armor_T2_Warrior_Tank_Chest `35be9681…`), no visual entity, `isSet` false, `iconModel` = the same model.
- Perks: 6124 non-empty `perkReferences[i]` slots, every one with `perkIds[i] == FNV-1a(perkReferences[i])` **[rt]**
  ("perk slots 6124 (id = FNV-1a(GUID) in 6124)").
- Writing them into a clone before it is inserted: lab, `Kiln_Kitbash_Sword` (Bronze Sword base, model of
  Weapon_T4_1H_SwordEpic_02, perk 0 of Weapon_T5_1H_SwordEpic_01) "21 reference / visual field(s) from kitbash",
  registered, given as gear, read back.

### 8.3 Who reads the references (lazy or cached) **[dec] [dis]**
Server 1285601 / client 26404966 RVAs. Ghidra 12.1.2 decompiles + capstone displacement scans of every function;
offsets from the client's reflection of `keen::ItemInfo` (`+0x20 overridePickupModels` BlobArray, `+0xd0
weaponCategoryReference`, `+0x118 blendShapeMask`, `+0x11c hideMask`, `+0x128 impactEntity`, `+0x138 program`,
`+0x148 visualEntity`, `+0x158 visualModel`, `+0x4b8 equipment.visualModels` BlobArray of 20-byte `{u32 mask, Guid}`,
`+0x4f8 equipmentEntityModelSetup`, `+0x54c pidEntity`, `+0x56c iconImage`, `+0x57c iconModel`, `+0x58c iconScene`,
`+0x608 perkReferences[5]`, `+0x658 perkIds[5]`, `+0x74c collectionInfo{isOverrideModelSet, overrideModel +0x750}`).

| field | consumer | lazy / cached | after a write on an item in use |
|---|---|---|---|
| icon (the UI texture under `objectId`) | item-slot widget `0xd085c0` → `0xa4e0e0` → UiTextureGet `0xa4e5f0`; the cache's key set is filled once (`0xa560a0`, flag `cache+0x36c0`) from ListKeys(0xf9e86997): every UiTextureResource in the resource directory; records resolve on first use | per GUID | nothing (Kiln's alias table) |
| `iconImage`, `iconScene`, `equipmentEntityModelSetup.*` | no reader in either exe | - | - |
| `visualModel`, `visualModels[]`, `hideMask`, `blendShapeMask` | client `render_equipment_models_ag2` (`0x3891e0`, body `0x3899e0`): per frame `0x384340` resolves the slots → ItemRegistryFind; `0xe8fd20(out, ItemInfo, bodyFlags, slot)` = `visualModels[]` entry matching the body, else `visualModel`; compared by GUID value with the instance cached per slot (`RenderEquipment+0x60+slot*0x10`), re-created by GUID on change | per frame, by GUID | nothing |
| `visualEntity` (weapons: the held model) | server `equipment_visuals` (`0x147640`, helper `0x146080`; client copy `0x388520` when hosting): spawns the template per equipment slot (queued create `0x95f710`), caches the entity id in Equipment `+0x320...` | per slot, an entity | unequip / equip |
| `impactEntity`, `program` | server `equipment_impacts` (`0x147330` → `0x145a10`, 11 slots `Equipment+8+slot*0x48`): when the slot's item id changes, destroys and spawns `impactEntity`, binds `program` (`0x146430`); attacks copy `+0x110..+0x147` per request (`0x3f6a0`) | per slot by item id; attacks live | re-equip |
| `iconModel`, `overridePickupModels[]` | `pickup_item_model_setup_static` (client `0x341ff0`, server `0x101730`): a random override, else `iconModel`, as the dropped item's ModelDynamic; `render_collection_models` (client `0x3143f0`): `overrideModel` when `isOverrideModelSet`, else `visualModel`, else `iconModel` | per pickup entity / per collection slot | new pickups; re-place on the shelf |
| `perkIds[i]` | `rebalance_perks_and_level` (`0x1acba0`), the perk attribute sums (`0x192250`): `PerkRegistryFind(perkIds[i])` (`0x93f8f0`, map `+0x90`) | live | nothing |
| `perkReferences[i]` | createPide (`0x1b1920`): `perkReferences[rarity] != 0` grants `PerkContainerNew` (docs/re/items.md section 10) | per new item entity | new item entities |
| `weaponCategoryReference` | copied into spawn / impact requests (`0x3f6a0`), looked up per attack (`0x42390`) | live | nothing |
| `pidEntity` | createPide spawns it at commit (`0x1b1e55`) | per new item entity | new item entities |

- The PerkRegistry keys perks by `FNV-1a(perk GUID)` (preload `0x96ca40` stores `GuidToItemId(perkGuid)`), so a
  kitbashed slot writes the GUID and that id together.
- `keen::ObjectReference<keen::Model>` resolves to the **`keen::RenderModel` of the same GUID** (render system
  `0x101af0`: Find key `{guid, 0x177394c7, 0}`); templates are all loaded at world init (12,269); perks at PerkRegistry
  load; RenderModels and UI textures on first use from the resource directory. Loading an ItemInfo loads none of its
  references. So "a GUID some loaded item uses in a field of the same type" is a resource the directory has (the game
  data ships it); the validation pools rely on exactly that.
- Resource system: `ItemRegistry+8`; Find `0x829cd0` / client `0x1080a80` (slot `+0x7d8`), GetData `0x829810` /
  `0x10805c0`, ListKeys `0x82a9a0` / `0x1081750`, Release `0x82cf10` / `0x1083cc0` (not used by kiln.content yet: the
  pools need no call into the game; a mod's own resources come through kiln.assets' `resource_read`).
- Consequences for the model bundle (refs.cpp): weapons need `visualEntity` (the held model is that entity),
  armour `visualModel` **and** the `visualModels[]` list (per body type), a dropped item `iconModel` /
  `overridePickupModels[]`; the icon is only the UI texture alias.

### 8.4 Loot, drop tables, knowledge, traders **[dec] [dis] [rt]**
- **Random loot has no pre-built pools.** Every roll (container fill `0x16ccb0` from `random_loot_on_interaction`,
  single slot `0x16d020` from `random_pickup_loot_spawner`, from random drop-table stacks (`item == 0`) and the
  destroy path) reads the candidate list through the getter **LootItems** `0x93d3c0` (client `0xe960b0`, 1273043
  `0x9333d0`): `{data, count}(out, lootRegistry)` = `LootableItemsResource.items` (`lootRegistry+0x38` → data `+0x14`,
  BlobArray of 36-byte `LootableItemInfo`). Each entry with non-empty label groups that match the container's tags is a
  candidate (weight = tag × label weights), then rarity (`globalRarityDropRates`), a weighted pick, the shufflebag
  re-draw from the same list (by `shufflebagType`, scratch bitsets sized per roll), and finally `LootFind(itemId)`
  (map `+0x40`) for uiRarity and stack sizes. Nothing per item is cached; the `+0x98` map holds label weights.
- kiln.content (feature `content.loot_new`, sigdb `content/LootItems` with `content/lootreg.data` 0x38 and
  `content/loot.items` 0x14): a definition's copy of its `like` item's entry (label BlobArrays rebased) goes into the
  loot map, and the hooked getter returns an immutable copy of the array (headers rebased) plus those entries. Lab
  **[rt]**: "random loot rolls see 4214 item(s) (4213 of the game's + 1 new)"; 20 spawned `LootContainer_*` entities
  made 4 rolls through the getter, all 4 with the new entry; the self-check (getter called through the hook +
  LootFind) `{"count":4214,"newAtTheEnd":1,"lootFind":1}`.
- **Drop tables**: `applyDefaultInventory` (`0x19b830` / `0x19bc90`) acquires the table, walks it from the root group
  (`0x1a1cb0`, headers re-read at every visit), releases the handle (`h+0` resource system, `h+0x10` id; `h+8` data
  is not used for the release). Selector groups (`0x1a2140`) pick by weight among at most **64** entries (stacks'
  `weight`, child groups at 100). The stack applier `0x1a1d70` rolls `spawnProbability`, then resolves **`item` by id**
  (ItemRegistryFind; the `itemRef` GUID is never read; unknown id: skipped silently), count in `[countMin,
  countMax]` scaled by Loot Amount. Nothing cached between applications. Lab **[rt]**: the scavenger's table
  `a20e8eae…` with a child group of two new stacks rolled "Material_T1_Metal_Scraps x12, Kiln_Kitbash_Token x6,
  Kiln_Kitbash_Coin x4" (Loot Amount 2).
- **Item knowledge** (correction to section 7): in the known check `0xe76f30(itemId, ItemKnowledgeDatabase)`
  (server `0x91e050`), `db+0x98` is the **ItemRegistry** (its `+0x38` id map), not a knowledge map. An item that is
  registered and has no `ItemKnowledge` record in the resource (StaticHashMap, 8192 buckets, `ItemKnowledge` 56 B:
  `lockedKnowledgeMask` bit 3 = recipes) **is known**; with a record the player's flags (G38Knowledge, keyed by item
  id) decide. New items have no record: known, names shown, requirement-less recipes of only new items listed. There
  is no item codex (`journal_ui` is quests and lore; collections sort by `ItemInfo.collectionInfo`).
- **Traders**: `handle_crafting_events` (`0x8ad90`) checks no workshop (only workshops `0xb326e042` / `0x6f7d5d2f`
  need a permission bit): a recipe with the fisher trader's workshop id `0xc4acc104` is accepted like any recipe. Lab
  **[rt]**: `Kiln_Kitbash_Trade` at `0xc4acc104` registered and listed in that workshop's array. Whether the barter
  screen is the crafting menu config (workshop list at `cfg+0xf098`) is open (client).

### 8.4a How many random items an opened container rolls **[dis] [rt]** (server f0d824be, build 26430253; the program lists also on 3eda8e4e)
Lane research-loot-rolls (12-07), the disassembly of `0x1ab520`, `0x16ccb0`, `0x16ae30`, `0x16bde0` and three bots-only lab runs.
- **Where the count comes from.** `random_loot_on_interaction` (`InteractionAcceptedEvent`) is the one program that fills an
  opened container with random items. It reads the opened entity's `RandomLootSlotCount {slotsMin, slotsMax}`,
  `RandomLootPlayerScale`, `RandomLoot`, `Level` and `SceneLootNodeId`. The producer `0x1ab520` builds its inputs: min and max
  are the component's two bytes (defaults 1 and 1 without it), the **cap is `InventorySetup.availableSlotCount`** of the entity
  (`[rbx+0x52]`, `0x1ab8d9..8f4`), the players are `max(1, RandomLootPlayerScale.playerCount)`.
- **The count** (the fill `0x16ae30`, called from `0x16ccb0`): U = min(cap, max + players - 1). With U <= 0 or U < min the
  container gets **no random items** (`0x16b020..02d`); else the count is c = min + i with weight 0.6^|i - (players - 1)| (the
  constant at `0xbdb5ec`, pow at `0xb65640`), items placed from forwarded special labels counted off. With one player the
  minimum is the likeliest count (1..4 averages 1.90, 2..8 averages 3.30). So a minimum above the slot count is not clamped:
  it empties the roll.
- **Which entity holds the numbers.** A creature: its own `RandomLootSlotCount` (copied from its template at spawn); the body, or
  the `LootContainer_Enemy_*` it drops (elites and bosses), takes **the creature's** count. A world chest and a placed loot
  container: the template's value, taken whenever the entity loads (a chest already opened keeps its items, and showed the new
  bytes after a restart: it keeps no copy of its own). The other loot programs (`spawn_random_loot_on_destroy`,
  `random_pickup_loot_spawner`, `random_loot_entity_spawner`) never read the component: one roll each.
- **Templates (kfc over the server's archive).** 1022 templates hold `RandomLootSlotCount`: 312 with an `InventorySetup` (the
  chests and loot containers): `availableSlotCount` is 8 on 275 of them, 4 on 13 QUEST lore objects, 12 and 10 on two old
  player chests and 16 to 104 on the other 22; and 710 without one (the creatures: the container their death makes is not in
  their template, so a creature template has no slot count to read). `InventorySetupOverwrite.genericSlotCount` repeats
  `genericSlotCount` in every template that has both.
- **Lab [rt]** (a chest's template edited by a data pack from the start of a fresh world): the five silver-family chests of the
  scene gave 4 gear vanilla and 11 with every count doubled (`silver_noMultiplayerScaling` 1..1 gave 1, doubled 2..2 gave 2);
  every container read `availableSlotCount` 8. A lab-spawned entity rolled no items (its tags match no loot item without a scene
  node), so enemy item counts were never counted: only the doubled bytes on the creature and its drop container.
- **Lab [rt] 2** (lane loot-registry, 12-07, f0d824be, a pack of storage edits from the start of a fresh world, 40 placed loot
  containers around a bot, each opened once): `loot.slots.min` = `max` = 2 on `silver_noMultiplayerScaling` gave 2 gear on both
  chests that were opened (vanilla 1; the entity's component read 02 02 at the opening); `{mul: 2, max: 8}` on the enemy corpse
  containers put 2 and 8 in their components (read at the opening; the rolls stacked into 1 or 2 slots, never past 8); the registry's
  own read-back gave `slotsCap` 8 on a silver chest, a wood chest and a goat corpse and 24 on a player chest
  (`Prop_Decoration_T1_Storage_24`). **`RandomLoot.disableRandomLoot` set from the start on `LootChest_Random_wood` changed
  nothing**: all six of that chest that were opened gave their 2 or 3 random items (the flag is read by the kill of a creature, not by
  the fill). **Every player chest holds a `RandomLootSlotCount` of 1..4** (and no `RandomLoot`): the numbers exist and nothing
  rolls them; 17 of the 24 templates whose slot count is not 8 or 4 are player chests; the other 7 are 5 dev cheat chests (24 to 104), a
  test chest and a Vukah player template. 80 of the 312 hold no `RandomLoot`, 283 inventory templates (stations, villagers, feeders) hold no count.
- **Kiln's side** (0.2.0-dev.32.28): `storage.loot.slots.min` and `.max` write the chest or container
  template's `RandomLootSlotCount` (regmap/common/storage.json, the live back-end: the fill reads the entity's
  component, taken from the template whenever it loads); `storage.loot.disabled` (`RandomLoot.disableRandomLoot`) is held as
  unproven: the fill never reads it (the kill does, docs/re/creatures.md 6), and the lab confirmed it (Lab 2 above); `loot.slotsCap` on storage and creatures reads
  `InventorySetup.availableSlotCount` (read-only; a creature template has none, so it reads null there). Kiln refuses nothing about a
  minimum above the cap (mechanism, not policy); `kiln lint` KL409 points at an absolute minimum or floor above 8.

## 9. A client world's first steps, and item ids the client does not know (client 26430625) **[dump] [dis] [rt]**
Evidence: minidumps, kiln.log and the game's log of the crashes.

### The crash: `enshrouded.exe+0x3834a4` on a join
- **Where**: program `apply_armor` (update `0x387c50`, descriptor `0x1dfd5b0`; query SlotSelection + ArmorPoints; singletons
  BalancingRegistry, PerkRegistry, `g38_items::ItemRegistry`, `impact::AttributeRegistry`; reads Inventory, ItemState, Level,
  PerkContainerNew). It calls `0x383350` per equipment slot: 2..6, 0 (the held weapon: inventory slot 0x19), 7, ...
- **The unchecked read** **[dis]**: `0x383350` gets the slot's stack, then the item's level through `0x3b7fb0`, which reads the
  item entity's `Level`, and only without an entity falls back to `0xe8f480`, a registry lookup that fails softly (error 0x1f:
  slot skipped). With a level it calls `ItemRegistryFind` (`0xe94470`), keeps the result in `rdi` unchecked, reads the entity's
  `PerkContainerNew`, and with at least one perk reads `[rdi+0x658]` (`perkIds`). So NULL only faults for an equipped item with
  an item entity, a level and a perk.
- **Crash 1 and 2** **[dump]**: `rdi` = 0x658, `rbp` = 4 perks, stack `{inventory 0x5185 slot 6, id 0x723a87fa (Glacier), item
  entity 0x5180, count 1}`, level 0x36. Registry `[ctx+0x50]` = 0x3004ee53778 in both. Stack through
  `0xa00de0` → `0xa283c0` → SimStep: the first prediction step; the log ends at `prediction world ... started`.
- **Not stale state**: entity 0x5180 and inventory 0x5185 fit the lab's numbering of that join (its `DefaultImpact` entities are
  20875.. = 0x518b.. at 00:34:43.716, the hosted session before it had 6589..).
- **Registries** **[dis]**: a client world creates its own ItemRegistry (`0x3a6224`, `0xe7e560`) and registers the singleton
  (`0x3a7c5d`); teardown destroys it (`0x3a99b0`). The prediction object has no registries: WorldCreate points its storage at the
  client world's tables (`0x983f6b..0x983fe7`), and its entity lookups (`storage+0x30` → `world+0x400`) read the client world's
  entities. There is a third, process-long ItemRegistry in `Game_ClientPermanent` (`+0x238`, vtable `0x1d68ea0`), updated
  at `0x851aa6`; no world reads it.
- **Order in a frame** **[dis]**: the client world's update `0xa1fae0`: when the tick changed, `0xa00de0` steps the prediction world
  first, then SimStep of the client world. Kiln's add used to run in the client world's Pre, so the first prediction step ran
  without the new items in every session.
- **Why not every join crashed: open.** Runs seen: joined as first world OK (one of the two runs had the item);
  joined after a join CRASH; joined after two hosted worlds CRASH; hosted as second world OK. So the first prediction step needs the
  item entity to be there, and that held only in those later joined worlds. Seen but not explained: first worlds go `Load -> Play/0`,
  later ones `Load -> Play/1` (hosted session 2 too, which did not crash); Play to first step was 65 ms in both crashes and
  47-53 ms in the runs that survived. Nothing Kiln keeps across worlds is read before the crash: Kiln's first client-world code
  (its Pre) runs after this step. The fix does not depend on the answer.

### Who else reads a missing entry **[dis]** (scan of the direct call sites, `0x...` on 26430625)
| lookup | sites | result |
|---|---|---|
| `ItemRegistryFind` `0xe94470` | 478 | 372 tested right away; 19 dereference at once (UI and simulation: `0x2251be`, `0x2e5737`, `0x3feeba`, `0xb1a4d2`, ...); 30 pass it on, 57 not classified; `apply_armor` is among the ones passed on (`0xe6e1a0` checks, its own later read does not). Not fixable per site |
| HashMap find `0xe86770` (the small getters) | 17 | all tested |
| `PerkRegistryFind` `0xe986a0` | 7 | all tested |
| `getBuffType` `0xe8c5c0` | 32 | 24 tested, 8 passed to `0x3b3540` / `0x3b6910`, which test it |

The scan is a linear look at the instructions after each call; it can misjudge a site, so these are counts, not proofs.

### An item the client lacks
The server sends ids, never definitions (section 5). The character is the client's file (docs/re/characters.md), its inventory goes
to the server at login, and the server validates stacks (`0x1af860`: validateItemStack, `0x1b7f10`, then "Invalid Item Stack"):
| case | server | client |
|---|---|---|
| the server lacks the mod, this client has it | **[dis]** the stack is dropped at validation, not run here | never sees the id |
| this client lacks the mod, the server has it, `"clients": "mod"` (policy warn lets it in) | keeps it | every lookup misses, for good. A Kiln client: kiln.content answers. A vanilla client: `apply_armor` faults on that item when it is equipped, **seen** (below); since then the server refuses it first unless `modSync` is off (docs/kiln/network.md "Clients without Kiln") |
| `"clients": "kiln"`, or a placeholder of the server | keeps it | misses until `@definitions` arrive after the handshake |
| both lack it, the world recorded it | placeholder `[Missing: mod:item]`, stacks kept | placeholder through `@definitions` |
| both lack it, no record | dropped when the save or character loads (section 7) | never sees the id |

Kiln's placeholders are server-side records, so they never covered the client's first steps. kiln.content answers those misses itself
(docs/kiln/services/content.md, "Client worlds").

Not every miss is a mod's item **[rt]**: the game's data has 4268 keen::ItemInfo resources and its ItemRegistryResource lists 55 fewer
(test and deprecated items), and the client world asks for one of those in every session logged since the answers went in: 0x4ef84410,
`Armor_Tint_TEST` (`0db73baa-80e3-45a2-b8ce-36470aead35e`). Without Kiln that lookup gets NULL and the game goes on, so
kiln.content answers only ids that are no ItemInfo of the game's data (`resource_list` of `keen::ItemInfo`, item id = FNV-1a of the GUID).

Since null-item the answer is a copy of Kiln's null item on the real item's own base (docs/kiln/services/content.md, "Missing mod items:
kinds, texts and the lacking set"), and the server no longer remaps a Kiln client that reports it shows what it lacks (no version number:
the release stamp adds it). The unchecked read above needs a non-NULL record; the copy is a complete game record (the id, the null item's
GUID, name tag and perks laid over a game record of the item's own kind), and a client that cannot make one gets the null item's own
record, never NULL. What the armour step then does with an item entity that has a level and perks while the record has none is not
known: **[rt]** only on the host test (`itemfind-test`); the 5:58 PM scenario (a hotbar item with a level and a perk) is a real-client check.

### A client without Kiln **[dump] [log]**
Vanilla client (play-once), a character with the Epic Glacier equipped, a lab: `exe+3834a4` reading 0x658, `rdi` = 0x658, the stack through `0x387d42`, `0x9af2e3`, `0xa2c87f`, `0xa011be`,
id 0x723a87fa in `xmm0`. No kiln.content there to answer the miss, so the "not run" row above is now run. Its neighbours in that session crashed earlier, on a template the client lacks
(docs/re/network.md "Vanilla clients"), so both faults are possible on a vanilla join and which comes first depends on the data.

The server can't take this path away from a client it lets in: the item is on the client's own character and only a client with kiln.content answers the lookup.
- Refused clients: never reach it. The refusal happens before any world data ([dis], client check 2 in docs/re/network.md).
- Let-in vanilla clients (`modSync: off`, or a mod that adds items and doesn't state `clients`): can still crash here. That's a stated limit, not a bug to fix on the server.

### Checked without a client **[rt]**
Lab `join-crash`, server 26430253, `<kiln>/data/content/early-test` (the client path on the server world, on the same game functions with the same
prologues): the binding comes before the world's first step and names the right world, the insert runs at registry load, the lookup's self-check
goes through the game's own entry, and newcontent-test still passes:
```
new content: server world 00000000B2410080 is being set up (session 1 next): its item registry is 00000000F070BDC8; definitions go in when it finishes loading
tick: server world 0xb2410080 started (session 1, thread 388)
new content: unknown item ids are answered in this registry (00000000F070BDC8; self-check through the game's lookup: ok)
new content: server world 00000000B2410080: definitions registered 258 ms after its first step (...; at registry load): 2 item(s), 2 recipe(s)
newcontent-test done: 24 PASS, 0 FAIL
```
Not checkable there: a client world, a prediction step, a second world in one process, a held item.

## 10. Near memory and how much fits **[rt]**

Lists inside game data are self-relative: a `BlobArray` is `{i32 offset, u32 count}` and a config element holds an i32 too. So Kiln's copy of a list has to be
within 2 GB of the field that points at it. Every caller of `near_alloc` either checks the offset (`rebase`, `cm_point`, "out of reach" errors) or writes inside one block.
`near_alloc` used to promise 1.5 GB.

Server under Wine, lab with about a dozen mods. By the time definitions go in, the low 4 GB are nearly full: 1 GB of pools from `0x10030000`, the 490 MB read-only resource
mapping, a 2 GB block at `0x7fff0000`. What is left is a few MB of holes that move between runs, some of them 1 MB thread stacks that come and go.

- A skill node low in memory (`0x1714260`, `0xd7a83f0` in two runs) had nothing free within 1.5 GB. `pack ...: no memory near the configs`, with or without item blocks; whether
  a run hit it depended on the layout. Picking the nearest chunk did not help. Reaching 2 GB less 16 MB did: its list went to `0x7f4e0000`, 1.77 GB away.
- 100 each of items, weapons, armor and wands: `nothing free within 2 GB` on the first allocation, with no chunk yet. Loading more managed code had used the holes first.
- So kiln.content sets aside 128 MB at boot, at the first free of `0x78000000`, `0x70000000` and lower, and commits 256 KB at a time. From there 2 GB covers nearly all of the low
  4 GB. The game then puts its resource mapping elsewhere (`0x7fff0000`), with no change seen in any lab suite. A client has not been checked. Where the block is out of reach,
  a chunk is searched for around the target as before.
- A clone served by kiln.assets lives in the ordinary heap, above 4 GB at this load, where 8 GB of allocations can leave no hole within 2 GB. It has 8 KB of spare room at
  the end of its own resource for the lists its rules add.

### Native Windows: the arena was out of reach (GitHub issue 14, fixed in dev.22) **[log]**
A dedicated server on Windows 10 (build 26430253, started directly) parsed a pack's cloned item and recipe and registered neither:
```
near memory: 128 MB set aside at 0000000070000000
near memory: nothing free within 2 GB of 0000000152F5D230 for 2112 bytes (0 chunks)
new content: item KilnTest_WispBottle (8b60593c-...) not registered in the server world: no memory near the base item
near memory: nothing free within 2 GB of 0000000160A80F00 for 384 bytes (0 chunks)
```
There the item data was at 5.3 GB and the recipe data at 5.8 GB (the server world at 6.9 GB; 4.4 GB working set, 11.9 GB virtual), 3.8 GB above
the boot arena, which was put where the Wine layout needs it. `reserve_near` then found nothing. Two causes were possible and the report could not tell
them apart: a neighbourhood that is full, or a scan that gave up (it queried at most 4096 regions per direction). Both are covered now:
- **What must be near what.** Every clone (item, recipe, template, skill node, a rule's list) keeps the i32 self-relative offsets of the data it was copied
  from, so it must lie within 2 GB of that data; there is no single place for all of them, only a window around each target. The item data (the base
  item) and the recipe data of the report lie 0.2 GB apart, so one arena in reach of both serves both; targets in other resources (skill nodes,
  templates, the UI bundle) can need their own neighbourhood. A neighbourhood is "the window of 2 GB less 16 MB around the target".
- **When it can be reserved.** Only before the game allocates there. The first moment a target is known is the define, after the registry has loaded its
  resources (657 ms after the first step in the report), and by then the heap around the data has been filled: nothing near the registry or the world
  is a stand-in either (under Wine the registry is at 3.8 GB, the data below 0.3 GB). So the reservation is made at boot and the policy only scans as
  a last resort.
- **What is reserved at boot** (`native/services/content/nearmem.cpp`, `boot()`). The low arena (Wine) as before, then a ladder of arenas above 4 GB:
  from the first free run of 1 GB at or above the system's next default allocation (a `VirtualAlloc(NULL)` probe, never below 4 GB: whatever the runtime
  reserved before that is skipped) one 128 MB arena every 3.5 GB for 24 GB (7 arenas, 896 MB of address space, nothing committed). A stride under 2 x reach means every address from the first arena to the last arena + 1.98 GB has an
  arena in reach; a gap of 3.4 GB still holds the game's biggest blocks (2 GB). The ladder is relative to the system's own front, not to the executable image:
  the server's image (preferred base 0x140000000, 31 MB) is `DYNAMICBASE | HIGH_ENTROPY_VA`, so Windows can load it anywhere and it says nothing of where the data lands.
- **When nothing is in reach** `find` walks the window: both directions, the nearer side first, no limit of 4096 regions (the limit is now 262,144 regions
  a direction, which a 4 GB window of 64 KB regions never reaches), and reserves the first free run that holds the block (an arena of up to 8 MB
  of it, so one walk serves a neighbourhood). A scan that found nothing is remembered per 64 MB for 5 s, so a pack of hundreds of definitions does not walk the
  window for each; the failure is logged once per neighbourhood, with the target, the window, the regions seen on each side and why each walk stopped, the
  largest free run and why it did not fit, and the nearest arena (in reach / out of reach / full).
- **Wine reports a different `BaseAddress`.** `VirtualQuery` returns the start of the run on Windows, the queried page under Wine (`RegionSize` and
  `AllocationBase` are right in both). The old downward scan hopped by `AllocationBase`; a plain "step to the base of the last region" crawls a page at a time
  through a free run (520,192 regions for a 2 GB window instead of 32,512, found by the Wine test). So the part below the target is walked in blocks of
  64 MB, each upward from its start, and a used allocation is skipped whole.
- **Cost** (Wine, `tests/near_win_test.cpp`: 65,536 back-to-back 64 KB reservations around the target, no hole): the full window, 32,512 regions each way, takes
  0.31 s (4.8 us per region); with a hole 600 MB away the walk stops there after 51,585 regions (116 ms). A window the budget cuts short says so. The usual
  allocation takes no scan: a chunk or an arena in reach.
- **Evidence without a Windows machine.** `native/services/content/tests/run.sh` replays maps of address spaces on the host (the layout above with 4 GB of
  adjacent 128 KB regions and holes beyond 4096 regions: dev.21's scan returns nothing there, the new one finds the hole; the same layout filled
  completely after the boot arenas were reserved; the Wine layout with the real targets 0x1714260 and 0xd7a83f0; no hole; a hole that is too small; the budget;
  targets at the bottom and the top of the address space), each twice: with Windows' and with Wine's answers to a query.

Limits found by defining many blocks at once (whole lab mod set, server 26430253). All of them are refused by name in the log, none crashes:

| What | Limit | Why | Message |
|---|---|---|---|
| Template clones | about 730 (12,269 game templates, table of 13,000) | `TemplateInfo` array inline at `storage+0x280`; growing it later would move every `TemplateInfo*` | `the world's template table is full (13000 of 13000)` |
| New items | 3,979 (4,213 game items, 8,192 at the load factor) | the game reserves 2 x next_pow2(n) slots; Kiln keeps its load factor | `the map has no room left (count 8192 of 16384)` |
| New recipes | about 1,550 (4,096 at the load factor) | the same | `the map has no room left (count 4096 of 8192)` |
| Recipes at one workshop | 512 in all | inline `SmallDynamicArray<RecipeInfo*, 512>` | `the workshop list is full (512)` |
| Buff clones | 1,024 | Kiln's own: the buff collection's header is rebuilt for each clone defined while the world runs (once per turn at world load), so more costs near memory quadratically | `Kiln's buff collection is full (1024 clones)` |

Items, weapons and armor use no template. A wand attack or a spell uses two, a station one, so templates run out first for spells, and a workshop's list for crafted gear.

Near memory did not limit any of this: 16 MB with every table above full.

### Load time

A definition costs about the same however many are defined. From Kiln's start to the blocks' rules applied, with the whole lab mod set
plus N items, weapons, armor, statuses and wands (server 26430253, a busy machine, everything at low priority):

| N of each kind | Blocks | Before | Now | Of that, the mods' `OnLoad` (defining) |
|---|---|---|---|---|
| 250 | 1,251 | 33 s | 6 s | 12.3 s, now 0.3 s |
| 1,000 | 5,001 | 7.9 min | 11 s (25-28 s on a busier machine) | 289 s, now 1.4-5 s |

What grew with the number already defined, and what it does now:
- Finding a definition by name or GUID walked every definition, with two lower-case copies of each name, once for each base, recipe stack,
  name check and reference. An index now.
- A clone that a block defines (`GameDataRegistry.Define`) listed every clone definition as JSON to find the one it made, under the store
  lock. The define report carries it now.
- An item with references rebuilt the pools of loaded GUIDs from every item. They grow by the items added now.
- Each clone's registration walked and wrote out the whole store and rebuilt the buff collection's header. At world load clones register in
  turns of about 10 ms of the store lock, with one write-out and one header per turn.
- A write-out of the store walked every slot; it writes the slots that changed since the last one.
- Texts and icon aliases are maps the hooks read without a lock, copied on each change: each text copied the whole map. They are in 256
  shards now.
- `Content.Status()` and `Content.Ready` listed every definition to count them, and the definitions file for tools was listed every second.
  The count is taken when read, and a listing makes an entry again only when what it shows changed.
- An item the item map has no room for was tried again at every step.

The store lock: registering clones holds it a turn of about 10 ms at a time (one clone can take up to 80 ms). A mod's block rules go in parts
of 500 entries (40-80 ms each at 1,000 of each kind). The longest hold left is applying the data packs at world load: 0.1-0.6 s at 1,000 of
each kind, one hold for every pack file, most of it the lab set's largest pack. kiln.log has the breakdown at each start:
`load timing, definitions before the world`, `load timing, world load`, `store lock at world load`.

kiln.assets built its index of served resources again for every resource it was given and kept every old one: 4.6-8 s of the 1,000-per-kind
load for 3,097 clone resources, and the server grew to 6.6 GB. A put now adds to a small index of recent resources, and replaced indexes are
freed once no reader holds them ([assets.md](../kiln/services/assets.md)): 0.2 s, and 1.3 GB.

## 11. When the game reads the registry's last fields (server 26430253 `f0d824be…`, client 26430625 `5d9ef2f1…`) **[dis] [data]**
What registry-proof (31.x registry bundle) rests on for `items.block`, `items.comfort`, `items.fuel.burnTime`, the four loot
rows and `recipes.station`. Method: capstone over every `.pdata` function of both exes, memory operands with the
`keen::ItemInfo` displacements of the three setups (from both exes' reflection, layout `0x07009d37` on both: `fuelSetup`
`+0x6e8` {burnTime Time, energyOutput `+0x6f0`, isSet `+0x6f4`}, `blockSetup` `+0x6f8` {quality float, isSet `+0x6fc`},
`comfortSetup` `+0x790` {comfortAmount u32, isSet `+0x794`}), kept where the function also calls ItemRegistryFind (server
`0x93b5b0`, client `0xe94470`) or the hit reads a setup's two members; then the callers of LootFind (`0x92f940` / `0xe887a0`)
and LootItems (`0x93d3b0` / `0xe96190`). Listings and the scan's JSON: `dev31/out/registry-proof/re/`.

| field | reader | when | Kiln |
|---|---|---|---|
| `blockSetup.quality` | `impact_initialize`'s `0x191c10` (section 20 of docs/re/items.md: it writes the block and stamina configs of each used item) tests `isSet` `0x191cda` and loads `quality` `0x191cf2` into the new impact's block config (id `0xeb9596e9`, through `0x91ea30`); client twin `0x3f0990`, and four client tooltip functions (`0xb1e4b4`, `0xb8bbd0`, `0xd22f90`, `0xd9c751`) | each new impact of the item (a block, a swing) | `items.block`: read now, applies now, clientNeeds |
| `comfortSetup.comfortAmount` | a per-step program (server chunk `0x6664e`: IterNext, 16 slots of `0xa0` per entity, ReadOther, the slot's item id `+0x38` -> ItemRegistryFind) tests `isSet` `0x6679a` and reads the amount `0x667a7` together with the time since the slot's start; client twin `0x2539ee` (`0x253b3a`) | every pass, while the item is played (only the 15 instruments set it) | `items.comfort`: read now, applies now, clientNeeds |
| `fuelSetup.burnTime` | none in either exe: no qword read of `+0x6e8` on an `ItemInfo`; the only `fuelSetup` member read is `isSet` (server `0x7c95b`, client `0x26a17b`) in an inventory transfer handler (it decides whether an item is a fuel; the 16-byte reads of `+0x6e8` the scan also found are other structs: `0x8e4750` terrain, `0x214a18` another object) | never | `items.fuel.burnTime`: unproven with that reason (an edit would change nothing); 3 items set it |
| loot `stackSizeScalable` `+0x1e`, `stackSizeMaxScaled` `+0x1c` | the roll `0x16b5f0` calls LootFind at `0x16b6de` on every roll, tests `+0x1e` (`0x16b704`) and, when set, scales min and max by the world's loot amount (`[sys+0x3d0]`) through `0x16db30`: `min(max(round(n x amount), 1), maxScaled)` (a fraction rounds up by chance) | each roll | read now |
| loot `useUiRarity` `+5`, `uiRarity` `+6` | `0x16b5f0` `0x16b6ef`: with the switch on the stack's rarity is `uiRarity`, else the rarity the caller rolled, else 0 | each roll | `loot.fixedRarity`: read now |
| loot `rarities` `+4` (Bitmask8) | the container and slot rolls `0x16ae30` (`0x16aed2`) and `0x16d05b` (`0x16d11c`) call LootFind after the weighted pick and read the mask; `0x94efe0` picks one of its bits weighted by the container's rarity rates (`+0x3ec`, five floats), passed to `0x16b5f0` as an OptU8; `0x16bda0` reads it the same way | each roll | `loot.rarities`: read now. Section 2's "pools built at load" guess does not hold: nothing per entry is pooled (section 8.4 already said so) |

- **Rolls without a player.** Only two of the server's 420 drop tables hold a random-loot stack (an entry with no item):
  `game:base_lootchest_random_cairn_sarcophagus_wood` (chance 0.333) and `game:base_trashheap` (0.1). A default inventory
  never rolls one: the stack applier `0x1a1d70` takes the random path (the single-slot roll `0x16d020`) only when the
  application context has the loot generation system and the shufflebag (`ctx+0x20`, `ctx+0x28`, filled at `0x19bae7` from
  the caller's `+0x28`/`+0x30`), and the `default_inventory` program declares no `g38_loot::LootGenerationSystem` (its sys
  lists are empty in sigdb/programs): **[dis] [lab]** ten spawned sarcophagus containers with that stack at chance 1 stayed
  empty. The programs that do roll are `random_loot_on_interaction` (a player opens a container, chunk `0x16ccf3`),
  `spawn_random_loot_on_destroy` and `random_pickup_loot_spawner` (`0xebff0` / `0x1abdef` -> `0x16d020`). The last runs on
  its own: a spawned `Base_LootPickup_RandomLoot_Spawner` (spawnProbability 1.0, no labels of its own) given a creature's
  `RandomLoot.defaultLabels` rolls once and records the roll in its `PickupLootSlot` (`spawnItem` `+0x18`, level `+0x1c`,
  rarity `+0x1d`, amount `+0x1e`, the pickup it spawned `+0x10`). **[lab]** In the playerless lab it does not: 80 spawned
  spawners (ten each with the loot labels of eight creature templates) recorded no roll in 150 steps, so something in
  `random_pickup_loot_spawner` (interval 1, every step) waits for more than a spawn (a player's presence or the loot
  system's update; not traced). The proof producer keeps the harness (registry-proof-test, phase 2: it reports
  INCONCLUSIVE with that reason), and the loot rows' read times rest on the disassembly above, as `stack.min`/`stack.max`
  always did (their row has cited only `0x16b5f0` since R1, ede25e81). A lab with a player (or the trace of that gate) can
  show it.
- **The spawner's gates (review of registry-proof, 31.x) [dis] [lab].** The spawner chunk `0x1abdef` returns before any
  roll while `PickupLootSlot.genericPickupItem` (`+0x00`, a TemplateReference) is empty (`0x1abe7c`: `[slot+8] | [slot]`),
  then on `shouldSpawnItem` (`+0x14`) and a player-base test of its position (`0x209fa0` -> `0x208c60`), and right before
  the roll `0x16c050(out, LootGenerationSystem, key)` refuses (`out[0] = 1`, no roll) while the system's `+0x58` is null and
  otherwise compares the loot generation version of the spawner's loot node (`+0x60`, keyed by `SceneLootNodeId` or
  `RandomLootContainer.parentNodeId`; 1 without one) with `RandomLootContainer.spawnedLootVersion` (`0x1ac70e`), so each
  node rolls once per version. A spawn given `genericPickupItem` =
  `Base_LootPickup_RandomLoot_Generic` (`c15a5c9d-…`, harness 31.x) still rolled nothing in 80 spawners: after 150 steps the
  slot reads `genericPickupItem c15a5c9d…, shouldSpawnItem 0, spawnItem 0, spawned 0`. Left: the version check (whether
  `+0x58` is filled without a player) or the roll's own refusal; not traced further (time-boxed). The destroy path
  (`spawn_random_loot_on_destroy`, `0xebff0` -> `0x16d020` without the version check) needs a HitEvent on a destructible
  prop, which Kiln's hits do not give (no `CombatFlags.handleHits` on props).
- **Drop tables without a player.** A spawned container with a `DefaultInventory` has the table acquired and applied
  (fixed stacks only) by `default_inventory` near any point of the lab's world: the producer spawns three
  (`game:base_lootchest_random_cairn_sarcophagus_wood`, `game:base_trashheap`, `game:lootcontainer_enemy_scavenger_melee01`)
  and all three tables load **[lab]**.
- **`recipes.station`** (read-only, `workshopId` + `workshopGuid`): 2,485 of the server's 2,542 recipes name a workshop (46
  distinct ids), 57 none. The row reads a stations id, and Kiln has no stations registry (and so no stations id table)
  before dev.32, so every recipe's station decodes as none: the row stays unproven with that reason.

## 12. Random loot tables and the world-wide rarity weights (server 26430253 `f0d824be…`, client 26430625 `5d9ef2f1…`) **[dis] [data] [refl]**
What the `lootRules` and `randomLoot` registries (0.2.0-dev.32) rest on. Source: the Loot Rarity Leveler lane's
SPEC-core (`dev31/out/lrl/SPEC-core.md` section 2, static analysis of the server exe with client addresses by byte match,
data decoded with `tools/kfc/kfc.py` from the client's untouched `.kfc.bak` pair), checked against Kiln's reflection on both
exes (`regmap_check.py --exe`: every row resolves).

**The data (all resident from start; layouts equal on both exes).**
| Kiln | Game resource | On build 1287369 |
|---|---|---|
| `lootRules` `game:loot` | `LootableItemsResource` `3064d35d-…` (one): `globalRarityDropRates` (5 × f32 at `+0x00`, Common..Legendary) before `items` | 40.59, 27.35, 17.06, 9.71, 5.29 |
| `randomLoot` `game:labels_*` | `DefaultLootLabelCollectionResource` `c6061938-…` (one): `lootSettings` = 104-byte `DefaultLootSettingsResource` (a `LootSettingsResource` plus `id: LootContainerId` at `+0x64`) | 99 tables; 23 set all five rarity modes (the elite, boss and chest tables); level and offset modes all None |
| `randomLoot` `game:world_*` | `SceneRandomLootResource` × 5: `lootSettings` (100-byte `LootSettingsResource`), `lootContainer` {nodeId, parentId, lootSettingsIndex} | `509feadb-…`: 698 tables used by 62,055 loot nodes; the other four empty |

Both table types start with `modifier: LootModifierInfo` (88 B): `level` {mode u8, f32} `+0x00`, `levelOffset` `+0x08`,
`levelOffsetRangeMin/Max` f32 `+0x10/+0x14`, `rarities[5]` {mode, f32} `+0x18 + 8i`, shufflebag weights `+0x40` (mode `+0x50`),
class alignment `+0x54`; `LootModifierMode` Set 0, Add 1, Multiply 2, None 3. A label table's id is the FNV-1a 32 of the 16
GUID bytes of the `DefaultLootLabelCollection` a template names in `RandomLoot.defaultLabels` (`LootChest_Random_Wood_Sarcophagus`
-> `9130260c-…` -> `0x80943338`); 89 of the 99 are named by 817 templates.

**When the game reads them: at each roll, nothing cached.** The roll's context build (server `0x16c1d0`, client `0x3c8690`;
called by the container fill `0x16ccb0` and the single-slot roll `0x16d020`) starts the context with the caller's area level,
offset 0, range 0..0 and the five rarity weights read through the getter `0x936660` / `0xe8f520` (loot registry `+0x38` ->
the resource, `float` at `4*i`), then applies up to three tables with `0x16ef20` / `0x3cb230`: the scene loot node's table
(`lootContainer[node].lootSettingsIndex`), the template's label table (by its id through the label registry's find
`0x93d310` / `0xe960f0`, a pointer into the resource), and a second label table by another id. Each table's values combine by
their mode (Set, Add, Multiply, None); a non-zero range replaces the context's range (never summed). The rarity draw
`0x94efe0` / `0xea7d90` then picks among the allowed rarities by those weights, and the level is
`round_half_away((u * (max - min) + min) + (offset + level))`, at least 0, then clamped by createPide into the item's level
range (section 10 of docs/re/items.md). So a write into the resident resources changes the next roll; loot already rolled
keeps what it got. Every regmap row of both registries is `read: now`, `backend: live`. That read time is static analysis
only: a playerless lab rolls no random loot (section 11), so the dev.32 lab proved the mapping (writes, reads, reverts) but
no lab or game has yet seen a roll follow an edit; a lab with a player is the runtime check.

**Kiln's live entries.** kiln.content serves the two as store kinds 5 (`KILN_CONTENT_LOOT_RULES`: the resource the loot
registry reads, `+content/lootreg.data`, else kiln.assets' resident copy) and 6 (`KILN_CONTENT_RANDOM_LOOT`: each table in
resident resource memory through kiln.assets; one `keen::LootSettingsResource` schema for both table types, checked to share
the leading layout). A world table has no id of its own: it is named after the smallest `nodeId` of the `lootContainer`
elements whose `lootSettingsIndex` points at it (every one of the 698 is used; 62,055 node ids, all distinct, so the smallest
per table is unique), never by its index, which a game update that inserts a table would move. The stage's id table and
kiln.content key it by `registry/element_num.h` (FNV-1a 32 of its resource's GUID bytes mixed with that node id), as
`regmap_entries.py` does.

## 13. Salvage and the items registry's read-only fields (0.2.0-dev.32, the Gate's lane G11; server f0d824be, build 26430253) **[dis] [refl]**
- **Salvage (`balance.salvage.start`, `.end`, `balance.unlockCost.item`).** The game's Trash of a gear item (ItemAction 2 of
  inventory_actions, the call at `0x1a15de`) computes its runes in `0x93bab0` from the resident balancing table (the context's
  `+0x20` is the resource's data: the offsets are `keen::BalancingTable`'s): `trashStart` +0xe8 and `trashEnd` +0xec
  (`0x93bb4b`, `0x93bb55`), the upgrade cost `0x93fa30` (perkUpgradeCostSeed, perkCostCreep, the slot factors: the
  `unlockCost` rows) and `perkCostItem` +0x100 (`0x93bbd4` → `0x40720`, the rune item it gives). Kiln Auto Loot's Salvage.cs
  follows the same formula: per unlocked upgrade round(cost(L) × (start + (end − start) / 100 × L)). Read at each Trash, so
  the rows are `now`; they bind through the boot back-end (restart), as the table's other rows.
- **Read-only item fields.** `items.category` (`ItemInfo.category` +0xcc, keen::ItemCategory, 17 values), `items.equipSlot`
  (`equipment.slot`, keen::EquipmentSlotType, 39 values), `items.placedTemplate` (`equipment.placedEntity`, the template a
  placement, cast or throw spawns: abilities.md §2), `items.visualTemplate` (`equipment.visualEntity`, the template an equipped
  item is drawn with; Holster Hotkey reads its SlotAttachment). The game finds an ItemInfo through ItemRegistryFind in the
  resident resource at each use; these are read-only (no back-end), so only their values are proven. The item's colours
  (`itemColorCombinationSetup` {color0, color1, color2: keen::Color u32; isSet}) are left out of items 0.1.6: a packed u32
  above 2^31 does not fit C#'s `int` (docs/kiln/adding-a-registry.md P148). `equipment.appliedBuff` (a BuffTypeReference
  GUID) is left out: the buffs registry's entries are keyed by their 32-bit id, and a reference by GUID has nothing to name
  there yet. The icon (`iconImage`) waits for the assets registry (lane G12).
- **`items.fuel.burnTime`** stays as section 11 found it (no reader of `fuelSetup.burnTime` in either exe): unproven with
  that reason. Making it read-only would take the C# setter dev.31 shipped away, so the row keeps its traced reason.

## 14. EMBER's fields: the glider, the altar slot, the placed material, gem salvage, fishing (0.2.0-dev.32.1, lane jace-b1; server f0d824be, build 26430253) **[dis] [refl] [data]**
Method: capstone over every `.pdata` function of the server exe and a linear sweep of the `.text` between them (leaf functions
have no unwind data: the balancing table's getters are such leaves), memory operands at the members' displacements
(`keen::ItemInfo` layout `0x07009d37`, `EquipmentSetup` at `+0x104`; `keen::BalancingTable` `0xe9f12710`), each hit read in its
function. Both exes resolve every row (`regmap_check.py --exe`, server and client).
- **Glider** (`equipment.gliderConfig` `+0x4c0`, 32 bytes: accelerationForward, airResistanceLongitudinal / Lateral / Vertical,
  yaw / pitch / roll angle speed, updraftStrengthChargeStartValue). The glide step (`0x1d2320`; reads at `0x1d2930` `+0x4c0`,
  `0x1d2b5b` `+0x4c4`, `0x1d29e3` `+0x4c8`, `0x1d2ae6` `+0x4cc`) and `actor_rotation` (`0x815e0` `+0x4d0`, `0x8163b`/`0x8189e`
  `+0x4d4`, `0x818f1` `+0x4d8`) read the flown glider's ItemInfo at every step (section 7 of docs/re/rules.md); both programs
  run in a client's prediction. `0x918abf` reads all seven too (not traced further). `items.glider.*`: read now, live,
  clientNeeds. The drag rule `v *= 1 - min(1, |v| k dt)` grows the speed at every step for a negative k: the fields start at 0.
- **Altar slot** (`equipment.requiresAltarSlot` `+0x427`, a bool). `player_building_place_prop` (`0xc6280`) tests it at each
  placement (`0xc6641`) and, when set, calls the altar count `0x93dea0` (the seam `limits.maxAltars` hooks); a cursor
  function copies it with the item's other placement flags (`0x9aac4`, beside `+0x425`, `+0x426`, `+0x410`; its caller not
  traced). `items.altarSlot`:
  read now, live, clientNeeds.
- **Placed material** (`equipment.voxelData.placeVoxelMaterialId` `+0x454`, one byte; `placeVoxelMaterial` `+0x444`, the
  material's GUID from the world's `materialGuids`). The cell an item places: 128..212 a building material (absolute; the
  materials registry's id is the cell minus 128), 1..116 a terrain material (the terrainMaterials registry's id is the cell).
  Many readers test the byte against `0x80` (`0x9ce6a`). `items.placedMaterial` and `items.placedTerrain`: read-only refs over
  the byte (`numRange` [128, 255] and [0, 127]); a write would have to keep the GUID in step.
- **Gem salvage** (`gemCrafting.salvageGainPercentage` `+0x210`, 0.5). The Gem Forge's Recycle (`0x144f9a`) calls
  `0x939060` (`0x145059`) with the gem's level, its max level and the BalancingRegistry; it reads the table at the registry's
  `+0x20` (null: 0): `maxUpgradeCost` `+0x200`, `increasePerLevelPercentage` `+0x20c`, and `salvageGainPercentage` (`0x9390f5`)
  at each recycle. `balance.gemSalvage`: read now (bound at the start, the table's other fields' back-end).
- **Fishing** (`fishingDifficultySettings.settingsPerDifficulty[5]` `+0x250`, 16 bytes each: isAdvancedMinigameSupported,
  reduceNumberOfRoundsBy u8, rod strength, rod endurance and quick-time factors; the index is `keen::ecs::GenericDifficulty`
  VeryEasy 0 .. VeryHard 4). `0x9375b0`, called from `server_player_fishing` (`0x1550ee`), copies element
  `GameSettings+0x2f` (the world's fishingDifficulty) out of the table at the BalancingRegistry's `+0x20`
  (`(d + 0x25) * 16`), or `{1, 1.0, 1.0, 1.0}` without a table, at each call. `balance.fishing.<difficulty>.*`: read now.
  The game's own: very easy 1.5 / 1.5 / 1.5 with no harder fight; easy 6 rounds fewer and 1.25; normal 1 / 1 / 1.25; hard
  0.9 / 1 / 1; very hard 0.9 / 0.8 / 0.8.
- **Ammunition** (`ItemInfo.ammunitionType` `+0xcd`, `keen::AmmunitionType` Invalid 0, Arrow 1, Spell 2, FishingBait 3) **[data]**:
  the kind an ammunition item is and the kind a weapon or rod shoots (`Weapon_T1_2H_Bow_02` Arrow, `Weapon_T2_2H_Staff_01` Spell,
  `Ammo_T1_Arrow_Flare_lvl10` Arrow, `Material_T1_Fire_Fly_FishingBait` FishingBait). `items.ammunition`: read-only (EMBER #10).

## 15. When the game reads the balancing table (EMBER #6, 0.2.0-dev.32.1, lane jace-b1; server f0d824be) **[dis]**
Method: section 14's index (every `.pdata` function and the leaf functions between them), each function that loads a pointer
from `[X+0x20]` (the BalancingRegistry's table: the resident `keen::BalancingTable` resource's data, section 13) and reads a
member through it; then each such getter's callers. The getters are small leaves in `0x91e000..0x945000` that take the
registry, return the game's default when the table is missing, and read the member at each call: nothing is copied into a
cache of their own. So a write into the resident table changes the next use.

| Kiln field | getter (member) | its callers: when |
|---|---|---|
| `levelCap` | `0x940570` (`playerLevelCap` +0x10) | `player_level` (`0xd3c34`): every step |
| `xpPerLevel`, `xpCurve.*` | XpForLevel `0x93e900` (+0x1d8, +0x74, +0x78, +0x0c, +0xd4, +0x80) | `player_level` every step, the admin set-level `0xbc0ff` |
| `xpCurve.levelMax` | also `0x91e710`, `0x91ea30` | each new impact (`0x190f39`, `0x191cfa`): docs/re/progression.md 2 |
| `skillPointsPerLevel` | `0x944aa0` (+0xb4) | SkillPointsTotal `0xaa810`: each skill unlock (`0xbbc60`) and tree check (`0xe00b0`) |
| `altarsPerFlameLevel` | `0x93dea0` (`[+0x1b8][level]`, capped at 16) | each placement (`player_building_place_prop` and two more placement paths) |
| `fogResistance.*` | `0x91f430` (+0x64, +0x68) | `fog_power_max_scaling` (`0x56aa0`): every step |
| `durability.*`, `rarityDurability.*` | `0x933160` (+0x220..+0x230, +0x234, +0x238) | `0x579fb` (not named) |
| `socketChance.*` | `0x939130` (`gemSlotProbability` +0x1ec, 20 bytes) | createPide (`0x1b1d17`): each new item |
| `unlockCost.seed`, `.creep`, `.weapons`, `.armor`, `.rings` | `0x93fa30` / `0x93f990` | the Trash (`0x93baf1`), the upgrade (`0x93fb86`) |
| `salvage.*` | `0x93fb40` (+0xe8, +0xec) | `inventory_actions` (`0x1a0d45`): each Trash (section 13) |
| `gemSalvage`, `fishing.*` | `0x939060`, `0x9375b0` | each gem recycle, each bite (section 14) |

Not traced: `unlockCost.advanced` / `.advancedFrom` (+0x120, +0x124: three readers, `0x368020`, `0x36a1d0`, `0x36c180`, callers
not followed), `waterSourcesPerFlameLevel` (a read at `0x21f90e`), `buildzoneSizesPerAltarLevel` (no read through the
registry's pointer found: the zone's size may be copied when an altar is placed or raised). Their regmap rows keep `read:
restart`. Every row above says `read: now`; they still bind through the boot back-end (the table is written at the start,
applies restart): Kiln has no live back-end for the balancing table yet (a store kind for its one resident resource, and the
content sync of its values to joined clients, which read the same getters for their UI and the local player's prediction).

## Boot consumer ordering (dev.28; server 26430253 / client 26430625)

S `f0d824be…`, C `5d9ef2f1…`. Dossier chapter 08, events REPORT delta/VERIFY; engine contracts [static],
dedicated ordering [lab], Kiln collector order [source]. This is not an implemented managed OnBoot API.

| Current target | S / C RVA | Contract |
|---|---|---|
| ResourceInit | `0x828510` / `0x107f3b0` | `u8(ResourceService*,const void* config)`, nonzero AL success |
| RegisterSingleton | `0x67e720` / `0x9e2780` | `u8(World*,const GameString*,void* object,const void* options)`; GameString={ptr,u64 len} |
| ItemRegistryUpdate | **`0x96abb0`** / `0xec2d10` | `void(ItemRegistry*)`; loading/started bytes `+0x320/+0x321` |
| RecipeFinishLoading | `0x96df00` / `0xec6060` | loader anchor only; no new direct-call ABI qualified |
| RegisterAllPrograms | `0x245960` / `0x4acf80` | `void(World*)`, once during setup, before finalization |

Corrected 2026-11: current ItemRegistryUpdate starts at **0x96abb0**, not the old table's 0x96abc0 (mid-prologue
on this build). Historical table addresses above retain their older build scope; do not detour current +0x10.

Observed dedicated sequence: native plugin main/collectors → on_ready → CLR startup → executable entry release →
ResourceInit (resource merge callbacks run **inside** it) → world singleton registrations → registry loader steps →
managed OnLoad, with some loading still in progress. Native plugin/on_ready/ResourceInit were boot-thread;
singletons and item updates world-setup thread. Borrow names/options/config only for the callback.

In final run, ItemRegistry loading started 00:28:48.811, managed OnLoad 00:28:49.250, loading completed
00:28:49.647. Thus **not all registries close before the first managed mod tick**. Singleton registration also does
not imply populated contents. Specific early Kiln collectors (content/gamedata, assets, VFX, skills, knowledge packs,
worldtables) can nevertheless have consumed definitions already; a later OnLoad does not retroactively re-run them.
There is no demonstrated single hook after all live registries populate but before every cooker/resource consumer.
ResourceInit return is too late for merges inside it. Hosted/joined ordering and first-start activation of every
content kind were not run; the pre-entry definition-only barrier and commit protocol stay in dossier chapter 08.

## Loot-roll context (EMBER #13, dev.32.2)

**Static evidence only**, server 26430253 (`f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2`)
and client 26430625 (`5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77`). Addresses below are RVAs.
No executable was run for this qualification. `native/services/content/tests/loot_sigdb_test.py` checks both builds.

| Operation | Server | Client |
|---|---:|---:|
| Accepted-interaction producer | `0x1ab520` | `0x40a220` |
| Container generation | `0x16ccb0` | `0x3c9170` |
| Context-built seam, container +0xdb | `0x16cd8b` | `0x3c924b` |
| Shared context builder | `0x16c1d0` | `0x3c8690` |
| Rolled-stack builder | `0x16b5f0` | `0x3c7ab0` |

The completed context is inline at **RBP-0x80**, not the pointer stored in that first slot. Generation inputs are
in R13; their first u32 is the scene-node id. Context fields +0x3c0/+0x3c4/+0x3c8/+0x3cc are float base, offset,
range minimum and range maximum. The shared builder applies the scene-node, default-label and additional-label
tables; its final merge call ends at +0x166, before its sole return to the seam. The stack builder reads those
four fields at +0x23/+0x2f/+0x9b/+0xa4 and computes the randomized level before the item's own later level clamp.

The producer retains the accepted event's **host-field pointer** in R13. Container generation saves that incoming
R13 at **[game RSP+0x3508]** before reusing the register for generation inputs: source = u32[saved], guest/opener =
u32[saved-4]. The event metadata places hostEntityId at +0xc and guestEntityId at +8. Guest need not be a player.
The initial level in this path comes from the **host container's Level**, not an opener/flame query. Several
tables may contribute; an incoming scene-node id is not the registry's world-table resource id.

Server-only provenance: the producer retains its RCX ProgramContext in R14 at +0x25, calls IterBegin at +0x28 and
keeps R14 through its direct container call at +0x731. Container generation does not overwrite R14 before the seam;
the shared builder saves/restores it. kiln.loot reads that context's job, resolves `items/JobStorage`, and admits
only storage.kind 0 (not prediction 1 or client 2), including on a hosting client. No process-side/session guess
or unscoped global interaction origin is used. The static test checks this register chain on both pinned builds.

The producer compares the current node-generation version with spawnedLootVersion and skips generation when
equal. Therefore this is **new random-context generation**, not every inventory opening. Opened bodies carrying a
RandomLootContainer share this path; fixed/default inventories, destruction loot and autonomous pickup spawners do
not. Source is the rolling container, not automatically the original dead enemy.

Implementation: sigdb's `content/LootContextBuilt` and `content.loot_roll` qualify the entry, immediate builder call,
consumer reads and captured displacements. Missing/ambiguous patterns or a changed layout leave the capability off.
`native/services/content/loot_roll.cpp` publishes kiln.loot v1; the empty path is one atomic load. The callback sees
the final context after table composition and writes only changed floats, with ordered listeners, finite-value
validation, SEH rollback per listener and owner retirement. Kiln.Content's `Content.OnRoll` uses a default-context
unmanaged thunk with numeric subscription ids; successful handlers commit their copied values, and admission closes
before unlisten/unload. The host's existing unload steps defer OnUnload while a job handler remains in flight.

**Not established statically:** which corpse branches every enemy archetype selects, actual OS-thread scheduling,
real chest/body level changes, replication/UI, multiplayer contention, or compatibility with other native hooks.
Native host tests simulate listener faults; the Windows SEH boundary is cross-built, not exercised under Wine.
Managed fake-table tests verify callback values, exceptions, capability reporting and unload races, not live play.

### Item count inputs (kiln.loot v2, dev.32.28)

The count of random items a container gets is decided by four bytes of the same generation-input record that R13 points
at in the seam above (R13 + 8 min, +9 max, +0xa cap, +0xb players). Static evidence, checked on every recorded build by
`loot_sigdb_test.py` (servers f0d824be, d6037fd6, 3eda8e4e; clients 5d9ef2f1, 9dc2f50d, 20f1d447, 12360f80); the code is
the same at the same relative offsets on all of them. Offsets below are on server f0d824be (client 5d9ef2f1 in brackets).

- **The record is the producer's stack local.** The producer (`0x1ab520`, [`0x40a220`]) builds it at RSP+0x38 and passes
  it as the container call's fifth argument (`lea rax,[rsp+0x38]` at +0x718, `mov [rsp+0x20],rax` at +0x72c, the call
  at +0x731). Defaults `1,1,1,1` (`mov dword [rsp+0x40], 0x1010101`, +0x305); with a `RandomLootSlotCount` on the opened
  entity: min = its byte 0, max = byte 1, then cap = that entity's `InventorySetup.availableSlotCount` (`[rbx+0x52]`,
  +0x3d0..0x3d4) and players = max(1, `RandomLootPlayerScale.playerCount`) (+0x400). A write to it changes this opening
  only; nothing of the game's saved or template data.
- **The seam's R13 is that pointer all the way to the fill.** Container generation loads it at +0x6a, hands it to the
  context builder (before the seam; it reads the record's +0, +4, +0x10, +0x14, +0x18, +0x20 and +0x30, never +8..+0xb)
  and, after the seam, to the **fill** `0x16ae30`
  [`0x3c72f0`] as its fifth argument (`mov [rsp+0x20], r13` at +0x266, the call at +0x26b). No other instruction after
  the seam reads R13, and none writes it.
- **The fill reads the four bytes once after the seam** (`mov rsi,[rbp+0xd0]` at fill +0x1ae, then +0x1c7..+0x1d3), and
  players once more in its roll loop. It computes `upper = min(cap, max + players - 1)`; when `upper <= 0` or
  `upper < min` the container gets **no random items** (the same exit as the empty candidate list). Otherwise the count
  is `min + i`, with `i` weighted by `0.6^|i - (players - 1)|`. With one player the minimum is the likeliest count.
- sigdb: `@content/LootContextBuilt.fill` captures the call and `content/LootFill`; `@content/LootContextBuilt.inputs`
  captures the four displacements as `content/loot.inputs.{players,cap,max,min}`; the feature `content.loot_slots` holds
  them. It is separate from `content.loot_roll`: a build where it does not resolve still serves kiln.loot v1, and the
  records are then size-36.
- Lab evidence (research-loot-rolls, 12-07): placed silver chests with min/max doubled by data pack gave 3, 2, 2, 4 gear
  instead of 1, 1, 1, 1 on a fresh world: the fill does use these bytes.
- Lab evidence (loot-onroll-v2, one bot, lab server on the dev.32.28 build): a `Content.OnRoll` handler read `min=1 max=2
  cap=8 players=1` (silver, silver_fog) and `min=1 max=1 cap=8 players=1` (silver_noMultiplayerScaling) and set
  `SlotsMin = SlotsMax = 2`; each of four placed silver chests then added exactly 2 items, both gear (vanilla on a fresh
  world: 1 item each, silver_fog 1 to 3). A wood chest the handler left alone read `min=2 max=3` and gave 3. After the
  opening the entity's own `RandomLootSlotCount` was unchanged (01 02 / 01 01): the record is the producer's stack
  local, so the write affects that one opening only. Not exercised: a minimum above the cap (the chest the probe picked
  for it had already unloaded when the bot got there); that result is from the fill code above.
