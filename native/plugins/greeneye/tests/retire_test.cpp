// SPDX-License-Identifier: MIT
// Exercise the production safe points, leases and stop flag, not a model of their callers. Cross-build the
// greeneye-retire-test target and run it under Wine (no game). The bridge table/queue also run under Linux TSan.
#include "../src/hot.cpp"

namespace kgreeneye {
void Log(const char*, ...) {}
void ModLog(size_t, const char*) {}
std::string Narrow(const std::wstring& w) { return std::string(w.begin(), w.end()); }
}  // namespace kgreeneye

namespace {
int checks = 0, failed = 0, revokes = 0;
KilnOwner next_owner = 100, last_revoked = 0;
const void* last_successor = nullptr;  // what the revoker was told took over (Swap), or null (Decline)
bool last_direct = false;              // the revoker may revoke at once (on_ready: before the first tick)
void check(bool ok, const char* why) {
    ++checks;
    failed += !ok;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", why);
}
KilnOwner make_owner(const std::string&) { return next_owner++; }
const char* revoke(KilnOwner o, const void* successor, bool direct) {
    ++revokes;
    last_revoked = o;
    last_successor = successor;
    last_direct = direct;
    return "revoked (test)";
}
void next_ui(void*) {}
// plugin.cpp retry_idle (greeneye-run-idle): the revokes a live world held back, tried again (KilnApi.run_idle) at every
// lock-free safe point after its retirements
int retries = 0, revokes_at_retry = -1;
void retry() {
    ++retries;
    revokes_at_retry = revokes;
}
}  // namespace

int main() {
    hot::g_starting = false;
    hot::g_hotReload = true;
    hot::SetRevoke(&revoke);
    hot::SetRetry(&retry);
    hot::g_uiLoopNext = &next_ui;
    hot::Mod mod;
    mod.info.id = "retire-test";
    hot::Generation active;
    active.mod = &mod;
    mod.active = &active;
    std::vector<std::unique_ptr<hot::Generation>> generations;
    auto generation = [&] {
        auto g = std::make_unique<hot::Generation>();
        g->mod = &mod;
        hot::g_tokens.add(g.get(), mod.info.id);
        generations.push_back(std::move(g));
        return generations.back().get();
    };
    auto owner = [&](hot::Generation* g, KilnOwner* out) { return hot::OwnerOfToken(g, out, &make_owner); };
    auto queue = [&] {
        auto* g = generation();
        KilnOwner o = 0;
        owner(g, &o);
        hot::g_retiring.push(g);
    };
    queue();
    hot::Poll();  // the exact function handed to mods as GreeneyeHost.poll
    check(revokes == 0, "a mod's host->poll never drains retirements");

    // A game entry point may itself be wrapped by a Greeneye detour: calling the original enters the loader's
    // safe point with that detour's lease still held. A retiring owner's callback can need the very same gate.
    check(hot::Enter(&active), "active generation holds a real mod lease");
    hot::RetireDue();  // the dedicated server's watcher calls exactly this after Poll
    hot::PollFromKiln();
    hot::UiLoopHook(nullptr);
    check(revokes == 0, "all runtime safe points defer retirement inside a mod lease");
    check(retries == 0, "...and the main-menu revokes a live world held back (run_idle must not run under a lease)");
    hot::Leave();
    hot::RetireDue();
    check(revokes == 1, "the first lock-free safe point revokes the queued owner once");
    check(retries == 1 && revokes_at_retry == 1, "...then tries the held-back main-menu revokes, after its retirements");
    check(!last_direct, "...handing the revoke to Kiln's tick (a safe point after on_ready is not the tick thread)");
    hot::RetireDue();
    check(revokes == 1, "a later safe point does not revoke it twice");

    queue();
    hot::g_staging = &active;
    hot::RetireDue();
    check(revokes == 1, "a nested safe point during GreeneyeModStart defers retirement");
    hot::g_staging = nullptr;
    hot::RetireDue();
    check(revokes == 2, "retirement proceeds after GreeneyeModStart returns");

    queue();
    AcquireSRWLockExclusive(&mod.gate);
    hot::t_swapping = &mod;
    hot::RetireDue();
    check(revokes == 2, "a nested safe point during a swap defers retirement");
    hot::t_swapping = nullptr;
    ReleaseSRWLockExclusive(&mod.gate);
    hot::RetireDue();
    check(revokes == 3, "retirement proceeds after the exclusive swap gate is released");

    // Actual Swap/Decline paths: no bridge user, a successful reload, a failed reload, and a failed first start.
    auto* old = generation();
    auto* replacement = generation();
    KilnOwner old_owner = 0, new_owner = 0, got = 0;
    owner(old, &old_owner);
    owner(replacement, &new_owner);
    mod.active = old;
    hot::Swap(replacement);
    check(revokes == 3 && owner(old, &got) == KILN_OK, "Swap queues, but does not revoke under its caller's locks");
    hot::RetireDue();
    check(revokes == 4 && last_revoked == old_owner && owner(old, &got) == KILN_ERR_REVOKED,
          "the server safe point revokes the swapped-out generation and refuses its token");
    check(last_successor == replacement && !last_direct,
          "...naming the generation that took over (its owner keeps the mod's kiln.gate values), via Kiln's tick");
    check(owner(replacement, &got) == KILN_OK && got == new_owner, "the replacement keeps its own owner");
    auto* declined = generation();
    KilnOwner declined_owner = 0;
    owner(declined, &declined_owner);
    std::string outcome;
    hot::Decline(declined, "test failure", true, outcome);
    hot::RetireDue();
    check(revokes == 5 && last_revoked == declined_owner && owner(declined, &got) == KILN_ERR_REVOKED,
          "Decline retires only the failed reload's owner");
    check(last_successor == nullptr, "...naming no successor (its own start failed: nothing took over from it)");
    check(mod.active.load() == replacement && owner(replacement, &got) == KILN_OK && got == new_owner,
          "a failed reload leaves the previous active generation and owner intact");
    auto* never_asked = generation();
    hot::Decline(never_asked, "no bridge call", true, outcome);
    hot::RetireDue();
    check(revokes == 5 && owner(never_asked, &got) == KILN_ERR_REVOKED,
          "a declined generation with no owner is refused without a revoke");
    auto* failed_start = generation();
    KilnOwner failed_owner = 0;
    owner(failed_start, &failed_owner);
    mod.active = nullptr;
    hot::Decline(failed_start, "failed first start", false, outcome);
    hot::g_starting = true;
    hot::RetireDue();  // StartMod's pre-first-tick drain must still work while g_starting is true.
    hot::g_starting = false;
    check(revokes == 6 && last_revoked == failed_owner && owner(failed_start, &got) == KILN_ERR_REVOKED,
          "a failed first start's owner is retired before the first tick");
    check(last_direct && last_successor == nullptr, "...at once: on_ready runs before the first tick");

    queue();
    hot::Stop();
    const int retried = retries;
    hot::RetireDue();
    hot::PollFromKiln();
    hot::UiLoopHook(nullptr);
    check(revokes == 6, "no runtime safe point restores code or revokes owners after Stop");
    check(retries == retried, "...nor tries the main-menu revokes");
    std::printf("retire_test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
