// SPDX-License-Identifier: MIT
// kiln.decisions' owner-retiring observer (bugs-1206, review-owner-retire-p2), on the real decisions.cpp and death.cpp.
// The guards' lock is a bounded one (2 ms, it throws) and set_guard holds it while the death hook goes in (a checked
// install of up to 100 ms): while it stays busy the observer's removal is posted to the tick thread, and it must be tried
// again until it runs, never given up with the revoked owner's guard left in. The owner's set_guard is refused from its
// mark on, also while its removal waits for the lock.
#include <cstdio>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "../decisions.cpp"
#include "../death.cpp"

namespace kiln::decisions::seh {
bool counter(uintptr_t, uint32_t*) { return false; }
bool call(void (*)(KilnRegisters&), KilnRegisters&, unsigned long*) { return false; }
}  // namespace kiln::decisions::seh
namespace kiln::decisions::pickup_producer {
bool arm() { return false; }
bool busy() { return false; }
void clear() {}
void discover(std::vector<uint32_t>&) {}
bool pending() { return false; }
void ready() {}
KilnResult reevaluate(uint32_t, uint32_t, uint32_t*) { return KILN_ERR_UNAVAILABLE; }
bool try_clear() { return true; }
bool usable() { return false; }
std::string why_not() { return "host test"; }
uint32_t why_not_reason() { return 0; }
void window_begin(uint64_t, uint64_t) {}
void window_end(uint64_t, uint64_t) {}
void world_stopped() {}
}  // namespace kiln::decisions::pickup_producer
namespace kiln::decisions::component_changes {
KilnResult register_table(const KilnApi*, KilnOwner) { return KILN_OK; }
void ready(bool) {}
void at_exit() {}
}  // namespace kiln::decisions::component_changes

namespace {
int g_pass = 0, g_fail = 0;
void check(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}
struct Task {
    KilnTaskFn fn;
    void* user;
};
std::vector<Task> g_tasks;  // Kiln's tick thread: posted tasks
size_t run_tasks() {        // one tick: the tasks posted before it
    std::vector<Task> now;
    now.swap(g_tasks);
    for (const Task& t : now) t.fn(t.user);
    return now.size();
}
int g_asked = 0;
uint32_t KILN_CALL gone_guard(uint64_t, uint32_t, int32_t) { return ++g_asked, KILN_DEATH_GUARD_SKIP; }
}  // namespace

int main() {
    using namespace kiln::decisions;
    KilnApi api{};
    api.size = sizeof api;
    api.log = [](KilnOwner, int32_t, KilnStr) {};
    api.world = [](uint32_t) -> uintptr_t { return 0; };
    api.post = [](KilnOwner, KilnTaskFn fn, void* user) -> KilnResult {
        g_tasks.push_back({fn, user});
        return KILN_OK;
    };
    g_api = &api;
    g_owner = 1;
    constexpr KilnOwner kGone = 70, kLate = 71;
    {
        std::lock_guard lock(death_producer::g_guard_mutex);
        death_producer::g_guards.set(kGone, &gone_guard);
    }

    // A guard being set holds the lock (its hook going in) across the revoke and the next two ticks.
    std::promise<void> held, release;
    std::thread setter([&] {
        death_producer::g_guard_mutex.lock();
        held.set_value();
        release.get_future().wait();
        death_producer::g_guard_mutex.unlock();
    });
    held.get_future().wait();
    owner_retiring(kGone, nullptr);
    owner_retiring(kLate, nullptr);  // revoked before it set any guard
    run_tasks();
    run_tasks();
    release.set_value();
    setter.join();
    for (int tick = 0; tick < 4 && run_tasks(); ++tick) {
    }

    death_producer::g_guards.ask(1, 5, 0);
    check(g_asked == 0, "the revoked owner's guard is removed once the lock is free (never given up)");
    check(death_producer::g_guards.size() == 0, "no guard left");
    check(death_producer::set_guard(kGone, &gone_guard) == KILN_ERR_REVOKED, "the revoked owner's later set is refused");
    check(death_producer::set_guard(kLate, &gone_guard) == KILN_ERR_REVOKED,
          "an owner revoked while the lock was busy is refused too (the mark, checked under the lock)");
    check(g_tasks.empty(), "nothing is left posted");

    std::printf("decisions retire_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
