// SPDX-License-Identifier: MIT
// kiln.content, host test: its Pre timed part by part (pre_parts.h, 0.2.0-dev.32.25; HTR's hosted world, where kiln-content's
// server Pre stalled for seconds and nothing named the part), over a made-up clock:
//  - before kiln.content's start installs its hooks, nothing is timed (the tests that build newcontent.cpp alone)
//  - a part under 50 ms says nothing; from 50 ms it goes to the tick-stats note with its name and time
//  - from 250 ms it also logs one Warn with its name, its time and the store lock's wait inside it (not the waits of
//    the parts around it), at most once a minute per part; another part warns on its own
//  - a warning's own time is not charged to the next part
// pre_parts_test.sh builds and runs it.
#include "pre_parts.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failures;
}

int64_t g_now = 1'000'000;  // the made-up clock, microseconds
int64_t g_warn_cost = 0;    // what writing a warning takes on the made-up clock
struct Note {
    std::string name;
    float ms;
};
struct Warn {
    std::string name;
    double ms, wait_ms;
};
std::vector<Note> notes;
std::vector<Warn> warns;

int64_t now_us() { return g_now; }
void note(const char* name, size_t len, float ms) { notes.push_back({std::string(name, len), ms}); }
void warn(const char* name, double ms, double wait_ms) {
    warns.push_back({name, ms, wait_ms});
    g_now += g_warn_cost;
}
const kc::pre_parts::Hooks kHooks{&now_us, &note, &warn};

kc::pre_parts::Part g_packs{"kiln.content: data packs"}, g_callbacks{"kiln.content: content-ready callbacks"},
    g_publish{"kiln.content: registry publish"};

// One Pre: the data packs take `packs_us` (of it `wait_us` waiting for the store lock), the callbacks `callbacks_us`.
void pre(int64_t packs_us, int64_t wait_us, int64_t callbacks_us) {
    kc::pre_parts::Laps laps;
    g_now += packs_us;
    kc::pre_parts::t_store_wait_us += wait_us;
    laps.lap(g_packs);
    g_now += callbacks_us;
    laps.lap(g_callbacks);
}

}  // namespace

int main() {
    pre(400'000, 0, 0);
    check(notes.empty() && warns.empty(), "no hooks installed: nothing is timed");

    kc::pre_parts::install(&kHooks);
    kc::pre_parts::t_store_wait_us += 5'000'000;  // a wait before the Pre is not the Pre's
    pre(49'000, 0, 10'000);
    check(notes.empty() && warns.empty(), "parts under 50 ms: nothing");

    pre(60'000, 0, 0);
    check(notes.size() == 1 && notes[0].name == "kiln.content: data packs" && notes[0].ms > 59.9f && notes[0].ms < 60.1f &&
              warns.empty(),
          "a 60 ms part: one tick-stats note with its name and time, no Warn");

    notes.clear();
    pre(2'400'000, 2'100'000, 0);
    check(notes.size() == 1 && notes[0].name == "kiln.content: data packs", "a 2.4 s part: its note");
    check(warns.size() == 1 && warns[0].name == "kiln.content: data packs" && warns[0].ms > 2399.9 && warns[0].ms < 2400.1 &&
              warns[0].wait_ms > 2099.9 && warns[0].wait_ms < 2100.1,
          "...and one Warn: its name, 2400 ms, 2100 ms of it waiting for the store lock");

    warns.clear();
    g_now += 30'000'000;
    pre(300'000, 0, 0);
    check(warns.empty(), "the same part slow again within the minute: no second Warn");
    pre(0, 0, 700'000);
    check(warns.size() == 1 && warns[0].name == "kiln.content: content-ready callbacks" && warns[0].wait_ms == 0,
          "another part warns on its own (no store-lock wait in it)");
    warns.clear();
    g_now += 31'000'000;
    pre(300'000, 0, 0);
    check(warns.size() == 1 && warns[0].name == "kiln.content: data packs", "a minute later the part warns again");

    notes.clear();
    warns.clear();
    g_now += 61'000'000;
    g_warn_cost = 900'000;  // the warning's own output takes 900 ms
    {
        kc::pre_parts::Laps laps;
        g_now += 300'000;
        laps.lap(g_packs);
        g_now += 10'000;
        laps.lap(g_publish);
    }
    check(warns.size() == 1 && notes.size() == 1 && notes[0].name == "kiln.content: data packs",
          "a warning's own time is not charged to the next part (registry publish: 10 ms, no note)");

    // warn_due, which the data pack scan's failure Warn uses too (it fails every 2 s while it keeps failing): the first
    // one is let through, then none for a minute, then one again; each Warn kept in its own atomic
    {
        std::atomic<int64_t> scan{INT64_MIN}, other{INT64_MIN};
        const int64_t t0 = 5'000'000;
        check(kc::pre_parts::warn_due(scan, t0), "a failing scan's first Warn is written");
        check(!kc::pre_parts::warn_due(scan, t0 + 2'000'000) && !kc::pre_parts::warn_due(scan, t0 + 59'999'999),
              "...the next ones, 2 s and just under a minute later, are not");
        check(kc::pre_parts::warn_due(other, t0 + 2'000'000), "another Warn of its own is not held back by it");
        check(kc::pre_parts::warn_due(scan, t0 + kc::pre_parts::kWarnEveryUs), "a minute after the last written one it is written again");
        check(!kc::pre_parts::warn_due(scan, t0 + kc::pre_parts::kWarnEveryUs + 2'000'000), "...and the next 2 s later is not");
    }

    if (failures) std::printf("pre-parts-test: %d check(s) FAILED\n", failures);
    else std::printf("pre-parts-test: all checks passed\n");
    return failures ? 1 : 0;
}
