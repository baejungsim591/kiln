// SPDX-License-Identifier: MIT
// Production snapshot/mutation helpers and subscription entry points over fake leaves, plus concurrent retirement.
#include "../combat_internal.h"
#include "../inline_hit.h"
#include "../environment_damage.h"
#include "../inline_hit_layout.h"
#include "../../../plugins/emf/tests/fake_game_types.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <future>
#include <map>
#include <thread>
namespace {
std::map<std::pair<uint32_t, uint32_t>, std::vector<uint8_t>> components;
std::map<uint32_t, int32_t> health;
std::map<uint32_t, std::vector<uint8_t>> destructibles;
void *game_record = nullptr;
bool fail_read = false, fail_write = false;
} // namespace
namespace kc {
void *component(uintptr_t, uint32_t hash, uint32_t entity, uint64_t *size) {
    auto it = components.find({entity, hash});
    if (it == components.end())
        return nullptr;
    if (size)
        *size = it->second.size();
    return it->second.data();
}
bool read_health(uintptr_t, const void *, uint32_t entity, int32_t *cur, int32_t *max) {
    auto it = health.find(entity);
    if (it == health.end())
        return false;
    *cur = it->second;
    *max = 100;
    return true;
}
bool copy_bytes(void *out, const void *p, size_t size) {
    if ((p == game_record && fail_read) || (out == game_record && fail_write))
        return false;
    std::memcpy(out, p, size);
    return true;
}
bool read_u8(const void *p, uint8_t *out) { return copy_bytes(out, p, 1); }
bool read_u32(const void *p, uint32_t *out) { return copy_bytes(out, p, 4); }
namespace inlinehit {
const void* template_component(uintptr_t, uint32_t entity) {
    auto it=destructibles.find(entity);
    return it==destructibles.end()?nullptr:it->second.data();
}
bool guarded(KilnInlineHitFn fn, const KilnInlineHit *facts, KilnInlineHitChange *change, void *user) {
    try {
        fn(facts, change, user);
        return true;
    } catch (...) {
        return false;
    }
}
} // namespace inlinehit
} // namespace kc
namespace {
using namespace kc;
constexpr uint32_t kPlayerInputHash = fnv1a("keen::ecs::PlayerInput");
constexpr uint32_t kKilnImpactTag = 0xcb000000u;
uintptr_t world() { return 123; }
const void *registry() { return reinterpret_cast<void *>(123); }
#include "inline_hit_globals.h"
#include "inline_hit_under_test.h"
int calls = 0;
KilnInlineHit seen{};
bool cancel = false;
void KILN_CALL change_hit(const KilnInlineHit *h, KilnInlineHitChange *c, void *) {
    ++calls;
    seen = *h;
    c->amount *= 2;
    c->stamina += 3;
    c->reaction = 4;
    c->cancel = cancel;
}
void KILN_CALL throws(const KilnInlineHit *, KilnInlineHitChange *c, void *) {
    c->amount = 999;
    throw 1;
}
void KILN_CALL plus_one(const KilnInlineHit *, KilnInlineHitChange *c, void *) { ++c->amount; }
void KILN_CALL count_hit(const KilnInlineHit *, KilnInlineHitChange *, void *user) { ++*static_cast<int *>(user); }
void fill_catalog(fake_game_types::Catalog &catalog, uint64_t shift = 0) {
    const char *names[] = {"rootSourceId",   "sourceId",       "rootTargetId", "targetId",
                           "healthChange",   "staminaChange",  "flags",        "damageTypes",
                           "attackCategory", "weaponCategory", "programId",    "impactId",
                           "hitReaction",    "targetFaction",  "position",     "propagatedFromEntityId",
                           "candidateType",  "weaponPideId"};
    const uint32_t widths[] = {4, 4, 4, 4, 4, 4, 4, 2, 1, 4, 4, 4, 2, 1, 12, 4, 1, 4};
    std::vector<std::pair<std::string, uint64_t>> fields;
    std::vector<uint32_t> sizes;
    for (size_t i = 0; i < kc::inlinehit::FieldCount; ++i) {
        fields.emplace_back(names[i], i * 16 + shift);
        sizes.push_back(widths[i]);
    }
    catalog.add_struct("keen::ecs::HitCandidate", 336, std::move(fields), std::move(sizes));
    catalog.add_struct("keen::ecs::CombatFlags", 16, {{"handleHits", 2 + shift}}, {1});
    catalog.add_struct("keen::ecs::ItemState", 32, {{"itemId", 8 + shift}}, {4});
    catalog.add_struct("keen::ecs::Destructible", 16, {{"maxHealth", shift}}, {2});
    catalog.add_enum("keen::ecs::HitEventFlags", {{"WasBlocked", 0}, {"WasParried", 1}});
}
struct Blocking {
    std::mutex mu;
    std::condition_variable cv;
    bool entered = false, release = false;
};
void KILN_CALL blocked(const KilnInlineHit *, KilnInlineHitChange *, void *raw) {
    auto &b = *static_cast<Blocking *>(raw);
    std::unique_lock lock(b.mu);
    b.entered = true;
    b.cv.notify_all();
    b.cv.wait(lock, [&] { return b.release; });
}
} // namespace
int main() {
    using namespace kc::inlinehit;
    int checks = 0, failed = 0;
    auto check = [&](bool ok, const char *what) {
        ++checks;
        if (!ok) {
            ++failed;
            std::printf("FAIL %s\n", what);
        }
    };
    check(sizeof(KilnCombatApi) == 224 && offsetof(KilnCombatApi, hit_subscribe) == 184 &&
              offsetof(KilnCombatApi, max_health_get) == 176,
          "subscriptions append without moving old combat slots");
    fake_game_types::Catalog catalog;
    auto types = fake_game_types::api(&catalog);
    for (uint64_t shift : {0u, 8u}) {
        fill_catalog(catalog, shift);
        auto l = resolve(&types, 336);
        check(l.ok && l.at[Part] == 3 * 16 + shift && l.item == 8 + shift,
              "inline layouts follow reflected offsets, not upstream constants");
    }
    auto l = resolve(&types, 336);
    check(!resolve(&types, 335).ok, "wrong qualified record size refuses");
    catalog.drop("keen::ecs::CombatFlags");
    check(!resolve(&types, 336).ok, "missing handling flag never guesses a weakspot policy");
    fill_catalog(catalog);
    g_inline_layout = resolve(&types, 336);
    g_inline_on = g_inline_layout.ok;
    l = g_inline_layout;
    destructibles[4000] = std::vector<uint8_t>(16);
    uint16_t prop_health=250;
    std::memcpy(destructibles[4000].data()+l.destructible_health,&prop_health,2);
    check(inline_class(42)==1 && inline_class(0x3fe)==1 && inline_class(0x3ff)!=1,
          "EMF player class uses reserved player ids even without PlayerInput");
    check(inline_class(4000)==3, "template-only Destructible classifies as an object");
    check(inline_health(4000)==250, "unhit object health falls back to its template maximum");
    std::array<uint8_t, 336> bytes{};
    game_record = bytes.data();
    auto put = [&]<class T>(Field f, T v) { std::memcpy(bytes.data() + l.at[f], &v, sizeof v); };
    put(Attacker, uint32_t{2009});
    put(Source, uint32_t{55});
    put(Target, uint32_t{8});
    put(Part, uint32_t{7});
    put(Amount, int32_t{-10});
    put(Stamina, int32_t{-2});
    put(Impact, uint32_t{kKilnImpactTag | 1});
    put(WeaponEntity, uint32_t{55});
    put(Reaction, uint16_t{2});
    health[8] = 80;
    health[2009] = 100;
    kc::environment::Snapshot observation{};
    g_env_fog=true;g_env_fog_size=2;g_env_fog_at=1;g_env_death=7;
    components[{8,fnv1a("keen::ecs::EnvironmentSensor")}]={0,7};
    check(environment_read(8,2,&observation) && observation.health==80 && observation.instant && observation.instant_known,"deadly shroud comes from reflected sensor/enum facts");
    check(environment_read(8,4,&observation) && !observation.instant && observation.instant_known,"player drowning is not an instant nonplayer loss");
    health[2000]=20;check(environment_read(2000,4,&observation) && observation.instant,"nonplayer drowning reports instant provenance");
    check(!environment_read(4000,2,&observation),"environment reader never falls back to template Destructible");

    components[{8, kPlayerInputHash}] = {1};
    components[{2009, kHealthHash}] = std::vector<uint8_t>(40);
    components[{7, fnv1a("keen::ecs::CombatFlags")}] = std::vector<uint8_t>(16, 0);
    auto &item = components[{55, fnv1a("keen::ecs::ItemState")}];
    item.resize(32);
    const uint32_t item_id = 123;
    std::memcpy(item.data() + l.item, &item_id, 4);
    KilnHandle handle = 0;
    check(t_hit_subscribe(22, &change_hit, nullptr, &handle) == KILN_OK && handle,
          "native entry point accepts an owner-scoped inline subscriber");
    check(!inline_before(bytes.data()) && !calls, "a non-handling weakspot does not spend the once callback");
    t_inline_once.note(true);
    put(Part, uint32_t{8});
    put(From, uint32_t{7});
    check(!inline_before(bytes.data()) && calls == 1, "the first handling parent receives exactly one inline callback");
    check(read<int32_t>(bytes.data(), l.at[Amount]) == -20 && read<int32_t>(bytes.data(), l.at[Stamina]) == -5 &&
              read<uint16_t>(bytes.data(), l.at[Reaction]) == 4,
          "only final amount stamina and reaction are written back");
    check(seen.attacker == 2009 && seen.target == 8 && seen.part == 8 && seen.health_before == 80 &&
              seen.weapon_item == 123 && seen.from_mod && seen.target_class == 1 && seen.attacker_class == 2 &&
              seen.display_name[0],
          "worker snapshot supplies copied identity health item classes and a readable display name");
    t_inline_once.note(true);
    put(Part, uint32_t{10});
    put(From, uint32_t{8});
    check(!inline_before(bytes.data()) && calls == 1, "propagation after firing never invokes subscribers twice");
    t_inline_once.reset();
    cancel = true;
    put(Part, uint32_t{8});
    put(From, uint32_t{0});
    check(inline_before(bytes.data()) && calls == 2, "cancellation tells the hook to skip the complete original call");
    cancel = false;
    t_inline_once.reset();
    put(Flags, l.blocked);
    const auto health_change = read<int32_t>(bytes.data(), l.at[Amount]);
    check(!inline_before(bytes.data()) && seen.amount == 0 &&
              read<int32_t>(bytes.data(), l.at[Amount]) == health_change,
          "blocked hits expose zero health damage and cannot change the ignored health field");
    check(t_hit_unsubscribe(33, handle) == KILN_ERR_NOT_FOUND, "another owner cannot remove the subscription");
    check(t_hit_unsubscribe(22, handle) == KILN_OK, "own unsubscribe stops the inline callback");
    g_inline_on = false;
    check(t_hit_subscribe(22, &change_hit, nullptr, &handle) == KILN_ERR_UNAVAILABLE && !handle,
          "missing qualified seam refuses and clears the handle");
    g_inline_on = true;
    check(t_hit_subscribe(0, &change_hit, nullptr, &handle) == KILN_ERR_INVALID_ARGUMENT, "owner zero refuses");
    Callbacks callbacks;
    KilnHandle fault = 0, later = 0;
    callbacks.add(1, &throws, nullptr, &fault);
    callbacks.add(2, &plus_one, nullptr, &later);
    KilnInlineHit facts{};
    KilnInlineHitChange changed{};
    changed.size = sizeof changed;
    changed.amount = 10;
    callbacks.run(facts, changed, &guarded);
    check(changed.amount == 11, "faulting subscriber rolls back only its own edits; later subscribers still run");
    changed.amount = 10;
    callbacks.run(facts, changed, &guarded);
    check(changed.amount == 11, "faulting subscriber stays disabled");
    check(callbacks.retire(2) == KILN_OK && callbacks.add(2, &plus_one, nullptr, &later) == KILN_ERR_REVOKED,
          "retirement prevents the owner from registering again");
    int counted = 0;
    for (int i = 0; i < 80; ++i)
        check(callbacks.add(100 + i, &count_hit, &counted, &later) == KILN_OK,
              "native multicast has no EMF-sized listener cap");
    callbacks.run(facts, changed, &guarded);
    check(counted == 80, "all native subscribers beyond the EMF callback limit execute");
    struct Self { Callbacks registry; KilnHandle handle = 0; KilnResult result = KILN_OK; } self;
    self.registry.add(6, [](const KilnInlineHit *, KilnInlineHitChange *, void *raw) {
        auto &s = *static_cast<Self *>(raw);
        s.result = s.registry.remove(6, s.handle);
    }, &self, &self.handle);
    self.registry.run(facts, changed, &guarded);
    check(self.result == KILN_ERR_WRONG_THREAD && self.registry.remove(6, self.handle) == KILN_OK,
          "callback-thread unsubscribe refuses without deadlock or disabling the handle");
    Callbacks draining;
    Blocking block;
    KilnHandle token = 0;
    draining.add(7, &blocked, &block, &token);
    std::thread worker([&] {
        KilnInlineHitChange value{};
        draining.run(facts, value, &guarded);
    });
    {
        std::unique_lock lock(block.mu);
        block.cv.wait(lock, [&] { return block.entered; });
    }
    auto removed = std::async(std::launch::async, [&] { return draining.remove(7, token); });
    check(removed.wait_for(std::chrono::milliseconds(5)) == std::future_status::timeout,
          "unsubscribe waits while a callback still owns its function/user pointer");
    // Observe admission closing, not just the unsubscribe thread starting.
    while (draining.any()) std::this_thread::yield();
    auto retired = std::async(std::launch::async, [&] { return draining.retire(7); });
    check(retired.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout,
          "owner retirement joins an unsubscribe already draining its worker");
    {
        std::lock_guard lock(block.mu);
        block.release = true;
        block.cv.notify_all();
    }
    worker.join();
    check(removed.get() == KILN_OK && !draining.any(),
          "unsubscribe drains the callback before returning to an unloading owner");
    check(retired.get() == KILN_OK, "owner retirement completes after its worker");
    check(draining.close() == KILN_OK && draining.add(8, &plus_one, nullptr, &token) == KILN_ERR_UNAVAILABLE,
          "closed service cannot admit a racing subscription");
    // bugs-1206 (owner-retire-p1): the owner-retiring observer's close_owner never waits for the owner's running callback
    // (it may wait for the revoking thread), yet no callback of that owner starts after it returned; retire drains later.
    {
        Callbacks closing;
        Blocking held;
        KilnHandle mine = 0, theirs = 0;
        int mine_runs = 0, their_runs = 0;
        closing.add(9, &blocked, &held, &mine);
        std::thread running([&] {
            KilnInlineHitChange value{};
            closing.run(facts, value, &guarded);
        });
        {
            std::unique_lock lock(held.mu);
            held.cv.wait(lock, [&] { return held.entered; });
        }
        auto closed = std::async(std::launch::async, [&] { closing.close_owner(9); });
        check(closed.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
              "close_owner returns while the owner's callback is still running (it never waits)");
        {
            std::lock_guard lock(held.mu);
            held.release = true;
            held.cv.notify_all();
        }
        running.join();
        Callbacks admission;
        admission.add(11, &count_hit, &mine_runs, &mine);
        admission.add(12, &count_hit, &their_runs, &theirs);
        admission.close_owner(11);
        KilnInlineHitChange value{};
        admission.run(facts, value, &guarded);
        check(mine_runs == 0 && their_runs == 1, "a closed owner's callback starts no more; another owner's still runs");
        check(admission.add(11, &count_hit, &mine_runs, &later) == KILN_ERR_REVOKED, "a closed owner's later add is refused");
        check(admission.retire(11) == KILN_OK && admission.remove(11, mine) == KILN_ERR_NOT_FOUND && admission.any(),
              "retire after close_owner drains and removes the owner's entries, the other owner's stay");
    }
    Once once;
    int candidate = 0;
    check(!once.should_fire(&candidate, 1, 7, 0, false), "non-handling part keeps the callback available");
    once.note(true);
    check(once.should_fire(&candidate, 1, 8, 7, true), "handling parent fires");
    once.note(true);
    check(!once.should_fire(&candidate, 1, 9, 8, true), "same propagation chain fires once");
    once.note(false);
    check(once.should_fire(&candidate, 1, 8, 7, true),
          "a non-propagating prior call starts a new chain even at the reused address");
    std::printf("inline_hit_test: %d checks, %d failures\n", checks, failed);
    return failed ? 1 : 0;
}
