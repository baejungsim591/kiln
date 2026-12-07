/* SPDX-License-Identifier: MIT
 * kiln.loot v2 (v1 since 0.2.0-dev.32.2; v2, the container's random-item count, since 0.2.0-dev.32.28): synchronous edits
 * to a newly generated opened-container/body random-loot context.
 * Published by kiln-content.dll. Server world only, including a host's server world; never client/prediction worlds.
 * Runs on a game JOB thread inside the interaction program, only when NEW random loot is generated, not when an
 * already-generated inventory is reopened, and not for destruction loot or autonomous pickup-spawner loot.
 * Kiln's randomLoot registry has already applied before the game builds this final context. The item's own level
 * range still clamps the result later. Handlers must be fast: no blocking, awaiting, tick-thread APIs or retained
 * call pointers. Source is the actual rolling container/body, not necessarily its original dead enemy.
 * Opener is the actual guest entity: it can be a villager or 0 (unknown), not necessarily a player.
 *
 * The four floats and, from v2, slots_min and slots_max are writable. Each listener sees the previous accepted
 * values in registration order. A non-finite answer is ignored as a whole (its slot bytes too) and counts in refused.
 * A fault preserves all values from before that listener, counts a fault and continues. Negative values and reversed
 * ranges are allowed; gameplay policy belongs to the mod. To set an exact roll level L, set base_level=L and the other
 * three floats to zero. Raising base alone is not a floor when offset/range is negative. No listeners means
 * passthrough with no game-memory reads or writes.
 *
 * v2 (0.2.0-dev.32.28) appends four bytes to the END of KilnLootRoll (40 bytes, v1 was 36), the game's own inputs for
 * how many random items the container gets: slots_min and slots_max (writable), slots_cap and players (read-only).
 * The record's size field says which one a caller got, and it is the only gate: size >= KILN_LOOT_ROLL_V2_SIZE
 * (KILN_LOOT_ROLL_HAS_SLOTS(roll)) means the four bytes are there and a write to the first two is used. A core before
 * v2, or a game build where Kiln could not verify the inputs (status.reserved has KILN_LOOT_STATUS_SLOTS only when it
 * could), passes size 36 and has no such bytes: never read or write past what size says. A v1 listener is called as
 * before (it only knows the first 36 bytes) and cannot change the count. A mod that needs v2 asks
 * api->service("kiln.loot", 2): an older core answers NULL, which is the clean refusal.
 * The game rolls between slots_min and min(slots_cap, slots_max + players - 1) items (with one player slots_min..slots_max,
 * the lower counts likelier; more players raise the upper limit). The container holds slots_cap item slots, and a
 * slots_min above that limit gives NO random items at all. Kiln does not clamp, order or round any of it (mechanism, not
 * policy): a mod that wants an exact count sets slots_min = slots_max and keeps it at or below slots_cap.
 *
 * listen/unlisten/status: any thread. An owner's listeners go when it is revoked. Removal stops future admissions,
 * not a callback already in flight: keep its user data alive until that callback has returned.
 */
#ifndef KILN_LOOT_H
#define KILN_LOOT_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_LOOT_SERVICE "kiln.loot"
#define KILN_LOOT_VERSION 2u /* v2 (0.2.0-dev.32.28) grows KilnLootRoll at its end; the table itself does not grow */

enum { KILN_LOOT_CONTAINER = 1 };

/* KilnLootRoll.size: the v1 record (through range_max) and the v2 record (adds the four slot bytes). */
#define KILN_LOOT_ROLL_V1_SIZE 36u
#define KILN_LOOT_ROLL_V2_SIZE 40u
/* True when this record carries the v2 slot bytes. Test it before every access to them. */
#define KILN_LOOT_ROLL_HAS_SLOTS(roll) ((roll)->size >= KILN_LOOT_ROLL_V2_SIZE)

/* KilnLootStatus.reserved bits (v2; 0 from a v1 core) */
enum { KILN_LOOT_STATUS_SLOTS = 0x1 /* records carry the slot bytes (size 40) on this build */ };

typedef struct KilnLootRoll {
    uint32_t size;       /* 36 (v1 record) or 40 (v2, with the slot bytes below): see KILN_LOOT_ROLL_HAS_SLOTS */
    KilnEntity source;  /* read-only: rolling container/body */
    KilnEntity opener;  /* read-only: actual guest, 0 = unknown */
    uint32_t scene_node; /* read-only: generation-input node, not a registry world-table ID */
    uint32_t kind;       /* read-only: KILN_LOOT_CONTAINER */
    float base_level;    /* writable */
    float level_offset;  /* writable */
    float range_min;     /* writable */
    float range_max;     /* writable */
    /* v2, valid only when KILN_LOOT_ROLL_HAS_SLOTS(roll); the game's inputs for the container's random-item count */
    uint8_t slots_min;   /* writable: the fewest random items */
    uint8_t slots_max;   /* writable: the most random items before the extra for more players */
    uint8_t slots_cap;   /* read-only: the container's item slots; the count never goes above it */
    uint8_t players;     /* read-only: the player count the game scales the upper limit by (at least 1) */
} KilnLootRoll;

typedef void(KILN_CALL* KilnLootFn)(KilnLootRoll* roll, void* user);

typedef struct KilnLootStatus {
    uint32_t size;       /* caller sets sizeof(KilnLootStatus) */
    uint8_t available;   /* signature, layout, world-context helper and owner cleanup resolved */
    uint8_t installed;   /* context-built mid-hook installed */
    uint16_t reserved;   /* v2: KILN_LOOT_STATUS_* bits; 0 from a v1 core */
    uint32_t listeners;  /* currently registered */
    uint64_t calls;      /* server contexts dispatched with a nonempty listener snapshot */
    uint64_t changed;    /* contexts whose final floats differed and were written back */
    uint64_t refused;    /* listener answers containing any non-finite float */
    uint64_t faults;     /* listener faults or unreadable/unwritable hook context */
    char reason[128];    /* NUL-terminated; empty when installed, otherwise why it is off */
} KilnLootStatus;

typedef struct KilnLootApi {
    KilnServiceHeader header; /* { sizeof(KilnLootApi), KILN_LOOT_VERSION } */
    /* fn and out required. UNAVAILABLE: no installed hook/safe owner cleanup; REVOKED: owner is gone. */
    KilnResult(KILN_CALL* listen)(KilnOwner owner, KilnLootFn fn, void* user, KilnHandle* out);
    KilnResult(KILN_CALL* unlisten)(KilnHandle handle); /* NOT_FOUND for a removed/unknown handle */
    KilnResult(KILN_CALL* status)(KilnLootStatus* out);
} KilnLootApi;

#ifdef __cplusplus
static_assert(sizeof(KilnLootRoll) == KILN_LOOT_ROLL_V2_SIZE, "KilnLootRoll v2 layout (managed mirror: Kiln.Content/LootRoll.cs)");
}
#endif
#endif /* KILN_LOOT_H */
