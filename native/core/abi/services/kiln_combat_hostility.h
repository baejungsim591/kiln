/* SPDX-License-Identifier: MIT
 * kiln.combat.hostility v1 (Kiln 0.2.0-dev.31.33, mod API 0.2.30): which players' attacks can hit which players.
 * Evidence: docs/re/admin-protect.md section 1. Usage: docs/kiln/services/combat.md ("Player against player").
 *
 * The game never lets one player's attack hit another: its faction leaves make the player side (Player, AutomatedPlayer,
 * PlayerAlly) friends and never enemies, and the impact natives that pick an attack's targets ask them. With a hostile
 * pair declared here, Kiln's Before attachments on those natives (kiln.abilities native_attach, server world only) answer
 * "enemy" for that pair, so the hit goes through the game's own damage path (armour, reactions, numbers, the hit
 * events, god mode and kill credit as for any hit). Every other call runs the game's code untouched.
 *
 * Groups are numbers an owner gives players (1..KILN_HOSTILITY_MAX_GROUP); Kiln knows no teams. hostile(a, b) is true
 * when ANY owner gave both players a group (a != b: no one hits themself) and declared that pair of its groups hostile.
 * Both ends resolve to a player: an attack entity through its ImpactHierarchy root (read with the program's own
 * accessor), a target as itself or its root. Nothing is wrapped while no owner has a hostile pair and a grouped player:
 * the attachments come and go with the first and the last pair (no cost then).
 *
 * Wrapped (v1): isEnemy (0x79b5a97b) -> true for a hostile pair; isFriend (0xac31b17d) -> false for it; filterFriends
 * (0xd6bb2b78) -> a hostile player is removed by its "friends" form and kept by its "enemies" form (sigdb feature
 * combat.pvp); filterFaction (0xf56c44f1) and hasFaction (0x695e7565) -> a hostile player counts as a member of a
 * mask that holds any faction the game makes an enemy of players (combat.pvp.masks). The faction-mask range queries
 * (forEachEntityWithFactionInRange, entityInRangeWithFaction) and summons' AI targeting are not wrapped in v1.
 *
 * Players are entities 1..1023; an owner's groups of a player end when kiln.players reports the player left (or a
 * new player joined with that entity), when the server world stops (pairs stay), and with clear_owner (an owner
 * unloading). Threads: tick thread unless marked; the attachments read an immutable snapshot the tick thread publishes
 * (lock-free; nothing is freed while a step runs), is_hostile and status take a short lock against Post's frees.
 * The table only grows at the end; check header.size before using a member added later. */
#ifndef KILN_COMBAT_HOSTILITY_H
#define KILN_COMBAT_HOSTILITY_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_HOSTILITY_SERVICE "kiln.combat.hostility"
#define KILN_COMBAT_HOSTILITY_VERSION 1u
#define KILN_HOSTILITY_MAX_GROUP 4095u

/* KilnHostilityStatus.attach[] index */
enum {
    KILN_HOSTILITY_IS_ENEMY = 0,
    KILN_HOSTILITY_IS_FRIEND = 1,
    KILN_HOSTILITY_FILTER_FRIENDS = 2,
    KILN_HOSTILITY_FILTER_FACTION = 3,
    KILN_HOSTILITY_HAS_FACTION = 4,
    KILN_HOSTILITY_NATIVE_COUNT = 5,
};

typedef struct KilnHostilityStatus {
    uint32_t size;          /* set to sizeof(KilnHostilityStatus) before calling */
    uint8_t natives;        /* 1: isEnemy, isFriend and filterFriends can be wrapped here (sigdb combat.pvp, kiln.abilities) */
    uint8_t masks;          /* 1: filterFaction and hasFaction can be wrapped (combat.pvp.masks) */
    uint8_t area_queries;   /* 0 in v1: the faction-mask range queries are not wrapped */
    uint8_t attached;       /* 1: the attachments are in now (a hostile pair and a grouped player exist) */
    uint32_t hostile_pairs; /* group pairs declared now, all owners */
    uint32_t grouped;       /* (owner, player) groups set now */
    uint32_t owners;        /* owners with a group or a pair */
    uint32_t reserved;
    uint64_t hits_made;     /* answers the attachments changed to "enemy" (or kept a hostile player) since start */
    uint64_t calls;         /* attachment calls entered since start */
    uint32_t attach_state[KILN_HOSTILITY_NATIVE_COUNT]; /* KILN_NATIVE_ATTACH_* per native, 0 = none */
    uint32_t enemy_mask;    /* the factions isEnemyFaction makes enemies of a Player (bit per FactionType), read from
                               the game's own leaf at start */
    char reason[256];       /* why natives or masks are 0 ("" when both are 1), NUL-terminated */
} KilnHostilityStatus;

/* One census row: a wrapped native called by a program whose own entity resolved to a player (census on). */
typedef struct KilnHostilityCensusRow {
    uint32_t native;    /* KILN_HOSTILITY_* */
    uint32_t program;   /* the calling program's id (FNV-1a-32 of its GUID) */
    uint32_t site;      /* the ECALL's call-site id */
    uint32_t calls;     /* calls seen */
    uint32_t players;   /* of those, calls with a player among the tested entities */
    uint32_t reserved;
} KilnHostilityCensusRow;

typedef struct KilnCombatHostilityApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatHostilityApi), KILN_COMBAT_HOSTILITY_VERSION } */

    /* Puts `player` (1..1023) in `owner`'s group `group` (1..KILN_HOSTILITY_MAX_GROUP); 0 clears it.
     * INVALID_ARGUMENT: group out of range, or not a player entity. WRONG_THREAD: not the tick thread. */
    KilnResult(KILN_CALL* set_group)(KilnOwner owner, KilnEntity player, uint32_t group);
    /* Declares (hostile = true) or withdraws `owner`'s pair (group_a, group_b), symmetric; group_a == group_b is
     * friendly fire inside a group. INVALID_ARGUMENT: a group outside 1..KILN_HOSTILITY_MAX_GROUP. */
    KilnResult(KILN_CALL* set_hostile)(KilnOwner owner, uint32_t group_a, uint32_t group_b, bool hostile);
    /* Withdraws every group and pair of `owner`. Since 0.2.0-dev.32.24 (bugs-1206) the service also does this by itself
     * on the tick thread when the core revokes an owner (owner_revoke; kiln.hooks' owner cleanup), and from then on the
     * owner's set_group and set_hostile answer KILN_ERR_REVOKED. */
    KilnResult(KILN_CALL* clear_owner)(KilnOwner owner);
    /* Any thread. The effective answer for two players (any owner): `attacker` is the attacking player (an attack
     * entity's root), `target` the player hit. False for anything that is not a player entity. */
    bool(KILN_CALL* is_hostile)(KilnEntity attacker, KilnEntity target);
    /* Any thread. */
    KilnResult(KILN_CALL* status)(KilnHostilityStatus* out);
    /* `owner`'s group of `player`, 0 = none. */
    uint32_t(KILN_CALL* group_of)(KilnOwner owner, KilnEntity player);
    /* Census of the wrapped natives' callers (labs, docs/re/admin-protect.md 1.2): on = 1 starts it (clears the rows),
     * 0 stops it. Rows are recorded only while the attachments are in. */
    KilnResult(KILN_CALL* census)(uint32_t on);
    /* Copies up to `capacity` rows; *out_count = how many there are (BUFFER_TOO_SMALL when more than capacity). */
    KilnResult(KILN_CALL* census_rows)(KilnHostilityCensusRow* out, uint32_t capacity, uint32_t* out_count);
} KilnCombatHostilityApi;

#ifdef __cplusplus
static_assert(sizeof(KilnHostilityStatus) == 320, "KilnHostilityStatus layout");
static_assert(sizeof(KilnHostilityCensusRow) == 24, "KilnHostilityCensusRow layout");
static_assert(sizeof(KilnCombatHostilityApi) == 8 + 8 * sizeof(void*), "KilnCombatHostilityApi layout");
}
#endif
#endif
