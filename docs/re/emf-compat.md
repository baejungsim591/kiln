# kiln-emf: EMF mods on Kiln (how and evidence)

`native/plugins/emf/` builds `kiln-emf.dll`, a Kiln plugin that gives unmodified EMF (Enshrouded Modding Framework
through 0.6.22, MIT, "EMF contributors") mods an `EmfApi` v49 table built on Kiln's services. The user guide is
[docs/kiln/emf.md](../kiln/emf.md). EMF's own core is described in [emf-core.md](emf-core.md).

## The table
- **Header:** `native/plugins/emf/include/emf/emf_api.h` is EMF's public header and the one copy: since kiln#142 it
  carries EMF's history (EMF 0.6.23, the same v49 declarations as 0.6.22) with Kiln's two `world_setting_set` comments
  under a short MIT preface (`licenses/EMF-LICENSE.txt`). EMF's Lua host builds against it too ([emf-lua.md](../kiln/emf-lua.md)).
- **Size:** 144 function slots, `{version 49, size 1160}`; the original v21 prefix remains 592 bytes.
- **Every slot is filled.** The pinned SDK's default `emf::init` checks `size >= sizeof(EmfApi)`, so an empty slot would crash a mod.
  Unsupported functions are stubs that log once and return a failure. The probe checks this (`every function slot is
  filled`).
- **Who called:** most calls do not name their mod. kiln-emf finds the caller from the return address (`_ReturnAddress`,
  then the module that holds it) or from the callback's module, then from the thread's current context (a mod's
  `emf_mod_load` or callback).
- **Kiln owners:** each mod gets one, `emf:<id>`. It carries the mod's log lines and its content layers
  (big_stacks' `maxStackSize` changes are its own `kiln.content` layer).

<a id="pinned-emf-0622-v49-audit-issue-141"></a>

## Pinned EMF 0.6.22 / v49 audit (issue #141)

This change targets the MIT adapter `native/plugins/emf`, not `gpl/kiln-eml`. Public source was fetched into an
isolated audit repository; the shared older upstream checkout was not switched or modified. Only source and release
metadata were read. No upstream programs, Lua scripts, loader, game or server were run.

### Identities and package boundary

Repository: <https://github.com/matenm/emf-enshrouded>. These are immutable source identities, not a claim that a
release DLL has been tested or independently matched to its source.

| Contract | Exact upstream commit | Header SHA-256 (`sdk/include/emf/emf_api.h`) |
|---|---|---|
| EMF 0.6.20 / v48 baseline, Lua 1.41.0 | `38523f9c3e5808194fcf10801bacc50796b3f360` | `417643608de290324a36608536b4049ea89a43affddb0fd995e7cdb814c511c5` |
| Lua 1.42.0 introduction (untagged intermediate source, still v48) | `a9d3bea4624e24fec7626901097ae23d312f34a4` | `f5479d2850812fa5c6e44e42130ec055d6659aefbb0377121354f485d5ea4d85` |
| Lua 1.43.0 / v49 introduction | `ba437ba2b70e697af686c84d5b27b4b0f294a8e5` | `6a5eee59239b898f1f5b96e435ee5dccf6d6f7a81585a41673dddcb33dcf36fd` |
| EMF release tag `v0.6.22` (same v49 header, Lua manifest 1.43.0) | `a47284006f0eb22240639f8870bbc5ff5fcb8ef2` | `6a5eee59239b898f1f5b96e435ee5dccf6d6f7a81585a41673dddcb33dcf36fd` |

The vendored header below Kiln's MIT preface is byte-for-byte the tag's header (Git blob
`20c9b54106670040b47be959732a252bfa23b8c1`). Tag `v0.6.21` was also compared: it still has v48 and Lua 1.41.0;
Lua 1.42 is not its own EMF release tag. Pinned `scripts/package.ps1` copies `sdk/include` into the SDK and the
built `lua.dll` plus `mod.json` into `game/emf/mods/lua`; scripts and examples have separate package paths.

GitHub release id `456495022` reports the following asset identities. **Metadata only**: payloads were not downloaded,
opened, independently hashed or executed, so no binary-package equivalence is asserted.

| Asset | GitHub-reported bytes | GitHub-reported SHA-256 |
|---|---:|---|
| `EMF-0.6.22.zip` | 13140928 | `fb25c4fdb8f65929e0908587de5a8d62c580623ff9f6e59428896a4d63d3a76f` |
| `EMF-0.6.22-manual.zip` | 11687703 | `52f18fafe6daaccf0ebacb8b9a0e97d66652281d446e060d0d863c2760831c1e` |
| `EMF-0.6.22-source.zip` | 57830392 | `fdc0ce7878e9483c85a600463ac4bd3bd8e04eb258dbd92fc70a6da29c3f8dd8` |

The bundled Lua host (`tools/package/stage-emf-lua.py`) is staged from `EMF-0.6.23.zip` (bugs-1206): 13141265
bytes, SHA-256 `ff84aee790a404bd474ab00d10828c2ffb0a761f5b0dd8a0c3a3a7c6d087fbd5` (hashed from two separate downloads).
Its `lua.dll` (SHA-256 `6a5e72328856f0ec6bcf57f0383986f203737a019653bb55f35268a33df5aefb`) has the game's type layouts
from the 2026-12-02 update; 0.6.22's refuses `world:get`/`world:template` on that build. Same Lua manifest 1.43.0, same v49.

### Verified x64 C layouts and semantics

The authority is the pinned header plus `src/core/api_sizes.h`, `src/core/api.cpp`, `src/core/path_service.cpp` and
`src/core/move_orders.cpp`. `EmfApi` is a C function-pointer table, not a C++ vtable. It stays 1160 bytes, alignment 8,
with two `uint32_t` fields (`version` at 0, `size` at 4) and 144 unchanged pointer slots. In particular `path_find`
is at 1000, `enemy_move` at 1064 and the last slot, `spawn_facing`, at 1152. No slot is added/reordered in v49.

| Type/member | Exact type, x64 size/alignment and offsets | Contract and adapter behavior |
|---|---|---|
| `EmfPathQuery` | alignment 4; v37/v47 size 52, v48 size 56, v49 size 60; `moves` is `uint16_t` at 32; `max_nodes` is `uint32_t` at 48; `as_entity` is `uint32_t` at 52; appended `as_state` is `uint32_t` at 56 | `EMF_PATH_AS_CALM = 0`, `EMF_PATH_AS_GUARD = 1`. Guard needs an enemy `as_entity`, its extended move bits and roaming costs, in a server-world callback. Unknown states are refused upstream. Kiln copies old/new prefixes within `size` and carries creature calm/Guard profiles, moves/jumps and doors through native Ex requests. Unknown states and Guard without an entity are refused without a fallback. |
| `EmfPathResult` | unchanged from v48: size 48, alignment 8; `const uint32_t* doors` at 24, `uint16_t moves` at 32, `uint8_t jump_up/jump_down` at 34/35, `float width/height` at 36/40; field end 44, padded size 48 | The adapter delivers 48-byte results with the native used plan and callback-owned per-point door IDs. The result is callback-owned, so older mods read only their known prefix. |
| `EmfMoveOrder` | unchanged size 136, alignment 8; `uint32_t flags` at 8; `const EmfPathPoint* points` at 16; `char why[96]` at 32; `float stuck_seconds` at 128 and `float hold_seconds` at 132; v40 minimum prefix 128 | New `EMF_MOVE_CLEAR = 0x10`, enemy moves only: an arrival point requires a building-block-clear line 1 m above both feet positions; not terrain line-of-sight. Upstream refuses unknown flags and CLEAR if wall checks are unavailable. Since 0.2.0-dev.31.13 Kiln carries `enemy_move` (api_orders.cpp) and now carries CLEAR through `kiln.build.find_wall` (building-only, feet + 1 m; unreadable is not clear); a missing wall-query service is refused before points; unknown flags do not become a supported move. Undersized requests are refused untouched. |
| `EmfOffer` | unchanged size 24, alignment 8; `uint32_t sequence` at 16; `uint8_t range_m` at 20 | New named constant `EMF_SEQUENCE_CHEST = 0x3E49C160` uses the entity's own `InventorySetup`; an offer does not create inventory. Existing offer translation preserves the hash in `InteractionOfferRuntime` bytes at 8. Host tests prove byte forwarding, not a storage-screen or inventory gameplay check. |

### Lua, keys and loader behavior

- Both pinned Lua manifests declare `"emf": 20`; the actual Lua DLL source calls `emf::init(api)` with the default
  current-header contract. The SDK default branch checks table **size**, not `a->version >= EMF_API_VERSION`;
  its opt-in lower-minimum branch also checks the explicit minimum version. All v48/v49 full tables are 1160 bytes,
  so this is not evidence that the unmodified Lua DLL previously failed startup on v48. `has_v49()` checks version
  on top of earlier slot/size helpers. The adapter now advertises 49 and admits manifest minimums through 49;
  unknown future minimums are refused. Those helpers are not path/Guard/CLEAR capability probes.
- Lua 1.42 (`src/lua_host/bindings.cpp`) accepts only named offer sequences `touch`, `button`, `chest`; arbitrary
  sequence options remain errors in the Lua host. The C API already forwards sequence hashes and is not narrowed.
- Lua 1.43 `path_bindings.cpp` accepts only `state = "calm"` or `"guard"`, requires `as`, and errors below version
  49 if `state` is explicitly supplied. Creature-profile calm/Guard queries now reach the C Ex adapter; a missing profile is refused, never downgraded to walking. Its
  `move_bindings.cpp` accepts boolean `clear` and ORs CLEAR into the existing flags; a valid move on Kiln now
  uses the carried building-only wall-clear arrival check. These Lua outcomes are traced from source, not executed here.
- `keys` and key-setting `"shared": true` are upstream console/app conflict diagnostics (`src/core/key_list.*`,
  `manifest.*`), with a numpad scan-code fix; `sdk/include/emf/keys.hpp` is unchanged from v48. There is no new
  `EmfApi` key slot. Kiln's current settings parser accepts but ignores `shared`; no equivalent key-list UI or
  conflict semantics are claimed. Existing wheel/key input behavior is unchanged by this change.
- Upstream `src/core/mods.cpp` discovers `emf/mods` DLLs/manifests, checks minimum API, switches, side and dependencies,
  and automatically adds a `lua` host dependency for `.lua` `main` files. `src/lua_host/host.cpp` enumerates
  `EMF_MOD_SCRIPT` records via `mod_info_at` and opens `mods_dir/source/main`, not an absolute Library path.
  Kiln's existing profile/drop-in discovery and settings mirror remain in use; it marks `main` records SCRIPT and
  checks declared dependencies but does **not** synthesize that upstream implicit host dependency. This existing
  reporting difference is not repaired by raising the ABI version, and SCRIPT alone does not prove a host ran it.
- Upstream `src/loader/content_owner.h` now chooses Kiln as EML owner when the game directory contains
  `kiln/kiln.json`, even in forced-on content mode; no second EMF content build should be attempted by that loader.
  That is separate from EMF-mod ownership: kiln-emf still steps aside for a running EMF loader/core. No EML, GPL,
  launch ordering or ownership configuration is changed here.

### Scope and checks

`tests/abi_test.cpp` freezes types/offsets and the whole slot map; `tests/v26_model_test.cpp` covers v48/v49 table
sizes, minimum-version normalization and unknown later versions, plus chest-sequence bytes. `tests/path_test.cpp`
checks absent-service refusals with exact 52/56/60-byte queries, calm/Guard/unknown states, null
inputs and callback sentinels (ASan/UBSan on the host). `tests/path_walk_test.cpp` now checks the production
`api_paths.cpp` against a fake native queue: prefix reads, used fields, statuses, cancellation, cross-thread calls
and teardown; since 0.2.0-dev.31.13 the 128/136-byte move orders and
CLEAR/mixed/unknown flags are `tests/orders_test.cpp` (the carried `enemy_move`).
These host tests use fake services only, without a game or new game hooks. The live probes' current-header
version pins are updated, but no probe/game/server was launched. Full player-facing feature parity, Lua DLL startup,
release payload equivalence, keys UI, and in-game chest behavior remain unverified. The separate #142 Kiln-native
path/orders work must be trial-merged and built/tested by the coordinator; this change does not activate it.

**Ownership update (0.2.0-dev.32.23):** Kiln no longer chains EMF's loader/core, and kiln-emf always hosts EMF
mods. The step-aside behavior and lab evidence below are historical; current install/repair behavior is in
[emf.md](../kiln/emf.md#when-emf-itself-is-installed). No new EMF function is implemented by this ownership change.

## Load sequence (`plugin.cpp`, `mods.cpp`)
Everything runs in `on_ready`: after all services and plugins ran `kiln_plugin_main`, still before the game's entry
point.
1. **Step aside** when EMF's real core can run in this process:
   - `GetModuleHandleW("emf_core.dll")`; or
   - a loaded module that exports `emf_loader_identity` / `emf_core_start` (EMF's `dinput8.dll` loader, chained by
     Kiln's proxy in DllMain).

   Chain lists that name EMF's loader without it being loaded (`dinput8-chain.ini`, `kiln/chain.ini`, a DLL with
   EMF's `EMF-LOADER-` marker in `kiln/chain/`) are only logged. When stepping aside, kiln-emf reads
   `emf/emf_core.log` at server step 50. If EMF went idle there, it logs how to switch EMF's loader off.
2. **Discover** the mods:
   - With `kiln.profile` v1 and mode ACTIVE/ONCE: the profile's `emf` entries (folders with `mod.json`), plus
     `<game>/emf/mods` when `dropins()` has the EMF bit.
   - In mode LEGACY, or without `kiln.profile`: `<game>/emf/mods` only.
   - In mode NO_MODS/INVALID: nothing.
   - Folder mods and loose DLLs follow EMF's reference.md: the id is 1-48 of `a-z 0-9 _ . -`, and a loose DLL's id is
     its lower-case file name. The first copy of an id wins.
3. **Decide** each mod. Reasons are logged, and kept in `state/emf.json` and `mod_info`:
   - the switch (ini `enabled`, else `mod.json` `enabled`; a profile entry with `enabled: 0` is always off);
   - `"emf"` > 49 is refused;
   - `side: "client"` on a dedicated server is skipped;
   - `main` makes a script mod (status SCRIPT, run by `lua`);
   - required dependencies that are missing, off, rejected, failed or of the wrong version reject the mod. Version
     ranges are EMF's: `^ ~ >= > < <= = x * a - b ||` plus comma/space AND.
4. **Order:** Kahn's algorithm over required and usable optional dependencies, ties by source name. An optional-only
   cycle goes by name. A required cycle rejects its mods.
5. **Load:** `LoadLibraryExW(dll, LOAD_WITH_ALTERED_SEARCH_PATH)`, then `emf_mod_load(&table)` inside
   `seh_call`. A false return or a fault (C++ exceptions included, code 0xE06D7363) marks the mod FAILED. There is no
   `FreeLibrary`, ever. A dependency that failed rejects its dependents.
6. **After all loads:** the programs that `on_event` / `register_program` asked for go to `kiln.world`. They must be
   registered before the server world finalizes its programs, which happens at its first step. Then the ticks are
   subscribed and `state/emf.json` is written.

## Threads and callbacks
- **"After the world's step, on its thread, no jobs running"** (EMF's rule) maps to Kiln's Post phase:
  - server world: `subscribe_tick(POST)`, after `WaitWorldJobs`;
  - client and prediction worlds: `subscribe_world_tick(kind, POST)`.
- **Post, in this order:** `on_event` deliveries (copied during the step by kiln-emf's programs), queued commands
  and chat lines, `run_on_world`, `on_tick`, then setting-change callbacks.
- **Server Pre:**
  - `kiln.saves` events become `on_load` / `on_save`, read with `next_event` polling. `set_pump` is not used: it has
    one owner, managed Kiln.Saves.
  - World-setting writes, teleport READY timers, `emf/commands.txt`.
- **Results that `kiln.items` / `kiln.world` deliver in Pre:** put/take and teleport results run there. That is still
  "after the step" and as safe as Post. A result requested inside a command keeps the command's context, so the
  reply still reaches the player.
- **Guards:** every mod callback runs under `guarded()` (an SEH guard). A fault logs the module+offset and disables
  that callback only. The server runs on.
- **The world-callback rule:** `spawn`, `destroy` and `give_item` refuse outside a world callback on the server world
  (thread-local `t_ctx`), as EMF does.

## Function mapping (by area)
- **Worlds:**
  - `server_world` / `client_world` = `api->world(kind)`.
  - `world_kind` compares with the live worlds, then reads `storage.kind`.
  - `world_tick` reads the u32 at `world + world.storage + storage.clock`.
  - `ecs_time_ns` = `storage.clock_period × clock`. Probe: tick 1048 = 17.5 s.
- **Components:**
  - Kiln's component hash (FNV-1a of `keen::ecs::<Name>`) equals EMF's types.json `qualifiedHash`: CurrentTransform
    `0x027ac564`, Health `0xdc101091`, PlayerState `0x6ff967bb`, NetworkHealth `0x216eb5f9`.
  - `get_component` on the server world = `kiln.world.component`. On other worlds it calls the game's
    `GetComponent(Slice*, world, hash, entity)` under SEH, on that world's thread.
  - `get_template_component` = `GetTemplateComponent(world, hash, entity)`. The size comes from `TypeByHash(hash)`
    +0x40 (probe: ActiveNpcState 456 bytes, the size EMF's header has).
  - `NpcCommon` is template-only, so `get_component` returns null for it, exactly as in EMF.
- **for_each_entity:**
  - It walks the storage's entity map. The layout is derived as `kiln.world` derives it: capacity/values from
    `world/storage.entities*`, bits/keys from the singleton map, both cross-checked. Snapshot first, then callbacks.
  - The map has a fixed slot count (1,048,576 in a hosted game's server world). Since 0.2.0-dev.30.7 the snapshot copies
    the occupancy bits (128 KB) and then only the occupied slots' keys (`src/entity_scan.h`); up to 30.6 it copied all 4 MB
    of keys into a fresh allocation per call, 0.8-1.9 ms per call on the host benchmark (`tests/entity_scan_test.cpp`,
    22,866 entities) against 0.15 ms now.
  - Probe: 2818 entities, 2702 with a 56-byte CurrentTransform.
  - Client and prediction worlds use the same layout from the client's composed sigdb (offline check: the world
    constants resolve on enshrouded.exe 26404966); not yet run in game.
- **Items:**
  - `for_each_item` / `find_item` / `item_info` use the `kiln.items` catalog. The max stack is read live from
    `kiln.content` (`maxStackSize`): the catalog is a load-time snapshot, and big_stacks would otherwise raise again on
    every pass.
  - `item_data` = the `kiln.content` entry address. Size `TypeByHash("keen::ItemInfo")` = 2088.
  - `set_item_max_stack` = `kiln.content.set(owner, ITEMS, id, "maxStackSize")`, which also turns on the stack guard.
- **Inventories:**
  - `put_items` / `put_items_ex` use `kiln.items.give` with NOTIFY (+LEVEL/RARITY).
  - `take_items` uses `kiln.items.take` (+EXACT_SLOT).
  - At most 64 requests wait at a time, as in EMF.
- **Spawn:**
  - `spawn` = `kiln.spawn.spawn` with NO_TRACK, and TRANSIENT unless the template is an NPC. EMF: "not saved
    (except villagers)".
  - `give_item` = `kiln.spawn.spawn_item` 1 m above the player.
  - `destroy` refuses ids 1..1023.
  - 0.2.0-dev.32.23 native-service pass: `remove_building` is a checked static-prop pickup, not an alias of destroy.
    `api_game.cpp` combines `kiln.build.prop_info/prop_remove_by`, qualified component presence, `kiln.items.read`
    (linked/virtual inventories), `kiln.content`'s reflected `placementConsume` and the appended
    `kiln.spawn.spawn_item_ex`. All refusals precede deletion; the same entity cannot refund twice in one step.
    The native pickup payload uses its reflected rarity byte on both supported pickup layouts, owned in the Gate
    and origin records. Force splits contents at 65535 per pickup, with gear level/rarity; a player refund queues
    native give and drops at the original position +0.5 m if nothing fit, never into a later session.
    Host fixtures: `tests/remove_building_test.cpp`, `native/services/spawn/tests/gate_spawn_test.cpp`; native
    static-prop restrictions and offer-registry invalidation timing keep removal partial. No game/save check.
- **Blocks:**
  - The 0.2.0-dev.32.23 native-service pass enables `EMF_BREAK_DROPS` through `kiln.build.break_box_by`: reflected material
    loot references and exchange rates, catalog validation, and owned `spawn_item_ex` pickups. Fractional yield is per
    package/server session; buildings contribute one, terrain fill/255. Only exact verified removals yield loot. Pickup
    failures preserve actual counts and fail only the request, without a voxel-fault latch. Drops appear at each sphere
    centre rather than a column's request midpoint; Kiln still clears exact cells, without isolated-terrain cleanup.
    Production host fixtures cover the policy, reflection, runtime and EMF adapter; no game/save/replication check.
- **Combat:**
  - `attribute_get` / `attribute_add` (api_attributes.cpp) = `kiln.combat` v2 `attribute_get` / `attribute_add` for health,
    stamina, mana (and body heat, oxygen). EMF's ids are the game's: kiln.combat resolves the same numbers at run time
    (checked by its host test and the combat lab), so an id goes through unchanged. The add clamps at the pair's minimum
    and maximum; maximum ids are refused. Off the tick thread the add is posted. XP and level ids stay on `kiln.progression`.
    The v2 entries are used only when the core's table reaches them (`header.size`).
  - `damage` = `kiln.combat.damage`: reaction 2 (light), aggro toward the attacker.
  - Probe: Vukah 119/119, killed by a 1119 hit, whose HitEvent reached `on_event`.
- **Wheel and windows (client):** `wheel_open` (api_wheel.cpp) opens kiln.ui v2's radial wheel; the pick or cancel reaches the
  mod's callback after the next step of its world kind, as the window events do. Refused (false, logged) on a dedicated
  server and for a bad definition, another wheel, the Kiln menu, no world of that kind. A world that ends closes it silently.
  Window right clicks are `EMF_UI_RIGHT_CLICK` from kiln.ui's `is_item_clicked`. Not reproduced: EMF hiding a held hold
  key from mods that poll the keyboard. Probe: the server refusals; drawing and picking are on the client checklist.
- **Teleport:** `kiln.world.teleport` (FIND_GROUND/FACE_YAW/CHECKPOINT; EMF's bounds 0..10240 / -1000..5000).
  - The Kiln result becomes MOVED/FAILED + OFF_TARGET/RAW_TARGET + LAST.
  - NOTIFY_READY: the first callback has no LAST. READY+LAST follows 1 s later for players and at once for other
    entities. Kiln cannot yet see when a player's game is ready.
  - Probe: villager 1160 moved 2 m (1.07 m off after the ground search) and back.
- **Chat:**
  - `chat_tell` / `chat_broadcast`, and flags 0 of the v30 `_ex` variants, use `kiln.chat.say_by(owner, recipient,
    line, recipient)`: every recipient gets their own speaker/account, not one speaker broadcast to everyone.
    `EMF_CHAT_SYSTEM` uses `send_by`, a nameless notice. Older service tables use `say` / `send` instead. The local
    host gets the existing `kiln.ui` note for either mode (EMF's host does not display the server chat echo).
    Off the tick thread, the send is posted with its owner and mode and refused if its world/session changed.
    Host tests: `native/plugins/emf/tests/chat_test.cpp`, ASan/UBSan; live display and upstream Lua not checked.
    Splitting/cleaning keeps 10 nonempty lines, then "..."; 1024 bytes; controls become '?'; empty lines (including
    a trailing newline) are now skipped, as on EMF. Rate policy is unchanged: 30 lines per mod in a rolling 10 s.
    Failed-send budgeting, the Lua host's higher upstream budget
    and connections without spawned entities remain differences ([parity](../kiln/emf-parity.md#c-api)).
  - `player_name` comes from `kiln.chat.find_player`, else `kiln.players`.
  - Upcoming `player_character_name` uses the appended `kiln.players.character_name` at the call on the server's
    thread, not the platform-name snapshot. Native players reuses kiln.items' existing qualified
    CustomPlayerStringsSystem read (`names.cpp`: key/hash and record checks), then validates display UTF-8 and
    cuts only between characters. Native/adapter fixtures cover this path without new raw game-layout reads;
    actual joined-player character text is still a merged-build check.
- **Commands:**
  - A `kiln.chat` subscriber (Pre) consumes `/<registered EMF command>` and runs it after the step.
  - Admin = the game's admin bit (`kiln.players`), or `[chat] admins` / `everyone`. `deny` and the rate limit are
    EMF's.
  - `emf/commands.txt` is renamed, read and deleted every 0.5 s, and runs as the console.
  - `/help` is left to Kiln.Chat. EMF's built-ins answer as `emf.help`, `emf.mods`, `emf.settings`, `emf.set`.
- **Saves:** `on_load` = `KILN_SAVE_EVENT_LOADED` (slot), `on_save` = WRITTEN, `request_save` =
  `kiln.saves.request(REQUEST)`.
- **World settings:**
  - `kiln.settings`, using EMF's short names (`loot`, `day_minutes`, ...). Durations are given in minutes (Kiln uses
    ns).
  - Values are cached in Pre whenever `status.revision` moves, so `get` and `info` work from any thread.
  - `set` / `reset` are queued for the next Pre. Changes from anyone fire `on_world_setting_changed`.
  - Since Kiln 0.2.0-dev.32 `set` has no range ("no limits for mods", [settings.md](../kiln/services/settings.md); the
    owner confirmed it for EMF mods on 2026-11-27: they are mods and get no limits): `info`'s min/max are the game's own
    range, a value outside it is kept as it is. A value that is not a finite number, not whole where the setting is, or
    past the game's 64-bit count (a day of 1e12 minutes) is still refused (`src/ws_value.h`).
  - `persist` is stored in `<configDir>/emf/world_settings/<slot>.txt` and applied again after each load.
  - A value outside the game's range survives a restart through `persist` only. An EMF mod gets no widened difficulty
    bound (no layer in the difficulty registry, unlike a Kiln or SET mod's): its owner is `emf:<id>`, which kiln.settings
    does not attribute. Without `persist`, a value saved into `enshrouded_server.json` (or a hosted world's save) is taken
    back into the game's range at the next start. With `persist`, EMF sets it again after the load, with no range.
- **Programs:**
  - `register_program(_def)` = a `kiln.world` SYSTEM|HOST_ONLY program in `each` mode. The mod's
    `fn(program_context)` runs inside it on a worker thread.
  - `program_singleton` / `program_read_other` read the iterator slots.
  - `emit_event` = the game's emitter through the job in the events-out slot, as `kiln.gameplay` does
    (`gameplay/JobEventBuffer`, `JobProgramId`, `EmitEvent`, and `ProgramTime` for the timestamp). The size comes from
    reflection; 256 bytes or more is refused.
  - `read_events` walks the events-in queue: one event type per program, the limit of `kiln.world` v1.
  - Probe: 3 StopGuardingEvents with a marker (a guarding entity nobody has) were sent and read back the next step.
- **on_event:** one SYSTEM program `emf_ev_<Event>` per event type (events_in = [Event]). It copies records during
  the step and delivers them in Post.
  - The record stride is the event's reflected size. EMF refuses sizes that are not a multiple of 8, and kiln-emf
    refuses them too.
  - Queue layout: `combat/evq.*` constants, the walk `kiln.combat` uses.
  - Live sizes on svn 1285601: EntityDiedEvent 16, HitEvent 248, PickupEvent 48, CraftRecipeEvent 56.
- **Hooks and patterns:**
  - `resolve` uses the alias table below.
  - `hook` / `hook_pattern` / `hook_address` = `safetyhook::InlineHook` with StartDisabled: `*original` is set
    before `enable()`. Only executable image memory is accepted.
  - `find_pattern` scans the exe file's sections. Probe: EMF's SimStep pattern finds SimStep although Kiln's own
    hook patched it in memory. REL32 follow works, and an ambiguous pattern is refused.
  - Probe: `hook("SimStep")` chained over Kiln's core SimStep hook: 410 detour calls in 17 s.
- **write_memory:** every page must be MEM_COMMIT + MEM_PRIVATE and not executable. Write-protected data pages are
  unlocked for the copy (`VirtualProtect`) and restored. The probe wrote item data, and a write into code was refused.
- **game_build:**
  - `known` = `build_info.verified`. sleep idles on an unknown build, and Kiln's verified builds are the ones whose
    layouts are checked.
  - `number` = the svn from `kiln/sigdb/builds/<side>/<sha>.json`. Probe: number 1285601, known 1, server 1.
- **Settings and mod info** (`settings.cpp`): see docs/kiln/emf.md. The INI parser and writer are kiln-emf's own and
  keep other sections and keys. `<game>/emf/config/<id>.ini` is a mirror, written when content differs. The schema
  snapshot follows contracts.md 5.5: `type` is the Kiln kind, `emfType` / `choices` / `options` / `step` / `group` /
  `enabledWhen` ride along.

## v39 enemy orders and v40 move orders (`api_orders.cpp`, `orders_model.*`; since 0.2.0-dev.31.13)

EMF's rules come from its header (v39/v40 comments) and its own core (`src/core/enemy_orders.cpp`,
`move_orders.cpp`, upstream 0.6.9, read for the checks, texts, limits and statuses; nothing copied into Kiln's game
code). How each part reaches the game on Kiln, and the evidence for it:

| EMF does | Kiln does | Evidence |
|---|---|---|
| writes `SelectedTargets[0]` (target, root) and `DynamicAggro.allowTargetSwitches = false` after every step | `kiln.creatures` `target_prefer`: the pick and `DynamicAggro.nextAllowedTargetChangeTime` = never, re-asserted every Pre | docs/re/npc-internals.md 4.4 [rt]: the game switches only when now passes that time, `allowTargetSwitches` is the game's own end-of-update write |
| an alarmed aggro entry (100) and `state = Combat` for an enemy at rest | `kiln.creatures` command ATTACK (AddThreatTargetEvent, threat 100; again every 3 s while it is out of its fight with the target) | docs/re/creatures.md 11 [rt]: AddThreatTargetEvent put a PlayerAlly Vukah in Combat with the target as `SelectedTargets[0]` |
| `damage`: a hit rule | Since 0.2.0-dev.32.23, uses the shared EMF hit-rule registry with enemy/target, scale 1, add = damage, kinds 0; zero needs none. Every order ending/replacement removes its rule; refused replacements preserve the old order. | Upstream `core.cpp:1438-1447`, `enemy_orders.cpp:47-70,113-115,193-196`; production `orders_test.cpp::test_order_damage` with the shared native before-hit subscription (ASan/UBSan, no game) |
| the guard order on a waypoint (StartGuardingEvent through its own program), Idle first for a calm creature | `kiln.creatures` command GUARD; no state write | docs/re/creatures.md 12 [dis][rt]: StartGuardingEvent sets `guardEntityId` within 2 s and Guard walks the path walker; [rt] a guard of an entity 12-25 m away |
| the waypoint: the TestTransform template through `spawn` | the same template through `kiln.spawn` (no track, transient) | EMF's GUID, `kWaypointGuid` |
| `currentGuardTargetDistance` (+0x468) of the creature for the arrival radius | `guardSetup.targetDistance` of its template (`kiln.creatures` `ai_get`) x 1.2 | docs/re/creatures.md 12 [dis]: the guard distance is that value times a random factor on entering Guard (2.5-3.6 m for 3 m) |
| `guardEntityId` and `homeZonePosition` written when the move ends | GUARD / STOP_GUARD commands; `kiln.creatures` set `KILN_CF_HOME` without a layer | the same events; the home field is kiln.creatures' |
| nothing stands between EMF and another controller | each order and move holds a `kiln.creature_control` lease: PetCombat (orders) and EngineGuard (moves), both AI-on | docs/kiln/services/creature-control.md: AI-on roles keep the game's AI running and the SteeringAgent in place; the base group makes a move on another owner's pet Busy |

Not qualified from static evidence, and so not done: clearing fights on the way (`EMF_MOVE_PEACEFUL`,
`_PEACEFUL_ALL`: EMF writes the aggro slots and the pick; Kiln has no service that clears them), writing the AI state (Combat to Idle at an order's end, Idle before a guard). Each is refused with
its reason or left to the game, as the parity rows say. The v49 `EMF_MOVE_CLEAR` wall check now uses `kiln.build.find_wall` with flags 0 and endpoints 1 m above
the feet. Only NOT_FOUND with refusal NONE is clear; other results keep walking or end stuck/timeout. Host tests
cover 128/136-byte orders, blocked and unreadable lines, clear arrival and stuck. No live game run checked any of it
(no client or server was started for this change).

## v32 buffs and v35 player_view

Since 0.2.0-dev.31.13 (`api_buffs.cpp`, `api_view.cpp`, `buffs_model.cpp`). No hook, signature or engine call was
added: every engine access goes through an existing Kiln service or reads static data.

- **BuffType records** (`buff_types`, `buff_type`, `buff_text`, and the slot/faction/default time `buff_apply` and
  `buff_remove` use): `BuffRegistry` singleton → `+0x20` collection resource (the qword kiln.gamedata finds at run
  time and checks against sigdb `gamedata/buffreg.collection`, taken from getBuffType's `mov r11, [rdx+disp8]` on both
  executables; since 0.2.0-dev.32.16 kiln-emf reads the collection where that capture says and refuses without it,
  before it refused when the capture was not 0x20 and read +0x20 when it was missing) → `+0x18` `buffs` BlobArray
  `{s32 self-relative, u32 count}` → 184-byte records (docs/re/gamedata.md: `BlobArray<BuffType 184 B>` **[refl]**).
  Since 0.2.0-dev.32.16 kiln-emf takes the record size, `buffs` and every field below from kiln.types by name
  (`buffs_model.cpp` TypeLayout; a missing field or one of another size refuses), so the offsets below are what every
  build Kiln has a record of reports (clients 26430625, 27054636, 27063612, 27093864; servers 26430253, 27054986,
  27094742). The fields at EMF's offsets, against what Kiln knows:

  | Offset | Field (Kiln's catalog of the reflection, in order) | EMF | Kiln evidence |
  |---|---|---|---|
  | 0x00 | `buffTypeId` u32 | id | docs/re/gamedata.md: id `+0` **[dis]** |
  | 0x04, 0x05 | `slot` (BuffSlotType u8: Food, Buff, Debuff, Rested, TerrainDebuff), `applyType` (Invalid, ResetTime, ReplaceAtEnd, Replace) | slot, apply_type | catalog order and enum names |
  | 0x08 | `defaultLifeTime` Time | default_ns | catalog order; gamedata.md runs changed it (3 → 9 s) **[rt]** |
  | 0x10, 0x20 | `name`, `description` (LocaTag GUIDs) | name_tag, desc_tag (FNV-1a) | catalog order; kiln.content `text()` takes FNV-1a of a LocaTag GUID |
  | 0x30..0x32 | `isFoodPoison`, `hideInUi`, `showAsTag` | flags | catalog order |
  | 0x49, 0x4a | `despawnOnDeath`, `isSaved` | flags | gamedata.md: isSaved `+0x4a` **[dis]** |
  | 0x5c | `factionExcludeMask` u16 (bit 7 = Player) | faction_exclude | catalog order and enum (Environment .. Ancients; Player is bit 7) |
  | 0x88, 0x98 | `onTimeout` (follow-up GUID first), `onTimeoutIsSet` | follow_up | gamedata.md: onTimeout `+0x88` **[dis]**; kiln.gamedata reads `onTimeout.followUp` |

  Kiln's content catalog of the server (`<Kiln data>/catalog/server.json`, `fields.buffs`, the game's reflection)
  lists `buffTypeId, slot, applyType, defaultLifeTime, name, description, isFoodPoison, hideInUi, showAsTag,
  requiresSameGemForDisplay, icon, color, hideDurationInUi, despawnOnDeath, isSaved, impact, factionExcludeMask,
  impactValues, uiValues, onCreate, whileApplied, onTimeout, onTimeoutIsSet`. Laid out with their sizes (u32, u8, u8,
  Time at 8, two GUIDs, four bools, a 16-byte icon reference at 0x34, a u32 colour at 0x44, two bools, isSaved, a
  16-byte program reference at 0x4c, u16) the offsets are EMF's, and the arrays after them land on Kiln's disassembled
  configurations +0x60, uiValues +0x70, onCreate +0x78, whileApplied +0x80 and onTimeout +0x88. Not read back in a
  live process by this change.
- **An entity's buffs:** `kiln.playerstate` `buffs()` reads `keen::ecs::BuffContainer` (472 B: `foodBuffs[4]` +0,
  `genericBuffs[16]` +48, `genericDebuffs[16]` +240, `restedBuff` +432, `terrainDebuff` +444, each `BuffInstance
  {buffEntityId, typeId, cleansed}` of 12 B) and the buff entity's `BuffNetworkData {lifeTime, endOfLife, buffTypeId,
  level}` by reflection (sigdb/types/*). The record's new `index` is the array index in its group. BuffContainer is not
  on a client world (docs/re/player-state.md: server only **[dis] [rt]**).
- **Giving / removing:** kiln.abilities' natives table names `applyBuff` 0x91f30b26 (argc 5, server fn +0x17cb50) and
  `removeBuff` 0xca687904 (argc 3; verify.cpp: its third argument is dereferenced unchecked, so the program always
  connects it) (docs/re/abilities.md). applyBuff hashes the buff reference's GUID and looks it up in the buff registry;
  its result byte is 1 when it applied (ShroudLink's notes, `native/plugins/shroudlink/upstream/server/src/buffs.rs`).
  kiln-emf's programs push the arguments in Kiln.Abilities' order (managed/tests/Kiln.Blocks.Tests/RemoveBuffTests.cs
  fixes the remove order), `GSTORE` the apply result into a bool and set a bool Done; both pass kiln.abilities'
  verifier in the host test. The impact entity is the game's generic impact template `a4207ae9-...` with Impact,
  ImpactHierarchy and Faction components (sizes 24, 16, 1 from sigdb/types), as Kiln.Abilities' RunProgram spawns it.
- **Item-aware gives (0.2.0-dev.32.23):** appended native `kiln.abilities.buff_apply_item` connects the existing game's
  `applyBuff` argument 3 (`ItemId`, not a slot or GUID; `tools/impact/data/natives.json`, static trace in abilities
  notes section 13). The service validates the item/catalog, builds a verifier-checked program, creates an owned
  transient impact and sets buff/target/duration/item overrides. No invented inventory-use or consume event. EMF
  retains its queued Post callback and existing readback; its native result variables remain Applied 3 / Done 4.
  Source stats still reach the buff through the impact root, not copied into EMF's own context, so giving stays
  partial. Host tests cover the producer and adapter; actual food effects/time/save/replication remain unverified.
- **player_view:** `keen::ecs::CurrentTransform` = `WorldTransform {WorldPosition position (3 x s64, 32.32 fixed) +0,
  Quaternion orientation +24, float3 scale +40}` (56 B, sigdb/types, both sides). Camera: `kiln.render` camera(),
  whose rotation is camera space to world (docs/re/client-render.md "The camera"). Headings: forward = q · (0, 0, 1),
  `atan2(x, z)` in degrees, as EMF's player_view.cpp.

## Signature aliases (EMF name → Kiln sigdb), server svn 1285601
`tools/sigport/sigdb_check.py` resolved Kiln's symbols offline against the server exe (sha `c5c9fe50…`). Each EMF
entry below matched the same RVA that EMF's pattern finds (`sigdb/evidence/emf-0.3.3-signatures.json`, hand ports):

| EMF | Kiln | RVA |
|---|---|---|
| SimStep, GetComponent, GetEntityTransform, GetTemplateComponent, SpawnWrapper, GameLog, AddLogListener, RegisterSingleton, WaitWorldJobs | same name (core) | 0x6c8f10, 0x64ed50, 0x64fd40, 0x64fae0, 0x620d00, 0x575890, 0x545890, 0x67e720, 0x6ca080 |
| RegisterProgram, RegisterAllPrograms, IterBegin, IterNext, CurrentEntityId, MarkWritten, ReadOther, QueuePush | `world/*` | 0x67ede0, 0x245960, 0x663b30, 0x65e610, 0x65b870, 0x66f040, 0x64e9e0, 0x5f9f60 |
| CreateEntity, DestroyEntity | `spawn/*` | 0x623ce0, 0x63e8a0 |
| InventoryTxCtor/TxInit/AddItems/Commit/Rollback/FreeArrays/RemoveItems | `items/*` | 0x3ed10 … 0x1b0d90 |
| SetTimeOfDay | `time/SetTimeOfDay` | 0x959820 |
| Save2WriteWorld, LoadSavegameStep, RequestServerSave | `saves/*` | 0x72cb30, 0x7b1a10, 0x7b9390 |
| EmitEvent | `gameplay/EmitEvent` | 0x5fcfc0 |
| ChatReceive, ChatLogAdd | `chat/ServerReceive`, `chat/ChatLogAdd` | 0x7bdb20, 0x915200 |
| AttrFind, AllocPendingHit | `combat/*` | 0x991820, 0x98c040 |
| SendServerInfo | `settings/SendServerInfo` | 0x7c2610 |
| NpcWorker, NpcSetState, NpcSetDecision, ServerWorldSetup, WriteOther | `emf/*` (sigdb/symbols/server.d/emf.json, EMF's patterns) | 0x1f7850, 0x1f6da0, 0x1f65b0, 0x233ee0, 0x64e7c0 |
| AttrAdd | `emf/AttrAdd`: the call target captured from EMF's call-site pattern | 0x190810 |
| ClientWorldSetup, QueueChatMessage, UiFrame, PregameState, CharacterSelected | `emf/*` (sigdb/symbols/client.d/emf.json, an overlay of server.d/emf.json) | client 0x3a5fd0, 0xd72cb0, 0xda2020, 0x872a10, 0xde9ee0 |
| PostSelectCharacter, PostSelectWorld, PostSessionArea, PostStart | none: EMF's patterns encode a struct offset that moved on client 26404966 | - |

- **Server:** 42 of 51 names resolve. The other 9 are client-only code.
- **Client** (enshrouded.exe 26404966, offline `sigdb_check.py` with the composed client.d): all 11 `emf/*` names
  resolve (server.d's 6 and client.d's 5; e.g. AttrAdd 0x3ef490, NpcWorker 0x45c810). The 4 `Post*` names are open
  RE.

## Step-aside test (lab `emf`)
The lab was set up as EMF's installer followed by Kiln's installer would leave it: EMF's `dinput8.dll` as
`kiln/chain/emf-dinput8.dll` with `[chain] chain\emf-dinput8.dll`, and EMF's `emf_core.dll`, `setup/`, `tools/`,
`vk/` in `emf/`.
- **proxy.log:** `chain: chain.ini [chain]: ...\kiln\chain\emf-dinput8.dll loaded`, `entry gate installed (1 chained DLL(s) handled)`.
- **emf_loader.log:** `held the server's start 115 ms until emf_core started`. EMF's core was already loaded at
  kiln-emf's `on_ready`.
- **kiln.log:** `kiln-emf steps aside: EMF's core is loaded (...\emf\emf_core.dll); the EMF mods are EMF's to load`.
- **emf_core.log:** `game sha256 c5c9fe50… (UNKNOWN build: signatures only)` … `signatures: 31 of 51 usable` …
  `a required signature is missing: EMF stays idle, no mods loaded`.
- **kiln.log, 4 s later:** `EMF's core went idle on this game build ...: no EMF mod runs. To run them with kiln-emf
  instead, switch EMF's loader off: put ';' in front of its line in kiln/chain.ini ...`.
- **With `;chain\emf-dinput8.dll`:** the proxy chains nothing, kiln-emf logs `...emf-dinput8.dll is EMF's loader,
  not loaded (switched off in kiln/chain.ini)` and loads the 14 DLL mods.
- **The server ran normally in both setups.** EMF names Kiln's proxy "ShroudForge" in its own log (`next to the game:
  dinput8.dll = ShroudForge`), but nothing breaks.

## Lab evidence (`tools/emf/lab-check.py emf`, svn 1285601, a copied world, no players)
- `kiln-emf: 14 of 23 EMF mod(s) loaded`. The other 9 are the 8 Lua script mods (status script, `[emf:lua] ready:
  8 Lua mod(s)`) and clock (side client).
- `[emf:big_stacks] raised the stack size of 2252 item(s) (x4.0, at most 9999)`. Kiln side: `PASS Kiln.Content:
  Material_T1_Wood_Logs max stack 1000 (original 250) = 250 x4`, `PASS Kiln.Content: 2252 items raised by the formula,
  1961 unchanged (do not stack), 0 differ`.
- server-admin results files: `ping` `{"api":21}`, `items` `{"count":4213}`, `settings.set` `{"requested":1.5,"value":1.5}`, the
  reset back to 2, `world_setting_set refused: experienceCombatFactor: allowed 0.25 to 2`, `save` `{"saved":true,"worldSlot":1}`.
- `[emf:loot_scale] hook loot_scale.factor at exe+0x941430`.
- `[emf:emf_probe] emf-probe done: 72 PASS, 0 FAIL`; `[mod:emf-check] emf-check done: 13 PASS, 0 FAIL`.
- The commands from `emf/commands.txt` all answered: herald `players` / `herald.say`, `sleep.status`, `tp.list` /
  `tp.pos`, `lua.status`, `qs.list`, `raids.status` / `raids.world on`, and the Lua mods' commands.
- No faulted callbacks. 0 FAIL across five lab boots.

## In a client (enshrouded.exe 26404966, GE-Proton11-11, offline)
Deployed with `tools/client/client.sh deploy --real --policy any` (kiln-emf through `bin/plugins` /
`kiln/.kiln-plugins`); `<client>/emf/mods/clock/` (clock.dll + mod.json, unmodified) was the only EMF mod.
- `kiln-emf 0.1.0 (EmfApi v21, 592 bytes) on the client; services: world 1, ..., client 1, ui 1, profile 1`.
- `[emf:clock] ready: the time of day in the bottom right corner (24 h)`; `kiln-emf: 1 of 1 EMF mod(s) loaded`
  (side `client` loads on the client).
- In the hosted world: `[service:kiln-ui.dll] ui: first overlay frame drawn (1920x1280)`. A screenshot showed "03:13"
  in the bottom-right corner, and "03:16" a few seconds later. Kiln's client probe logged `time 3.18 h` at 11:30:40
  and `time 3.29 h` at 11:30:50 (03:11 → 03:17). So `on_tick` on the client world, `world_kind`, `singleton(client
  world, g38_daytime::Daytime)` and `hud_set` through `kiln.ui` all work.
- Not covered: `notify`, prediction-world ticks seen by a mod,
  setting changes while running.

## Cost (lab, 3-minute runs, 14 DLL mods + 8 Lua mods, no players)
`kiln/logs/tick-stats.jsonl`, compared with the same lab without kiln-emf.dll:

| | step p50 / p99 | Post p50 / p99 | steps/s |
|---|---|---|---|
| without kiln-emf | 1.16-2.21 / 9.1-16.2 ms | 0.02 / 0.7-1.9 ms | 22.6-23.6 |
| with kiln-emf | 1.26-1.29 / 8.0-10.1 ms | 0.57-0.59 / 9.8-13.6 ms | 22.8-22.9 |

The step rate is within the host's noise; other labs ran at the same time. The Post time is the mods' own work.
`state/emf.json` reports it per mod (`tickMsPerStep`, `tickMsMax`):

| Mod | ms/step | worst call |
|---|---|---|
| server-admin | 1.09 | 722 ms, once: its 1 Hz `state.json` publish (players scan + write-through file moves under Wine) |
| lua (8 scripts) | 0.80 | 44.7 ms |
| big_stacks | 0.11 | 7.9 ms (its 2 ms slices while raising) |
| bulk_craft, loot_magnet, villager_jobs, companion, raids | 0.03-0.06 | 3-13 ms |
| herald, sleep, quick_stack, teleports | ≤ 0.006 | ≤ 1.4 ms |

## Tools
- `tools/emf/lab-check.py <lab>`: installs the probe and the cross-check, starts the lab, drives server-admin and
  `commands.txt`, and prints the per-mod table.
- `tools/emf/admin-op.py <server> <op> [k=v]`: one server-admin file request.
- `mods/tests/emf-test/probe/`: the conformance probe, an EMF mod that uses only `emf_api.h` (CMake target
  `emf-probe`).
- `mods/tests/emf-test/check/`: the Kiln-side cross-check (managed).

## Open questions / limits
- **EntityDiedEvent** is sent by the game only for actors it simulates near a player. kiln.combat's own reader saw
  none in the lab either, so delivery needs a real client. HitEvent delivery is proven.
- **NOTIFY_READY** for players is a 1 s timer. EMF measured 0.3-3 s, so a real readiness signal (the player's
  loading state) is open RE.
- **Not yet available:**
  - `program_write_other` and `read_events` over several events-in: `kiln.world` v1 has no API for them.
  - `hook_program`, `spawn_ex` with components (kiln.spawn takes them now; the EMF side is not wired).
  - `for_each_entity`, programs and `on_event` on client worlds.
- **Client side** (HUD via `kiln.ui`, notes, client and prediction ticks) is built but not yet run in game.
- `NOTIFY_READY`, the HUD layout (positions are estimates of EMF's corners) and `notify` styling are approximations.


### Native movement services, part 2 (0.2.0-dev.32.23, mod API 0.2.47)

`api_paths.cpp` now forwards extended movement/profile requests to kiln.queries, preserving used values and copied
per-point doors. Upstream also creates in `PathService::step`, not in `request`. Unlike upstream, native admission checks realm-0 bounds and imposes no request-count or per-step create limit.
`api_villagers.cpp` supplies the ported MIT EMF 0.6.22 villager rules with canonical typed views from kiln.creatures;
no game component layout is compiled into that adapter. Native replace/drop commands withdraw pending destinations
on cancel/replacement/world stop/shutdown. HOLD keeps one arrival callback and then ends quietly; paused sleep,
water, social/talk and distance clocks are upstream rules. `api_orders.cpp` supplies synchronous native calm for
peaceful player/all-target moves under active broker control. The `emf-dmg` integration now carries enemy_order damage
through the shared EMF before-hit rule path, including cleanup on every order end. Evidence is the production host fixtures (`path_walk_test`, `villagers_test`,
`orders_test`) plus native profile/motion/lifecycle suites, not a Windows game or upstream Lua DLL run.

## Native environment observations (0.2.0-dev.32.23, mod API 0.2.47)

The four program names and before/after net-decrease semantics are traced to MIT upstream `src/core/core.cpp`
(environment hook registration) and `env_damage.cpp`. Kiln does not copy their raw slice offsets: `kiln.world` supplies
qualified `KilnGameSlice` ids, context and step. Combat's existing sigdb-qualified Health reader runs inside those
workers; EnvironmentSensor.fogType and FogType.Death are resolved by reflection, not compiled enum numbers.
The native coordinator is `native/services/combat/environment_damage.cpp`, with owner-draining multicast callbacks.
The EMF adapter (`api_environment_hits.cpp`) queues immutable records, rejects stale sessions and delivers the same
guarded observer callbacks after the server step. It never restores health and never replaces the managed listener.

Host tests execute production coordinator/adapter code over fake leaves, plus combat's extracted production worker
reader. They are not game evidence. Existing world-wrap policy/budget failures omit their kinds; a managed-held fall
released later outside the program is not included. Those limits are retained in the parity row.
