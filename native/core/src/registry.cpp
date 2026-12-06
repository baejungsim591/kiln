// SPDX-License-Identifier: MIT
#include "registry.h"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "guard.h"
#include "log.h"

namespace kiln::hooks::seh {
// hooks_seh.cpp: the observer call under a structured-exception guard (false = it faulted).
bool call_owner_retiring(void(KILN_CALL* fn)(KilnOwner, void*), KilnOwner retiring, void* user, unsigned long* code);
}  // namespace kiln::hooks::seh

namespace kiln::reg {
namespace {

struct RetiringSub {
    KilnHandle handle;
    KilnOwner owner;  // the observer
    OwnerRetiringFn fn;
    void* user;
    std::atomic<bool> live{true};
};

struct Task {
    KilnOwner owner;
    KilnTaskFn fn;
    void* user;
};

std::mutex g_mutex;
std::unordered_map<KilnOwner, std::string> g_owners;  // live owners
std::unordered_set<KilnOwner> g_host_owners;          // the live ones owner_create_managed_host made
std::unordered_map<KilnOwner, uint32_t> g_grants;     // KILN_OWNER_GRANT_* of live owners that hold any
KilnOwner g_next_owner = 1;
KilnHandle g_next_handle = 1;
std::vector<std::shared_ptr<TickSub>> g_tick[2];
std::vector<std::shared_ptr<LogSub>> g_log;
std::atomic<uint64_t> g_version{1};
std::atomic<size_t> g_log_count{0};
std::vector<std::shared_ptr<RetiringSub>> g_retiring;  // under g_mutex

std::mutex g_task_mutex;
std::vector<Task> g_tasks;

void bump() { g_version.fetch_add(1, std::memory_order_acq_rel); }

}  // namespace

KilnOwner owner_create(std::string_view id) {
    std::lock_guard lock(g_mutex);
    const KilnOwner o = g_next_owner++;
    g_owners.emplace(o, std::string(id));
    return o;
}

KilnOwner owner_create_managed_host(std::string_view id) {
    std::lock_guard lock(g_mutex);
    const KilnOwner o = g_next_owner++;
    g_owners.emplace(o, std::string(id));
    g_host_owners.insert(o);
    return o;
}

bool owner_managed_host(KilnOwner owner) {
    std::lock_guard lock(g_mutex);
    return g_host_owners.count(owner) != 0;
}

std::string owner_name(KilnOwner owner) {
    if (owner == 0) return "kiln";
    std::lock_guard lock(g_mutex);
    auto it = g_owners.find(owner);
    return it == g_owners.end() ? "(revoked)" : it->second;
}

bool owner_alive(KilnOwner owner) {
    if (owner == 0) return true;
    std::lock_guard lock(g_mutex);
    return g_owners.count(owner) != 0;
}

KilnOwner owner_find(std::string_view id) {
    if (id.empty()) return 0;
    std::lock_guard lock(g_mutex);
    KilnOwner best = 0;  // owner numbers only grow: the highest is the newest
    for (const auto& [o, name] : g_owners)
        if (o > best && name == id) best = o;
    return best;
}

void owner_revoke(KilnOwner owner) {
    if (owner == 0) return;
    size_t removed = 0;
    std::vector<std::shared_ptr<RetiringSub>> observers;  // called below, outside the locks
    {
        std::lock_guard lock(g_mutex);
        const bool was_alive = g_owners.erase(owner) != 0;
        g_host_owners.erase(owner);
        g_grants.erase(owner);  // grants go with the owner
        std::erase_if(g_retiring, [&](const std::shared_ptr<RetiringSub>& s) {
            if (s->owner != owner) return false;
            s->live.store(false, std::memory_order_release);
            ++removed;
            return true;
        });
        if (was_alive) observers = g_retiring;  // a second revoke of the same owner tells nobody again
        for (auto& list : g_tick) {
            std::erase_if(list, [&](const std::shared_ptr<TickSub>& s) {
                if (s->owner != owner) return false;
                s->live.store(false, std::memory_order_release);
                ++removed;
                return true;
            });
        }
        std::erase_if(g_log, [&](const std::shared_ptr<LogSub>& s) {
            if (s->owner != owner) return false;
            s->live.store(false, std::memory_order_release);
            ++removed;
            return true;
        });
        g_log_count.store(g_log.size());
    }
    {
        std::lock_guard lock(g_task_mutex);
        std::erase_if(g_tasks, [&](const Task& t) { return t.owner == owner; });
    }
    bump();
    KLOG_D("owner %llu revoked (%zu subscriptions)", static_cast<unsigned long long>(owner), removed);
    for (const auto& s : observers) {
        if (!s->live.load(std::memory_order_acquire)) continue;  // unsubscribed (perhaps by an earlier callback)
        unsigned long code = 0;
        if (hooks::seh::call_owner_retiring(s->fn, owner, s->user, &code)) continue;
        KLOG_E("an owner-retiring observer of owner %llu faulted (0x%08lx) and was removed",
               static_cast<unsigned long long>(s->owner), code);
        remove_owner_retiring(s->handle);
    }
}

KilnResult owner_grant(KilnOwner owner, uint32_t grants) {
    if (owner == 0 || grants == 0 || (grants & ~static_cast<uint32_t>(KILN_OWNER_GRANTS_KNOWN)) != 0)
        return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (!g_owners.count(owner)) return KILN_ERR_REVOKED;
    g_grants[owner] |= grants;
    return KILN_OK;
}

KilnResult owner_grants(KilnOwner owner, uint32_t* out) {
    if (owner == 0 || !out) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (!g_owners.count(owner)) return KILN_ERR_REVOKED;
    const auto it = g_grants.find(owner);
    *out = it == g_grants.end() ? 0u : it->second;
    return KILN_OK;
}

namespace {
KilnResult KILN_CALL api_owner_grant(KilnOwner owner, uint32_t grants) { return owner_grant(owner, grants); }
KilnResult KILN_CALL api_owner_grants(KilnOwner owner, uint32_t* out) { return owner_grants(owner, out); }
KilnResult KILN_CALL api_owner_id(KilnOwner owner, char* buf, size_t cap, size_t* out_len) {
    if (owner == 0 || (!buf && cap)) return KILN_ERR_INVALID_ARGUMENT;
    if (!owner_alive(owner)) return KILN_ERR_REVOKED;
    const std::string id = owner_name(owner);
    if (out_len) *out_len = id.size();
    if (cap) {
        const size_t n = id.size() < cap - 1 ? id.size() : cap - 1;
        std::memcpy(buf, id.data(), n);
        buf[n] = 0;
    }
    return id.size() + 1 > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}
const KilnOwnersInternalApi g_owners_internal = {
    {sizeof(KilnOwnersInternalApi), KILN_OWNERS_INTERNAL_VERSION}, &api_owner_grant, &api_owner_grants, &api_owner_id};
}  // namespace

const KilnOwnersInternalApi* owners_internal_table() { return &g_owners_internal; }

KilnResult add_owner_retiring(KilnOwner observer, OwnerRetiringFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (observer != 0 && !g_owners.count(observer)) return KILN_ERR_REVOKED;
    auto s = std::make_shared<RetiringSub>();
    s->handle = g_next_handle++;
    s->owner = observer;
    s->fn = fn;
    s->user = user;
    g_retiring.push_back(s);
    if (out) *out = s->handle;
    return KILN_OK;
}

KilnResult remove_owner_retiring(KilnHandle handle) {
    std::lock_guard lock(g_mutex);
    const size_t n = std::erase_if(g_retiring, [&](const std::shared_ptr<RetiringSub>& s) {
        if (s->handle != handle) return false;
        s->live.store(false, std::memory_order_release);
        return true;
    });
    return n ? KILN_OK : KILN_ERR_NOT_FOUND;
}

size_t owner_retiring_count() {
    std::lock_guard lock(g_mutex);
    return g_retiring.size();
}

KilnResult add_tick(KilnOwner owner, int phase, KilnTickFn fn, void* user, KilnHandle* out) {
    if (!fn || (phase != KILN_TICK_PRE && phase != KILN_TICK_POST)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (owner != 0 && !g_owners.count(owner)) return KILN_ERR_REVOKED;
    auto s = std::make_shared<TickSub>();
    s->handle = g_next_handle++;
    s->owner = owner;
    s->phase = phase;
    s->fn = fn;
    s->user = user;
    g_tick[phase].push_back(s);
    if (out) *out = s->handle;
    bump();
    return KILN_OK;
}

KilnResult add_log(KilnOwner owner, KilnLogLineFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (owner != 0 && !g_owners.count(owner)) return KILN_ERR_REVOKED;
    auto s = std::make_shared<LogSub>();
    s->handle = g_next_handle++;
    s->owner = owner;
    s->fn = fn;
    s->user = user;
    g_log.push_back(s);
    g_log_count.store(g_log.size());
    if (out) *out = s->handle;
    bump();
    return KILN_OK;
}

KilnResult remove(KilnHandle handle) {
    bool found = false;
    {
        std::lock_guard lock(g_mutex);
        for (auto& list : g_tick) {
            std::erase_if(list, [&](const std::shared_ptr<TickSub>& s) {
                if (s->handle != handle) return false;
                s->live.store(false, std::memory_order_release);
                found = true;
                return true;
            });
        }
        std::erase_if(g_log, [&](const std::shared_ptr<LogSub>& s) {
            if (s->handle != handle) return false;
            s->live.store(false, std::memory_order_release);
            found = true;
            return true;
        });
        g_log_count.store(g_log.size());
    }
    if (found) bump();
    return found ? KILN_OK : KILN_ERR_NOT_FOUND;
}

uint64_t version() { return g_version.load(std::memory_order_acquire); }

std::vector<std::shared_ptr<TickSub>> tick_subs(int phase) {
    std::lock_guard lock(g_mutex);
    return g_tick[phase];
}

std::vector<std::shared_ptr<LogSub>> log_subs() {
    std::lock_guard lock(g_mutex);
    return g_log;
}

bool log_subs_empty_hint() { return g_log_count.load(std::memory_order_relaxed) == 0; }

size_t tick_sub_count(int phase) {
    std::lock_guard lock(g_mutex);
    return g_tick[phase].size();
}

KilnResult post(KilnOwner owner, KilnTaskFn fn, void* user) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!owner_alive(owner)) return KILN_ERR_REVOKED;
    std::lock_guard lock(g_task_mutex);
    g_tasks.push_back(Task{owner, fn, user});
    return KILN_OK;
}

size_t drain_posts() {
    std::vector<Task> tasks;
    {
        std::lock_guard lock(g_task_mutex);
        if (g_tasks.empty()) return 0;
        tasks.swap(g_tasks);
    }
    for (const Task& t : tasks) {
        if (!owner_alive(t.owner)) continue;
        unsigned long code = 0;
        if (!guard::task(t.fn, t.user, &code))
            KLOG_E("posted task of '%s' faulted (0x%08lx)", owner_name(t.owner).c_str(), code);
    }
    return tasks.size();
}

}  // namespace kiln::reg
