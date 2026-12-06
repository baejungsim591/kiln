# Native ABI rows (mod API 0.2.48): part 2 of 4

One line per row: header, `Table.row`, @offset, mod API, comment (native.md says more).

## services/kiln_eml_archive.h — service `kiln.eml.archive`
### KilnEmlArchiveApiV1 — 152 bytes
- kiln_eml_archive.h `KilnEmlArchiveApiV1.acquire` @8 `0.2.12` — Four-slot OFFSETS remain 8/16/24/32 (40-byte extent), NOT old call ABI.
- kiln_eml_archive.h `KilnEmlArchiveApiV1.identity` @16 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.resource_json` @24 `0.2.12` — kiln.boot query grammar (boot_service.cpp:210-251): resource:\<lowercase canonical GUID>/\<8 hex qualified...
- kiln_eml_archive.h `KilnEmlArchiveApiV1.release` @32 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.registry_metadata` @40 `0.2.12` — since sfi -- immutable read subset. limit=0: header only (types=[]). first/limit are ordered registry...
- kiln_eml_archive.h `KilnEmlArchiveApiV1.find_resource` @48 `0.2.12` — since sfi -- find/read include finalized staged entries in this generation; list is reference-catalog...
- kiln_eml_archive.h `KilnEmlArchiveApiV1.list_resources` @56 `0.2.12` — capacity/required in ELEMENTS; fixed sizeof(KilnAssetKey) stride.
- kiln_eml_archive.h `KilnEmlArchiveApiV1.read_resource` @64 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.content_read_range` @72 `0.2.12` — Game-reference contents only, never new staged content or arbitrary files.
- kiln_eml_archive.h `KilnEmlArchiveApiV1.list_contents` @80 `0.2.12` — Entire reference-catalog suffix from first, capacity/required in ELEMENTS, fixed sizeof(KilnContentHash)...
- kiln_eml_archive.h `KilnEmlArchiveApiV1.value_decode` @88 `0.2.12` — since sfi -- stateless neutral-tree codecs; registry is an issued view.
- kiln_eml_archive.h `KilnEmlArchiveApiV1.value_encode` @96 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.loaded_field` @104 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.attribute_catalog` @112 `0.2.12` — since sfi -- immutable metadata/calculation over caller-owned scalar bits. selector_json has its OWN...
- kiln_eml_archive.h `KilnEmlArchiveApiV1.attribute_resolve` @120 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.attribute_evaluate` @128 `0.2.12`
- kiln_eml_archive.h `KilnEmlArchiveApiV1.error_copy` @136 `0.2.12` — since sfi -- pure immutable error transport, never IO/codec replay.
- kiln_eml_archive.h `KilnEmlArchiveApiV1.error_release` @144 `0.2.12`

## services/kiln_eml_startup.h
### KilnEmlStartupApiV1 — 56 bytes
- kiln_eml_startup.h `KilnEmlStartupApiV1.attach` @8 `0.2.12`
- kiln_eml_startup.h `KilnEmlStartupApiV1.witness_wait` @16 `0.2.12`
- kiln_eml_startup.h `KilnEmlStartupApiV1.witness_recheck` @24 `0.2.12`
- kiln_eml_startup.h `KilnEmlStartupApiV1.native_terminal` @32 `0.2.12`
- kiln_eml_startup.h `KilnEmlStartupApiV1.outcome` @40 `0.2.12`
- kiln_eml_startup.h `KilnEmlStartupApiV1.published_identity` @48 `0.2.12`

## services/kiln_eml_values.h — service `kiln.eml.values`
### KilnEmlValuesApiV1 — 144 bytes
- kiln_eml_values.h `KilnEmlValuesApiV1.arena_create` @8 `0.2.12` — Returns a creator-host CONTROL lease, not the public identity.arena ID.
- kiln_eml_values.h `KilnEmlValuesApiV1.arena_close` @16 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.arena_collect` @24 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_open` @32 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_info` @40 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_read` @48 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_child` @56 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_set` @64 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_clone` @72 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_export` @80 `0.2.12` — selected_type empty: convert this already-validated graph's exact type.
- kiln_eml_values.h `KilnEmlValuesApiV1.value_close` @88 `0.2.12` — Closes ANY lease kind: value, iterator, immutable result/payload/error.
- kiln_eml_values.h `KilnEmlValuesApiV1.value_result_copy` @96 `0.2.12` — Immutable retained result only: no second lookup/stringify/pop/next.
- kiln_eml_values.h `KilnEmlValuesApiV1.value_array_push` @104 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_array_insert` @112 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_array_pop` @120 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_array_remove` @128 `0.2.12`
- kiln_eml_values.h `KilnEmlValuesApiV1.value_array_clear` @136 `0.2.12`

## services/kiln_engine.h — service `kiln.engine`
### KilnEngineApi — 24 bytes
- kiln_engine.h `KilnEngineApi.identity` @8 `0.2.10` — The image and the selected profile.
- kiln_engine.h `KilnEngineApi.gate_stats` @16 `0.2.10` — A copy of the counters.

## services/kiln_example.h — service `kiln.example`
### KilnExampleApi — 16 bytes
- kiln_example.h `KilnExampleApi.steps` @8

## services/kiln_gamedata.h — service `kiln.gamedata`
### KilnGamedataApi — 160 bytes
- kiln_gamedata.h `KilnGamedataApi.status` @8 — JSON {ready, sections: {name: {available, count, changed}}, configs, externals, definitions, detail}.
- kiln_gamedata.h `KilnGamedataApi.count` @16
- kiln_gamedata.h `KilnGamedataApi.entry_at` @24
- kiln_gamedata.h `KilnGamedataApi.find` @32 — key: name (exact, then ignoring case), "0x" id, GUID ("\<guid>#k" sub-sequences), "template:\<name>"...
- kiln_gamedata.h `KilnGamedataApi.get` @40 — A leaf's current value and the game's original.
- kiln_gamedata.h `KilnGamedataApi.get_json` @48 — Any node as JSON: {"path", "type", "value", "original" (leaves), "writable", "address", "config"}.
- kiln_gamedata.h `KilnGamedataApi.set` @56
- kiln_gamedata.h `KilnGamedataApi.set_json` @64 — value_json: any JSON value for the path (fans out over [*] and objects). report: {"applied", "errors"}.
- kiln_gamedata.h `KilnGamedataApi.reset` @72 — Takes owner's layers of that path (and below) off.
- kiln_gamedata.h `KilnGamedataApi.fields` @80 — Every leaf below 'prefix' (empty: the whole entry) as a JSON array [{"path", "type", "value"...
- kiln_gamedata.h `KilnGamedataApi.dump` @88 — Writes entries as JSON (key empty: the whole section, one entry per line) to path (empty...
- kiln_gamedata.h `KilnGamedataApi.configs` @96 — The config vocabulary: [{"id": "0xaf236ece", "names": ["ManaCost"], "programs": n, "type": "..."}].
- kiln_gamedata.h `KilnGamedataApi.register_section` @104
- kiln_gamedata.h `KilnGamedataApi.unregister_section` @112
- kiln_gamedata.h `KilnGamedataApi.define` @120 — Clones (data-pack "add" lists): a JSON object {"guid", "name", "base", "fields": {...}}; report as...
- kiln_gamedata.h `KilnGamedataApi.definitions` @128
- kiln_gamedata.h `KilnGamedataApi.buff_budget` @136 `0.2.4` — buff clones that answer: appended since 0.2.0-dev.29 (version stays 1).
- kiln_gamedata.h `KilnGamedataApi.define_buff_result` @144 `0.2.4` — Defines a buff clone (clone_json as define(): {"guid", "name", "base", "fields", "displayName"...
- kiln_gamedata.h `KilnGamedataApi.buff_registration` @152 `0.2.4` — The answer for registration_id now (what became of the definition since: registered, superseded by a later...

## services/kiln_gameplay.h — service `kiln.gameplay`
### KilnGameplayApi — 152 bytes
- kiln_gameplay.h `KilnGameplayApi.subscribe` @8 — kinds_mask: bit (1 \<\< KILN_GAMEPLAY_*).
- kiln_gameplay.h `KilnGameplayApi.unsubscribe` @16
- kiln_gameplay.h `KilnGameplayApi.zone_add` @24 — Zones. *out_id never 0.
- kiln_gameplay.h `KilnGameplayApi.zone_update` @32
- kiln_gameplay.h `KilnGameplayApi.zone_remove` @40
- kiln_gameplay.h `KilnGameplayApi.zone_denies` @48 — Would 'action' (one KILN_GAMEPLAY_DENY_* bit) by 'player' at 'position' be denied? *out_zone = the zone.
- kiln_gameplay.h `KilnGameplayApi.inject` @56 — Queues one request event; Kiln's program sends it in the next step, so it is seen (and may be canceled) in...
- kiln_gameplay.h `KilnGameplayApi.watch` @64 — Adds / removes an entity to the teleport watch list (players are always watched).
- kiln_gameplay.h `KilnGameplayApi.status` @72
- kiln_gameplay.h `KilnGameplayApi.recipe` @80 — Recipes.
- kiln_gameplay.h `KilnGameplayApi.workshop_recipes` @88 — The recipe ids a workshop offers; *out_count = how many (BUFFER_TOO_SMALL when more than capacity).
- kiln_gameplay.h `KilnGameplayApi.entity_filter` @96 — Which KILN_GAMEPLAY_ENTITY_* categories ENTITY_JOINED / ENTITY_LEFT report (0 = none: the hooks only test...
- kiln_gameplay.h `KilnGameplayApi.spawn_replace` @104 — Natural-spawn template replacement, decided inside random_spawner's QueueSpawn call (worker thread, from...
- kiln_gameplay.h `KilnGameplayApi.spawn_replace_clear` @112 — Removes every replacement rule of 'owner' (a mod unloading).
- kiln_gameplay.h `KilnGameplayApi.component_change` @120 `0.2.0` — Queues one change of an interaction-offer component on 'entity' (never a player).
- kiln_gameplay.h `KilnGameplayApi.request_build` @128 `0.2.4` — First-use build interest, AnyThread.
- kiln_gameplay.h `KilnGameplayApi.request_hooks` @136 `0.2.4` — AnyThread.
- kiln_gameplay.h `KilnGameplayApi.zone_denies_sphere` @144 `0.2.44` — --- added later in v1 (since 0.2.0-dev.32.16): check header.size --- Would 'action' (one...

## services/kiln_gameplay_hammer.h — service `kiln.gameplay.hammer`
### KilnGameplayHammerApi — 40 bytes
- kiln_gameplay_hammer.h `KilnGameplayHammerApi.set` @8 `0.2.44` — Sets 'player''s material (a voxel material id, 1..255) for the hammer's placements in the live server world.
- kiln_gameplay_hammer.h `KilnGameplayHammerApi.clear` @16 `0.2.44` — Takes away 'player''s material if 'owner' set it (player 0: every one 'owner' set).
- kiln_gameplay_hammer.h `KilnGameplayHammerApi.get` @24 `0.2.44` — 'player''s material and the owner that set it (either out may be NULL).
- kiln_gameplay_hammer.h `KilnGameplayHammerApi.status` @32 `0.2.44` — A copy of the counters.

## services/kiln_gameplay_protect.h — service `kiln.gameplay.protect`
### KilnGameplayProtectApi — 104 bytes
- kiln_gameplay_protect.h `KilnGameplayProtectApi.zone_kinds` @8 `0.2.30` — Limits zone 'zone_id''s INTERACT, LOOT and TRANSFER denies to hosts of 'kinds' (KILN_GAMEPLAY_KIND_*; ALL...
- kiln_gameplay_protect.h `KilnGameplayProtectApi.object_add` @16 `0.2.30` — Protects one object, owned by 'owner'. *out_id never 0.
- kiln_gameplay_protect.h `KilnGameplayProtectApi.object_update` @24 `0.2.30` — Replaces a protection (same entity rules).
- kiln_gameplay_protect.h `KilnGameplayProtectApi.object_remove` @32 `0.2.30`
- kiln_gameplay_protect.h `KilnGameplayProtectApi.object_denies` @40 `0.2.30` — Would 'action' (one KILN_GAMEPLAY_DENY_* bit) by 'player' on 'entity' be refused by an object?
- kiln_gameplay_protect.h `KilnGameplayProtectApi.object_active` @48 `0.2.30` — 1: the protection is active; 0: inactive (its entity is gone) or no such id.
- kiln_gameplay_protect.h `KilnGameplayProtectApi.kind_of` @56 `0.2.30` — KILN_GAMEPLAY_KIND_* of an entity (NONE for a player or an entity with no offer that fits no kind).
- kiln_gameplay_protect.h `KilnGameplayProtectApi.status` @64 `0.2.30` — Any thread.
- kiln_gameplay_protect.h `KilnGameplayProtectApi.host_denies` @72 `0.2.45` — --- since 0.2.0-dev.32.17: check header.size --- Would 'action' (one KILN_GAMEPLAY_DENY_* bit) by 'player'...
- kiln_gameplay_protect.h `KilnGameplayProtectApi.denies_any` @80 `0.2.45` — The bits of 'actions' (KILN_GAMEPLAY_DENY_*) that some zone or some protected object denies now (to...
- kiln_gameplay_protect.h `KilnGameplayProtectApi.held_input` @88 `0.2.46` — --- since 0.2.0-dev.32.18: check header.size --- The client actions judged from a held copy, 0..n-1...
- kiln_gameplay_protect.h `KilnGameplayProtectApi.held_decide` @96 `0.2.46` — Judges one held action of held_input 'index': 'payload' = the action's struct as the client sent it...

## services/kiln_gate.h — service `kiln.gate`
### KilnGateApi — 200 bytes
- kiln_gate.h `KilnGateApi.status` @8 `0.2.33` — where one world's Gate stands (set out->size and out->world_kind).
- kiln_gate.h `KilnGateApi.resolve` @16 `0.2.33` — a text ref -> its field (out, size set by the caller) and, when the ref names a key, the key (key_out may...
- kiln_gate.h `KilnGateApi.read` @24 `0.2.33` — a scalar field's value as mods see it (resolved: the Gate's writes and holds included)
- kiln_gate.h `KilnGateApi.read_json` @32 `0.2.33` — any field by text ref, as JSON (lists, ids, enums by name)
- kiln_gate.h `KilnGateApi.write` @40 `0.2.33` — queue one write; *ticket (never 0) names it in result() and notices
- kiln_gate.h `KilnGateApi.hold` @48 `0.2.33` — hold a field; *out: the hold's handle (release); *ticket (may be NULL): its first application's result.
- kiln_gate.h `KilnGateApi.release` @56 `0.2.33` — end a hold (removal: KILN_GATE_REMOVAL_DEFAULT = the hold's own; REVERT; KEEP).
- kiln_gate.h `KilnGateApi.set_removal` @64 `0.2.33` — change the removal choice for a field the owner wrote or holds
- kiln_gate.h `KilnGateApi.result` @72 `0.2.33` — a ticket's result (out->size set).
- kiln_gate.h `KilnGateApi.txn_begin` @80 `0.2.33` — several writes in one turn, all or nothing: writes with KilnGateWrite.txn = *txn wait until txn_commit...
- kiln_gate.h `KilnGateApi.txn_commit` @88 `0.2.33`
- kiln_gate.h `KilnGateApi.txn_abort` @96 `0.2.33`
- kiln_gate.h `KilnGateApi.frame_open` @104 `0.2.33` — per-frame reads, no copies ---- frame_open: a lease on one world's live state (out->size set), on that...
- kiln_gate.h `KilnGateApi.frame_component` @112 `0.2.33`
- kiln_gate.h `KilnGateApi.frame_close` @120 `0.2.33`
- kiln_gate.h `KilnGateApi.raw_read` @128 `0.2.33` — n bytes of game memory by text ref (raw[...] form, or "sym:..."/"addr:..." alone) or, with ref empty, by...
- kiln_gate.h `KilnGateApi.event_write` @136 `0.2.33` — per-cast writes from inside an event's dispatch ---- event_context: what the event handler received (the...
- kiln_gate.h `KilnGateApi.journal_json` @144 `0.2.33` — journal_json: one field's journal (base, last, writers, holds, the game's coalesced changes); for a...
- kiln_gate.h `KilnGateApi.report_json` @152 `0.2.33`
- kiln_gate.h `KilnGateApi.subscribe` @160 `0.2.33` — results as notices (mask: bit (1u \<\< outcome); KILN_GATE_NOTICE_ALL_OWNERS), on the world's thread in Pre....
- kiln_gate.h `KilnGateApi.unsubscribe` @168 `0.2.33`
- kiln_gate.h `KilnGateApi.request` @176 `0.2.33` — a client's write request for a server-owned field (write() on a client does this itself): sent to the...
- kiln_gate.h `KilnGateApi.declare_generation` @184 `0.2.33` — declare_generation: plugins and native mods say which generation they are (KILN_GATE_GEN_*); others are...
- kiln_gate.h `KilnGateApi.bind_foreign` @192 `0.2.33`

## services/kiln_gate_actions.h — service `kiln.gate.actions`
### KilnGateActionsApi — 40 bytes
- kiln_gate_actions.h `KilnGateActionsApi.catalog_json` @8 `0.2.33` — every action of every registered binder, as JSON: [{"action": "creatureState.damage", "ref"...
- kiln_gate_actions.h `KilnGateActionsApi.find` @16 `0.2.33` — one action by name ("creatureState.damage") or, with name empty, by its field handle (out->size set).
- kiln_gate_actions.h `KilnGateActionsApi.receipt_json` @24 `0.2.33` — one call's receipt as JSON (what the game did), kept as long as the ticket's result (10 minutes, or until...
- kiln_gate_actions.h `KilnGateActionsApi.records_json` @32 `0.2.33` — the action records: {"actions": [{"action", "who", "calls", "noted", "refused", "pending", "lastStep"...

## services/kiln_gemcraft.h — service `kiln.gemcraft`
### KilnGemcraftApi — 120 bytes
- kiln_gemcraft.h `KilnGemcraftApi.status` @8 `0.2.5`
- kiln_gemcraft.h `KilnGemcraftApi.submit` @16 `0.2.5` — Queues a code action.
- kiln_gemcraft.h `KilnGemcraftApi.cancel` @24 `0.2.5` — Drops a code action's callback (the action may still run).
- kiln_gemcraft.h `KilnGemcraftApi.hold` @32 `0.2.5` — Holds players' new forge actions for the next 'steps' steps (1..250; 0 stops at once: what is held runs).
- kiln_gemcraft.h `KilnGemcraftApi.held` @40 `0.2.5` — The actions held since the last call (each once). *out_count = how many were written...
- kiln_gemcraft.h `KilnGemcraftApi.decide` @48 `0.2.5` — The answer for a held action (player, version): cancel 1 = refuse it, 0 = let it run.
- kiln_gemcraft.h `KilnGemcraftApi.watch` @56 `0.2.5` — 1: players' actions that ran are reported by crafted() (code actions always are).
- kiln_gemcraft.h `KilnGemcraftApi.crafted` @64 `0.2.5` — The actions that ran since the last call, players' (while watched) and code's (DONE only), and every...
- kiln_gemcraft.h `KilnGemcraftApi.extras` @72 `0.2.7` — appended in 0.2.0-dev.29.15 (header.size covers them) ---- Which appended parts run here...
- kiln_gemcraft.h `KilnGemcraftApi.offer` @80 `0.2.7` — Offers gems to players (any number of players and holders in one call): each gets a new token and its expiry.
- kiln_gemcraft.h `KilnGemcraftApi.withdraw` @88 `0.2.7` — Withdraws the owner's offers (owner 0: every owner's) to 'player' (0: every player) in 'holder' (0: every...
- kiln_gemcraft.h `KilnGemcraftApi.sources` @96 `0.2.7` — The live offers to 'player' (every owner's), in offer order.
- kiln_gemcraft.h `KilnGemcraftApi.payers` @104 `0.2.7` — Who would pay for 'player' with pay_from / pay_holder now, in order (what a request resolves in the step...
- kiln_gemcraft.h `KilnGemcraftApi.forge_material` @112 `0.2.7` — The forge's own upgrade material (ShroudForge.upgradeMaterial), what payers other than the player pay in.

## services/kiln_hooks.h — service `kiln.hooks`
### KilnHooksApi — 352 bytes
- kiln_hooks.h `KilnHooksApi.image_base` @8
- kiln_hooks.h `KilnHooksApi.image_size` @16
- kiln_hooks.h `KilnHooksApi.symbol` @24
- kiln_hooks.h `KilnHooksApi.constant` @32
- kiln_hooks.h `KilnHooksApi.scan` @40 — Scans the image's .text with sigdb pattern syntax (holes act as wildcards).
- kiln_hooks.h `KilnHooksApi.scan_hole` @48 — Reads a named hole from a pattern matched at 'match' (rel32 holes give the absolute target).
- kiln_hooks.h `KilnHooksApi.load_symbols` @56 — mod-shipped symbol fragments ---- Loads a JSON sigdb file (same format as sigdb/server.json) as fragment...
- kiln_hooks.h `KilnHooksApi.unload_symbols` @64
- kiln_hooks.h `KilnHooksApi.read` @72 — memory (SEH-guarded; through kiln.gate's raw tier since 0.2.0-dev.32, see the top of this file) ---- read...
- kiln_hooks.h `KilnHooksApi.write` @80
- kiln_hooks.h `KilnHooksApi.patch` @88 — Overwrites n bytes at addr, remembering the originals; restored on unpatch, revoke or revoke_owner.
- kiln_hooks.h `KilnHooksApi.unpatch` @96
- kiln_hooks.h `KilnHooksApi.detour` @104 — detour: install (or join) an inline detour on 'target'; higher priority runs first. mid: a mid-function...
- kiln_hooks.h `KilnHooksApi.mid` @112
- kiln_hooks.h `KilnHooksApi.call_original` @120
- kiln_hooks.h `KilnHooksApi.revoke` @128
- kiln_hooks.h `KilnHooksApi.revoke_owner` @136
- kiln_hooks.h `KilnHooksApi.stats` @144
- kiln_hooks.h `KilnHooksApi.raw_detour` @152 `0.2.0` — ======== v2 (KILN_HOOKS_VERSION 2): check header.size covers these before calling ======== The registry...
- kiln_hooks.h `KilnHooksApi.caller` @160 `0.2.0`
- kiln_hooks.h `KilnHooksApi.detour2` @168 `0.2.0`
- kiln_hooks.h `KilnHooksApi.call_original2` @176 `0.2.0`
- kiln_hooks.h `KilnHooksApi.mid2` @184 `0.2.0`
- kiln_hooks.h `KilnHooksApi.map_json` @192 `0.2.0`
- kiln_hooks.h `KilnHooksApi.detour_typed` @200 `0.2.3` — ======== typed links (since 0.2.0-dev.28): check header.size covers these before calling ========...
- kiln_hooks.h `KilnHooksApi.call_original_frame` @208 `0.2.3`
- kiln_hooks.h `KilnHooksApi.call_with_frame` @216 `0.2.3`
- kiln_hooks.h `KilnHooksApi.fingerprint` @224 `0.2.3`
- kiln_hooks.h `KilnHooksApi.typed_refusal` @232 `0.2.3`
- kiln_hooks.h `KilnHooksApi.subscribe_owner_retiring` @240 `0.2.3` — ======== owner cleanup (since 0.2.0-dev.28): check header.size covers these before calling ======== A...
- kiln_hooks.h `KilnHooksApi.unsubscribe_owner_retiring` @248 `0.2.3`
- kiln_hooks.h `KilnHooksApi.mid2_checked` @256 `0.2.4` — ======== checked mid installation (since 0.2.0-dev.29, package 07): check header.size covers it ========...
- kiln_hooks.h `KilnHooksApi.validate_typed` @264 `0.2.4` — ======== typed safety extension (since 0.2.0-dev.29): check header.size covers each member before reading...
- kiln_hooks.h `KilnHooksApi.sig_status` @272 `0.2.4`
- kiln_hooks.h `KilnHooksApi.typed_install_ready` @280 `0.2.4`
- kiln_hooks.h `KilnHooksApi.detour_typed_checked` @288 `0.2.4` — ======== checked typed installation (since 0.2.0-dev.29): check header.size covers it before calling...
- kiln_hooks.h `KilnHooksApi.read_original` @296 `0.2.11` — ======== original code (since 0.2.0-dev.29.19): check header.size covers each member before reading it...
- kiln_hooks.h `KilnHooksApi.code_state` @304 `0.2.11`
- kiln_hooks.h `KilnHooksApi.open_module` @312 `0.2.11` — ======== hooks inside other modules (since 0.2.0-dev.29.19): check header.size covers each member ========...
- kiln_hooks.h `KilnHooksApi.module_scan` @320 `0.2.11`
- kiln_hooks.h `KilnHooksApi.write_owned` @328 `0.2.33` — ======== the Native tier through the Gate (since 0.2.0-dev.32): check header.size covers each member...
- kiln_hooks.h `KilnHooksApi.read_owned` @336 `0.2.33`
- kiln_hooks.h `KilnHooksApi.note_owned` @344 `0.2.33` — note_owned (since 0.2.0-dev.32 round 3, lane G5b): n bytes the caller ALREADY wrote at addr for 'owner'...

## services/kiln_item_costs.h — service `kiln.item_costs`
### KilnItemCostsApi — 40 bytes
- kiln_item_costs.h `KilnItemCostsApi.submit` @8 `0.2.33` — Queues one cost; *ticket = its ticket (never 0).
- kiln_item_costs.h `KilnItemCostsApi.peek` @16 `0.2.33` — The receipt now (QUEUED until it ran).
- kiln_item_costs.h `KilnItemCostsApi.acknowledge` @24 `0.2.33` — The owner has the receipt: it is let go (its request id stays closed).
- kiln_item_costs.h `KilnItemCostsApi.status` @32 `0.2.33` — What can be submitted now, and the counters.

## services/kiln_items.h — service `kiln.items`
### KilnItemsApi — 408 bytes
- kiln_items.h `KilnItemsApi.give` @8 — Queues a give / take. *out_ticket (optional) = the request's ticket (never 0).
- kiln_items.h `KilnItemsApi.take` @16
- kiln_items.h `KilnItemsApi.cancel` @24 — Drops a request's callback (the transaction may still run if it already started).
- kiln_items.h `KilnItemsApi.cancel_owner` @32 — Drops the callbacks of every request of 'owner' and ends its fuel_keep entries and its transfer rules...
- kiln_items.h `KilnItemsApi.read` @40 — The inventory of 'entity': *info (optional) and up to 'capacity' slots (every slot of every linked 8-slot...
- kiln_items.h `KilnItemsApi.find_inventories` @48 — Entities with an initialized InventorySetup matching 'flags' (KILN_ITEMS_FIND_*; 0 = all), in no...
- kiln_items.h `KilnItemsApi.item_count` @56 — Catalog (the server world's item registry; empty until it has loaded, a few steps after the world starts).
- kiln_items.h `KilnItemsApi.item_at` @64 — index \< item_count(), sorted by name
- kiln_items.h `KilnItemsApi.item_info` @72
- kiln_items.h `KilnItemsApi.find_item` @80 — debug name: exact, else case-insensitive
- kiln_items.h `KilnItemsApi.item_id_of_guid` @88 — FNV-1a-32, as the game
- kiln_items.h `KilnItemsApi.status` @96
- kiln_items.h `KilnItemsApi.fuel` @104 `0.2.0` — Queues a Fuel write; it runs in the next sim step inside the program, 'done' (optional) in the Pre after.
- kiln_items.h `KilnItemsApi.fuel_read` @112 `0.2.0` — An entity's water: *current and *max in units (optional).
- kiln_items.h `KilnItemsApi.fuel_keep` @120 `0.2.0` — A refill policy: every sim step, inside the program after the game's fill and pour, the containers of...
- kiln_items.h `KilnItemsApi.fuel_keep_end` @128 `0.2.0` — KILN_ERR_NOT_FOUND: no such keep
- kiln_items.h `KilnItemsApi.move` @136 `0.2.0` — Queues a move (see "moves"). *out_ticket (optional) = its ticket.
- kiln_items.h `KilnItemsApi.container_name` @144 `0.2.0` — The custom name a player gave an object with the Rename button (a chest, a station...), as UTF-8...
- kiln_items.h `KilnItemsApi.transfer_rule` @152 `0.2.0` — Transfer rules, handlers and reports (see "transfer events and rules").
- kiln_items.h `KilnItemsApi.transfer_listen` @160 `0.2.0`
- kiln_items.h `KilnItemsApi.transfer_report` @168 `0.2.0`
- kiln_items.h `KilnItemsApi.transfer_end` @176 `0.2.0` — Ends a rule, handler or report listener; the hooks stay installed (they are never removed, so another...
- kiln_items.h `KilnItemsApi.status2` @184 `0.2.0`
- kiln_items.h `KilnItemsApi.peek_result` @192 `0.2.0` — Appended v3: copies a committed give/take result before its callback is delivered, or while its callback...
- kiln_items.h `KilnItemsApi.read_instances` @200 `0.2.1` — Reads 'count' item entities: items[i].entity in, every other field out (zeroed first).
- kiln_items.h `KilnItemsApi.read_holder` @208 `0.2.1` — Every item entity in 'holder''s inventories (Virtual links expanded), as read_instances reads it, in...
- kiln_items.h `KilnItemsApi.instances_status` @216 `0.2.1` — The stamps' state.
- kiln_items.h `KilnItemsApi.equip` @224 `0.2.2` — Queues an equip or unequip (see "equipment"). *out_ticket (optional) = its ticket.
- kiln_items.h `KilnItemsApi.equip_status` @232 `0.2.2` — any thread
- kiln_items.h `KilnItemsApi.set_capture` @240 `0.2.4` — Captures a snapshot of 'player''s inventory for 'owner' (see "equipment sets"); out->size in.
- kiln_items.h `KilnItemsApi.set_release_snapshot` @248 `0.2.4` — Releases a snapshot 'owner' captured.
- kiln_items.h `KilnItemsApi.set_status` @256 `0.2.4` — The state of equipment sets.
- kiln_items.h `KilnItemsApi.set_plan` @264 `0.2.4` — Plans 'count' entries (KilnSetOpV1, kiln_decisions.h; omitted slots stay as they are) against the snapshot...
- kiln_items.h `KilnItemsApi.equip_set` @272 `0.2.4` — Queues a set (see "Applying"). *ticket (optional) = its ticket, from the service's one ticket counter.
- kiln_items.h `KilnItemsApi.set_cancel` @280 `0.2.4` — Ends a queued set (not started) Dropped at the next Pre; its callback is kept and runs once.
- kiln_items.h `KilnItemsApi.socket_roll` @288 `0.2.5` — Sets 'owner''s socket rolls (see "gem sockets"); NULL or every chance 0 ends them.
- kiln_items.h `KilnItemsApi.gear_write` @296 `0.2.12` — Queues a gear write (see "gear"). *out_ticket (optional) = its ticket.
- kiln_items.h `KilnItemsApi.gear_read` @304 `0.2.12` — An item entity's gear now, through GetComponent (no write): *out zeroed, then filled. stamp 0 = any...
- kiln_items.h `KilnItemsApi.gear_status` @312 `0.2.12` — any thread
- kiln_items.h `KilnItemsApi.rarity_rolls` @320 `0.2.12` — Replaces 'owner''s rules (see "rarity rolls"): 'count' entries of 'roll_size' bytes...
- kiln_items.h `KilnItemsApi.roll_status` @328 `0.2.12` — any thread
- kiln_items.h `KilnItemsApi.gear_upgrade` @336 `0.2.12` — Queues an upgrade. *out_ticket (optional) = its ticket.
- kiln_items.h `KilnItemsApi.gear_scale` @344 `0.2.12` — Sets an item entity's power and/or armour scale (s->flags names which; 1 = the item's own value, which...
- kiln_items.h `KilnItemsApi.gear_scale_read` @352 `0.2.12` — An item entity's scales: *out zeroed, then filled (size, entity, stamp, flags = the scales other than 1...
- kiln_items.h `KilnItemsApi.scale_status` @360 `0.2.12` — any thread
- kiln_items.h `KilnItemsApi.container_rename` @368 `0.2.13` — Checks the request now and queues the rename for the next Pre, where it runs through the game's own rename.
- kiln_items.h `KilnItemsApi.rename_status` @376 `0.2.13` — any thread
- kiln_items.h `KilnItemsApi.give_equip` @384 `0.2.15` — Since 0.2.0-dev.30.6; appended at 384, table end 392.
- kiln_items.h `KilnItemsApi.gear_scale_by` @392 `0.2.33` — since 0.2.0-dev.32 (check header.size): gear_scale with the caller's owner (the Gate, lane G8): the scales...
- kiln_items.h `KilnItemsApi.read_marked` @400 `0.2.40` — since 0.2.0-dev.32.12 (check header.size: a table without it ends at 400): read() with the move mark of...

## services/kiln_items_client.h — service `kiln.items.client`
### KilnItemsClientApi — 72 bytes
- kiln_items_client.h `KilnItemsClientApi.status` @8 `0.2.41` — Any thread.
- kiln_items_client.h `KilnItemsClientApi.read` @16 `0.2.41` — The reads: the client world's thread.
- kiln_items_client.h `KilnItemsClientApi.find_inventories` @24 `0.2.41`
- kiln_items_client.h `KilnItemsClientApi.container_name` @32 `0.2.41` — KILN_OK: the name in buf (NUL-terminated, cut to capacity - 1), *out_len its full length.
- kiln_items_client.h `KilnItemsClientApi.position` @40 `0.2.41`
- kiln_items_client.h `KilnItemsClientApi.submit` @48 `0.2.41` — The moves: any thread; none waits for the game.
- kiln_items_client.h `KilnItemsClientApi.move_status` @56 `0.2.41` — A copy of one of the caller's moves; UNKNOWN for an id of another owner or one no longer kept.
- kiln_items_client.h `KilnItemsClientApi.cancel` @64 `0.2.41` — *cancelled 1 when the caller's move was still QUEUED (now CANCELLED); 0 otherwise (a SENT move cannot be...

## services/kiln_items_inventory_kinds.h — service `kiln.items.inventory_kinds`
### KilnItemsInventoryKindsApi — 16 bytes
- kiln_items_inventory_kinds.h `KilnItemsInventoryKindsApi.find` @8 `0.2.17`

## services/kiln_items_layout.h — service `kiln.items.layout`
### KilnItemsLayoutApiV1 — 32 bytes
- kiln_items_layout.h `KilnItemsLayoutApiV1.status` @8 `0.2.34` — Whether layouts can run now (available: equipment sets can, the game's selection removal and slot transfer...
- kiln_items_layout.h `KilnItemsLayoutApiV1.apply` @16 `0.2.34` — Checks the request now (tick thread, Pre or Post: KILN_ERR_WRONG_THREAD otherwise) against the player's...

## services/kiln_items_received.h — service `kiln.items.received`
### KilnItemsReceivedApi — 48 bytes
- kiln_items_received.h `KilnItemsReceivedApi.listen` @8 `0.2.39`
- kiln_items_received.h `KilnItemsReceivedApi.end` @16 `0.2.39`
- kiln_items_received.h `KilnItemsReceivedApi.status` @24 `0.2.39`
- kiln_items_received.h `KilnItemsReceivedApi.listen_v2` @32 `0.2.39` — v2 (0.2.0-dev.32.11; check header.size): listen with KilnItemsReceivedV2 rows. record_size must be...
- kiln_items_received.h `KilnItemsReceivedApi.listen_v3` @40 `0.2.40` — v3 (0.2.0-dev.32.12; check header.size): listen with KilnItemsReceivedV3 rows (the source's origin)....

## services/kiln_items_storage.h — service `kiln.items.storage`
### KilnItemsStorageApi — 128 bytes
- kiln_items_storage.h `KilnItemsStorageApi.register_storage` @8 `0.2.16` — Registers one storage for every player.
- kiln_items_storage.h `KilnItemsStorageApi.holder` @16 `0.2.16` — The player's holder of a registration.
- kiln_items_storage.h `KilnItemsStorageApi.state` @24 `0.2.16` — The player's state of a registration (any status).
- kiln_items_storage.h `KilnItemsStorageApi.set_ref` @32 `0.2.16` — Points the player's reference slot equip_slot (keen::EquipmentSlot 12, 14, 15 or 16) at the storage's cell...
- kiln_items_storage.h `KilnItemsStorageApi.status` @40 `0.2.16` — The service's state.
- kiln_items_storage.h `KilnItemsStorageApi.list` @48 `0.2.16` — Every key of the player: its registrations (any status) and its parked keys, sorted by key.
- kiln_items_storage.h `KilnItemsStorageApi.next_event` @56 `0.2.16` — The oldest event with seq > after_seq (the queue keeps the newest 256).
- kiln_items_storage.h `KilnItemsStorageApi.return_parked` @64 `0.2.16` — Rebuilds every parked record of 'key' (any reason) into 'target', in the next sim step: the player itself...
- kiln_items_storage.h `KilnItemsStorageApi.persist_bind` @72 `0.2.16` — Claims the persist rows for 'owner' and sets its stage function (fn = NULL keeps the claim without one...
- kiln_items_storage.h `KilnItemsStorageApi.take_frozen` @80 `0.2.16` — Copies batch 'tag': its header, captures, entries and records.
- kiln_items_storage.h `KilnItemsStorageApi.release_frozen` @88 `0.2.16` — Drops batch 'tag': Kiln.Saves has it, committed or staged on its own.
- kiln_items_storage.h `KilnItemsStorageApi.witness_of` @96 `0.2.16` — The current join of the game's player slot 'slot': W_g and the character the game read.
- kiln_items_storage.h `KilnItemsStorageApi.restore` @104 `0.2.16` — Restores the chosen document for join 'join' of slot 'slot' (once per join, at any time after the game...
- kiln_items_storage.h `KilnItemsStorageApi.park` @112 `0.2.16` — Parks the player's storage 'key' in the next sim step: its holder's contents are frozen into a PARKED...
- kiln_items_storage.h `KilnItemsStorageApi.unpark` @120 `0.2.16` — Puts the player's parked records of 'key' (any reason) back into its holder in the next sim step: each...

## services/kiln_jump.h — service `kiln.jump`
### KilnJumpApi — 32 bytes
- kiln_jump.h `KilnJumpApi.listen` @8 `0.2.35` — fn and out are required.
- kiln_jump.h `KilnJumpApi.unlisten` @16 `0.2.35` — NOT_FOUND for a removed/unknown handle
- kiln_jump.h `KilnJumpApi.status` @24 `0.2.35`

## services/kiln_labbot.h — service `kiln.labbot`
### KilnLabBotApi — 56 bytes
- kiln_labbot.h `KilnLabBotApi.status` @8 `0.2.33` — Any thread.
- kiln_labbot.h `KilnLabBotApi.join` @16 `0.2.33` — Starts a bot's join; *out_id names it.
- kiln_labbot.h `KilnLabBotApi.leave` @24 `0.2.33` — Ends the bot's game (KILN_LABBOT_LEAVE_*): a logout unless DROP.
- kiln_labbot.h `KilnLabBotApi.info` @32 `0.2.33` — Any thread.
- kiln_labbot.h `KilnLabBotApi.list` @40 `0.2.33` — Every remembered bot (live ones and the last LEFT/FAILED of each slot), newest first; *count = how many...
- kiln_labbot.h `KilnLabBotApi.input` @48 `0.2.33` — since dev.32 labbot-2: check header.size ---- Sets parts of the bot's client input (KILN_LABBOT_INPUT_*)...

## services/kiln_launch.h — service `kiln.launch`
### KilnLaunchApi — 24 bytes
- kiln_launch.h `KilnLaunchApi.status` @8 `0.2.12` — The frozen record.
- kiln_launch.h `KilnLaunchApi.notice_copy` @16 `0.2.12` — The notice for the player about this start's selection, for a loader that has to show it itself when...

## services/kiln_log.h — service `kiln.log`
### KilnLogApi — 16 bytes
- kiln_log.h `KilnLogApi.line_time` @8 `0.2.4` — In a KilnLogLineFn callback, on Kiln's log thread: when the game logged the line being delivered (see above).

## services/kiln_loot.h — service `kiln.loot`
### KilnLootApi — 32 bytes
- kiln_loot.h `KilnLootApi.listen` @8 `0.2.35` — fn and out required.
- kiln_loot.h `KilnLootApi.unlisten` @16 `0.2.35` — NOT_FOUND for a removed/unknown handle
- kiln_loot.h `KilnLootApi.status` @24 `0.2.35`

## services/kiln_map.h — service `kiln.map`
### KilnMapApi — 96 bytes
- kiln_map.h `KilnMapApi.view` @8 `0.2.33` — The view of the last completed UI frame (out->size set first).
- kiln_map.h `KilnMapApi.state` @16 `0.2.39` — v2 (0.2.0-dev.32.11): check header.size >= offsetof(KilnMapApi, request) + sizeof(void*) ---- The screen...
- kiln_map.h `KilnMapApi.request` @24 `0.2.39` — Asks for 'req' (above).
- kiln_map.h `KilnMapApi.fog` @32 `0.2.41` — v3 (0.2.0-dev.32.13): check header.size >= offsetof(KilnMapApi, zoom_steps) + sizeof(void*) ---- The...
- kiln_map.h `KilnMapApi.fog_read` @40 `0.2.41` — Copies the texels of columns [column, column + width) and rows [row, row + height) (fog()'s grid) into...
- kiln_map.h `KilnMapApi.fog_reveal` @48 `0.2.41` — Reveals the disc 'req' names on the explored map: the player's progress, saved with the character (above).
- kiln_map.h `KilnMapApi.fog_range` @56 `0.2.41` — Scales the discovery range the game paints round the local player at each step by 'scale' (in...
- kiln_map.h `KilnMapApi.zoom_steps` @64 `0.2.41` — The map's zoom steps (above): 'scales' in the order the zoom goes, from the widest view (the smallest...
- kiln_map.h `KilnMapApi.invalidate_markers` @72 `0.2.41` — v3 optional tail (since 0.2.0-dev.32.13): header.size must cover this member.
- kiln_map.h `KilnMapApi.cursor` @80 `0.2.47` — Optional tail (0.2.0-dev.32.23): current OS pointer projected through the last map frame.
- kiln_map.h `KilnMapApi.fog_extent` @88 `0.2.47` — Optional tail (0.2.0-dev.32.23): unrounded FogOfWar float2 extent, captured with fog() under map.fog's...

## services/kiln_map_actions.h — service `kiln.map.actions`
### KilnMapActionsApi — 40 bytes
- kiln_map_actions.h `KilnMapActionsApi.set` @8 `0.2.47` — Add or replace only this owner's id.
- kiln_map_actions.h `KilnMapActionsApi.remove` @16 `0.2.47` — NOT_FOUND: no such action owned by this owner.
- kiln_map_actions.h `KilnMapActionsApi.visit` @24 `0.2.47` — Immutable declaration snapshot in registration order, callbacks outside registry lock, with its revision....
- kiln_map_actions.h `KilnMapActionsApi.dispatch` @32 `0.2.47` — Trusted host bridge, not a network endpoint.

## services/kiln_markers.h — service `kiln.markers`, `kiln.markers.bridge`
### KilnMarkersApi — 160 bytes
- kiln_markers.h `KilnMarkersApi.bind_owner` @8 `0.2.17` — bind_owner: KILN_OK (also again with the same namespace); KILN_ERR_INVALID_ARGUMENT: owner 0, a namespace...
- kiln_markers.h `KilnMarkersApi.release_owner` @16 `0.2.17`
- kiln_markers.h `KilnMarkersApi.catalog_count` @24 `0.2.17` — The icon catalog: 0 and 0 while it warms up. catalog_at: KILN_ERR_NOT_FOUND past the end. catalog_resolve...
- kiln_markers.h `KilnMarkersApi.catalog_at` @32 `0.2.17`
- kiln_markers.h `KilnMarkersApi.catalog_resolve` @40 `0.2.17`
- kiln_markers.h `KilnMarkersApi.world_epoch` @48 `0.2.17` — world_epoch: the service's epoch of that world kind's current world, 0 when there is none.
- kiln_markers.h `KilnMarkersApi.capture_anchor` @56 `0.2.17`
- kiln_markers.h `KilnMarkersApi.release_anchor` @64 `0.2.17`
- kiln_markers.h `KilnMarkersApi.set_local` @72 `0.2.17` — The local store (client): validate, reserve, intern and commit under a short lock; no game call, no callback.
- kiln_markers.h `KilnMarkersApi.remove_local` @80 `0.2.17`
- kiln_markers.h `KilnMarkersApi.clear_local` @88 `0.2.17`
- kiln_markers.h `KilnMarkersApi.send` @96 `0.2.17` — Server layers (recipient 0 = the broadcast layer).
- kiln_markers.h `KilnMarkersApi.unsend` @104 `0.2.17`
- kiln_markers.h `KilnMarkersApi.clear_sent` @112 `0.2.17`
- kiln_markers.h `KilnMarkersApi.suppress_sent` @120 `0.2.17`
- kiln_markers.h `KilnMarkersApi.subscribe` @128 `0.2.17` — subscribe: every change of every publisher, as immutable copies valid for the call.
- kiln_markers.h `KilnMarkersApi.unsubscribe` @136 `0.2.17`
- kiln_markers.h `KilnMarkersApi.set_local_ex` @144 `0.2.47` — Optional tail: atomic appearance-bearing counterparts.
- kiln_markers.h `KilnMarkersApi.send_ex` @152 `0.2.47`
### KilnMarkersBridgeApi — 48 bytes
- kiln_markers.h `KilnMarkersBridgeApi.attach` @8 `0.2.17`
- kiln_markers.h `KilnMarkersBridgeApi.peer_up` @16 `0.2.17`
- kiln_markers.h `KilnMarkersBridgeApi.peer_down` @24 `0.2.17`
- kiln_markers.h `KilnMarkersBridgeApi.receive` @32 `0.2.17`
- kiln_markers.h `KilnMarkersBridgeApi.pump` @40 `0.2.17`

## services/kiln_markers_lab.h — service `kiln.markers.lab`
### KilnMarkersLabApi — 32 bytes
- kiln_markers_lab.h `KilnMarkersLabApi.follow_now` @8 `0.2.17` — The follow read of the owner's lease now, as a world's Post does it for a stored record (the lease's world...
- kiln_markers_lab.h `KilnMarkersLabApi.stats` @16 `0.2.17` — Counters (any thread).
- kiln_markers_lab.h `KilnMarkersLabApi.create_raw` @24 `0.2.17` — The game's immediate create on the server world with requested_id (0: the engine picks one), the template...

## services/kiln_markers_map.h — service `kiln.markers.map`
### KilnMarkersMapApi — 40 bytes
- kiln_markers_map.h `KilnMarkersMapApi.rows` @8 `0.2.33`
- kiln_markers_map.h `KilnMarkersMapApi.set_game_rules` @16 `0.2.41` — v2 (0.2.0-dev.32.13): check header.size >= offsetof(KilnMarkersMapApi, game_rows) + sizeof(void*) ----...
- kiln_markers_map.h `KilnMarkersMapApi.game_rows` @24 `0.2.41` — The game's rows of the normal map list at the last client step, as the game wrote them, with what the...
- kiln_markers_map.h `KilnMarkersMapApi.game_rows_detail` @32 `0.2.47` — v3 (upcoming mod API): check header.size before calling.

## services/kiln_mod_values.h — service `kiln.mod-values`
### KilnModValuesApi — 72 bytes
- kiln_mod_values.h `KilnModValuesApi.owner_namespace` @8 `0.2.17` — The owner's namespace as UTF-8 with a NUL. *required (not NULL) gets the bytes it needs, NUL included (at...
- kiln_mod_values.h `KilnModValuesApi.describe` @16 `0.2.17` — Makes local_id known in the owner's namespace without activating it (labels, formats, kind for UI before...
- kiln_mod_values.h `KilnModValuesApi.define` @24 `0.2.17` — Describes and activates local_id (stats.own, server tick thread).
- kiln_mod_values.h `KilnModValuesApi.read` @32 `0.2.17` — A character's value, also of a character that is offline (stats.own, server tick thread).
- kiln_mod_values.h `KilnModValuesApi.change` @40 `0.2.17` — Changes a value of the owner's own namespace for a character in game (stats.own, server tick thread)....
- kiln_mod_values.h `KilnModValuesApi.read_synced` @48 `0.2.17` — Client, any thread (stats.sync): this player's copy of a value as the server last sent it, read with the...
- kiln_mod_values.h `KilnModValuesApi.subscribe` @56 `0.2.17` — fn(change, user) for each event of event_scope whose key passes qualified_filter: "namespace:id" (one...
- kiln_mod_values.h `KilnModValuesApi.unsubscribe` @64 `0.2.17` — Any thread.

## services/kiln_net.h — service `kiln.net`
### KilnNetApi — 184 bytes
- kiln_net.h `KilnNetApi.status` @8
- kiln_net.h `KilnNetApi.subscribe` @16 — Every frame and peer event (either callback may be NULL).
- kiln_net.h `KilnNetApi.unsubscribe` @24
- kiln_net.h `KilnNetApi.send` @32 — One frame (1..max_frame bytes).
- kiln_net.h `KilnNetApi.peers` @40 — Peers up right now; 'count' gets the total even when it exceeds 'capacity'.
- kiln_net.h `KilnNetApi.peer_info` @48
- kiln_net.h `KilnNetApi.kick` @56 — Server side: refuse a game peer with the game's own login-failure message (reason =...
- kiln_net.h `KilnNetApi.peer_of_entity` @64 — The peer of a connected player's entity (server side).
- kiln_net.h `KilnNetApi.gate_set` @72 — KILN_NET_GATE_OFF lets held peers go on.
- kiln_net.h `KilnNetApi.gate_info` @80
- kiln_net.h `KilnNetApi.gate_release` @88 — Lets a held peer go on: its Gameplay Ready is processed in the next receive step.
- kiln_net.h `KilnNetApi.entity_withheld` @96 — 1 when this server-world entity is withheld from peers without proof, 0 when not, -1 when it can't be read.
- kiln_net.h `KilnNetApi.template_kiln_only` @104 — 1 when this template GUID (game byte order) is one only Kiln has, 0 when not, -1 without kiln.assets.
- kiln_net.h `KilnNetApi.withhold_set` @112 — Whether Kiln-only entities are kept from this peer ('on': a default for a new peer).
- kiln_net.h `KilnNetApi.lab_selftest` @120 — Lab transport only (else KILN_ERR_UNAVAILABLE), tick thread: drives the game's own code on the server...
- kiln_net.h `KilnNetApi.steam_status` @128 `0.2.12` — Steam peer-to-peer messages (see KilnSteamMessagesStatus); added v1 in 0.2.0-dev.30.3 (appended), check...
- kiln_net.h `KilnNetApi.steam_open` @136 `0.2.12`
- kiln_net.h `KilnNetApi.steam_close` @144 `0.2.12`
- kiln_net.h `KilnNetApi.steam_maintain` @152 `0.2.12`
- kiln_net.h `KilnNetApi.steam_send` @160 `0.2.12`
- kiln_net.h `KilnNetApi.steam_receive` @168 `0.2.12`
- kiln_net.h `KilnNetApi.steam_accept` @176 `0.2.12`

## services/kiln_net_holds.h — service `kiln.net.holds`
### KilnNetHoldsApi — 32 bytes
- kiln_net_holds.h `KilnNetHoldsApi.status` @8 `0.2.44`
- kiln_net_holds.h `KilnNetHoldsApi.hold` @16 `0.2.44` — Holds 'entity' back from every player's game but the local machine's and those of 'seen_by' (player...
- kiln_net_holds.h `KilnNetHoldsApi.release` @24 `0.2.44` — Lets 'entity' go: the games it was kept from get it queued again (when it is still relevant to them).

## services/kiln_npcai.h — service `kiln.npcai`
### KilnNpcAiApi — 104 bytes
- kiln_npcai.h `KilnNpcAiApi.owner_open` @8 `0.2.0` — An owner for a mod's settings: the same name gives the same owner.
- kiln_npcai.h `KilnNpcAiApi.owner_release` @16 `0.2.0` — Drops everything the owner set.
- kiln_npcai.h `KilnNpcAiApi.relation_set` @24 `0.2.0` — Faction a toward faction b (0..255).
- kiln_npcai.h `KilnNpcAiApi.relation_get` @32 `0.2.0` — The table's relation of a toward b (KILN_REL_GAME when none).
- kiln_npcai.h `KilnNpcAiApi.entity_row` @40 `0.2.0` — Entity e toward every faction: 256 relations (KILN_REL_*), or NULL to clear.
- kiln_npcai.h `KilnNpcAiApi.pair_set` @48 `0.2.0` — Entity e toward entity other, for 'seconds' (0..86400, finite; 0: until cleared).
- kiln_npcai.h `KilnNpcAiApi.pair_clear` @56 `0.2.0` — Clears every pair of e this owner set.
- kiln_npcai.h `KilnNpcAiApi.query` @64 `0.2.0` — What the game's checks answer for entity a about entity b, as the hooks answer them (Kiln's relation, else...
- kiln_npcai.h `KilnNpcAiApi.query_factions` @72 `0.2.0` — The same by faction value, the table, else HostileValue(a, b) and FriendValue(a, b).
- kiln_npcai.h `KilnNpcAiApi.status` @80 `0.2.0` — Thread-safe; entity counts and mapped count describe the last Pre.
- kiln_npcai.h `KilnNpcAiApi.entity_lifetime` @88 `0.2.0` — Added in v1; check header.size.
- kiln_npcai.h `KilnNpcAiApi.tick_step` @96 `0.2.0` — Added in v1; check header.size.

## services/kiln_npcspeech.h — service `kiln.npcspeech`
### KilnNpcSpeechApi — 96 bytes
- kiln_npcspeech.h `KilnNpcSpeechApi.set` @8 `0.2.23` — The effective override of one NPC (the caller resolves owners and priorities). mode KILN_SPEECH_*; tags/n...
- kiln_npcspeech.h `KilnNpcSpeechApi.say` @16 `0.2.23` — One tag in the NPC's bubble for ms (1..KILN_SPEECH_MAX_SAY_MS); tag 0 or ms 0 ends a running Say.
- kiln_npcspeech.h `KilnNpcSpeechApi.text` @24 `0.2.23` — The texts of a loca tag: "text" or {"en": "...", "de": "..."} ("*" = every language), UTF-8 JSON.
- kiln_npcspeech.h `KilnNpcSpeechApi.clear_all` @32 `0.2.23` — Ends every override and Say (a world's end, a reset).
- kiln_npcspeech.h `KilnNpcSpeechApi.status` @40 `0.2.23` — Any thread.
- kiln_npcspeech.h `KilnNpcSpeechApi.set_lines` @48 `0.2.33` — since 0.2.0-dev.32 (appended; check header.size >= offsetof(KilnNpcSpeechApi, dialog_status) +...
- kiln_npcspeech.h `KilnNpcSpeechApi.next` @56 `0.2.33` — PICK_HOST lines: the index (0..n-1) the next open of that kind shows, or KILN_SPEECH_LINE_GAME; it stays...
- kiln_npcspeech.h `KilnNpcSpeechApi.events` @64 `0.2.33` — Up to max events since the last call, oldest first (*n of them).
- kiln_npcspeech.h `KilnNpcSpeechApi.dialog_status` @72 `0.2.33` — Any thread.
- kiln_npcspeech.h `KilnNpcSpeechApi.menu_say` @80 `0.2.33` — One text (a tag) in the speech box of the NPC's dialogue menu on this game: now if it is open, else when...
- kiln_npcspeech.h `KilnNpcSpeechApi.topics` @88 `0.2.33` — The NPC's Kiln topics (0..KILN_SPEECH_MAX_TOPICS; replaces the last call's, n 0 clears): rows after the...

## services/kiln_pacing.h — service `kiln.pacing`
### KilnPacingApi — 48 bytes
- kiln_pacing.h `KilnPacingApi.sites` @8 `0.2.0` — The places this build has (KILN_PACING_*).
- kiln_pacing.h `KilnPacingApi.set_receiver` @16 `0.2.0` — The one receiver of loop and server waits (the managed half; either may be NULL).
- kiln_pacing.h `KilnPacingApi.arm` @24 `0.2.0` — Which places deliver now (KILN_PACING_LOOP_WAIT | MESSAGE_WAIT | SERVER_WAIT).
- kiln_pacing.h `KilnPacingApi.cap_task_workers` @32 `0.2.0` — Caps the worker threads each task group starts with (0: leave a group).
- kiln_pacing.h `KilnPacingApi.status` @40 `0.2.0`

## services/kiln_pets.h — service `kiln.pets`
### KilnPetsApi — 112 bytes
- kiln_pets.h `KilnPetsApi.bind` @8 `0.2.33` — A guard row for a body the owner bound in kiln.creature_control.
- kiln_pets.h `KilnPetsApi.activate` @16 `0.2.33` — A staging row becomes a pet's guarded body (its final lease is Active).
- kiln_pets.h `KilnPetsApi.inspect_body` @24 `0.2.33` — The row now.
- kiln_pets.h `KilnPetsApi.collect_dirty` @32 `0.2.33` — Up to 'capacity' rows with DownPending or ProtectionLost, oldest latch first; *needs_rescan = 1 when more...
- kiln_pets.h `KilnPetsApi.retire_binding` @40 `0.2.33` — The owner destroyed the body: its row goes (the broker keeps its root denied for the world epoch).
- kiln_pets.h `KilnPetsApi.death_policy` @48 `0.2.33` — kiln.decisions' native death guard: KILN_DEATH_GUARD_SKIP (1) for a guarded body (latching DownPending...
- kiln_pets.h `KilnPetsApi.hit_policy` @56 `0.2.33` — The pet target rule for one hit: KILN_PET_HIT_DENY (1) denies the whole hit before ApplyHit (no health...
- kiln_pets.h `KilnPetsApi.involved` @64 `0.2.33` — 1 when the entity is a guarded pet body of this world epoch (kiln.combat asks before it reads anything).
- kiln_pets.h `KilnPetsApi.set_owner_entity` @72 `0.2.33` — The owner's player entity changed (a login): owner heals and hostile pairs follow it.
- kiln_pets.h `KilnPetsApi.set_hostile` @80 `0.2.33` — Declares (on 1) or ends (on 0) a consensual hostility between two player entities, for pets of the...
- kiln_pets.h `KilnPetsApi.withdraw` @88 `0.2.33` — Two-phase protection loss, phase 1: every row is marked ProtectionLost at once (and stays guarded); new...
- kiln_pets.h `KilnPetsApi.state_publish` @96 `0.2.33` — since 0.2.0-dev.32 round 3, the Gate (appended; check header.size >= offsetof(KilnPetsApi, state_noted) +...
- kiln_pets.h `KilnPetsApi.state_noted` @104 `0.2.33`
