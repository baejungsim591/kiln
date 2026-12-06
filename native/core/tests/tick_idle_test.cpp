// SPDX-License-Identifier: MIT
// KilnApi.run_idle (since 0.2.0-dev.32.24, greeneye-run-idle): its guard (src/tick_idle.h) and tick.cpp's use of it. fn runs
// only while no world is live, a world's first step waits for a running fn and goes on as soon as it returns, and fn never
// sees a world start. Host only: the guard is pure; tick.cpp is checked as source (its hooks need the game). Run under
// ASan/UBSan and ThreadSanitizer (tests/test-tick-idle.sh).
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "../src/tick_idle.h"

static_assert(offsetof(KilnApi, run_idle) == 216 && sizeof(KilnApi) == 224, "run_idle is appended after session");

namespace {
int checks = 0, failures = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}
using Clock = std::chrono::steady_clock;
std::string body_of(const std::string& src, const char* head) {
    const size_t fn = src.find(head);
    const size_t end = fn == std::string::npos ? fn : src.find("\n}\n", fn);
    return fn == std::string::npos || end == std::string::npos ? std::string() : src.substr(fn, end - fn);
}
}  // namespace

int main(int argc, char** argv) {
    using kiln::tick::IdleGate;
    using kiln::tick::idle_refusal;
    check(idle_refusal(KILN_SIDE_CLIENT, true, true, true) == KILN_OK, "a client with its tick: go on to the worlds");
    check(idle_refusal(KILN_SIDE_SERVER, true, true, true) == KILN_ERR_UNAVAILABLE, "a dedicated server: unavailable");
    check(idle_refusal(KILN_SIDE_CLIENT, false, true, true) == KILN_ERR_UNAVAILABLE, "no tick hook (or a faulted one): unavailable");
    check(idle_refusal(KILN_SIDE_CLIENT, true, true, false) == KILN_ERR_REVOKED, "a revoked owner: revoked");
    check(idle_refusal(KILN_SIDE_SERVER, false, false, false) == KILN_ERR_INVALID_ARGUMENT, "no fn: invalid argument");

    std::atomic<uintptr_t> world{0};
    const auto idle = [&] { return world.load() == 0; };
    {
        IdleGate gate;
        int ran = 0;
        check(gate.run(idle, [&] { ++ran; }) && ran == 1, "no world: fn runs now");
        world = 0x5e5e;
        check(!gate.run(idle, [&] { ++ran; }) && ran == 1, "a world is live: fn does not run");
        world = 0;
        bool inner = false;
        check(gate.run(idle, [&] { inner = gate.run([] { return false; }, [&] { ++ran; }); }) && inner && ran == 2,
              "a run_idle inside fn runs its fn at once (no deadlock)");
        check(gate.run(idle, [&] { gate.publish([&] { world = 0x7; }); }) && world == 0x7,
              "a world published from inside this thread's own fn does not wait for itself");
        world = 0;
    }

    // Risk 2 of the design: a world start that comes while fn runs waits for it, and goes on as soon as fn returns
    {
        IdleGate gate;
        std::atomic<bool> started{false}, publishing{false};
        Clock::time_point fn_end{}, published{};
        uintptr_t seen_in_fn = 1;
        std::thread world_thread([&] {
            while (!started) std::this_thread::yield();
            publishing = true;
            gate.publish([&] { world = 0xA; });
            published = Clock::now();
        });
        const bool ran = gate.run(idle, [&] {
            started = true;
            while (!publishing) std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));  // the world thread now waits in publish
            seen_in_fn = world.load();
            fn_end = Clock::now();
        });
        world_thread.join();
        const auto after = std::chrono::duration_cast<std::chrono::milliseconds>(published - fn_end).count();
        check(ran && seen_in_fn == 0, "a world start that comes while fn runs is not published before fn returns");
        check(world == 0xA && published >= fn_end && after < 2000, "...and is published right after fn returns");
        check(!gate.run(idle, [] {}), "...after which run_idle refuses (a world is live)");
        std::printf("tick_idle_test: the waiting world started %lld ms after fn returned\n", static_cast<long long>(after));
        world = 0;
    }

    // the race (ThreadSanitizer): a world thread starts and stops worlds while another thread keeps calling run_idle; no fn
    // ever sees a world appear while it runs, and fn runs only between worlds
    {
        IdleGate gate;
        std::atomic<bool> done{false};
        std::atomic<int> torn{0}, runs{0};
        std::thread world_thread([&] {
            for (uintptr_t w = 1; w <= 4000; ++w) {
                gate.publish([&] { world = w; });  // begin_world
                std::this_thread::yield();
                world = 0;  // hk_world_destroy clears it without the lock
            }
            done = true;
        });
        while (!done) {
            if (gate.run(idle, [&] {
                    const uintptr_t at_start = world.load();
                    std::this_thread::yield();
                    if (at_start != 0 || world.load() != 0) ++torn;
                }))
                ++runs;
            std::this_thread::yield();  // let the world thread take the gate
        }
        world_thread.join();
        check(torn == 0, "no world starts while an idle fn runs");
        std::printf("tick_idle_test: race: %d idle runs between 4000 worlds\n", runs.load());
    }

    // tick.cpp: begin_world publishes the world through the gate, and only that; run_idle checks every kind under it
    if (argc < 2) {
        std::printf("usage: tick_idle_test <tick.cpp>\n");
        return 2;
    }
    std::ifstream in(argv[1]);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string src = ss.str();
    const std::string begin = body_of(src, "void begin_world(uint32_t kind, uintptr_t world) {");
    const size_t publish = begin.find("g_idle.publish([&] { worldinfo::set_world(kind, world); });");
    check(!begin.empty() && publish != std::string::npos && begin.find("worldinfo::set_world") == publish + 21,
          "begin_world publishes the new world through the idle gate, and nothing else under it");
    const size_t started = begin.find("dispatch_event(KILN_WORLD_STARTED");
    const size_t session = begin.find("tasks_svc::session_started");
    const size_t clock = begin.find("window_clock::world_started");
    check(publish != std::string::npos && started != std::string::npos && session != std::string::npos &&
              clock != std::string::npos && publish < clock && publish < session && publish < started,
          "the STARTED subscribers, kiln.tasks' session and the window clock run after the gate, never under it");
    const std::string run = body_of(src, "KilnResult run_idle(KilnOwner owner, KilnTaskFn fn, void* user) {");
    check(run.find("idle_refusal(image().side, installed(),") != std::string::npos &&
              run.find("g_idle.run(") != std::string::npos &&
              run.find("for (uint32_t kind = 0; kind < KILN_WORLD_KINDS; ++kind)") != std::string::npos &&
              run.find("if (worldinfo::world(kind)) return false;") != std::string::npos &&
              run.find("guard::task(fn, user, &code)") != std::string::npos,
          "run_idle refuses first, then runs fn under the gate (guarded) only while every kind's world is 0");
    check(src.find("worldinfo::set_world(kind, world)") == src.rfind("worldinfo::set_world(kind, world)"),
          "begin_world's is the only place a new world is published");

    std::printf("tick_idle_test: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
