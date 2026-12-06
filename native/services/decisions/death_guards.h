// SPDX-License-Identifier: MIT
// kiln.decisions: the native death guards (set_death_guard), with nothing of the game or of Windows in it. death.cpp
// keeps one Guards; tests/guards_test.cpp runs it on the host.
//
// Since 0.2.0-dev.32 (INT3) a LIST: every owner may set one guard (dev.32's pets and 31.33's villager guard both guard
// one start). At a lethal visit every guard is asked, in the order they were set, and any SKIP wins: each guard sees
// the visit (so each keeps its own records, a pet's or a villager's), and the entity's death is skipped when one of them
// says so. A guard is removed only by its own owner (`fn` NULL), or when the core revokes that owner (retire, since
// 0.2.0-dev.32.25: bugs-1206). The refusals: an owner that already has a guard asks for another function (it is logged by
// the caller; the same function again changes nothing), and a revoked owner asks for one.
//
// Threads: set and remove under the caller's lock (any thread); ask on whatever thread the game's death program runs on
// (the world thread or a worker, inside the simulation), lock-free: one acquire load of the published list. A list a
// visit may still read is never freed while the process lives; a list is replaced only when an owner sets or removes
// its guard (a few times a session), and holds at most kMax entries.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

#include "services/kiln_decisions.h"

namespace kiln::decisions::death {

class Guards {
public:
    static constexpr size_t kMax = 16;
    struct Entry {
        KilnOwner owner = 0;
        KilnDeathGuardFn fn = nullptr;
    };
    struct List {
        size_t n = 0;
        Entry e[kMax];
    };
    enum class Change { Added, Same, Duplicate, Full, Removed, NotFound, Revoked };

    // `fn` for `owner`: appended after the guards set before it (Added); the owner's own function again: Same; another
    // function of an owner that has a guard: Duplicate (refused, nothing changes); kMax owners already: Full.
    Change set(KilnOwner owner, KilnDeathGuardFn fn) {
        const Change c = check(owner, fn);
        if (c != Change::Added) return c;
        const List* cur = list_.load(std::memory_order_acquire);
        const size_t n = cur ? cur->n : 0;
        auto next = std::make_unique<List>();
        for (size_t i = 0; i < n; ++i) next->e[i] = cur->e[i];
        next->e[n] = Entry{owner, fn};
        next->n = n + 1;
        publish(std::move(next));
        return Change::Added;
    }

    // What set would answer, changing nothing (the caller installs the hook only for a guard that is added). Revoked: the
    // owner was retired.
    Change check(KilnOwner owner, KilnDeathGuardFn fn) const {
        if (retired_.count(owner)) return Change::Revoked;
        const List* cur = list_.load(std::memory_order_acquire);
        const size_t n = cur ? cur->n : 0;
        for (size_t i = 0; i < n; ++i)
            if (cur->e[i].owner == owner) return cur->e[i].fn == fn ? Change::Same : Change::Duplicate;
        return n >= kMax ? Change::Full : Change::Added;
    }

    // The owner's guard out, the others keep their order. NotFound: the owner has none (another owner's guard stays).
    Change remove(KilnOwner owner) {
        const List* cur = list_.load(std::memory_order_acquire);
        const size_t n = cur ? cur->n : 0;
        auto next = std::make_unique<List>();
        bool found = false;
        for (size_t i = 0; i < n; ++i) {
            if (cur->e[i].owner == owner) {
                found = true;
                continue;
            }
            next->e[next->n++] = cur->e[i];
        }
        if (!found) return Change::NotFound;
        publish(std::move(next));
        return Change::Removed;
    }

    // bugs-1206 (owner-retire-p2): the core revoked `owner`: its guard goes (Removed; NotFound when it had none) and, in
    // the same hold of the caller's lock, its later set answers Revoked, so a guard racing the revoke is refused or
    // removed, never kept. Never waits: a visit that loaded the list before asks that guard once more, as after remove.
    Change retire(KilnOwner owner) {
        retired_.insert(owner);
        return remove(owner);
    }

    // Every guard, in order; KILN_DEATH_GUARD_SKIP when any of them answered it, else PASS. Any thread, lock-free.
    uint32_t ask(uint64_t epoch, uint32_t entity, int32_t health) const {
        const List* l = list_.load(std::memory_order_acquire);
        if (!l) return KILN_DEATH_GUARD_PASS;
        uint32_t answer = KILN_DEATH_GUARD_PASS;
        for (size_t i = 0; i < l->n; ++i)
            if (l->e[i].fn(epoch, entity, health) == KILN_DEATH_GUARD_SKIP) answer = KILN_DEATH_GUARD_SKIP;
        return answer;
    }

    size_t size() const {
        const List* l = list_.load(std::memory_order_acquire);
        return l ? l->n : 0;
    }
    bool any() const { return size() != 0; }  // relaxed callers (busy()) only need "some guard is set"

private:
    void publish(std::unique_ptr<List> next) {
        list_.store(next.get(), std::memory_order_release);
        lists_.push_back(std::move(next));  // kept: a visit on a worker may still read an earlier one
    }

    std::atomic<const List*> list_{nullptr};
    std::vector<std::unique_ptr<List>> lists_;  // under the caller's lock
    std::unordered_set<KilnOwner> retired_;      // under the caller's lock (owners are never reused)
};

}  // namespace kiln::decisions::death
