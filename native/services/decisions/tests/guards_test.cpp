// SPDX-License-Identifier: MIT
// Host tests of the native death guards as a list (death_guards.h; INT3): dev.32's pets and 31.33's villager guard set
// their guards in one start, each is asked in order, any SKIP wins, each owner removes only its own, and only an
// owner's second function is refused. tests/run.sh.
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "../death_guards.h"

using kiln::decisions::death::Guards;

static int g_pass = 0, g_fail = 0;
#define CHECK(x) ((x) ? ++g_pass : (++g_fail, std::printf("FAIL line %d: %s\n", __LINE__, #x)))

namespace {
constexpr KilnOwner kPets = 11, kCombat = 22, kOther = 33;
constexpr uint32_t kPet = 500, kVillager = 600, kBoth = 700, kNobody = 800;
std::vector<char> g_calls;  // who was asked, in order

uint32_t KILN_CALL pets_guard(uint64_t, uint32_t e, int32_t) {
    g_calls.push_back('p');
    return e == kPet || e == kBoth ? KILN_DEATH_GUARD_SKIP : KILN_DEATH_GUARD_PASS;
}
uint32_t KILN_CALL villager_guard(uint64_t, uint32_t e, int32_t) {
    g_calls.push_back('v');
    return e == kVillager || e == kBoth ? KILN_DEATH_GUARD_SKIP : KILN_DEATH_GUARD_PASS;
}
uint32_t KILN_CALL other_guard(uint64_t, uint32_t, int32_t) {
    g_calls.push_back('o');
    return KILN_DEATH_GUARD_PASS;
}
std::atomic<uint64_t> g_seen{0};
uint32_t KILN_CALL counting_guard(uint64_t, uint32_t, int32_t) {
    g_seen.fetch_add(1, std::memory_order_relaxed);
    return KILN_DEATH_GUARD_SKIP;
}

uint32_t ask(const Guards& g, uint32_t e) {
    g_calls.clear();
    return g.ask(1, e, 0);
}
}  // namespace

static void test_two_owners_one_start() {
    Guards g;
    CHECK(ask(g, kPet) == KILN_DEATH_GUARD_PASS && g_calls.empty());  // no guard: pass, nobody asked
    CHECK(g.set(kPets, &pets_guard) == Guards::Change::Added);
    // the villager guard comes second in the same start: taken, not refused (31.33 + dev.32)
    CHECK(g.set(kCombat, &villager_guard) == Guards::Change::Added);
    CHECK(g.size() == 2);
    // each is asked, in the order they were set; any skip wins
    CHECK(ask(g, kPet) == KILN_DEATH_GUARD_SKIP && g_calls == std::vector<char>({'p', 'v'}));
    CHECK(ask(g, kVillager) == KILN_DEATH_GUARD_SKIP && g_calls == std::vector<char>({'p', 'v'}));  // the second one's skip
    CHECK(ask(g, kBoth) == KILN_DEATH_GUARD_SKIP && g_calls == std::vector<char>({'p', 'v'}));      // both see the visit
    CHECK(ask(g, kNobody) == KILN_DEATH_GUARD_PASS && g_calls == std::vector<char>({'p', 'v'}));
}

static void test_removed_by_its_owner() {
    Guards g;
    g.set(kPets, &pets_guard);
    g.set(kCombat, &villager_guard);
    g.set(kOther, &other_guard);
    CHECK(g.remove(kOther + 1) == Guards::Change::NotFound && g.size() == 3);  // nobody else's removal touches them
    CHECK(g.remove(kPets) == Guards::Change::Removed && g.size() == 2);
    CHECK(ask(g, kPet) == KILN_DEATH_GUARD_PASS && g_calls == std::vector<char>({'v', 'o'}));  // order kept
    CHECK(ask(g, kVillager) == KILN_DEATH_GUARD_SKIP);
    CHECK(g.remove(kPets) == Guards::Change::NotFound);
    // set again: it comes last now
    CHECK(g.set(kPets, &pets_guard) == Guards::Change::Added);
    CHECK(ask(g, kNobody) == KILN_DEATH_GUARD_PASS && g_calls == std::vector<char>({'v', 'o', 'p'}));
    CHECK(g.remove(kCombat) == Guards::Change::Removed && g.remove(kOther) == Guards::Change::Removed);
    CHECK(g.remove(kPets) == Guards::Change::Removed && g.size() == 0);
    CHECK(ask(g, kPet) == KILN_DEATH_GUARD_PASS && g_calls.empty());
}

static void test_duplicate_owner_refused() {
    Guards g;
    CHECK(g.set(kPets, &pets_guard) == Guards::Change::Added);
    CHECK(g.set(kPets, &pets_guard) == Guards::Change::Same && g.size() == 1);        // the same function again: nothing changes
    CHECK(g.set(kPets, &villager_guard) == Guards::Change::Duplicate && g.size() == 1);  // a second function: refused
    CHECK(ask(g, kVillager) == KILN_DEATH_GUARD_PASS && g_calls == std::vector<char>({'p'}));  // the first one stays
}

static void test_full() {
    Guards g;
    for (KilnOwner o = 1; o <= Guards::kMax; ++o) CHECK(g.set(o, &other_guard) == Guards::Change::Added);
    CHECK(g.set(Guards::kMax + 1, &pets_guard) == Guards::Change::Full && g.size() == Guards::kMax);
    CHECK(g.remove(3) == Guards::Change::Removed && g.set(Guards::kMax + 1, &pets_guard) == Guards::Change::Added);
}

// bugs-1206 (owner-retire-p2): the core revoked an owner (a stopped Greeneye generation): its guard goes at once, the
// others keep their order, its later set is refused (Revoked) while its next generation (another owner) sets one, and a
// revoked owner that had no guard is refused too.
static void test_retired_owner() {
    Guards g;
    g.set(kPets, &pets_guard);
    g.set(kCombat, &villager_guard);
    g.set(kOther, &other_guard);
    CHECK(g.retire(kCombat) == Guards::Change::Removed && g.size() == 2);
    CHECK(ask(g, kVillager) == KILN_DEATH_GUARD_PASS && g_calls == std::vector<char>({'p', 'o'}));  // no longer asked
    CHECK(g.check(kCombat, &villager_guard) == Guards::Change::Revoked);
    CHECK(g.set(kCombat, &villager_guard) == Guards::Change::Revoked && g.size() == 2);  // a late set: refused
    constexpr KilnOwner kNextGeneration = 44;
    CHECK(g.set(kNextGeneration, &villager_guard) == Guards::Change::Added);
    CHECK(ask(g, kVillager) == KILN_DEATH_GUARD_SKIP && g_calls == std::vector<char>({'p', 'o', 'v'}));
    CHECK(g.remove(kCombat) == Guards::Change::NotFound && g.size() == 3);  // its late removal touches nobody's
    CHECK(g.retire(kOther + 100) == Guards::Change::NotFound && g.set(kOther + 100, &other_guard) == Guards::Change::Revoked);
}

// A visit on a worker while the main thread sets and removes guards: every published list stays readable (ASan) and a
// guard that stays set is asked at every visit.
static void test_concurrent_visits() {
    Guards g;
    g.set(kCombat, &counting_guard);
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> visits{0}, skipped{0};
    std::thread worker([&] {
        while (!stop.load()) {
            if (g.ask(1, kVillager, 0) == KILN_DEATH_GUARD_SKIP) skipped.fetch_add(1);
            visits.fetch_add(1);
        }
    });
    for (int i = 0; i < 2000; ++i) {
        g.set(kOther, &counting_guard);
        g.remove(kOther);
    }
    stop.store(true);
    worker.join();
    CHECK(visits.load() > 0 && skipped.load() == visits.load());  // the guard that stayed answered every visit
}

int main() {
    test_two_owners_one_start();
    test_removed_by_its_owner();
    test_duplicate_owner_refused();
    test_full();
    test_retired_owner();
    test_concurrent_visits();
    std::printf("guards_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
