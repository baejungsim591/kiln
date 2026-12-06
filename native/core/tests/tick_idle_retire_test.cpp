// SPDX-License-Identifier: MIT
// run_idle admission must never wait for another idle fn: that fn may revoke an owner and drain a callback which is
// itself calling run_idle. The real IdleGate and Gate observer, with gate_test_support.h's core and binder fakes.
#include <condition_variable>
#include <cstdlib>
#include <utility>

#include "gate_test_support.h"
#include "../src/tick_idle.h"

namespace {
// Both regressions deadlock with blocking idle admission. Fail instead of hanging the runner; passing runs wake this
// thread immediately. Start it before either test's handshakes so a broken setup is bounded too.
struct Watchdog {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    std::thread thread;
    explicit Watchdog(const char* mode) : thread([this, mode] {
        std::unique_lock lock(mu);
        if (cv.wait_for(lock, std::chrono::seconds(10), [&] { return done; })) return;
        std::printf("FAIL tick_idle_retire_test: %s deadlocked (watchdog)\n", mode);
        std::fflush(stdout);
        std::_Exit(1);
    }) {}
    ~Watchdog() {
        {
            std::lock_guard lock(mu);
            done = true;
        }
        cv.notify_one();
        thread.join();
    }
};

// tick.cpp's refusal and result mapping, over the real IdleGate. No world is started in these tests.
template <class Fn>
KilnResult run_idle(kiln::tick::IdleGate& idle, gt::Core& core, KilnOwner by, Fn&& fn) {
    {
        std::lock_guard lock(core.mu);
        const auto rc = kiln::tick::idle_refusal(core.side, true, true, core.ids.count(by) != 0);
        if (rc != KILN_OK) return rc;
    }
    return idle.run([&] {
        for (const bool world : core.worlds)
            if (world) return false;
        return true;
    }, std::forward<Fn>(fn)) ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

void concurrent(kiln::tick::IdleGate& idle, gt::Core& core, KilnOwner by) {
    std::atomic<bool> entered{false}, second_returned{false};
    KilnResult first = KILN_ERR_INTERNAL;
    std::thread first_thread([&] {
        first = run_idle(idle, core, by, [&] {
            entered = true;
            while (!second_returned) std::this_thread::yield();
        });
    });
    while (!entered) std::this_thread::yield();
    bool second_ran = false;
    const auto second = run_idle(idle, core, by, [&] { second_ran = true; });
    second_returned = true;
    first_thread.join();
    gt::check(first == KILN_OK, "concurrent: the first idle task runs");
    gt::check(second == KILN_ERR_UNAVAILABLE && !second_ran, "concurrent: the busy caller returns unavailable without running");
    gt::check(run_idle(idle, core, by, [&] { second_ran = true; }) == KILN_OK && second_ran,
              "concurrent: the caller can retry after the first idle task returns");
}

void retirement(kiln::tick::IdleGate& idle, gt::Core& core, KilnOwner by) {
    kiln::gate::Gate gate(core.env());
    core.gate = &gate;
    const KilnOwner owner = core.make("idle-binder");
    gt::Creatures binder;
    binder.build();
    struct State {
        kiln::tick::IdleGate& idle;
        gt::Core& core;
        KilnOwner by;
        std::atomic<bool> entered{false}, retiring{false};
        KilnResult result = KILN_ERR_INTERNAL;
        bool ran = false;
    } state{idle, core, by};
    binder.kind.user = &state;
    binder.kind.resolve_key = [](void* user, KilnStr, KilnGateKey* key) -> KilnResult {
        auto& s = *static_cast<State*>(user);
        s.entered = true;
        while (!s.retiring) std::this_thread::yield();
        // This caller's owner stays live: admission must refuse the busy gate, not short-circuit on a revoked owner.
        s.result = run_idle(s.idle, s.core, s.by, [&] { s.ran = true; });
        *key = gt::Creatures::key(1);
        return KILN_OK;
    };
    const auto registered = gate.register_kind(owner, &binder.kind, nullptr, nullptr);
    gt::check(registered == KILN_OK, "retirement: the binder is registered");
    if (registered != KILN_OK) return;
    KilnResult resolved = KILN_ERR_INTERNAL;
    std::thread reader([&] {
        KilnGateField field{};
        field.size = sizeof field;
        KilnGateKey key{};
        resolved = gate.resolve(gt::ks("creatureState[e:1.1].health"), &field, &key);
    });
    while (!state.entered) std::this_thread::yield();
    const auto revoked = run_idle(idle, core, by, [&] {
        state.retiring = true;
        core.revoke(owner); // the real observer still waits for the binder callback to leave
    });
    reader.join();
    gt::check(revoked == KILN_OK && resolved == KILN_OK, "retirement: idle revoke and its in-flight binder callback return");
    gt::check(state.result == KILN_ERR_UNAVAILABLE && !state.ran,
              "retirement: the callback's still-live caller is refused while the revoke holds the idle gate");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string mode = argv[1];
    Watchdog watchdog(argv[1]);
    kiln::tick::IdleGate idle;
    gt::Core core;
    core.side = KILN_SIDE_CLIENT;
    for (auto& world : core.worlds) world = false;
    const KilnOwner by = core.make("idle-driver");
    if (mode == "concurrent") concurrent(idle, core, by);
    else if (mode == "retirement") retirement(idle, core, by);
    else return 2;
    return gt::finish("tick_idle_retire_test");
}
