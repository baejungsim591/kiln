// SPDX-License-Identifier: MIT
// gate: binder creatureState (read-only observations of qualified environment health changes)
#pragma once
#include "services/kiln_combat.h"
namespace kc::environment {
struct Snapshot {
    int32_t health = 0;
    KilnVec3 position{};
    bool instant = false, instant_known = false;
};
using Read = bool (*)(KilnEntity, uint32_t kind, Snapshot *);
void ready(const KilnApi *, KilnOwner, Read, bool qualified_health);
void tick();
void world_closed();
void shutdown();
KilnResult release(KilnOwner);
void close_owner(KilnOwner);  // bugs-1206: admission only, any thread, never waits (Subscriptions::close_owner)
KilnResult KILN_CALL subscribe(KilnOwner, KilnEnvironmentDamageFn, void *, KilnHandle *);
KilnResult KILN_CALL unsubscribe(KilnOwner, KilnHandle);
KilnResult KILN_CALL status(uint32_t *);
bool guarded(KilnEnvironmentDamageFn, const KilnEnvironmentDamage *, void *);
} // namespace kc::environment
