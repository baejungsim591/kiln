// SPDX-License-Identifier: MIT
// The real job queue, destruction observer, Pre transfer and ABI drain, with no game or Wine.
#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <iostream>
#include <thread>
#include "../rules.cpp"

namespace {
bool test_exists[4] = {false, true, true, true};
bool test_lifecycle = true, test_symbol = true;
int warnings = 0, drops = 0;
KilnWorldEventFn world_event = nullptr;
void destroyed(uint32_t e, uintptr_t storage = 0x1020) {
    safetyhook::Context ctx{storage, e};
    kcr::hk_life_destroy(ctx);
}
void pre() { kcr::rules_pre_work(); }
}

// kiln::RawHook leaks its small state block on purpose (a handler may still read it after a re-install).
extern "C" const char* __lsan_default_suppressions() { return "leak:kiln::RawHook::install\n"; }

// kiln.hooks v2 stand-in: kiln::MidHook2 needs api->service("kiln.hooks", 2) with mid2 and revoke.
KilnHooksApi g_hooks{};
int g_mid_links = 0;  // live mid links
constexpr KilnHandle kRawBase = 1000;  // raw link handles start here
int g_raw_added = 0, g_raw_live = 0;   // raw links ever added / live

namespace kcr {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint64_t g_step = 1;
Layout L;
Fns fn;
Features F;
ArsenalLayout AL;
void logf(int level, const char*, ...) {
    if (level == KILN_LOG_WARN) ++warnings;
    if (level == KILN_LOG_DEBUG) ++drops;
}
bool on_tick() { return true; }
uintptr_t world() { return 0x1000; }
bool entity_exists(KilnEntity e) { return e < 4 && test_exists[e]; }
void* component(KilnEntity, uint32_t, uint32_t*) { return nullptr; }
bool seh_read(const void*, void*, size_t) { return false; }
bool seh_write(void*, const void*, size_t) { return false; }
void (*g_on_current_entity)() = nullptr;  // review-owner-retire-p2: runs inside a job dispatch (ctx_entity)
bool seh_current_entity(void*, uint32_t* out) {
    if (g_on_current_entity) g_on_current_entity();
    return *out = 0, false;
}
RuleUses arsenal_uses() { return {}; }
}

int main() {
    using namespace kcr;
    KilnApi api{};
    api.size = sizeof api;
    api.feature = [](KilnStr) { return test_lifecycle; };
    api.symbol = [](KilnStr, uintptr_t* out) -> KilnResult {
        *out = test_symbol ? 0x2000 : 0;
        return test_symbol ? KILN_OK : KILN_ERR_UNAVAILABLE;
    };
    g_hooks.header = {sizeof g_hooks, KILN_HOOKS_VERSION};
    g_hooks.mid2 = [](KilnOwner, uintptr_t, const KilnHookOrder*, KilnMidFn, void*, KilnHandle* out) -> KilnResult {
        *out = ++g_mid_links;
        return KILN_OK;
    };
    g_hooks.raw_detour = [](KilnOwner, uintptr_t, const KilnHookOrder*, void* fn, void** original, KilnHandle* out) -> KilnResult {
        *original = fn;  // never called here
        *out = kRawBase + static_cast<KilnHandle>(++g_raw_added);
        ++g_raw_live;
        return KILN_OK;
    };
    g_hooks.revoke = [](KilnHandle h) -> KilnResult {
        if (h > kRawBase) --g_raw_live;
        else --g_mid_links;
        return KILN_OK;
    };
    api.service = [](KilnStr, uint32_t) -> const void* { return &g_hooks; };
    api.subscribe_world = [](KilnOwner, KilnWorldEventFn fn, void*, KilnHandle*) -> KilnResult {
        world_event = fn;
        return KILN_OK;
    };
    g_api = &api;
    L.world_storage = 0x20;
    rules_lifetime_init();
    assert(g_mid_links == 1);  // the destroy observer is one mid link on spawn/DestroyEntity
    pre();
    assert(g_life_storage == 0x1020 && world_event);
    KilnRuleWork out[2]{};

    // The job captures tokens before the Pre transfer. No exists=false gap, same ID and storage address.
    std::thread job([] { want(W_ACTION, 1, 10, 2); });
    job.join();
    auto original = g_want.front().life;
    assert(original && g_want.front().target_life);
    destroyed(1);
    want(W_ACTION, 1, 11, 2);
    assert(g_want.back().life != original);
    pre();
    assert(rules_drain_api(out, 1) == 1 && out[0].id == 11);  // skips stale work without ending the drain early
    assert(rules_drain_api(out, 1) == 0 && drops == 1);

    // Destruction between Pre and drain also invalidates work; the replacement has its own fresh token.
    want(W_ACTION, 1, 12, 2);
    pre();
    destroyed(1);
    want(W_ACTION, 1, 13, 2);
    assert(rules_drain_api(out, 1) == 0 && drops == 2);
    pre();
    assert(rules_drain_api(out, 1) == 1 && out[0].id == 13);

    // A replaced target cannot inherit a queued action either.
    want(W_ACTION, 1, 14, 2);
    pre();
    destroyed(2);
    assert(rules_drain_api(out, 1) == 0 && drops == 3);

    // A different world's destruction must not invalidate the server entity.
    want(W_ACTION, 1, 15);
    destroyed(1, 0x9000);
    pre();
    assert(rules_drain_api(out, 1) == 1 && out[0].id == 15 && drops == 3);

    // Missing live entity is refused even if its destruction notification has not arrived.
    want(W_ACTION, 1, 16);
    pre();
    test_exists[1] = false;
    assert(rules_drain_api(out, 1) == 0 && drops == 4);
    test_exists[1] = true;
    assert(warnings == 0);

    want(W_ACTION, 1, 17);
    pre();
    want(W_ACTION, 1, 18);
    KilnWorldEvent stopped{};
    stopped.kind = KILN_WORLD_SERVER;
    stopped.event = KILN_WORLD_STOPPING;
    world_event(&stopped, nullptr);
    assert(g_work.empty() && g_want.empty() && g_lives.empty() && !g_life_storage);
    pre();
    want(W_ACTION, 1, 19);
    assert(g_want.back().life != original);
    rules_lifetime_unload(nullptr);
    assert(g_want.empty() && g_lives.empty() && !g_life_destroy && g_mid_links == 0);  // the unload revoked its link

    // Unknown builds retain ID-based behaviour, with one warning for repeated actions.
    test_symbol = false;
    rules_lifetime_init();
    want(W_ACTION, 1, 20);
    want(W_ACTION, 1, 21);
    pre();
    assert(rules_drain_api(out, 2) == 2 && out[0].id == 20 && out[1].id == 21 && warnings == 1);
    want(W_ACTION, 1, 22);
    pre();
    assert(rules_drain_api(out, 1) == 1 && warnings == 1);
    test_symbol = true;
    test_lifecycle = false;
    rules_lifetime_init();
    assert(!g_life_destroy);
    api.size = offsetof(KilnApi, side);  // old core: do not read appended lifecycle entries
    rules_lifetime_init();
    assert(!g_life_destroy);

    // Link churn: kiln.hooks never frees a link. Rules that come and go install the constraint/action pair at most
    // kMaxRounds times; after that the links stay in through idle spells and the next use adds none.
    api.size = sizeof api;
    g_s_constraint = 0x3000;
    g_s_action = 0x3100;
    for (int i = 0; i < 200; ++i) {
        assert(rules_ensure_hooks() && g_rule_hooks && g_raw_live == 2);
        rules_unhook_if_idle();  // nothing uses them (no handlers, no arsenal rules, no overrides)
        assert(!g_rule_hooks);
    }
    assert(g_raw_added == 2 * static_cast<int>(kMaxRounds) && g_raw_live == 2);  // parked, not revoked
    assert(rules_ensure_hooks() && g_rule_hooks && g_raw_added == 2 * static_cast<int>(kMaxRounds));

    // bugs-1206 (owner-retire-p2): the core revoked owner 70 (a stopped Greeneye generation). The owner-retiring
    // observer's admission part (creatures.cpp: mark, then rules_close_owner) takes its job handlers at once, on the
    // revoking thread, so its next generation (owner 80) registers the same id; owner 70's later handler is refused and
    // its later removal leaves owner 80's handler alone.
    const KilnRuleJobFn old_fn = [](KilnEntity, uint32_t, uint32_t, void*) -> uint32_t { return 1; };
    const KilnRuleJobFn new_fn = [](KilnEntity, uint32_t, uint32_t, void*) -> uint32_t { return 2; };
    assert(rules_job_handler_api(70, 5, old_fn, nullptr) == KILN_OK && g_handlers[5].fn.load() == old_fn);
    assert(rules_job_handler_api(70, 6, old_fn, nullptr) == KILN_OK);
    assert(rules_job_handler_api(80, 5, new_fn, nullptr) == KILN_ERR_INVALID_ARGUMENT);  // a live owner's id stays its own
    std::thread revoker([] {  // a client world's thread
        kiln::retire::mark(70);
        rules_close_owner(70);
    });
    revoker.join();
    int retire_failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) ++retire_failures, std::cerr << "FAIL owner-retire: " << what << "\n";
    };
    check(!g_handlers[5].fn.load() && !g_handlers[6].fn.load(), "the revoked owner's handlers are gone at the revoke");
    check(rules_job_handler_api(80, 5, new_fn, nullptr) == KILN_OK, "the next generation registers the same id");
    check(g_handlers[5].fn.load() == new_fn && g_handlers[5].owner == 80, "the id is the next generation's");
    check(rules_job_handler_api(70, 7, old_fn, nullptr) == KILN_ERR_REVOKED, "the revoked owner's later handler is refused");
    check(!g_handlers[7].fn.load(), "nothing of the revoked owner's was stored");
    check(rules_job_handler_api(70, 5, nullptr, nullptr) == KILN_OK && g_handlers[5].fn.load() == new_fn,
          "the revoked owner's later removal leaves the next generation's handler");
    int live = 0;
    for (const Handler& h : g_handlers) live += h.fn.load() != nullptr;
    check(live == 1, "one handler left");

    // review-owner-retire-p2: the observer frees an id on the revoking thread while job threads run, and the next
    // generation may take it at once. A dispatch that loaded the revoked generation's function before that must never
    // call it with the next generation's user. Here the close and the new registration land inside the dispatch, in
    // ctx_entity (a compiler that evaluates the call's arguments left to right reads the user after it).
    static int old_tag = 11, new_tag = 22;
    static int got = 0, calls = 0;
    const KilnRuleJobFn tagged_old = [](KilnEntity, uint32_t, uint32_t, void* user) -> uint32_t {
        ++calls;
        got = *static_cast<int*>(user);
        return 1;
    };
    const KilnRuleJobFn tagged_new = [](KilnEntity, uint32_t, uint32_t, void*) -> uint32_t { return 1; };
    check(rules_job_handler_api(90, 9, tagged_old, &old_tag) == KILN_OK, "owner 90 takes id 9");
    static KilnRuleJobFn s_new = nullptr;
    s_new = tagged_new;
    g_on_current_entity = [] {
        g_on_current_entity = nullptr;
        kiln::retire::mark(90);
        rules_close_owner(90);
        rules_job_handler_api(91, 9, s_new, &new_tag);
    };
    uint8_t job_ctx[16]{};
    RuleCond job_cond{};
    job_cond.kind = KILN_RC_JOB;
    job_cond.id = 9;
    eval_kiln(job_ctx, &job_cond);
    g_on_current_entity = nullptr;
    check(!calls || got == old_tag, "a revoked generation's handler never gets the next generation's user");
    check(g_handlers[9].fn.load() == tagged_new && g_handlers[9].owner == 91, "id 9 is the next generation's");
    if (retire_failures) {
        std::cerr << "creatures rule queue owner-retire: " << retire_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "creatures rule queue: normal, replacement, target, lifecycle, fallback, link churn and owner-retire tests passed\n";
}
