// SPDX-License-Identifier: MIT
// KilnApi.run_idle's guard (since 0.2.0-dev.32.24, greeneye-run-idle): fn runs while no world of any kind is live, and no
// world starts until it returns. tick.cpp's begin_world publishes a new world (worldinfo::set_world) under this lock and
// nothing else: never while that world's STARTED subscribers, kiln.tasks' session start or the window clock run. run_idle
// tries it without waiting, checks every kind's world is 0, and runs fn under it. A destroy clears it without the lock
// (that only lets a later run_idle in). Pure: the worlds are read through a callback, so a host test drives it
// (tests/tick_idle_test.cpp).
#pragma once
#include <cstdint>
#include <mutex>

#include "kiln_api.h"

namespace kiln::tick {

// What run_idle answers before it looks at the worlds (KILN_OK: go on). A dedicated server has no main menu, and without
// a working world tick no world start would wait for fn.
inline KilnResult idle_refusal(uint32_t side, bool installed, bool has_fn, bool owner_alive) {
    if (!has_fn) return KILN_ERR_INVALID_ARGUMENT;
    if (side != KILN_SIDE_CLIENT || !installed) return KILN_ERR_UNAVAILABLE;
    if (!owner_alive) return KILN_ERR_REVOKED;
    return KILN_OK;
}

class IdleGate {
public:
    // begin_world: `set` (the new world's worldinfo::set_world) waits for an idle fn running on another thread.
    template <class Set>
    void publish(Set&& set) {
        if (t_depth_) return set();  // a world started from inside this thread's own idle fn: never waits for itself
        std::lock_guard lock(mu_);
        set();
    }
    // run_idle: try the lock, never wait for another idle fn (it may be draining this caller's callback). False: busy or
    // not idle (every world must be 0, the tick working). Inside fn, run at once: this thread already holds the lock.
    template <class Idle, class Fn>
    bool run(Idle&& idle, Fn&& fn) {
        if (t_depth_) return fn(), true;
        std::unique_lock lock(mu_, std::try_to_lock);
        if (!lock.owns_lock() || !idle()) return false;
        struct Depth {
            Depth() { ++t_depth_; }
            ~Depth() { --t_depth_; }
        } depth;
        fn();
        return true;
    }

private:
    std::mutex mu_;
    inline static thread_local int t_depth_ = 0;
};

}  // namespace kiln::tick
