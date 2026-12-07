# regmap: Kiln's registries mapped onto the game

Mods name Kiln's registry fields and ids (`items.maxStack`, `game:material_t1_wood_logs`; schema/registry/,
docs/kiln/modding/registries/). This folder is how Kiln translates them for each game build. It is Kiln's part: no mod
reads it, and a game update that moves a member changes a row here, not a mod.

| File | What |
|---|---|
| `common/<registry>.json` | where the registry's entries come from and one row per Kiln field |
| `server/<exe sha256>.json`, `client/<exe sha256>.json` | the record of one game build: verified or not, each row's state, the root types' layout hashes, the alias deltas |
| `views.json` | the advanced registry views' alias table (since 0.2.0-dev.32; [views.md](../docs/kiln/modding/registries/views.md)): deltas only |

Read by kiln.content (`native/services/content/registry/regmap.{h,cpp}`); checked offline by
`tools/registrygen/regmap_check.py` (against the committed type dumps under `sigdb/types/`, or against a game
executable's own reflection with `--exe`, the file read as data and never run).

Adding a registry (schema, mapping, back-ends, proof, tests, and the pitfalls the first registries hit):
[docs/kiln/adding-a-registry.md](../docs/kiln/adding-a-registry.md).

## common/<registry>.json

```jsonc
{ "regmap": 1, "registry": "items",
  "entries": { "kind": "resource",            // resource: one resource per entry; array: the elements of one resource's
                                              // array member ("array"); single: one resource ("resourceGuid"); hooks: no
                                              // resource, one entry ("unnamed") whose values are Kiln's hooks (below)
               "resourceType": "keen::ItemInfo", "name": "debugName", "guid": "objectId", "id": "itemId",
               "unnamed": "item_%08x",        // the stable name of an entry without a debug name (printf over its id;
                                              // "%.8s" takes the GUID text instead)
               "nameFrom": "",                // drop tables: "<component>.<member>": the templates that use the entry name it
               "key": "",                     // loot: "items": the entry has the id of the item with its 32-bit id;
                                              // creatures: "templates": the id of the template with its GUID
               "keyMember": "",               // stations: with "key": "items", the member whose 32-bit item id names the
                                              // entry (the item that builds it); none, or an item no items entry has: the
                                              // name rules ("unnamed")
               "withComponent": [],           // creatures, storage: only the templates holding one of these components (by type name)
               "traits": {} },                // storage: a Kiln trait by the components a template holds ({"container": ["InventorySetup"]})
  "rows": {
    "maxStack": { "paths": ["maxStackSize"], "conv": "int", "read": "worldLoad", "backend": "live", "clientNeeds": true,
                  "evidence": "docs/re/content.md (StackClamp)" },
    "fuel.burnTime": { "paths": ["fuelSetup.burnTime"], "conv": "time", "read": "unknown", "backend": "live",
                  "state": "unproven", "reason": "no game code reads an item's burn time on this build, ..." } } }
```

**Kind arrays (0.2.0-dev.32, randomLoot).** The entries of one registry from several game sources:

```jsonc
"entries": { "kind": "arrays", "sources": [
  { "resourceType": "keen::DefaultLootLabelCollectionResource", "array": "lootSettings", "id": "id", "unnamed": "labels_%08x" },
  { "resourceType": "keen::SceneRandomLootResource", "array": "lootSettings",
    "usedBy": { "array": "lootContainer", "index": "lootSettingsIndex", "id": "nodeId" }, "unnamed": "world_%.8s_%08x" } ] }
```

Each source is the array member `array` of **every** resource of its `resourceType` (kind array reads only the first), in
the archive's order, sources in their order. An entry's stable name is its source's `unnamed` pattern over a 32-bit key
(`%08x`), optionally with its resource's GUID text (`%.8s`): the element's own `id` member, or, for a source without one,
`usedBy`: the smallest `id` among the elements of the resource's `usedBy.array` whose `usedBy.index` points at it (a world
table is named after the scene node of its first chest). Never an index: a game update that inserts an element moves every
later index, so an edit naming one would reach another table; a key moves only with its own element (and then the old id
is refused, loudly). An element nothing uses has no stable name and is not an entry. A `usedBy` entry's 32-bit number (the
id tables' `#<number>` key, kiln.content's entry id) is `native/services/content/registry/element_num.h` (FNV-1a over the
resource's GUID bytes mixed with the key; `regmap_entries.py` has its twin). Entries of this kind have no GUID. Every row
must resolve on every source's element type (`regmap_check.py` refuses a row one source lacks, and a source named by index),
so the sources' element types share the rows' members. kilnctl's reflection walk (`regproof`, `--mirror`) dumps every
source's type and compares each row on every source.

A path may index a static array of the game (`globalRarityDropRates[0]`, `modifier.rarities[2].value`), as kiln.content's
flattened fields name its elements; the index must be below the array's length.

A row: `paths` (the game's member paths from the entry's root; for a field of a list's elements, from the element; from a
template root the first part names a component by its type, `Level.dataStorage[0]`, and `name[i]` is element i of an array),
`conv` (below), `read` (when the game reads the member: now, worldLoad, restart, unknown), `backend` (live: kiln.content's
store at world load; boot: the boot resource patch before the game reads it; hook: a hooks registry's value, below; none:
read-only), `clientNeeds` (a client
shows or predicts from its own copy), `state` (mapped, unproven, unmapped; the last two with a `reason`), `evidence`, and for a
list row of the boot back-end `resize` (true: the boot back-end may give the list another length, placing the new list behind
the copy's bytes as a resource patch's clear, append and replace do; an element that stays keeps its bytes, a new one starts as
zeros with its mapped leaves; elements that hold data of their own are refused; without it a list is written in place only),
and for a boot hasComponent row `live` (0.2.0-dev.32.3: `"baseStock"`, the one Kiln overlay: the boot back-end writes the start's
value as before, a value set after the start reaches the game through kiln-items' crafting stock overlay; `storage.craftingStock`
has it from regmap.h's `kLiveOverlayRows` until the next proof of regmap/common names it in the row).

| conv | paths | Kiln value |
|---|---|---|
| int, float, bool | the member | the number, as the schema's range allows |
| time | a `keen::Time` | seconds (the game keeps nanoseconds) |
| enum | an enum member; `values` maps Kiln names to the game's | one Kiln name |
| flags | a bitmask member; `values` as enum | a set of Kiln names |
| optionalEnum | [the switch (bool), the enum]; `values` with `none` for the switch off | one Kiln name |
| ref | [the 32-bit id, the reference (GUID)], kept in step; or [the reference] alone; or, read-only with `"numRange": [lo, hi]` (0.2.0-dev.32.1, items.placedMaterial / placedTerrain), [a whole number]: one in [lo, hi] names the entry whose 32-bit id is the number minus lo, 0 and any other none | an entry's Kiln id |
| refList | [the array of references, the array of ids], kept in step | a list of Kiln ids |
| formula | the members the formula reads and writes; `formula` names it (formulas.h) | the Kiln number (tooltip power, armour) |
| impactConfig | the impact configurations; `config` names the configuration (Kiln's `ManaCost` or `StaminaCost`, or `0x<id>`, lower case: a gem's `0x5e34f09b`, simple or scaled alike; or one member of it, `0x<id>.<member>`: skills.amountPerLevel's `0x0a0c87e7.scaleFactor`, a scaled config's growth, whose kind is the member's own storage), or `shown`: the entry's one whole-number or fractional configuration (its tooltip's value; the id differs per entry: perks.value, buffs.magnitude), or `program` (dev.32): [the configurations, the entry's Impact program reference], `programs` mapping each program Kiln has read (its GUID, lower case) to the config id its value is in (buffs.tick.interval; an entry of another program, or without that config, has none). With `--exe`, regmap_check.py reads each listed program from the game's own archive beside the exe (the `.kfc`, the unpatched one when a mod loader patched it) and requires a Time variable bound to the mapped id in its data layout: a game update that rewrote a listed program under the same GUID fails the check (the proof round-trips one program; the reflection diff never sees code), and an exe with no archive beside it cannot vouch for the programs (an error) | the number, a time (a TimeImpactConfig) or, with `values`, an enum's Kiln name (impacts.pushBack) |
| list | the array (blob or static), or a terminal `[<Type>#*]` selecting its variants of one type | a list; its elements' fields have rows of their own (`inputs[].count`, `releases[].time`) |
| stackCount | the count members of the element's alternatives (item stack, input category) | the count |
| inventoryWalk | the root group: stacks first, then each child group, depth first | the table's entries in walk order |
| unlock | the knowledge requirement | game or always |
| component | template components by type name; `values` maps one Kiln name to each, read-only | the Kiln name of the first one the entry holds (creatures.kind) |
| eventTime | the first event of a kind in a list of events, `<list>[<Type>#0].time` | seconds; every event of that kind at the same time in the game's data moves with it (abilities.timing.*) |

Paths may select inside lists with kiln.gamedata's grammar ([gamedata.md](../docs/kiln/services/gamedata.md) "Paths"): `[<index>]`
an array's element (`subSequences[0].name`), `[<Type>#<k>]` the k-th element of that type in a list of variants, the type
qualified (`events[keen::actor::SpawnEntityEvent#0]`; regmap_check and kilnctl check that it is a variant of the list's base,
and kilnctl adds it to the reflection it dumps). An eventTime row is resolved over the game's own order of the events, never
over the sorted copy Kiln points the list at after a time change.

A list row may end its path with `[<Type>#*]` (abilities 0.1.2), for example
`subSequences[0].events[keen::actor::ImpulseEvent#*]`: all events of that type, in the game's original order. This selector
must end the path; its element rows start at the selected variant's type, not at the variants array's base. Thus
`impulses[].upright.y` has the relative path `uprightImpulse.y`, and its element k resolves as
`events[keen::actor::ImpulseEvent#k].uprightImpulse.y` from the first part kiln.gamedata lists (no `subSequences[0].` prefix).
The live binder resolves the original events header (`gd_variant_slots`), never the sorted copy; it keeps membership fixed,
uses each element row's own conversions and flag names, and treats an absent named impact config as null (a write is refused,
never a config created). Proof samples record the element index, count config kinds per non-null element leaf, and probe times
earlier without passing the preceding event of the same kind (P62). Crossing the same-kind order still prevents that slot's
content sync (P65), even though server-side registry indices stay stable.

| position | a world position's axis (a signed 64-bit 32.32 fixed-point number, `keen::WorldPosition`'s x, y, z) | metres |
| flag | a bitmask member; `values` maps one Kiln name to one of its bits, read-only (no writer of one bit yet) | true when that bit is set (creatures.tameable) |
| configMap | the impact configurations (one path); a raw map's row only, with `"meaning": "unproven"` and `meaningReason` (below) | every config by its id: `{"0x<id>": {kind, value[, values]}}`, a key's value by its kind on that entry (buffs.configs, dev.32 R2d) |
| hasComponent | one template component by type name (dev.32, `storage.craftingStock`, `storage.water`); `needs`: the components a template must hold to be given it | true when the template holds it; the boot back-end adds it (zeroed, as a resource patch's `addComponents`) or removes it on its copy, and refuses an entry without every `needs` component |
| nodeLinks | [the entry's incoming link ids, its outgoing link ids] (dev.32, `skills.links`), read-only | the Kiln ids of the entries that share a link id with it, one in each direction's list |
| toolWear | none: a Kiln-valued row (dev.32 round 3, G11b, `items.toolWear`) names no game member; kiln.items' per-use debit holds the value (kiln.internal.toolwear), the live back-end gives it one Kiln-memory cell per item as the store's slot; backend live, the items registry only | what one durability debit costs the tool (the base: the game's own 1). kilnctl reads it back through kiln.toolwear status (one raw value, the cost in effect; -1 is the game's 1) and has no reflection to diff for it |

**Hooks registries** (`"kind": "hooks"`, since dev.32: `limits`). Some limits are not data but numbers in the game's code (the
16 of the altar check, the 50 m of the gifting check). A hooks registry has one entry and no resource; each row's single path
names one of Kiln's hook values (`altarCap`, `giftRange`; native `registry/limits.h`, regmap_check.py `HOOK_VALUES`), its
`conv` the value's type, its `backend` `hook` (restart fields only). Kiln reads the game's own value from its code at start
(sigdb `limits/*`) and installs its hook only when the registry's value is not the game's. regmap_check.py checks a row against
the hook values and, with `--exe`, that the value's sigdb names resolve on that exe (a candidate row is ok only then); kilnctl
has no reflection to diff for them (the sigdb build record and the candidate are their layout), and the producer samples
them by calling the game's function with Kiln's hook answering a probe (P69).

**The routing rule.** The schema's `applies` is the contract. A row's `read` may not be later than its field's
`applies` (now < worldLoad < restart); a `boot` back-end serves only restart fields and `live` only now and worldLoad
ones, with one exception: a boot row with a live overlay (`live`, above) serves a now field (its own read stays the
template's at the start, the overlay applies a later value now) and needs no joinedClient restart; a read-only field has back-end `none`; a read time that is not traced makes the row unproven, and its field ships the
cautious `applies` (worldLoad or restart, never now). regmap_check.py fails on a row that breaks it; the native reader
(`load_dir`) loads such a row as unproven (refused per entry, its reason the rule it breaks) and names it in its errors.

**Raw maps (dev.32 R2d, `buffs.configs`).** A raw map's row (conv `configMap`, a schema field of `"type": "map", "tier": "raw"`)
maps the entry's configurations as a whole; an edit names one key (`configs.0x765574f2`) and binds the config of that id below
them (kiln.gamedata's `<configs>.0x<id>`), by the key's kind on that entry: `sint32`, `uint32` (a fraction refused `not_exact`),
`float`, `time`, `bool`, `enum` (the config's own value names; the row maps none), and the read-only `reference`, `scaled`, `other`.
A key that is a named field's place on the entry (a row naming one config: `shown`, `program`, `0x<id>`) composes as that field.
Its mechanics are a mapping like any row's: `ok` in a record when proven. What a key means is the entry's program's and is never
proven, so the row says `"meaning": "unproven"` with a `meaningReason` in Kiln words (players read it, as a `reason`), only a raw
map's row may, and a record carries it as `"meaning": {"buffs.configs": "unproven: <meaningReason>"}` (regmap_check.py `--record`,
kept by kilnctl). In round 3's Gate a raw entry by game path (`raw[game:buffs/<id>/impactValues.0x<id>]`) inside it is this key.

**Reasons are shown to players and mod authors.** A row's `reason` is in Kiln words (the field, what is not known); the
game's member and type names go in `evidence` only. regmap_check.py refuses a reason that names one.

## <side>/<exe sha256>.json: one game build

```jsonc
{ "regmap": 1, "side": "server", "exeSha256": "f0d8...", "gameBuild": "1287369", "steamBuild": "26430253",
  "verified": true, "proof": "regmap_check.py --exe: every row resolved and type-checked against the exe's reflection",
  "layouts": { "keen::ItemInfo": "0x07009d37" },          // the reflection's layout hash of each root type
  "rows": { "items.maxStack": "ok" },                      // ok | changed | unproven | unmapped
  "reasons": { "recipes.station": "a recipe's station is a stations id, ..." },   // unproven rows only, in Kiln words
  "kinds": { "items.manaCost": { "sint32": "proven (138 entries on this build)", "float": "none on this build",
                                 "notInWorld": "3 entries not in the lab's world (no edit reaches them on this build)" } },
  "regmapDigest": "<sha256>",                              // the regmap/common it was proven on (rows enabled only on it)
  "provenBy": "lab",                                       // lab | mirror (client) | carry (exact-layout reads only)
  "provenance": { "looks.fog.density": "client-offline" },    // client records only: a client-local row the client offline proof proved
  "aliases": { "renames": [], "removals": [], "suffixes": [] } }
```

**Each side's record holds the rows that apply on it** (client-only step 3). A registry whose entry source says
`"side": "client"` (or `"server"`; a kind arrays source its own), or a field whose schema side (inherited from the registry's
default through structs and lists) is the other process's, is not applicable on that side: kiln.content refuses an edit of it
there as "Unavailable" before it looks at the record, the proof producer names it in its suite's `notApplicable` instead of
sampling it, and kilnctl judges and writes only the rows that apply on the record's side (the server record has no row of a
client-only field, never even `unmapped`). A **client-local** row (schema `side` client and `joinedClient` localOnly: each
player's own game authors the value, it is never sent or compared at the join) has no server row to mirror: `--mirror` never
marks it ok, whatever a server record says, and it stays `unproven` until the offline client proof proves it on that client
build; the record then names it in `"provenance"` with `client-offline`.

**The offline client proof** (`kilnctl regproof --side client --mirror ... --archive <client game folder>`, kilnctl
`regproof/client_offline.rs`). No game client is run: `tools/registrygen/client_offline_resources.py` copies the resources the
client-local rows' entries are in from the client's own archive (regmap_check.py `game_archive`, the read-only reader the mirror's
candidate uses: a mod loader's `.bak` pair is the game's own) into `<out>/client-offline/resources/`, and a host-native harness
(`native/services/content/tests/client_offline_harness.sh` builds it; Linux, no Wine, no game process) runs Kiln's own code on those
copies with the client exe's reflected layouts and Kiln's model over the copies for the entries. A **boot** row goes through the
real boot writer (`boothook::write`). A **live** row goes through its conversion lifted out of its live binder into
`native/services/content/registry/live_conv.h` (the very function the binder calls; `recipes.unlock`'s `unlock` today), at the
member the binder writes, its offset and size from the reflected layout. Kiln's model reads such a row with the same function over
the member's own bytes (`unlock`: every byte zero is `always`, even where cleared enums read as names), so the model and the binder
agree on every byte. Per row, on the first entry where the probe changes bytes:
read, probe written, read back, the value read first written back the same way (the bytes must be the base's again), and the byte
spans the probe changed, which must lie inside the field's own members (a list's: inside its element 0; an array entry's: inside its
element); each sample says its `"backend"` (`boot`, `live`). The proof (`"kind": "registry-client-offline"`) records the client exe,
the regmap/common digest, the reflection dump's SHA-256 (`reflSha256`), the archive (its index's and resources' SHA-256 and whether
it is the `.bak` pair) and each copy's SHA-256; every sample carries `"provenance": "client-offline"`. kilnctl takes it only on that
exact exe, regmap/common, reflection dump and archive (it hashes the archive in `--archive` itself), only with samples of the
client-local rows it can prove, each through the row's own back-end, and judges each sample as the lab's round trip plus the byte spans: passed `ok` (provenance client-offline), failed
`changed`, none `unproven`. It produces nothing for shared rows: they keep the server lab and the mirror. regmap_check.py
(`record_problems`, tools/check.sh) accepts `client-offline` only on a client record, only for a client-local row the record has
`ok`; `provenBy` stays `lab` for a server record and `mirror` or `lab` for a client one.

What the offline proof of a **live** row does **not** cover: the stage's mapping gate (registry_live.cpp `bind` refuses a field
whose row is not `ok` in a verified record before any binder runs), the store's layering (the evaluated layer, compare-before-write,
rollback, the game-memory writer) and the game's runtime registry that names the entry (registries.cpp builds the recipes from
the world's `g38_items::RecipeRegistry` map; the bytes it names are the resource's own, which the proof writes). It proves the
conversion and the member it writes on this client build; the lab's live suites prove the back-end around it on the server.

**The rule for client-local live fields.** A client-local live row is provable offline only through its conversion lifted out of
its binder: a pure function in `registry/live_conv.h`, named in `kOffline`, called by the binder itself (kilnctl's
`OFFLINE_LIVE_CONVS` lists the same; a test keeps them equal). Every future client-local live conversion has to be lifted the same
way. Until it is, kilnctl leaves its row `unproven` with the reason "each player's own game applies it live through the <conv>
conversion, which is not lifted out of its live binder for the offline client proof yet".

Row states: `ok` (proven on this build), `changed` (the build changed what the row maps, or a lab step disproved it: a
Kiln update is needed), `unproven` (nothing is wrong that kilnctl can see, but the lab gave no evidence for it yet, for
example no round-trip sample in its generation; the reason says what is missing), `unmapped` (no mapping on this build).
Only `ok` is applied. An edit of an `unproven` row is refused "Unproven: <field> is not proven for game build <b>
(<reason>); this edit was not applied" (the reason from `reasons`, else "no lab evidence on this build"); a `changed` or
`unmapped` one "Unmapped: ... (a Kiln update is needed)". kiln.content reads `unproven` and `reasons` since dev.31; an
older reader refuses a whole record with any other state than ok, changed or unmapped (every field of that build stays off).

A field is applied only on a build whose record is `verified` and lists its row `ok`; everything else is refused per
entry with the reason, which names the field and the game build and ends "; this edit was not applied" (BRIEF 6.2:
"Unmapped: items.power is not mapped for game build 1287369 yet (a Kiln update is needed); this edit was not applied").
**No record for the running exe** (a game update Kiln has not mapped yet): every field is Unproven ("... is not proven
for this game build (server exe f0d824be) (no verified regmap record for it yet; a Kiln update is needed)"), so Kiln
never writes a field it has not proven on that exact build; reads of the game's own values are not affected.

**A record from a build pack** (since 0.2.0-dev.32.15, [docs/kiln/build-packs.md](../docs/kiln/build-packs.md)
"Regmap records"). A build pack in use (`KILN_PATH_PACK`) may hold the record of the running exe. kiln.content
compares it with the record in `kiln/regmap/<side>/`. Ranks, best first:

1. a record proven in a lab on this server (`markedLocally`);
2. `lab`, `mirror`, or no `provenBy`;
3. `carry`;
4. unverified, or made for other common rows.

A pack's record ranks at most 2. It is used only when it ranks the same as or better than the local one, and above
the last rank. Otherwise it is kept aside and the log says why. A pack record can never say `markedLocally`, and its
`provenBy` must be `lab`, `mirror` or `carry`.

A record is written by `kilnctl regproof` (and by `kilnctl update` / `kilnctl port` after the lab gate; docs/kiln/sigport.md
"The registry proof"), never by hand. kilnctl runs `regmap_check.py --exe <the exe, read as data> --record --side <side>
--game-build <b>` in a scratch copy of `regmap/` and `schema/` for the candidate, then the proof below, and marks the
record `verified` only when every step of it ran green. With `--entries` (this build's entries, made by
`regmap_entries.py --exe <copy> --out <file>`), `--ids-in` (the previous build's id table) and `--ids-out` it also computes
the alias deltas below; the entries file and the id tables hold the game's names and stay outside the repository (a
build folder; at run time kiln.content keeps the id table of the running build in its own data folder). Without
`--entries` the previous record's aliases are carried as they are.

### Exact-layout carry (since 0.2.0-dev.32.15)

`kilnctl regproof --tree <tree> --side <side> --carry-from <old record> --old-exe <old exe copy>
--new-exe <new exe copy> --game-build <build> --steam-build <steam build> --out <outside-tree folder>`
reads the two exes as data and makes a provisional record without running a game or a lab. Dumps may be supplied as
`--old-refl` / `--new-refl`, with a reflection-checked `--record` candidate instead of the new exe.

The source must be verified, proven by a lab, client mirror or earlier read-only carry, on the same side and the exact
same `regmapDigest`. Each source row must already be `ok`. The old record's pinned root hash must match the old reflection;
the old/new exe identities must be distinct and agree with the dumps. A row carries only when **all** its root and member
path layout hashes are present and identical, including entry naming/key paths, array wrappers and elements, selected
variants, inherited types, enum values and any virtual resource paths. Kind-array rows must match on every source.
Moved offsets, changed hashes, missing types or hashes, unknown back-ends and source/common holds never become a proof.
Retired ids and alias pins must be retained. A list leaf also needs its parent list proven.

`Carried` is the reflection/proof status, **not** a new runtime row state: a carried read-only row is `ok`; a row that
cannot carry is `unproven` with a reason. The proof JSON records hashes per row, and the record's proof text includes
the source record, its digest and the identical root/member hashes. A static-only record says `provenBy: carry` and
**enables no writes**. In particular, class 4 layout-dependent writes remain held until a lab proves them on the new build.
The record checker rejects a static carry record that enables any writable or unknown row; a carry-only server record
cannot stand in for the lab record in a client mirror. The static command marks nothing into an instance and keeps
nothing in the id/value store. If a provisional record is later installed, it neither becomes the automatic lab baseline
nor suppresses a full proof; a fresh full proof upgrades it without `--replace`, retaining the provisional file as `.json.bak`.

For the complete port, add `--carry-from <old record>` to the ordinary lab command with `--evidence` (and the usual
id/value inputs), or to a client `--mirror` command with that client's `--old-exe` / `--old-refl`. Fresh lab/mirror/offline
proofs still decide the writes; identical layouts never override a failed sample. A lab proof remains `provenBy: lab`,
a client mirror `provenBy: mirror`, and the output can then match the fully proven record rather than the provisional holds.
The knowledge-kind and skill-point family queries now join the reflection closure automatically, eliminating the old
missing-closure `--accept` workaround when those layouts match. `creatures.kind` uses the same general component/path rule
and does not qualify between 26430253 and 27054986 (a component it reads changed size), so it stays held until a lab reviews it.

**Client records mirror the server proof** (owner ruling, 2026-11-23): no game client is ever run for a proof. `kilnctl
regproof --side client --tree <tree> --new-exe <client exe> --mirror regmap/server/<server sha>.json --server-exe <server
exe> --game-build <b> --out <dir>` (both exes read as data) writes the client record into `<dir>`: a shared client row is
`ok` only when the same row is `ok` in the verified server record AND the client exe's reflection gives the row the same layout
as the server exe's (a client-local row never: above; a client-only row that is not client-local stays unproven, "only the game
client reads it") (the members its paths walk, their types and offsets, the enum values it maps, and the registry's entry
members). Every other mapped row is `unproven`: with the server's reason where the server proof left it unproven, else
"layout differs from the proven server build". The mirror is `verified` only when the server record is verified, lab-proven
(`"provenBy": "lab"`, which kilnctl regproof writes only when it judged fresh lab evidence: the gate copy's reflection-only
candidate never qualifies; review3 S5) and of the same game build and both reflections are of the two exes; its layouts and aliases are the client exe's own (regmap_check.py,
the aliases carried from the tree's record of that exe). Commit `regmap-client-<sha>.json` from `<dir>` as
`regmap/client/<sha>.json`, and mirror again whenever the server record changes. Client 27054636 (`9dc2f50d`, game build
1313305, 2026-12-01) is mirrored from server 27054986's lab-proven record, with a read-only copy of the client's exe and
archive as `--new-exe` and `--archive`: 506 of 527 rows ok, 21 unproven (26430625's 20 and fishingDifficulty, unmapped on
the server build), the client offline proof 50 of 54 client-local rows. The first mirror of a client exe the tree has no
record of carries no alias pins (kilnctl hands regmap_check only that exe's own record): 26430625's record has 81
template pins, 27054636's none. Client hotfix 27063612 (`20f1d447`, the same game build) is mirrored the same way
from the same server record: every row and reason as on 27054636 (the two client exes give the same reflection). Client hotfix
27093864 (`12360f80`, game build 1317040, 2026-12-03) is mirrored from server 27094742's lab record (`3eda8e4e`, the same
game build): every row as on 27063612. The mirror leaves knowledge.kind and balance.skillPoints.{shroudRoot,elixirWell}
unproven in the original port (its reflection closure did not reach GameKnowledgeQueryResourceDb);
after review they were carried as on 27063612 and as the server proof accepted them (`--accept`): that type's layout
(0xb2fce251) and the client's two knowledge resources are the same as the lab-proven servers', the evidence in the record's proof.

**Id tables kept per build.** kilnctl keeps one id table per game build in a maintainer folder, `$KILN_REGMAP_IDS`
(default `~/.local/state/kiln/regmap-ids/<side>/ids-<side>-<exe sha256>.json`, beside each proven build's values export
`values-<side>-<exe sha256>.json`), harvests the tables kiln.content wrote into a lab's or instance's data folder
(`<game>/kiln/data/content/registry/ids-<side>-<exe sha256>.json`; kiln.content writes it once per build when it is missing,
also on a start without registry content, with every schema registry and the reference tables templates, perks and input
categories, entries only) and deploys the new build's table there. The kept table
is regmap_check.py's (its pins applied) plus kiln.content's entries regmap_check.py does not cover (loot entries, keyed
`#<id>`; input categories). Only a verified proof keeps its tables and export, and a kept one is never overwritten;
tables harvested from data folders are kept apart, under `<side>/harvested/`. kilnctl refuses a maintainer or output
folder inside a Kiln tree: tables, entries and values hold the game's names and never go into the repository.

## The proof (`kilnctl regproof`)

1. **Reflection diff**: the old and new exe's reflection (`tools/kfc/kfc.py --exe <the exe, read as data> types --closure <root types>`),
   per row the members its paths walk, the leaf types and the enum values it maps. Same, carried (offsets moved, the enum
   gained values) or new (resolves only on the new build) rows go on; a changed row is reviewed by a human, with a rename
   or move proposal where one fits (`--accept <registry.field>` after the review). Virtual knowledge rows include their query
   resource roots since dev.32.15. Before that fix, server hotfix
   27094742 (3eda8e4e, game build 1317040, proven against 27054986's record) needed `--accept` for knowledge.kind and
   balance.skillPoints.{shroudRoot,elixirWell}, whose `GameKnowledgeQueryResourceDb` paths are outside it (that type's
   layout is the same on both exes in regmap_check.py's records); every row ended as on 27054986.
2. **Formulas**: kilnctl computes gear.power and gear.armor itself (the same numbers as gear.cpp and GearMath) over the
   lab's raw member values, with the build's gear constants.
3. **Round trip** in the lab, live fields in a live generation and boot fields in a boot generation (file below).
4. **Values diff** of the old and new build's exports, with each base's origin (file below); never assumed vanilla.
5. **Aliases**: ids never move, removals are recorded and never reused, pins hold, kiln.content's table agrees. The lab's
   kiln.content runs without the candidate's pins, so the comparison leaves out the pinned entries and the entries a pinned
   entry of their key registry names (a spawn, impact or creature by its template's GUID, a loot entry by its item's id):
   server 27054986, the first update with renames under the proof, renamed 136 entries.

A row is `ok` when every step proved it, `unproven` when only lab evidence is missing, `changed` otherwise. The lab writes
its files into `<game>/kiln/data/content/registry/proof/`; kilnctl finds them (and kiln.content's id tables) by content.
Both formats are format 1; kilnctl refuses another kind or format.

**The producer** (lab only). The lab gate (`kilnctl gate`, whose default tests include `registry-proof-test`) writes
`content/registry/proof/request.json` into its copy. With that file, and only then: kiln.content
(`native/services/content/registry/proof.cpp`) writes `roundtrip-<side>-boot.json` and `values-<side>.json` at
resources-ready, before any boot patch (boot fields round-tripped in memory on a copy of their resource by the boot
back-end itself; the read-only fields of the other registries read from the base, the first entry that reads a value;
every entry exported through the schema from the base); `mods/tests/registry-proof-test` writes
`roundtrip-<side>-live.json` at the world's first content ready (each mapped live field of one entry that reads:
kiln.registry.live begin/submit/commit/read/revert, raw reads by the game's member paths, the resource bytes hashed before
the write and after the revert; a structured value's raw view is its resource's digest). A field it finds no probe for
gets no sample and stays unproven (kiln.log says why: "registry-proof-test: no sample of <field>"); where the producer
knows why in Kiln words it says so in the suite's `"unsampled": {"<field>": "<why>"}`, and kilnctl takes that as the row's
reason. Drop tables, which the game loads only when something needs them, are loaded by the producer's second phase once the
world runs: it spawns a few of the game's loot containers next to a container of the lab's world, or at the lab world's spot
when it has none (their default_inventory
program acquires their tables), then samples the drop rows over them; only when that fails does `unsampled` say why. The
same phase drives real loot rolls (the loot entries edited through kiln.registry.live, the game's random pickup spawners
spawned with a creature's loot labels, each roll read from the spawner's record) and writes what came out into the suite's
`"effects"` (field, setting, observed, result followed / not followed / inconclusive) and kiln.log: evidence for
regmap/common's read times, which kilnctl does not judge. A write refusal that shows the mapping disagrees with the build (the schema or regmap has no such field, a game
member or enum value is missing, a member is not a writable scalar) is a sample with an `error` (the row is `changed`);
guard, range and entry-specific refusals give no sample. A boot sample's "revert" composes the base again without the
probe, in memory: it shows that composing no rows keeps the base's bytes; the proof of a boot field is its write and read
back on the copy. Without the request file neither does anything (kiln.content checks once per start that the file is
there, without reading it). The test mod is never shipped (`tools/package/stage.sh` builds no `mods/tests`).

Registry evidence is diagnostic, not a sigdb self-test: no samples, missing state/ids, a producer failure or a producer
that does not build never blocks the gate or the sigport build mark. `regproof` still judges the rows fail-closed; no
evidence is `unproven`, and a disproof is `changed`, never `ok`. Internal producer breakage remains a FAIL in the log.
Before boot, the gate runs `regmap_check.py --record` against the **copy's** exe and deployed common mapping and installs
that reflection-checked candidate only into the disposable copy. This lets the live guard sample a new build without
requiring an already-proven record. It never copies the candidate into the source instance; it expires with the copy.
If candidate generation fails, the gate logs no evidence and the live guard stays closed.

`regmapDigest` ties a lab file, and the record a proof writes, to the mapping the run used: sha256 (lower-case hex) over `<file name>\n<sha256 of its
bytes>\n` for each `regmap/common/*.json` of the game's Kiln folder, in name order (build records are left out: they are
what the proof writes). kilnctl sets aside every suite whose digest is not the tree's, refuses a new build's values export
of another mapping, and with an instance refuses to judge a tree whose regmap/common differs from the deployed
`<game>/kiln/regmap/common`. The lab gate's copy starts with an empty `content/registry/proof/`. The record carries the
digest it was proven on (`"regmapDigest"`); kiln.content computes the deployed regmap/common's digest when it loads the
regmap and enables no row of a record whose digest differs, or that has none, and does not call that record verified
(registry.json's `regmap.verified`, the registry capabilities: "unverified regmap record"). The refusal says why
(review3 S4): "regmap/common differs from the one this build's record was proven on; a Kiln update is needed"; with files
in regmap/common that are not a registry's own `<registry>.json` (a copy left beside one), it names them and says to remove
them or repair or reinstall Kiln; for a server's own record (`"markedLocally": true`, which `kilnctl regproof --mark` adds
to the instance's copy only, never to the `--out` copy that is committed) it says to run kilnctl regproof again. An edit of
regmap/common needs a new proof (and a new client mirror).
`regmap_check.py` without `--exe` (tools/check.sh's registry step) fails when a committed verified record has no digest or
not this tree's, so such an edit cannot pass the checks unproven.

`registry-roundtrip`, one file per side and generation:
```jsonc
{ "format": 1, "kind": "registry-roundtrip", "side": "server", "exeSha256": "<sha256>", "generation": "live",  // live | boot
  "regmapDigest": "<sha256>",                                        // the regmap/common the run used (below)
  "constants": { "gear.seed": 10, "gear.creep": 0.15, "gear.armorOffset": 23, "gear.armorGradient": 15 },
  "kinds": { "items.manaCost": { "sint32": 138, "float": 0, "uint32": 0, "unknown": 0, "notInWorld": 55 } },   // live: impact config kinds per row
  "notInWorld": { "items.manaCost": ["game:...", ...] },             // live: the entries counted notInWorld
  "unsampled": { "drops.entries": "the game loaded no drop table for the loot containers the lab spawned" },  // live: why
  "notApplicable": { "recipes.unlock": "client-only: not on this side" },   // boot: rows of the other process, never sampled
  "effects": [ { "field": "loot.fixedRarity", "setting": "legendary for every entry", "observed": "...", "result": "followed" } ],
  "samples": [ { "field": "items.maxStack", "entry": "game:...", "element": null,     // element: a list element's index
                 "read": 20, "probe": 21, "readBack": 21,                            // through the schema
                 "rawBefore": [20], "rawAfter": [21],                                // each row path, through reflection
                 "reverted": true, "bytesBefore": "<sha256>", "bytesAfter": "<sha256>", "error": null } ] }
```
Raw values: the number of an int, float or bool member (a bool may be 0/1), a time member's nanoseconds, an enum's game
name, a bitmask's list of game names, an optional enum's [switch, name]. A probe must differ from the value before; a
read-only field is read, never written; the bytes are the entry's resource before the write and after the revert.

For `impactConfig` rows the live producer identifies the raw config type, never guesses it from a whole value, and
counts every entry of the id table per config kind (the suite's `"kinds": {"items.manaCost": {"sint32": 138, "float": 0,
"unknown": 0, "notInWorld": 55}}`; `unknown`: the entry holds the value but its kind cannot be read; `notInWorld`: the entry
is in the id table but not in the lab's world, so nothing reads it, and its id is listed under `"notInWorld"`). kilnctl
compares the counts with the values export (review3 S1): every entry the export holds the value for must be counted in a
kind or listed as not in the world. Entries not in the world do not block a live row (no edit reaches them on this build;
the record says how many, e.g. `"notInWorld": "3 entries not in the lab's world ..."`), but do block a boot row; any other
difference between the counts and the export, a kind name kilnctl does not know, or a missing export counts as unknown and
leaves the row unproven. Evidence is required only for the kinds
the build has (coordinator ruling, 2026-11-23): Sint32 configs need a Sint32 whole-number round trip and a fractional Sint32
probe refused without changing the value or bytes; float configs need a float-config fractional round trip; since dev.32 round 2
time configs (`"time"`, the raw value in nanoseconds) and enum configs (`"enum"`, the raw value the game's name) need one round
trip each, and a row of number configs records no time or enum kind. Since dev.32 J1c the kind is the config's type's
(kiln.gamedata's `type` of the config; kilnctl `CONFIG_KIND_TABLE` in roundtrip.rs, regmap_check.py `CONFIG_KINDS`, the producer's
`KindOfConfigType`), and the scaled configs are kinds of their own: `scaledSint32`, `scaledFloat`, `scaledTime`, `scaledUint32`
(a gem's values, which the game grows with its level: `scaleFactor`, `function` and `source` come first, so the value lies
elsewhere than a plain config's), and `uint32`. A whole-number kind (`sint32`, `uint32`, `scaledSint32`, `scaledUint32`) needs its
own whole round trip and named fractional refusal; an unsigned one (`uint32`, `scaledUint32`; TM2, R3c's rule on J1c's table) also a
negative probe (-1) refused for the game's storage (`refusalCode: "not_fit"`, "does not fit the game's storage of this field"),
never wrapped, or by the field's schema range before it (`"not_in_range"`: nothing negative reaches the binder then); `scaledFloat` its own fractional round trip, `scaledTime` its own time round
trip: the evidence of a plain kind never stands for its scaled one (items.staminaCost holds two ScaledSint32 configs on f0d824be,
which the dev.31 producer counted as Sint32). The new kinds are recorded only where the build has an entry of them, so the records
of rows without them keep their shape. kilnctl's reflection walk follows each kind's type to its `value` (a moved value carries
with a note, a retyped one or a kind's type gone on the new build changes every impactConfig row) and the dump holds those
types; regmap_check.py checks on each exe that every kind's type the build has stores its value as its kind says, and that a
row's `config` is a Kiln name (`ManaCost`, `StaminaCost`), `shown`, `program` or `0x` and 8 lower-case hex digits. A raw map's row (conv `configMap`, dev.32 R2d) is counted per
key, not per entry: the suite's `"kinds": {"buffs.configs": {"sint32": 184, "uint32": 11, "float": 161, "time": 43, "bool": 0,
"enum": 6, "reference": 67, "scaled": 0, "other": 13, "unknown": 0, "notInWorld": 0}}` (server f0d824be) counts every key of every
entry the lab's world holds by its kind (the
registry's, agreeing with the raw config's type; `notInWorld` counts entries), and kilnctl counts the values export's keys the same
way; each writable kind the build has needs a sample of its own (`"key": "0x..."`, `configKind`): sint32 and uint32 a whole round
trip and a named fractional refusal, float a fractional round trip, time, bool and enum one round trip each (an enum key's raw
value is the game's name the Kiln value already is); the read-only kinds are recorded with their counts, never written. A kind with no
entry is recorded in the record's `"kinds"` as "none on this build" and does not block the row (a later build that has it
must prove it); an `unknown` entry, or a suite without counts (the Sint32 and float cases are then required), leaves the row unproven. Refusal samples carry `configKind: "sint32"` (or `"uint32"`), `expectRefused: true`,
`refused: true`, `refusalCode: "not_exact"` and `refusalReason`; the code is emitted only for a native REFUSED outcome
whose reason starts with the stable `not_exact: ` token. Accepting or rounding the fractional probe makes the row
`changed`; missing any of these cases leaves it `unproven`. Whole-only evidence cannot prove the row.

`registry-values`, one file per side and build: every entry of every registry read through the schema, with the base as
state/registry.json names it:
```jsonc
{ "format": 1, "kind": "registry-values", "side": "server", "exeSha256": "<sha256>", "gameBuild": "1287369",
  "regmapDigest": "<sha256>",
  "base": { "origin": "live", "writer": "none" },                    // + "token" when the archive writer has one
  "registries": { "items": { "game:...": { "maxStack": 20, "power": 31 } } } }
```
An export whose base origin is empty, `none` or `unknown`, or whose writer is empty or `unknown`, is refused (writer `none`
is the game's own data, as shipped; any other writer, `kiln-eml`, `shroudforge-hosted`, `shroudforge-installed` or `external`,
is named in a note of the diff, and two exports with different writers get one more). Since 0.2.0-dev.31.18 the writer is
this start's real archive writer (state/registry.json `base.writer` and `base.archive`, registries README "Who else wrote a
field"); before, every start but a kiln-mode one said `none`, also where kiln-eml or hosted ShroudForge had patched the
archive. kilnctl compares the same way: a lab with EML or ShroudForge packages now gives a note instead of passing as the
game's own data.

**The old build** is the newest cached exe whose build has a verified regmap record (the instance's `kiln/regmap` or the
tree), not sigport's baseline. Its record, from the tree or else the instance (marked there and not committed yet),
carries the removal history and the pins: the candidate must carry every earlier removal and never give such an id
again, and keep every earlier pin or retire its id. Without that record the proof blocks; `--first-build` waives it only
where the side has no proven build yet. A row regmap/common marks unproven stays unproven with its reason whatever the lab
shows: a round trip proves the mapping, not when the game reads the value. A list or reference write must change the
game's members.

**Alias deltas (D3).** The full name-to-GUID table is made at every start from the game's own data; a record keeps only
what must not move, carried forward from the previous build's record:
- `renames` ({registry, guid, id}): this entry keeps this id: its debug name changed, the order of the archive changed,
  its drop table's templates changed, it holds a name another entry also has, or its name had characters outside the id
  grammar;
- `suffixes` ({registry, guid, id}): a clash suffix given once and kept;
- `removals` ({registry, id, removedIn}): an entry the build no longer has; its id is retired (never given again) and
  every edit naming it is refused "removed by game build ...".

Identifiers only (GUIDs and Kiln ids), never names or values of the game's data (coordinator ruling, 2026-11-20). Drop
tables are pinned when their name would move (or clash), not all at once: pinning every template-derived table name would
put a list of the game's template names in the repository; the previous build's id table plus these deltas keep every
id. How ids are made: docs/kiln/modding/registries/README.md "Ids"; the same rules in regmap_ids.py and regmap.cpp, tested
on native/services/content/tests/registry_ids_cases.json.

## views.json: the advanced views' alias table

The advanced registry views (`kiln.registry.view`, docs/kiln/modding/registries/views.md) name every other resource type and
its members after the game's reflection on the running build. This file keeps those Kiln names when a game update renames
something. It is not under `common/`, so it is not part of `regmapDigest`: an edit of it turns no registry row off.

```jsonc
{ "views": 1,
  "types":   { "quest": "keen::QuestDefinitionResource" },                    // the view keeps its name on the renamed type
  "fields":  { "quest": { "xpReward": "experienceReward" } },                 // the Kiln field keeps its name on the renamed member
  "removed": { "quest": { "repeatable": "1300000" } },                        // refused "removed by game build 1300000", never reused
  "ids":     { "pinned": { "quest|<guid>": "game:old_quest" }, "removed": { "quest|game:gone": "1300000" } } }
```

Deltas only (identifiers, never a list of the game's names or values); an empty or missing file is valid, and every name
without a row is the derived one (`registry/views.h`). A file that does not read is not used (kiln.log says why). Shipped beside
`common/` (tools/package/stage.sh, tools/deploy-server.sh) when it exists.

### Skill-point family conversions

`knowledgeKind` classifies `SkillPointUnlock` entries using `GameKnowledgeQueryResourceDb` action name/id links. Whole
`well_NN` flags are wells; `additional_skillpoint_NN`, `plant_N`, and the unnamed legacy entries of the root-reward table
are roots. Amounts are never classification inputs. `knowledgeRewards` is a balance family control whose storage is in
`GameKnowledgeResource`, not `BalancingTable`: the stage expands its rows to the classified entries. The boot writer
commits a family atomically, then applies all per-entry knowledge edits above it. Cached plans retain the knowledge
entries and their places. The mapping proof checks both resources and their reflected member paths on each build.

### Random loot rows (0.2.0-dev.32.28)

`storage.loot.slots.min` / `.max` (`RandomLootSlotCount`) and the read-only `storage.loot.slotsCap` / `creatures.loot.slotsCap`
(`InventorySetup.availableSlotCount`) are read by the fill that runs when a container is opened (`docs/re/content.md` 8.4a); a
lab on server f0d824be proved them (a data pack's edit from the start gave the silver chest exactly the 2 items it set). A
creature's template holds an `InventorySetup` almost never, so `creatures.loot.slotsCap` reads null on nearly every creature.
Storage has no `loot.disabled` row: the same lab set `RandomLoot.disableRandomLoot` on a chest and six openings still gave
their items (the game reads it when a creature is killed, `creatures.loot.disabled`), so the row was dropped before release.
The records of all three server builds and four client builds were bound to this `regmap/common` by hand with these rows
added, as for the balance rows: f0d824be's from that lab (its `kilnctl regproof` ran on the mapping with that row still in, 466 rows ok
of 482 and not marked verified: `--first-build` refuses a side that already has proven builds), the others by the byte-identical
layout of the three components (`kfc types --show`). The next `kilnctl regproof` of a build replaces them.
