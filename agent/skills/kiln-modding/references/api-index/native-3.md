# Native ABI rows (mod API 0.2.49): part 3 of 4

One line per row: header, `Table.row`, @offset, mod API, comment (native.md says more).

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

## services/kiln_pins.h — service `kiln.pins`
### KilnPinsApi — 56 bytes
- kiln_pins.h `KilnPinsApi.status` @8 `0.2.35` — UNAVAILABLE on a dedicated server or with no supported personal-pin capability; fills diagnostics for a...
- kiln_pins.h `KilnPinsApi.snapshot` @16 `0.2.35` — Copies one consistent published snapshot. *count is the total required, not the number copied.
- kiln_pins.h `KilnPinsApi.subscribe` @24 `0.2.35` — No initial replay: obtain the initial state from snapshot.
- kiln_pins.h `KilnPinsApi.unsubscribe` @32 `0.2.35` — Waits for a callback running elsewhere; inside its own callback, removes it without waiting on itself.
- kiln_pins.h `KilnPinsApi.create` @40 `0.2.35` — Both queue calls copy their inputs and return immediately.
- kiln_pins.h `KilnPinsApi.remove` @48 `0.2.35`

## services/kiln_playeranim.h — service `kiln.playeranim`
### KilnPlayerAnimApi — 128 bytes
- kiln_playeranim.h `KilnPlayerAnimApi.state` @8 `0.2.1` — KILN_PA_*
- kiln_playeranim.h `KilnPlayerAnimApi.graph_hash` @16 `0.2.1` — 16 hex digits: the first 8 bytes of SHA-256 over the served graph's bytes.
- kiln_playeranim.h `KilnPlayerAnimApi.game_state` @24 `0.2.1` — name: "State", "Machine/State", or "0x" plus eight hex digits (entry id).
- kiln_playeranim.h `KilnPlayerAnimApi.game_state_ids` @32 `0.2.1` — Every id that enters that state (out_count is set even when capacity is too small).
- kiln_playeranim.h `KilnPlayerAnimApi.mod_state` @40 `0.2.1` — KILN_ERR_NOT_FOUND: the mod defines no such state.
- kiln_playeranim.h `KilnPlayerAnimApi.state_count` @48 `0.2.1` — Every state mods define, by mod id, then name (UTF-8 bytes).
- kiln_playeranim.h `KilnPlayerAnimApi.state_at` @56 `0.2.1`
- kiln_playeranim.h `KilnPlayerAnimApi.define_json` @64 `0.2.1` — A definition from code: {"format": 1, "mod": "\<id>", "dir": "\<folder>", "states": {...}}, the states as in...
- kiln_playeranim.h `KilnPlayerAnimApi.prune_pending` @72 `0.2.1` — A mod's code ran: states it kept from code for names other than these (a JSON array) are dropped from the...
- kiln_playeranim.h `KilnPlayerAnimApi.status_json` @80 `0.2.1` — JSON: state, hash, the states with status and reason, the machines touched, bytes before and after, the...
- kiln_playeranim.h `KilnPlayerAnimApi.game_state_at` @88 `0.2.1` — The index-th state with that name, in the graph's order (index \< the *out_matches game_state gives). name...
- kiln_playeranim.h `KilnPlayerAnimApi.game_state_ids_at` @96 `0.2.1` — Every id that enters the index-th state with that name (out_count is set even when capacity is too small).
- kiln_playeranim.h `KilnPlayerAnimApi.villager_state` @104 `0.2.30` — the villager graph (appended in 0.2.0-dev.31.33, villager combat; check header.size before calling) ----...
- kiln_playeranim.h `KilnPlayerAnimApi.villager_graph_hash` @112 `0.2.30` — 16 hex digits of the served villager graph (as graph_hash); "0000000000000000" when it is the game's own.
- kiln_playeranim.h `KilnPlayerAnimApi.villager_enters` @120 `0.2.30` — 1: the served villager graph enters a state on this state-input id (the FNV-1a-32 of the state GUID a...

## services/kiln_players.h — service `kiln.players`
### KilnPlayersApi — 120 bytes
- kiln_players.h `KilnPlayersApi.status` @8
- kiln_players.h `KilnPlayersApi.list` @16 — Players of the last scan, in slot order. *out_count = how many there are; when that is more than capacity...
- kiln_players.h `KilnPlayersApi.get` @24 — By player entity id (any state).
- kiln_players.h `KilnPlayersApi.find_name` @32 — By name: exact match first, then ASCII case-insensitive; an in-game player wins over one joining/leaving.
- kiln_players.h `KilnPlayersApi.find_steam_id` @40
- kiln_players.h `KilnPlayersApi.position` @48 — Position in metres.
- kiln_players.h `KilnPlayersApi.events` @56 — Events with seq > after_seq, oldest first, from a ring of the last 64. *out_count = how many were written...
- kiln_players.h `KilnPlayersApi.last_seq` @64
- kiln_players.h `KilnPlayersApi.subscribe` @72
- kiln_players.h `KilnPlayersApi.unsubscribe` @80
- kiln_players.h `KilnPlayersApi.raw_slot` @88 — Tick thread: one record + BasicPlayerInfos entry, raw.
- kiln_players.h `KilnPlayersApi.replay_log` @96 — Testing: runs a fresh log tracker (the same code the service uses on the live log) over 'lines' (one game...
- kiln_players.h `KilnPlayersApi.probe_position` @104 — Diagnostics, tick thread: the position path used for players (GetEntityTransform on the captured server...
- kiln_players.h `KilnPlayersApi.character_name` @112 `0.2.47` — Appended for mod API 0.2.47.

## services/kiln_playerstate.h — service `kiln.playerstate`
### KilnPlayerStateApi — 176 bytes
- kiln_playerstate.h `KilnPlayerStateApi.status` @8 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.source_info` @16 `0.2.9` — The sources (index 1..KILN_PLAYERSTATE_SOURCES-1) and the names of their values, as this build has them.
- kiln_playerstate.h `KilnPlayerStateApi.enum_entry` @24 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.scan` @32 `0.2.9` — Reads 'count' players into 'out' (each with out[i].size set by the caller).
- kiln_playerstate.h `KilnPlayerStateApi.equipment` @40 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.equipment_slot_name` @48 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.buffs` @56 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.slot_item` @64 `0.2.9` — An item stack in a slot (InventorySlotId as in KilnPlayerAction.used_slot).
- kiln_playerstate.h `KilnPlayerStateApi.item_info` @72 `0.2.9`
- kiln_playerstate.h `KilnPlayerStateApi.sequence_name` @80 `0.2.9` — The running sub-sequence's name in the game's data: "UseItem_Food_Buff", "Movement_Tool_HangGlider_Start".
- kiln_playerstate.h `KilnPlayerStateApi.cancel_action` @88 `0.2.9` — Stops the sequence the actor runs, the way the game ends one whose keep-alive failed, if it is still this...
- kiln_playerstate.h `KilnPlayerStateApi.lab_use_item` @96 `0.2.9` — Test labs only (environment KILN_PLAYERSTATE_LAB=1, else KILN_ERR_UNAVAILABLE): starts a sequence with a...
- kiln_playerstate.h `KilnPlayerStateApi.local_player` @104 `0.2.9` — A joined client's or a host's own player; 0 on a dedicated server, in the menu.
- kiln_playerstate.h `KilnPlayerStateApi.client_action_info` @112 `0.2.9` — The versioned client actions of this build, 0..n-1; KILN_ERR_NOT_FOUND past the end.
- kiln_playerstate.h `KilnPlayerStateApi.client_action_bytes` @120 `0.2.9` — The action's struct as PlayerInput holds it now.
- kiln_playerstate.h `KilnPlayerStateApi.client_action_cancel` @128 `0.2.9` — Cancels the held action (entity, index): client_action_decide with cancel 1 for its version.
- kiln_playerstate.h `KilnPlayerStateApi.client_action_hold` @136 `0.2.9` — Holding client actions, so a listener can cancel them.
- kiln_playerstate.h `KilnPlayerStateApi.client_action_held` @144 `0.2.9` — The held actions not listed before (each out[i].size set by the caller).
- kiln_playerstate.h `KilnPlayerStateApi.client_action_decide` @152 `0.2.9` — cancel 0: let it run; 1: cancel it.
- kiln_playerstate.h `KilnPlayerStateApi.aim` @160 `0.2.9` — since 0.2.0-dev.27: check header.size ---- The player's camera (KilnPlayerAim).
- kiln_playerstate.h `KilnPlayerStateApi.client_action_interest` @168 `0.2.9` — since 0.2.0-dev.29: check header.size ---- A selective hold (kiln.decisions' typed equipment verdict)...

## services/kiln_preview.h — service `kiln.preview`
### KilnPreviewApi — 56 bytes
- kiln_preview.h `KilnPreviewApi.create` @8 `0.2.35`
- kiln_preview.h `KilnPreviewApi.resize` @16 `0.2.35`
- kiln_preview.h `KilnPreviewApi.info` @24 `0.2.35`
- kiln_preview.h `KilnPreviewApi.release` @32 `0.2.35`
- kiln_preview.h `KilnPreviewApi.image` @40 `0.2.35`
- kiln_preview.h `KilnPreviewApi.status` @48 `0.2.35`

## services/kiln_profile.h — service `kiln.profile`
### KilnProfileApi — 88 bytes
- kiln_profile.h `KilnProfileApi.mode` @8 — KILN_PROFILE_*
- kiln_profile.h `KilnProfileApi.id` @16 — profile "id" (launcher profile id), empty for LEGACY / NO_MODS / INVALID
- kiln_profile.h `KilnProfileApi.name` @24 — profile "name" for logs and the launcher, empty when none
- kiln_profile.h `KilnProfileApi.generation` @32
- kiln_profile.h `KilnProfileApi.count` @40
- kiln_profile.h `KilnProfileApi.get` @48 — KILN_ERR_NOT_FOUND past the end or for an unknown kind; KILN_ERR_INVALID_ARGUMENT when out is NULL or its...
- kiln_profile.h `KilnProfileApi.dropins` @56 — Bit (1u \<\< KILN_PROFILE_KIND_*) set: also load what sits in that kind's drop-in folder (kiln/mods...
- kiln_profile.h `KilnProfileApi.config_dir` @64 — mod configs: profile "configDir", else \<game>/kiln/config
- kiln_profile.h `KilnProfileApi.data_dir` @72 — per-mod data root: profile "dataDir", else \<game>/kiln/data
- kiln_profile.h `KilnProfileApi.json` @80 — the profile file's text as read (INVALID: the error), empty when none

## services/kiln_progress.h — service `kiln.progress`
### KilnProgressApi — 48 bytes
- kiln_progress.h `KilnProgressApi.begin` @8 `0.2.0` — Starts a task with a title (the window's heading: "Preparing the game data for EML mods").
- kiln_progress.h `KilnProgressApi.update` @16 `0.2.0` — The line under the title and the bar: done of total (any unit; total 0 = no total known, the bar moves on...
- kiln_progress.h `KilnProgressApi.end` @24 `0.2.0` — The task is over.
- kiln_progress.h `KilnProgressApi.step` @32 `0.2.2` — v2, since 0.2.0-dev.27: what the start is doing, \<game>/kiln/state/progress.json ---- Check header.size >=...
- kiln_progress.h `KilnProgressApi.mark` @40 `0.2.2`

## services/kiln_queries.h — service `kiln.queries`
### KilnQueriesApi — 160 bytes
- kiln_queries.h `KilnQueriesApi.ray_voxels` @8 `0.2.3`
- kiln_queries.h `KilnQueriesApi.entities` @16 `0.2.3`
- kiln_queries.h `KilnQueriesApi.path_submit` @24 `0.2.3`
- kiln_queries.h `KilnQueriesApi.path_cancel` @32 `0.2.3`
- kiln_queries.h `KilnQueriesApi.path_poll` @40 `0.2.3`
- kiln_queries.h `KilnQueriesApi.path_retire` @48 `0.2.3`
- kiln_queries.h `KilnQueriesApi.ray_voxels_by` @56 `0.2.33` — since 0.2.0-dev.32 (the Gate, lane G10).
- kiln_queries.h `KilnQueriesApi.entities_by` @64 `0.2.33`
- kiln_queries.h `KilnQueriesApi.water` @72 `0.2.42` — since 0.2.0-dev.32.14.
- kiln_queries.h `KilnQueriesApi.water_add` @80 `0.2.45` — since 0.2.0-dev.32.17.
- kiln_queries.h `KilnQueriesApi.water_remove` @88 `0.2.45`
- kiln_queries.h `KilnQueriesApi.water_clear_box` @96 `0.2.45`
- kiln_queries.h `KilnQueriesApi.path_submit_ex` @104 `0.2.47` — Tick thread, between steps.
- kiln_queries.h `KilnQueriesApi.path_poll_ex` @112 `0.2.47` — Any thread, one consumer per owner.
- kiln_queries.h `KilnQueriesApi.door_bind` @120 `0.2.47` — Door state/set/lock: server tick thread, outside programs.
- kiln_queries.h `KilnQueriesApi.door_state` @128 `0.2.47`
- kiln_queries.h `KilnQueriesApi.door_set` @136 `0.2.47`
- kiln_queries.h `KilnQueriesApi.door_lock` @144 `0.2.47`
- kiln_queries.h `KilnQueriesApi.door_release_owner` @152 `0.2.47`

## services/kiln_registry.h — service `kiln.registry`
### KilnRegistryApi — 96 bytes
- kiln_registry.h `KilnRegistryApi.status` @8 `0.2.17` — Where the registry stands, as one snapshot.
- kiln_registry.h `KilnRegistryApi.schema_json` @16 `0.2.17` — The registry schemas (schema/registry/\<registry>.json: registries, fields with type, range, unit, applies...
- kiln_registry.h `KilnRegistryApi.field_info` @24 `0.2.17` — One field: "\<registry>.\<field>" ("items.maxStack", "items.damage.fire").
- kiln_registry.h `KilnRegistryApi.subscribe_stage` @32 `0.2.17` — A mod's turn in each stage (the native form of C#'s Mod.OnRegistry; Kiln.Host uses it for every Kiln mod...
- kiln_registry.h `KilnRegistryApi.submit` @40 `0.2.17` — One IR batch (schema/registry-ir.schema.json) of owner's.
- kiln_registry.h `KilnRegistryApi.read` @48 `0.2.17` — One field of one entry in a view (KILN_REGISTRY_VIEW_*), as JSON (a number, true/false, a name, an id, a...
- kiln_registry.h `KilnRegistryApi.select` @56 `0.2.17` — The ids a selector names in a view, as a JSON array in the registry's order. selector_json: an IR...
- kiln_registry.h `KilnRegistryApi.report_json` @64 `0.2.17` — The body of state/registry.json for the current generation (schema/state-registry.schema.json): every...
- kiln_registry.h `KilnRegistryApi.subscribe_ready` @72 `0.2.17` — fn runs at START, on the stage thread right after the stage, and at each WORLDLOAD (each application of...
- kiln_registry.h `KilnRegistryApi.unsubscribe` @80 `0.2.17` — Removes a subscription of subscribe_stage or subscribe_ready.
- kiln_registry.h `KilnRegistryApi.set_names` @88 `0.2.33` — The names state/registry.json gives its rows (fields, conflicts, refused, added, removed: "displayName"...

## services/kiln_registry_declared.h — service `kiln.registry.declared`
### KilnRegistryDeclaredApi — 80 bytes
- kiln_registry_declared.h `KilnRegistryDeclaredApi.declare` @8 `0.2.33` — Declares a registry from its schema document, as owner's mod (a native mod's or a plugin's owner...
- kiln_registry_declared.h `KilnRegistryDeclaredApi.entries` @16 `0.2.33` — A binder registry's entries, {"\<kiln id>": {"\<field>": \<value>, ...}}, replacing the ones given before...
- kiln_registry_declared.h `KilnRegistryDeclaredApi.resolved_json` @24 `0.2.33` — One declared registry's resolved values: {"registry", "generation", "backend", "staged", "entries"...
- kiln_registry_declared.h `KilnRegistryDeclaredApi.read` @32 `0.2.33` — One value as JSON. view: KILN_REGISTRY_VIEW_BASE (0) or KILN_REGISTRY_VIEW_RESOLVED (2).
- kiln_registry_declared.h `KilnRegistryDeclaredApi.change` @40 `0.2.33` — A live change of declared registries after the stage: one IR document of owner's mod (kiln.registry's edit...
- kiln_registry_declared.h `KilnRegistryDeclaredApi.revert` @48 `0.2.33`
- kiln_registry_declared.h `KilnRegistryDeclaredApi.subscribe` @56 `0.2.33` — fn gets a declared registry's resolved values at the stage's end and after every change ("*": every...
- kiln_registry_declared.h `KilnRegistryDeclaredApi.unsubscribe` @64 `0.2.33`
- kiln_registry_declared.h `KilnRegistryDeclaredApi.list_json` @72 `0.2.33` — Every declaration: [{"registry", "declaredBy", "source", "backend", "schema"}], and the refused ones.

## services/kiln_registry_live.h — service `kiln.registry.live`
### KilnRegistryLiveApi — 56 bytes
- kiln_registry_live.h `KilnRegistryLiveApi.begin` @8 `0.2.17`
- kiln_registry_live.h `KilnRegistryLiveApi.submit` @16 `0.2.17`
- kiln_registry_live.h `KilnRegistryLiveApi.commit` @24 `0.2.17`
- kiln_registry_live.h `KilnRegistryLiveApi.revert` @32 `0.2.17`
- kiln_registry_live.h `KilnRegistryLiveApi.read` @40 `0.2.17`
- kiln_registry_live.h `KilnRegistryLiveApi.status` @48 `0.2.17`

## services/kiln_registry_view.h — service `kiln.registry.view`
### KilnRegistryViewApi — 64 bytes
- kiln_registry_view.h `KilnRegistryViewApi.views_json` @8 `0.2.33` — Every view: {"format": 1, "views": [{"name", "tier": "stable" | "advanced", "fields": n, "registry"?...
- kiln_registry_view.h `KilnRegistryViewApi.fields_json` @16 `0.2.33` — One view's fields: {"view", "tier", "fields": [{"path", "type": "int" | "float" | "bool" | "enum" |...
- kiln_registry_view.h `KilnRegistryViewApi.read` @24 `0.2.33` — One field of one entry, as JSON.
- kiln_registry_view.h `KilnRegistryViewApi.select` @32 `0.2.33` — The ids a selector names, as a JSON array in the view's order: an id, a case-insensitive glob over ids...
- kiln_registry_view.h `KilnRegistryViewApi.entry_json` @40 `0.2.33` — Every field of one entry: {"view", "id", "tier", "fields": {"\<path>": value}, "refused": {"\<path>"...
- kiln_registry_view.h `KilnRegistryViewApi.kind_fields_json` @48 `0.2.33` — (since 0.2.0-dev.32 J1d; header.size >= 56) The fields of one kind of a variant field, kind =...
- kiln_registry_view.h `KilnRegistryViewApi.read_many_json` @56 `0.2.33` — (since 0.2.0-dev.32; header.size >= 64) Many fields of many entries in one call, each value and each...

## services/kiln_render.h — service `kiln.render`
### KilnRenderApi — 312 bytes
- kiln_render.h `KilnRenderApi.status` @8 `0.2.0`
- kiln_render.h `KilnRenderApi.acquire_frames` @16 `0.2.0`
- kiln_render.h `KilnRenderApi.release` @24 `0.2.0`
- kiln_render.h `KilnRenderApi.camera` @32 `0.2.0` — camera: KILN_ERR_UNAVAILABLE when feature render.camera is off (out->available = 0, the rest zero)....
- kiln_render.h `KilnRenderApi.world_to_screen` @40 `0.2.0`
- kiln_render.h `KilnRenderApi.line` @48 `0.2.0`
- kiln_render.h `KilnRenderApi.rect` @56 `0.2.0`
- kiln_render.h `KilnRenderApi.circle` @64 `0.2.0` — segments 0 = automatic
- kiln_render.h `KilnRenderApi.triangle` @72 `0.2.0`
- kiln_render.h `KilnRenderApi.polyline` @80 `0.2.0` — xy = count pairs; filled draws a convex polygon
- kiln_render.h `KilnRenderApi.text` @88 `0.2.0` — size 0 = the default font size; flags KILN_RENDER_TEXT_*
- kiln_render.h `KilnRenderApi.text_size` @96 `0.2.0`
- kiln_render.h `KilnRenderApi.image` @104 `0.2.0` — an image from kiln.ui image_load, stretched over the rectangle; uv 0..1; tint 0xFFFFFFFF = as is
- kiln_render.h `KilnRenderApi.outline` @112 `0.2.13` — outlines (v2, since 0.2.0-dev.30.3; check header.size, see "Outlines" above; any thread) ---- outline: a...
- kiln_render.h `KilnRenderApi.outline_info` @120 `0.2.13`
- kiln_render.h `KilnRenderApi.outline_remove` @128 `0.2.13`
- kiln_render.h `KilnRenderApi.outline_clear` @136 `0.2.13`
- kiln_render.h `KilnRenderApi.outline_status` @144 `0.2.13`
- kiln_render.h `KilnRenderApi.text_styled` @152 `0.2.35` — styled text (v4, since 0.2.0-dev.32.2; inside a frame callback) ---- Check header.size >=...
- kiln_render.h `KilnRenderApi.outline_shape` @160 `0.2.41` — mesh shapes (v5, since 0.2.0-dev.32.13; any thread) ---- Check header.size >= offsetof(KilnRenderApi...
- kiln_render.h `KilnRenderApi.outline_shape_status` @168 `0.2.41`
- kiln_render.h `KilnRenderApi.image_quad` @176 `0.2.42` — v6 (since 0.2.0-dev.32.14; check header.size >= offsetof(KilnRenderApi, texture_status) + sizeof(void*))...
- kiln_render.h `KilnRenderApi.texture_create` @184 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_capture` @192 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_info` @200 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_image` @208 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_read` @216 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_release` @224 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_clear` @232 `0.2.42`
- kiln_render.h `KilnRenderApi.texture_status` @240 `0.2.42`
- kiln_render.h `KilnRenderApi.faces_create` @248 `0.2.44` — v7 (since 0.2.0-dev.32.16; check header.size >= offsetof(KilnRenderApi, faces_status) + sizeof(void*))...
- kiln_render.h `KilnRenderApi.faces_set` @256 `0.2.44`
- kiln_render.h `KilnRenderApi.faces_options` @264 `0.2.44`
- kiln_render.h `KilnRenderApi.faces_info` @272 `0.2.44`
- kiln_render.h `KilnRenderApi.faces_release` @280 `0.2.44`
- kiln_render.h `KilnRenderApi.faces_clear` @288 `0.2.44`
- kiln_render.h `KilnRenderApi.faces_status` @296 `0.2.44`
- kiln_render.h `KilnRenderApi.gpu_frames` @304 `0.2.45` — v8 (since 0.2.0-dev.32.17; check header.size >= offsetof(KilnRenderApi, gpu_frames) + sizeof(void*)) ----...

## services/kiln_repl.h — service `kiln.repl`, `kiln.repl.lab`, `kiln.repl.net`
### KilnReplApi — 104 bytes
- kiln_repl.h `KilnReplApi.capabilities` @8 `0.2.3`
- kiln_repl.h `KilnReplApi.stats_enable` @16 `0.2.3` — Reference-counted per owner (an owner holds one reference; enabling twice is once): the first enable of...
- kiln_repl.h `KilnReplApi.peer_stats` @24 `0.2.3` — One row per machine and channel with anything counted; *count = the rows (also with...
- kiln_repl.h `KilnReplApi.watch` @32 `0.2.3` — What 'peer_or_all' (KILN_REPL_ALL_MACHINES, or a peer handle as peer_stats names it, a fake's too) is sent...
- kiln_repl.h `KilnReplApi.remove` @40 `0.2.3` — Any handle this service returned; any thread.
- kiln_repl.h `KilnReplApi.component_info` @48 `0.2.3` — The registry's facts about a component, from the live world (cached at its first Pre).
- kiln_repl.h `KilnReplApi.capture` @56 `0.2.3` — Since 0.2.0-dev.31: writes everything 'peer' is sent for 'seconds' (1..600) as JSON lines...
- kiln_repl.h `KilnReplApi.lab_add_fakes` @64 `0.2.3` — lab: the loopback harness; since 0.2.0-dev.28; check header.size ---- Adds 'count' (1..16) fakes on the...
- kiln_repl.h `KilnReplApi.lab_force_relevant` @72 `0.2.3` — Makes 'entity' relevant to fake 'machine' on both channels, from the next frame on (at most 64 per fake).
- kiln_repl.h `KilnReplApi.lab_remove_fakes` @80 `0.2.3` — Stops the fakes and lets the game free their replication objects (the world's slot bits go).
- kiln_repl.h `KilnReplApi.lab_stats` @88 `0.2.3`
- kiln_repl.h `KilnReplApi.lab_decoded` @96 `0.2.3` — The newest state the harness decoded for 'entity' on fake 'machine''s client channel: the bytes of...
### KilnReplLabApi — 24 bytes
- kiln_repl.h `KilnReplLabApi.payload` @8 `0.2.17` — The payload (the bytes after the message header) of the newest message of 'kind' (KILN_REPL_KIND_CREATE or...
- kiln_repl.h `KilnReplLabApi.hook_cost` @16 `0.2.17` — What kiln.repl's own hook code costs (measured on lab servers only), since the last call with reset =...
### KilnReplNetApi — 152 bytes
- kiln_repl.h `KilnReplNetApi.capabilities` @8 `0.2.17`
- kiln_repl.h `KilnReplNetApi.remove` @16 `0.2.17` — Any handle this table returned (track, filter, message hook); any thread; takes effect before the next...
- kiln_repl.h `KilnReplNetApi.track` @24 `0.2.17` — Tracking.
- kiln_repl.h `KilnReplNetApi.peer_entities` @32 `0.2.17` — The entities in the peer's client-channel state map (relevant to it now). *count = how many (also with...
- kiln_repl.h `KilnReplNetApi.filter_add` @40 `0.2.17` — Filters: fn edits component component_hash of every snapshot sent to peers (peer_count 0 = every peer) on...
- kiln_repl.h `KilnReplNetApi.filter_set_peers` @48 `0.2.17` — Another peer set for a filter; touches the entities whose output changes.
- kiln_repl.h `KilnReplNetApi.touch` @56 `0.2.17` — Marks e for re-sending on the client channel without changing a byte (the touch program runs in the next...
- kiln_repl.h `KilnReplNetApi.remap_set` @64 `0.2.17` — The item remap.
- kiln_repl.h `KilnReplNetApi.remap_peers` @72 `0.2.17` — The peers the remap applies to (vanilla peers, Kiln peers without the content); touches what changes.
- kiln_repl.h `KilnReplNetApi.remap_stats` @80 `0.2.17`
- kiln_repl.h `KilnReplNetApi.message_hook` @88 `0.2.17` — Message hooks on the game's channels (not 4, 5, 12, 14, 17): directions KILN_REPL_SEND | KILN_REPL_RECEIVE.
- kiln_repl.h `KilnReplNetApi.message_inject` @96 `0.2.17` — Sends data to peer on channel as a game message: the schema channels a peer's machine socket carries (1...
- kiln_repl.h `KilnReplNetApi.schema_find` @104 `0.2.17` — The game's message codec. schema_find: a message schema by its name (*out_size its struct's bytes).
- kiln_repl.h `KilnReplNetApi.schema_fields` @112 `0.2.17`
- kiln_repl.h `KilnReplNetApi.schema_decode` @120 `0.2.17` — Decodes length bytes into out (zeroed first; out_size at least the schema's size).
- kiln_repl.h `KilnReplNetApi.schema_encode` @128 `0.2.17`
- kiln_repl.h `KilnReplNetApi.peers` @136 `0.2.17` — Each machine's peer as the last Pre saw it (kiln_repl.h "Machines and peers"): out_peers[m] the peer...
- kiln_repl.h `KilnReplNetApi.message_inject_by` @144 `0.2.33` — since 0.2.0-dev.32 (the Gate, lane G10).

## services/kiln_routines.h — service `kiln.routines`
### KilnRoutinesApi — 112 bytes
- kiln_routines.h `KilnRoutinesApi.assign` @8 `0.2.17` — Queues "bind this plan to the villager".
- kiln_routines.h `KilnRoutinesApi.remove` @16 `0.2.17` — Queues "take the routine off the villager".
- kiln_routines.h `KilnRoutinesApi.resume` @24 `0.2.17` — Queues "end the manual suspension".
- kiln_routines.h `KilnRoutinesApi.inspect` @32 `0.2.17` — The villager's snapshot as JSON (not NUL-terminated).
- kiln_routines.h `KilnRoutinesApi.revoke_owner` @40 `0.2.17` — The owner is going (its mod unloads): at the next Pre its queued changes are dropped without a call and...
- kiln_routines.h `KilnRoutinesApi.subscribe_events` @48 `0.2.17` — Framework only (Kiln.Blocks): the events above.
- kiln_routines.h `KilnRoutinesApi.unsubscribe_events` @56 `0.2.17`
- kiln_routines.h `KilnRoutinesApi.restore` @64 `0.2.17` — Framework only (Kiln.Blocks, when a world is ready after a restart): queues "bind this saved assignment...
- kiln_routines.h `KilnRoutinesApi.set_revision_floor` @72 `0.2.17` — Framework only: the next revision the world gives is above floor (the highest revision a saved world ever...
- kiln_routines.h `KilnRoutinesApi.claim_mod` @80 `0.2.17` — Framework only: 'owner' is the owner mod 'mod_id''s calls come with (see Owners above).
- kiln_routines.h `KilnRoutinesApi.hold` @88 `0.2.30` — Holds the villager from the next Pre; holding one that is held already keeps the one hold (the owner...
- kiln_routines.h `KilnRoutinesApi.release` @96 `0.2.30` — Ends the hold from the next Pre: the game decides for the villager again (or its routine, unless it is...
- kiln_routines.h `KilnRoutinesApi.hold_flags` @104 `0.2.30` — The hold flags this kiln.routines takes (KILN_ROUTINES_HOLD_SKIP_WORKER; KILN_ROUTINES_HOLD_GET_UP...

## services/kiln_rules.h — service `kiln.rules`
### KilnRulesApi — 88 bytes
- kiln_rules.h `KilnRulesApi.set` @8 `0.2.0` — Server world: the rules of player entity 'entity' (a player 1..1023, or up to 16 other player characters...
- kiln_rules.h `KilnRulesApi.clear` @16 `0.2.0` — Clears every player's rules (a server world closing does this too).
- kiln_rules.h `KilnRulesApi.get` @24 `0.2.0` — The rules last set for 'entity' (defaults when none).
- kiln_rules.h `KilnRulesApi.set_local` @32 `0.2.0` — Client: the local player's rules (prediction world and the client's cursor).
- kiln_rules.h `KilnRulesApi.status` @40 `0.2.0`
- kiln_rules.h `KilnRulesApi.map_reveal` @48 `0.2.0` — since 0.2.0-dev.16 (check header.size): client only.
- kiln_rules.h `KilnRulesApi.creative` @56 `0.2.0`
- kiln_rules.h `KilnRulesApi.noclip` @64 `0.2.2` — since 0.2.0-dev.27 (check header.size): what the NoClip hook did for 'entity' (a player or one of the...
- kiln_rules.h `KilnRulesApi.set_by` @72 `0.2.33` — since 0.2.0-dev.32 (check header.size): 'set' with the caller's owner (the Gate, lane G8): each rule it...
- kiln_rules.h `KilnRulesApi.landing` @80 `0.2.45` — since 0.2.0-dev.32.17 (check header.size): collision readiness, the teleport count and the protection in...

## services/kiln_saves.h — service `kiln.saves`
### KilnSavesApi — 72 bytes
- kiln_saves.h `KilnSavesApi.status` @8 — any thread
- kiln_saves.h `KilnSavesApi.request` @16 — any thread.
- kiln_saves.h `KilnSavesApi.next_event` @24 — any thread.
- kiln_saves.h `KilnSavesApi.set_pump` @32 — One pump (the managed Kiln.Saves). fn = NULL removes it.
- kiln_saves.h `KilnSavesApi.path` @40 — any thread.
- kiln_saves.h `KilnSavesApi.set_pump_interval` @48 — Also call the pump every 'steps' server-world steps in Pre, with kind 0 (0 = only for events).
- kiln_saves.h `KilnSavesApi.stage_progress` @56 `0.2.4` — Appended v1 (0.2.0-dev.29.3; check header.size, and KILN_SAVES_CAN_STAGE_BARRIER in status.features).
- kiln_saves.h `KilnSavesApi.gate_table` @64 `0.2.33` — Appended (0.2.0-dev.32, the Gate; check header.size).

## services/kiln_screen.h — service `kiln.screen`
### KilnScreenApi — 72 bytes
- kiln_screen.h `KilnScreenApi.status` @8
- kiln_screen.h `KilnScreenApi.play` @16 — 0: refused (off, or KILN_SCREEN_MAX_EFFECTS already playing).
- kiln_screen.h `KilnScreenApi.stop` @24 — immediate: gone from the next frame.
- kiln_screen.h `KilnScreenApi.set_strength` @32 — Changes 'strength' while it plays: for what follows a value (health, depth).
- kiln_screen.h `KilnScreenApi.is_playing` @40 — 1 while it plays (fading out counts), else 0.
- kiln_screen.h `KilnScreenApi.stop_owner` @48 — Stops all of an owner's effects, fading unless immediate.
- kiln_screen.h `KilnScreenApi.backdrop` @56 `0.2.35` — the backdrop (appended in 0.2.0-dev.32.2, experimental: fields and defaults may still change; check...
- kiln_screen.h `KilnScreenApi.backdrop_status` @64 `0.2.35`

## services/kiln_settings.h — service `kiln.settings`
### KilnSettingsApi — 96 bytes
- kiln_settings.h `KilnSettingsApi.status` @8
- kiln_settings.h `KilnSettingsApi.count` @16 — Number of settings (0 until ready).
- kiln_settings.h `KilnSettingsApi.info` @24 — Everything about one setting, with its current value.
- kiln_settings.h `KilnSettingsApi.find` @32 — Index of a setting by its enshrouded_server.json name (case-insensitive).
- kiln_settings.h `KilnSettingsApi.option` @40 — ENUM options: name and value of option 'ordinal' (0-based, in the game's order).
- kiln_settings.h `KilnSettingsApi.get` @48
- kiln_settings.h `KilnSettingsApi.set` @56 — Writes the value into the live block and (unless SET_NO_RESEND) asks the game to send the block to every...
- kiln_settings.h `KilnSettingsApi.reset` @64 — Back to the world's own value ('initial'); index UINT32_MAX = every setting.
- kiln_settings.h `KilnSettingsApi.resend` @72 — Asks the game to send the settings block to every player with the next server-info message.
- kiln_settings.h `KilnSettingsApi.save` @80 — Writes the live values into enshrouded_server.json (status.config_path) with "gameSettingsPreset"...
- kiln_settings.h `KilnSettingsApi.last_error` @88 — The calling thread's last refusal or error text of set/reset/save ("" if none).

## services/kiln_skills_canvas.h — service `kiln.skills.canvas`
### KilnSkillsCanvasApi — 40 bytes
- kiln_skills_canvas.h `KilnSkillsCanvasApi.state` @8 `0.2.42`
- kiln_skills_canvas.h `KilnSkillsCanvasApi.nodes` @16 `0.2.42`
- kiln_skills_canvas.h `KilnSkillsCanvasApi.glide` @24 `0.2.42`
- kiln_skills_canvas.h `KilnSkillsCanvasApi.cancel` @32 `0.2.42`

## services/kiln_skills_client.h — service `kiln.skills.client`
### KilnSkillsClientApi — 32 bytes
- kiln_skills_client.h `KilnSkillsClientApi.state` @8 `0.2.22`
- kiln_skills_client.h `KilnSkillsClientApi.nodes` @16 `0.2.22`
- kiln_skills_client.h `KilnSkillsClientApi.links` @24 `0.2.22`

## services/kiln_spawn.h — service `kiln.spawn`
### KilnSpawnApi — 168 bytes
- kiln_spawn.h `KilnSpawnApi.spawn` @8 — tick.
- kiln_spawn.h `KilnSpawnApi.spawn_item` @16 — tick.
- kiln_spawn.h `KilnSpawnApi.destroy` @24 — tick.
- kiln_spawn.h `KilnSpawnApi.entity_info` @32 — tick.
- kiln_spawn.h `KilnSpawnApi.find` @40 — tick.
- kiln_spawn.h `KilnSpawnApi.template_find` @48 — templates (thread-safe) ----
- kiln_spawn.h `KilnSpawnApi.template_get` @56
- kiln_spawn.h `KilnSpawnApi.template_count` @64
- kiln_spawn.h `KilnSpawnApi.template_at` @72 — 0..count-1, sorted by name
- kiln_spawn.h `KilnSpawnApi.tracked_count` @80 — thread-safe
- kiln_spawn.h `KilnSpawnApi.tracked_at` @88 — thread-safe
- kiln_spawn.h `KilnSpawnApi.cleanup` @96 — tick.
- kiln_spawn.h `KilnSpawnApi.refresh` @104 — tick.
- kiln_spawn.h `KilnSpawnApi.world_key` @112 — thread-safe.
- kiln_spawn.h `KilnSpawnApi.world_state` @120 — thread-safe.
- kiln_spawn.h `KilnSpawnApi.capabilities` @128 — thread-safe.
- kiln_spawn.h `KilnSpawnApi.spawn_by` @136 `0.2.33` — since 0.2.0-dev.32 (the Gate; check header.size): spawn and destroy for 'owner', the same calls at once...
- kiln_spawn.h `KilnSpawnApi.destroy_by` @144 `0.2.33`
- kiln_spawn.h `KilnSpawnApi.origin` @152 `0.2.40` — since 0.2.0-dev.32.12 (check header.size).
- kiln_spawn.h `KilnSpawnApi.spawn_item_ex` @160 `0.2.47` — Appended for mod API 0.2.47.

## services/kiln_station_menus.h — service `kiln.stationmenus`
### KilnStationMenusApi — 72 bytes
- kiln_station_menus.h `KilnStationMenusApi.info` @8 `0.2.17`
- kiln_station_menus.h `KilnStationMenusApi.define` @16 `0.2.17` — Stores 'record' as owner's layer for its definition id. *out: the layer's handle (the same for a...
- kiln_station_menus.h `KilnStationMenusApi.remove` @24 `0.2.17` — Removes a layer.
- kiln_station_menus.h `KilnStationMenusApi.export_layouts` @32 `0.2.17` — The effective local layouts: {"format":1,"generation":N,"menus":[records sorted by workshopId]}. *out_len...
- kiln_station_menus.h `KilnStationMenusApi.remote_replace` @40 `0.2.17` — Replaces the whole remote collection with 'snapshot' ({"format":1,"generation":N,"menus":[records]})...
- kiln_station_menus.h `KilnStationMenusApi.remote_clear` @48 `0.2.17` — No remote collection any more (left the server): local layers show again.
- kiln_station_menus.h `KilnStationMenusApi.set_pending` @56 `0.2.17` — on 1: a mod's own workshops list nothing (waiting for the server's menus); 0: as their layouts say.
- kiln_station_menus.h `KilnStationMenusApi.drain_applied` @64 `0.2.17` — What the menu hook built or refused since the last call, oldest first: a JSON array of {"definition"...

## services/kiln_stations.h — service `kiln.stations`
### KilnStationsApi — 352 bytes
- kiln_stations.h `KilnStationsApi.status` @8 `0.2.6`
- kiln_stations.h `KilnStationsApi.base_count` @16 `0.2.6` — The game's bases. base_at: index 0..count-1. base_of: the base the entity stands in (KILN_ERR_NOT_FOUND...
- kiln_stations.h `KilnStationsApi.base_at` @24 `0.2.6`
- kiln_stations.h `KilnStationsApi.base_of` @32 `0.2.6`
- kiln_stations.h `KilnStationsApi.base_at_position` @40 `0.2.6`
- kiln_stations.h `KilnStationsApi.base_storage` @48 `0.2.6` — A base's crafting-stock containers / water sources in the game's order; its stock summed per item (stock...
- kiln_stations.h `KilnStationsApi.base_water` @56 `0.2.6`
- kiln_stations.h `KilnStationsApi.base_stock` @64 `0.2.6`
- kiln_stations.h `KilnStationsApi.stations` @72 `0.2.6` — Production stations: base_index -1 = all, else those in that base.
- kiln_stations.h `KilnStationsApi.station_read` @80 `0.2.6` — KILN_ERR_NOT_FOUND: the entity has no FactoryStation.
- kiln_stations.h `KilnStationsApi.recipe` @88 `0.2.6` — Recipes: KILN_ERR_NOT_FOUND for an unknown id. recipe_inputs: the game's own resolution with choices (NULL...
- kiln_stations.h `KilnStationsApi.recipe_inputs` @96 `0.2.6`
- kiln_stations.h `KilnStationsApi.category` @104 `0.2.6` — Ingredient categories (22 in the game's data): the options of one (item, scaling); category_at walks them.
- kiln_stations.h `KilnStationsApi.category_at` @112 `0.2.6`
- kiln_stations.h `KilnStationsApi.workshop_recipes` @120 `0.2.6` — The recipes of a workshop (a station's Crafting.workshopId).
- kiln_stations.h `KilnStationsApi.plan` @128 `0.2.6` — What a FILL request would do now (no game function runs).
- kiln_stations.h `KilnStationsApi.submit` @136 `0.2.6` — Queues an action.
- kiln_stations.h `KilnStationsApi.cancel` @144 `0.2.6` — Drops an action's callback (the action may still run).
- kiln_stations.h `KilnStationsApi.watch` @152 `0.2.6` — Events are collected while any watch is on (each on() needs an off()); they cost a scan every 32 steps and...
- kiln_stations.h `KilnStationsApi.events` @160 `0.2.6` — Events with seq > after, oldest first (the last 1024 are kept).
- kiln_stations.h `KilnStationsApi.last_seq` @168 `0.2.6`
- kiln_stations.h `KilnStationsApi.set_output_source` @176 `0.2.9` — since 0.2.0-dev.29.17 (header.size tells whether these are here) ---- Station outputs as crafting stock...
- kiln_stations.h `KilnStationsApi.output_sources` @184 `0.2.9` — The opted-in stations, in the order a fill uses them (entity order).
- kiln_stations.h `KilnStationsApi.max_chests` @192 `0.2.9` — KILN_STATIONS_MAX_CHESTS.
- kiln_stations.h `KilnStationsApi.collect` @200 `0.2.9` — Moves a station's finished stacks, each through kiln.items' move (the game's slot transfer...
- kiln_stations.h `KilnStationsApi.base_stock_with_stations` @208 `0.2.9` — base_stock plus the finished outputs still in this base's production stations (Bases.StockWithStations).
- kiln_stations.h `KilnStationsApi.set_craft_stock` @216 `0.2.9` — A Kiln client's snapshot of the crafting stock its crafting menu may count: per item, the player's bag...
- kiln_stations.h `KilnStationsApi.craft_items` @224 `0.2.9` — The items a Kiln client must have counted to raise a recipe's count with station outputs: every input (an...
- kiln_stations.h `KilnStationsApi.set_fill_answers` @232 `0.2.11` — the station screen's fill buttons for Kiln clients, GitHub #68 (since 0.2.0-dev.29.19; header.size tells)...
- kiln_stations.h `KilnStationsApi.fill_asks` @240 `0.2.11` — The fills the station screen asked the game about while the snapshot was on, that the game refused for...
- kiln_stations.h `KilnStationsApi.add_source` @248 `0.2.15` — player crafting sources, since 0.2.0-dev.30.6; capability crafting.sources ---- Tick thread, server world.
- kiln_stations.h `KilnStationsApi.remove_source` @256 `0.2.15` — Any thread.
- kiln_stations.h `KilnStationsApi.cancel_sources` @264 `0.2.15` — Any thread: remove this owner's registrations (also called by kiln.items.cancel_owner).
- kiln_stations.h `KilnStationsApi.source_stock` @272 `0.2.15` — Tick thread: the registered sources' filtered extra counts, beyond the bag, current base stock and...
- kiln_stations.h `KilnStationsApi.set_dye_stock` @280 `0.2.15` — Since 0.2.0-dev.30.6: a Kiln server's supported dye-source announcement for the local player.
- kiln_stations.h `KilnStationsApi.set_lock_stock` @288 `0.2.21` — locks from linked sources, since 0.2.0-dev.31.12 (GitHub #147; capability items.lock_sources; header.size...
- kiln_stations.h `KilnStationsApi.lock_asks` @296 `0.2.21` — A Kiln client: the lock items its lock checks (the press and the locked prompt) met while the snapshot was...
- kiln_stations.h `KilnStationsApi.set_build_stock` @304 `0.2.21` — block placements from linked sources, since 0.2.0-dev.31.12 (GitHub #132; capability...
- kiln_stations.h `KilnStationsApi.fill_flags` @312 `0.2.23` — since 0.2.0-dev.31.16 (GitHub #132; header.size tells whether this is here) ---- The KILN_STATION_FILL_*...
- kiln_stations.h `KilnStationsApi.set_respec_stock` @320 `0.2.25` — the skill tree's respec from linked sources, since 0.2.0-dev.31.18 (GitHub #150; capability...
- kiln_stations.h `KilnStationsApi.base_stock_lists` @328 `0.2.36` — the bases' crafting stock after the start, since 0.2.0-dev.32.3 (storage.craftingStock live; capability...
- kiln_stations.h `KilnStationsApi.set_base_stock_lists` @336 `0.2.36` — A joined Kiln client: the server's lists (replacing the last ones; 0 and 0 clears them).
- kiln_stations.h `KilnStationsApi.respec_sources` @344 `0.2.39` — the skill reset's price data, since 0.2.0-dev.32.11 (respec-apis; header.size tells whether it is here)...

## services/kiln_stations_client.h — service `kiln.stations.client`
### KilnStationsClientApi — 32 bytes
- kiln_stations_client.h `KilnStationsClientApi.status` @8 `0.2.22`
- kiln_stations_client.h `KilnStationsClientApi.stations` @16 `0.2.22`
- kiln_stations_client.h `KilnStationsClientApi.station` @24 `0.2.22`

## services/kiln_steamguard.h — service `kiln.steamguard`
### KilnSteamGuardApi — 40 bytes
- kiln_steamguard.h `KilnSteamGuardApi.status` @8 `0.2.1` — The guard's state.
- kiln_steamguard.h `KilnSteamGuardApi.latch` @16 `0.2.1` — Turns the guard on until the game exits (the first call puts the detour in).
- kiln_steamguard.h `KilnSteamGuardApi.hold` @24 `0.2.1` — Turns the guard on while the returned token is held (the first call puts the detour in).
- kiln_steamguard.h `KilnSteamGuardApi.release` @32 `0.2.1` — Releases one hold.

## services/kiln_surfaces.h — service `kiln.surfaces`
### KilnSurfacesApi — 24 bytes
- kiln_surfaces.h `KilnSurfacesApi.state` @8
- kiln_surfaces.h `KilnSurfacesApi.status_json` @16 — JSON: state, each surface with its slot and status, errors, warnings, the streamed-texture count.

## services/kiln_survivors.h — service `kiln.survivors`
### KilnSurvivorsApi — 96 bytes
- kiln_survivors.h `KilnSurvivorsApi.status` @8 `0.2.17` — any thread
- kiln_survivors.h `KilnSurvivorsApi.count` @16 `0.2.17` — Roster entries (count(): 0 before the world's catalog is built).
- kiln_survivors.h `KilnSurvivorsApi.at` @24 `0.2.17`
- kiln_survivors.h `KilnSurvivorsApi.get` @32 `0.2.17` — By NpcId.
- kiln_survivors.h `KilnSurvivorsApi.of_entity` @40 `0.2.17` — The NpcId of a live NPC entity.
- kiln_survivors.h `KilnSurvivorsApi.bed_occupant` @48 `0.2.17` — The NpcId a bed is assigned to (the bed's side), 0 when free.
- kiln_survivors.h `KilnSurvivorsApi.base_at` @56 `0.2.17` — The base whose build zone holds 'position': its id (for SUMMON) and its altar; *abandoned 1 when abandoned.
- kiln_survivors.h `KilnSurvivorsApi.submit` @64 `0.2.17` — KILN_ERR_UNAVAILABLE: the operation's capability is off (status() says why).
- kiln_survivors.h `KilnSurvivorsApi.result` @72 `0.2.17` — KILN_ERR_NOT_FOUND while it runs, and after it was forgotten (10 minutes, the last 256).
- kiln_survivors.h `KilnSurvivorsApi.progress` @80 `0.2.17`
- kiln_survivors.h `KilnSurvivorsApi.events` @88 `0.2.17` — Events with sequence > after, oldest first; *out_count written.

## services/kiln_tasks.h — service `kiln.tasks`
### KilnTasksApi — 56 bytes
- kiln_tasks.h `KilnTasksApi.submit` @8 `0.2.10` — Accept a task for 'owner': body and done both required.
- kiln_tasks.h `KilnTasksApi.cancel` @16 `0.2.10` — Queued (or AFTER_STEP waiting): CANCELLED now, its done delivered on a worker (never inline on this thread).
- kiln_tasks.h `KilnTasksApi.status` @24 `0.2.10` — *state = KILN_TASK_*; NOT_FOUND (state NONE) for an unknown, foreign or released handle.
- kiln_tasks.h `KilnTasksApi.release` @32 `0.2.10` — Terminal only: KILN_OK and the record (and its capacity slot) is gone; KILN_OK again for a handle this...
- kiln_tasks.h `KilnTasksApi.drain_owner` @40 `0.2.10` — Seal the owner FOREVER (no new submissions), cancel its queued tasks (each still gets its done), signal...
- kiln_tasks.h `KilnTasksApi.submit_in` @48 `0.2.10` — submit, bound to 'world''s 'session' (see "World-bound submission" above).

## services/kiln_time.h — service `kiln.time`
### KilnTimeApi — 120 bytes
- kiln_time.h `KilnTimeApi.get` @8 — Current state.
- kiln_time.h `KilnTimeApi.set_time_of_day` @16 — Sets the time of day (hours, wrapped into 0..24).
- kiln_time.h `KilnTimeApi.reset_weather` @24 — Ends every weather phenomenon and makes each weather layer pick a new one on the server's next weather...
- kiln_time.h `KilnTimeApi.set_time_scale` @32 `0.2.0` — Later additions: check header.size before calling.
- kiln_time.h `KilnTimeApi.time_scale_hold` @40 `0.2.0` — The speed Kiln holds; -1 when the game decides; -2 when this build cannot hold it.
- kiln_time.h `KilnTimeApi.weather_table` @48 `0.2.2` — The game's phenomenon table, 'capacity' records of 'item_size' bytes (at least the v2 size; the stride)....
- kiln_time.h `KilnTimeApi.weather_layers` @56 `0.2.2` — Every layer's state, as weather_table writes records.
- kiln_time.h `KilnTimeApi.weather_set` @64 `0.2.2` — Queues a choice or a release for one layer; it runs in the server's next weather update (the same frame...
- kiln_time.h `KilnTimeApi.weather_room` @72 `0.2.2` — How many more requests weather_set takes now (0..256).
- kiln_time.h `KilnTimeApi.weather_change_seq` @80 `0.2.2` — The seq of the newest KilnTimeWeatherChange (0: none yet).
- kiln_time.h `KilnTimeApi.weather_changes` @88 `0.2.2` — The changes after 'after_seq', oldest first, 'capacity' records of 'item_size' bytes (at least...
- kiln_time.h `KilnTimeApi.set_time_of_day_by` @96 `0.2.33` — set_time_of_day and set_time_scale as before (the same write at once, the same rules), and the Gate's...
- kiln_time.h `KilnTimeApi.set_time_scale_by` @104 `0.2.33`
- kiln_time.h `KilnTimeApi.client_get` @112 `0.2.40` — The client world's clock as of the end of its last step with a good read (out->step; a step whose read was...

## services/kiln_tools.h — service `kiln.tools`
### KilnToolsApi — 64 bytes
- kiln_tools.h `KilnToolsApi.status` @8 `0.2.14` — Any thread.
- kiln_tools.h `KilnToolsApi.register_action` @16 `0.2.14` — Reserved ABI slot.
- kiln_tools.h `KilnToolsApi.unregister_action` @24 `0.2.14` — Reserved ABI slot.
- kiln_tools.h `KilnToolsApi.define_family` @32 `0.2.14` — Tick thread/before first tick.
- kiln_tools.h `KilnToolsApi.remove_family` @40 `0.2.14` — Tick thread/before first tick.
- kiln_tools.h `KilnToolsApi.material_snapshot` @48 `0.2.14` — Any thread; observation only, never payment/edit authority.
- kiln_tools.h `KilnToolsApi.presentation_status` @56 `0.2.14` — Any thread.

## services/kiln_toolwear.h — service `kiln.toolwear`
### KilnToolWearApi — 48 bytes
- kiln_toolwear.h `KilnToolWearApi.define` @8 `0.2.3` — A rule of 'owner' for 'item': every qualifying debit costs 'per_debit' (0..32767).
- kiln_toolwear.h `KilnToolWearApi.remove` @16 `0.2.3` — Removes 'caller''s rule.
- kiln_toolwear.h `KilnToolWearApi.changes` @24 `0.2.3` — Drains up to 'capacity' change records of 'stride' bytes each into 'out' (the smaller of stride and the...
- kiln_toolwear.h `KilnToolWearApi.status` @32 `0.2.3` — The state for 'item' (0: only the capability's and the counters).
- kiln_toolwear.h `KilnToolWearApi.rule_changes` @40 `0.2.3` — appended in 0.2.0-dev.28 (check header.size before calling) ---- The rule changes after generation...

## services/kiln_types.h — service `kiln.types`
### KilnTypesApi — 224 bytes
- kiln_types.h `KilnTypesApi.status` @8 `0.2.0`
- kiln_types.h `KilnTypesApi.type_count` @16 `0.2.0`
- kiln_types.h `KilnTypesApi.type_at` @24 `0.2.0`
- kiln_types.h `KilnTypesApi.type_by_hash` @32 `0.2.0`
- kiln_types.h `KilnTypesApi.type_by_name` @40 `0.2.0` — "keen::ecs::Health" exactly; a name without "::" is tried as "keen::ecs::\<name>", then as the only type...
- kiln_types.h `KilnTypesApi.type_info` @48 `0.2.0`
- kiln_types.h `KilnTypesApi.type_field` @56 `0.2.0` — Own field i (0-based, \< field_count) of a struct.
- kiln_types.h `KilnTypesApi.type_enum` @64 `0.2.0` — Value i of an enum or bitmask.
- kiln_types.h `KilnTypesApi.component_type_count` @72 `0.2.0` — The game's lists of ECS component types and event types (687 / 132 on svn 1287369).
- kiln_types.h `KilnTypesApi.component_type_at` @80 `0.2.0`
- kiln_types.h `KilnTypesApi.event_type_count` @88 `0.2.0`
- kiln_types.h `KilnTypesApi.event_type_at` @96 `0.2.0`
- kiln_types.h `KilnTypesApi.system_count` @104 `0.2.0`
- kiln_types.h `KilnTypesApi.system_info` @112 `0.2.0`
- kiln_types.h `KilnTypesApi.system_find` @120 `0.2.0` — index, or -1
- kiln_types.h `KilnTypesApi.system_set_enabled` @128 `0.2.0` — Only stamina_depletion_sprint and fall_damage_infliction may be disabled (unique update functions only)....
- kiln_types.h `KilnTypesApi.profile` @136 `0.2.0` — On: starts timing from zero.
- kiln_types.h `KilnTypesApi.event_each` @144 `0.2.0` — Every event of type 'hash' the world produced in the step that just ended.
- kiln_types.h `KilnTypesApi.event_post` @152 `0.2.0` — Queues exactly the registered type's bytes; inline scalars/structs/static arrays/GUIDs/references only...
- kiln_types.h `KilnTypesApi.system_release_owner` @160 `0.2.0` — Appended in v1: release all of this owner's disable requests (tick thread).
- kiln_types.h `KilnTypesApi.system_hook` @168 `0.2.0` — Appended in v1: before/after the named system's update (one pair per slice).
- kiln_types.h `KilnTypesApi.system_unhook` @176 `0.2.0` — Any thread outside a system-hook callback.
- kiln_types.h `KilnTypesApi.external_runner` @184 `0.2.3` — Appended in 0.2.0-dev.28: whether another runtime owns the program runner, so that a program can no longer...
- kiln_types.h `KilnTypesApi.type_impact_name` @192 `0.2.3` — Since 0.2.0-dev.28 (check header.size): the name Impact scripts use for 'type' ("ecs.Health" for...
- kiln_types.h `KilnTypesApi.in_system_callback` @200 `0.2.3` — Since 0.2.0-dev.28 (check header.size): 1 while the calling thread runs a system_hook callback (before or...
- kiln_types.h `KilnTypesApi.ecs_registry` @208 `0.2.10` — Appended to v1 (check header.size): the engine's component registration catalog for 'world_kind'...
- kiln_types.h `KilnTypesApi.event_post_by` @216 `0.2.33` — Since 0.2.0-dev.32 (the Gate, lane G10): event_post owned by the caller's KilnOwner. system_set_enabled...
