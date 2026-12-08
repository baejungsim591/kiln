# kiln.queries: questions about the server world

`Kiln.Queries` (native service `kiln.queries`, `kiln-queries.dll`) answers read-only questions on the tick thread of
the server world: a dedicated server, or the server world of a game that hosts. Nothing here reads a joined client's
world.

Two things to know before anything else:

- The rays are **voxel rays**. They see terrain and building voxels. They do not see props, chests, creatures,
  players or any collider: a clear voxel ray is not a clear path. Line of sight sees the game's **doors** too, by their
  state, when the caller asks for it (`VoxelSightOptions.SeeDoors`, since 0.2.0-dev.32.12; see [Doors](#doors)); the
  other rays never do.
- The overlaps look at **entity origins**: one point per entity, its position. A large thing whose origin is outside
  the shape is not found, however much of it reaches in.

## Members

| Member | Capability | Answers |
|---|---|---|
| `Queries.RaycastVoxels(from, to, realm = 0)` | `queries.voxel_ray` | the first voxel surface on the segment, or that the segment is clear |
| `Queries.GroundBelow(from, maxDown = 100, realm = 0)` | `queries.ground` | the first voxel surface below a point (a roof counts), at most `maxDown` metres down |
| `Queries.VoxelLineOfSight(from, to, options = null)` | `queries.line_of_sight` (with `SeeDoors` also `queries.doors`) | whether voxels stand between two entities (each position plus an offset, 1.5 m up by default); with `options.SeeDoors`, also closed doors ([Doors](#doors)) |
| `Doors.State(door)` | `queries.doors` | whether a door is open, closed or unknown, with the door's `DisplayName` ([Doors](#doors)) |
| `Crops.Of(entity)`, `Crops.IsPlanted(entity)`, `Crops.All(near, radius)` | `queries.crops` | whether an entity is a planted crop's growth stage or the crop itself, as against a wild plant of the same template; every planted crop, nearest first ([Crops](#crops)) |
| `CropStageEvent` | `queries.crops` | a planted crop's stage appeared: planted, grown, set back, or there when the world loaded ([Crops](#crops)) |
| `Queries.EntitiesInSphere(center, radius, exclude = default, max = 4096)` | `queries.overlap_origins` | entities whose origin is within the sphere, nearest first |
| `Queries.EntitiesInBox(center, halfExtents, exclude = default, max = 4096)` | `queries.overlap_origins` | entities whose origin is within the axis-aligned box, nearest to its centre first |
| `Queries.WaterAt(at)`, `WaterDepth(at, maxRise = 4)`, `WaterArea(center, halfExtent, spacing, maxRise = 0)` | `queries.water` | whether a point is under the server's water and how far the water reaches above it ([Water](#water-since-020-dev3214)) |

All are `[ServerOnly]`, `[TickThreadOnly]`. They change nothing in the world, so there is no change event.

**Not from inside a world program, a wrap or a system hook.** A ray (`RaycastVoxels`, `GroundBelow`,
`VoxelLineOfSight`) and a path request (`RequestPath`, `FindPath`, `CanReach`) are refused inside a world program's
update (`EcsPrograms`), a wrap stage on a game program, or a game system hook's callback (`GameSystems.Hook`), also when
that runs on the world's own thread, which is the tick thread: the world is in the middle of its step there, and the
game's own jobs may use the voxel data the ray reads. The member throws `InvalidOperationException` ("cannot be called
from inside a world program's update, a wrap stage or a game system hook"), as it does off the tick thread; nothing is
cast, nothing is queued, and no capability row changes. Cast the ray or ask for the path in a tick handler and hand the
result in (a field the program reads, or `Scheduler.Post` from the program). Natively, `ray_voxels` and `path_submit`
answer `KILN_ERR_WRONG_THREAD` with the reason `InsideProgram`; kiln.world's `in_program()` (0.2.0-dev.28) tells
kiln.queries where it is, and with an older kiln.world the members behave as before.

## Three answers, never two

A ray result (`VoxelRayResult`) is one of:

| `Ok` | `Hit` | Meaning |
|---|---|---|
| `true` | a `VoxelRayHit` | the first voxel surface: position, distance from the start, material id, raw voxel |
| `true` | `null` | the whole segment was read and is clear |
| `false` | `null` | nothing is known; `Reason` says why |

An origin inside an occupied voxel is still a successful raw hit: its position can be the origin and its distance zero.
That is not evidence of a downward air-to-solid surface or a safe landing. The map action's `FindGround` helper filters
these hits and requires preceding segments to be resolved ([map.md](map.md#ground-selection-contract)); the raw ray's
semantics do not change.

Reasons of a refusal:

| Reason | What to do |
|---|---|
| `NotLoaded` | voxel data on the segment is not loaded. Load the area (`Build.Load`) and ask again in a later step: the ray's own cell cache follows some steps after `Build.Load` says the tiles are there, and after a voxel write |
| `OutOfGrid` | an endpoint is outside the realm's voxel grid. The game is not asked |
| `BudgetExceeded` | the step's ray budget is used up. Ask again next step |
| `WorldNotReady` | no server world, or its first step has not been published yet |
| `ReentrantQuery`, `InvalidHit` | a ray asked from inside a ray; an answer of the game that cannot be read |

`VoxelLineOfSight` adds `EntityGone` (one of the two entities has no position), and with `SeeDoors`
`DoorStateUnknown`, `DoorShapeUnknown`, and `DoorIndexUnavailable` ([Doors](#doors)). Its `Visible` is `false` for every refusal: read `Ok`
first. "Not known" is not "hidden".

A ray whose numbers are no ray throws `ArgumentException`: a coordinate that is not finite, no length, longer than
256 m, also when two different points are the same point as the floats the game works with
(`(1000, 0, 0)` to `(1000.000001, 0, 0)`), or a realm the world does not have.

## Doors

Since 0.2.0-dev.32.12. `Doors.State(door)` reads whether one of the game's doors is open, and
`VoxelLineOfSight(a, b, new VoxelSightOptions { SeeDoors = true })` counts doors on the line by their state: a closed
(or closing) door hides, an open (or opening) one does not. Server world, tick thread, read only.

```csharp
var sight = Queries.VoxelLineOfSight(player, chest, new VoxelSightOptions { SeeDoors = true });
if (!sight.Ok) return;                       // not known; Door names an individual unreadable door, not an incomplete index
if (!sight.Visible && sight.Door is { } d) { /* hidden behind a closed door: d.Door, d.DisplayName */ }
```

**What is a door.** An entity with one of the game's door parts: `DirectionalInteraction` (doors and gates that swing
either way, the player's and the dungeons', also those a logic graph opens), `BlockWater` with `isDoor` set (what the
game's water treats as a door: doors, hatches, trapdoors), or `PathGridInteraction` of the game's type `Door` (what
creatures path through as a door; the same part on creatures is `MovingObject` and is no door). Its state is the
game's server toggle state (`ServerToggleState.state`): on is open. All of it is found by name in the build's type
table (`kiln.types`); no offset or enum number is written into Kiln.

**`Doors.State`** returns a `DoorStateResult`: `State` (`Open`, `Closed`, `Unknown`), `IsOpen`, `Ok` (the state was
read), `Reason` when unknown, and `DisplayName` (never empty: the door template's name, else a name made from its id)
with `DisplayNameSource`.

| `Reason` | Meaning |
|---|---|
| `EntityGone` | no such entity now |
| `NotADoor` | the entity has none of the door parts |
| `NoToggleState` | a door without the game's toggle state: Kiln cannot tell whether it is open |
| `StateUnreadable` | its toggle state is there but holds no value Kiln can read as open or closed |

**On a line of sight** (`SeeDoors`), for the segment between the two points (the entities' positions plus the offsets):

| What is on the line | Answer |
|---|---|
| a closed door whose shape the line crosses | `Ok`, not `Visible`, `Door` = the nearest such door, `Obstruction` null. No voxel ray is cast, so no ray budget is used |
| an open door | nothing: it does not hide |
| no door | the voxel ray's answer, as without `SeeDoors` |
| a door Kiln cannot judge, and the voxels are clear | not `Ok`: `DoorStateUnknown` (its state is unknown) or `DoorShapeUnknown` (closed, but Kiln cannot read its shape); `Door` names it. Never `Visible` |
| a door Kiln cannot judge, and voxels in the way | `Ok`, not `Visible`, `Obstruction` the voxel |
| incomplete door discovery or an unplaceable door, and voxels clear | not `Ok`, `DoorIndexUnavailable`, not `Visible`, `Door` null. Ask again after the next refresh; a partial index is never treated as clear |

The two entities themselves never hide each other (a door looked at does not hide itself). Doors are matched by
position only: `Realm` is not checked for them.

**A door's shape** is the box the game blocks water with (`BlockWater.customColliderOffset` and `customColliderSize`,
in voxel cells, turned with the door; kiln.build's grid gives the cell size). A door without that box, or while
kiln.build has no grid, has no shape Kiln can read: it counts only when the line passes within 3 m of its position, and
then only as `DoorShapeUnknown` (closed) or `DoorStateUnknown`. An unreadable rotation is also an unknown shape,
not an identity rotation. An open door never counts, whatever its shape. If either endpoint is inside a valid water
box, the line must cross the box's middle plane, normal to its thinnest local axis: standing within the water box's
thickness on one side of a closed door does not hide everything on that same side. This also applies to rotated hatches.

**Cost and snapshots.** Kiln discovers membership at first use and at most every 16 server steps. Discovery does not
refuse large worlds, stop after a fixed number of doors, or abandon the index after a fixed elapsed time. A native
`World.Find` cannot be interrupted; all callers share the completed discovery snapshot.
An entity-count change between discoveries also refuses clear sight until the next discovery. A new door replacing
another entity without changing the count can still take up to 16 steps to enter the membership snapshot.

Positions and water boxes are reindexed once per step into a 16 m grid, with at most 65,536 cell references; all queries
in that step share that placement snapshot. A candidate's transform and state are read again on the ray, but moving a
door to another cell or changing its box after that step's placement is first seen in the next step. An unplaceable
door or oversized index refuses clear sight. The index follows world sessions and test-kit generations, not just step
numbers. The Windows host regression exercises 2,000 doors and 2,000 short rays, bounding average query time below
200 microseconds on the runner; it is not a measurement of a populated game's native entity-map scans.

**Default off.** `SeeDoors` is `false` by default, so callers written before 0.2.0-dev.32.12 (a brain's sight,
`NpcOcclusionMode.Voxels`, and mods) keep the voxels-only answer: turning it on changes their answers (a closed door
hides with no `Obstruction`, and the new refusals). Set it in new code that means "can this be seen".

**In unit tests** the kit has no kiln.build, so no door has a shape there: a closed door near the line answers
`DoorShapeUnknown`, an open one is ignored, and `Doors.State` works as in the game. `kiln.types` needs Kiln.Game beside
the tests (a project reference).

## The budget

Every ray of every mod, `GroundBelow`, sight and a brain's sight share **64 rays and 500 microseconds of ray time per
server step**. The count is hard; the time is checked before a ray, so a step can run over by one ray's time. Rays into
cells that were not asked before are slower, so the time can end a step before the count does. A refusal that asks
the game nothing (bad numbers, `OutOfGrid`, `WorldNotReady`, `EntityGone`) uses none of it. Overlaps do not use it.

Spread work over steps (a placement search with 24 candidates is several steps of work), and treat `BudgetExceeded`
as "next step".

A server operator changes the limits in `<config>/kiln.queries.json`, read once at start:

```json
{ "format": 1, "maxRaysPerStep": 64, "maxRayMicrosecondsPerStep": 500 }
```

`maxRaysPerStep` is 1 to 4096, `maxRayMicrosecondsPerStep` 1 to 10000. A file that is wrong in any of these gives
both defaults and one warning in `kiln.log`; the chosen limits are logged at start.

## Paths

`Queries.RequestPath`, `FindPath` and `CanReach` ask the game's own path search (the one its creatures use) for a
**walking** route between two points at most 200 m apart. Nothing is moved: the answer is a copy of the route's points
as they were at the step the game answered. It arrives some server steps later (four to six observed for a short walk).
The native queue no longer imposes an implicit deadline (0.2.0-dev.32.23, mod API 0.2.47); cancel managed requests when their
answer is no longer needed. Older native runtimes time out after both 10 seconds and 150 server steps.

Since 0.2.0-dev.32.16, `QueryPathPoint.Move` translates `RawMove` by the running game's `keen::ecs::PathMoveType` name, cached once. Kiln's public `QueryPathMove` numbers stay stable (`Walk` names the game's `Move`, `JumpAcross` its `JumpHorizontal`, and `WalkUnderWater` its `MoveOnWaterGround`). A missing or ambiguous name gives null for that point's `Move`, without holding other moves or path queries. `RawMove` is unchanged.

```csharp
var result = await Queries.FindPath(new QueryPathRequest(anchor, from, to));
if (result.Ok && result.ReachesTarget) foreach (var p in result.Points) { /* walk it yourself */ }
```

| Member | Capability | |
|---|---|---|
| `Queries.RequestPath(request)` | `queries.path` | a ticket: `Request` (the id) and `Completion` (the task) |
| `Queries.FindPath(request, cancellationToken)` | `queries.path` | the task alone; cancelling the token cancels the request |
| `Queries.CancelPath(request)` | `queries.path` | ends a request of the calling mod as `Cancelled` |
| `Queries.CanReach(request, cancellationToken)` | `queries.reachability` | the same search, asked only whether it arrives; repeated questions without a cancellable token share one search in a step |

**Walking a route.** Nothing here walks for you. `mods/samples/NpcSample/PathWalker.cs` shows the whole loop for a
creature with a brain ([npc-blocks.md](../modding/npc-blocks.md)): ask `FindPath` with the creature as its own anchor,
keep the copied points, give them to `NpcControl.MoveTo` one after another, and treat the route as out of date when
the goal moved, when it is some seconds old or when the creature is no longer near it. On `Ok = false`, or where
`queries.path` is off, it stands still and asks again a few seconds later; it never walks straight at the goal
instead. In game: `/npcsample walker`, `/npcsample walkto`.

**The anchor.** A request names an entity the game's query is made for. It is not moved, and it need not be what
will walk. It must carry the game's spawn marker (SpawnTime): entities the game or `Spawn` put into the world have it,
saved entities, items and players may not (`OwnerIdentityUnavailable`). For those, spawn a helper pickup
(`Base_LootPickup_Generic_Gravity`) at the start, use it as the anchor and destroy it afterwards. If the anchor goes
while the request waits, the request ends `OwnerGone`.

**What a result says.**

| `Status` | `Ok` | Meaning |
|---|---|---|
| `Found` | yes | a walking route whose last point is at the target (within 1.5 m across, 3 m up or down) |
| `Partial` | yes | a walking route that ends elsewhere (`ReachesTarget` is false) |
| `NoPath`, `NoStartNode`, `NoTargetNode`, `IterationLimit`, `OutOfMemory` | no | the game's own answers; `Reason` has its word |
| `NotLoadedOrUnknown` | no | the game gave no answer it stands behind: load the area (`Build.Load`) and ask again |
| `UnsupportedTraversal` | no | the route needs a jump, a door or swimming; its points are given for diagnosis only |
| `QueueFull`, `OwnerIdentityUnavailable`, `OutOfGrid` | no | refused at once: the ticket is `Ok = false` and its task is complete |
| `Cancelled`, `OwnerGone`, `TimedOut`, `WorldClosed`, `OwnerRetired`, `Refused`, `Truncated`, `MalformedResult` | no | how else a request ends |

`CanReach` is `Ok` with `Reachable = true` for `Found`, `Ok` with `Reachable = false` for `Partial` and `NoPath`, and
not `Ok` for everything else: "not known" is not "no".

**Limits.** The native 8-per-owner/32-global and 8-creates-per-step policies are removed (0.2.0-dev.32.23, mod API 0.2.47).
The unchanged managed wrapper still normalizes requests to 200 m, 16 m clearance and 65535 iterations. Its legacy
polling contract retains a 4096-point TRUNCATED answer, rather than treating a long result as a broken service;
extended native consumers can read the whole route. The space a route needs is `HorizontalSpace` and `VerticalSpace`, in metres as the game's
query takes them (0.5 and 2 by default). `PathQueryChangedEvent` follows each request (`Created -> Queued`,
`Queued -> Searching`, its end); the event of the end is posted before the task completes. World close completes tasks
immediately and defers its event to a later tick; retiring code receives no further events.

A route is geometry at one moment: the world may change before a creature has walked it, and `NpcControl.MoveTo` is
a straight step, not a follower.

`queries.path` and `queries.reachability` are on for servers and worlds you host since 0.2.0-dev.29.
Their behavior in a hosted game is unconfirmed; guided check `02-queries.path-hosted` remains to be played.

In unit tests: `kiln.Queries.Paths = request => FakePathAnswer.NoPath;` (or `Route(...)`), `PathSteps`,
`PathRequests`, `WithoutSpawnTime(entity)`. An anchor made with `kiln.Entities.Create` needs an 8-byte `SpawnTime`
component (`kiln.Entities.SetBytes(anchor, "SpawnTime", BitConverter.GetBytes(1ul))`), just as the native service requires.

## Water (since 0.2.0-dev.32.14)

The server's water simulation, read only: is this point under water, and how deep is it there?

| Member | Answers |
|---|---|
| `Queries.WaterAt(at)` | whether `at` is under the water's surface (one in-water test) |
| `Queries.WaterDepth(at, maxRise = 4)` | whether `at` is under water and how far the water reaches above it, looked up to `maxRise` metres (nonnegative and within the game coordinate range) |
| `Queries.WaterArea(center, halfExtent, spacing, maxRise = 0)` | the same over a square grid round `center` at the centre's height, row by row along X then Z, as many points as one .NET array can hold; it stops at the first refusal and keeps the points read before it |

The answer is a `WaterReading`: `Wet`, `SurfaceFound` and `Depth` (metres from the point up to the surface, about 2 cm
steps: 0.25 m steps, the last one halved four times). `SurfaceFound` false with `Wet` and a rise means the water goes
on above the rise (`Depth` is the rise). `Depth` is 0 when dry or with no rise. The old `MaxWaterRise` and `MaxWaterPoints` constants are obsolete and no longer enforced. There is **no flow**: nothing in the code
Kiln follows reads the water's direction or speed, so Kiln reports none.

`Ok = false` says why nothing is known, and nothing was asked of the game:

| Reason | Meaning |
|---|---|
| `WorldNotReady` | no server world, or the game has not updated its water yet in this world |
| `OtherThread` | the game updates its water on another thread than the tick thread, so a read could race it (kiln.log says so once). The water is read only on the thread the game updates it on, between two updates |
| `BudgetExceeded` | no longer answered since 0.2.0-dev.32.17: Kiln counts no in-water tests a step (before, every mod shared 4,096 a server step). Kept here for mods that also run on an older Kiln: ask next step |
| `FrameBudget` | the mod's strict frame-read budget (the Gate, [gate.md](gate.md)) is spent |

Bad numbers (not finite, past 2^31 m, a rise out of range, a spacing of 0 or a grid that cannot fit one .NET array) throw
`ArgumentException`; off the tick thread, or inside a world program, a wrap stage or a game system hook (as for the
rays), `InvalidOperationException`; with `queries.water` off, `KilnUnavailableException("queries.water")`. Guard with
`Queries.WaterAvailable`. Server only, as the rest of kiln.queries.

**How.** kiln.queries hooks the GameServer's update as an observer (arguments, result and flow are the game's) to learn
the server and the thread its water updates on, and calls the game's own in-water test on the server's water resource
between updates. A fault in a read turns `queries.water` off for the process. The sites are Town Portals 2.0.4's
(GreeneyeDS / Greeneye0, MIT; its `portal_water.cpp`), found again for Kiln's sigdb
(`sigdb/symbols/server.d/queries-water.json`: `queries/WaterServerUpdate`, `queries/WaterInside`,
`queries/water.server_sim`); the depth search follows its `LevelAt`.

**No dispensers.** Town Portals also pours water: it registers a water dispenser in the simulation and switches it
on and off. Kiln does not offer that, because what its code shows does not make it safe as a general mechanism:

- nothing removes a dispenser: the simulation keeps a registered one (switched off) until the world unloads, so a
  mod's water could not be released on unload, and the simulation's fixed table of dispensers could fill up;
- a dispenser is keyed by an entity id, and an id that is registered already is left as it is: a mod's id could take
  over the switch of the game's own dispenser;
- the only kind and strength known are one placed Metal Water Dispenser I's (kind 1, 1024); what other values do is
  not shown;
- switching on fails without a reason given ("outside the simulated area, or it was busy"), and whether poured water is
  saved is not shown.

Since 0.2.0-dev.32.17 Kiln writes water another way: through the game's own Add, Remove and ClearBox
([Water writes](#water-writes-since-020-dev3217)).

**Checked** on a lab server (0.2.0-dev.32.14): the reads ran on the tick thread there (no `OtherThread`), dry points
answered dry, and one step answered 4,096 in-water tests (about 0.2 µs each) and refused the rest with
`BudgetExceeded` (that step budget is gone since 0.2.0-dev.32.17). **Not checked:** a wet answer, the depth and the surface (the lab world had no water near its spawn),
and a hosted game, where the game's update may run on another thread ([evidence](../../re/world.md#water-kilnqueries-since-020-dev3214)).

## Water writes (since 0.2.0-dev.32.17)

Place and remove the server's water with the game's own water functions, the ones the game uses itself: **Add** (the
Watering Can's pour, a broken barrel's spill), **Remove** (the can's and the pump's fill at open water) and **ClearBox**
(the Flame Altar's "Remove water"). Mods reach them through Kiln.Build's water edits ([build.md](build.md)), which add
the base and zone rules, the wait for chunks that are not loaded, and undo. Kiln.Queries has no public water write;
native plugins can call the table:

| Entry | Does |
|---|---|
| `water_add(owner, &req, &result)` | pours `units` of water at `at` (metres), spread over `radius` metres; `KILN_QUERY_WATER_F_SPHERE` in `flags` spreads it as a sphere. `result.units` is what the game added |
| `water_remove(owner, &req, &result)` | takes up to `units` of water from within `radius` metres of `at`. `result.units` is what the game removed |
| `water_clear_box(owner, &box, &result)` | removes the water inside the box `min`..`max` (metres). `result.min` and `result.max` are the box as cleared: clamped to the simulated area |

**Units.** 256 units fill one 0.5 m cell (0.125 m³): `KILN_QUERY_WATER_UNITS_PER_CELL`. The Watering Can pours half a
cell a pass.

**No caps.** Kiln puts no limit on the radius, the amount or the box, and counts no calls a step: a plugin that asks
for a huge radius or many writes gets them, and the cost is the game's (its fill queue grows with the radius cubed; when
the game runs out of room, Add answers `OutOfMemory`). Kiln checks only what the game's own types need:

- `radius` above 0 and finite as a 32-bit float (the game takes a float);
- `units` at least 1, and for `water_add` at most 2,147,483,647 (the game reports what it added as a signed 32-bit count);
- coordinates finite and within the game's range (2^31 m, its 32.32 fixed point);
- a box's `min` at most its `max` on each axis; any size, clamped to the simulated area (see **How**).

Numbers outside these, a NaN, or a box whose `min` is above its `max` are `KILN_ERR_INVALID_ARGUMENT`.

**When.** As the reads: on the tick thread, between two of the game's updates. Off the tick thread,
`KILN_ERR_WRONG_THREAD`; inside a world program or the game's update, `KILN_ERR_WRONG_THREAD` with the reason
`InsideProgram`; when the game updates its water on another thread than the tick thread, `KILN_ERR_WRONG_THREAD` with
`OtherThread`. With `queries.water_write` off, `KILN_ERR_UNAVAILABLE`.

**Answers.** Otherwise `KILN_OK`, with `status` and `reason`:

| `status` | `reason` | Means |
|---|---|---|
| `KILN_QUERY_WATER_WRITE_DONE` (0) | empty | the game took the call; `units` says how much (an Add can add 0) |
| `..._OUTSIDE` (1) | `Outside` | the point is outside the simulated area (the game's own test), or the box does not meet it |
| `..._NOT_LOADED` (2) | `NotLoaded` | Add: the water there is not active; the game has asked for it, so try again a step later. The game answers the same while its water is not running at all, so stop after a while |
| `..._NO_MEMORY` (3) | `OutOfMemory` | Add: the game's water ran out of room |
| `..._NOT_READY` (4) | `WorldNotReady` | no server world, or the game has not updated its water yet in this world |
| `..._BUDGET` (5) | — | reserved, never answered: Kiln counts no calls a step. The number stays so the codes after it keep theirs |
| `..._FAULT` (6) | `Faulted` | the game's call faulted or answered what Kiln does not know. The water may have changed in part, and `queries.water_write` is off for the process (`kiln.log` says why) |

Remove answers `DONE` with 0 units both where there is no water and where the water is not active (the game then asks
for it): when `Queries.WaterAt` says water is there, a 0 means "try again a step later".

**What the water does then** is the game's: it flows and levels out, drains into soil and sand, boils away on lava, and
stays in stone and building blocks. Outside bases, lakes keep their level, so water taken from a lake comes back. The
game saves water only inside its save records (bases, and the regions Kiln.Build adds); anywhere else the world's own
water is back after a restart. The server sends changed water to the players itself.

**How.** The observer of the server's update that the reads use gives the thread and the simulation. The sites are in
`sigdb/symbols/server.d/water-write.json`: `queries/WaterAdd`, `WaterRemove`, `WaterClearBox`, `WaterInArea`, its area
test and the cell's size, with the simulation's origin and size captured from the code that reads them, so no offset is
compiled into Kiln. Add and Remove ask the game's own area test first. A box is clamped to the area before ClearBox
gets it, because the game clamps each side of a box only once, and a box wholly past the area would have it walk about
4 billion columns. Every game call is guarded against faults. Resolved on servers 26430253, 27054986 and 27094742 and on
clients 26430625, 27054636, 27063612 and 27093864 (a hosted game; the client uses the same file)
([evidence](../../re/world.md#water-writes-kilnqueries-since-020-dev3217)).

**Checked in a lab** (dedicated server 27054986, through Kiln.Build): Add, Remove and ClearBox read back through
`water` as reported (a large Add on a dry floor stacks in one column and loses some as the pile falls: 20 cells at
0.5 m read back 11.4); a radius under 0.25 m reaches no column (Add and Remove change nothing and answer OK, so Kiln.Build
raises it to 0.25 m); the sphere pour (`KILN_QUERY_WATER_F_SPHERE`) added only 2 or 3 of 10 cells and once left them
unsimulated, so Kiln.Build does not use it. **Not checked:** `NotLoaded` (the dedicated server kept every chunk the lab
reached active) and how soon players see the change.

## The playable area and the shroud (kiln#142 G2)

Two read-only answers of the native table, made for kiln-emf's `ground_at` (EMF's checks of a map teleport's landing,
[emf-parity.md](../emf-parity.md)). No managed member yet.

| Member | Answers |
|---|---|
| `playable_bounds(&result)` | the scene's reset box as the game last set it (`KilnQueryPlayableBounds`): `min` and `max` in metres (box 0: outside its x/z sides the game sends a player back to their altar; `max.y` is its top), the source's two margins as given (not applied to the box), and how many times the game set it in this process. Any thread: a copy |
| `shroud_sample(owner, &request, &result)` | the game's own shroud sampler at a point (`KilnQueryShroudResult`): whether the fog there is loaded, the 18 weights the game classifies a place by (`[0]` no fog, `[1]` to `[16]` fog levels 0 to 15, `[17]` removed fog) and the server world's progress level (a fog level above it is deadly). Tick thread, between steps, as the ray |

Kiln gives the game's numbers: it does not decide whether a box is a sane playable area or what a sample's weights mean
(kiln-emf does, with EMF's rules). `ok = 0` says why nothing is known:

| Reason | Of | Meaning |
|---|---|---|
| `NotSet` | `playable_bounds` | the game has not set its reset box since kiln.queries hooked the setter (a world that loaded before kiln.queries started), or the server world that had it stopped |
| `WorldNotReady` | both | no server world; `shroud_sample` also before the world's first published step |
| `NoFog` | `shroud_sample` | the server world has no `FogQuery`, `FogVoxelMapping` or `ServerProgressSystem` singleton, or no fog world yet; the game is not asked |
| `FrameBudget` | `shroud_sample` | the asking mod's strict frame-read budget is spent (one read a call, as `water`); the game is not asked |

A sample with `loaded = 0` is the game's own answer: the fog there has not loaded yet (the weights are 0); ask again in a
later step. `KILN_ERR_WRONG_THREAD` (reason `InsideProgram` inside a program), `KILN_ERR_INVALID_ARGUMENT` and
`KILN_ERR_UNAVAILABLE` are as for `water`.

**How.** The sites are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.23 `src/core/ground_glue.cpp`), found
again for Kiln's sigdb (`sigdb/symbols/server.d/queries-ground.json`).

- `playable_bounds`: kiln.queries hooks the scene's reset-box setter, `queries/ResetBoundsSet(manager, source)`, as an
  observer (arguments, result and flow are the game's). After the game's own set it copies box 0 from the source,
  `keen::SceneResetPlayersOutOfBounds`, at the fields kiln.types names on this build (`worldMin`, `worldMax`,
  `marginHorizontal`, `marginVertical`; `keen::WorldPosition`'s `x`, `y`, `z`), once they agree with where the setter's
  own code reads its two positions (`queries/bounds.world_min`, `queries/bounds.world_max`). The setter empties the
  manager's list, adds box 0 from `worldMin`/`worldMax`, then one box for each of the source's marked `playableAreas`:
  those further boxes, the margins' use and which realm or world the setter served are not read. EMF reads the same
  box 0 from the manager's list (+0xB0) after the set; Kiln reads it from the reflected source, so no field of the
  manager is needed. The copy is forgotten when the server world stops.
- `shroud_sample`: the game's `queries/FogSample(answer, FogQuery*, const i64 position[3])` on the server world's
  `FogQuery` singleton, called on the tick thread between steps, as the voxel ray. Before it asks, kiln.queries checks
  the query at the offsets FogSample itself reads (`queries/fog.world`, `queries/fog.mapping`, captured by
  `@queries/FogSample.query`): a fog world is there, and the mapping is the world's `FogVoxelMapping` singleton. The
  answer's not-loaded byte (+0) and its 18 weights (`queries/fog.weights` to the qword at `queries/fog.out_tail`) are
  pinned by `@queries/FogSample.unloaded`, the game's own "not loaded" answer. The progress level is
  `keen::ecs::ServerProgressSystem.progressLevel` from kiln.types. A fault, or a query whose mapping is not the
  world's, turns `queries.shroud` off for the process.

**Checked** (static, on the game's 2026-12-02 update: server 27094742, client 27093864): every pattern matches once
and the captures are as above (`native/services/queries/tests/ground_sigdb_test.py`); breaking any one turns off only
its own feature; the setter's reads of its source agree with the reflection of both exes (worldMin +8, worldMax +32 of
the 64-byte `keen::SceneResetPlayersOutOfBounds`); FogSample's not-loaded answer writes 18 weights from +8 (the
disassembly). The service over fake game leaves: `native/services/queries/tests/ground_test.cpp` (`run.sh`).
**Not checked:** a game run of either (no lab, no hosted game, no dedicated server): that the setter runs after
kiln.queries' hook goes in, that box 0 is the area the game resets players from, the sampler called on the tick thread
between steps, and the weights against a place whose shroud is known; and the older recorded builds (their exes were
not at hand), on which the features stay off until `ground_sigdb_test.py` has run there and their build records list
`queries-ground`.

## Crops

`Crops.Of(entity)` says whether an entity is a **planted** crop's growth stage, the **crop** itself, or neither. A wild
plant (a `Scatter_Loot_*` cattail the world made) and the stage of a cattail a player planted can have the same template and
the same name; what tells them apart is what the game gives the planted one when it spawns it. Server world, tick thread,
read only; nothing is hooked and nothing is stored.

```csharp
// Perennial Crops style: the game's plants keep their template ids, and only a planted crop is treated differently.
if (!Capabilities.Is(Crops.Capability)) return;     // a joined client, or a build without the game's growth data
Events.On<LootEvent>(e =>
{
    var plant = Crops.Of(e.Host);                   // the stage a player harvests, or a wild plant of the same template
    if (plant.Part != CropPart.Stage || !plant.IsLastStage) return;   // wild, not a plant, still growing, or not known: the game's way
    Regrow(plant.Crop);                             // per-crop data goes on the root (Crop): it keeps its id for the session, the stage does not
});
Events.On<CropStageEvent>(e =>
{
    if (e.Cause == CropStageCause.Appeared) Track(e.Crop, e.StageLevel);    // also how a new session learns of its crops
});
```

**What a planted crop is.** The game keeps one entity for the crop, the **root** (`T1_Plant_Growth_Cattails`, with
the game's `Growth` and `Upgrade` template parts), and spawns a second one for what players see and harvest, the **stage**.
When the crop grows, the game spawns the next stage; the root names the current one (`DynamicUpgrade.entityId`) and links
the stage back to itself (`DespawnLink`, `OwnerRelationship`, the spawn's parent). The stage is a new entity every time;
the root keeps its id while the game runs. Across a restart, **by the game's code as read, not yet seen in a lab**
(docs/re/spawn.md): the stage is not saved, the root is, and after a load the game spawns the root's stage again under a new
id. A restart gives every entity a new id, so data that must outlive one goes in `EntityData` on the root, as for any saved
entity. So:

- **Key your per-crop data on the root** (`CropResult.Crop`, `CropStageEvent.Crop`), never on the stage.
- A stage you remembered is gone after the next growth step and after every load: ask `Crops.Of` again, or take the new
  stage from `CropStageEvent`.

Kiln decides by the game's component and field names only (found in the build's type table, `kiln.types`); no offset,
template id or number of the game's is written into Kiln. An entity is a **stage** when it links back to a root whose
template has `Growth` and that root names it, whichever of the three links says so. If a game update drops those links,
the roots' own stage names still tell (one pass over them, once per step), and `kiln.log` notes that once.

**`Crops.Of`** returns a `CropResult`:

| Member | Says |
|---|---|
| `Part` | `Stage` (a planted crop's current stage), `Crop` (its root), `None` (neither: a wild plant, anything else) or `Unknown` (Kiln could not tell) |
| `Ok`, `IsPlanted` | `Ok` is false only for `Unknown`; `IsPlanted` is true for a `Stage` and a `Crop` |
| `Reason` | for `Unknown` only: `EntityGone` (no such entity now) or `Unreadable` (its growth data is there and Kiln cannot read it as the type table says) |
| `Crop`, `Stage` | the root and its current stage (none when the game has not spawned it yet, as just after a load); set for a `Stage` and a `Crop` |
| `StageLevel`, `StageIndex`, `StageCount`, `IsLastStage` | the stage's level (a cattail's six stages are levels 1 to 6) and its place among the crop's stages, from the root's template: `StageIndex` is -1 and `StageCount` 0 when Kiln cannot read that, and `IsLastStage` is then false |
| `CropTemplate`, `CropTemplateName`, `StageTemplate`, `StageTemplateName` | the templates of the root and the stage, when known |
| `DisplayName`, `DisplayNameSource` | what players see for the entity asked about (the stage for a `Stage`, the root for a `Crop`), never null or empty |

**Unknown is not wild.** `Crops.IsPlanted(entity)` returns `true`, `false` or `null`: `null` is `Unknown`. A mod must not
treat a plant Kiln could not read as a wild one; leave it alone (or ask again next step). The flame altar's level models use the
same game program as the crops and link back to their root too, but that root has no `Growth`, so they are `None`.

**`Crops.All(near, radius)`** lists every planted crop (`Part` `Crop`, with its current stage). With a point, nearest
first and `radius` (0: no limit) in metres, leaving out a crop with no position; without one, by entity id. It shares the one
pass over the crops that every `Crops.Of` of the step shares, so asking again in the same step costs no second pass.

**`CropStageEvent`** is posted when a planted crop's stage appears, in the step after the game spawned it, on the tick thread:
`Crop`, `Stage`, `StageLevel`, `StageIndex`, `StageCount`, `IsLastStage`, `DisplayName`, `Info` (the `CropResult`) and `Cause`.

| `Cause` | Means |
|---|---|
| `Appeared` | the first stage Kiln saw of this crop in this world: it was just planted, or it was already growing when the first handler subscribed or the world was loaded (every live crop is reported once then; a game that hosts and loads a world again reports its crops again) |
| `Grew` | the stage's level is higher than the one before |
| `Respawned` | the same level or a lower one, with a new entity: a mod or a command set the crop back, for example |

The event is not cancelable. Several changes of one crop within one step raise one event, for the stage that is there when
Kiln looks. An entity filter (`EventFilter.ForEntity`) matches the crop or the stage. It is **demand-driven**: while no
handler subscribes, no step reads anything and nothing is kept; the first subscription starts the watch (and reports the
live crops), the last handler to leave stops it. While it runs, Kiln walks the world's entities for new growth roots once every
8 steps (about a third of a second; the walk is the costly part, as it is for doors) and reads each crop it follows once a step:
a crop that grows or is made again is seen in the next step, a crop just planted within about a third of a second. Subscribing
while `queries.crops` is off throws `KilnUnavailableException`.

**Server world only.** The growth data lives in the server world: a dedicated server, or the world of a game that hosts.
A game joined to a server has none of its own, so `queries.crops` is off there (`WrongSide`), `Crops.Of`, `IsPlanted` and
`All` throw `KilnUnavailableException` naming it, and a mod guards with `Capabilities.Is(Crops.Capability)`. The row is also
off when the build's type table lacks one of the required names in the table below (`SymbolMissing`; the two back-link
fields are optional), or kiln.world is older than 0.2.0-dev.32.9 (it reads no template values).

| Needs | From |
|---|---|
| `DynamicUpgrade.entityId`, `DynamicUpgrade.spawnedLevel` | `kiln.types`; both required |
| `DespawnLink.parentEntityId`, `OwnerRelationship.ownerEntityId` | `kiln.types`; each optional: without one, the other links and the roots' own names still decide |
| the template component `Growth` | the type in `kiln.types` (required: kiln.world reads a template component only by a type it has) and `kiln.world`'s template reads: tells a crop's root from the flame altar's |
| template names, `DisplayName`s; the order of the stages | `kiln.spawn`; `kiln.assets` (optional: without them the names are made from the ids and `StageIndex` is -1) |

`Harvesting.TargetOf(...).Planted` uses the same answer. Given the crop it resolves to the crop's stage and is `true`; given the
stage itself it is `true` for a planted crop's stage (it was `false` before, whatever the stage was) and `false` for a wild node,
and also when `queries.crops` is off and Kiln cannot tell.

**In unit tests** the test kit has no growing plants and reads no template values: the row is off, and a mod guards as above.
Make a `CropResult` (`new CropResult(entity, CropPart.Stage, null) { Crop = root, Stage = stage, StageLevel = 3 }`) and a
`CropStageEvent` (`new CropStageEvent(result, CropStageCause.Grew)`) to call your handler.

## What the hit does not say

No surface normal, no cell coordinate, no entity. The position lies a hair before the voxel's face
(`3025.999` for a wall that starts at `3026.0`): do not derive the cell from it by rounding.

## Capabilities

| Row | Says |
|---|---|
| `kiln.queries` | the service's table is here |
| `queries.voxel_ray` | the game's voxel ray resolved on this build (a sigdb feature). Turned off for the process if the ray ever faults or the game's data does not look as this build's should |
| `queries.ground`, `queries.line_of_sight` | built on the ray; off with it |
| `queries.overlap_origins` | entity origins, from `kiln.world` |
| `queries.doors` | `Doors.State` and `SeeDoors` (since 0.2.0-dev.32.12): needs `kiln.world`, `world.entities`, `world.find`, and `ServerToggleState.state` in `kiln.types`; not the ray |
| `queries.crops` | `Crops` and `CropStageEvent`: needs `kiln.world` (with template reads), `world.entities`, `world.find`, and `DynamicUpgrade.entityId`, `spawnedLevel` and `Growth` in `kiln.types`; off on a game joined to a server; not the ray |
| `queries.water` | the water questions (since 0.2.0-dev.32.14): the game's in-water test and the server's update resolved on this build (a sigdb feature); off for the process if a read faults |
| `queries.water_write` | the water writes (since 0.2.0-dev.32.17): the game's Add, Remove, ClearBox, area test and the server's update resolved on this build (a sigdb feature); off for the process after a fault or an answer Kiln does not know |
| `queries.playable_bounds` | `playable_bounds` (kiln#142 G2): the reset-box setter and its captures resolved on this build (a sigdb feature), kiln.types' `keen::SceneResetPlayersOutOfBounds` agreeing with them, and the setter's observer hook in; off for the process if reading a source faults |
| `queries.shroud` | `shroud_sample` (kiln#142 G2): the game's FogSample and its captures resolved on this build (a sigdb feature) and `keen::ecs::ServerProgressSystem.progressLevel` in kiln.types; off for the process after a fault, or a FogQuery whose mapping is not the world's |

All four rows above are on for servers and worlds you host since 0.2.0-dev.29.
Guided check `01-queries.voxel-ray-hosted` has not confirmed them in a real game; no preview setting is needed
([caps.md](caps.md#the-client-gate-dev28)).

## Unit tests

The test kit fakes `kiln.queries` (`KilnHarness.Queries`): a test scripts what a voxel ray answers
(`kiln.Queries.Voxels = ray => FakeVoxelAnswer.Hit(...)`, `Clear` or `Refused("NotLoaded")`), sets the step's ray
budget (`MaxRaysPerStep`) and reads the rays that were asked (`Rays`). Overlaps read the harness's fake world. There
are no voxels offline: a test says what the game would answer, it does not find it out. Without a `Voxels` script the
ray capability is unavailable; use `ray => FakeVoxelAnswer.Clear` when a test needs a loaded, clear segment.

## Native table

`native/core/abi/services/kiln_queries.h`: `ray_voxels`, `entities`, and the path queue (`path_submit`, `path_cancel`,
`path_poll`, `path_retire`): owner-scoped, pulled by the caller, with no callback into caller code.
Since 0.2.0-dev.32.14 also `water(owner, &req, &result)` (`KilnQueryWaterRequest`, `KilnQueryWaterResult`), appended
after `entities_by`: use it only when `header.size` covers it. `KILN_ERR_WRONG_THREAD` with the reason `InsideProgram`
inside a program; refusals are `KILN_OK` with `ok = 0` and the reasons above.
Since 0.2.0-dev.32.17 also `water_add`, `water_remove` (`KilnQueryWaterWriteRequest`) and `water_clear_box`
(`KilnQueryWaterBoxRequest`), each with a `KilnQueryWaterWriteResult`, appended after `water`: use them only when
`header.size` covers them (104 bytes) ([Water writes](#water-writes-since-020-dev3217)).
For kiln#142 G2 also `playable_bounds` (`KilnQueryPlayableBounds`) and `shroud_sample` (`KilnQueryShroudRequest`,
`KilnQueryShroudResult`), appended after `door_release_owner`: use them only when `header.size` covers them (176 bytes)
([The playable area and the shroud](#the-playable-area-and-the-shroud-kiln142-g2)).


### Extended native paths (0.2.0-dev.32.23, mod API 0.2.47)

`KilnQueriesApi.path_submit_ex(owner, request, admission)` and `path_poll_ex(owner, update, plan, steps, capacity,
needed)` are appended after the water writes, before the door slots (table size 160 bytes). Check `header.size` against
`offsetof(KilnQueriesApi, path_poll_ex) + sizeof(api->path_poll_ex)`, initialize every output
`size`, and use the same owner-scoped `path_cancel`/`path_retire` functions. Submission is on the server tick thread,
between steps; polling is any-thread, one consumer per owner. `BUFFER_TOO_SMALL` reports the needed step count
without consuming the head update. Do not mix legacy and extended consumers on one owner's FIFO.

The request adds WALK/JUMP_UP/JUMP_DOWN/JUMP_ACROSS/DOOR/SWIM bits, jump limits, an optional creature `as_entity`
and calm/Guard `as_state`, a caller-selected `timeout_ms` (zero: none), and explicit closed-door exclusion.
Admission and updates include the **used** profile (move bits, jumps, half-metre clearance and never-empty display
name); steps carry the game's traversal kind, per-point door ID where available, and a readable display name.
Guard needs an enemy template; absent/mismatched reflection refuses with a reason rather than planning as an
ordinary walker. Profiles use runtime-reflected PathWalker, PathFinder and behavior fields, not public game layouts.

The native queue no longer imposes the former 200 m distance, 16 m clearance, 4096-point, 32-global/8-owner,
8-creates-per-step or implicit-deadline policies. The old poll slot alone retains its existing 4096-point
TRUNCATED projection for legacy consumers; `path_poll_ex` reads the unrestricted stored route, including a route
submitted through the old slot. Engine coordinate/record formats,
available memory, loaded grid and the caller's iteration bound still apply. The old constants remain for source
compatibility. The existing managed `Queries` wrapper is unchanged; its own normalization still applies.
`ANCHOR_EXISTENCE` explicitly opts into entity-ID existence when SpawnTime is absent (ID reuse cannot then be
distinguished). `CREATE_ONCE` makes a full game command buffer terminal instead of retrying it. Ordinary requests
retain stamped-identity checks and command-buffer retry.

This uses the existing `queries.path` sigdb feature and exact recognized query/result schemas. Host tests cover
both captured result layouts, shifted profile fields, Guard costs/moves, float height differences and door results.
No Windows/game execution is claimed here; merged-branch realexe/fptool and gameplay checks remain the integration
checks. A managed counterpart needs PathPump/result ownership and cancellation changes rather than a thin wrapper;
it is follow-up work, not a newly exposed C# API in this change.

## Native directional door control (0.2.0-dev.32.23, mod API 0.2.47)

The native table appends `door_bind`, `door_state`, `door_set`, `door_lock` and `door_release_owner` after the existing
extended path slots (120-byte prefix, new total 160 bytes). Check `header.size` against
`offsetof(KilnQueriesApi, door_release_owner) + sizeof(api->door_release_owner)` before using the full door family.
`door_state` returns current OPEN/CLOSED, swing side, logic/held flags, place
and a never-empty display name, through reflected fields. `door_set` queues an open/close for the next door program;
side 0 defaults to back, 1 front, 2 back. Logic-driven and already-so requests refuse. No synthetic engine event or sound.

State/set/lock are server tick-thread only, outside programs. Bind/release are any-thread bookkeeping. Bind a stable,
control-free UTF-8 namespace to the live owner at load; another live owner cannot take it. A lock holds the state and
disables the E prompt, reasserted through declared tracked write slots in `kiln_queries_doors`. A set updates held state.
Multiple owners compose: unlocking removes only the caller's hold and the original prompt value is restored after the
last active holder ends. Releasing/revoking an owner prevents new writes and restores its prompt holds on the next pass.
It retains the saved namespace's locks so binding that namespace on a later load restores them. There is no listener,
owner, order or lock-count cap. World closure discards queued mutations; entity-id reuse at another place never inherits one.

Capability `queries.door_control` requires the reflected ServerToggleState.state/lastChange, DirectionalInteraction.state,
InteractionOfferRuntime.isDisabled, LogicGraphNodeConnected.writerGraphId and qualified CurrentTransform.transform.position.
The lookup follows struct bases (`state`/`lastChange` belong to ToggleState), keeping the derived component's size.
A refused/faulted native program disables the capability. `queries.door_persistence` also needs the saves world GUID
and a readable/writable sidecar. The first asynchronous load must finish before mutations; callers may retry UNAVAILABLE.
Disk I/O is serialized on a service-owned worker; it never reads game memory. Results carry the server-session stamp,
so an old load cannot arm the next session and a failed read or write cannot disable locks in another world.
The worker drains at service shutdown.

Locks persist by namespace, world GUID and place in `<config>/kiln.doors/<GUID>.txt` (UTF-8, versioned, staged replacement
with a backup), rather than by transient entity id. Live operations use the bound door id; only an unbound place picks the first
eligible door within 0.5 m. Streamed-out or
broken places remain pending; a replacement at that place inherits the lock. Existing EMF slot-sidecar files are not
imported. These are explicit differences from EMF's nearest matching and near-player broken-door forgetting.

Host fixtures cover tracked writes, queued-state refusal, holds, composition, logic refusal/unlock, streaming, namespace
isolation, neighboring live doors, sidecar reload and failed/stale session isolation (52 native / 23 EMF checks). Game collision/path changes, real
save timing and multiplayer remain unverified. Existing managed read-only `Doors.State` is unchanged; the new mutable
managed counterpart needs owner/namespace lifecycle integration and remains follow-up.
