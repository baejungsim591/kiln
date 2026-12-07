# kiln.abilities

Scripted abilities, per-cast tweaks of the game's own spells and attacks, Kiln natives for Impact programs, runtime
registration of new Impact programs, and playing the game's action sequences on any actor. Evidence:
[docs/re/abilities.md](../../re/abilities.md). Tools side of programs:
[docs/kiln/modding/impact.md](../modding/impact.md) (`tools/impact`).

| Layer | Path |
|---|---|
| C table | `native/core/abi/services/kiln_abilities.h` (`kiln.abilities` v1) |
| Native | `native/services/abilities/` → `kiln/services/kiln-abilities.dll` |
| Symbols | `sigdb/symbols/server.d/abilities.json` (features `abilities.natives`, `.programs`, `.instances`, `.attributes`, `.sequences`); resolves unchanged on the client (no `client.d` overlay needed) |
| Managed | `managed/services/Kiln.Abilities/` → `kiln/host/Kiln.Abilities.dll` (static class `Kiln.Abilities` + events) |
| Test | `mods/tests/abilities-test/` (83 PASS and one known FAIL, the bow shot, which `PlaySequence` refuses because its event consumes the used item; player-free; on a client, or with `kiln/data/abilities-test/session-only`, it only registers the `/abt` session commands) |
| Item use | `Abilities.UseItem` (0.2.0-dev.30.3): `native/services/abilities/item_use.h`, tests `native/services/abilities/tests/item_use_test.cpp`, `managed/tests/Kiln.Abilities.Tests/ItemUseTests.cs`, lab steps in `mods/tests/playerstate-test` |
| Sample | `mods/samples/FireNova/` (side both: a keybind ability + a per-cast tweak of the game's Fireball) |

Since 0.2.0-dev.32.16, sequence-state reads and held-sequence actor writes resolve their field paths through
`kiln.types`. A missing playback field refuses only the hold flag, not ordinary sequence triggers or other abilities.
A missing runtime call-index field refuses only the state read: the hold does not read that field. Kiln logs the
specific part that is unavailable instead of using compiled actor offsets. The resource event parser is unchanged.

## What the game does (one paragraph)
Every spell, weapon attack, perk, buff and enemy attack is data plus one VM: an **action sequence** (timed events:
animation state, VFX/SFX, SpawnImpact/SpawnEntity, PayUsageCost, ability locks) spawns entities from **templates**
whose `ecs::Impact` component runs an **Impact program** (u32 bytecode, 30 opcodes) that calls **natives**
(applyDamage, applyBuff, spawnEntity, ... 107 of them). Programs read **config values** (Damage, AttackMod, NoiseRange,
SpawnTemplate, BuffType, ...) that the game copies into a new instance from the template, the sequence event, the
used item, the buff or the skill node. All of it runs on the server; clients only see the results (entities by
template GUID, hits, buffs, replicated sequence ids). So everything below works with **vanilla clients**, except the
key binding of a scripted ability, which needs Kiln and the mod on the caster's client (chat commands and server-side
triggers do not).

## C# quick start

Reference it like every service: `<ProjectReference Include=".../managed/services/Kiln.Abilities/Kiln.Abilities.csproj"
Private="false" ExcludeAssets="runtime" />`. Everything runs on the tick thread unless a section says "job thread".

```csharp
using Kiln;

// 1. A scripted ability (a side "both" mod registers it on both sides; the server casts, a Kiln client binds G)
Abilities.Register(new AbilityDefinition
{
    Id = "firenova:fire-nova", DisplayName = "Fire Nova", DefaultKey = "G", ChatCommand = "nova",
    Cost = AbilityCost.OfMana(40), Cooldown = TimeSpan.FromSeconds(5), CastTime = TimeSpan.FromSeconds(0.5),
    Targeting = AbilityTargeting.Self,            // Self | Forward (Range m ahead) | NearestEnemy (within Range)
    CastSequence = null,                          // optional: an ActorSequenceResource GUID the caster plays
    OnCast = async cast =>                        // server, tick thread
    {
        // root = caster; a Kiln impact has no used item, so give it its own damage (else it hits for 0)
        await cast.Impact("Explosion_Player_Spell_Fireball_1", cast.CasterPosition,
            new ImpactConfigs { ["Damage1"] = DamageSetup.FireOnly(10f) });
        await cast.At(TimeSpan.FromSeconds(0.3));                                          // timed effects
        await cast.Impact("Explosion_Player_Spell_Fireball_1", cast.Position,
            new ImpactConfigs { ["AttackMod"] = 1.5f, ["NoiseRange"] = 40f });              // chosen configs
    },
});
CastResult r = Abilities.Cast(npcOrPlayer, "firenova:fire-nova");   // server-side trigger (any actor with the cost)

// 2. A per-cast tweak of the game's own Fireball (before the explosion's first run)
Abilities.HoldPrograms(0x7a120ee8);               // only this program waits for the handlers (see "holds")
[Subscribe] void OnImpact(ImpactStartingEvent e)
{
    if (e.RootIsPlayer && e.TemplateName?.StartsWith("Explosion_Player_Spell_Fireball") == true && IsNight())
        e.Scale("AttackMod", 2f);                 // or e.Set("NoiseRange", 40f), e.Cancel()
}

// 3. Run existing impacts and programs with chosen configs, bound to a caster
EntityId boom = await Abilities.RunImpact("Explosion_Player_Spell_Fireball_1", pos,
    new ImpactOptions { Root = caster, Configs = new() { ["Damage1"] = DamageSetup.IceOnly(1f) } });
EntityId p = await Abilities.RunProgram(myProgramGuid, pos, new ImpactOptions { Root = caster });

// 4. Play an existing action sequence (animation + its own timed impacts) on a player, NPC or creature
Abilities.PlaySequence(vukah, new Guid("a837f190-d163-4ef5-a48e-3ea7caac7296"));   // the Vukah's melee swing
Abilities.PlaySequence(player, new Guid("13fd798d-033a-494b-95e8-76fe817202b5"), SequenceOptions.Queue);  // the Greet emote
Abilities.PlaySequence(player, new Guid("deff43ba-530a-4bee-be84-9b3c781e9556"));  // a staff cast: input states held

// 5. A Kiln native for Impact programs (ECALL "mymod.Chill" from a program; see the contract below)
Abilities.Natives.Register("Chill", argc: 2, call =>
{
    var target = call.GetEntity(1); var seconds = call.GetFloat(0);
    Combat.Damage(target, (int)(seconds * 3), call.Impact.Root);
    return 1;                                    // the value the ECALL pushes (the program gets it one step later)
});

// 6. Observe (one step late) and wrap (synchronous, job thread) the game's natives
[Subscribe] void OnHit(ImpactDamageEvent e) => Log.Info($"{e.Attacker} -> {e.Target} AttackMod {e.AttackMod} {e.Damage}");
Abilities.OnDamage((ref DamageCall c) => { if (c.Attacker.IsPlayer && c.Target == boss) c.AttackMod *= 0.5f; });

// 7. Buffs through the game's applyBuff (a BuffType GUID), resources and programs
await Abilities.ApplyBuff(target, new Guid("be0e7626-e95f-4a14-844a-2af52501698e"), TimeSpan.FromSeconds(6), caster);
int? mana = Abilities.Attributes.Get(player, AbilityResource.Mana);        // Health, Mana, Stamina, SpecialAbility
Abilities.Attributes.Add(player, AbilityResource.Stamina, -10);
uint id = Abilities.Programs.Register(File.ReadAllBytes("my.kimp.bin"));   // usually: kiln.assets resources (below)
```

## Resolved critical-hit attributes

Since 0.2.0-dev.32.2, `Abilities.Crit(entity)` reads a `CritStats` snapshot of the caster's resolved attributes, including
active gear, talents and buffs. It returns null if any of the seven reads fails. The read is **tick thread only**;
`ChanceFor` and `FactorFor` are pure calculations on the snapshot.

| Value | Meaning |
|---|---|
| `Chance` | Generic critical chance, already clamped by the game to its maximum before the adders |
| `MeleeAdder`, `RangedAdder`, `MagicAdder` | Additional chance for each selected attack category; categories are independent |
| `VsSoakedAdder` | Additional chance against a soaked target |
| `DamageMod` | Generic raw critical factor |
| `DamageModVsSoaked` | Additional raw critical factor against a soaked target |

`ChanceFor(melee, ranged, magic, soaked)` returns `Chance + (soaked ? VsSoakedAdder : 0) + (melee ? MeleeAdder : 0) +
(ranged ? RangedAdder : 0) + (magic ? MagicAdder : 0)`, **without clamping**. The float additions run in that order, the
game's (since 0.2.0-dev.32.25; before, the soaked adder came last, which could differ from the game by one rounding step). For an eligible hit the roll succeeds when
`chance >= roll`: 1 or more always passes, negative never passes, and zero passes only on a zero roll. This does not
override a hit's own critical-hit eligibility, and a successful roll need not produce a damaging critical hit.

`FactorFor(soaked)` returns `DamageMod + (soaked ? DamageModVsSoaked : 0)`. This is the game's **raw critical factor**:
a critical hit adds `(factor - 1) * reference damage`. It is **not a multiplier of the final hit**, which can include
other additive bonuses.

For other float-valued attributes, `Abilities.Attributes.GetFloat(entity, component, attribute)` reads the same slot as
`Abilities.Attributes.Get`, reinterpreting its four bytes as a float rather than returning the integer bit pattern.
It is tick thread only and returns null on a failed read. Use `Get` for attributes the game stores as integers.

## Scripted abilities
`Abilities.Register(AbilityDefinition)` returns an `AbilityHandle` (Dispose to remove; also on mod unload).

| Field | Meaning |
|---|---|
| `Id` | `"<modid>:<name>"`, the same on both sides |
| `DefaultKey` | client key ("G", "Shift+F"); the player remaps it in the Kiln menu's Keys tab. Null = no key |
| `ChatCommand` | a chat command that casts it (`/nova`); `/cast <id>` always works. Vanilla players can use both |
| `Cost` | `AbilityCost(Mana, Stamina, Special)` attribute points, checked then paid when the cast starts |
| `Cooldown` | Kiln's own, per caster (the game has no player cooldown system) |
| `CastTime` | cast lock: no other Kiln ability for this long (the game's own attacks are not locked) |
| `CastSequence` | optional action sequence the caster plays at cast start (`PlaySequence`) |
| `Targeting`, `Range` | `Self`, `Forward` (a point `Range` m ahead of the caster's body yaw), `NearestEnemy` (refused without one) |
| `PlayersOnly` | keys and commands only for players (default); `Abilities.Cast` from server code works for any actor |
| `CanCast` | extra check: return a refusal reason or null |
| `OnCast` | `Func<AbilityCast, Task>` on the server's tick thread; `cast.At(t)` waits until t after the start |

Cast flow (server): unknown ability → cast lock ("busy casting") → cooldown ("cooldown 3.2 s") → targeting →
`CanCast` → `AbilityCastEvent` (cancelable; `Cost` writable; `Reason`) → cost check ("not enough mana (12/40)") → pay
→ cooldown + lock start → `CastSequence` → `AbilityCastedEvent` → `OnCast` (exceptions go to the mod's log).

The cast lock does not stop the caster from moving. A `CastSequence` holds the character still only if the game's
sequence itself does. In a game client, `GameInput.OnSample` can release `Dodge` and `Jump` for the cast, and
`WasPressed(GameAction.Jump)` can cancel it ([client-game-input.md](client-game-input.md)). Kiln has no way yet to stop
the movement stick, sprint or glide during a cast.

Triggers:
- **Key** (Kiln client with the mod): `KeyBindings` → channel `kiln:abilities` (`CastRequest`, not required for mod
  sync) → the server validates with the sender's player entity → `CastReply` (refusal toast, a HUD cooldown line
  bottom right).
- **Chat**: `/cast <id>` and the ability's `ChatCommand` (Kiln.Chat), players only.
- **Server**: `Abilities.Cast(caster, id)` from any handler (a kill, an interact, a timer, an NPC's turn).

`AbilityCast`: `Caster`, `Target`, `Position`, `CasterPosition`, `CasterYaw`, `Origin`, `At(TimeSpan)`,
`Impact(template, at, configs)` (`RunImpact` with `Root = Caster`), `Damage(target, amount)` (kiln.combat),
`PlaySequence(guid)`. `Abilities.CooldownLeft/ResetCooldown`.

## Per-cast tweaks of the game's own abilities
**`ImpactStartingEvent`** (cancelable): an instance exists with the game's config values and has **not run yet**.
Change its variables (`Set(key, value)`, `SetFloat`, `Scale`, `Instance.Write`) or `Cancel()` (its entity is
destroyed before the first run). Keys: a variable alias or debug name of the program (`"NoiseRange"`, `"Damage1"`,
`"SpawnTemplate_Pre"`), a config id (`"0xa19409b2"`) or an alias of `ImpactConfigIds` (`AttackMod`, `Damage`,
`BuffType`, `Duration`, ...). Values: float, int, bool, `TimeSpan`, `Guid` (template/buff references), `DamageSetup`,
`byte[]`; converted to the variable's type.
- **Holds.** Handlers run on the tick thread, so while anyone subscribes Kiln holds each new instance for one step:
  its first `runImpact` is skipped until the handlers ran in the next Pre (about 41 ms on a dedicated server).
  `Abilities.HoldPrograms(ids)` narrows that to some programs (the union over all mods; no filter = every new
  instance is held). Lab: `held: the instance had not run when the handler saw it (flags 0x1)`, then `after release it
  ran with the handler's value: NoiseRange 33, flags 0x3`. Whether a held projectile or explosion still gets its
  first-step collision events is on the client checklist.
- **Observe only**: `ImpactStartedEvent` (the same moment, no hold), `ImpactEndedEvent`.
- **Natives**: `ImpactNativeEvent` and its typed forms (observe; posted in the next Pre with a copy of the arguments
  taken right after the call): `ImpactDamageEvent` (applyDamage: `Attacker` args[1], `Target` args[2], `Position`,
  `AttackMod` args[6], `Damage` args[14], `Blocked` args[0], `Result`), `ImpactBuffEvent` (`Buff`, `Target`,
  `Duration`), `ImpactSpawnEvent` (`Template`, `Position`, `Spawned`). `Abilities.Natives.Observe("getTransform")`
  adds any other vanilla native.
- **Rewrite or cancel a native call (job thread)**: `Abilities.Natives.Wrap(name, (ref NativeCall c) => …)` runs
  synchronously inside the sim step on the thread that runs the program: read and change argument variables
  (`GetFloat/SetFloat(i)`, `Bytes(i)`), `CallOriginal()`, `Return(v)` / `Cancel()`; the game's native runs after the
  last handler unless one decided. `Abilities.OnDamage((ref DamageCall c) => …)` is the typed applyDamage form
  (`AttackMod` changes this call only: Kiln restores the variable after the hit). Rules: touch only the call; no
  tick-thread API; thread-safe handlers; a throwing handler is logged (3 times) and skipped. On the dedicated server
  the lab saw these calls on the tick thread; a client host may run them on job threads.

Since 0.2.0-dev.32.16, `NativeCall` resolves the `keen::ImpactVariable` stride and named fields once through `kiln.types`. A missing `size` or `offsetInBytes` refuses that argument's byte view (empty, so typed setters write nothing); a missing type field makes `VariableType` return 0. The two readers have separate checks, so losing a data offset does not disable the type read. A warning in `kiln.log` names a missing or invalid layout. No raw access is allowed by this change; the advanced gate still applies to `Bytes`.

## Running impacts, programs and sequences
- `RunImpact(template, position, ImpactOptions)`: spawns the template (DoNotSave, untracked unless `Track`) with
  `ImpactHierarchy {parent, root, -, permission} = Root` and the root's `Faction` (or `Faction`) as spawn components,
  then sets `Configs` as overrides that Kiln writes into the new instance after the game copied its own configs and
  before its first run. Lab: `the game copied the template's config: NoiseRange 25 (template 25, program default
  20)`, `overrides applied before the first run: NoiseRange 40, AttackMod 2.5, PostWaitTime 00:00:00.3000000`,
  `ImpactHierarchy root from the spawn component: 2542`.
- `RunProgram(programGuid, position, options)`: the game's generic impact template (`DefaultImpact`,
  `e97a20a4-4ea2-4767-89ae-c41ff45848c1`) with an `Impact` spawn component for that program. **Pass `Root`** for
  anything a player casts: without it the entity has no ImpactHierarchy and `getRoot` gives 0 (impact-asm saw
  `isEnemy(0, x)` still work with `Faction = 7` [hyp: it falls back to self]).
- `PlaySequence(actor, sequenceGuid, abortCurrent = true)` / `PlaySequence(actor, sequenceGuid, SequenceOptions)` on
  players, NPCs and creatures: the game's own helper (`abilities/TriggerSequence`, 0x369d0) that emotes, death, fall
  damage and 80 other call sites use: it fills `ActorInput.triggerContext` {sequenceRuntimeId {sequence, time, actor,
  callIndex}, trigger 24 ExternalAbortAndOverride (`AbortCurrent`, default) or 22 ExternalTrigger
  (`SequenceOptions.Queue`, the emotes' trigger)}, input type 0x38 as emotes; the actor's sequence system starts it in
  its next step and `NetworkActor` replicates it. Only sequence GUIDs the game has are accepted. Lab, no player: `the
  Vukah's Actor.sequenceRuntimeId is the swing now (0x485a4a65)` and `the swing's SpawnImpact events ran server-side: 2
  instance(s) of program 0c3a7176 (root 2542)`. A sequence also runs its own PayUsageCost and SpawnEntity events (a
  player's Fireball cast pays mana and fires the equipped ammo).
  - **Players**: the earlier "works on NPCs only" was the test sequence: a staff cast is input-gated
    (KeepAlive/Loop events wait for InRangeCombat / InRangeCombatShooting, which a player's held input sets) and ended
    at its first gate, 0.2 s in, before its animation. Emotes, melee attacks, consumables and wand attacks have no
    gates. `SequenceOptions.HoldInputs` (default true) holds those states in the running sequence's own state mask
    (replicated) until each gate has passed, each loop body plays once, then gives them back. Evidence:
    docs/re/abilities.md §9. Lab, a player-template entity (`1_Player`): `the Greet emote plays on the player
    character for 92 steps (3.83 s) ... (NetworkActor.triggerType 22)`, `a melee attack ... plays on the player for 41
    steps`, `Fireball cast: 5 steps without the hold, 46 with it (replicated states seen 0x40000e000000)`. (A bow shot
    played the same way, `4 steps without the hold, 18 with it`, until Kiln began to refuse sequences that consume the
    used item: `PlaySequence` gives the game none, and the lab now checks the refusal.) For food, drinks and potions use
    `UseItem` ([Using an item](#using-an-item-since-020-dev303-mod-api-0213)): it gives the game the used item.
  - C: `sequence_play(entity, id, trigger | 0x10000)` holds (the flag is a Kiln extension; older services answer
    `INVALID_ARGUMENT` and the managed API retries without it).
  - **In a vanilla client joined to a lab, the player's own character:** the Greet and Dance emotes (`queue`, trigger 22) animate on the player's own screen
   ; the greatsword whirl (trigger 24) swings the held tool with the game's hit markers on the
    chests it struck; the held staff cast runs 1.9 s on the server with
    `states 0x400008000000` (InRangeCombatShooting) replicated and the client shows the cast pose and the sequence's own
    ammunition HUD. A cast started this way spends nothing and fires nothing: `PayUsageCost` and the ammo's
    `SpawnEntityEvent` read the trigger context's used item / ammunition, which `PlaySequence` leaves empty (mana 255
    before and after). Filling `ActionSequenceTriggerContext.usedItem/usedAmmunition` (+0x30/+0x44 ItemInstanceInfo)
    from the actor's equipment is the next step for "cast the equipped spell"; FireNova-style abilities spawn their own
    impacts and are not affected.
- `ApplyBuff(target, buffGuid, duration?, source)`: a buff or debuff through the game's own applyBuff native, run by a
  small program Kiln builds and registers at first use (`6b696c6e-6275-4666-8000-000000000001`: applyBuff(Buff,
  Target, -, -, Duration), DSELF). A buff is named by its BuffType GUID; its id is FNV-1a of the GUID (the potion's
  heal-over-time `be0e7626-e95f-4a14-844a-2af52501698e` = `0x339519bd`). Buff GUIDs appear wherever data references a
  buff (`ApplyBuffEvent.buffTypeOverride`, BuffType configs); the collection itself lists only ids. Lab: `ApplyBuff ran
  the game's applyBuff ... result 1` and `the buff's own program (e34f34e4, 0x97faba7b) started on buff entity 2558
  (root 2543)`; that buff did not heal a Vukah (it probably heals players only: client checklist).
- `RemoveBuff(target, buffGuid)` and `RemoveBuff(target, buffId)` (dev.27): `Task<BuffRemoveResult>` through the game's
  own removeBuff native, run by a second Kiln program (`6b696c6e-6275-4666-8000-000000000002`:
  removeBuff(WasRemoved, Buff, Target), Done = 1, then up to 30 steps of waiting, DSELF). Kiln reads `Done` and
  `WasRemoved` from the live program instance at each step and destroys the helper entity once it has them, so the
  answer does not ride the native event queue (which drops events when it is full); a helper nobody read ends
  itself. The answer arrives about two steps after the call. `Ok` is the game's own `wasRemoved`: false, with a
  reason, when the entity did not have the buff, when the game refused the helper entity, when the helper went away
  before it was read, when the server world closed meanwhile (the task still completes: a hosted session that ends
  leaves nothing waiting), or, after 120 steps, when the program never answered. On success
  `BuffRemovedEvent(Target, Buff, Mod)` is posted first. The id overload passes 16 bytes with
  that id's FNV-1a (the game hashes buff references and reads nothing else), so a `GameBuffs.Ids` constant or a listed
  `EntityBuff.Id` works. The game answers at once, but clears the BuffContainer slot and destroys the buff entity one
  step after the answer: read `BuffsOf` a step later to see it gone. ApplyBuff of a buff the entity already has keeps
  one entry and one buff entity (it renews it; a 6 s buff renewed by a 60 s ApplyBuff showed 5.7 s left, so the
  renewal does not take the new duration), so there is never a second stack to remove: one removeBuff takes the buff
  off. Server, tick thread; a none or absent target throws `ArgumentException`, capability `abilities.buffs` off throws
  `KilnUnavailableException`. Lab (abilities-test): `RemoveBuff: the game's removeBuff says removed ... (2 steps)`,
  `at the answer the slot still held 1; slot and buff entity gone 1 step(s) later`, `RemoveBuff of a buff the entity
  does not have: the game answers not removed`, `on a 1_Player entity: listed 1, removed buff 0x339519bd ...`.
- `ApplyBuffById(target, buffId, duration?, source)` (since 0.2.0-dev.31.33, mod API 0.2.30; Living Legends): a buff
  named by the game's buff id (`GameBuffs.Ids.X`, `EntityBuff.Id`; Rested is `0xcdbe9c80`), for the many game buffs whose
  GUID no data references. The game's applyBuff hashes the reference and reads nothing else (docs/re/abilities.md, "Buff
  references are hashes"), so Kiln passes 16 bytes with that id's FNV-1a, the same bytes `RemoveBuff(target, buffId)`
  passes (one per id, made once). Otherwise as `ApplyBuff`: the same program, the same task (the impact entity), a bad
  argument (id 0, no target) faults the task. An id the game has no BuffType for is not refused: the game's applyBuff
  looks the id up (getBuffType), finds nothing, logs `[apply buff] Unknown Buff '...'` and applies nothing, and the task
  still completes with the impact entity (static, server 26430253: the ApplyBuff native `+0x17ce7e` calls `0x933700`,
  and a null type takes the log path `0x575890` and returns before `applyBuffCore`); check `BuffsOf` when it matters. A name of its own rather than an `ApplyBuff` overload: a method group of
  mod API 0.2.0-dev.26 takes no new overload (Kiln.Contract.Tests' OldCallShapesTests). Server, tick thread: a dedicated
  server, and a game that hosts its world (solo too); a joined player's game shows the buff's icon as the game sends it.
  ```csharp
  await Abilities.ApplyBuffById(player, GameBuffs.Ids.Rested_cdbe9c80, TimeSpan.FromMinutes(10));
  ```
- `RenewBuff(target, buffId, duration, source)` (since 0.2.0-dev.31.34, mod API 0.2.31; Living Legends #31): sets a
  buff's time left to `duration` from now with no gap (a `RemoveBuff` and a new `ApplyBuffById` left the player without
  it for about 2 s). Why a plain second `ApplyBuff` does not do it, from the game's applyBuffCore (static, server
  26430253: `0x15e130`, called from the ApplyBuff native at `0x17cf19`): a new buff entity gets `LifeTime {lifeTime =
  the duration asked for, endOfLife = 0}` (lifetime_init sets the end; `0x15f3e0`) and a zeroed `BuffNetworkData`
  (`0x15f477`). The slot lookup (`0x161540`) takes the slot of the buff type's slot kind that holds this buff id, else a
  free one; it holds nothing back. For a buff the entity already has (`0x15e45b`) it reads the buff type's `applyType`
  (+5): `Invalid` refuses (the buff keeps its end; no game buff of that kind was looked for; Kiln's own buffs are
  `ResetTime` or `Replace`), `ResetTime` (1) sets the end of the one buff entity's `LifeTime` to now + **its own**
  lifetime (`0x15e6af`: `[+8] = now + [+0]`, then the `AppliedBuffEvent`), so the new duration is ignored (the "6 s buff
  renewed by a 60 s ApplyBuff showed 5.7 s" above), and `ReplaceAtEnd` (2) and `Replace` (3), or another buff type in
  the slot, destroy the old buff entity and make a new one of the new duration in the same call (`0x15e49d`). So
  `RenewBuff` finds the buff entity in the target's BuffContainer (kiln.players), stores the new lifetime at `+0` of its
  `LifeTime` (`{lifeTime +0, endOfLife +8}`), and then runs the game's own applyBuff with that duration: the game's
  renewal sets the end. What a joined player sees comes from `BuffNetworkData {lifeTime, endOfLife, buffTypeId, level}`,
  whose one writer on both exes is the game's `buff_network` program, every step, from `BuffComponent`, `Level` and
  `LifeTime` (sigdb/programs; `impact_simulation` and `actor_apply_buff` may write `LifeTime`, never it), so the new time
  reaches the client the way the game's own renewals do. A food buff gets `duration` as it is: the game scales a new
  food buff's time by the player's food skills (`0x15e395`), not a renewal. A buff the entity does not have is applied, as `ApplyBuffById`. Same task as
  `ApplyBuffById` (the impact entity); read `BuffsOf` a step or two later for the new `Remaining`. Faults the task for
  buff id 0, no target, a duration of zero or less, or a duration over seven days. Renews on the server tick thread and requires
  both `abilities.buffs` and `abilities.buff_list`. If Kiln cannot read the slots or update an existing buff's lifetime,
  the task faults. If staging the impact fails, Kiln restores the previous lifetime.
  ```csharp
  await Abilities.RenewBuff(player, aura, TimeSpan.FromMinutes(10), player);   // the aura stays on, 10 min from now
  ```
- `GrantBuff(target, buffId, duration, source)` -> `BuffGrant` (since 0.2.0-dev.31.35, mod API 0.2.32; Living Legends
  #31): a buff as a share of the calling mod's own. `grant.Remove()` ends this share only; `grant.Renew(duration)` moves
  only its end (no gap, as `RenewBuff`); `grant.Active`, `grant.Remaining`, `grant.Owner`; `Abilities.GrantsOf(target)`
  lists every mod's live grants on an entity.
  - **What the game allows.** An entity has at most one buff entity per buff id (its BuffContainer slot, the lookup
    above), with one end; applying an id it has renews or replaces that one entity, and `removeBuff` takes it off
    whoever gave it. The game keeps no record of the source. So Kiln cannot keep two buffs of one id apart; it counts
    shares instead.
  - **The shares.** Every grant (any mod's) is a share with its own end. A buff that was on before the first live grant,
    or whose end moved past every end Kiln gave it (the game, or a plain `ApplyBuffById`/`RenewBuff` of any mod), is a
    foreign share with the end Kiln read (`Remaining` null: permanent). The game's buff gets the latest end of the shares,
    so a grant never cuts another share short; ending a grant shortens the buff to the latest share left, and takes it off
    (the game's `removeBuff`) only when no share is left. `Remove()` is Ok when nothing of this grant is left on the
    target, also for a grant that had ended already.
  - **When a grant ends**: `Remove()`, its time running out, its mod's unload, its target leaving the world (a player
    who disconnects, a creature that despawns; Kiln looks once a second), the world stopping or a new session, and the
    buff being taken off by someone else (a plain `RemoveBuff` of the id, the game's cleanse): then every grant on it
    ends, since there is one buff. Grants are never saved. Times are game time (the 60 Hz tick clock), so a paused solo
    world pauses them as it pauses the buff.
  - **`grant.Ended`** (since 0.2.0-dev.32.3; Living Legends, PR #47 review): a `Task<BuffGrantEnd>` that completes once,
    when the grant ends, with why: `Expired` (its own time ran out), `Removed` (its own `Remove()`), `TakenOff` (someone
    else took the buff off or put another in its place: a plain `RemoveBuff`, the game's cleanse or a death, another buff
    in its slot; Kiln sees the buff missing and cannot tell these apart), `OwnerUnloaded` (its mod unloaded),
    `TargetGone` (a player who disconnected, a creature that despawned) and `WorldEnded` (the world stopped, or a new one
    started). A mod awaits it instead of reading `Active` each tick. It completes where Kiln sees the end: at once for
    `Remove()` and an unload, at Kiln's next look (about once a second) for an expiry, a target gone and a buff taken
    off, at the stop (or the next world's first look) for the world's end. The reason is the first end Kiln saw; the task
    never faults. Its continuations never run inside Kiln's step: an `await` resumes on the caller's synchronization
    context (a mod's scheduler on the tick thread), and without one, or with `ConfigureAwait(false)`, on a thread-pool
    thread, which is not the tick thread.
  - **Limits.** A plain `RemoveBuff` still takes the one buff off for everyone. A foreign application while Kiln's end is
    the later one is not seen (the game keeps the later end, so nothing is lost while the grant lasts; when it ends the
    buff ends with it). A buff type the game saves with a character (`isSaved`, 45 of 274: `Abilities.IsBuffSaved`) can
    come back with the player at the next join with the time it had left; Kiln does not take that one off (a new grant
    counts it as a foreign share), unless the grant ends at the next join (`GrantOptions.EndAtRejoin`, below). Without
    the option, keep such a grant short and renew it (30 s, renewed every 10 s), so what comes back runs out soon.
    "Taken off by someone else" is the buff missing at Kiln's once-a-second look: a removal and a new application between
    two looks is not seen. A renewal is written whenever it moves the buff's end later by more than a quarter second.
  - **An id the game does not know is refused** (since 0.2.0-dev.32.3; Living Legends, PR #47 review). Before anything is
    written, the grant checks the id against the game's buff table (kiln.gamedata's buffs: the game's buff types and the
    buff clones registered in this world). An id it lacks faults the task with an `ArgumentException` (`ParamName`
    `buffId`) that names the id. Before, the grant was made, the game logged `[apply buff] Unknown Buff`, applied nothing,
    and Kiln's look ended the grant about 3 s later, so a typo in a mod's data was granted again and again. While
    kiln.gamedata cannot say (not loaded, or its world data not ready yet), nothing is refused and the grant is made as
    before. A clone a mod defined is known once it is registered in the running world (`Content.Buffs.Get(id)` finds it).
  - **Ending at the next join** (since 0.2.0-dev.32.3; Living Legends, PR #47 review):
    `GrantBuffWith(target, buffId, duration, new GrantOptions { Source = ..., EndAtRejoin = true })` is `GrantBuff` with
    options (a name of its own: a method group that shipped takes no overload); `Source` is GrantBuff's `source`, and
    the defaults are GrantBuff's. Why: the server sends a player's character back to the player's own game every 30 s
    and at the leave, saved buffs and their time left included, and keeps no character between sessions
    (docs/re/characters.md section 4), so a saved type comes back at the next join, wherever the grant stood. With
    `EndAtRejoin`, when the player leaves (or the world stops) while the grant still holds, Kiln notes the character, the
    buff and what the other shares still had (another mod's grant without the option, the game's own buff: the "keep");
    the notes are kept in `kiln/data/abilities/buff-rejoins.json` (at most 4096), so a restart keeps them. At that
    character's next join here, Kiln's look (about once a second) takes the buff off, or shortens it to the keep; a grant
    made at the join before that look counts the leftover as no share, so the buff gets the shares' end. If the rejoin
    removal is already running, a new grant faults with `InvalidOperationException` until it finishes (retry then, as
    for a pending `BuffGrant.Remove`), so the old removal cannot take the new grant off. A refused cleanup keeps its
    note for another try. A note whose
    buff has not come back 30 s after the character is in the world goes (it ran out on another server, or was never
    saved). A buff type the game does not save is never noted. Kiln cannot reach a join to another server or a world
    without Kiln: there the buff runs out as the game counts it. Only for a player's character: another target faults
    the task with an `ArgumentException` (`ParamName` `target`), and a player whose character kiln.characters cannot read
    with a `KilnUnavailableException` (`kiln.characters`). Null options fault it with an `ArgumentNullException`.
  - **`IsBuffSaved(buffId)`** (since 0.2.0-dev.32.3): whether the game saves buffs of that type with the character, the
    type's `isSaved` in the game's buff table through kiln.gamedata (the save path's check, BuffType `+0x4a`,
    docs/re/gamedata.md; the registry field `buffs.saved` is the same fact; a clone has its base's unless its definition
    changed it). `ArgumentException` for id 0 and for an id the table does not have, `KilnUnavailableException`
    (`kiln.gamedata`) while the table cannot be read. Tick thread; a server and a game client alike.
  ```csharp
  var aura = await Abilities.GrantBuff(player.Entity, AuraId, TimeSpan.FromMinutes(10), player.Entity);
  await aura.Renew(TimeSpan.FromMinutes(10));   // no gap
  await aura.Remove();                          // ours ends; another mod's or the game's own share stays
  var why = await aura.Ended;                   // BuffGrantEnd.Removed: no look at aura.Active each tick
  // a saved type for hours: what comes back at the next join is taken off again
  if (Abilities.IsBuffSaved(RoleId))
      await Abilities.GrantBuffWith(player.Entity, RoleId, TimeSpan.FromHours(6), new GrantOptions { Source = player.Entity, EndAtRejoin = true });
  ```
- `BuffsOf(entity)` (dev.27): every buff on a player, creature or NPC (`EntityBuff(Id, Slot, Remaining, Level)`), read
  from the entity's BuffContainer by kiln.players (the same read as `PlayerStates.BuffsOf`, which stays). Server only:
  a joined client has no BuffContainer and gets an empty list. Capability `abilities.buff_list`.
- `SequenceOf(actor)` (current sequence id/time/call), `SequenceStartedEvent` / `SequenceEndedEvent` (polled every
  step over the actors kiln.world finds, list refreshed every 50 steps; only while subscribed).
- `Attributes.Get/Max/Add(entity, Health|Mana|Stamina|SpecialAbility)`: the attribute slots through the game's
  attribute code (AttrFind/AttrAdd, formulas re-run; Mana `0x4d7229a8`/`0x6aa2574e`, max `0x17536777`; Stamina
  `0x92410664`/`0x04b6aa8b`, max `0xf443c410`; SpecialAbility `0x9aec7fc4`/`0x046f1fb4`, max `0x9573465b`).

## Harvesting (since 0.2.0-dev.32.17)

`Harvesting.Hit(entity, player)` gives one plant, bush, tree, rock or ore vein a harvesting hit credited to a player, so
the game makes its own drops: the node's yield, the player's skill bonuses, regrowth where the game regrows, into the
player's backpack or onto the ground as the game decides (a felled tree falls). Kiln adds no loot. Pass a wild node or a
planted crop: Kiln hits the crop's current growth stage itself, so a mod never needs the game's entity names. Server
only (a dedicated server, or a game that hosts its world), tick thread. **Both methods throw
`InvalidOperationException` off the tick thread**, even when the capability is pending/off or the caller is a joined
client. Post to the tick thread with `Scheduler.Post`, as for `World`'s entity reads.

```csharp
var r = Harvesting.Hit(crop, player);           // HarvestResult
if (!r.Ok) Log.Info($"not harvested: {r}");     // Status + Reason
var t = Harvesting.TargetOf(crop);              // what a hit would land on, without hitting
if (t.Ok && t.Planted) Log.Info($"{t.DisplayName} is ready to hit ({t.Resource})");
```

| `HarvestStatus` | Meaning |
|---|---|
| `Ok` | The hit is on its way (the game applies it in its next step); `Impact` is the short-lived impact entity |
| `NotHarvestable` | Nothing to hit: not a resource node, a creature, a crop whose current stage is not a node yet, or one gathered by hand with E (use `Gameplay.Inject.Loot` for those) |
| `NotLoaded` | The entity, or the crop's current growth stage, is not in the server world |
| `WrongSide` | A game joined to a server: the server harvests |
| `Unavailable` | Capability `abilities.harvest` is off or pending; `Reason` says why. Returned on the tick thread rather than throwing for that state |
| `NotAPlayer` | The entity to credit is not a player in the game |

`HarvestResult` also gives `Target` (the entity hit), `Planted` (the target is a planted crop's stage: the crop given, or the stage given itself when [`Crops`](queries.md#crops) says it is one; false when `queries.crops` is off and Kiln cannot tell), `Resource`
(`Wood` or `Stone`: the game's kind; `Other` for a kind a game update adds), `Template`, `TemplateName` and the
never-null `DisplayName` / `DisplayNameSource`.

**What qualifies.** The game's resource nodes: every entity whose template has the game's `MiningNode` (534 templates
on server 27094742: trees, bushes, wild plants such as `Scatter_Loot_*_harvest`, rocks, clay and ore veins). A planted
crop is a growing plant whose `DynamicUpgrade.entityId` names its current stage; Kiln hits that stage when it is a node
(Aloe: `b_harvest_small`, `c_harvest`, `d_driedUp`; the seedling stage is gathered with E). Entities with `Actor` are
never hit, even the enemies whose templates also carry `MiningNode`. Which stage counts as ripe is the mod's choice:
an earlier node stage gives fewer drops.

**The hit.** Kiln's own Impact program
`managed/services/Kiln.Abilities/Harvest/programs/harvest_hit.kimp` (GUID `6b696c6e-6861-7276-8000-000000000001`,
embedded in Kiln.Abilities, registered in each world's ImpactRegistry on first use) runs through `RunProgram` at the
node with `Root` = the player and calls the game's `applyDamage` from the player at the node: blunt, wood, stone, metal
and explosion 100000 (a large hit intended to empty the node; the game's damage rules still decide the outcome), no
hit reaction, no push-back, attack category left unconnected (Other) and the game's `Skill` weapon category. Explosion
is a damage channel, not an area attack: the program calls `applyDamage` once with the resolved target, with no
collision search, radius or neighbouring-target loop. Kiln finds that category
in the game's item registry by its type name at run time (no GUID compiled in); Kiln's gem triggers skip a `Skill`
hit, so a harvest never fires them. The game's `mining_node_events` turns the resulting `HitEvent` into drops,
as for a player's swing. `RunProgram` also sets the impact hierarchy's permission-check entity to the player. Kiln
adds no separate ownership/base-protection bypass or check; unlike Auto Loot's surrounding selection loop, this API
does not exclude save zones or player-placed props. The calling mod chooses which nodes to harvest. Whether every
protected-base case matches a player's swing has **not been verified in game**. `Ok` means the hit was queued, not
that it was accepted or that drops appeared.
Evidence: [docs/re/combat.md](../../re/combat.md) "Resource nodes and harvest hits".

Entity ids are read afresh on each call, never cached as node classifications or growth stages. They identify what is
loaded **now**, not an earlier occupant of the same id; keep an `EntityRef` and check `IsAlive` before using a stored
id. `TargetOf` is not a reservation. A missing stage is `NotLoaded`, and a stage that is an Actor or not a node is
refused. A stale stage id reused for another eligible node cannot be distinguished by the bare `DynamicUpgrade.entityId`
alone; neither it nor the hit's target config carries a generation stamp. Despawn/reuse between queueing the impact
and its next-step execution remains unverified.

**Why not `Combat.Damage`.** A node has no `Health` component until its first real hit (its template has only
`Destructible`; the game adds `Health` when the first hit lands), so `Combat.Damage` finds no health and returns
`Dropped` before any game call, whatever the attacker, the damage or `AsGameHit`. Combat.Damage stays as it is.

**Capability `abilities.harvest`** (managed, session). On with what `abilities.buffs` needs (kiln.abilities' natives,
programs and instance hooks; kiln.spawn with components), kiln.players, kiln.world with template reads
(0.2.0-dev.32.9), kiln.types describing `MiningNode.resourceType` and `DynamicUpgrade.entityId`, kiln.assets'
resource reads, and the item registry's `Skill` category. Pending until a server world is here; `WrongSide` in a game
joined to a server; held (`SymbolMissing`) on a build whose types or item registry lack those parts, so a call answers
`Unavailable` instead of failing.

Unverified in game for 0.2.0-dev.32.17: no lab run of Kiln's own program (the same hit as Kiln Auto Loot's smash,
proven in game, and Archer's Aloe test with it); `DynamicUpgrade.entityId` is read from the game's reflection, not
observed live.

## Using an item (since 0.2.0-dev.30.3, mod API 0.2.13)

`Abilities.UseItem(player, slot)` makes a player use the consumable in one of their own slots the way the game does
when they use it from the hotbar (GitHub issue #110, thanks Fuzen777). It is the answer to "eat this for the player":
`PlaySequence` refuses every food and potion sequence (it has no used item to give), and `ApplyBuff` applies the bare
buff type, while 148 foods and drinks share 16 buff types and the numbers (+40 max health for 20 minutes) are the
item's own `impactValues`, which the game copies into the buff only when the buff knows the used item.

```csharp
// a mod that lists remote chests: move one mushroom into the backpack, then eat it
var moved = await Items.Move(chest, chestSlot, player, count: 1);
if (moved.Succeeded && moved.Changes.Count > 0)
{
    var r = Abilities.UseItem(player, moved.Changes[0].To);   // ItemUseResult.Started: the game eats it
    if (r != ItemUseResult.Started) Log.Info($"not eaten: {r}");
}
```

What happens is the game's own code from the trigger on (docs/re/player-state.md "Eating, drinking and other
consumables"):

1. Kiln.Abilities reads the slot (`Items.Read`), finds the item's own sequence in the game's data (`ItemInfo.sequences[]`
   triggered by `Primary`, the one a hotbar use plays: `UseItem_Food_Buff`, `UseItem_Food_Liquid_Buff`,
   `UseItem_Potion_Health`, ...) and checks that it has an event that uses up the item (`ApplyBuffEvent`,
   `SpawnImpact`, `SpawnEntityEvent` with `consume`), or, since 0.2.0-dev.31.5, a `PayUsageCost` with `consume` when
   the item is its own cost item (below: the repair kit).
2. kiln.abilities' `item_use` checks the slot against the player's inventory tree (kiln.items), the item in it, and
   the player's states (reflection: `Actor.currentState`, `Actor.sequenceRuntimeId`, and no trigger already waiting
   in `ActorInput.triggerContext`), then calls the game's `TriggerSequence` (0x369d0) with the
   sequence and trigger `Primary`, and writes the slot and the item into `ActorInput.triggerContext.usedItem`, as
   `player_control_action_sequence` does for a hand use. Since 0.2.0-dev.31.5 it writes them into
   `triggerContext.costItem` as well, as the game's hand use does for an item sequence with no `costOverride`
   (`0x36b60`): the sequence's `PayUsageCost` events read the cost item, so they pay the item's own costs (a scroll's
   `ManaCost`) and, with `consume`, take the item from that slot. `actor_simulation_start` takes it in the same step.
3. The sequence plays (animation, VFX, sounds; `NetworkActor` replicates it like any sequence). At its consume event
   (0.05 s for drinks, 0.4 s for food, 0.3 s for potions) the game's `actor_apply_buff` removes one item from that
   slot in an inventory transaction and applies the buff with the used item, so the buff entity gets the item's values
   and time; potions go through the spawn path the same way. A rollback leaves both the item and the buff.

So everything that applies to a hand use applies: `PlayerConsumeEvent` fires and can cancel, a block's `CanEat`
refuses, `PlayerConsumedEvent` says when the item went, creative mode's keep-consumables rule keeps it, and a heal
some foods add (`UseItem_Food_Heal_Buff`) happens. Nothing is taken at the call.

| `ItemUseResult` | When |
|---|---|
| `Started` | the sequence is triggered; the item goes at its consume event |
| `NotConsumable` | the item has no Primary sequence, or that sequence uses up nothing (weapons, tools, materials), or only its `PayUsageCost` would and the item cannot be its own cost item (a staff's spell, an entry with a `costOverride`, a kiln.abilities older than 0.2.0-dev.31.5) |
| `NotOwnSlot` | the slot is not in the player's own inventories (backpack, hotbar, equipment), or they have none |
| `EmptySlot` | the slot holds nothing |
| `SlotChanged` | the slot held another item at the native check than at the managed read |
| `NotAPlayer` | not a player character (its inventories are not a player's, or it has no Actor / ActorInput) |
| `Dead` | `StateFlag.Dead` |
| `NotReady` | not `StateFlag.IsReadyForGameplay` (joining, loading the terrain, respawning) |
| `Busy` | a sequence plays (an attack, another use, an emote, a dodge), a trigger already waits for this step (a second `UseItem` or a `PlaySequence` on the same player in the same step, or one the game queued), or one of `Spawning`, `Sleeping`, `Sitting`, `PlayingInstrument`, `Climbing`, `ClimbingTransition`, `Attached`, `AttachedToHook`, `HangGliding`, `HeadDiving`, `IsFishing` |
| `ServerOnly` | no server world in this process (a joined client) |

### Which uses `UseItem` covers (the game's data, server build 26430253)

Counted from the game's own data (every `ItemInfo` and the sequence `UseItem` picks for it: the first entry triggered
by `Primary` with no requirements, else the first `Primary`; 4,268 items, 2,609 with a Primary sequence). GitHub #118,
thanks Fuzen777.

| What the sequence does | Items | `UseItem` |
|---|---|---|
| an event with `consume` uses up the item: `ApplyBuffEvent` (food, drinks, bandages, buff scrolls), `SpawnImpact` (health potions, healing food, the Meteor Shower scroll), `SpawnEntityEvent` (mana potions, fish dropped into the world, the Fire Wisp and Experience scrolls, grenades and other throwables) | the consumables (docs/re/player-state.md lists them) and throwables | `Started` (since 0.2.0-dev.30.3) |
| only a `PayUsageCost` with `consume` uses up the item | `Consumable_RepairKit_T3` (`UseItem_Consumable_RepairKit`: `PayUsageCost` at 0.07 s, then `RepairAllItems` 8 % six times up to 4.3 s), the only one | `Started` since 0.2.0-dev.31.5 |
| a `PayUsageCost` with `consume`, but the item is ammunition | 102 spells (`Ammo_*_Spell_*`: their Primary sequences are the staff casts, `Attack_Player_Staff_*`), one of them a `_Test_` spell that also has a consume event | `NotConsumable` (a cast needs the staff, which passes the spell as ammunition); the `_Test_` spell stays `Started` through its consume event, without the cost item |
| an event with `consume`, on items that are no consumables | 46 arrows (`Attack_Player_Ranged_Bow_Shoot`), the two Fog Meteor spells (`Attack_Player_Staff_FixedAnim_Meteor_AOE`), two baits (`UseItem_Drop_FoodBait`), 27 voxel brushes (`Building_VoxelBrushInstance_Place`: `PlaceVoxelObjectEvent`) | `Started` through that event, as since 0.2.0-dev.30.3; ammunition and baits without the cost item. What a bow shot or a staff cast does with no weapon in hand was not tested |
| nothing uses the item up | weapons, tools, building pieces, materials | `NotConsumable` |

**The cost item.** For every use it starts (no vanilla Primary entry names a `costOverride`, and the item is no
ammunition), `UseItem` makes the item the trigger context's cost item, as the hand use does. What changes with it:
- the repair kit is taken by its own `PayUsageCost` (one per use) and repairs the player's gear as from the hotbar;
- the items that have a consume event and a `ManaCost` of their own pay it when their `PayUsageCost` (consume off)
  runs, as for a hand use: the scrolls (Prayer of the Flame 55, Prayer to the Vukah 55, Meteor Shower 80, Fire Wisp
  80) and the mana grenades (Necromancer Grenade T2 to T6: 30, 60, 90, 120, 150; Critter Crawler Bomb 95; Shroud
  Pheromone Grenade 56). Up to 0.2.0-dev.31.4 they cost no mana through `UseItem`. Kiln does not check the player's
  mana before the trigger (the hand use's input gate, `0xb1410`, is not traced), and the game's payer does not refuse
  either: with 5 of 100 mana a Prayer of the Flame through `UseItem` was `Started`, the scroll was taken and its use
  ran, and mana went to 0 (lab, 2026-11-25). A mod that wants the hotbar's "not enough mana" should compare
  `Abilities.Attributes.Get(player, AbilityResource.Mana)` with the item's `ManaCost` before it calls `UseItem`.
- food, drinks and potions have no `PayUsageCost`: unchanged.
An entry with a `costOverride` (only a mod's data can have one: the hand use then pays with that other item) gets no
cost item from `UseItem`, so it is used as in 0.2.0-dev.30.3 when it has a consume event, and is `NotConsumable` when
only its `PayUsageCost` would take it. With a kiln.abilities older than 0.2.0-dev.31.5 (it refuses the flag) the
repair kit is `NotConsumable` (started without its cost item it would repair and never be taken) and a scroll is used
without paying its mana, as before; kiln.log says so once.

- **No cooldown code.** The game has no cooldown system for players (docs/re/abilities.md: "No player cooldown system
  exists"); what plays as a cooldown is the use's own sequence, so a second use while the first plays is `Busy`.
- **No "full" code.** Whether a fifth food fits, or what a food of a buff the player already has does, is decided by the
  game's own buff code after the trigger, exactly as for a hand use; Kiln does not guess it in advance.
- **The busy states are Kiln's choice.** The gate the game's input path checks before a hand use (`0xb1410`) is not
  traced, so Kiln refuses a running sequence and the states listed above, and lets the game decide the rest.
- **Safety.** A consume event that runs with no used item takes the server down (the spawn path reads the item with
  no check). `item_use` therefore checks, in the same call that triggers, that the slot is the player's and holds the
  item, and Kiln.Abilities sends only the item's own Primary sequence. It runs only between steps (Pre or Post): inside
  a native handler or attachment the world's step runs, and the game's programs run on other threads beside it, so
  `actor_simulation_start` could take the trigger before the used item is in. If `TriggerSequence` or the write of the
  used item faults, the trigger is taken back (the context cleared as `actor_clear_input` clears it) and the call
  fails; a second use in the same step is `Busy` rather than replacing the first.
- Server, tick thread, between steps (a tick handler, an event handler, a scheduled task). In a native handler or
  attachment it throws `InvalidOperationException` (use `Scheduler.Post`). `KilnUnavailableException`: kiln.abilities older than 0.2.0-dev.30.3, kiln.items or
  kiln.gamedata not here, the game's data not loaded yet, or the build's reflection lacks the trigger context's used
  item or the state flags (`kiln.abilities: item_use is off: ...` in kiln.log, once). The test kit's kiln.abilities
  answers `item_use` as unavailable, like `sequence_play` (its `abilities.sequences` row is offline).
- C: `item_use(KilnItemUse*)`, appended at byte 312 (the table is 320 bytes; check `header.size`). `KilnItemUse`
  (48 bytes) takes the entity, the slot, the item expected in it and the sequence id, and answers `status`
  (`KILN_ITEM_USE_*`), the stack's `count` and the start's `trigger_time`. A C caller is responsible for passing
  the item's own sequence. `KILN_ERR_WRONG_THREAD` inside a Kiln native call (a sync native, an attachment, a wrap).
  `flags` `KILN_ITEM_USE_COST_ITEM` (since 0.2.0-dev.31.5) writes the slot and the item into `triggerContext.costItem`
  too; an older kiln.abilities answers `KILN_ERR_INVALID_ARGUMENT` for it, a build whose reflection lacks `costItem`
  `KILN_ERR_UNAVAILABLE`. Pass it for an item's own use unless its entry names a `costOverride` or the item is
  ammunition (`category` Ammunition, or an `ammunitionType` other than Invalid): a staff cast's `PayUsageCost` would take
  the spell, and the game's payer re-equips a spent ammunition stack (`0x93a5b0`), a path Kiln never starts.
- Tests: `native/services/abilities/tests/item_use_test.cpp` (the reflection paths against a fake kiln.types, every
  verdict, and `t_item_use` itself against a fake kiln.items, fake components and a fake `TriggerSequence`),
  `managed/tests/Kiln.Abilities.Tests/ItemUseTests.cs` (layout, answers, the sequence pick, the consume check; since
  0.2.0-dev.31.5 the paying PayUsageCost, the `costOverride` and ammunition rules, the cost-item flag, and an older
  kiln.abilities that never gets the repair kit started without it), and
  `mods/tests/playerstate-test` (lab: `NotReady` before the character is ready, then a mushroom eaten through
  `UseItem` with the count going down, `Busy` for a second use in the same step and during the use, the food buff, a health potion through the spawn path, `EmptySlot`, `NotConsumable` for a
  sword, `NotOwnSlot`). Lab-tested on 2026-11-21 (playerstate-test 146 PASS: the mushroom taken at the consume event, Busy on a second use, the health potion through the spawn path); the buff numbers and the client's buff bar are still on the client checklist. Since 0.2.0-dev.31.5 the same lab also uses a repair kit (`Started`, 3 to 2 at its PayUsageCost, still 2 after its 4.3 s of repairs), a Prayer of the Flame scroll (taken by its ApplyBuffEvent, mana 100 to 45: its `ManaCost` 55), the scroll again with 5 mana (`Started`, taken, mana 0) and a Fire Bolt spell (`NotConsumable`, nothing taken or played): 155 PASS, 0 FAIL on 2026-11-25. Whether the kit's repairs reach the gear's durability was not read in the lab (no durability read in the test).
### Applying a buff with a catalog item (upcoming native-service pass)

`Abilities.ApplyBuffWithItem(target, buffGuid, itemId, duration?, source)` and the appended native
`kiln.abilities.buff_apply_item(owner, target, buffGuid, itemId, durationNs, source, &impact)` connect the game's
`applyBuff` native's fourth argument (`ItemId`, 4 bytes). This is **not** an inventory use: it neither consumes an
item nor invents a used-item trigger context. The item must exist in the native catalog. A zero duration uses the
item/type default; a positive duration overrides it. Source defaults to target and becomes the impact root.

Server tick only, outside programs/native callbacks. Capability `abilities.buff_item` requires the qualified VM
program/instance/native hooks, reflected ItemId, the registered five-argument native, owned spawn-time components,
item catalog and a loaded server Impact registry. Missing dependencies publish a reason; a waiting registry is
Pending. Existing APIs and native table slots are unchanged; this slot appends at byte 320 (table 328 bytes).

Success returns the transient **impact**, not proof a buff applied: the game still checks faction, slots and type.
Native callers can read instance variables 3 (Applied) and 4 (Done), then inspect the target's buffs. The impact
keeps those flags readable for 30 steps and self-destructs; the EMF adapter polls and destroys it after reading.
Unknown items/targets refuse before spawning. Failed overrides destroy the unused impact. Native output is cleared
on every refusal. No new public game-thing record is introduced.

Host fixtures verify the production request, actual program bytes through the native verifier, the copied ItemId,
duration and owner/source, refusals and cleanup. The thin managed wrapper compiles and its validation is tested.
Real food effect lines, duration, saves and replication have **not** been observed in this lane; the VM argument's
shape is supported by the native catalog and the static native trace in [abilities engine notes, section 13](../../re/abilities.md).

## Spell combat preview (since 0.2.0-dev.32.1)

`CombatPreview.PreviewSpell` says what a cast of a spell with a given **owned staff** would deal, the staff substituted
into one snapshot of the caster's gear, talents and effects, without casting, equipping, paying, spawning an impact or
advancing anything (GitHub issue 166, thanks **Enhok**). A context revision keeps a stale preview from being shown as
current. Kiln gives a number only for what it has mapped from the game's own code; every other metric is a **gap** with
its reason, never an estimate.

```csharp
var ctx = CombatPreview.Context(player)!;                  // the revision of the worn gear, held item, talents, effects
var p = CombatPreview.PreviewSpell(player, staffRef, fireball, 0, SpellTargetProfile.Neutral, ctx.Revision);
if (p.Status == SpellPreviewStatus.StaleContext) ctx = CombatPreview.Context(player)!;   // p.ContextRevision is the new one
else if (p.Ok)
{
    label.Text = $"{p.BaseHitDamage.Value:0} {p.BaseHitDamage.Unit}";                  // "108 damage points per hit"
    critLabel.Text = p.CritProbability.Known ? $"{p.CritProbability.Value:P0}" : "-";  // a gap: NotMapped, Why says why
}
```

| Member | Side, thread | What |
|---|---|---|
| `CombatPreview.Context(actor)` → `CombatPreviewContext?` | `[ServerOnly][TickThreadOnly]` | `Revision` (64-bit) of: each worn item (its entity, stamp, level, unlocked enhancements, gem), the held item, the unlocked talents (node and level: talents re-spent with the same points are another revision), the effects on the caster (buff and level). Null for an entity that is not a player character |
| `CombatPreview.PreviewSpell(actor, staff, spell, spellRank, target, expectedContextRevision)` → `SpellCombatPreview` | `[ServerOnly][TickThreadOnly]` | the preview; a refusal is a result: `StaleContext` (with the current revision), `StaleStaff` (the ref names no item or another one now), `NotOwned` (not in the caster's inventories or storages), `NotAStaff`, `NotASpell`, `NotAPlayer` |
| `SpellCombatPreview` (`IKilnResult`) | value | `HitDamage` (per kind), `BaseHitDamage`, `CritProbability`, `CritFactor`, `CritDamage`, `ExpectedDamagePerCycle`, `CastInterval` (each a `PreviewValue`: `Value`, `Unit`, `Gap`, `Why`), the staff's and spell's levels and powers, their names (`DisplayName`, `DisplayNameSource`), `Effects` (every input: `Included` or named as left out, with `DisplayName`); since 0.2.0-dev.32.25 (KILNX034) `Hit`, `HitMax`, `CritDamageMax`, `HitsPerCast`, `ChargeTime`, `FireTime`, `DamagePerSecond`, `Applied` (below) |

What the preview maps:
- **The hit's damage per kind**, as the game writes a cast's `Damage` config (docs/re/abilities.md section 2): the staff's
  power at the staff instance's level plus the spell's power at its level (`spellRank`, 0: the spell item's own), each
  `int(int(10 x 0.15 x level + 10) x dmgMod x speedMod)` (Kiln.Content's damage solver, `GearStats.PowerAt`), times the
  staff's shares, then those of the staff's **unlocked** simple damage perks in slot order, then the spell's
  (docs/re/creatures.md section 16: the game adds cut to poison from each unlocked perk of the weapon used, never healing
  or the whole-number kinds). Two instances of one staff model with different unlocked perks give different numbers.
- **A healing spell** (no hit kind, healing only): the damage metrics are `NotApplicable`.
- Since 0.2.0-dev.32.25: the hit, the critical hit, the hits per cast, the cast times and the effects the hit puts on
  (below).

### The hit, the critical hit, the cast times and the effects (since 0.2.0-dev.32.25, KILNX034)

The preview now runs the rest of the game's damage code (`ApplyDamage`) on the hit, against the neutral target, with the
caster's own attributes and the previewed staff swapped in. The new members are `[Experimental("KILNX034")]`
([analyzers.md](../modding/analyzers.md#kilnx034)); the older ones keep their names and meaning.

```csharp
#pragma warning disable KILNX034
var p = CombatPreview.PreviewSpell(player, staffRef, fireball, 0, SpellTargetProfile.Neutral, ctx.Revision);
if (p.Ok && p.Hit.Known)
    label.Text = p.HitMax.Value == p.Hit.Value ? $"{p.Hit.Value:0}" : $"{p.Hit.Value:0}-{p.HitMax.Value:0}";  // a bolt's spread: a range
foreach (var e in p.Applied)                                     // a burn, a slow: listed apart from the hit
    lines.Add($"{e.DisplayName}: {(e.Duration.Known ? $"{e.Duration.Value:0.#} s" : e.Duration.Why)}");
```

| Member | What |
|---|---|
| `Hit`, `HitMax` | one hit on the neutral target in damage points, without a critical hit. A hit with a random factor (a bolt's spread) gives its exact range: `Hit` at the lowest factor, `HitMax` at the highest; otherwise they are equal |
| `CritDamage`, `CritDamageMax` | the same hit when it is critical (`CritDamage` existed; it now has a number) |
| `CritProbability`, `CritFactor` | the chance of a critical hit (0 to 1) and its factor (both existed; they now have numbers) |
| `HitsPerCast` | direct hits one cast lands on one target: 1 for a projectile, or the explosion it ends in (an explosion whose damage call runs for every collision of a step, like Fireball's or Lightburst's, still lands one hit: see "How many hits a cast lands" below) |
| `ExpectedDamagePerCycle` | `HitsPerCast x ((1 - p) x Hit + p x CritDamage)` (existed; it now has a number when all its parts are known and nothing reacts to the hit) |
| `ChargeTime`, `FireTime` | how long the cast charges and fires, in s: the larger of the staff's and the spell's time, times the caster's `RangedCombat_Spell_ChargeDurationMod` / `_FireDurationMod`, in the game's float steps |
| `DamagePerSecond` | a gap in this release (it needs the cast interval) |
| `Applied` | `SpellAppliedEffect` per effect the hit puts on: `Kind` (`Periodic` damage, `Debuff`, `Buff` on the caster; since the next release from the effect's own program, see below), `Duration`, and for periodic damage `TickInterval` and `DamagePerTick` (gaps, with the reason read from the program); `Id`, `DisplayName`, `DisplayNameSource` |

How the numbers are made:
- **The hit** follows the game's steps in float32: the hit's damage scaled by the attribute the spell scales with
  (Intelligence: `attribute x scale + 1`, the scale per point read from the game's balancing table, 0.05 today), the staff's weapon category
  (`WeaponCategoryDamageMod_Staff`) and the hit's attack modifier; then the caster's `DamageMod` and, for a magic hit,
  `MagicDamageMod` and the per-type magic mods; summed and rounded half away from zero, as the game rounds.
- **The critical hit**: the chance is `CritChance` plus `CritChance_Adder_Magic` for a magic hit, added in the game's order
  and clamped to 0 to 1; the factor is `CritDamageMod`. A hit that cannot be critical has `CritProbability` 0.
- **The staff swap**: the caster's attributes are read as they are now. What the held weapon's own program, its unlocked
  perks and its gem added is taken off by the amounts they stored, and what the previewed staff's would add is put on by
  their start values; each change recalculates the attribute's group with the game's formulas. When changes to one group
  give different bits in different orders, the numbers that read it are gaps. A preview of the held staff changes nothing.
  The equipped spell's perks are running and stay; for a spell that is not equipped, which perks are unlocked is not known,
  so a spell perk that changes an attribute the numbers read makes those numbers gaps that name it.
- **Effects** are classified by the game calls their programs make: one that only changes attributes is evaluated, one
  that reacts to hits with damage of its own (a leech, a proc) leaves the hit exact but makes `ExpectedDamagePerCycle` a
  gap that names it, and one that changes the attributes in a way Kiln does not evaluate (a skill level, a branch, a native
  Kiln has not looked at) makes the numbers that read the caster's attributes gaps that name it. So does a talent, an
  effect on the caster, or a running effect of the worn gear or of the equipped spell that checks the held weapon, when the
  preview changes it. The worn gear's running effects (armour and accessory perks) are classified like the talents.

**The neutral target** is dry (not soaked), has no armour, no damage susceptibility, no creature kind or faction, and no
combat flags: none of the game's target-side steps (the soaked critical bonuses, `DamageModAgainst_*`, susceptibility,
blocking) apply. It is touched by one collision of the damage entity per step: a target an explosion touches in two collisions
of one step would roll its critical hit and attack modifier twice, and the game keeps the larger hit, so `ExpectedDamagePerCycle`
is for one collision. A real target can take more or less.

**How many hits a cast lands** (`HitsPerCast`; since the release after 0.2.0-dev.32.25, proven from the game's hit code on server
27054986 and 27094742): the game applies the hits of one impact to one target by the largest one per step
(`combat/HitConclusion`, 0x199010 on both builds, keeps the biggest health change of an impact on a target and drops the rest),
and a hit of an impact that already hit the target is skipped when the call's `ignoreConsecutiveHits` is on (`combat/AlreadyHit`,
0x9a6450 on 27054986, 0x9a69e0 on 27094742). So Kiln follows the damage call's control flow:
- **A call that can run again only in the same step** (the explosion of Fireball, Meteor and Acid Cone: a wait, one pass over
  the step's collisions, a wait, `DSELF`; Lightburst's four sites by the target's faction, which differ only in the target they
  name and the hit reaction, so they are one site) lands **one** hit per target per cast. Only the sites of one entity are
  merged: each spawned entity is an impact of its own, so two entities' sites are two hits (a gap), even with one program.
- **A call that can run again in a later step** (a zone: Blizzard, Fire Pillar) is a gap. A later step is a path through an
  `RVM`, or through a native that can make the entity wait (`destroyEntity`, which suspends, or a native tools/impact does not
  know, such as a Kiln or mod native, which may answer a step later); two sites of one hit that run in different steps count
  the same way. A zone's re-hit timer (`clearConsecutiveHits`, 0x184430) forgets a hit once it is a timer old, so one target
  takes **at most lifetime / timer + 1** hits (Blizzard: at most 13 over 12 s with a 1 s timer, which the reason names), and
  how many it takes depends on when it is in the zone and on the simulation's step length (a step is a varying number of the
  game's 1/60 s clock ticks), so there is no exact count.
- **A channelled spell** repeats inside Loop events of its cast sequence that stay alive while the cast is held: the number of
  hits depends on how long the player channels, and its period is the sequence's loop timing, which is not decoded.

**An effect's kind** is read from the effect's own program, not from the call that applies it: a program that deals damage again
and again in a loop is `Periodic` (Burning, the acid cone's poison cloud), one that does not is a `Debuff` (a slow) or, on the
caster, a `Buff`. An effect with no program of its own (its buff type's `impact` is empty; the rest of a buff type is effects,
sounds and a follow-up buff) cannot deal damage over time, whatever the hit hands it, so it is not periodic. When a hit applies
one effect with and without damage by a branch Kiln cannot decide, and its program cannot be read, the effect is not called
periodic and the reason says so. The ticks stay gaps: a tick comes at the first simulation step
after the program's wait, and the tick's damage goes through the hit formula for the attacker the program names (the effect's own
entity), whose attributes Kiln has not decoded the source of.

**Gaps** (each `NotMapped` with its reason, never an estimate):
- a zone that can hit the same target again (its lifetime, re-hit timer and the most hits one target can take are in the
  reason), a spell with damage sites that hit differently, several spawns per cast (Meteor), a spawn of the spell's entity with
  a count range, a chance under 1, or a skill, tag or enemy-count condition, a cast that also starts other
  entities or impacts, a channelled spell, and a summon, totem or companion: `HitsPerCast`, and with it `ExpectedDamagePerCycle`;
- the average of a random factor with a real spread: `ExpectedDamagePerCycle` (`Hit` and `HitMax` give the range; a factor whose two ends are equal, like the Fire and Ice Bolts' spread of 0, is no random factor and has a number);
- a hit category with melee, ranged, tool or skill-shot steps, a computed hit input (a damage, attack modifier or other
  input the program writes as it runs), a visceral hit, a weapon category the game does not list, a damage config with
  healing (the game makes that a healing hit), or items with wood, stone, metal or explosion damage: the hit and the
  critical hit;
- `CastInterval` and `DamagePerSecond`: when the next cast can start is not decoded. The ranged weapon's state machine (hold,
  aim, aim and charge, fire, fire ease-out) sets the cast's phases, and the cast sequence's Loop events stay alive on its
  Preparing and Shooting state flags; whether a held cast re-enters its charge after the fire step or after the ease-out, and
  how long the ease-out lasts, is not decoded on this build;
- the wand config (0x1e8302eb) on the staff or the spell, or a spell whose ammunition type is not Spell: `ChargeTime` and
  `FireTime`;
- the ticks of periodic damage (`TickInterval`, `DamagePerTick`): the wait ends at a simulation step and the attacker's
  attributes are not decoded (reasons read from the effect's program);
- an effect, perk or gem Kiln cannot evaluate exactly: the numbers it touches, with its name in the reason.

**Per build.** The arithmetic the preview repeats is checked on each game build by two sigdb features:
`combat.preview_hit` (the crit and magic helpers, the attribute change, revert and recalculation, the formula interpreter
and the damage writer, with `combat.damage_calc`) and `combat.preview_cast` (the cast builder). On a build where one is off,
the numbers it covers are gaps that name the capability. Both are on for every supported build (servers 26430253,
27054986, 27094742; clients 26430625, 27054636, 27063612, 27093864).

**The context revision, form 2** (since 0.2.0-dev.32.25): `CombatPreview.Context`'s revision also hashes the raw values of
the attributes the preview reads (the damage, critical, magic, Intelligence, cast-time and weapon-category attributes, every
slot of their groups). A changed attribute, such as a potion running out, is a new revision; a preview against the old one
is `StaleContext`.

To read the parts of an actual hit, use [`Combat.OnDamageCalculated`](combat.md#damage-calculation) (since
0.2.0-dev.32.9, mod API 0.2.37); it is not a preview.

Where this differs from the issue's sketch: the class is `CombatPreview` in Kiln.Abilities (Kiln.Combat sits below
Kiln.Items and the registries it reads); `spellRank` is the spell's level; the target is `SpellTargetProfile.Neutral`
only; the revision is a hash of the context's canonical bytes (a collision could only let a stale preview through, nothing
is written). Host only: a joined client has no route (`[ServerOnly]`); a server-authoritative request is a later step.

Cost: one call reads the caster's 20 equipment slots, the held item, the talents and the effects, the staff's instance, the
item and perk entries of the content registries, the caster's attributes and the live instances of the held weapon's
programs; the game data it walks (the attribute table, item data, templates and programs) is read once and kept until the
content changes. Nothing per tick when nobody asks.

## Kiln natives and new programs
- **Managed natives**: `Abilities.Natives.Register(name, argc, handler)` → `"<modid>.<name>"`. The handler runs on the
  tick thread in the Pre after the ECALL (`NativeInvocation`: `Raw(i)`, `GetInt/GetFloat/GetEntity/GetBytes(i)`,
  `SetInt/SetFloat/SetEntity(i)` through the live instance, `Impact`, `Site`); its return value is pushed when the
  ECALL re-runs in the next step. Lab: `native Double(21) on impact 50331651 … site 0x7e570001` then `kiln.Log: … Out::value
  = 42` and `kiln.Signal tag 7 value 42`. A handler that throws completes the call with error 0x11 (the instance
  stops). `Abilities.Natives.Declare(fullName, argc)` lets a program that calls it pass the verifier first.
- **Synchronous natives** (since 0.2.0-dev.29, capability `abilities.natives.sync`, server only):
  `Abilities.Natives.RegisterSync(name, argc, handler)` → `NativeResult { Ok, Reason, Hash }`. The handler
  (`NativeSyncHandler`: `byte (ref NativeCall call)`) runs inside the program's ECALL, in the same simulation step, on
  the thread that runs `impact_simulation` (the server world's thread on a dedicated server, also in the lab's
  forced-parallel window); its return value is what the ECALL pushes. It reads and writes the arguments through the
  call (`GetU32/SetU32`, `GetFloat/SetFloat`, `VariableType`; `Bytes` for advanced mods); `CallOriginal()` throws
  (there is none). No tick-thread API in it, and it must not block: the whole server step waits for it. A sync native
  call over 0.2 ms is logged after it returns, for the first five such calls of the process (a handler's first call
  often is, while .NET compiles it); a handler still inside after a second is named by a watchdog thread while it is
  inside (`the handler of native <name> (owner <n>) has been inside for 1.0 s`), once per call. An exception answers
  0x11 (that instance stops with Error). When the mod unloads, its natives and attachments take no new call from the
  start of the unload, before its `OnUnload` runs, and the unload waits up to 2 ms for a call inside to leave. A call
  still inside after that holds the mod's `OnUnload` and the disposal of its resources back (kiln.log: `mod <id>: its
  unload waits: 1 call(s) still inside its native handlers (kiln.abilities)`); they run in the first Pre after the call
  left, never forced, and a reload's new load waits with them. A mod it depends on waits with it (`its dependent <id>
  still waits`): the deferred unloads keep the order of ordinary ones, dependents first. At shutdown the host waits 5 s,
  then skips the `OnUnload` and disposal of what still waits, dependents first, each named with what it waits for,
  rather than run them under the call. A waiting unload is not a pause: ticks, events and scheduled work still reach
  the mod while it waits; a shutdown that skips `OnUnload` also skips the disposal, so data a mod writes only in
  `OnUnload` may not be written; an `UnloadStarting` step (a service's) that never returns blocks the unload. What the native side retires (bindings, attachment
  sets) also stays until the calls leave. On a server none of this waits in practice: the unload runs in Pre or Post,
  when no `impact_simulation` slice runs. From then on its hash answers 0x1F. A game-state limit is `Ok = false`
  (registry full, Kiln's native slots used up, the name taken or a vanilla native's), a bad name or argc
  `ArgumentException`, the capability off `KilnUnavailableException`. Registered before the server world exists (a
  mod's `OnLoad` at boot), a native is accepted and waits (`Abilities.Natives.StateOf(hash)`: `Waiting`); the world's
  setup puts it into the registry (`Live`) or, with no room left, refuses it (`Refused`: a warning in its mod's log, and a
  `NativeRegistrationRefusedEvent` with `Name`, `Hash`, `Reason` is posted in the next tick); programs that call a
  refused native stop with Error. A taken-off native is `Dead`. Lab (`natives-only`): `PASS pass 1: sync native:
  a program's signal arrives in its start step (0 steps; the suspending native: 1)`, `PASS ... a loop over 5 targets
  with a sync native finishes in 1 step: 5 call(s), sum 10`, `PASS ... unload during a running cast: 0 calls after the
  Pre that removed it`, `PASS registry full is Ok=false after N more sync native(s)`. `Register` (one step later, on
  the tick thread) stays the tool for slow work and tick-thread API.
- **`[ImpactNative]` methods** (since 0.2.0-dev.29): a static C# method with typed parameters is a synchronous native;
  the build (Kiln.ImpactNatives) generates its thunk, its `RegisterSync` registration in the mod's first tick, its typed
  entry in the output's `impact/natives.json` and a `NativeRef` (`Natives.<Name>`). Types, diagnostics and the lab rows:
  docs/kiln/modding/impact.md. Its natives are listed with `Kind = Sync`; a generated registration waiting for its mod's
  first tick holds nothing of a mod whose load context has unloaded.
- **Attachments to the game's programs** (since 0.2.0-dev.29, capability `abilities.natives.attach`, server only):
  `Abilities.Natives.Attach(program, "getTransform", NativeStage.Before | Instead | After, handler, site, priority)` →
  `AttachResult { Ok, Reason, Handle }` (`NativeAttachment`: `State`, `Dispose()`) hooks one vanilla native's calls in one program (at one call site) without
  cloning the program: the registry keeps the game's own (`Programs.Info(id).FromKiln` stays false). The filter
  (program, site; 0 = any) is compared in native code, so other programs' calls never enter managed code. Every
  matching Before runs (highest priority first) and may change arguments, `CallOriginal()` or `Return`; then, if none
  answered, the one Instead for that native, program and site; then, if still undecided, the game's native, once; then
  every After (lowest first; `CallOriginal()` does nothing there). The stages share one call record. Dispose the
  handle to detach (from that Pre on the handler gets no call); a mod's attachments end when it unloads. `Ok = false`:
  program not loaded, site not found, a second Instead, no free Kiln slot. The rows `abilities.natives.sync` and
  `abilities.natives.attach` are decided before the mods' `OnLoad` (Kiln starts Kiln.Abilities right before it loads
  them), so the pattern is the contract's: `if (Capabilities.Is("abilities.natives.attach")) Abilities.Natives.Attach(...)`
  in `OnLoad` (mods/samples/FrostMark). Attached before the world has loaded its
  programs, the program and site are checked then (`State`: `Pending` until then); one that is not there is logged and
  stays off (`Off`). Attachments are checked again in the Pre after any program is registered (kiln.assets or
  `Programs.Register`), so one naming a mod's program that goes in later turns `Active` then (`attachment N on native
  0x… is on: program 0x… is in now`). Detached or unloaded: `Gone`. `Abilities.Status` counts them
  (`AttachmentsPending`, `AttachmentsActive`, `AttachmentsOff`). A game update that
  rebuilds a program changes its sites ("site not found"). `Natives.Wrap` and `OnDamage` are Before attachments on
  every call now (same order and behaviour; with an older kiln-abilities.dll they keep the global dispatcher). Only
  calls of a native are reachable: a point between two natives, or a program rewritten in memory, are not (they need
  registration of vanilla program ids, which `program_register` refuses). Lab: `PASS pass 1: Attach(0x7a120ee8,
  "getTransform", site 0xfcce4e0a): 1 call per cast, 0 for other programs ..., FromKiln False`, `PASS ... the thunk
  counter shows 0 managed transitions for non-matching calls`, `PASS ... stage order: Before x2, Instead, After, in
  recorded order`, `PASS ... a second Instead is refused`, `PASS ... site not found is Ok=false`, `PASS ... detach during
  a running cast: 0 calls after the Pre that removed it`; in `mods/tests/natives-gen-test`: `PASS an attachment made before
  the world to the cooked program: Pending at load, Active once the world's programs are in, 1 call when it ran`, `PASS
  an attachment to a program registered after the readiness check: Pending at load, Off at readiness, Active once the
  program went in, 1 call when it ran`.
- **The ECS bridge** (since 0.2.0-dev.29, capability `abilities.natives.ecs`, server only): inside a sync native's or an
  `[ImpactNative]` method's call, `NativeContext` reads and writes other entities through impact_simulation's own
  accessors, with its job's storage and tracker, so the save and replication see a write as the game's own:
  `TryRead<T>(entity, out value)` for the 21 types of its other_read list and the 72 of other_write (`Actor`, `Faction`,
  `Health`, `Mana`, `Stamina`, `Inventory`, `CurrentTransform`, ...), `TryWrite<T>(entity, in value)` for other_write;
  an attribute (`Health`, `Mana`, ...) then runs the game's formulas (read it, change its values, write it back). Any
  other type, an entity without it, or the bridge off: `false`, with no access. `Root` is the instance's
  `ImpactHierarchy` root, the entity `ImpactOptions.Root` or the game's cast gave it (none for an instance without a
  hierarchy, such as `Abilities.RunProgram` without a root); `Post(action)` queues work to the tick thread as the native's mod. A change raises one
  `ComponentWrittenEvent` per entity and component per step in the next Pre (first before, last after), `Writer`
  `"<modid>/native:<name>"`. The first Kiln native call of each server world checks its iterator against kiln.world's
  view of impact_simulation: kiln.log `impact_simulation's view (kiln.world, session N): ctx + tpl 1, read 6, write 1,
  singletons 21, other_tpl 4, other 93, events 2/14 (...); impact::ImpactSystem at qword 34 (+0x110)`, then the job's
  counts and the registry at that qword; a mismatch turns the bridge off for that world (the natives still run).
  **Its condition: impact_simulation runs serially on the server world's thread.** The game pins CHUNKED programs to the
  world's thread while a byte of the world's storage is set (copied from the world's config; it is set on every
  observed dedicated server, host and client); kiln.abilities reads that byte through sigdb (feature
  `abilities.ecs_pin`: the scheduler's compare at `storage + abilities/impact.pin`, 0x3d17f8 on both shipped
  executables) at the self-check and at every access, together with the calling thread. A cleared pin (the lab's
  `kiln/control/impact.unpin`, or a game update that unpins it) or a call off the world's thread switches the bridge off
  for that world (`impact_simulation does not run serially on the world's thread`, said once), and a build where sigdb
  does not resolve the pin has it off (`symbol-missing`); same-step natives go on either way. With the slices one after
  another on one thread, no two calls touch one entity at once; two workers on one entity are not handled, and need
  this condition. Limits that stay: a write that faults can already have changed state (the guard contains the fault, it
  does not roll it back; the bridge is then off for the world); the write-event queue holds 65,536 and an overflow means
  later writes raise no event (the writes stand); entity ids carry no generation (a reused id names its current
  occupant); a hand-written projection is checked only for its size (use the generated `Ecs.*` types); an attribute's
  eight-byte header cannot be changed (`TryWrite` answers false). The calls' data expires when the call returns. Lab (`mods/tests/natives-gen-test`): `PASS the self-check of the first
  native call`, `PASS TryWrite<Health> inside the native's call is seen by World.TryRead`, `PASS TryRead of a type
  impact_simulation does not declare for other entities returns false with no access`, `PASS one ComponentWrittenEvent
  per entity and component per step, on the tick thread`, `PASS NativeContext.Root is the instance's hierarchy root, as
  ImpactRef.Root reads it`, `PASS NativeContext.Post runs on the owning mod's tick`, `PASS TryWrite of an attribute keeps
  its header ... and the game's formulas run: Health set to <max + 100> reads <max>`, `PASS with the world's pin set (the
  game's default) every bridged call ran on the world's thread`; in abilities-test with `impact.unpin`: `PASS with the
  pin cleared, the ECS bridge is off for this world: 0 of 12 TryRead(s) answered ..., 1 kiln.log line(s) saying so`; and across a restart (a wall torch of the base, CurrentTransform 1/16 m up through a native; the
  first start writes it, a second start of the same lab checks it) `PASS after a restart, the CurrentTransform a native wrote through impact_simulation is in the save`. What the save
  keeps is the game's choice per component (`World.WriteInfo<T>().SaveTracked`: `CurrentTransform`, `Level`, `Fuel` yes;
  `Health`, `Comfort` no on a dedicated server): a write of an untracked component lasts until the world reloads.
- **Built-ins**: `kiln.Log(value)` (one kiln.log line) and `kiln.Signal(value, tag)` → `ImpactSignalEvent`
  (`Tag`, `Value`, `AsInt/AsFloat/AsEntity`, `Impact`, `Site`). Neither suspends.
- **Programs**: ship them as kiln.assets resources (`assets/assets.json`, kind `resource`, type
  `keen::ImpactProgram`, mode `new`; `tools/impact` cooks them). The game fills its ImpactRegistry while the world
  loads (step 2 in the lab); kiln.abilities then verifies and inserts every kiln.assets ImpactProgram that is not in the
  game's own list (the `ImpactRegistryResource` c4933fae-…), and retries programs that wait for natives whenever a
  native is registered or declared. `Abilities.Programs.Register(byte[])` does the same for raw blobs (it returns
  `waiting` while natives or the registry are missing); `Programs.Count/Info/Variables/IdOf/Refresh`. Lab:
  `kiln.abilities selftest: 571/571 programs in the registry pass the verifier (max stack depth 25)` (create
  `kiln/data/kiln.abilities/selftest` to run it).

## Impact program and native contract (runtime side)

`docs/kiln/modding/impact.md`
states the same contract from the tools side (lint codes E_*; the test vectors in `tools/impact/tests/vectors/` give the
runtime verdict of each rule, and the C++ verifier matches all of them).

1. **Packaging.** A program is a plain `keen::ImpactProgram` blob (type hash `0xd4922d88`), exactly the bytes the game
   keeps for a resource: GUID = `programGuid` (+0x04), id (+0x00) = FNV-1a-32 of the 16 GUID bytes (game byte order).
   Mods ship it through kiln.assets: `impact/*.kimp` + `impact/cook.json` are cooked to
   `assets/cooked/impact/<stem>.bin`, listed in `assets/assets.json` as
   `{"kind":"resource","type":"keen::ImpactProgram","part":0,"mode":"new","guid":"…","file":"cooked/impact/<stem>.bin"}`.
   At every server world start kiln.abilities lists the `keen::ImpactProgram` resources kiln.assets serves, verifies
   each GUID the game's ImpactRegistry does not hold yet, and inserts it. `Abilities.Programs.Register(byte[])` is the
   managed path for raw blobs (same verifier). Vanilla GUIDs are never replaced at run time (running instances read
   their program's code live); a boot-time override is kiln.assets' business. Kiln keeps every program it inserted
   (kiln.assets' and registered ones) across worlds of a game session and puts them back into each new world's
   registry once the game has loaded it, asking the registry itself, as a new world's registry can sit at the old one's
   address (#108). Registering the same bytes again succeeds (in a new world it puts the program back), so a mod may
   register at every world start; other bytes under a GUID are refused while a world's registry holds it.
2. **Kiln natives.** Name = `"<modid>.<Name>"` (`modid` as in kiln.mod.json, `Name` = `[A-Za-z0-9_]+`); the ECALL hash
   is FNV-1a-32 over the full UTF-8 name. The engine's registry keeps a 32-byte display name (registerNative traps on
   longer names), so longer names are registered with a truncated display copy; the hash is always over the full name.
   Natives are declared in the mod's `impact/natives.json`
   (`{"format":1,"natives":[{"name","hash","argc","returns","suspends","args":[{"name","type","dir"}],"doc"}]}`,
   args in `args[]` index order). A name whose hash collides with one of the 107 vanilla natives or with another live
   Kiln native is refused (registerNative would overwrite the vanilla native). Built-ins (mod id `kiln`, never
   suspend):
   - `kiln.Log` (`0xc0b137a7`), argc 1: `args[0]` in: any variable handle (logged typed) or a raw integer. Writes one kiln.log line
     (program, impact id, self entity, site). Pushes 1.
   - `kiln.Signal` (`0x38b05baf`), argc 2: `args[0]` in "value": any variable handle (type + up to 64 bytes) or a raw u32;
     `args[1]` in "tag": a raw u32 or a handle to a uint32/sint32 variable. Posts `ImpactSignalEvent` to managed mods
     in the next Pre and pushes 1 at once.

   Managed natives registered with `Natives.Register` run on the tick thread: their ECALL suspends (result byte 1) and
   re-runs the next step, which then pushes the handler's value (`"suspends": true` in natives.json; the result is only
   valid after the resume). `Natives.RegisterSync` and `[ImpactNative]` natives answer inside the call (`"sync": true`).

   **Typed declarations** (since 0.2.0-dev.29). kiln.abilities reads every loading mod's `impact/natives.json` when it
   starts (the profile's enabled Kiln mods and the drop-ins of kiln/mods without `.disabled`; kiln.log: `impact/
   natives.json of N mod(s): T typed and A argc-only declaration(s)`), before any program is verified. An entry with
   `"sync": true` is a typed declaration: each argument's `"type"` (one impact type name, or `"any"`) and `"size"`
   (bytes; omitted = the type's known size) bind, with `"optional"` (may be 0, not connected) and `"raw"` (takes a raw
   integer). Any other entry declares the argc only, as before (its argument types stay notes for the cook). The same
   from C#: `Abilities.Natives.DeclareTyped(fullName, params NativeArg[])`; natively `native_declare_typed`. With a typed
   declaration:
   - the verifier refuses a program whose ECALL pushes (ICONST/ICONST0/ICONST1 right before it) a variable of another
     type or size, a raw value for a variable argument, or nothing for a required one: `E_ARGTYPE: code pc 4: native
     0x0d6eb872 args[1] is variable 2 (type 0xe89f7410, 4 bytes); it takes type 0x9859f31e (4 bytes)`. A call of a
     native declared by argc only and not registered yet passes with a `W_ARGTYPE` warning in kiln.log;
   - every call (sync or managed) is checked before its handler runs: another type or size, a raw value, a handle
     out of the layout or the data: 0x2C; a required argument not connected: 0x18 (the instance stops with Error; the
     handler is not called). This also covers programs registered before the declaration.
   - the cook (`tools/impact`) reports the same type mismatch as an error (`E_ARGTYPE`) instead of `W_ARGTYPE`.
   Lab: `PASS a program passing float32 to an int parameter is refused at registration (E_ARGTYPE)`, `PASS an
   argc-only declaration still warns`, `PASS ... and answers 0x2C at run time once the native is typed: 1 call refused
   0x2C (float32 for int), 1 refused 0x18 (not connected), 0 handler call(s)`, `PASS types
   sint32/float32/bool/Time/EntityId/WorldTransform round trip`.
3. **Arguments.** ECALL pops `argc` (≤ 31) values; `args[0]` = the top of the stack (the last value pushed), which is
   the game's own convention (applyDamage `args[0]` = wasBlocked output, `args[1]` = root attacker, `args[2]` =
   target). A value is a variable handle `0xFFFF0000 | index` (resolved through the native context's
   `dataLayout[index].offsetInBytes`), 0 ("not connected") or a raw u32. In the assembler, `ecall Name(a, b, c)` means
   `args[0] = a`. Kiln natives also get the call-site id (native context +0x58, the editor node id; unique per site).
   Result byte: 0 = ok (the value byte is pushed), 1–3 = suspend (the same ECALL runs again next tick), ≥ 4 = error.
4. **Verification before a program is inserted** (lint itself is offline in `tools/impact`):
   - blob arrays and strings inside the blob; id == FNV-1a(GUID);
   - opcodes 1..30 only, operand words inside the array (BR/BRT/BRF/ICONST/LOAD/GLOAD/STORE/GSTORE 1, COPY/CALL/ECALL
     2, the rest 0); jump targets on instruction starts in the same array; code and codeShutdown both end in HALT and
     never fall off the end;
   - stack depth, from pc 0 at depth 0 in both arrays, over the control-flow graph: IADD..ILEQ pop 2 push 1; BR 0/0;
     BRT/BRF pop 1; ICONST/ICONST0/ICONST1/DUP/LTIME/GLOAD push 1 (DUP needs depth ≥ 1); INC/DEC/TIMEFF 1/1; COPY 0/0;
     ECALL pops argc and pushes 1; GSTORE/POP pop 1; RVM/DSELF/HALT 0/0. The depth at a pc must be the same on every
     path, never below 0, and **never above 31**: the instance stack is 32 u32 slots (createImpactInstance allocates
     0x80 bytes) and slot 31 holds the canary `0xBAADF00D`, which the interpreter checks after every run (fatal when
     overwritten). The header's `stackSize` is not trusted;
   - GLOAD/GSTORE operand = `0xFFFF0000 | index`, index < dataLayout count, variable type one of uint32 `0x32940bec`,
     sint32 `0x9859f31e`, float32 `0xe89f7410`, bool `0xc894953d`, Time `0xdfe4e404`; COPY operands are variable name
     hashes of two present variables of the same type; variable `offsetInBytes + size` inside `data`;
   - every ECALL hash is a vanilla native, a live Kiln native or one declared in a loaded mod's `impact/natives.json`,
     with the matching argc (the blob carries no argc); a typed declaration's argument types and sizes (above);
   - every ECALL site that calls a query native (forEachEntityWithFactionInRange `0x19143416`, destroyFactionQuery
     `0x93e40aa9`, forEachPlayerInRange `0xa8787e70`, destroyPlayerQuery `0x22a62ea4`, entityInRangeWithFaction
     `0x61946152`) is listed in `queryCallIds` (createImpactInstance preallocates query state only for those sites);
   - code and codeShutdown hold at most 65535 words each (pc, sp and branch targets are u16);
   - CALL, RET, LOAD and STORE are refused until their frame semantics are proven at run time (0 uses in the 571
     vanilla programs).

## Events (Kiln's bus, tick thread, Pre)

| Event | When | Writable / cancel |
|---|---|---|
| `ImpactStartingEvent` | a new instance (held one step, see holds) before its first run | variables (`Set`, `Scale`, `Instance`); `Cancel()` destroys its entity |
| `ImpactStartedEvent` | the Pre after an instance was created (configs applied) | observe |
| `ImpactEndedEvent` | an instance reported by Started/Starting no longer exists | observe |
| `ImpactNativeEvent` (`ImpactDamageEvent`, `ImpactBuffEvent`, `ImpactSpawnEvent`) | the Pre after a wrapped vanilla native ran (copy of its args) | observe (rewrite: `Natives.Wrap` / `OnDamage`, job thread) |
| `ImpactSignalEvent` | the Pre after `kiln.Signal` ran | observe |
| `SequenceStartedEvent` / `SequenceEndedEvent` | an actor's `Actor.sequenceRuntimeId` changed | observe |
| `AbilityCastEvent` | a scripted ability passed its checks, before anything is paid | `Cost`, `Reason`, `Cancel()` |
| `AbilityCastedEvent` | the cost was paid, the cooldown started, OnCast is starting | observe |

Events are built only while someone subscribes (the native side collects nothing without interest).

## Native (other services)
`api->service("kiln.abilities", 1)` in `on_ready`. Table: `status`, `set_listener` (one listener: the managed
Kiln.Abilities; it gets every event of the previous step in Pre as an array of 640-byte `KilnAbilityEvent` and returns
its interest mask, `KILN_ABILITY_INTEREST_HOLD` for holds), `hold_filter`, `instance_vars/read/write/info`,
`entity_overrides` (config overrides for the next instance on an entity: by config id, name hash or index),
`program_count/info/vars/register/refresh`, `native_count/at/find/declare/register/unregister/complete/wrap/observe`,
`set_wrap_dispatcher`, `call_original`, `release_owner`, `attr_get/attr_add`, `sequence_state`, `sequence_play`;
appended in 0.2.0-dev.29 (check `header.size`): `native_register_sync` (a native answered inside the call by its own
`fn`, refusals as `KILN_NATIVE_REFUSED_*`), `native_counters` (`KilnNativeCounters`: calls in flight, sync calls,
faults, calls over budget, calls of a removed native, attachment callbacks entered and filters that skipped a call,
calls a typed declaration refused, retirements finished late, watchdog reports, attachments by state), `native_attach` / `native_detach`
(one callback per attachment, `KilnNativeFilter`, stages `KILN_NATIVE_BEFORE / INSTEAD / AFTER`),
`native_declare_typed` (`KilnNativeArg`), `native_state` (`KILN_NATIVE_STATE_*`), `native_attach_state`
(`KILN_NATIVE_ATTACH_*`), `native_ecs_read` / `native_ecs_write` (the ECS bridge inside a call; state in
`KilnNativeCounters.ecs_state`, `KILN_NATIVE_ECS_*`); appended in 0.2.0-dev.30.3 (check `header.size` >= 320):
`item_use` (an item used from a player's slot, [Using an item](#using-an-item-since-020-dev303-mod-api-0213)). `release_owner` must be called on the tick thread (else `KILN_ERR_WRONG_THREAD`): it closes
the owner's natives and attachments to new calls first, waits at most 2 ms for calls inside, and finishes the rest in
a later Pre (`owner N retired K step(s) late: its last native call left`). At the server world's stop it waits up to
the same bound for calls inside (`the server world stops with no Kiln native call inside`).

How it hooks (all fail soft; `kiln.abilities: natives on, programs on, instances on, attributes on, sequences on`):
- `registerNative` (0x996b80) is detoured at boot to capture the game's 107 natives per registry; at the server
  world's first Pre Kiln re-registers applyDamage/applyBuff/spawnEntity (and any wrapped/observed hash) with its own
  thunks that call the game's function, and registers kiln.Log, kiln.Signal and managed natives in free slots
  (registry capacity 256). Thunks run under SEH: a fault in Kiln's part runs the game's native; a fault inside the
  game's native stops that instance (error 0x1f) instead of the process.
- `createImpactInstance` (0x993eb0): new instances (events, holds, moving entity overrides to the instance).
- `runImpact` (0x99c1e0): first-run overrides, holds, the native registry pointer (EcsIterCtx+0x110).
- The ImpactRegistry map (`*(ImpactSystem+8)`, identity hash, linear probing) for program lookups and inserts; the
  instance pool lookup (0x9932f0); `TriggerSequence` (0x369d0); kiln.combat's AttrFind/AttrAdd.

## Impact memory watch
Since 0.2.0-dev.29.19 (inbox 116: a 2 h session ended in slow motion, teleporting and a crash after the game's impact
memory filled up). Each world's `impact::ImpactSystem` takes every impact's stack, hit memory and collision arrays
from one 16 MiB pool. When it is full, every new hit or attack fails (the game logs "[impact] Impact System could not
allocate impact (collisions)" once per lost hit), the world crawls and the game can crash. kiln.abilities watches the
pool read-only (it changes nothing in the game); on a hosting client the server world and the client world are watched
apart and named in each line. Layout and evidence: [docs/re/impact.md](../../re/impact.md) section 10.

What `kiln.log` says:
- Once per world session: `kiln.abilities: impact pool watch on for the server world: 16 MiB, 0.4% used (peak 0.4%),
  3 live impact instances (peak 9); kiln.log warns at 50/75/90%`. A layout check that fails says so in one line and the
  watch stays off for that world; a read that faults switches it off for the process in one line.
- A warning the first time the pool reaches **50 %**, **75 %** and **90 %** in a session: `WARNING: the server world's
  impact memory is 75% full (...; 900 live impact instances, peak 901) ...`, followed by the **top 5 programs** by live
  instances: `top programs by live instances: 734 x 0c3a7176-9336-47a3-ae98-d9433ac5ffbb (the game's generic melee
  hit: weapons, tools, most enemies); ...`. A program that is not in the game's own list is marked "a mod's program".
- At the first 75 % (or 90 %) warning of a session, once: **the 20 oldest live instances of the top program**, one line
  each: the impact id, its age (Kiln notes when each instance was created), the hit entity (on the server world: whether
  it still exists and its template), its `LifeTime` (length, time left, and the enforce/prevent/triggered destroy flags)
  and the attacker/owner (the impact's hierarchy root) with its template. A hit should live about 0.15 s; instances
  hundreds of seconds old with a LifeTime long past its end are the leak.
- `the server world's impact memory is back under 40%` (info) when it falls under 40 % after a 75 % warning.

`kiln/logs/tick-stats.jsonl`: each world's minute line ends with
`"impact":{"used_pct":6.69,"peak_pct":9.37,"capacity_mib":16,"live":23,"live_peak":140}` (bytes in use and their peak
as % of the pool, its size, live impact instances and their peak), absent when the pool could not be read.

`<game>/kiln/control/impacts` (a text file): `dump` logs the top programs and the oldest instances once, while the
game runs (Kiln deletes the file after reading it; checked every 2 s); `off` switches the watch off (no warnings, no
creation times, no `impact` in tick-stats) until the file is removed or says something else.

Costs: createImpactInstance's detour adds one clock read and one lock-free table write (a fixed 256 KiB table, keyed by
the instance's slot so it never grows); each world reads five numbers every 0.5 s; the instance walk runs only at a
warning or a dump.

### Makers and orphaned instances (since 0.2.0-dev.31.33, kiln#116)
How the game ends an instance (evidence: [docs/re/impact.md](../../re/impact.md) section 10, "How an instance ends"):
only through its entity's `Impact` component, when that entity is destroyed or its program runs DSELF. An instance no
live `Impact` names any more is **orphaned**: the game never ends it, and it holds impact memory until the world ends.
Fuzen777's report on kiln#116 showed 875 such melee hits (`0c3a7176-…`) whose hit entities were long gone.

- **Makers.** On the server world (dedicated or hosted) each new instance is looked at in the next step: the hit
  entity's template, its hierarchy root and that one's template, its position, and how long after the world's load and
  after the last teleport (kiln.gameplay) it was made. At most 32 a step; beyond that an even sample (the rest are
  counted as not sampled). The detour itself only adds a wait-free ring write (no lock, no allocation).
- **Orphan counts.** Once a minute each world's pool is walked (at most 8,192 instances, one component read each). While
  there are orphans, `kiln.log` says (a warning):
  `impact pool (server world): 875 of 1458 live impact instances are orphaned (+96 in the last minute): the game never
  ends these (860 with their impact entity gone, 15 whose impact entity runs another instance; 3 more are on the game's
  end list); by program and maker (the maker is known for 812 of them, 612 made within a minute of the world's load or a
  teleport): 843 x 0c3a7176-… made by <hit template> (root <root template>), …`, then what the first look at the
  minute's new instances found (how many had their entity already gone, or an entity that already ran another one, and
  how many owned ones had no `ImpactInitialized` yet) and what a second look one step later found: instances whose
  entity now runs another instance, with the programs and makers of those. That is an observation, not proof of
  reinitialization or of which code changed the entity. Static checks show that the game's impact setup makes no second
  instance while the first lives and is `Initialized`; a full command buffer only delays the tag until a later add
  succeeds ([impact RE](../../re/impact.md), section 10). The melee leak's cause is still unproven. The remaining
  candidate explanations are inferred: a mode-4 destroy (verified to skip the Impact destroy callback; its game caller
  looks like a rollback), or code outside the game interfering with the impact id, removing `Impact` without its normal
  callback, or destroying in mode 4. Neither has been demonstrated as the cause in the reported session. One line when
  the orphans are gone again. The 50/75/90 % warnings and `dump` carry the same line, and each of the 20 oldest instances
  says what the game can still do with it and what made it.
- **Opt-in cleanup.** `kiln/kiln.json`: `"impacts": {"orphanCleanup": true, "orphanCleanupAfter": 60}` (off by default;
  10 to 3600 seconds). On the server world (a dedicated server or the host), every 10 s, an orphan whose impact entity
  has been gone for that long (no `Impact` component, and no entity of that id at all) is put on the game's own end
  list with `impact/ScheduleEnd`, the call the game's `Impact` destroy callback makes, and only when the instance is
  `Initialized`, as the callback asks first. The game ends it at its next
  step: its shutdown code runs, its memory and slot go back. At most 256 per count. Instances whose entity lives (one
  whose `Impact` runs another instance) are left alone: their shutdown code would run on that entity. The minute's line
  says how many it ended and of which programs. Restart the game or server after changing kiln.json.

### Stamina hits of Chain Lightning and Lightning Channel (since 0.2.0-dev.31.33, kiln#116)
The game's `1704a6f1-…` program (four templates: `Base_Player_ApplyStaminaDamage_IntScaling`,
`Player_Spell_ChainLightningT2_ApplyStaminaDamage`, `…T5_…`, `Player_Spell_LightningChannelT4_ApplyStaminaDamage`)
destroys its entity only when its hit empties the target's stamina; every other hit halts and stays for the session
(562 of them at Fuzen777's 50 % warning). kiln.content gives the four templates a 2 s `LifeTime` when the game's
resources come up (before the game reads them), so the game's own lifetime program removes each one after its hit and
the instance ends normally. The hit is done in the program's first run. On by default;
`"impacts": {"staminaLifeTime": false}` in `kiln/kiln.json` switches it off. kiln.log: `gamedata: impacts: 4 of 4
stamina-damage impact templates of Chain Lightning and Lightning Channel get a 2 s LifeTime …`.

## Costs and limits
- Without subscribers the hot paths are one atomic load each (createImpactInstance, runImpact, the three wrapped
  natives); since 0.2.0-dev.29 every native thunk also counts itself in and out (two atomic adds).
- The game's native registry takes 128 natives (half its capacity of 256; measured in the lab on server 26430253),
  107 of them its own: Kiln's built-ins and every mod's `Register`/`RegisterSync` natives share the other 21 (wraps of
  vanilla natives need none). A refused registration says so (`Ok = false`, "native registry full"). A native that was
  taken off keeps its entry for the rest of the process (its hash answers 0x1F); registering the same name again
  reuses it.
- A hold delays the first run of the held programs' new instances by one step; a managed native delays its ECALL by
  one step per call (a loop over 5 targets takes 5 steps; a synchronous native: all in one step); fire-and-forget work
  belongs in `kiln.Signal`.
- A synchronous native's handler holds up `impact_simulation`, and with it the server's step, for as long as it runs.
  Kiln's `createImpactInstance` and `runImpact` hooks wait at most about a millisecond for Kiln's lock: when another
  thread holds it longer, the new instance goes on without Kiln's per-instance work (no hold, no moved entity
  overrides, no Started event), and that instance's run waits one step.
- Programs are verified, never trusted: see the contract. A program is copied into memory that is never freed
  (running instances read their code live).
- Vanilla clients: tooltips and local prediction stay vanilla (a tweaked mana cost or damage shows vanilla numbers in
  the tooltip); new keys need Kiln + the mod on that client.

## Lab test
```sh
export KILN_OUT=<build dir>
dotnet build mods/tests/abilities-test/AbilitiesTest.csproj -c Release -o $KILN_OUT/mods/abilities-test --artifacts-path $KILN_OUT/dotnet
tools/deploy-server.sh ~/srv/enshrouded/labs/<lab> --policy any
mkdir -p ~/srv/enshrouded/labs/<lab>/kiln/data/kiln.abilities && touch ~/srv/enshrouded/labs/<lab>/kiln/data/kiln.abilities/selftest
tools/lab/lab.sh start <lab>
grep -a abilities-test ~/srv/enshrouded/labs/<lab>/kiln/logs/kiln.log    # ... summary: 73 PASS, 0 FAIL
```
It spawns Vukahs and explosions 40+ m from the copied world's flame altar and removes them. The natives v2 rows
(`NativesV2*.cs`, package 06c) run at the end, or alone with `kiln/data/abilities-test/natives-only`; with
`kiln/control/systems.parallel` they run a second time inside a forced-parallel window, and the unload, revive and
retirement rows need `mods/tests/natives-helper` deployed (built like abilities-test). Lab-only
`kiln/control/impact.unpin` (present at start, server build f0d824be only) clears the world's pin byte each Pre, so in
the parallel path `impact_simulation` runs on the game's workers (`LAB (kiln/control/impact.unpin)` in kiln.log); on
every observed dedicated server, host and client the byte is 1 and it runs on the world thread. The unpin rows need a
world of their own (a lab start of their own): a cleared pin, or a call off the world's thread, switches
`abilities.natives.ecs` off for the rest of that world (the serial condition), so the ECS bridge rows
(`mods/tests/natives-gen-test`, `blocks-abilities-test`'s Run rows, FrostMark) run in another start, with the pin as
the game sets it. The full player-free pass is two starts: natives-only with `systems.parallel`, `impact.unpin`,
`impact.lockhold` and `world-stop-row` (abilities-test, natives-helper, and blocks-abilities-test running beside them:
the probe row's count of calls on the game's workers is the game's split of impact_simulation's slice, which depends on
how much Impact work the world holds; blocks-abilities-test's scenarios spawn characters, enemies and hits, and without
them two starts put all 12 probe calls on the world thread; the row's line names the mods loaded), then the rest. With
`kiln/data/abilities-test/world-stop-row` the last row holds a handler and writes
`kiln/data/natives-helper/stop-request`: the shell running the lab then stops the server and reads the order of
`Hold let go` and `the server world stops with no Kiln native call inside` in kiln.log.

The review rows of dev.29 (natives-only with `systems.parallel`, `impact.unpin` and `world-stop-row`): `PASS with
impact_simulation unpinned in the forced window, sync native handlers run on the game's workers: 12 of 12 call(s) off
the tick thread`; `PASS unload asked for while natives-helper's handler is inside (thread: tick): the retirement waits
(nothing retired 1.5 s after the request), the handler finishes with its mod's own state (...), then the mod unloads
(63 ms later)`, the same for a reload with the handler on a worker, each with `the watchdog named the handler while it
was inside` and no call reaching the retired load afterwards; at the world's stop `Hold let go after 3.0 s`, then
`mods stopped 1391 ms after SIGINT`, then `the server world stops with no Kiln native call inside`. On a server the
host cannot take an unload, reload or stop while a handler is inside: the step waits for `impact_simulation`, wherever
it runs, and the host takes requests in Pre and Post. The gate's bounded wait and its deferral are covered by the host
tests (`natives_test` gates, `Kiln.Blocks.Tests` `NativesRetireTests`). The world's setup refusing a native accepted
earlier cannot happen on a dedicated server either (the world's natives are set up before mods load: such a
registration is refused at once, `Ok = false`); it is a client host's case (mods load in the main menu), covered by
`registration_test` and `NativesStateTests`.

The key path without a client: with `"labPort"` in the lab's `kiln/config/network.json`, a fake Kiln client
(tools/nettest's `Client`) that sends `CastRequest("firenova:fire-nova")` on `kiln:abilities` gets
`CastReply ok False reason 'no caster'` (the fake peer has no player entity) and `unknown ability 'nope:unknown'` for
an unknown id: request, server validation and reply work; the cast itself needs a player. In a client the
same mod only registers `/abt status|mana|day|night|vukah|boom|near|seq` for manual checks.

## In a client
Client 26404966 hosting the LOCAL slot 1 character's world offline (`saves: world loaded: slot 0x0002 (world1.ksd)`),
Kiln with FireNova, abilities-test (session commands through `kiln/control/console`, since offline sessions have no
chat) and impactsample.
- **On a client host**: the sigdb resolves unchanged, `the game's ImpactRegistry holds 571 programs (step 2); 3 Kiln
  program(s) from kiln.assets registered` (impactsample's), `instance layout ok`, impactsample's own checks PASS.
- **Key G**: `SESSION cast firenova:fire-nova by 1 (Key), paid 40 mana`, the ring of 7 Fireball explosions on screen,
  the HUD line `Fire Nova [G]: 4.5 s`, a second press gives the toast `Fire Nova: cooldown 3.8 s`. The console
  command `nova` casts too (`… (Command), paid 40 mana`; `/cast` right after: `busy casting`).
- **Damage and credit**: Kiln-spawned explosions collide and credit the root player
  (`applyDamage … attacker 1 target 6976 … result 1`, `damaged 6976 by 1`). Without a `Damage1` config they hit
  for **0** (a Kiln impact has no used item; a staff cast takes its damage from the spell's damageSetup), so FireNova
  passes `Damage1 = FireOnly(10)`: 16 per explosion on a Vukah (85→69→53→29, one crit).
- **Holds do not break collisions**: FireNova holds program 0x7a120ee8 for `ImpactStartingEvent`, and the held
  explosions still hit.
- **Per-cast tweak at night**: the same explosion `AttackMod 2 … damaged 7103 by 1: 111->79` (32) at 23:00 vs 16 at
  12:00.
- **ApplyBuff on the player**: the HUD shows "Healing Over Time" with its VFX and the health bar rises.
- **PlaySequence on the player**: the server sets the player's `Actor.sequenceRuntimeId` to the Fireball cast for
  about 10 steps, then it is cleared: no animation, no mana cost. Cause (docs/re/abilities.md §9):
  the cast's KeepAliveEvent at 0.2 s needs the held-input state InRangeCombat; `HoldInputs` (now the default) holds
  it. Emotes and melee attacks never needed it.
- Enemy attacks show in the same events: the Vukah's swing program 0c3a7176 `applyDamage … attacker 6976 target 1`.

## Client checklist (needs a joined or hosting player)
1. Fire Nova on G: mana −40, the ring of the game's Fireball explosions (VFX on a vanilla client too), enemies in the
   ring take damage credited to the caster (XP, the damage numbers), the caster is not hit; G again within 5 s: the
   "cooldown" toast; `/nova` from chat (also from a vanilla client).
2. Held instances and collisions: with a `ImpactStartingEvent` subscriber (FireNova holds program 0x7a120ee8), do a
   held explosion's first-step collision events still arrive (the enemy takes damage)? If not, per-cast damage tweaks
   belong in `Abilities.OnDamage` (synchronous, no hold).
3. At night FireNova doubles the Fireball explosions' AttackMod: compare the damage numbers with day.
4. `PlaySequence` on a player (`/abt seq greet|dance|fists|whirl|fireball|bow [nohold] [queue]`): done for the
   player's own vanilla client (emotes, whirl, held cast pose; above). Open: a second client watching, and a
   cast that fires the equipped spell (needs the used item in the trigger context).
5. A Kiln-spawned `Explosion_Player_Spell_Fireball_1` next to an enemy near the player (`/abt near`): damage, burn,
   kill credit to the root player.
6. impact-asm's ImpactSample: chain_explosion credited to the player, heal_over_time, signal_projectile.
7. `Abilities.UseItem` on a real player (0.2.0-dev.30.3, issue #110), compared with eating the same food by hand from the
   hotbar, on a dedicated server and in a hosted game: the item count in that slot goes down by exactly one, at the
   consume event and not at the call; the buff's values match a hand use (max health, regeneration and the rest of the
   tooltip, `PlayerStates.BuffsOf` remaining time and level); the client's buff bar shows the buff's effect lines and
   the full time (not half, as the issue saw with values written at `ImpactStartingEvent`); the player's own client
   and a second client see the eating animation; a drink (liquid sequence), a health potion (`SpawnImpact`) and a
   healing food (instant heal plus buff) behave as by hand; a use during an attack or while gliding is `Busy` and
   leaves the player as they were; a use while the player presses a hotbar key in the same step (which one wins).

## The contract (dev.27)

Kiln.Abilities follows [the API contract](../modding/contract.md). Server side (`[ServerOnly]` on the buff calls and
events, as dev.27's buff work set them).

- **Capabilities.** `kiln.abilities` and its sigdb features (`abilities.attributes`, `instances`, `natives`,
  `programs`, `sequences`), lowered when the service is not loaded; `abilities.buffs` and `abilities.buff_list`. All
  of them are reported at Kiln.Abilities' start, the first service tick (`AbilitiesStartup`), before a mod calls
  anything; `abilities.buffs` is refreshed every 25 steps and before each buff call.
- **Errors.** Without the service a call throws `KilnUnavailableException` naming `kiln.abilities` (a
  `NotSupportedException`, as before); `PlaySequence` on a build without sequences names `abilities.sequences`.
  Refusals of the native calls (`Natives.Register`, `Observe`, `Wrap`, config overrides) keep their
  `InvalidOperationException`.
- **Results.** `CastResult` implements `IKilnResult` (`BuffRemoveResult` already did).
- **Threads.** `[TickThreadOnly]` on the calls that touch the world or the game's registries (`RunImpact`,
  `RunProgram`, `Instance`, `SequenceOf`, `PlaySequence`, `ApplyBuff`, `Cast`, `OnDamage`, `Attributes`,
  `Programs.Register`/`Refresh`, `Natives.Register`/`Wrap`, `AbilityCast.Impact`/`PlaySequence`); `Available`,
  `Status`, `IdOf`, `HashOf` are `[AnyThread]`.
- **Events.** `Abilities.Attributes.Add` posts Kiln.Combat's `CombatChangedEvent` (`Attribute.Mana`, `Attribute.Stamina`,
  `Attribute.Health`, `Attribute.SpecialAbility`) when the value changed, as Kiln.Combat's attribute writes do;
  `ImpactInstance.Write` (and `Set`, the typed setters) posts `ImpactVariableChangedEvent` (new: `ImpactId`,
  `ProgramId`, `Self`, `Variable`, `Origin`) when the bytes changed. A write made by a handler while the event is
  dispatched waits for the next step, and an impact change that waited goes out only while the instance is the one
  written ([contract](../modding/contract.md#3-change-events)).
- **Not done in dev.27:** `PlaySequence` keeps its `bool`.
- Tested offline: `managed/tests/Kiln.Contract.Tests/Group8ContractTests.cs` and the conformance rules; the natives
  (sync natives, `[ImpactNative]`, attachments, typed declarations, the ECS bridge) on Kiln.TestKit's fake kiln.abilities
  in `managed/tests/Kiln.TestKit.Tests/ImpactNativesFakeTests.cs` (docs/kiln/modding/unit-tests.md#impact-natives).
