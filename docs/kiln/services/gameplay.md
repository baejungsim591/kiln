# kiln.gameplay: player/world interaction events and protection zones

What players (and villagers) do in the world, as events on Kiln's bus, with cancellation where the server can refuse
safely: crafting, interacting with chests/doors/stations, looting and picking up, building and terraforming,
teleports, natural spawns. Plus **protection zones**, the synchronous refusal that the game's own building and
terraforming code consults. Native table `native/core/abi/services/kiln_gameplay.h`, managed `Kiln.Gameplay`
(`managed/services/Kiln.Gameplay/`), evidence `docs/re/gameplay.md`, sample `mods/samples/Claims`, test
`mods/tests/gameplay-test`.

Since 0.2.0-dev.32.16, pending craft, interaction, loot, pickup and interaction-result payloads use their named
fields and sizes from this build's reflection. A missing field stops only the event kind that reads or writes it;
other kinds and the building, spawning and teleport features keep their existing gates. Cancellation of an interaction
or loot request also requires the reflected decline payload to fit in the original record. Injected craft, interaction
and loot requests check their own payload before emission; a missing timestamp, or a request event that no longer
derives from `GameEvent` (whose timestamp Kiln writes), affects injection, not observation.
The per-job buffer and delivery-queue contracts are unchanged.

## Using it from a mod

Reference `Kiln.Gameplay` (`Private="false" ExcludeAssets="runtime"`) and subscribe:

```csharp
public sealed class NoChestsAtNight : Mod
{
    [Subscribe]
    private void OnInteract(InteractEvent e)
    {
        if (e.ByPlayer && Spawn.Inspect(e.Host)?.TemplateName?.Contains("Storage") == true && IsNight()) e.Cancel();
    }
}
```

The service activates itself when its assembly is first used: `[Subscribe]` handlers for its events are enough (Kiln
registers them before `OnLoad`, which runs the assembly's initializer: lab log `Kiln.Gameplay: listening to
kiln.gameplay` comes before the first mod's `loaded` line). `Gameplay.Enable()` does it explicitly. When the first
use is off the server-world thread (in a game hosting a world, its main thread runs the client world), the subscription
waits for the next server step instead of failing (log: `Kiln.Gameplay: first used off the server thread (…);
subscribing at the next server step. From: …`, then `listening`). Before 0.2.0-dev.15 it failed for good there
(`cannot subscribe to kiln.gameplay (kiln error 4)`) and no gameplay event reached the bus. Events are only
built while someone subscribes to them (Kiln.Gameplay tells the native service each step which kinds it wants).

## Events

All run on the tick thread. **Pre** = before the step in which the game acts on it (cancel works); **Post** = after
the step that did it.

| Event (namespace `Kiln`) | Forge | Phase | Fires when | Cancel does | Client sees |
|---|---|---|---|---|---|
| `CraftEvent` : cancelable | (none; PlayerEvent.ItemCrafted is after) | Pre | a craft request reaches the server (player at a station or by hand; a mod's `Gameplay.Inject.Craft`) | the request is dropped before `handle_crafting_events` reads it: nothing consumed, nothing made | nothing happens (materials stay); no message from the game |
| `ItemCraftedEvent` | ItemCraftedEvent | Post | the game's craft core ran once: per unit of a request, and once per finished cycle of an automated station (charcoal kiln, …), when its outputs arrive (since 0.2.0-dev.29.14: no second report at the cycle's start; feature `gameplay.craft_phase`) | — (observe; `Succeeded`, `Result`, `Outputs`) | |
| `InteractEvent` : cancelable | PlayerInteractEvent.EntityInteract / RightClickBlock | Pre | someone accepts an interaction offer: open a chest, door, use a workstation, bed, portal, talk to an NPC (villagers too) | becomes the game's own `DeclinedInteraction`: the host never accepts, the guest's interaction sequence ends | the interaction fails as when the object is busy (expected; see checklist) |
| `InteractionResultEvent` | | Pre (next step) | the game's answer: accepted / declined | — | |
| `LootEvent` : cancelable | EntityItemPickupEvent | Pre | a loot interaction: take an item lying in the world, loot-all a container, harvest, gather produce | becomes a `DeclinedInteraction`; nothing moves | nothing picked up |
| `ItemPickupEvent` | PlayerEvent.ItemPickupEvent | Pre (next step) | items arrived in an inventory (the game's "+N" popup): loot, harvest, craft output, refunds | — | |
| `BuildEvent` | BlockEvent.EntityPlaceEvent / BreakEvent | Post (same step) | place block / prop, dismantle, pick up prop, terraform (dig/add/flatten): `Kind`, `Player`, `Position`, `ItemId`, `Outcome` (`Done`, `RefusedByGame`, `DeniedByZone`) | not cancelable from the bus: it ran on a game worker inside the step. Use zones | zone refusal: the game's "could not build" result (see checklist) |
| `TeleportEvent` : cancelable | EntityTeleportEvent | Pre (step before the move) | a watched entity (all players; others via `Gameplay.WatchTeleports`) gets a teleport: fast travel, respawn, portal, admin, kiln.world | the entity stays; set `Target` to send it elsewhere | (checklist) |
| `TeleportedEvent` | | Post | a watched entity was moved (TeleportCount changed): `From`, `To` | — | |
| `NaturalSpawnEvent` : cancelable | LivingSpawnEvent.CheckSpawn | Post (same step) | a random spawner created a creature (only near players) | destroyed before the step returns; the spawner treats it as gone | never sees it |
| `EntityJoinLevelEvent` : cancelable | EntityJoinLevelEvent | Post (same step; a creation in Pre/Post: that step's or the next Post) | any entity was created: spawners, NPC logic, loot, a gear item's entity, child entities (weakspots, links), players, the save loading, Kiln.Spawn. `Entity`, `Template`/`TemplateName`/`TemplateInfo`, `Category`, `Parent`, `Position`, `ByKiln` (made outside the sim step) | (not players) the entity is destroyed again, like a canceled natural spawn | (checklist) |
| `EntityLeaveLevelEvent` | EntityLeaveLevelEvent | Post | an entity was destroyed (LifeTime, culling, despawn, loot taken, queued destroys, Kiln.Spawn); same fields, read before it went; not for the world shutdown | — | |
| `ItemTossEvent` : cancelable | ItemTossEvent | Pre | a player discards a stack (Enshrouded has no world drop: the inventory's Destroy, the item menu's Trash): `Player`, `How`, `Inventory`/`SlotIndex`, `ItemId`, `Count`, `ItemEntity` | the action is marked handled; the game never runs it, the item stays | (checklist) |
| `ContainerTransferEvent` : cancelable (since mod API 0.2.30) | | Pre | a player moves items between two inventories (One / Half / All / Amount; a Destroy is `ItemTossEvent`): `Player`, `From`, `To`, `FromSlot`, `ToSlot`, `ItemId`, `Count`, `How`, `Kind` (the container side) | the action is marked consumed; the game never runs it | its prediction is corrected by the server's inventory (not seen yet) |
| `ContainerActionEvent` : cancelable (0.2.30) | | Pre | a player sorts a container, switches its area deposit, or upgrades it: `Player`, `Container`, `Action`, `Enable` | marked consumed | (not seen yet) |
| `AltarActionEvent` : cancelable (0.2.30) | | Pre | a Flame Altar action from the altar menu: `Player`, `Altar`, `Action` (Abandon, Reclaim, RemoveWater, SetAsSpawn), `Position` | marked consumed | (not seen yet) |

Cancelable events carry `DeniedByObject`/`ObjectName` when a protected object canceled them, and `DeniedByZone`/
`ZoneName` when a zone did, before any handler (objects first, then zones, then handlers): they arrive with
`Canceled = true`, so subscribe with `ReceiveCanceled = true` to see them (a handler may set `Canceled = false` to
override the object or the zone for that one event). `Injected` marks requests sent by `Gameplay.Inject`. `InteractEvent`,
`LootEvent` and the container events carry the host's `Kind` (since mod API 0.2.30).

Global natural spawn rate: kiln.settings `randomSpawnerAmount` (Few … Extreme, live), not duplicated here.

### Entity lifecycle: which entities

`EntityJoinLevelEvent`/`EntityLeaveLevelEvent` report only the categories mods ask for: `Gameplay.WatchEntities(
EntityCategories.Creature | EntityCategories.Npc)` (an `IDisposable`, per mod, released at unload; the native filter is
the union of all requests). While subscribers exist and nobody asked, `EntityCategories.Default` = Player, Creature,
Npc, Prop, Pickup; `Other` (VFX, attacks, projectiles, loot containers, links, item entities) only on request. The
category comes from Kiln.Spawn's template kind (by name; creature weakspots `Enemy_Weakspot_*` count as Creature).
Cost: with nobody subscribed the two hooks (createEntity, destroyEntity) test one atomic; with subscribers each
creation/destruction reads the entity record, its position and template kind and appends a record (filtered ones are
dropped at once). `ByKiln` = it happened outside the game's sim step (between kiln.gameplay's last Pre and its Post):
Kiln.Spawn, services, mod code in Pre/Post; an entity the game makes inside the step for a Kiln request (a gear item's
entity created by the inventory code for Kiln.Items) counts as the game's.

```csharp
[Subscribe] private void OnJoin(EntityJoinLevelEvent e) { if (e.TemplateName.StartsWith("Enemy_Fogger") && NoFog(e.Position)) e.Cancel(); }
public override void OnLoad() => Gameplay.WatchEntities(EntityCategories.Creature | EntityCategories.Pickup);
```

## Protection zones

```csharp
var zone = Gameplay.Protect(new ProtectionZone
{
    Name = "Main base", Shape = ZoneShape.Cylinder, Center = new(3800, 835, 1430), Radius = 40, MinY = 700, MaxY = 1200,
    Deny = GameplayActions.Build | GameplayActions.Break | GameplayActions.Terraform | GameplayActions.Interact |
           GameplayActions.Loot | GameplayActions.Craft | GameplayActions.Spawn,
    AllowedSteamIds = [76561198000000000], AllowAdmins = true,
});
// zone.Update(zone.Zone with { Radius = 60 }); zone.Dispose(); (also removed when the mod unloads)
```

- Players not allowed (by SteamID64 via kiln.players, or the game's admin bit with `AllowAdmins`) are refused the
  denied actions inside. Non-player actors (villagers, chests as operators) are never restricted, except `Spawn`, which
  stops natural spawns inside for everyone.
- Building, dismantling, prop pick-up and terraforming: checked synchronously inside the game's building core / the
  terraforming impact on the worker thread; reported afterwards as `BuildEvent` with `Outcome = DeniedByZone`.
- Interaction, loot, craft: checked in Pre against the host's / station's position; the event arrives canceled.
- `Gameplay.IsDenied(player, position, action, out zoneId)` asks the table directly.

- `ProtectionZone.Kinds` (since mod API 0.2.30, default `InteractionKinds.All`): which hosts the zone's `Interact`,
  `Loot` and `Transfer` denies cover, so a zone can make a base's doors private and leave its chests open. The other
  denies ignore it. `GameplayActions.Transfer` and `.Altar` are zone denies too (below); `GameplayActions.All` keeps its
  value (0x7F) and so does not include them.
- `GameplayActions.Station` (since 0.2.0-dev.32.17, 0x200): a production station's buttons (select or resume, use-all,
  stop, fill from chests, water) inside the zone, refused at the station's position (`Kinds` limits it like `Interact`:
  a station is `InteractionKinds.Station`). Kiln.Blocks enforces it, see [stations.md](stations.md#base-protection-of-a-stations-buttons-since-020-dev3217).
  Nothing denies it unless a zone or object names it, so the game's own behaviour is the default; `GameplayActions.All`
  does not include it.

### Overlapping zones: `ZoneOverlap` (since 0.2.0-dev.32.16)

A zone denies wherever it holds, whatever the zones around it say (`ZoneOverlap.Combine`, the default and every zone
before 0.2.0-dev.32.16). A zone with `Overlap = ZoneOverlap.SmallestWins` takes part in one decision with every other
`SmallestWins` zone, of any mod: where several hold a position, only the one with the smallest volume decides there
(of two the same size, the newer one), with its own denies and allowed players. Such a zone may deny nothing
(`GameplayActions.None`): inside a bigger `SmallestWins` zone it then lifts that zone's denies (an open market square in
a protected town). `Combine` zones still deny inside it. The volume is the shape's own (a sphere's 4/3 pi r³, a
cylinder's pi r² times its height, a box's three sides), so a sphere and a box compare as they look. An update keeps a
zone's age. Capability `gameplay.zone_overlap` (`service-older` with a kiln-gameplay.dll older than 0.2.0-dev.32.16:
`Gameplay.Protect` then throws `KilnUnavailableException` for a `SmallestWins` zone). The decision runs in kiln.gameplay's
own zone check, so the game's building code, terraforming, interaction, loot, crafting and item moves all see it alike.
A check over a sphere (kiln.rules' tool radius, see below) follows the same order: a `SmallestWins` zone's deny that
reaches the sphere is lifted only when the whole sphere lies inside one `SmallestWins` zone that ranks before it and
allows the player there; any part of the sphere outside such a zone keeps the deny. [Rule zones](rule-zones.md) are
built on it.

## What is interacted with: `InteractionKinds` (since mod API 0.2.30)

`Gameplay.KindOf(entity)` and the events' `Kind` say what a host is, by Kiln's rules over its components, in this
order (the first that fits): a player is `None`; `Altar` (BaseIdComponent: a Flame Altar); `Npc` (NpcCommon, NpcSetup or
NpcDialog: villagers); `Creature` (Animal or Wildlife); `Station` (FactoryStation or Crafting: workbenches, forges,
kilns); `Bed` (InteractionAttachment with a ComfortProvider of category Bed); `Portal` (TeleportZone,
TeleportZoneConnection or PlayerSpawnPoint); `Door` (InteractionToggle with PathGridInteraction: NPCs path through it);
`Switch` (InteractionToggle without it: levers, torches); `Container` (an InventorySetup that is neither a player's nor
an NPC's); `Other` (anything else with an interaction offer), else `None`. A sub-entity that fits none takes its
parent's kind. Capability `gameplay.kinds`.

## The actions that need no interaction (since mod API 0.2.30)

The game moves items without asking whether the container was opened: the transfer handler of `inventory_actions`
checks distance (50 m) and that the target is alive only on its gift branch, so a modified client can empty a chest it
never opened (docs/re/admin-protect.md 3.1 and 8).
Sorting, area deposit and storage upgrades are the same kind of input, and a Flame Altar action asks only for the user
group's CanExtendBase (docs/re/admin-protect.md 3). kiln.gameplay reads each from the player's `PlayerInput` against
`ServerConsumedPlayerInput` in Pre (as for discards) and posts `ContainerTransferEvent`, `ContainerActionEvent` or
`AltarActionEvent`; a cancel writes the new version into the consumed field, the game's own "already done" mark, so its
handler never runs. Objects and zones refuse them with `GameplayActions.Transfer` (moves into or out of a container
inside, sort, area deposit, upgrade) and `GameplayActions.Altar`. A move between a player's own inventories is never
refused by zones or objects (it is still posted). Capabilities `gameplay.transfer`, `gameplay.container_ops`,
`gameplay.altar_actions` (sigdb features of `server.d/gameplay-protect.json`).

A player's preferred respawn altar: `AltarActionEvent` with `Action == AltarAction.SetAsSpawn` is the player choosing
an altar as their respawn point (`Altar` is the altar's entity), so a mod can follow (or refuse) a choice made while
it runs. Kiln has no read of a player's current choice and no way to set it yet. The server keeps the choice in the
player's record and in the world's `known_users` (docs/re/characters.md sections 2 and 3), and the game's own change is a
`PlayerSpawnInfoChangeEvent`. Reading it needs new record offsets for this build, and a game client to confirm that a
change shows in the altar menu.

What else is covered (kiln.gameplay.protect, a review of the transfer handler S `0x19e860`):
- **Quick stack and move all** from a container's window, and moves to the action bar or the backpack, are the same
  transfer action with its flags set (RefillStacks, MoveAllStacks, ToActionbar, ToBackpack). They arrive as
  `ContainerTransferEvent` and are refused the same way. The game runs the flag moves whatever the action's type byte
  says, and Kiln's check follows the game's order (flags first), so a modified client cannot slip one past it with an
  odd type. A flag move with a type other than One / Half / All / Amount reports `How = All`. Every container the
  action names (an owner or a slot's owner, on either side) is checked, since the game reads the owner for some moves
  and the slot for others: naming oneself as the source owner does not hide a chest's slot.
- **A Destroy of another inventory's stack** (the transfer's Destroy names any slot; a modified client's) is refused like
  a move out of that container, by objects and zones, natively and with no event of its own. A Destroy of the
  player's own stack stays a discard (`ItemTossEvent`).
- **The game's area deposit** (a Quick Stack Station puts a player's items into the nearby chests whose area deposit is
  on, through the game's quick stack, with no input action of its own) is refused through kiln.items' quick-stack hook
  while an object or a zone denies Transfer: natively, with no event (kiln.log counts them), objects first, then
  zones (the container counts as a `Container` for a zone's `Kinds`). A ContainerTransferEvent handler that allowed a
  player's own refused move in that step lets that player's quick stacks through too. Not refused: a call with no
  player on either side (a station's own inventory), and Kiln.Items' moves by mods (`Items.Move` is the mod's
  decision). Without kiln.items' transfer hooks (`items.transfer` off, or an older kiln.items) the area deposit into a
  protected container goes through, and kiln.log says so once. Neither the area deposit nor a flag move was run in a
  lab (host tests over the game's code as read statically).

### Held for one step (since 0.2.0-dev.32.18)

Kiln.Gameplay judges these client actions from a copy Kiln.Players holds for one step, as for
`PlayerClientActionEvent` ([player-state.md](player-state.md#what-cancel-does)). Holding goes by kind of action, for
every player on the server:

- item moves (a Destroy included): while any object or zone denies `Transfer`, or a `ContainerTransferEvent` or
  `ItemTossEvent` handler listens;
- sorts, area deposit switches and storage upgrades: while any object or zone denies `Transfer`, or a
  `ContainerActionEvent` handler listens;
- Flame Altar actions: while any object or zone denies `Altar`, or an `AltarActionEvent` handler listens;
- every action of the item menu (its Trash among them): while an `ItemTossEvent` handler listens.

The held copy is judged in the next Pre with the same checks as before: objects, then zones, then handlers; every
container a move names; a Destroy's protection before its `ItemTossEvent`. The game runs an allowed action one step late
(about 17 ms) and a refused one never. Each action is judged and posted once. A kind nothing judges is not held and runs
in the step it arrives, as before. Kiln.Players holds only these kinds for this (its own lease, as for a station's
buttons), so other client actions do not wait: a held action can run after one the player sent just after it.

Capability `gameplay.held_inputs` (Kiln.Gameplay, at its start and every service tick): unavailable with the reason
when Kiln.Players is not running or cannot hold one of these actions alone on this build, when this build's
reflection and sigdb disagree on where one of them lies in `PlayerInput` (kiln.log names it), when a held action could
not be judged (it ran as the game sent it; kiln.log names it), or with a kiln-gameplay.dll older than
0.2.0-dev.32.18. Native plugins: `kiln.gameplay.protect` `held_input` and `held_decide` (check `header.size`), and
`KilnGameplayProtectStatus.held_inputs`. What a vanilla client shows for a move the server refused a step later is a
manual test.

**Kiln's own gate for "Missing mod item"** (null-item): while a Kiln client shows an item it lacks as the null item
([content.md](content.md), [replication.md](replication.md#vanilla-safety)), Kiln.Gameplay itself listens for `ItemTossEvent` and
`ContainerTransferEvent` (and Kiln.Players' `PlayerActionEvent`, Kiln.Items' `PlayerEquippingEvent`, `CraftEvent`; Kiln.Abilities'
`GemCraftingEvent`), so the actions above are held for every player for that time. The subscriptions are made when the first such client
reports and dropped when the last is gone (the service tick looks whenever a report changed), so a server where no client lacks
anything pays nothing. They cancel, for the acting player's own client only and only for an item that client lacks: an attack, a use,
a tool or an ability, a throw or a drop from the hand, a quick-use or a consumable; a toss or discard; an equip that puts the item in
(one slot, a collection swap, a set; unequipping is allowed); a craft or trade whose recipe names it as an input; a move into a station,
an altar or an NPC, or into an equipment slot; a forge's socket, unsocket, upgrade or recycle. kiln.log: `gate: <player> can't use
0x... (their game lacks it ...)`, once a minute per player and item. Allowed, so nothing is lost and nobody is put in danger: moving it in the bag
and to and from chests, picking it up, holding it, block, parry, dodge, glider, jump, climb and interact. Not covered: a craft with a category
input ("any wood") takes the game's own choice of stacks; building costs and a station's own fuel or ammunition draw; bait and arrows are
used up as a side effect of an allowed action. A Kiln client that reports it shows no item it lacks (an older build, answers off, more than
2048 lacking) has the items remapped instead (replication.md), so there is nothing to gate.

## Protected objects (since mod API 0.2.30)

```csharp
var lockHandle = Gameplay.ProtectObject(new ProtectedObject
{
    Entity = chest, Name = "Lena's chest", AllowedSteamIds = [76561198000000000],
    Deny = GameplayActions.Interact | GameplayActions.Loot | GameplayActions.Transfer | GameplayActions.Break,  // the default
    Slots = [0, 1, 2],   // Transfer only: these slots are the owners'; null = every slot
});
// lockHandle.Update(lockHandle.Object with { AllowAdmins = false }); lockHandle.Dispose(); (also gone when the mod unloads)
```

- Players not allowed (the SteamID64s, and the game's admin bit unless `AllowAdmins = false`) are refused the denied
  actions on that one entity, natively, before any zone or handler: `Interact` (its offers), `Loot`, `Transfer` (moves
  into or out of it, its sort, area deposit and upgrade; with `Slots`, only moves that touch those slots, and a move
  into it where the game picks the slot), `Break` (picking the prop up: `BuildEvent.Outcome = DeniedByObject`; needs
  the building hooks as a zone's Break does), `Altar` (its Flame Altar actions), and `Craft` (crafts at a station;
  `Interact` denied on a station refuses crafts at it too, since a craft takes from the base's storage without any
  transfer action), and since 0.2.0-dev.32.17 `Station` (a production station's buttons: select or resume, use-all,
  stop, fill from chests, water; Kiln.Blocks refuses them, see
  [stations.md](stations.md#base-protection-of-a-stations-buttons-since-020-dev3217)).
- A chest's slots are numbered 0-based over its inventory pages, 8 per page in the order of its InventorySetup links
  (as `ContainerTransferEvent.FromSlot` reports them).
- `Active` is false once the entity is gone (destroyed, or its id now holds another template; checked every 25 steps)
  or the server world ended (a hosted game closing); the handle stays until disposed. Entity ids carry no generation:
  an object destroyed and its id taken by another of the same template between two checks is not noticed, so a mod
  that sees the object go (`EntityLeaveLevelEvent`) disposes the handle itself. An interaction whose host is a
  sub-entity of a protected object (a bed's lie point) is refused as the object's. A prop comes back with a new entity id after a restart: find
  it again (`Spawn.Find` by template near its position) and protect it again.
- `Gameplay.ProtectedObjects` lists every mod's protections. Capability `gameplay.objects`; `gameplay.objects.client`
  (a Kiln client showing the prompt as locked) is not in 0.2.30: the server's refusal is the authority.
- A locked chest in a base whose stations are open to others still feeds their crafts.

## Lab results (mods/tests/protect-test, two lab bots, since 0.2.0-dev.31.33)

A dedicated lab server (26430253), a fresh world, the moves written into a bot's `PlayerInput` as a client's input lands
(docs/re/admin-protect.md 7): `protect-test: SUMMARY 12 passed, 0 failed`. A move out of a chest went through; with the
chest protected, moves out and in, its sort, its area deposit and a Flame Altar action on it were refused (the consume
write), and an injected interaction arrived with `Kind = Container` and `DeniedByObject` and was declined; with only
slot 5 protected a move from slot 0 went through and a move in (the game picks the slot) was refused; a zone limited to
doors let the chest's moves through, one limited to containers refused them. `Gameplay.KindOf`: the chest `Container`,
a player `None`. Not seen: a vanilla client's look at a refused move, a real Flame Altar's action, a protected prop's
pick-up.

## Other API

- `Gameplay.Inject.Craft(operator, station, recipe, amount)`, `.Interact(guest, host, offer)`, `.Loot(guest, host, …)`:
  Kiln's ECS program `kiln_gameplay` sends the game's own request event in the next step; the game validates it as a
  client's (materials, station workshop, offer state). Villager jobs and tests use this.
- `Gameplay.Recipe(id)` / `Gameplay.WorkshopRecipes(workshop)`: read-only recipe registry (inputs, outputs, duration,
  props). Workshop = `Crafting.workshopId` of a station (component bytes `+0x10`).
- `Gameplay.WatchTeleports(entity)`, `Gameplay.Status`.

Additions to the C table (v1, check `header.size`): kinds `KILN_GAMEPLAY_ENTITY_JOINED` (11),
`_ENTITY_LEFT` (12), `_DISCARD` (13); `entity_filter(categories)` (`KILN_GAMEPLAY_ENTITY_*`); status fields
`entity_hooks`, `entity_categories`, `entities_joined/left/filtered`, `discard`, `discards_seen/canceled` (older
callers' shorter status size is accepted). Sigdb features `gameplay.entities` (kiln.spawn's CreateEntity/DestroyEntity
and entity-map constants), `gameplay.discard` (PlayerInput/ServerConsumedPlayerInput offsets captured in
inventory_actions; same on 1273043).

Since 0.2.0-dev.31.33 (mod API 0.2.30): event kinds `KILN_GAMEPLAY_TRANSFER` (14), `_CONTAINER_OP` (15), `_ALTAR` (16);
`KilnGameplayEvent` grows by `host_kind` and `object` (size 0xC8; read them only when `size` says so); zone denies
`KILN_GAMEPLAY_DENY_TRANSFER` (0x80) and `_ALTAR` (0x100). The new table `kiln.gameplay.protect` v1
(`kiln_gameplay_protect.h`): `zone_kinds`, `object_add/update/remove`, `object_denies`, `object_active`, `kind_of`,
`status`.

C table (v1): `subscribe(owner, kinds_mask, fn, user)` (callback per event with a verdict; kind 0 = per-step interest
poll), `unsubscribe`, `zone_add/update/remove`, `zone_denies`, `inject`, `watch`, `status`, `recipe`,
`workshop_recipes`. See the header for each event's fields. Since 0.2.0-dev.32.16 the table ends with
`zone_denies_sphere(player, center, radius, action, out_zone)` (check `header.size`): whether any zone denying `action`
to the player overlaps a sphere (touching counts; a radius that is not a finite positive number answers true with no
zone). `SmallestWins` zones count as in `zone_denies`, for the whole sphere: such a zone's deny is lifted only when the
whole sphere lies inside a `SmallestWins` zone that ranks before it (smaller; of two the same size, the newer) and does
not deny the action to the player (its allowed players, the host among them for rule zones); a sphere that crosses that
zone's edge is denied. Plain zones deny wherever they reach. It reads the same published zone snapshot as the hooks, so
it may be called on the tick thread or from a game worker thread inside the step. kiln.rules' tool radius uses it so a
larger hit never reaches into a zone.

Since 0.2.0-dev.32.17 (`kiln.gameplay.protect` v1 grows, check `header.size`): `KILN_GAMEPLAY_DENY_STATION` (0x200;
`KILN_GAMEPLAY_DENY_ALL3` 0x3FF is every action), and two functions at the table's end:
- `host_denies(player, host, action, out_object, out_zone)`: whether a protected object (the host, or the object it is
  part of) and then the zones at the host's position (limited by the host's kind, as `Kinds`) deny one action to the
  player; the refusing object's or zone's id comes back. Tick thread (false off it). kiln.ui.entitycheck asks it with
  `KILN_GAMEPLAY_DENY_INTERACT` before a Kiln entity screen opens ([ui.md](../ui.md#the-altars-pages-crafting-screens-checked-by-the-server-and-kilns-protection-since-020-dev3217));
  Kiln.Blocks with `KILN_GAMEPLAY_DENY_STATION` for a station's button.
- `denies_any(actions)`: the bits of `actions` that some zone or protected object denies now (to anyone), for a producer
  that must hold an input to be able to refuse it. Tick thread (0 off it).

## Cost

Idle lab with the test mod subscribed to every event: Pre p50 0.029 ms for all of Kiln (15 Pre subscribers), Post p50
0.024 ms (kiln.gameplay is the only Post subscriber, so it pays WaitWorldJobs), step p50 0.84 ms (other labs 0.82-0.98).
Without players the pending buffers hold almost nothing; with players they hold one record per action. The hooks
cost a zone lookup per building/terraform operation and per random-spawner spawn.

## Lab results (lab `gameplay`, a copied world, no player)

`gameplay-test: done, 49 PASS, 0 FAIL`; `reload-test gameplay-test 5`: `5 reloads, 0 failures, avg 16.08 ms, max 22.34
ms, 0 leaked context(s)`. Covered: hooks installed on svn 1285601; zones (sphere, cylinder via Claims, box, update,
dispose, admin/steam lists); craft request seen → crafted (chest + workbench 1318) → pickup event → canceled craft
leaves the chest unchanged; interaction attempt seen and answered; canceled attempt delivered as DeclinedInteraction;
loot-all canceled / allowed (8 PickupEvents); zone denial of a player's interaction, loot and craft in Pre and a
handler overriding it; villager teleport allowed / canceled / redirected; Claims sample loaded its claim; no
building events without players.

## Lab results (mods/tests/events-test)

```
PASS join of the spawned Vukah 2542: Enemy_Vukah_Melee Creature kiln True at (3839.8, 833.0, 1433.8)
PASS its child entities joined too (3): 2544 VFX_SubEntity_Toggle_Signal_Link_Enemy_Vukah_Slinger Other kiln True,
     2545 Enemy_Weakspot_Vukah_Melee_Head Creature kiln True, 2543 Hookshot_Pull_Entity_To_Player Other kiln True
PASS leave of the destroyed Vukah: Enemy_Vukah_Melee kiln True / its children left (3/3)
PASS the gear's item entity 2546 joined from the game's queued create: Base_Pide_Durability Other kiln False parent 0
PASS and left through the game's queued destroy when taken: kiln False
PASS default categories report the creature, not its Other children (2 join(s))
PASS canceled join of 2551: exists False
PASS discard actions are read on this build (ItemTossEvent; needs a player to fire): True
```
The idle copied world (no player) creates and destroys nothing by itself (0 in 250 steps after Run).

## Client checklist (needs a joined player)

1. **Build in a zone** (not an owner): place a block and a prop inside → nothing placed, materials kept, `BuildEvent
   ... DeniedByZone`, Claims chat line. Does the client show a ghost block / prop that disappears, or stay
   desynced until relog? Same for dismantle and prop pick-up (does the block come back on the client?).
2. **Dig in a zone** with a pickaxe/shovel: no terrain change, no loot; does the client predict the hole and get it
   corrected? Any `[impact]` error lines in the game log from the 0x18 result?
3. **Owner** builds/digs inside: allowed, `BuildEvent Done` with the right item id and position (compare with the
   cursor); outside: allowed.
4. **Open a chest / door / workstation** in a zone as a stranger: the interaction is refused cleanly (no stuck
   animation, no open UI) and Claims tells the player; as the owner it opens. Then: can a stranger still move items
   out of a chest by inventory UI tricks without an accepted interaction (`inventory_actions` path)?
5. **Pick up an item** lying in a zone / harvest a plant: `LootEvent` canceled, item stays; walking over auto-pickup
   items (no interaction) is not refused (only `ItemPickupEvent`).
6. **Craft** at a workbench in a zone as a stranger: nothing crafted, materials kept; `CraftEvent` fields (operator =
   player, station = workbench); hand crafting outside zones: `ItemCraftedEvent` + `ItemPickupEvent`.
7. **Fast travel** to a flame altar with a handler that cancels `TeleportEvent`: the player stays — does the client
   hang in the fade/loading screen? With a redirect: lands at the new target? Respawn after death: `TeleportEvent` seen?
8. **Natural spawns**: walk into enemy areas: `NaturalSpawnEvent` with templates; a `Spawn` zone around a camp: no
   enemies appear there; cancel in a handler: the creature never shows up, the spawner keeps working elsewhere.
9. `InteractionResultEvent accepted` for real offers (offer ids from `InteractionOfferRuntime+0x28`).
10. **Discard** a stack (inventory destroy, item menu Trash) with a handler that logs `ItemTossEvent`: item id, count,
    slot match what was discarded; with a handler that cancels: the item stays (does the client UI show it vanish and
    come back, or never vanish?); does the event come in the Pre before the game acts (it must, for the cancel)?
11. **Entity lifecycle near a player**: walking into a camp gives `EntityJoinLevelEvent` for spawned enemies
    (`ByKiln false`), killing one gives leaves for its loot containers/corpse later; a player joining/leaving gives
    Player-category join/leave; canceling the join of a natural enemy: it never shows up (or pops in and out?).

## The contract (dev.27)

Kiln.Gameplay follows [the API contract](../modding/contract.md). Server side only (`[ServerOnly]` on `Gameplay` and `Offers`).

- **Capabilities.** `kiln.gameplay`; its sigdb features (`gameplay.build`, `craft`, `discard`, `emit`, `entities`,
  `intercept`, `queues`, `recipes`, `spawn`, `terraform`), lowered by Kiln.Gameplay when the service is not loaded;
  `gameplay.entity_events` (the lifecycle API can accept demand, including pending: `Gameplay.EntityEventsAvailable`)
  and `gameplay.spawn_replace` (`Gameplay.ReplaceNaturalSpawns`), native-owned static API aliases on current tables;
  the corresponding hook-group session rows say when delivery/enforcement is installed.
- **Errors.** A capability that is off throws `KilnUnavailableException` naming it, where these members threw
  `NotSupportedException` before (it still is one): `Recipe` / `WorkshopRecipes` name `gameplay.recipes`,
  `Gameplay.Inject` names `gameplay.emit`, `ReplaceNaturalSpawns` names `gameplay.spawn_replace`, the rest
  `kiln.gameplay`.
- **Threads.** `[TickThreadOnly]` on the world calls; `Status`, `Available`, `EntityEventsAvailable`, `WatchEntities`
  and `ReplaceNaturalSpawns` are `[AnyThread]`.
- **Start.** The rows are reported at the first service tick (`GameplayStartup`). The event listener, through which a
  handler can cancel crafting, interacting and looting, still starts at the first use only: a call into `Gameplay`,
  `Gameplay.Enable()`, or a subscription to one of Kiln.Gameplay's events. A handler of every event (`KilnEvent`,
  `CancelableEvent`) is not a use, so a server whose mods never use Kiln.Gameplay has no listener, as before dev.27.
- Not changed: `IsDenied` and `Offers.TryAdd` keep their `out` reasons; no result record exists in this service.
- Since 0.2.0-dev.32.16, an offer's identity read resolves `InteractionOfferRuntime.defaultSequence.value` and `defaultVerbId.value` once through `kiln.types`. Missing or invalid fields refuse that identity read and log the reason, without holding unrelated component reads or the gameplay service.

## Walk-over pickups (since 0.2.0-dev.29)
`ItemPickingUpEvent`: the game's walk-over pickup (an item it gives a player standing on it) is held at the entry of
its range helper and posted in a later Pre; cancel it to keep the item on the ground for this sampled exposure, and
`Decisions.ReevaluatePickup(drop, receiver)` to ask again. Interaction pickups stay `LootEvent`'s. Capability
`events.pickup`, on since 0.2.0-dev.29 and not yet confirmed in a real game. [decisions.md](decisions.md#walk-over-pickup).

Player build edits: `BuildEvent` still reports them after the fact, and `Gameplay.Protect` zones refuse them natively
(also terraforming). A managed cancelable event for player pieces (`events.build.pieces`) is not available in 0.2.0-dev.32.9, and
managed terraform cancel (`events.build.terraform`) is not part of V1.

### First use of the building hooks

`gameplay.build` means the five symbols/layouts resolved. `gameplay.build_hooks` and the native build status
fields distinguish resolved/unused, installed, waiting for checked safe Pre, and refused with a reason and mask.
BuildHooks remains true only for a complete group. PlaceBlueprint, PlaceProp, DismantleBlock, DismantleBlock2 and
PickUpProp now use the same checked typed installation as the other groups. No raw/world-stop installer remains.
Since 0.2.0-dev.32.12 PlaceProp is the exception in form, not in policy: its entry stays as the game has it (Building
Tools compares its first 12 bytes before it turns on its object placement), and the group's second target is three checked mid hooks
inside it instead (`gameplay/PlacePropBody` right after the prologue, where a refused placement resumes at the
function's own return false, `gameplay/PlacePropFalse`; `gameplay/PlacePropDone` and `gameplay/PlacePropDoneFalse`,
where al holds the result), installed in one step of the group with the same checked, retry and no-world rules.
The installed-target mask keeps its five bits. Zones, protected objects and `BuildEvent` behave as before.
A checked installation refused for threads Kiln could not check (not opened, not stopped, or inside the bytes to
replace) falls back to the unchecked install when no world runs in the process (at start, in a client's menu, after a
stop), as dev.28 installed these hooks at start: `kiln.gameplay: <group> hooks: <target> installed unchecked: no world
running (...)`; kiln.hooks' warning just above it counts the threads. Any other refusal (the code does not fit its
descriptor, the bytes changed) stays a refusal, with or without a world.

A native BUILD subscription (also tick-returned interest), managed BuildEvent interest including base-event
handlers, a Build/Break zone, or `request_build(owner)` requests the five. Known managed demand is prepared before
the world as described below. Native authors should request at kiln_plugin_main/on_ready if they will use it later.
No-world demand installs immediately. First demand during a world queues checked installation at safe Pres;
operations before completion are not observed or replayed. With only these five pending, installation needs three
Pres at the shared two-target budget. The remaining groups are ahead of build in the queue: simultaneous demand
for all ten targets completes in five successful Pres. Thread-check refusals can extend that; each target gets at
most three attempts on distinct Pres; after the third the group waits for the next no-world moment (see below) instead
of refusing. If every target needs two retries then succeeds,
all-group demand takes at most eighteen eligible Pres. Time spent with no eligible safe Pre is not bounded.

Zones with Build/Break denies refuse add/update with UNAVAILABLE while waiting or refused; the old zone stays
unchanged. Managed Protect/Update name `gameplay.build_hooks` and say "build protection is waiting for checked
installation at a safe Pre". A newer managed facade paired with an older native table still reports that table's
world-stop wait rather than promising safe-Pre installation. Bits are never silently removed. Pending subscriptions succeed with the group warning
and capability route announcing installation/refusal. Unsubscribing/removing the last zone does not unpatch.

The five typed frames are (pointer op, pointer transform/descriptor/what, u32 item) -> u8; no stack arguments or
scalar floating arguments. The observer reads positions before the continuation and returns its success byte,
or skips it on a zone deny. Partial links return CONTINUE before decoding arguments. Failure leaves the completed
prefix physically installed but inert; the existing mask names those targets, and no build events/denies run.

### Craft, terraform, natural-spawn and entity hook demand

`kiln.gameplay` installs none of its game detours merely by starting. The host's existing admitted-mod pre-world
reference pass now requests all groups for a mod referencing `Kiln.Gameplay`, including shipped helper references
and crafting-only use. References to the consuming facades also pre-arm their dependencies: `Kiln.Creatures`
requests natural-spawn hooks for variants, and `Kiln.Quests` requests craft/build/terraform for objectives.
`Kiln.Rules` requests nothing before the world: it follows building events only while an applied rule set keeps builds
outside bases, and asks then (at a safe Pre when a world runs). `Kiln.Blocks` references and admitted packs with a `blocks/` folder
pre-arm build/craft/terraform/spawn for declarative NPC variants and objectives, including data-only packs.
Admitted `quests/` folders also pre-arm craft/build/terraform (mask 7). Unreadable/malformed or over-budget metadata
conservatively requests every group; a valid native PE without managed metadata is skipped. These rules inspect
references, not arbitrary string/reflection use. ModLoadContext checks loaded helpers before their code runs;
reflection and arbitrary path-loaded helpers outside that closure raise demand on their first Gameplay call,
including through checked safe Pre during a world. Other facades do not count merely because a shared service exists.
Native plugins can request selected groups with the appended, size-checked
`request_hooks(owner, groups)` (build=1, craft=2, terraform=4, natural spawn=8, entities=16). The existing
`request_build(owner)` and its offset remain unchanged. Teleport watchers use components, not entity hooks.

| Group / session row | Demand |
| --- | --- |
| `gameplay.craft_hooks` | ItemCraftedEvent; native CRAFTED interest |
| `gameplay.terraform_hooks` | BuildEvent's Terraform operations; native BUILD interest; DENY_TERRAFORM zones |
| `gameplay.spawn_hooks` | NaturalSpawnEvent / native SPAWN interest; positive natural-spawn replacements; DENY_SPAWN zones |
| `gameplay.entities_hooks` | EntityJoinLevelEvent, EntityLeaveLevelEvent, WatchEntities, nonzero native entity_filter |

All five groups install immediately with no world, or through kiln.hooks' checked typed installer at the next
safe authoritative/joined-client Pre. They preserve the existing observer bodies, labels, priority, original-chain
continuations, calling thread and Post dispatch order. Explicit owner edges retain gameplay's old position before
SET/ShroudForge and NPC lifetime observers, after creatures, build and rules; EMF's higher priority and rules'
existing before-gameplay edge remain effective. Each Pre attempts at most two targets across the groups;
a simultaneous first request for all five needs five successful Pre passes (ten targets). An unchecked-thread refusal retries on later
safe Pre passes, at most three attempts per target. After the third the group is not refused: no unchecked write is
made while a world runs (an unchecked thread may run inside the bytes), so the group stays pending with
`waiting for the next no-world moment (the next menu|the next server start)` and the warning
`kiln.gameplay: <group> hooks wait for the next no-world moment ...`; a game client tries again at its next menu frame
(the UI tick), unchecked if it must, and logs `kiln.gameplay: <group> hooks installed with no world running, after
waiting since the refusal during play`. A dedicated server has no such moment until its next start, where the demand
comes again before the world. While it waits its zones are refused and its subscriptions accepted, as for any wait.
A signature refusal is final. Old cores lacking checked typed installation are explicitly refused.

The cost of a write during play is logged at info, one line per target:
`kiln.gameplay: <target> went in during play: the installer call took <ms> ms on the world's thread (write <k> in this Pre)`.
A lab server without players (38 to 40 of its 41 to 43 threads stopped per write, on a build machine with a load
average of 11 to 25) measured 2.0 to 9.2 ms with the other threads stopped and 3.1 to 11.6 ms for the whole call
per target; the worst write, on the busiest run, stopped them for 26.6 ms (a 37.9 ms call). Two writes in one Pre
made that step 8 to 14 ms longer (42 to 44 ms steps became 49 to 58 ms); the game's own autosave step in the same
runs took 140 to 160 ms. A target another owner already detoured (TerraformImpact with kiln.rules, DestroyEntity
with kiln.creatures) only gains a link: 0.1 to 1.1 ms. A server with players, and a hosting client with its render
threads, have more running threads to stop; that cost has not been measured.

Group rows show resolved/unused, waiting, installed or refused; appended native status fields include state,
installed-target count and reason. Existing CraftHook, TerraformHook, SpawnHook and EntityHooks booleans mean fully
installed. The existing static `gameplay.spawn_replace` and `gameplay.entity_events` capabilities stay available
while resolved, so dev.28 manifest requirements do not prevent preflight; the new session rows carry installation
progress. Permanent failures lower the legacy aliases too. Older native tables retain their old startup behavior
under the new managed facade; older managed readers ignore the appended fields.

A late event subscription is accepted while pending; the native waiting line states that earlier operations are
not replayed, and its group row and "installed on first use" line announce delivery start. Direct managed event
subscriptions use EventProducers and throw the named unavailable exception on refusal. Zones are refused while pending rather than silently failing to enforce. Positive spawn-replacement registrations
are retained while pending, with the group warning/row announcing that rules begin after installation; this lets
creature variants keep their registration instead of permanently skipping it after a transient wait. A later
permanent refusal lowers the group and static replacement alias and logs its reason; pending rules remain inert
and can be disposed/cleared normally. A registration made after permanent refusal is rejected. Removing zones/rules, unsubscribing, or disposing a watcher never removes hooks: continuations and
in-flight calls remain valid, with the existing idle/pass-through behavior, and future consumers avoid another patch.

The entity pair is one group because the category filter and lifecycle stream serve both operations. If its second
installation fails, the first stays physically installed but passes through without capturing events. A partial
group never publishes events. Clearing entity_filter or a spawn rule does not constitute new demand.

BuildEvent requests both building pieces and terraform; terraform can begin before the five-piece group completes.
CraftEvent interception and DENY_CRAFT zones do not need CraftRecipe; ItemCraftedEvent does.
Other services' own detours, such as creatures/npcai DestroyEntity observers and rules' TerraformImpact link,
remain independent; the absence of gameplay demand does not remove those services' links.

### Host compatibility and startup scan cost

The new Host announces with `request_hooks(owner, 0)` before its pre-world pass does admission or I/O. A current
Host with no consumers leaves all game entries untouched. Without the announcement, gameplay requests all groups
for old Host/native-only compatibility. Its passive subscription to the existing client UI tick runs before Host's
menu mod loader, after CLR startup, so the fallback can install immediately with no world on hosting/joining clients.
Dedicated servers (or clients without UI tick) use a one-time batch at the first authoritative/joined-client
world-start safe Pre, before normal mod OnLoad. A prediction-first order defers to that first eligible Pre.
Only that legacy batch bypasses pacing; checked refusals retain ordinary later-Pre retries and reasons. Successful
completion logs once: `no demand-aware host: all gameplay hooks installed as before`, plus each group line.
A status read before any announcement also conservatively requests all groups: this preserves old OnBoot/native
status probes that precede both those points. After announcement, status remains a read and idle groups stay idle.
Service on_ready itself is too early: native readiness precedes CLR/Host initialization. There is no public native
notification of CLR completion, so no earlier dedicated-server fallback is inferred from a timeout.

Metadata is cached across mods within one pass by absolute path, length, write time and creation time. Identity is
checked again after the read; changes/read failures are conservative demand. The cache stores AssemblyRefs, not a
mod-specific dependency closure. The pass limits reads to 4096 inputs / 256 MiB total / 64 MiB per file, and helper
enumeration to 4096 per mod. Exceeding a budget requests all groups for the affected mod. These are I/O bounds,
not a hard wall-time promise. One startup line reports `gameplay pre-world demand: <n> assemblies read in <ms> ms`.

The command-driven native fixture and exact coordinator procedures are in
[native/samples/gameplay-late](../../../native/samples/gameplay-late/README.md). It tests late subscriptions, pending
zone refusal, actual replacement activation, unsubscribe and marker-gated unchecked refusals without prearming at load.
