// SPDX-License-Identifier: MIT
// bugs-1206: a service's part of kiln.hooks' owner-retiring path (subscribe_owner_retiring), for services that keep
// registrations of other owners: what a revoked owner registered goes when the core revokes it (a mod unloading, a
// plugin whose start failed, a stopped Greeneye generation), not only when something calls the service's release_owner.
// The observer runs once per revoked owner on the revoking thread (Kiln's tick thread, a client world's thread, or
// before the first tick) with no core lock held. The set of revoked owners lets a later register by one answer
// KILN_ERR_REVOKED (owners are never reused). Header-only: each service DLL keeps its own set.
#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_set>

#include "kiln_api.h"
#include "services/kiln_hooks.h"

namespace kiln::retire {

struct Gone {
    std::mutex mu;
    std::unordered_set<KilnOwner> owners;
};
inline Gone& gone_set() {
    static Gone g;
    return g;
}
// The observer marks the owner first, then releases: a register that races the revoke is refused or released.
inline void mark(KilnOwner owner) {
    if (!owner) return;
    Gone& g = gone_set();
    std::lock_guard lk(g.mu);
    g.owners.insert(owner);
}
inline bool gone(KilnOwner owner) {  // any thread; owner 0 never
    if (!owner) return false;
    Gone& g = gone_set();
    std::lock_guard lk(g.mu);
    return g.owners.count(owner) != 0;
}

// Subscribes `fn` as `self`'s owner-retiring observer (plugin main). False: this core's kiln.hooks has no owner cleanup.
inline bool attach(const KilnApi* api, KilnOwner self, KilnOwnerRetiringFn fn, void* user = nullptr) {
    if (!api || !api->service || !fn) return false;
    const auto* h = static_cast<const KilnHooksApi*>(api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 2));
    KilnHandle sub = 0;
    return h && h->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(h->subscribe_owner_retiring) &&
           h->subscribe_owner_retiring && h->subscribe_owner_retiring(self, fn, user, &sub) == KILN_OK;
}

// Release(owner) on Kiln's tick thread, for a service whose release is the tick thread's: at once when the observer runs
// there, else from a task posted there (it runs before the server world's next Pre, so nothing of the owner's runs in
// a step before it). `now` false forces the task (the observer runs inside one of the service's own calls).
template <void (*Release)(KilnOwner)>
void on_tick(const KilnApi* api, KilnOwner self, KilnOwner owner, bool now = true) {
    if (now && api->on_tick_thread && api->on_tick_thread()) return Release(owner);
    auto task = [](void* user) { Release(static_cast<KilnOwner>(reinterpret_cast<uintptr_t>(user))); };
    if (!api->post || api->post(self, task, reinterpret_cast<void*>(static_cast<uintptr_t>(owner))) != KILN_OK) Release(owner);
}

}  // namespace kiln::retire
