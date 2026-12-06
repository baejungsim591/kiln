/* SPDX-License-Identifier: MIT
 * kiln.creatures v1: what one creature or NPC is and does at runtime, server-authoritative.
 *   1. Catalog: every creature/NPC template (enemy AI, wildlife, animals, villagers): name, kind, faction, level,
 *      arsenal, loot, model reference. Shipped data (offline survey) checked against the engine's template list.
 *   2. Per-entity values with per-owner layers: level (health follows), faction, scale, resistances, speed and damage
 *      factors, XP factor, loot labels/slots, enemy feature switches, home position. The last owner to let go
 *      restores the value the entity had before the first change. Revoked owners and despawned entities are cleaned
 *      up by the service.
 *   3. Private template copies: one entity reads its own copy of a template component (Enemy01BehaviorState,
 *      EnemyArsenalReference, Aggro, EnemyScaling, ...) through its per-entity template slot; fields are set by
 *      reflection path ("aggroSetup.viewRange"). Other entities of the template keep the shared data.
 *   4. Behaviour: AI state changes and target changes as events (observe only), commands sent as the game's own
 *      events (attack target, guard, stop guarding, restore health), a lab-only readiness switch.
 * Evidence: docs/re/creatures.md. Usage: docs/kiln/services/creatures.md.
 *
 * Threads: functions marked "tick" touch game state: the tick thread in Pre or Post (KILN_ERR_WRONG_THREAD
 * otherwise; managed mods always call from there). Catalog reads and status are thread-safe.
 * Entities are server-world ids (KilnEntity). The table only grows at the end; check header.size. */
#ifndef KILN_CREATURES_H
#define KILN_CREATURES_H
#include "../kiln_api.h"
#include "kiln_spawn.h" /* KilnGuid */
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_CREATURES_SERVICE "kiln.creatures"
#define KILN_CREATURES_VERSION 1u

/* KilnCreatureTemplate.kind / KilnCreatureInfo.kind */
enum {
    KILN_CREATURE_NONE = 0,
    KILN_CREATURE_ENEMY = 1,    /* enemy AI (program enemy01): monsters, bosses, summons and companions */
    KILN_CREATURE_WILDLIFE = 2, /* wildlife (program wildlife) */
    KILN_CREATURE_ANIMAL = 3,   /* farm animals and pets (program animal_behavior) */
    KILN_CREATURE_VILLAGER = 4, /* villagers and workshop NPCs (program npc_active_behavior) */
};

/* KilnCreatureTemplate.flags */
enum {
    KILN_CREATURE_T_BOSS = 1u << 0,         /* has Boss */
    KILN_CREATURE_T_PHASES = 1u << 1,       /* has EnemyPhases */
    KILN_CREATURE_T_SAVED = 1u << 2,        /* no DoNotSave: its entities can reach the save */
    KILN_CREATURE_T_GUARDS_PLAYER = 1u << 3, /* guardSetup.canGuardPlayer */
    KILN_CREATURE_T_ALLY = 1u << 4,         /* faction Player or PlayerAlly */
    KILN_CREATURE_T_WEAKSPOT = 1u << 5,     /* Enemy_Weakspot_* child */
    KILN_CREATURE_T_BOSS_BAR = 1u << 6,     /* has BossHealthBar */
    KILN_CREATURE_T_CATALOG = 1u << 8,      /* listed in the shipped catalog */
    KILN_CREATURE_T_LOADED = 1u << 9,       /* the running game has this template (kiln.spawn's template list) */
    KILN_CREATURE_T_RUNTIME = 1u << 10,     /* not shipped: found in the engine's template infos (a kiln.content clone,
                                               or a newer game build); name, kind and GUID only */
};

typedef struct KilnCreatureTemplate {
    uint32_t size; /* set to sizeof(KilnCreatureTemplate) before calling */
    uint32_t kind; /* KILN_CREATURE_* */
    KilnGuid guid;
    char name[128];   /* template name, NUL-terminated */
    char display[64]; /* in-game name when known (the shipped catalog), else "" */
    uint32_t flags;   /* KILN_CREATURE_T_* */
    uint8_t faction;  /* keen::FactionType (0 Environment .. 15 Ancients); 255 = none */
    uint8_t enemy_class; /* 0 Melee, 1 Ranger, 2 Mage, 255 = not an enemy */
    uint8_t loot_slots_min, loot_slots_max;
    uint32_t level, level_max; /* the template's Level attribute (spawners and OverrideLevel change the level) */
    float xp_mod;              /* ExperienceSource.xpMod */
    float scale;               /* ScaleComponent.uniformScale (1 when absent) */
    KilnGuid arsenal;          /* EnemyArsenalReference.arsenal (all zero = none) */
    KilnGuid loot_labels;      /* RandomLoot.defaultLabels */
    KilnGuid model;            /* ModelResource.model: client data, for reference */
    KilnGuid animation_graph;  /* AnimationGraphResourceComponent2: templates that share it share a skeleton family */
} KilnCreatureTemplate;

/* Per-entity values (set / get / reset). `index` is used by KILN_CF_RESIST only. */
enum {
    KILN_CF_LEVEL = 1,         /* number: Level (1..level max); health is re-scaled by the game's enemy_scaling */
    KILN_CF_FACTION = 2,       /* number: keen::FactionType */
    KILN_CF_SCALE = 3,         /* number: ScaleComponent and the transform's scale */
    KILN_CF_XP = 4,            /* number: ExperienceSource.xpMod */
    KILN_CF_LOOT_LABELS = 5,   /* guid: RandomLoot.defaultLabels (a DefaultLootLabelCollection) */
    KILN_CF_LOOT_SLOTS = 6,    /* vec: x = slotsMin, y = slotsMax */
    KILN_CF_LOOT_DISABLED = 7, /* number: RandomLoot.disableRandomLoot (0/1) */
    KILN_CF_RESIST = 8,        /* number: DamageSusceptibility slot `index` (0..18; 1 = Physical, 15 = Fire, ...;
                                  1.0 = normal damage, 0 = immune) */
    KILN_CF_SPEED = 9,         /* number: factor on the Movement speeds (walk, run, sprint, combat, patrol, flee,
                                  sneak, custom, swim, dive) against the values before the first change */
    KILN_CF_DAMAGE = 10,       /* number: DamageMod_Multiplier (DamageMod = base * multiplier + adder) */
    KILN_CF_FEATURES_ON = 11,  /* number: DynamicEnemy01BehaviorState.enabledFeatures (EnemyFeature bit mask) */
    KILN_CF_FEATURES_OFF = 12, /* number: DynamicEnemy01BehaviorState.disabledFeatures */
    KILN_CF_HOME = 13,         /* vec (metres): DynamicEnemy01BehaviorState.homeZonePosition (roaming, return home) */
    KILN_CF_COUNT = 14,
};

typedef struct KilnCreatureValue {
    double number;
    KilnGuid guid;
    KilnVec3 vec;
} KilnCreatureValue;

/* KilnCreatureInfo.flags */
enum {
    KILN_CREATURE_I_AI = 1u << 0,      /* has enemy AI state (DynamicEnemy01BehaviorState) */
    KILN_CREATURE_I_DEAD = 1u << 1,    /* Actor dead bit */
    KILN_CREATURE_I_READY = 1u << 2,   /* Actor IsReadyForGameplay bit (set by the game near players) */
    KILN_CREATURE_I_FORCED = 1u << 3,  /* the lab readiness switch holds this entity ready */
    KILN_CREATURE_I_LAYERS = 1u << 4,  /* some owner changed a value of this entity */
    KILN_CREATURE_I_PRIVATE = 1u << 5, /* reads at least one private template copy */
};

typedef struct KilnCreatureInfo {
    uint32_t size;  /* set to sizeof(KilnCreatureInfo) before calling */
    uint32_t kind;  /* KILN_CREATURE_* of its template (catalog), NONE when unknown */
    KilnGuid template_guid;
    uint32_t flags; /* KILN_CREATURE_I_* */
    uint8_t state;            /* enemy01::State (0 when no enemy AI) */
    uint8_t awareness_state;  /* NetworkEnemy.awarenessState */
    uint8_t faction;          /* 255 = no Faction */
    uint8_t loot_slots_min, loot_slots_max, loot_disabled, pad[2];
    float awareness;
    uint32_t level, level_max;
    int32_t health, health_max;
    float scale, xp_mod, speed_factor, damage_multiplier;
    uint32_t features_template, features_enabled, features_disabled; /* EnemyFeature masks */
    KilnEntity target;  /* SelectedTargets.targets[0] (0 = none) */
    KilnEntity guard;   /* DynamicEnemy01BehaviorState.guardEntityId */
    KilnVec3 home;      /* homeZonePosition (metres) */
    KilnGuid loot_labels;
    uint32_t layers;    /* values changed by owners (count) */
    uint32_t private_copies; /* private template copies (count) */
} KilnCreatureInfo;

/* Events (set_listener). Delivered on the tick thread in Pre, for what happened in the previous sim step. */
enum {
    KILN_CREATURE_EV_STATE = 1,  /* enemy01 SetState: from -> to (condition = the StateCondition that led there, 255 =
                                    unknown) */
    KILN_CREATURE_EV_TARGET = 2, /* SelectedTargets.targets[0] changed: previous -> target (0 = lost) */
};
#define KILN_CREATURE_MASK(kind) (1u << (kind))

typedef struct KilnCreatureEvent {
    uint32_t size; /* sizeof(KilnCreatureEvent) */
    uint32_t kind; /* KILN_CREATURE_EV_* */
    KilnEntity entity;
    uint8_t from, to, condition, pad;
    KilnEntity target, previous;
    uint32_t reserved;
    uint64_t step; /* server-world step it was seen in */
} KilnCreatureEvent;

/* Returns the event kinds it wants next (KILN_CREATURE_MASK bits); 0 = the hooks record nothing. */
typedef uint32_t(KILN_CALL* KilnCreatureListenerFn)(const KilnCreatureEvent* events, uint32_t count, void* user);

/* Commands (sent as the game's events by kiln.creatures' program in the next sim step). */
enum {
    KILN_CREATURE_CMD_ATTACK = 1,     /* AddThreatTargetEvent {attacker = entity, target, threat = value} */
    KILN_CREATURE_CMD_GUARD = 2,      /* StartGuardingEvent {guarding = entity, guarded = target} (follow / protect) */
    KILN_CREATURE_CMD_STOP_GUARD = 3, /* StopGuardingEvent {guarding = entity, guarded = target} */
    KILN_CREATURE_CMD_HEAL = 4,       /* RestoreEnemyHealthEvent {enemy = entity, duration = value seconds} */
    KILN_CREATURE_CMD_CONTROL = 5,    /* RegisterControlledCombatTargetEvent {attacker = entity, target} */
};

/* Villager commands (npc_command): the game's NpcCommandEvent, read by npc_active_behavior; it addresses an NPC by NpcId
 * (FNV-1a-32 of its template GUID, ActiveNpcState.npcId), not by entity.
 *  RESET: teleports the NPC to `position` / `rotation`, makes that its home (ActiveNpcStateSaved.spawnPosition) and restarts its
 *         state machine: what the game does when a player moves a placed NPC with the summon tool.
 *  GOTO:  state Roam, decision WantsToRoam, target = `position`: it walks there (needs the path grid: a player nearby). */
enum { KILN_NPC_CMD_RESET = 0, KILN_NPC_CMD_GOTO = 1 };
typedef struct KilnNpcCommand {
    uint32_t size;      /* sizeof(KilnNpcCommand) */
    uint32_t type;      /* KILN_NPC_CMD_* */
    uint32_t npc_id;
    uint32_t reserved;
    KilnVec3 position;
    float rotation[4];  /* quaternion x y z w; all 0 = identity */
} KilnNpcCommand;

typedef struct KilnCreatureCommand {
    uint32_t size; /* sizeof(KilnCreatureCommand) */
    uint32_t kind; /* KILN_CREATURE_CMD_* */
    KilnEntity entity;
    KilnEntity target;
    float value;
    uint32_t pool; /* ATTACK: threat pool id (HashKey32; 0 = default) */
} KilnCreatureCommand;

/* set_ready modes (lab only: needs the file <game>/kiln/data/kiln.creatures/force-ready) */
enum {
    KILN_CREATURE_READY_GAME = 0,  /* the game decides (default) */
    KILN_CREATURE_READY_FORCE = 1, /* Kiln sets IsReadyForGameplay every Pre: the AI leaves Spawning without a player */
};

typedef struct KilnCreaturesStatus {
    uint32_t size; /* set to sizeof(KilnCreaturesStatus) before calling */
    uint8_t slots;      /* private template copies work (template slot layout resolved) */
    uint8_t ai;         /* state hooks installed */
    uint8_t ready;      /* readiness bit resolved */
    uint8_t arsenals;   /* arsenal registry readable */
    uint8_t reflection; /* field paths resolve (game reflection) */
    uint8_t commands;   /* command program active */
    uint8_t marks;      /* replication marks program active */
    uint8_t lab_ready;  /* the force-ready lab switch file exists */
    uint32_t catalog;          /* catalog entries */
    uint32_t catalog_loaded;   /* of those, loaded by the running game */
    uint32_t engine_creatures; /* engine templates with enemy AI / villager state the shipped catalog lacks (clones);
                                  added to the catalog as KILN_CREATURE_T_RUNTIME entries */
    uint32_t arsenal_count;    /* arsenals in the registry resource (201 on svn 1285601) */
    uint32_t entities;         /* entities with layers or private copies */
    uint32_t layers;           /* active value layers */
    uint32_t private_copies;   /* live private template copies */
    uint32_t pending_free;     /* copies waiting to be freed */
    uint64_t state_changes;    /* SetState calls seen (while someone listens) */
    uint64_t events_delivered;
    uint64_t events_dropped;   /* ring overflow */
    uint64_t commands_sent;
    uint64_t marks_written;    /* components marked for replication by the marks program */
    uint64_t copy_reads;       /* behaviour updates that read a private Enemy01BehaviorState copy (diagnostic) */
    /* ---- since 0.2.0-dev.32.17 (an older service does not write them: zero them before the call) ----
       The two numbers of the game's creature formulas that are in its code, not its data, read from the running exe
       (sigdb creatures.stats, server.d/creature-stats.json); both 0 when that feature is off or a value read as not
       finite or not above 0 (the feature's row says why). */
    float health_growth_per_level;    /* MaxHealth's growth term per level: (1 + level x this)^4 (0.01 on the pinned builds) */
    float attribute_points_per_level; /* a player's expected attribute points per level in an attack's damage (3 there) */
} KilnCreaturesStatus;

/* rules_drain: a unit of work for the tick side */
enum {
    KILN_RULE_WORK_ACTION = 1,    /* id = action id: a rule fired this action during the last sim step */
    KILN_RULE_WORK_CONDITION = 2, /* id = slot: this creature asked for the condition and has no value yet */
    KILN_RULE_WORK_PICK = 3,      /* the creature's attack selection waits for an override */
    KILN_RULE_WORK_GONE = 4,      /* the creature despawned: forget it */
};
typedef struct KilnRuleWork {
    uint32_t kind;
    KilnEntity entity;
    uint32_t id;
    KilnEntity target; /* ACTION: its combat target when the rule fired */
    uint64_t step;
} KilnRuleWork;

/* Payload kinds of Kiln's own arsenal variants ("kiln::npc::Constraint", "kiln::npc::Action") */
enum {
    KILN_RC_CONDITION = 1, /* the slot's published value */
    KILN_RC_BUFF = 2,      /* the creature has the buff (id = buff type id) */
    KILN_RC_TIME = 3,      /* time of day is within [a, b) hours; wraps past midnight when a > b */
    KILN_RC_PHASE = 4,     /* the creature's phase is id (Kiln's phase, or the game's on a body that has them) */
    KILN_RC_JOB = 5,       /* a handler on the job thread (rules_job_handler) */
};
enum {
    KILN_RA_QUEUE = 1,  /* queued to the tick side as KILN_RULE_WORK_ACTION */
    KILN_RA_PHASE = 2,  /* sets the creature's Kiln phase */
    KILN_RA_ATTACK = 3, /* starts the attack with this GUID through the game's own selection */
    KILN_RA_JOB = 4,    /* a handler on the job thread (rules_job_handler) */
};

/* Runs on a job thread inside the sim step. Conditions return nonzero for true; actions ignore the result. `id` is the
 * handler id, `arg` the payload's slot. */
typedef uint32_t(KILN_CALL* KilnRuleJobFn)(KilnEntity entity, uint32_t id, uint32_t arg, void* user);

typedef struct KilnAttackOverride {
    uint32_t size;
    int32_t forced;      /* attack index to start whenever the creature attacks, -1 = none */
    uint32_t allow;      /* bit per attack index (0..31): the game picks among these with its own rules; ~0 = all */
    uint32_t reserved;
} KilnAttackOverride;

typedef struct KilnRulesStatus {
    uint32_t size;
    uint8_t writer;     /* arsenals can be written (registry map and record layout read) */
    uint8_t dispatcher; /* the two hooks' targets resolved */
    uint8_t attacks;    /* the attack override's targets resolved */
    uint8_t rule_hooks; /* installed now */
    uint8_t attack_hooks;
    uint8_t ai_switch;  /* the AI switch's field resolved */
    uint8_t reserved[2];
    uint32_t arsenals;  /* Kiln's arsenals in the registry */
    uint32_t tracked;   /* creatures in the published table */
    uint32_t overrides; /* creatures with an attack override */
    uint32_t ai_off;    /* creatures with their AI switched off by Kiln */
    uint32_t handlers;  /* job-thread handlers */
    uint32_t map_capacity, map_count; /* the registry's lookup map */
    uint32_t reserved2;
    uint64_t constraints, constraints_true; /* Kiln constraints evaluated on job threads, and true */
    uint64_t actions, actions_dropped;      /* Kiln actions fired; lost to a full queue */
    uint64_t selects, selects_forced, selects_filtered; /* SelectAttack calls; forced; attacks refused by an allow mask */
    uint64_t picks_waiting;     /* selections that waited for an override */
    uint64_t followups_refused; /* combo follow-ups refused by an override */
    uint64_t starts, starts_off_override, sequences_refused; /* attacks started; started against an override (rewritten); rule-played attack sequences refused */
    uint64_t pre_ns, pre_calls; /* tick cost so far */
    uint64_t job_ticks, job_calls, job_tick_hz; /* job-thread cost so far (rdtsc, while timing is on) */
} KilnRulesStatus;

/* ---- villager brains (since 0.2.0-dev.31.33; Kiln.Creatures' VillagerCombat, docs/kiln/services/villager-combat.md) ----
 * A villager with a combat body (kiln.content's villagerCombat blocks: an entity with the villager worker's
 * DynamicActiveNpcState and the enemy brain's DynamicEnemy01BehaviorState) has two brains. One moves him at a time: his
 * villager worker is kiln.routines' (a hold with KILN_ROUTINES_HOLD_SKIP_WORKER skips it), his enemy brain is gated here.
 * The enemy brain is OFF from his first step unless an owner turned it on (villager_brain): kiln.creatures puts a Before
 * stage on the game's enemy01 program in the server world (kiln.world's program wraps) that writes the AI switch
 * (DynamicEnemy01BehaviorState.enabled) of every villager in the slice before enemy01 reads it. Until that stage is
 * active (the first world's first steps: kiln.world knows the world's programs from its first Pre) each Pre writes the
 * switch of every villager with a body in the world's index (looked up at each Pre; every 25 steps once kiln.world
 * refused the stage, every 250 while it runs). A mod's AI switch layer (ai_switch off) keeps his brain off too. Nothing
 * of this runs in a start without villager combat bodies (row villagers.combat.body). Kiln never turns a brain on by
 * itself. */

/* KilnVillagerBrainsStatus.state */
enum {
    KILN_VILLAGER_BRAINS_OFF = 0,     /* no villager combat bodies in this start (or no reflection offset for the switch) */
    KILN_VILLAGER_BRAINS_WAITING = 1, /* bodies; the world or its program directory is not there yet: Pre writes only */
    KILN_VILLAGER_BRAINS_PENDING = 2, /* the stage is asked for; kiln.world applies it in the next Pre: Pre writes meanwhile */
    KILN_VILLAGER_BRAINS_ACTIVE = 3,  /* the stage runs before every enemy01 slice */
    KILN_VILLAGER_BRAINS_FAILED = 4,  /* kiln.world refused or disabled the stage (detail): Pre writes only */
};

typedef struct KilnVillagerBrainsStatus {
    uint32_t size;      /* in: sizeof(KilnVillagerBrainsStatus) */
    uint32_t state;     /* KILN_VILLAGER_BRAINS_* */
    uint32_t villagers; /* villagers with a combat body Kiln found in the world (the last scan) */
    uint32_t on;        /* villagers whose enemy brain an owner turned on */
    uint64_t slices;    /* enemy01 slices the stage saw */
    uint64_t villager_slices; /* of them, slices of villagers */
    uint64_t unknown_slices;  /* slices whose archetype kiln.world could not tell (the scan's villagers are gated there) */
    uint64_t stage_writes;    /* switches the stage wrote */
    uint64_t pre_writes;      /* switches Pre wrote */
    char detail[160];         /* in words, NUL-terminated */
} KilnVillagerBrainsStatus;

/* Movement facts (0.2.47): stable Kiln names/values, not game layouts. State/decision numbers are translated from
 * this build's reflected enum names. Snapshot only: no routine, sleep or talk behaviour is changed. */
#define KILN_NPC_STATE_INVALID 0u /* no recognized state */
#define KILN_NPC_STATE_START 1u
#define KILN_NPC_STATE_FIND_BED 2u
#define KILN_NPC_STATE_IDLE 3u
#define KILN_NPC_STATE_DECIDE 4u
#define KILN_NPC_STATE_FIND_TARGET 5u
#define KILN_NPC_STATE_GO_TO_TARGET 6u
#define KILN_NPC_STATE_ROAM 7u
#define KILN_NPC_STATE_SLEEP 8u
#define KILN_NPC_STATE_SITTING 9u
#define KILN_NPC_STATE_INTERACTING 10u
#define KILN_NPC_STATE_SOCIALIZING 11u
#define KILN_NPC_STATE_EATING 12u
#define KILN_NPC_STATE_WAIT_PLAYER 13u
#define KILN_NPC_STATE_AVOID_BUILD_CURSOR 14u
#define KILN_NPC_STATE_AVOID_WATER 15u
#define KILN_NPC_STATE_WATER 16u
#define KILN_NPC_STATE_FINISH 17u
#define KILN_NPC_DECISION_NONE 0u
#define KILN_NPC_DECISION_ROAM 1u
#define KILN_NPC_DECISION_SIT 2u
#define KILN_NPC_DECISION_INTERACT 3u
#define KILN_NPC_DECISION_SOCIALIZE 4u
#define KILN_NPC_DECISION_SLEEP 5u
#define KILN_NPC_DECISION_EAT 6u
#define KILN_NPC_DECISION_IDLE 7u
#define KILN_NPC_INTERACTION_TALKING 1u /* turning to talk, greeting or playing a conversation sequence */
#define KILN_NPC_WALK_REACHED 8u
#define KILN_NPC_WALK_UNREACHABLE 9u
#define KILN_CREATURE_CALM_PLAYERS 0u
#define KILN_CREATURE_CALM_ALL 1u

typedef struct KilnNpcMotionSnapshot {
    uint32_t size;
    KilnEntity entity;
    uint32_t npc_id, state, previous_state, decision, walker_state, path_result, last_result_tick;
    uint32_t interaction_flags, override_roaming_range, flags; /* bit 0: NpcCommon present; bit 1: walker present */
    float roaming_range, roaming_radius, target_radius, bed_radius, closest_player_distance;
    KilnVec3 position, home, current_target, walker_target, original_walker_target;
    char display_name[128]; /* never empty: localized text, catalog, else Villager <entity id> */
    char reason[192]; /* empty on success, exact missing field/capability on failure */
} KilnNpcMotionSnapshot;

typedef struct KilnCreatureCalmResult {
    uint32_t size, slots;
    KilnEntity dropped;
    uint32_t reserved;
    char display_name[128]; /* never empty */
    KilnStr reason; /* process-lifetime text, empty on success */
} KilnCreatureCalmResult;

typedef struct KilnCreaturesApi {
    KilnServiceHeader header; /* { sizeof(KilnCreaturesApi), KILN_CREATURES_VERSION } */

    KilnResult(KILN_CALL* status)(KilnCreaturesStatus* out); /* any thread */

    /* ---- catalog (thread-safe) ---- */
    uint32_t(KILN_CALL* template_count)(void);
    KilnResult(KILN_CALL* template_at)(uint32_t index, KilnCreatureTemplate* out); /* sorted by name */
    KilnResult(KILN_CALL* template_get)(const KilnGuid* guid, KilnCreatureTemplate* out);
    KilnResult(KILN_CALL* template_find)(KilnStr name, KilnCreatureTemplate* out); /* name, display name, GUID text */

    /* ---- per entity (tick) ---- */
    /* NOT_FOUND: no such entity. Fields of components the entity lacks read as 0 / 255. */
    KilnResult(KILN_CALL* inspect)(KilnEntity entity, KilnCreatureInfo* out);
    /* Sets a value as `owner`'s layer (owner 0 = a direct write without layer: not reverted by anyone).
     * UNAVAILABLE: the entity lacks the component; INVALID_ARGUMENT: bad field/index/value. */
    KilnResult(KILN_CALL* set)(KilnOwner owner, KilnEntity entity, uint32_t field, uint32_t index,
                               const KilnCreatureValue* value);
    /* The current value. */
    KilnResult(KILN_CALL* get)(KilnEntity entity, uint32_t field, uint32_t index, KilnCreatureValue* out);
    /* Drops owner's layer(s): field 0 = all fields of that entity; entity 0 = all entities. The value goes back to the
     * next owner's layer or the original. Returns the number of layers dropped in *out_count (may be NULL). */
    KilnResult(KILN_CALL* reset)(KilnOwner owner, KilnEntity entity, uint32_t field, uint32_t index,
                                 uint32_t* out_count);

    /* ---- private template copies (tick) ----
     * component: template component short name ("Enemy01BehaviorState"); path: reflection path inside it
     * ("aggroSetup.viewRange", "combatSetup.cooldownGroups[0].cooldown", "enabledFeatures"), or the same with the
     * component in front ("Enemy01BehaviorState.aggroSetup.viewRange", component then empty). value: text (numbers,
     * true/false, enum names, flag names "A|B" or "+A -B", GUIDs, keen::Time in seconds).
     * The first set makes the copy (from the template's current bytes) and repoints the entity's template slot. */
    KilnResult(KILN_CALL* ai_set)(KilnOwner owner, KilnEntity entity, KilnStr component, KilnStr path, KilnStr value);
    /* Text of the field as this entity reads it now (its copy, else the shared template). *is_private = 1 when the
     * entity reads a private copy of that component. */
    KilnResult(KILN_CALL* ai_get)(KilnEntity entity, KilnStr component, KilnStr path, char* buffer, size_t capacity,
                                  size_t* out_len, uint32_t* is_private);
    /* Drops owner's field overrides (component/path empty = all). When no override is left the slot points at the
     * shared template again and the copy is freed later. *out_count = overrides dropped. */
    KilnResult(KILN_CALL* ai_reset)(KilnOwner owner, KilnEntity entity, KilnStr component, KilnStr path,
                                    uint32_t* out_count);
    /* Rebuilds the private copies of one entity (0 = all) from the shared template's current bytes and re-applies
     * the overrides (after a template data change). *out_count = copies rebuilt. */
    KilnResult(KILN_CALL* ai_refresh)(KilnEntity entity, uint32_t* out_count);
    /* Field list of a template component as JSON ([{"path","type","offset","bytes"}...]); thread-safe once the
     * reflection is resolved. *out_len = full length (BUFFER_TOO_SMALL when capacity is short). */
    KilnResult(KILN_CALL* ai_fields)(KilnStr component, char* buffer, size_t capacity, size_t* out_len);

    /* ---- owners ---- */
    /* Drops everything `owner` set (values, copies, readiness): a mod unloading. Any thread (applied at the next
     * Pre when called elsewhere). Returns what was dropped now (0 when deferred).
     * Since 0.2.0-dev.32.25 (bugs-1206) the service also does this by itself when the core revokes an owner (owner_revoke:
     * a mod unloading, a plugin whose start failed, a stopped Greeneye generation; kiln.hooks' owner cleanup): on the
     * revoking thread, without waiting, the owner's rule job handlers go and their ids are free for another owner; the
     * rest follows on the tick thread before the next Pre. From then on the owner's set, ai_set, set_ready (force),
     * arsenal_define, rules_job_handler, attack_override, attack_pick_arsenal, ai_switch (off), target_prefer and
     * villager_brain (on) answer KILN_ERR_REVOKED. Calling release_owner as well (before or after) is safe. */
    uint32_t(KILN_CALL* release_owner)(KilnOwner owner);

    /* ---- behaviour ---- */
    /* One listener (the managed Kiln.Creatures). NULL removes it. Any thread. */
    KilnResult(KILN_CALL* set_listener)(KilnCreatureListenerFn fn, void* user);
    /* Queues a command (tick). UNAVAILABLE when the command program is not active; BUFFER_TOO_SMALL when 256 are
     * pending. */
    KilnResult(KILN_CALL* command)(const KilnCreatureCommand* cmd);
    /* Lab readiness switch (tick). UNAVAILABLE without the lab switch file. */
    KilnResult(KILN_CALL* set_ready)(KilnOwner owner, KilnEntity entity, uint32_t mode);
    /* The arsenal GUID an entity's enemy AI reads now (its private EnemyArsenalReference copy or the template's), and
     * whether that arsenal exists in the registry (*known). Tick. */
    KilnResult(KILN_CALL* arsenal_of)(KilnEntity entity, KilnGuid* out, uint32_t* known);
    /* Appended: sends the game's NpcCommandEvent in the next sim step (any thread). KILN_ERR_UNAVAILABLE: commands off.
     * Check header.size before calling. */
    KilnResult(KILN_CALL* npc_command)(const KilnNpcCommand* command);

    /* ---- arsenals and rules (appended: check header.size) ----
     * What these are and how a mod uses them: docs/kiln/services/creatures.md "Rules and arsenals". */
    /* Defines or replaces `owner`'s additions to an arsenal, from JSON: { "guid", "from"?, "attacks": [...], "rules": [...] }.
     * A GUID the game knows extends that arsenal for every creature using it; a new one is a new arsenal. Several owners
     * on one GUID merge in the order they arrived. Tick. Parsing and type errors come back at once (INVALID_ARGUMENT,
     * text in error); the arsenal is built and registered at the next Pre with a running world. */
    KilnResult(KILN_CALL* arsenal_define)(KilnOwner owner, KilnStr json, char* error, size_t error_capacity, size_t* out_len);
    /* Drops owner's additions (guid NULL: all of them). The game's own arsenal comes back. Tick. */
    KilnResult(KILN_CALL* arsenal_remove)(KilnOwner owner, const KilnGuid* guid);
    /* The arsenal as the AI reads it now, as JSON: { "guid", "kiln", "attacks": [{ "index", "guid", "sequence" }], "rules", "problems" }.
     * NOT_FOUND: no arsenal with that GUID. Tick. *out_len = full length. */
    KilnResult(KILN_CALL* arsenal_info)(const KilnGuid* guid, char* buffer, size_t capacity, size_t* out_len);
    /* Rebuilds Kiln's arsenals from the game's current data (after a kiln.content change). Tick. *out_count = rebuilt. */
    KilnResult(KILN_CALL* arsenal_refresh)(uint32_t* out_count);
    /* Reads every arsenal of the registry and writes it back through the writer in memory; counts those not byte-equal
     * in their parsed form. A self-check for tests. Tick. */
    KilnResult(KILN_CALL* arsenal_selftest)(uint32_t* out_checked, uint32_t* out_bad);

    /* Work for the tick side: actions the job threads queued, conditions a creature asked for. Tick. Returns the count
     * written. Kiln.Creatures drains this; a native plugin must not while managed Kiln.Creatures runs. */
    uint32_t(KILN_CALL* rules_drain)(KilnRuleWork* out, uint32_t capacity);
    /* Publishes a condition's value for one creature (slot 0..255). It reaches job threads at the next Pre. Tick. */
    KilnResult(KILN_CALL* rules_condition_set)(KilnEntity entity, uint32_t slot, uint32_t value);
    /* Forgets a condition slot on every creature, and its counters. Tick. */
    KilnResult(KILN_CALL* rules_condition_clear)(uint32_t slot);
    /* Times a slot was evaluated on job threads, and came out true. Any thread. */
    KilnResult(KILN_CALL* rules_condition_stats)(uint32_t slot, uint64_t* out_evaluated, uint64_t* out_true);
    /* flags bit 0: run the listener every Pre (conditions and picks due on a schedule); bit 1: time the job-thread
     * side (rules_status job_ticks). Any thread. */
    void(KILN_CALL* rules_pump)(uint32_t flags);
    /* The creature's Kiln phase: FNV-1a of a phase GUID, 0 = none. Tick. */
    KilnResult(KILN_CALL* rules_phase_set)(KilnEntity entity, uint32_t phase);
    KilnResult(KILN_CALL* rules_phase_get)(KilnEntity entity, uint32_t* out_phase);
    /* Counters and what resolved. Any thread. */
    KilnResult(KILN_CALL* rules_status)(KilnRulesStatus* out);
    /* Handler for KILN_RC_JOB / KILN_RA_JOB kinds, id 1..63, on the game's job threads inside the sim step: read only what is
     * safe there, call no tick API, return fast. NULL removes it. Removed when `owner` is released. Any thread.
     * Since 0.2.0-dev.32.25 (bugs-1206): also removed when the core revokes `owner` (see release_owner); KILN_ERR_REVOKED
     * for a revoked owner's new handler; NULL leaves another owner's handler for that id in place (KILN_OK). */
    KilnResult(KILN_CALL* rules_job_handler)(KilnOwner owner, uint32_t id, KilnRuleJobFn fn, void* user);

    /* Attack override of `owner` for one creature; the newest owner's wins. override NULL drops owner's. A forced attack is
     * what the creature starts next whenever the game decides to attack, on every start path. Tick.
     * KILN_ERR_INVALID_ARGUMENT: `forced` is not an attack index of the arsenal the creature reads now;
     * KILN_ERR_UNAVAILABLE: overrides are off on this build, or (forced) the creature has no arsenal. */
    KilnResult(KILN_CALL* attack_override)(KilnOwner owner, KilnEntity entity, const KilnAttackOverride* override);
    /* Marks an arsenal as "picked by code": until a creature using it has an override (even an empty one), its attack
     * selection answers "nothing available" and asks the tick side (KILN_RULE_WORK_PICK). Tick. */
    KilnResult(KILN_CALL* attack_pick_arsenal)(KilnOwner owner, const KilnGuid* arsenal, uint32_t enabled);
    /* The game's AI switch for one creature (DynamicEnemy01BehaviorState.enabled), a layer of `owner`: off while any owner
     * wants it off. Body, sequences and damage keep running; decisions and target upkeep stop. Tick. */
    KilnResult(KILN_CALL* ai_switch)(KilnOwner owner, KilnEntity entity, uint32_t enabled);
    /* 1 when the AI runs, 0 when it is off. Tick. */
    KilnResult(KILN_CALL* ai_switch_get)(KilnEntity entity, uint32_t* out_enabled);
    /* Holds `target` as the creature's combat target for `seconds`: the game keeps a target while its next allowed change
     * lies ahead, and Kiln re-asserts both every Pre. target 0 lets go. Send a threat through `command` too, so that the AI
     * stays in Combat. Released with `owner`. Tick. */
    KilnResult(KILN_CALL* target_prefer)(KilnOwner owner, KilnEntity entity, KilnEntity target, float seconds);

    /* ---- since 0.2.0-dev.31.33: villager brains (see above). A reader checks header.size before these. ---- */

    /* A villager's enemy brain on (on 1) or off (0) as a layer of `owner`: on while any owner wants it on and no AI
     * switch layer is off. An on counts from the next Pre, so it starts on the same step as a kiln.routines hold asked
     * with it (an order comes after every native Pre of its step); an off is written now. Then every enemy01 slice
     * writes the switch (Pre does while the stage is not active). Off is the default.
     * Released with `owner`; ends with the entity or the world. KILN_ERR_INVALID_ARGUMENT: owner 0; KILN_ERR_NOT_FOUND:
     * no such entity; KILN_ERR_UNAVAILABLE: he is no villager with a combat body (no DynamicActiveNpcState or no
     * DynamicEnemy01BehaviorState), or the start has no villager combat bodies. Tick. */
    KilnResult(KILN_CALL* villager_brain)(KilnOwner owner, KilnEntity entity, uint32_t on);
    /* The gate's state and counters. Any thread. */
    KilnResult(KILN_CALL* villager_brains_status)(KilnVillagerBrainsStatus* out);

    /* ---- since 0.2.0-dev.32 round 3 (the Gate; check header.size >= offsetof(KilnCreaturesApi, gate_below) + sizeof(void*)) ----
     * The Gate's layer of a per-entity value (creatureState, docs/kiln/services/gate.md): one Kiln layer kept above every
     * owner's layer of `set`, whatever their order (the two stacks: owners' layers are the old stack beneath it). Only
     * kiln.combat's creatureState binder calls it, with its own owner. value NULL drops the Gate's layer (the value
     * beneath comes back). UNAVAILABLE: the entity lacks the component; INVALID_ARGUMENT: bad field/index/value. Tick. */
    KilnResult(KILN_CALL* gate_set)(KilnOwner service, KilnEntity entity, uint32_t field, uint32_t index,
                                    const KilnCreatureValue* value);
    /* The value beneath the Gate's layer: the top owner layer, else the value before the first change, else the value
     * now (no layer at all). Tick. */
    KilnResult(KILN_CALL* gate_below)(KilnEntity entity, uint32_t field, uint32_t index, KilnCreatureValue* out);
    /* 0.2.47. Tick thread, between steps; exact reflected field sizes/layouts required, otherwise UNAVAILABLE.
     * NOT_FOUND: no villager/identity/position. UNAVAILABLE: required home/template fields cannot be read.
     * No pointers to game memory escape. */
    KilnResult(KILN_CALL* npc_motion)(KilnEntity entity, KilnNpcMotionSnapshot* out);
    /* Tick thread. Latest pending GoTo for this owner/NPC replaces its previous one, without a quota. Another owner's
     * pending command is not replaced. Does not force Idle/awake, widen the leash, or move the home. */
    KilnResult(KILN_CALL* npc_go_to)(KilnOwner owner, KilnEntity entity, KilnVec3 position);
    /* Tick thread. Withdraw this owner's pending command (OK), or NOT_FOUND. Already emitted events cannot be recalled.
     * Requests are dropped at world stop and owner retirement. No command of another owner is removed. */
    KilnResult(KILN_CALL* npc_go_to_drop)(KilnOwner owner, KilnEntity entity);
    /* Synchronous, tick thread between steps: clear player-only/all fights through attributed synchronous Gate writes and
     * leave Combat when no target remains. No delayed pretend-success; unavailable tracked writes refuse. */
    KilnResult(KILN_CALL* calm)(KilnOwner owner, KilnEntity entity, uint32_t scope, KilnCreatureCalmResult* out);
    /* Tick thread: readiness of calm, with a process-lifetime reason. No writes. */
    KilnResult(KILN_CALL* calm_ready)(KilnStr* reason);
} KilnCreaturesApi;

#if defined(__cplusplus) && (defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__))
static_assert(sizeof(KilnVillagerBrainsStatus) == 216, "KilnVillagerBrainsStatus (managed mirror: Kiln.Creatures/GameVillagerCombat.cs, VillagerBrainsNative.Status)");
#endif

#ifdef __cplusplus
}
#endif
#endif
