// SPDX-License-Identifier: MIT
// kc::pre_parts: kiln.content's Pre, timed part by part (0.2.0-dev.32.25; HTR's hosted world: server Pre stalls of up to
// 7.7 s in kiln-content that neither kiln.log nor tick-stats.jsonl could pin to a part). As Kiln.Host does for its own
// handlers (managed/Kiln.Api/PreTiming.cs):
//  - a part of at least kNoteMs is handed to the core's kiln.internal.tickstats.host note_slow (the core keeps the step's
//    slowest one and tick-stats.jsonl writes it as the window's worst step's worst.hostSlow);
//  - a part of at least kWarnMs logs a Warn with its name and how much of it was a wait for the store lock, at most once
//    a minute per part.
// The store lock's waits (StoreMutex::lock, store.cpp) add up in t_store_wait_us on the waiting thread. Header-only,
// without windows.h: the parts are timed only once kiln.content's start installed its hooks (install), so the host tests
// that build newcontent.cpp alone time nothing (tests/pre_parts_test.cpp tests this file).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace kc::pre_parts {

inline constexpr int64_t kNoteUs = 50'000, kWarnUs = 250'000, kWarnEveryUs = 60'000'000;

// This thread's waits for the store lock so far, in microseconds (StoreMutex::lock adds each).
inline thread_local int64_t t_store_wait_us = 0;

struct Hooks {
    int64_t (*now_us)();                                   // a steady clock
    void (*note)(const char* name, size_t len, float ms);  // the core's note_slow, or one that finds it
    void (*warn)(const char* name, double ms, double wait_ms);
};
inline std::atomic<const Hooks*> g_hooks{nullptr};
inline void install(const Hooks* hooks) { g_hooks.store(hooks, std::memory_order_release); }

// One timed part, made once at its call site. The server and a client world may time the same part on two threads.
struct Part {
    const char* name;  // "kiln.content: data packs"
    std::atomic<int64_t> warned_us{INT64_MIN};
};

// True when a Warn kept in `warned_us` (the clock's time of the last one, INT64_MIN: none yet) may be written at `now`,
// and records it: at most one per `every_us`, whichever thread asks first (0.2.0-dev.32.25 leftovers: also the data pack
// scan's failures, which came every 2 s).
inline bool warn_due(std::atomic<int64_t>& warned_us, int64_t now, int64_t every_us = kWarnEveryUs) {
    int64_t last = warned_us.load(std::memory_order_relaxed);
    if (last != INT64_MIN && now - last < every_us) return false;
    return warned_us.compare_exchange_strong(last, now, std::memory_order_relaxed);
}

// A part that took `us`, of it `wait_us` waiting for the store lock; `now` is the clock's now.
inline void account(const Hooks& h, Part& part, int64_t us, int64_t wait_us, int64_t now) {
    if (us < kNoteUs) return;
    if (h.note) h.note(part.name, std::strlen(part.name), static_cast<float>(us / 1000.0));
    if (us < kWarnUs) return;
    if (!warn_due(part.warned_us, now)) return;
    if (h.warn) h.warn(part.name, us / 1000.0, wait_us / 1000.0);
}

// The parts of one Pre in a row: each lap() charges the time since the last one (or the start) to its part.
class Laps {
public:
    Laps() : h_(g_hooks.load(std::memory_order_acquire)) {
        if (h_) t_ = h_->now_us(), w_ = t_store_wait_us;
    }
    void lap(Part& part) {
        if (!h_) return;
        const int64_t now = h_->now_us();
        account(*h_, part, now - t_, t_store_wait_us - w_, now);
        t_ = h_->now_us();  // a warning's own output is not the next part's time
        w_ = t_store_wait_us;
    }

private:
    const Hooks* h_;
    int64_t t_ = 0, w_ = 0;
};

}  // namespace kc::pre_parts
