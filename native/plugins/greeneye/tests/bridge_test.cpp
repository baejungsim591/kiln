// SPDX-License-Identifier: MIT
// kiln_greeneye_bridge's logic (src/bridge.h, 0.2.0-dev.32.17): which tokens it knows, its answers and refusals, that it
// writes nothing past the caller's struct, and the token table under concurrent reloads. Since bugs-1206: each generation's
// own Kiln owner, retired (refused, then revoked) when the generation stops, the retire queue, what a revoke releases, and
// that a bridge call racing a retirement never leaves a live owner behind. No Windows code runs.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../src/bridge.h"

static int failed = 0, checks = 0;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) std::printf("FAIL %s\n", what);
    failed += !ok;
}

namespace {
KilnApi fake_api{};
int owner_calls = 0;
std::string last_owner_id;

KilnResult ask(const kgreeneye::bridge::Tokens& tokens, const void* token, KilnGreeneyeBridge* out, const KilnApi* api = &fake_api,
               KilnOwner owner = 0x700) {
    return kgreeneye::bridge::answer(
        token, out, api, [&](const void* t, std::string* id) { return tokens.find(t, id); },
        [&](const void*, const std::string& id, KilnOwner* o) {
            ++owner_calls;
            last_owner_id = id;
            *o = owner;
            return owner ? KILN_OK : KILN_ERR_UNAVAILABLE;
        });
}

// A fake core: owners made and revoked (with their names), and kiln.hooks' revoke_owner, in call order.
struct FakeCore {
    std::mutex mu;
    KilnOwner next = 100;
    std::map<KilnOwner, std::string> live;
    std::vector<std::string> calls;  // "hooks <o>" (kiln.hooks revoke_owner), "revoke <o>" (owner_revoke)
} core;
KilnOwner KILN_CALL core_owner_create(KilnStr id) {
    std::lock_guard l(core.mu);
    const KilnOwner o = core.next++;
    core.live[o] = std::string(id.ptr, id.len);
    return o;
}
void KILN_CALL core_owner_revoke(KilnOwner o) {
    std::lock_guard l(core.mu);
    core.live.erase(o);
    core.calls.push_back("revoke " + std::to_string(o));
}
KilnResult KILN_CALL core_hooks_revoke_owner(KilnOwner o) {
    std::lock_guard l(core.mu);
    core.calls.push_back("hooks " + std::to_string(o));
    return KILN_OK;
}
bool alive(KilnOwner o) {
    std::lock_guard l(core.mu);
    return core.live.count(o) != 0;
}
std::string name_of(KilnOwner o) {
    std::lock_guard l(core.mu);
    const auto it = core.live.find(o);
    return it == core.live.end() ? std::string() : it->second;
}
// What plugin.cpp makes for a generation (kcompat::gate::plain_owner): a core owner named "greeneye:<id>"
std::atomic<int> makes{0};
KilnOwner make_owner(const std::string& id) {
    ++makes;
    const std::string name = "greeneye:" + id;
    return core_owner_create(KilnStr{name.data(), name.size()});
}
}  // namespace

int main() {
    static_assert(sizeof(KilnGreeneyeBridge) == 24 && offsetof(KilnGreeneyeBridge, api) == 8 && offsetof(KilnGreeneyeBridge, owner) == 16);
    check(KILN_GREENEYE_BRIDGE_VERSION == 1u, "version 1");
    check(std::strcmp(KILN_GREENEYE_BRIDGE_EXPORT, "kiln_greeneye_bridge") == 0, "the export's name");
    // the smallest struct any kiln-greeneye answers is version 1's, for good: a later plugin with a larger struct still
    // answers a mod built against version 1 (the refusal is "smaller than version 1", never "smaller than mine")
    check(KILN_GREENEYE_BRIDGE_V1_SIZE == 24u && sizeof(KilnGreeneyeBridge) >= KILN_GREENEYE_BRIDGE_V1_SIZE,
          "version 1's 24 bytes are the minimum");

    kgreeneye::bridge::Tokens tokens;
    int gen1 = 0, gen2 = 0, other = 0, stranger = 0;
    tokens.add(&gen1, "worst-map");
    tokens.add(&gen2, "worst-map");  // a reload's second generation: the same mod
    tokens.add(&other, "quick-deposit");
    tokens.add(nullptr, "nobody");  // never a null token
    check(tokens.size() == 3, "three tokens, no null one");

    // a known token: the Kiln API and that mod's owner
    KilnGreeneyeBridge b{};
    b.size = sizeof b;
    check(ask(tokens, &gen1, &b) == KILN_OK, "a mod's token is answered");
    check(b.size == sizeof b && b.version == KILN_GREENEYE_BRIDGE_VERSION && b.api == &fake_api && b.owner == 0x700,
          "api, owner, version and size filled");
    check(last_owner_id == "worst-map", "the owner asked for is the token's mod");
    b = {};
    b.size = sizeof b;
    check(ask(tokens, &gen2, &b) == KILN_OK && last_owner_id == "worst-map", "every generation's token names its mod");
    check(ask(tokens, &other, &b) == KILN_OK && last_owner_id == "quick-deposit", "each mod its own owner");

    // refusals
    owner_calls = 0;
    b = {};
    b.size = sizeof b;
    b.api = &fake_api;
    b.owner = 99;
    check(ask(tokens, &stranger, &b) == KILN_ERR_NOT_FOUND, "a token kiln-greeneye never handed out is refused");
    check(b.api == nullptr && b.owner == 0 && b.size == sizeof b, "a refusal leaves api and owner 0");
    check(ask(tokens, nullptr, &b) == KILN_ERR_INVALID_ARGUMENT, "a null token is refused");
    check(owner_calls == 0, "no owner is made for a refused token");
    check(ask(tokens, &gen1, nullptr) == KILN_ERR_INVALID_ARGUMENT, "a null out is refused");
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE - 1;
    check(ask(tokens, &gen1, &b) == KILN_ERR_INVALID_ARGUMENT, "a short out is refused");
    b.size = 0;
    check(ask(tokens, &gen1, &b) == KILN_ERR_INVALID_ARGUMENT && b.size == 0, "a size of 0 is refused, nothing written");
    b = {};
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE;
    check(ask(tokens, &gen1, &b) == KILN_OK && b.size == KILN_GREENEYE_BRIDGE_V1_SIZE && b.owner == 0x700,
          "a version 1 caller is answered");
    b.size = sizeof b;
    check(ask(tokens, &gen1, &b, nullptr) == KILN_ERR_UNAVAILABLE, "no Kiln API: unavailable");
    check(ask(tokens, &gen1, &b, &fake_api, 0) == KILN_ERR_UNAVAILABLE && b.owner == 0 && b.api == nullptr,
          "no owner could be made: unavailable, nothing handed out");

    // a newer caller's larger struct: the v1 part is filled, nothing past it is written; size says what was filled
    struct {
        KilnGreeneyeBridge v1;
        unsigned char later[16];
    } big;
    std::memset(&big, 0xab, sizeof big);
    big.v1.size = sizeof big;
    check(ask(tokens, &gen1, &big.v1) == KILN_OK && big.v1.size == sizeof(KilnGreeneyeBridge) && big.v1.owner == 0x700,
          "a larger struct: v1 filled");
    bool untouched = true;
    for (const unsigned char c : big.later) untouched = untouched && c == 0xab;
    check(untouched, "nothing written past the v1 struct");
    std::memset(&big, 0xab, sizeof big);
    big.v1.size = sizeof big;
    check(ask(tokens, &stranger, &big.v1) == KILN_ERR_NOT_FOUND, "a larger struct, refused");
    untouched = true;
    for (const unsigned char c : big.later) untouched = untouched && c == 0xab;
    check(untouched && big.v1.size == sizeof big, "a refusal writes nothing past the v1 struct either, and keeps size");

    // reloads add generations while mods ask from their own threads
    std::vector<int> generations(2000);
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::thread reloads([&] {
        for (auto& g : generations) tokens.add(&g, "hot-mod");
        stop = true;
    });
    std::vector<std::thread> askers;
    for (int i = 0; i != 4; ++i)
        askers.emplace_back([&] {
            while (!stop) {
                std::string id;
                if (!tokens.find(&gen1, &id) || id != "worst-map") ++wrong;
                if (tokens.find(&stranger, &id)) ++wrong;
            }
        });
    reloads.join();
    for (auto& t : askers) t.join();
    std::string id;
    check(wrong == 0 && tokens.find(&generations.back(), &id) && id == "hot-mod" && tokens.size() == 2003,
          "the table under concurrent adds and finds");

    // ---- bugs-1206: each generation's own owner, revoked when the generation stops (hot reload, failed start) ----
    using kgreeneye::bridge::Retiring;
    kgreeneye::bridge::Tokens gens;
    int find1 = 0, find2 = 0, find3 = 0, qd1 = 0;
    gens.add(&find1, "find");
    gens.add(&find2, "find");  // its reload's next generation
    gens.add(&find3, "find");
    gens.add(&qd1, "quick-deposit");
    KilnOwner o1 = 0, o1again = 0, o2 = 0, o = 0;
    check(gens.owner(&find1, &o1, &make_owner) == KILN_OK && o1 && alive(o1) && name_of(o1) == "greeneye:find" && makes == 1,
          "a generation's first call makes its owner, named greeneye:<id>");
    check(gens.owner(&find1, &o1again, &make_owner) == KILN_OK && o1again == o1 && makes == 1,
          "the same generation gets the same owner again, made once");
    check(gens.owner(&find2, &o2, &make_owner) == KILN_OK && o2 && o2 != o1 && name_of(o2) == "greeneye:find",
          "the next generation of the same mod gets an owner of its own, with the same name");
    o = 77;
    check(gens.owner(&stranger, &o, &make_owner) == KILN_ERR_NOT_FOUND && o == 0 && makes == 2,
          "a token never handed out: not found, nothing made");

    // retiring a generation: refused from then on, and the owner it had is handed back to be revoked
    check(gens.retire(&find1) == o1, "retire hands back the generation's owner");
    o = 77;
    check(gens.owner(&find1, &o, &make_owner) == KILN_ERR_REVOKED && o == 0 && makes == 2,
          "a retired generation is refused and never gets a new owner");
    check(gens.retire(&find1) == 0, "a generation is retired once");
    check(gens.owner(&find2, &o, &make_owner) == KILN_OK && o == o2, "the generation after it keeps its own owner");
    check(gens.find(&find1, &id) && id == "find", "a retired generation's token still names its mod");
    check(gens.retire(&qd1) == 0, "a generation that never asked: nothing to revoke");
    check(gens.owner(&qd1, &o, &make_owner) == KILN_ERR_REVOKED && makes == 2,
          "a failed start's generation retired before it asked: never an owner later");
    check(gens.retire(&stranger) == 0 && gens.owner(&stranger, &o, &make_owner) == KILN_ERR_NOT_FOUND,
          "retiring an unknown token changes nothing");
    check(gens.owner(&find3, &o, [](const std::string&) { return KilnOwner{0}; }) == KILN_ERR_UNAVAILABLE && o == 0,
          "no owner could be made: unavailable");
    check(gens.owner(&find3, &o, &make_owner) == KILN_OK && o && o != o2, "and a later call makes it then");

    // the bridge's answer for a retired generation: revoked, nothing handed out
    b = {};
    b.size = sizeof b;
    b.api = &fake_api;
    b.owner = 99;
    check(kgreeneye::bridge::answer(
              &find1, &b, &fake_api, [&](const void* t, std::string* i) { return gens.find(t, i); },
              [&](const void* t, const std::string&, KilnOwner* out) { return gens.owner(t, out, &make_owner); }) ==
                  KILN_ERR_REVOKED &&
              b.api == nullptr && b.owner == 0 && b.size == sizeof b,
          "the bridge refuses a retired generation's token: revoked, api and owner 0");
    b = {};
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE;
    check(kgreeneye::bridge::answer(
              &find2, &b, &fake_api, [&](const void* t, std::string* i) { return gens.find(t, i); },
              [&](const void* t, const std::string&, KilnOwner* out) { return gens.owner(t, out, &make_owner); }) == KILN_OK &&
              b.owner == o2 && b.api == &fake_api && b.size == KILN_GREENEYE_BRIDGE_V1_SIZE,
          "a version 1 caller of a live generation gets that generation's owner");

    // what a revoke releases: kiln.hooks' hooks and patches of the owner first (the core's owner_revoke leaves them),
    // then the owner itself (ticks, posts, log lines, and every service's state for it)
    KilnApi api{};
    api.owner_revoke = &core_owner_revoke;
    KilnHooksApi hooks{};
    hooks.revoke_owner = &core_hooks_revoke_owner;
    core.calls.clear();
    kgreeneye::bridge::release(&api, &hooks, o1);
    check(core.calls == std::vector<std::string>{"hooks " + std::to_string(o1), "revoke " + std::to_string(o1)} && !alive(o1),
          "release: kiln.hooks revoke_owner, then owner_revoke");
    core.calls.clear();
    kgreeneye::bridge::release(&api, &hooks, 0);
    kgreeneye::bridge::release(&api, nullptr, o2);
    check(core.calls == std::vector<std::string>{"revoke " + std::to_string(o2)}, "release: owner 0 is never revoked; no kiln.hooks: owner_revoke alone");
    kgreeneye::bridge::release(nullptr, nullptr, o2);  // no Kiln API: nothing (and no crash)

    // the retire queue: Swap/Decline queue a generation under the hook owner's locks; a safe point drains it later
    kgreeneye::bridge::Tokens q;
    int r1 = 0, r2 = 0, r3 = 0;
    q.add(&r1, "worst-map");
    q.add(&r2, "worst-map");
    q.add(&r3, "worst-map");
    KilnOwner w1 = 0, w2 = 0;
    q.owner(&r1, &w1, &make_owner);
    q.owner(&r2, &w2, &make_owner);
    Retiring retiring;
    retiring.push(&r1);
    retiring.push(&r3);  // a generation that never asked (a declined start)
    check(q.owner(&r1, &o, &make_owner) == KILN_OK && o == w1 && alive(w1), "queued, not yet retired: still answered");
    std::vector<std::pair<const void*, KilnOwner>> released;
    const size_t drained = retiring.drain(q, [&](const void* t, KilnOwner owner) { released.emplace_back(t, owner); });
    check(drained == 2 && released.size() == 1 && released[0].first == &r1 && released[0].second == w1,
          "drain retires every queued generation and releases each owner one had");
    check(q.owner(&r1, &o, &make_owner) == KILN_ERR_REVOKED && q.owner(&r3, &o, &make_owner) == KILN_ERR_REVOKED,
          "drained generations are refused");
    check(q.owner(&r2, &o, &make_owner) == KILN_OK && o == w2, "a generation not queued keeps its owner");
    released.clear();
    check(retiring.drain(q, [&](const void* t, KilnOwner owner) { released.emplace_back(t, owner); }) == 0 && released.empty(),
          "a drained queue is empty");

    // a bridge call racing the retirement of its generation never leaves a live owner behind (ThreadSanitizer run too)
    {
        kgreeneye::bridge::Tokens race;
        std::vector<int> racers(300);
        for (auto& g : racers) race.add(&g, "racer");
        std::mutex made_mu;
        std::map<const void*, std::set<KilnOwner>> made;  // every owner made, by generation
        auto make_racer = [&](const void* t) {
            return [&, t](const std::string& rid) {
                const KilnOwner m = make_owner(rid);
                std::lock_guard l(made_mu);
                made[t].insert(m);
                return m;
            };
        };
        std::atomic<bool> done{false};
        std::atomic<int> after_retire{0};
        Retiring rq;
        std::vector<std::thread> callers;
        for (int i = 0; i != 3; ++i)
            callers.emplace_back([&, i] {
                for (size_t k = static_cast<size_t>(i); !done; k = (k + 1) % racers.size()) {
                    KilnOwner got = 0;
                    race.owner(&racers[k], &got, make_racer(&racers[k]));
                }
            });
        std::thread retirer([&] {
            for (auto& g : racers) {
                rq.push(&g);
                rq.drain(race, [&](const void*, KilnOwner owner) { kgreeneye::bridge::release(&api, nullptr, owner); });
                KilnOwner got = 0;
                if (race.owner(&g, &got, make_racer(&g)) != KILN_ERR_REVOKED || got) ++after_retire;
            }
            done = true;
        });
        retirer.join();
        for (auto& t : callers) t.join();
        size_t made_count = 0, left = 0;
        for (const auto& [t, owners] : made) {
            made_count += owners.size();
            check(owners.size() == 1, "a generation's owner is made once, however many threads ask");
            for (const KilnOwner m : owners) left += alive(m);
        }
        check(after_retire == 0, "after its retirement no call gets an owner for the generation");
        check(left == 0, "every owner made for a retired generation was revoked");
        std::printf("bridge_test: race: %zu of %zu generations asked before their retirement\n", made_count, racers.size());
    }

    std::printf("bridge_test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
