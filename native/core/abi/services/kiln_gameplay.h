/* SPDX-License-Identifier: MIT
 * kiln.gameplay v1: what players (and NPCs) do in the world, as events a mod can watch and, where the server can
 * refuse safely, cancel (Minecraft Forge's PlayerInteractEvent, BlockEvent, ItemCraftedEvent, EntityItemPickupEvent,
 * EntityTeleportEvent, LivingSpawnEvent.CheckSpawn). Evidence: docs/re/gameplay.md. Usage: docs/kiln/services/gameplay.md.
 *
 * Two mechanisms, chosen per action by where the game decides it:
 *  1. Pending ECS events (tick thread, Pre). The game's programs talk through ECS events that sit in per-job buffers
 *     until the next sim step starts and delivers them. In Pre (before that step) kiln.gameplay reads them: craft
 *     requests, interaction attempts, loot interactions, pickups, interaction answers. Subscribers may cancel the
 *     first three; Kiln then neutralizes the pending event before the game delivers it, so the game's own handler
 *     never runs (crafting: nothing is consumed or made; interaction/loot: the record becomes the game's own
 *     DeclinedInteraction, which ends the guest's interaction sequence as when the game refuses).
 *  2. Hooks inside the step (game worker threads): the building core (place block / prop, dismantle, pick up prop),
 *     the terraforming impact, the craft core, and random spawners' queued spawn. No mod code can run there, so the
 *     only synchronous decision is the native zone table below (a protected area denies an action to every player
 *     not on its list). What happened (and what a zone refused) is reported in Post of the same step.
 *  3. Teleports: a watched entity (every player, plus entities passed to watch()) with an unapplied Teleport
 *     component is reported in Pre, before the game's `teleport` program moves it; cancel marks the component
 *     applied (the game removes it without moving), and a subscriber may change the destination.
 *
 * Threads: every callback runs on the tick thread (KILN_GAMEPLAY_PHASE_* says Pre or Post); game state may be read.
 * Native subscribers must unsubscribe (and remove their zones) before they unload. Since 0.2.0-dev.32.24 (bugs-1206)
 * the service also sees owner_revoke (kiln.hooks' owner cleanup: a mod unloading, a plugin whose start failed, a
 * stopped Greeneye generation): from the revoke on, none of that owner's subscribers is called (also in the step that
 * is running when another thread revokes it), they are removed as unsubscribe does, and the owner's later subscribe
 * answers KILN_ERR_REVOKED. Its zones are not removed by the revoke. The managed Kiln.Gameplay unsubscribes per mod.
 * All table functions: tick thread, except status (any thread). A faulting native subscriber is removed (logged).
 * Natural spawns (KILN_GAMEPLAY_SPAWN) run in Post: the creature exists; cancel destroys it before the step returns.
 * Entity creation / destruction (KILN_GAMEPLAY_ENTITY_JOINED / _LEFT): Post, for the categories set with entity_filter.
 *
 * The table only grows at the end; check header.size before using a field added later. */
#ifndef KILN_GAMEPLAY_H
#define KILN_GAMEPLAY_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_GAMEPLAY_SERVICE "kiln.gameplay"
#define KILN_GAMEPLAY_VERSION 1u

/* KilnGameplayEvent.kind; bit (1 << kind) in subscribe's mask. Fields used per kind are listed with each. */
enum {
    /* Pre, once per step, before every other event: lets a subscriber that listens on behalf of others (the managed
     * Kiln.Gameplay) say what it wants. The return value is not a verdict: it becomes the subscriber's mask for kinds
     * 1..31 (bit 0, this kind, stays set). Subscribe with bit 0 to get it. */
    KILN_GAMEPLAY_TICK = 0,
    /* Pre, cancelable. A craft request the game handles this step (CraftRecipeEvent: a player's craft, or a mod's).
     * actor = operator (whose inventory pays and receives: a player, a chest, a villager), target = station (entity
     * with Crafting: a workbench, a villager, the player itself for hand crafting), id = recipe id, amount = how many
     * times, position = station. Cancel: the request is dropped before the game reads it; nothing is consumed. */
    KILN_GAMEPLAY_CRAFT = 1,
    /* Post. The game's craft core ran once (one unit of a craft request, or an automated station's cycle).
     * actor = operator, target = station, id = recipe, id2 = workshop id, result = the game's code (0 crafted, 2 no
     * room for the output, 4 missing materials or requirements, 5 missing crafting props), outputs = the recipe's
     * outputs for one craft, position = station. */
    KILN_GAMEPLAY_CRAFTED = 2,
    /* Pre, cancelable. Someone accepts an interaction offer (AcceptOfferedInteractionEvent; E on a chest, door,
     * workstation, bed, NPC, portal...; villagers send it too). actor = guest, target = host (the entity offering),
     * id = offer id, position = host. Cancel: the attempt becomes the game's DeclinedInteraction. */
    KILN_GAMEPLAY_INTERACT = 3,
    /* Pre. The game's answer to an attempt of the previous step. actor = guest, target = host, id = offer id,
     * op = 1 accepted (InteractionAcceptedEvent) / 0 declined (DeclinedInteraction, incl. ones Kiln made). */
    KILN_GAMEPLAY_INTERACTED = 4,
    /* Pre, cancelable. A loot interaction (LootInteractionEvent: take an item lying in the world, loot all, harvest,
     * gather produce). actor = guest (who receives), target = host (what is looted), id = offer id, op = flags
     * (1 loot all, 2 bypass interaction), position = host. Cancel: becomes a DeclinedInteraction; nothing moves. */
    KILN_GAMEPLAY_LOOT = 5,
    /* Pre. Items arrived in an inventory in the previous step (the game's PickupEvent, the "+N" popup source):
     * looting, harvesting, crafting output, building refunds. actor = receiver (pickedUpBy), target = source entity
     * (0 = none), id = item id, amount = count, extra = target slot's inventory entity, id2 = slot index,
     * op = 1 when hidden in the UI, position = where. */
    KILN_GAMEPLAY_PICKUP = 6,
    /* Post. A building operation of this step. op = KILN_GAMEPLAY_BUILD_*, actor = player, id = item (block /
     * material / prop item), id2 = terraform type (TERRAFORM: 0 remove, 1 add, 2-3 flatten, 4-5 overgrowth, 6-7 decay),
     * target = the prop entity (PICK_UP_PROP), position = where, result = 1 done / 0 the game refused / -1 a zone
     * refused (flags has KILN_GAMEPLAY_F_DENIED, zone = which). */
    KILN_GAMEPLAY_BUILD = 7,
    /* Pre, cancelable. A watched entity is about to be teleported by the game (fast travel, respawn, portal, admin
     * teleport, kiln.world). actor = entity, target = target entity (a spawn point / altar, 0 = none), position =
     * where it is, target_position = the destination (a subscriber may change it: set KILN_GAMEPLAY_F_RETARGET),
     * op = 1 when the game searches the ground near the destination. Cancel: the entity stays. */
    KILN_GAMEPLAY_TELEPORT = 8,
    /* Post. A watched entity was teleported this step (its TeleportCount changed). actor = entity, amount = the new
     * count, position = where it was before, target_position = where it is now. */
    KILN_GAMEPLAY_TELEPORTED = 9,
    /* Post, cancelable. A random spawner (the world's natural enemy / wildlife spawns) created a creature this step.
     * actor = the new entity (0 when a zone refused it), guid = template, position = where. Cancel: the entity is
     * destroyed before the step returns (clients never see it); the spawner treats it as gone. */
    KILN_GAMEPLAY_SPAWN = 10,
    /* Post (or the Post after a tick-thread creation), cancelable for non-players. An entity was created in the server
     * world: by any game path (spawners, NPC logic, loot, child entities, players joining, the save loading) or by
     * Kiln.Spawn. Only categories enabled with entity_filter() are reported. actor = the entity, target = its parent
     * (0 = none), guid = template, op = KILN_GAMEPLAY_ENTITY_* category, extra = 1 when it was created outside the
     * game's sim step (by Kiln: Kiln.Spawn, a service, a mod in Pre/Post), position = where. Cancel: the entity is destroyed again (kiln.spawn), like a canceled natural
     * spawn. (Table v1 size >= offsetof(entity_filter)+8.) */
    KILN_GAMEPLAY_ENTITY_JOINED = 11,
    /* Post, observe. An entity was destroyed (the game's own removal: LifeTime, culling, loot taken, despawns, queued
     * destroys; Kiln.Spawn). Same fields as ENTITY_JOINED, read just before it went. Entities removed in bulk when the
     * world shuts down are not reported. */
    KILN_GAMEPLAY_ENTITY_LEFT = 12,
    /* Pre, cancelable. A player discards an item stack from an inventory (Enshrouded has no world drop: the inventory
     * "destroy" action of a transfer, or the item menu's Trash). Read from the player's PlayerInput against
     * ServerConsumedPlayerInput before inventory_actions handles it. actor = player, extra = the slot's inventory
     * entity, id2 = slot index, id = item id in that slot, amount = count, target = the stack's item entity (gear),
     * op = KILN_GAMEPLAY_DISCARD_*. Cancel: the action is marked consumed, so the game never runs it; the item stays.
     * Since 0.2.0-dev.32.18, while a subscriber listens, from Kiln.Players' held copy of the action in the Pre after it
     * arrived (kiln_gameplay_protect.h, "Held client actions"): the game runs it one step late or never. */
    KILN_GAMEPLAY_DISCARD = 13,
    /* --- since 0.2.0-dev.31.33 (mod API 0.2.30): the actions that need no interaction (kiln.gameplay.protect,
     * kiln_gameplay_protect.h). Read from the player's PlayerInput against ServerConsumedPlayerInput in Pre, like
     * DISCARD; cancel = the action is marked consumed, so the game never runs it. host_kind and object (appended) are
     * set for these and for INTERACT, LOOT and CRAFT. Since 0.2.0-dev.32.18, while protection or a subscriber judges
     * them, from Kiln.Players' held copy in the Pre after the action arrived (kiln_gameplay_protect.h, "Held client
     * actions"): the game runs it one step late or never. --- */
    /* Pre, cancelable. A player moves items between two inventories (InventoryTransferAction One / Half / All /
     * CustomAmount, and the quick stack, move all and action bar / backpack moves its flags make, which the game runs
     * whatever the type byte says; a Destroy of the player's own stack is DISCARD, of another inventory's stack it is
     * refused like a move out of it, with no event). actor = player, target = the source's owner (the player, a chest,
     * a station), extra = the destination's owner, id = item id in the source slot, amount = the count asked for (1,
     * half the stack rounded up, the stack, or the custom amount), op = KILN_GAMEPLAY_TRANSFER_* (ALL for a flag move
     * with another type byte), id2 = the source slot (0-based over the owner's InventorySetup links, 0xFFFFFFFF = not a
     * slot), result = the destination slot (-1 = the game picks), position = the container side's position, host_kind =
     * its kind. The game does not check that the container was opened (distance and "alive" only for a gift). */
    KILN_GAMEPLAY_TRANSFER = 14,
    /* Pre, cancelable. A player sorts a container, switches its area deposit, or upgrades it to a bigger storage.
     * actor = player, target = the container, op = KILN_GAMEPLAY_CONTAINER_*, amount = AREA_DEPOSIT: 1 on / 0 off,
     * id = UPGRADE: the recipe id, position = the container, host_kind = its kind. */
    KILN_GAMEPLAY_CONTAINER_OP = 15,
    /* Pre, cancelable. A Flame Altar action (the altar menu): actor = player, target = the altar (base entity),
     * op = KILN_GAMEPLAY_ALTAR_* (the game's FlameAltarActionType), position = the altar. The game asks only for the
     * user group's CanExtendBase. */
    KILN_GAMEPLAY_ALTAR = 16,
};

/* KilnGameplayEvent.op for KILN_GAMEPLAY_TRANSFER (the game's InventoryActionType) */
enum {
    KILN_GAMEPLAY_TRANSFER_ONE = 0,
    KILN_GAMEPLAY_TRANSFER_HALF = 1,
    KILN_GAMEPLAY_TRANSFER_ALL = 2,
    KILN_GAMEPLAY_TRANSFER_AMOUNT = 3,
};

/* KilnGameplayEvent.op for KILN_GAMEPLAY_CONTAINER_OP */
enum {
    KILN_GAMEPLAY_CONTAINER_SORT = 0,
    KILN_GAMEPLAY_CONTAINER_AREA_DEPOSIT = 1,
    KILN_GAMEPLAY_CONTAINER_UPGRADE = 2,
};

/* KilnGameplayEvent.op for KILN_GAMEPLAY_ALTAR (the game's FlameAltarActionType) */
enum {
    KILN_GAMEPLAY_ALTAR_ABANDON = 0,
    KILN_GAMEPLAY_ALTAR_RECLAIM = 1,
    KILN_GAMEPLAY_ALTAR_REMOVE_WATER = 2,
    KILN_GAMEPLAY_ALTAR_SET_SPAWN = 3,
};

/* KilnGameplayEvent.host_kind, KilnGameplayZone kinds (kiln.gameplay.protect zone_kinds): what an interaction's host is,
 * by Kiln's rules over its components (one bit). */
enum {
    KILN_GAMEPLAY_KIND_NONE = 0u,
    KILN_GAMEPLAY_KIND_CONTAINER = 0x001u, /* an inventory that is neither a player's nor an NPC's, and no station */
    KILN_GAMEPLAY_KIND_DOOR = 0x002u,      /* InteractionToggle with PathGridInteraction (NPCs path through it) */
    KILN_GAMEPLAY_KIND_STATION = 0x004u,   /* FactoryStation or Crafting (workbenches, forges, kilns) */
    KILN_GAMEPLAY_KIND_ALTAR = 0x008u,     /* a Flame Altar (BaseIdComponent) */
    KILN_GAMEPLAY_KIND_BED = 0x010u,       /* InteractionAttachment with ComfortProvider category Bed */
    KILN_GAMEPLAY_KIND_SWITCH = 0x020u,    /* InteractionToggle without PathGridInteraction (levers, torches...) */
    KILN_GAMEPLAY_KIND_PORTAL = 0x040u,    /* TeleportZone / TeleportZoneConnection, or a spawn point that is no altar */
    KILN_GAMEPLAY_KIND_NPC = 0x080u,       /* villagers (NpcCommon / NpcSetup / NpcDialog) */
    KILN_GAMEPLAY_KIND_CREATURE = 0x100u,  /* animals and wildlife (Animal / Wildlife) */
    KILN_GAMEPLAY_KIND_OTHER = 0x80000000u,/* has an interaction offer, none of the above */
    KILN_GAMEPLAY_KIND_ALL = 0xFFFFFFFFu,
};

/* KilnGameplayEvent.op for KILN_GAMEPLAY_DISCARD */
enum {
    KILN_GAMEPLAY_DISCARD_DESTROY = 1, /* InventoryTransferAction with InventoryActionType::Destroy (source slot) */
    KILN_GAMEPLAY_DISCARD_TRASH = 2,   /* ItemAction with ItemActionType::Trash */
};

/* entity_filter() categories and KilnGameplayEvent.op of ENTITY_JOINED / ENTITY_LEFT (template kind via kiln.spawn) */
enum {
    KILN_GAMEPLAY_ENTITY_PLAYER = 0x01u,   /* player entities (1..1023) */
    KILN_GAMEPLAY_ENTITY_CREATURE = 0x02u, /* enemies, animals */
    KILN_GAMEPLAY_ENTITY_NPC = 0x04u,      /* villagers */
    KILN_GAMEPLAY_ENTITY_PROP = 0x08u,     /* Prop_* (chests, stations, decoration, building props) */
    KILN_GAMEPLAY_ENTITY_PICKUP = 0x10u,   /* loose item pickups */
    KILN_GAMEPLAY_ENTITY_OTHER = 0x20u,    /* the rest: VFX, attacks, projectiles, loot containers, spawners, weakspots */
    KILN_GAMEPLAY_ENTITY_ALL = 0x3Fu,
};

/* KilnGameplayEvent.op for KILN_GAMEPLAY_BUILD */
enum {
    KILN_GAMEPLAY_BUILD_PLACE_BLOCK = 1,  /* a voxel blueprint block (walls, floors, ...) */
    KILN_GAMEPLAY_BUILD_PLACE_PROP = 2,   /* a prop item (chest, workstation, torch, bed, ...) */
    KILN_GAMEPLAY_BUILD_DISMANTLE = 3,    /* tear down a built block */
    KILN_GAMEPLAY_BUILD_PICK_UP_PROP = 4, /* pick a placed prop up (target = its entity) */
    KILN_GAMEPLAY_BUILD_TERRAFORM = 5,    /* dig / add / flatten terrain (pickaxe, shovel, terrain tools) */
};

/* KilnGameplayEvent.flags */
enum {
    KILN_GAMEPLAY_F_CANCELABLE = 0x01u, /* returning KILN_GAMEPLAY_CANCEL has an effect */
    KILN_GAMEPLAY_F_CANCELED = 0x02u,   /* canceled so far (by a zone or an earlier subscriber) */
    KILN_GAMEPLAY_F_DENIED = 0x04u,     /* a zone denied it (zone = its id) */
    KILN_GAMEPLAY_F_RETARGET = 0x08u,   /* TELEPORT: set by a subscriber that changed target_position */
    KILN_GAMEPLAY_F_INJECTED = 0x10u,   /* sent by inject() (tests, mods) */
    KILN_GAMEPLAY_F_REPLACED = 0x20u,   /* SPAWN: a spawn_replace rule swapped the spawner's template (guid = the new one) */
};

/* Subscriber verdicts */
enum {
    KILN_GAMEPLAY_KEEP = 0,   /* keep the current state (flags & KILN_GAMEPLAY_F_CANCELED) */
    KILN_GAMEPLAY_CANCEL = 1, /* cancel (cancelable kinds only) */
    KILN_GAMEPLAY_ALLOW = 2,  /* un-cancel, also a zone's denial of a Pre event */
};

typedef struct KilnGameplayItem {
    uint32_t item;  /* item id */
    uint32_t count;
} KilnGameplayItem;

#define KILN_GAMEPLAY_MAX_OUTPUTS 8u

typedef struct KilnGameplayEvent {
    uint32_t size;          /* sizeof(KilnGameplayEvent) */
    uint32_t kind;          /* KILN_GAMEPLAY_* */
    uint32_t flags;         /* KILN_GAMEPLAY_F_* */
    uint32_t zone;          /* zone id that denied it (0 = none) */
    uint64_t step;          /* server-world step */
    KilnEntity actor;
    KilnEntity target;
    uint32_t id;
    uint32_t id2;
    uint32_t amount;
    int32_t result;
    uint32_t op;
    uint32_t extra;
    KilnVec3 position;          /* metres */
    KilnVec3 target_position;   /* metres */
    uint8_t guid[16];           /* SPAWN: template GUID (Windows byte order, as kiln.spawn) */
    uint32_t output_count;
    uint32_t phase;             /* KILN_GAMEPLAY_PHASE_* */
    KilnGameplayItem outputs[KILN_GAMEPLAY_MAX_OUTPUTS];
    /* --- appended in 0.2.0-dev.31.33 (size >= 0xC8; an older kiln.gameplay sends 0xC0) --- */
    uint32_t host_kind;         /* KILN_GAMEPLAY_KIND_* of the host (INTERACT, LOOT, CRAFT: the station; TRANSFER,
                                   CONTAINER_OP: the container side; ALTAR: ALTAR) */
    uint32_t object;            /* the protected object that denied it (kiln.gameplay.protect; 0 = none); BUILD: the
                                   object that refused a PICK_UP_PROP (result -1, F_DENIED) */
} KilnGameplayEvent;

enum {
    KILN_GAMEPLAY_PHASE_PRE = 0,
    KILN_GAMEPLAY_PHASE_POST = 1,
};

/* Return a verdict (KILN_GAMEPLAY_KEEP / _CANCEL / _ALLOW). TELEPORT subscribers may write target_position and set
 * KILN_GAMEPLAY_F_RETARGET. The event pointer is valid during the call only. */
typedef uint32_t(KILN_CALL* KilnGameplayFn)(KilnGameplayEvent* event, void* user);

/* ---- zones: synchronous protection, checked in the game's own code paths ---- */

/* KilnGameplayZone.deny: actions refused to players that are not allowed. */
enum {
    KILN_GAMEPLAY_DENY_BUILD = 0x01u,     /* place blocks and props */
    KILN_GAMEPLAY_DENY_BREAK = 0x02u,     /* dismantle blocks, pick props up */
    KILN_GAMEPLAY_DENY_TERRAFORM = 0x04u, /* dig, add, flatten terrain */
    KILN_GAMEPLAY_DENY_INTERACT = 0x08u,  /* accept interaction offers of hosts inside (open chests, doors, stations) */
    KILN_GAMEPLAY_DENY_LOOT = 0x10u,      /* loot / harvest / pick up hosts inside */
    KILN_GAMEPLAY_DENY_CRAFT = 0x20u,     /* craft at stations inside */
    KILN_GAMEPLAY_DENY_SPAWN = 0x40u,     /* natural spawns (random spawners) inside: for everyone */
    KILN_GAMEPLAY_DENY_ALL = 0x7Fu,       /* every action of v1's first release (kept: mod API's GameplayActions.All) */
    /* since 0.2.0-dev.31.33 (kiln.gameplay.protect present): */
    KILN_GAMEPLAY_DENY_TRANSFER = 0x80u,  /* move items into / out of containers inside, sort, area deposit, upgrade them */
    KILN_GAMEPLAY_DENY_ALTAR = 0x100u,    /* Flame Altar actions on altars inside */
    KILN_GAMEPLAY_DENY_ALL2 = 0x1FFu,     /* every action of 0.2.0-dev.31.33 (kept: its value stays what mods compiled against) */
    /* since 0.2.0-dev.32.17: */
    KILN_GAMEPLAY_DENY_STATION = 0x200u,  /* a production station's buttons (select / resume, use-all, stop, fill from chests,
                                           * water) at stations inside: refused by the managed Kiln.Blocks, which holds the
                                           * client's playerCraftingAction (kiln.playerstate) while something denies it */
    KILN_GAMEPLAY_DENY_ALL3 = 0x3FFu,     /* every action a zone or a protected object can deny (since 0.2.0-dev.32.17) */
};

enum {
    KILN_GAMEPLAY_ZONE_SPHERE = 0,   /* center + radius */
    KILN_GAMEPLAY_ZONE_CYLINDER = 1, /* center x/z + radius, from min.y to max.y */
    KILN_GAMEPLAY_ZONE_BOX = 2,      /* min .. max */
};

enum {
    KILN_GAMEPLAY_ZONE_ALLOW_ADMINS = 0x01u, /* players with the game's admin bit are allowed */
    /* since 0.2.0-dev.32.16 (kiln.gameplay.protect status ranked_zones = 1): the zone takes part in "smallest wins". Of
     * the flagged zones that contain a position, only the one with the smallest volume decides there (a tie: the newest,
     * the higher id), whatever its deny bits: a flagged zone inside a bigger one lifts the bigger one's denies, and a
     * flagged zone may deny nothing (deny 0). Zones without the flag still deny wherever they hold, as before. A table
     * without this support (ranked_zones 0) ignores the bit: ask before relying on it. */
    KILN_GAMEPLAY_ZONE_SMALLEST_WINS = 0x02u,
};

typedef struct KilnGameplayZone {
    uint32_t size;      /* sizeof(KilnGameplayZone) */
    uint32_t deny;      /* KILN_GAMEPLAY_DENY_* */
    uint32_t shape;     /* KILN_GAMEPLAY_ZONE_* */
    uint32_t flags;     /* KILN_GAMEPLAY_ZONE_ALLOW_* */
    KilnVec3 center;
    double radius;
    KilnVec3 min;
    KilnVec3 max;
    const uint64_t* allowed_steam_ids; /* players allowed in this zone (copied) */
    uint32_t allowed_count;
    uint32_t priority;  /* reserved, 0 */
    KilnStr name;       /* copied */
} KilnGameplayZone;

/* ---- diagnostics / mods: send the game's own request events from Kiln's program ---- */

enum {
    KILN_GAMEPLAY_INJECT_CRAFT = 1,    /* CraftRecipeEvent {operator = actor, station = target, recipe = id, amount} */
    KILN_GAMEPLAY_INJECT_INTERACT = 2, /* AcceptOfferedInteractionEvent {guest = actor, host = target, offer = id} */
    KILN_GAMEPLAY_INJECT_LOOT = 3,     /* LootInteractionEvent {guest = actor, host = target, offer = id, flags} */
};

typedef struct KilnGameplayInject {
    uint32_t size;  /* sizeof(KilnGameplayInject) */
    uint32_t kind;  /* KILN_GAMEPLAY_INJECT_* */
    KilnEntity actor;
    KilnEntity target;
    uint32_t id;
    uint32_t amount;
    uint32_t flags; /* LOOT: 1 loot all, 2 bypass interaction */
    uint32_t reserved;
} KilnGameplayInject;

/* ---- recipes (read-only view of the game's recipe registry) ---- */

typedef struct KilnGameplayRecipe {
    uint32_t size;          /* set to sizeof(KilnGameplayRecipe) before calling */
    uint32_t id;
    uint32_t workshop;      /* the workshop (station kind) that offers it; 0 = hand crafting */
    uint32_t input_count;   /* entries in inputs (at most 8 are copied); item 0 = a category input ("any wood") */
    uint32_t output_count;
    uint32_t reserved;
    int64_t duration_ns;    /* crafting time (automated stations; player crafts ignore it) */
    uint64_t required_props; /* crafting props the station needs nearby (mask) */
    KilnGameplayItem inputs[KILN_GAMEPLAY_MAX_OUTPUTS];
    KilnGameplayItem outputs[KILN_GAMEPLAY_MAX_OUTPUTS];
} KilnGameplayRecipe;

enum { KILN_GAMEPLAY_HOOK_HOST_READY=0u, KILN_GAMEPLAY_HOOK_BUILD=1u, KILN_GAMEPLAY_HOOK_CRAFT=2u, KILN_GAMEPLAY_HOOK_TERRAFORM=4u,
       KILN_GAMEPLAY_HOOK_SPAWN=8u, KILN_GAMEPLAY_HOOK_ENTITIES=16u, KILN_GAMEPLAY_HOOK_ALL=31u };
/* A group state: 0 resolved/unused, 1 installed, 2 waiting for safe Pre, 3 refused. */
typedef struct KilnGameplayHookStatus { uint32_t state, installed_targets; char reason[512]; } KilnGameplayHookStatus;

typedef struct KilnGameplayStatus {
    uint32_t size;          /* set to sizeof(KilnGameplayStatus) before calling */
    uint8_t intercept;      /* 1: pending events are read in Pre */
    uint8_t emit;           /* 1: inject works (Kiln's program is registered and the game's emitter resolved) */
    uint8_t craft_hook;     /* 1: the craft core is hooked */
    uint8_t build_hooks;    /* 1: the building core is hooked */
    uint8_t terraform_hook; /* 1: the terraforming impact is hooked */
    uint8_t spawn_hook;     /* 1: random spawners' spawn is hooked */
    uint8_t teleport;       /* 1: Teleport components are watched */
    uint8_t world;          /* 1: a server world steps */
    uint32_t zones;
    uint32_t subscribers;
    uint64_t steps;         /* Pre passes that read pending events */
    uint64_t events_seen;   /* pending records read (all types) */
    uint64_t dispatched;    /* events handed to subscribers */
    uint64_t canceled;      /* Pre events neutralized */
    uint64_t denied;        /* hook operations refused by zones */
    uint64_t hook_records;  /* hook records reported in Post */
    /* --- added after v1's first release (check size) --- */
    uint8_t entity_hooks;   /* 1: createEntity / destroyEntity are hooked */
    uint8_t reserved8[3];
    uint32_t entity_categories; /* KILN_GAMEPLAY_ENTITY_* reported now */
    uint64_t entities_joined, entities_left; /* creations / destructions reported */
    uint64_t entities_filtered; /* seen by the hooks but not in the categories */
    uint8_t discard;        /* 1: discard actions are read from PlayerInput */
    uint8_t reserved9[7];
    uint64_t discards_seen, discards_canceled;
    /* Appended: build_hooks remains boolean. Bits 0..4: blueprint, prop, dismantle, dismantle2, pickup.
     * State 0: idle/resolved, 1: installed, 2: waiting for safe Pre, 3: refused (reason includes partial mask). */
    uint32_t build_hook_state, build_hook_mask;
    char build_hook_reason[512];
    KilnGameplayHookStatus hook_groups[4]; /* craft, terraform, natural spawn, entities (appended) */
} KilnGameplayStatus;

/* component_change ops */
enum { KILN_GAMEPLAY_COMPONENT_ADD = 1u, KILN_GAMEPLAY_COMPONENT_REMOVE = 2u };

typedef struct KilnGameplayApi {
    KilnServiceHeader header; /* { sizeof(KilnGameplayApi), KILN_GAMEPLAY_VERSION } */

    /* kinds_mask: bit (1 << KILN_GAMEPLAY_*). Subscribers run in subscription order. */
    KilnResult(KILN_CALL* subscribe)(KilnOwner owner, uint32_t kinds_mask, KilnGameplayFn fn, void* user,
                                     KilnHandle* out);
    KilnResult(KILN_CALL* unsubscribe)(KilnHandle handle);

    /* Zones. *out_id never 0. Tick thread. */
    KilnResult(KILN_CALL* zone_add)(KilnOwner owner, const KilnGameplayZone* zone, uint32_t* out_id);
    KilnResult(KILN_CALL* zone_update)(uint32_t id, const KilnGameplayZone* zone);
    KilnResult(KILN_CALL* zone_remove)(uint32_t id);
    /* Would `action` (one KILN_GAMEPLAY_DENY_* bit) by `player` at `position` be denied? *out_zone = the zone.
     * Uses the player list of the last Pre. Tick thread. */
    bool(KILN_CALL* zone_denies)(KilnEntity player, KilnVec3 position, uint32_t action, uint32_t* out_zone);

    /* Queues one request event; Kiln's program sends it in the next step, so it is seen (and may be canceled) in the
     * Pre after that, exactly like the game's own. KILN_ERR_UNAVAILABLE without the emitter. Tick thread. */
    KilnResult(KILN_CALL* inject)(const KilnGameplayInject* request);
    /* Adds / removes an entity to the teleport watch list (players are always watched). Tick thread. */
    KilnResult(KILN_CALL* watch)(KilnEntity entity, bool on);

    KilnResult(KILN_CALL* status)(KilnGameplayStatus* out);

    /* Recipes. KILN_ERR_NOT_FOUND: no such recipe / workshop. Tick thread. */
    KilnResult(KILN_CALL* recipe)(uint32_t id, KilnGameplayRecipe* out);
    /* The recipe ids a workshop offers; *out_count = how many (BUFFER_TOO_SMALL when more than capacity). */
    KilnResult(KILN_CALL* workshop_recipes)(uint32_t workshop, uint32_t* out, uint32_t capacity, uint32_t* out_count);

    /* --- added later in v1: check header.size --- */
    /* Which KILN_GAMEPLAY_ENTITY_* categories ENTITY_JOINED / ENTITY_LEFT report (0 = none: the hooks only test a flag).
     * One value for the whole service (the managed Kiln.Gameplay sets the union of what its mods asked for). Any
     * thread. UNAVAILABLE: the entity hooks are off on this build. */
    KilnResult(KILN_CALL* entity_filter)(uint32_t categories);

    /* --- added later in v1: check header.size --- */
    /* Natural-spawn template replacement, decided inside random_spawner's QueueSpawn call (worker thread, from this
     * rule table: no subscriber runs there). A natural spawn of template `from` uses `to` instead with probability
     * `chance` (0..1; the first matching rule that wins its roll applies). One rule per (owner, from, to); chance 0
     * removes it. The spawner keeps its bookkeeping (it gets the new entity's id). The SPAWN event reports the new
     * template and has KILN_GAMEPLAY_F_REPLACED. Zones that deny spawns still win. Any thread.
     * UNAVAILABLE: gameplay.spawn is off on this build. */
    KilnResult(KILN_CALL* spawn_replace)(KilnOwner owner, const uint8_t* from_guid, const uint8_t* to_guid, float chance);
    /* Removes every replacement rule of `owner` (a mod unloading). Any thread. Returns the number removed in *out. */
    KilnResult(KILN_CALL* spawn_replace_clear)(KilnOwner owner, uint32_t* out_removed);

    /* --- added later in v1: check header.size --- */
    /* Queues one change of an interaction-offer component on `entity` (never a player). `hash` must be one of
     * InteractionOfferRuntime 0x78EE0F23, ClientInteractionOffer 0x8598AD86, CheckPlayerInRange 0x50311280 (else
     * INVALID_ARGUMENT). op KILN_GAMEPLAY_COMPONENT_ADD adds it with `size` bytes of `data` (1..256); refused
     * (INVALID_ARGUMENT) when the entity has it already or an add is pending. KILN_GAMEPLAY_COMPONENT_REMOVE removes it (data/size ignored)
     * only if `owner` added it through this call (else NOT_FOUND): the game's own components and other owners' stay.
     * Kiln's program writes the kind-3/4 record in the next step; the engine applies it at the end of that step. There
     * is no answer: read the component back (kiln.world component) a step or two later. Used by the managed
     * Kiln.Gameplay Offers. Tick thread. NOT_FOUND: no such entity. UNAVAILABLE: the program is off on this build.
     * BUFFER_TOO_SMALL: 256 changes are queued already, or this owner's earlier change is pending (retry next step). Queued changes are dropped when the server
     * world goes away. */
    KilnResult(KILN_CALL* component_change)(KilnOwner owner, KilnEntity entity, uint32_t hash, const void* data,
                                            uint32_t size, uint32_t op);
    /* First-use build interest, AnyThread. OK includes waiting for checked safe Pre (see gameplay.build_hooks).
     * UNAVAILABLE: refused for this process. Appended in dev.29: check header.size. */
    KilnResult(KILN_CALL* request_build)(KilnOwner owner);
    /* AnyThread. Records demand; live worlds install at a checked safe Pre. OK includes pending; read group row.
     * Bit mask of KILN_GAMEPLAY_HOOK_*. request_build is equivalent to mask BUILD.
     * groups==0 announces a demand-aware host (no installation). Call during the pre-world pass even with no mods.
     * Without this announcement by the first world (or a legacy status probe), all groups are requested for
     * legacy-host/native-only compatibility. The first-world fallback batches once; ordinary late demand is paced. */
    KilnResult(KILN_CALL* request_hooks)(KilnOwner owner, uint32_t groups);

    /* --- added later in v1 (since 0.2.0-dev.32.16): check header.size --- */
    /* Would `action` (one KILN_GAMEPLAY_DENY_* bit) by `player` be denied anywhere in the sphere (center, radius in
     * metres)? True with *out_zone = the first zone that denies it to the player and overlaps the sphere (touching
     * counts). A radius that is not a finite positive number cannot be checked: true, *out_zone = 0. The same zones,
     * allowed players and player list as zone_denies. KILN_GAMEPLAY_ZONE_SMALLEST_WINS as in zone_denies: a flagged
     * zone's deny is lifted only when the WHOLE sphere lies inside a flagged zone that ranks before it (smaller; a tie:
     * newer) and does not deny the action to the player; any part outside keeps the deny. Plain zones deny wherever they
     * reach. Reads the published zone snapshot: the tick thread, or a game worker thread inside the step (the game's own
     * code paths, as Kiln's hooks), never from another thread. kiln.rules' tool radius asks it so a larger hit never
     * reaches into a zone the hit's point is outside of. */
    bool(KILN_CALL* zone_denies_sphere)(KilnEntity player, KilnVec3 center, double radius, uint32_t action,
                                        uint32_t* out_zone);
} KilnGameplayApi;
#ifdef __cplusplus
static_assert(sizeof(KilnGameplayEvent) == 0xC8 && offsetof(KilnGameplayEvent, host_kind) == 0xC0);
static_assert(KILN_GAMEPLAY_HOOK_HOST_READY==0u);
static_assert(offsetof(KilnGameplayApi, request_build)==128);
static_assert(offsetof(KilnGameplayApi, request_hooks)==136);
static_assert(offsetof(KilnGameplayApi, zone_denies_sphere)==144);
static_assert(sizeof(KilnGameplayApi)==152);
static_assert(sizeof(KilnGameplayHookStatus)==520);
static_assert(offsetof(KilnGameplayStatus, hook_groups)==648);
static_assert(sizeof(KilnGameplayStatus)==2728);
#endif

#ifdef __cplusplus
}
#endif
#endif
