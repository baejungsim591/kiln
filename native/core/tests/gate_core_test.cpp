// SPDX-License-Identifier: MIT
// Host test of the Gate's core (src/services/gate_core.cpp) against a fake core and fake binders (gate_test_support.h):
// DESIGN 10.4's G1a list. Queue order with generations and unnamed mods, same-turn conflicts, hold composition
// (pin/min/max/range), cadences (step, change, inline), budget carry-over and round-robin, journal bounds and compaction,
// revert/keep/drifted/parked, the reload grace, txn all-or-nothing, owner revoke, wrong thread; also refusals, results,
// notices, sub-owners, layered kinds, actions, events, PENDING writes, the report and the persistence seams.
// Run by test-gate-core.sh (ASan/UBSan).
#include "gate_test_support.h"

#include <future>
#include <optional>

using namespace gt;
using kiln::gate::Gate;

namespace {

struct Fixture {
    Core core;
    kiln::gate::Config cfg;
    std::unique_ptr<Gate> g;
    Creatures cr;
    KilnOwner svc = 0;
    uint64_t step = 0;
    explicit Fixture(kiln::gate::Config c = kiln::gate::Config()) : cfg(c) {
        core.world_thread[0] = core.world_thread[1] = core.world_thread[2] = std::this_thread::get_id();
        g = std::make_unique<Gate>(core.env(), cfg);
        core.gate = g.get();
        svc = core.make("service:kiln-combat");
        cr.add(*g, svc);
        for (uint64_t i = 1; i <= 8; ++i) cr.spawn(i);
    }
    void turn(uint32_t k = KILN_WORLD_SERVER) { g->turn(k, ++step); }
    KilnOwner mod(const std::string& id) { return core.make("mod:" + id); }
    uint64_t put(KilnOwner o, uint32_t f, uint64_t ent, KilnContentValue v, uint32_t op = KILN_GATE_OP_SET,
                 uint32_t removal = 0) {
        KilnGateWrite w = wr(cr.field(f), Creatures::key(ent), v, op);
        w.removal = removal;
        uint64_t t = 0;
        if (g->write(o, &w, &t) != KILN_OK) return 0;
        return t;
    }
    KilnHandle hold(KilnOwner o, uint32_t f, uint64_t ent, uint32_t kind, KilnContentValue lo,
                    KilnContentValue hi = KilnContentValue{}, uint32_t removal = 0, uint32_t cadence = 0,
                    uint64_t* ticket = nullptr) {
        KilnGateHold h = hd(cr.field(f), Creatures::key(ent), kind, lo, hi);
        h.removal = removal;
        h.cadence = cadence;
        KilnHandle out = 0;
        if (g->hold(o, &h, &out, ticket) != KILN_OK) return 0;
        return out;
    }
};

struct EffectFixture : Fixture {
    OwnedEffects owned;
    EffectFixture() {
        owned.add_owned(*g, svc);
        owned.spawn(1);
        g->world_started(KILN_WORLD_SERVER, 42);
    }
    uint64_t put_effect(KilnOwner o, int64_t v, uint32_t removal = 0) {
        auto w = wr(owned.first, Creatures::key(1), vi(v));
        w.removal = removal;
        w.source = ks("test source");
        uint64_t t = 0;
        g->write(o, &w, &t);
        return t;
    }
    KilnHandle pin(KilnOwner o, int64_t v, uint64_t* ticket = nullptr, uint32_t removal = 0) {
        auto h = hd(owned.first, Creatures::key(1), KILN_GATE_PIN, vi(v));
        h.removal = removal;
        h.source = ks("pin source");
        KilnHandle handle = 0;
        g->hold(o, &h, &handle, ticket);
        return handle;
    }
    const OwnedEffects::Effect* last(uint32_t event) const {
        for (auto i = owned.effects.rbegin(); i != owned.effects.rend(); ++i)
            if (i->event == event) return &*i;
        return nullptr;
    }
    void expire(KilnOwner o) { core.revoke(o); turn(); turn(); turn(); }
};

void test_set_only_admission() {
    EffectFixture f;
    const auto m = f.mod("m");
    for (auto op : {KILN_GATE_OP_ADD, KILN_GATE_OP_MUL}) {
        auto w = wr(f.owned.first, Creatures::key(1), vi(2), op);
        uint64_t t = 0;
        f.g->write(m, &w, &t);
        const auto r = res(*f.g, t);
        check(r.outcome == KILN_GATE_REFUSED && std::string(r.reason) == "gate:not_exact: ai.target takes SET only",
              "test_set_only_admission: arithmetic refused at submission");
        uint64_t txn = 0;
        f.g->txn_begin(m, &txn);
        w.txn = txn;
        f.g->write(m, &w, &t);
        check(res(*f.g, t).outcome == KILN_GATE_REFUSED, "test_set_only_admission: transaction member cannot stage arithmetic");
        f.g->txn_commit(m, txn, &t);
    }
    f.turn();
    check(f.owned.reads == 0 && f.owned.scalar_writes == 0 && f.owned.effects.empty(),
          "test_set_only_admission: no binder reads or writes");
    KilnGateField field{};
    field.size = sizeof field;
    f.g->resolve(ks("owned[e:1.1].ai.target"), &field, nullptr);
    check(!(field.flags & (KILN_GATE_FIELD_SET_ONLY | KILN_GATE_FIELD_OWNED_EFFECTS)),
          "test_set_only_admission: private flags not public");
    OwnedEffects bad;
    bad.build_owned();
    bad.registry = "bad";
    bad.kind.registry = ks(bad.registry);
    bad.kind.owned_effect = nullptr;
    check(f.g->register_kind(f.svc, &bad.kind, nullptr, nullptr) == KILN_ERR_INVALID_ARGUMENT,
          "test_set_only_admission: owned flag requires callback");
}

void test_owned_effect_equal_apply() {
    EffectFixture f;
    const auto m = f.mod("m");
    const auto t = f.put_effect(m, 100);
    f.turn();
    auto e = f.last(KILN_GATE_EFFECT_APPLY);
    check(e && !(e->flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) && e->mod == "m" && e->session == 42 &&
          e->owner == m && e->source == "test source" && res(*f.g, t).outcome == KILN_GATE_APPLIED,
          "test_owned_effect_equal_apply: equal once dispatches with cause and no scalar write");
    f.pin(m, 100);
    f.turn();
    e = f.last(KILN_GATE_EFFECT_APPLY);
    check(e && e->holds.size() == 1 && f.owned.timer, "test_owned_effect_equal_apply: equal pin dispatches full claim");
    const auto n = f.owned.effects.size();
    f.g->run_holds(f.owned.kind_id, ++f.step);
    f.g->run_holds(f.owned.kind_id, ++f.step);
    check(f.owned.effects.size() == n + 2 && f.owned.scalar_writes == 0,
          "test_owned_effect_equal_apply: every after-programs equality check dispatches, never write callback");
    check(has(journal(*f.g, "owned[e:1.1].ai.target"), R"("effects":{"owned":true})"),
          "test_owned_effect_equal_apply: ordinary journal nests backend effects");
    // Installing a callback alone is not an opt-in: ordinary equality and bwrite are unchanged.
    const auto before = f.cr.calls.size();
    f.put(m, 0, 1, vi(100));
    f.turn();
    check(f.cr.calls.size() == before, "test_owned_effect_equal_apply: unflagged equality still skips binder");
    OwnedEffects plain;
    plain.build_owned();
    plain.registry = "plain";
    plain.kind.registry = ks(plain.registry);
    plain.descs[0].flags &= ~(KILN_GATE_FIELD_OWNED_EFFECTS | KILN_GATE_FIELD_SET_ONLY);
    f.g->register_kind(f.svc, &plain.kind, &plain.kind_id, &plain.first);
    plain.spawn(1);
    auto w = wr(plain.first, Creatures::key(1), vi(101));
    uint64_t tplain = 0;
    f.g->write(m, &w, &tplain);
    f.turn();
    check(plain.scalar_writes == 1 && plain.effects.empty(),
          "test_owned_effect_equal_apply: callback without flag still uses old bwrite");
    w.value = vi(101);
    f.g->write(m, &w, &tplain);
    f.turn();
    check(plain.scalar_writes == 1 && plain.effects.empty(),
          "test_owned_effect_equal_apply: callback without flag keeps equality optimization");
    EffectFixture fault;
    fault.owned.fault_effect = true;
    const auto refused = fault.put_effect(fault.mod("fault"), 100);
    fault.turn();
    check(has(res(*fault.g, refused).reason, "gate:no_binder") && fault.core.logged("faulted"),
          "test_owned_effect_equal_apply: owned callback uses existing fault guard");
}

void test_owned_effect_release_and_revert() {
    for (const auto how : {KILN_GATE_REMOVAL_REVERT, KILN_GATE_REMOVAL_KEEP}) {
        for (bool drift : {false, true}) {
            EffectFixture f;
            const auto m = f.mod("m");
            const auto h = f.pin(m, 100);
            f.turn();
            if (drift) f.owned.set_health(1, 77);
            f.g->release(m, h, how);
            f.turn();
            const auto e = f.last(KILN_GATE_EFFECT_END_HOLD);
            check(e && e->claim == h && e->owner == m && e->removal == how && e->holds.empty() &&
                  !(e->flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) && !f.owned.timer,
                  "test_owned_effect_release_and_revert: timer-only release on equality, KEEP and drift");
            check(f.owned.get(1).health == (drift ? 77 : 100), "test_owned_effect_release_and_revert: cleanup preserves scalar");
        }
    }
    for (int mode = 0; mode < 4; ++mode) {
        EffectFixture f;
        const auto m = f.mod("m");
        f.put_effect(m, mode == 0 ? 100 : 200, mode == 1 ? KILN_GATE_REMOVAL_KEEP : KILN_GATE_REMOVAL_REVERT);
        f.turn();
        if (mode == 2) f.owned.set_health(1, 77);
        if (mode == 3) f.owned.ents.erase(1);
        f.expire(m);
        const auto e = f.last(KILN_GATE_EFFECT_END_ONCE);
        check(e && e->mod == "m" && e->owner == m && (mode != 3 || (e->flags & KILN_GATE_EFFECT_F_NO_MEMORY)),
              "test_owned_effect_release_and_revert: once cleanup on equality, KEEP, drift and absent key");
    }
    EffectFixture f;
    const auto m = f.mod("m");
    const auto h = f.pin(m, 200);
    f.turn();
    f.g->release(m, h, KILN_GATE_REMOVAL_REVERT);
    f.turn();
    check(f.owned.get(1).health == 100 && f.last(KILN_GATE_EFFECT_END_HOLD),
          "test_owned_effect_release_and_revert: scalar revert and effect cleanup are one callback");
}

void test_owned_effect_claims_and_reload() {
    EffectFixture f;
    f.g->set_mod_order(ks(R"([{"mod":"b","gate":1},{"mod":"a","gate":1}])"));
    const auto a = f.mod("a"), b = f.mod("b");
    const auto ha = f.pin(a, 100), hb = f.pin(b, 100);
    f.turn();
    const auto e = f.last(KILN_GATE_EFFECT_APPLY);
    check(e && e->holds.size() == 2 && e->holds[0].handle == hb && e->holds[1].handle == ha &&
          e->holds[0].source == "pin source" && e->holds[1].generation == 1,
          "test_owned_effect_claims_and_reload: equal owners appear in active hold order");
    f.g->release(a, ha, KILN_GATE_REMOVAL_REVERT);
    f.turn();
    const auto end = f.last(KILN_GATE_EFFECT_END_HOLD);
    check(end && end->holds.size() == 1 && end->holds[0].handle == hb && f.owned.timer,
          "test_owned_effect_claims_and_reload: one owner leaving cannot disarm another");
    f.g->mod_reload(ks("b"), KILN_GATE_RELOAD_BEGIN);
    const auto n = f.owned.effects.size();
    std::thread revoke([&] { f.core.revoke(b); });
    revoke.join();
    check(f.owned.effects.size() == n, "test_owned_effect_claims_and_reload: any-thread revoke does no callback");
    for (int i = 0; i < 4; ++i) f.turn();
    check(!f.last(KILN_GATE_EFFECT_REPLACE_HOLD) && f.owned.timer,
          "test_owned_effect_claims_and_reload: grace retains orphan claim");
    const auto b2 = f.mod("b");
    const auto hb2 = f.pin(b2, 100);
    f.turn();
    const auto replacement = f.last(KILN_GATE_EFFECT_REPLACE_HOLD);
    check(replacement && replacement->claim == hb && replacement->owner == b && replacement->holds.size() == 1 &&
          replacement->holds[0].handle == hb2 && replacement->holds[0].owner == b2 && f.owned.timer,
          "test_owned_effect_claims_and_reload: replacement transfers old claim to new snapshot");
    f.g->mod_reload(ks("b"), KILN_GATE_RELOAD_END);
    f.turn(); f.turn();
    check(f.owned.timer, "test_owned_effect_claims_and_reload: taken-again claim survives reload end");
    EffectFixture keep;
    const auto ka = keep.mod("ka"), kb = keep.mod("kb");
    const auto kha = keep.pin(ka, 200), khb = keep.pin(kb, 300);
    keep.turn();
    keep.g->release(kb, khb, KILN_GATE_REMOVAL_KEEP);
    keep.turn();
    keep.g->release(ka, kha, KILN_GATE_REMOVAL_REVERT);
    keep.turn();
    check(keep.owned.get(1).health == 300 && !keep.owned.timer,
          "test_owned_effect_claims_and_reload: KEEP beneath a remaining owner survives its later revert");
    EffectFixture queued_keep;
    const auto qa = queued_keep.mod("qa"), qb = queued_keep.mod("qb");
    const auto qha = queued_keep.pin(qa, 200), qhb = queued_keep.pin(qb, 300);
    queued_keep.turn();
    const auto first_pending = queued_keep.owned.effects.size();
    queued_keep.owned.pending = true;
    queued_keep.g->release(qb, qhb, KILN_GATE_REMOVAL_KEEP);
    queued_keep.turn();
    for (size_t i = first_pending; i < queued_keep.owned.effects.size(); ++i) {
        auto done = queued_keep.owned.receipt(i);
        queued_keep.g->complete(queued_keep.owned.effects[i].ticket, &done);
    }
    queued_keep.owned.pending = false;
    queued_keep.g->release(qa, qha, KILN_GATE_REMOVAL_REVERT);
    queued_keep.turn();
    check(queued_keep.owned.get(1).health == 300 && !queued_keep.owned.timer,
          "test_owned_effect_claims_and_reload: queued KEEP preserves logical base across later application revision");
}

void test_owned_effect_completion_receipts() {
    EffectFixture f;
    const auto a = f.mod("a"), b = f.mod("b");
    f.owned.pending = true;
    uint64_t ta = 0, tb = 0;
    f.pin(a, 200, &ta);
    const auto hb = f.pin(b, 200, &tb);
    f.turn();
    const bool queued = !f.owned.effects.empty();
    check(queued && f.owned.effects.back().ticket != 0 && res(*f.g, ta).outcome == KILN_GATE_PENDING &&
          res(*f.g, tb).outcome == KILN_GATE_PENDING, "test_owned_effect_completion_receipts: hold-only leader and followers pending");
    if (queued) {
        const auto index = f.owned.effects.size() - 1;
        f.owned.set_health(1, 123);  // changed between prepare and tracked application
        auto done = f.owned.receipt(index);
        f.g->complete(f.owned.effects[index].ticket, &done);
        const auto ra = res(*f.g, ta), rb = res(*f.g, tb);
        check(ra.outcome == KILN_GATE_APPLIED && rb.outcome == KILN_GATE_APPLIED && ra.before.i == 123 && rb.before.i == 123,
              "test_owned_effect_completion_receipts: actual before receipt reaches leader and followers");
    } else check(false, "test_owned_effect_completion_receipts: actual before receipt reaches leader and followers");
    f.owned.pending = false;
    f.expire(a);
    f.g->release(b, hb, KILN_GATE_REMOVAL_REVERT);
    f.turn();
    check(queued && f.owned.get(1).health == 123, "test_owned_effect_completion_receipts: hold base reconciled to actual before");
    // ONCE rows use actual receipts; an older completion cannot replace the new row/cell.
    EffectFixture once;
    const auto m = once.mod("m");
    once.owned.pending = true;
    const auto old = once.put_effect(m, 200);
    once.turn();
    const auto newer = once.put_effect(m, 300);
    once.turn();
    const bool two = once.owned.effects.size() == 2;
    check(two, "test_owned_effect_completion_receipts: separate application revisions queued");
    if (two) {
        auto done = once.owned.receipt(1, KILN_GATE_APPLIED, 150, 300);
        once.g->complete(newer, &done);
        done = once.owned.receipt(0, KILN_GATE_APPLIED, 123, 200);
        once.g->complete(old, &done);
        const auto j = journal(*once.g, "owned[e:1.1].ai.target");
        check(has(j, R"("last":300)") && has(j, R"("after":300)"),
              "test_owned_effect_completion_receipts: stale receipt does not overwrite newer state");
        once.owned.set_health(1, 300);
        once.owned.pending = false;
        once.expire(m);
        const auto cleanup = once.last(KILN_GATE_EFFECT_END_ONCE);
        check(cleanup && cleanup->value.i == 100, "test_owned_effect_completion_receipts: later same-owner receipt preserves original base");
    } else {
        check(false, "test_owned_effect_completion_receipts: stale receipt does not overwrite newer state");
        check(false, "test_owned_effect_completion_receipts: later same-owner receipt preserves original base");
    }
    EffectFixture cleanup;
    const auto c = cleanup.mod("c");
    const auto h = cleanup.pin(c, 200);
    cleanup.turn();
    cleanup.owned.pending = true;
    cleanup.g->release(c, h, KILN_GATE_REMOVAL_KEEP);
    cleanup.turn();
    const auto ending = cleanup.last(KILN_GATE_EFFECT_END_HOLD);
    check(ending && ending->ticket && has(report(*cleanup.g), R"("outcome":"pending")"),
          "test_owned_effect_completion_receipts: queued KEEP cleanup has private ticket and pending report");
    if (ending) {
        auto done = cleanup.owned.receipt(cleanup.owned.effects.size() - 1, KILN_GATE_REFUSED);
        cleanup.g->complete(ending->ticket, &done);
        check(has(report(*cleanup.g), R"("outcome":"drifted")"), "test_owned_effect_completion_receipts: failed cleanup never reports reverted");
    } else check(false, "test_owned_effect_completion_receipts: failed cleanup never reports reverted");
    EffectFixture keep;
    const auto k = keep.mod("k");
    keep.put_effect(k, 200, KILN_GATE_REMOVAL_KEEP);
    keep.turn();
    keep.owned.pending = true;
    keep.expire(k);
    const auto ke = keep.last(KILN_GATE_EFFECT_END_ONCE);
    if (ke) {
        auto done = keep.owned.receipt(keep.owned.effects.size() - 1);
        keep.g->complete(ke->ticket, &done);
    }
    check(ke && has(report(*keep.g), R"("outcome":"kept")"),
          "test_owned_effect_completion_receipts: successful KEEP receipt retains terminal meaning");
    EffectFixture actual;
    const auto o = actual.mod("o");
    actual.owned.pending = true;
    const auto t = actual.put_effect(o, 200);
    actual.turn();
    if (!actual.owned.effects.empty()) {
        auto done = actual.owned.receipt(0, KILN_GATE_APPLIED, 123, 200);
        actual.g->complete(t, &done);
    }
    const auto actual_journal = journal(*actual.g, "owned[e:1.1].ai.target");
    check(has(actual_journal, R"("before":123,"after":200)") && !has(actual_journal, R"("before":100,"after":200)"),
          "test_owned_effect_completion_receipts: first causal once row and event take actual before and after");
    EffectFixture early;
    early.owned.pending = true;
    early.owned.complete_inline = early.g.get();
    const auto eo = early.mod("early");
    uint64_t eh = 0;
    early.pin(eo, 200, &eh);
    const auto et = early.put_effect(eo, 150);
    early.turn();
    check(res(*early.g, et).outcome == KILN_GATE_APPLIED && res(*early.g, eh).outcome == KILN_GATE_APPLIED,
          "test_owned_effect_completion_receipts: inline completion settles once leader and hold follower");
    EffectFixture failed;
    failed.owned.pending = true;
    const auto ft = failed.put_effect(failed.mod("failed"), 200);
    failed.turn();
    auto failed_done = failed.owned.receipt(0, KILN_GATE_REFUSED);
    failed.g->complete(ft, &failed_done);
    const auto fj = journal(*failed.g, "owned[e:1.1].ai.target");
    check(has(fj, R"("last":null)") && !has(fj, R"("kind":"once")"),
          "test_owned_effect_completion_receipts: failed apply removes only its speculative causal row");
    EffectFixture revoked;
    const auto revoked_owner = revoked.mod("revoked");
    revoked.put_effect(revoked_owner, 200);
    revoked.turn();
    revoked.owned.pending = true;
    const auto failed_ticket = revoked.put_effect(revoked_owner, 300);
    revoked.turn();
    revoked.core.revoke(revoked_owner);
    revoked.turn();
    auto revoked_done = revoked.owned.receipt(revoked.owned.effects.size() - 1, KILN_GATE_REFUSED);
    revoked.g->complete(failed_ticket, &revoked_done);
    revoked.owned.pending = false;
    revoked.turn(); revoked.turn();
    check(revoked.owned.get(1).health == 100 && revoked.last(KILN_GATE_EFFECT_END_ONCE),
          "test_owned_effect_completion_receipts: failed apply preserves later owner-revoke lifecycle on the prior row");
    for (auto how : {KILN_GATE_REMOVAL_KEEP, KILN_GATE_REMOVAL_REVERT}) {
        EffectFixture release;
        const auto ro = release.mod("release");
        const auto rh = release.pin(ro, 200);
        release.turn();
        release.owned.pending = true;
        release.g->release(ro, rh, how);
        release.turn();
        const auto re = release.last(KILN_GATE_EFFECT_END_HOLD);
        check(re && re->ticket && release.owned.get(1).health == 200 &&
              has(report(*release.g), R"("outcome":"pending")"),
              "test_owned_effect_completion_receipts: release waits for receipt, never reports early success");
        if (re) {
            auto done = release.owned.receipt(release.owned.effects.size() - 1);
            release.g->complete(re->ticket, &done);
        }
        const std::string terminal = how == KILN_GATE_REMOVAL_KEEP ? "released: kept" : "released: reverted";
        check(re && has(report(*release.g), "\"outcome\":\"" + terminal + "\"") &&
              release.owned.get(1).health == (how == KILN_GATE_REMOVAL_KEEP ? 200 : 100),
              "test_owned_effect_completion_receipts: successful release retains its requested terminal meaning");
    }
    EffectFixture kept;
    kept.owned.pending = true;
    const auto ko = kept.mod("kept");
    uint64_t kt = 0;
    kept.pin(ko, 200, &kt);
    kept.turn();
    auto kept_done = kept.owned.receipt(0, KILN_GATE_CLAMPED, 100, 180);
    kept.owned.set_health(1, 180);
    kept.g->complete(kt, &kept_done);
    kept.g->run_holds(kept.owned.kind_id, ++kept.step);
    const auto kept_check = kept.last(KILN_GATE_EFFECT_APPLY);
    check(kept_check && !(kept_check->flags & KILN_GATE_EFFECT_F_WRITE_SCALAR),
          "test_owned_effect_completion_receipts: actual kept receipt preserves scalar retry optimization while dispatching");
    EffectFixture kept_once;
    kept_once.owned.pending = true;
    const auto kot = kept_once.put_effect(kept_once.mod("kept_once"), 200);
    kept_once.turn();
    auto once_done = kept_once.owned.receipt(0, KILN_GATE_CLAMPED, 100, 180);
    kept_once.owned.set_health(1, 180);
    kept_once.g->complete(kot, &once_done);
    kept_once.owned.pending = false;
    const auto hold_owner = kept_once.mod("hold");
    const auto kh = kept_once.pin(hold_owner, 300);
    kept_once.turn();
    kept_once.g->release(hold_owner, kh, KILN_GATE_REMOVAL_REVERT);
    kept_once.turn();
    check(kept_once.owned.get(1).health == 180,
          "test_owned_effect_completion_receipts: kept once receipt becomes the value beneath later holds");
}

void test_review_owned_effect_transaction_pending() {
    Fixture f;
    OwnedEffects owned;
    owned.build_owned();
    owned.descs[0].flags |= KILN_GATE_FIELD_TRANSACTIONAL;
    f.g->register_kind(f.svc, &owned.kind, &owned.kind_id, &owned.first);
    owned.spawn(1);
    owned.pending = true;
    const auto owner = f.mod("transaction");
    uint64_t txn = 0, ticket = 0, committed = 0;
    f.g->txn_begin(owner, &txn);
    auto w = wr(owned.first, Creatures::key(1), vi(200));
    w.txn = txn;
    f.g->write(owner, &w, &ticket);
    f.g->txn_commit(owner, txn, &committed);
    f.turn();
    check(res(*f.g, ticket).outcome == KILN_GATE_REFUSED && res(*f.g, committed).outcome == KILN_GATE_REFUSED,
          "review-ai3a: an owned transactional binder must complete synchronously");
    KilnGateResult done{};
    done.size = sizeof done;
    done.outcome = KILN_GATE_APPLIED;
    done.before = vi(100), done.after = vi(200);
    check(f.g->complete(ticket, &done) == KILN_ERR_NOT_FOUND,
          "review-ai3a: a rolled-back owned transaction rejects late completion");
    owned.pending = false;
    owned.complete_inline = nullptr;
    w.txn = 0;
    w.value = vi(300);
    f.g->write(owner, &w, &ticket);
    f.turn();
    check(owned.get(1).health == 300 && res(*f.g, ticket).outcome == KILN_GATE_APPLIED,
          "review-ai3a: a rejected owned transaction leaves no binding state for the next write");
}

void test_review_owned_effect_failed_revisions() {
    for (bool same_owner : {true, false}) {
        for (bool reverse : {false, true}) {
            EffectFixture f;
            const auto owner = f.mod("failed"), other = same_owner ? owner : f.mod("other");
            f.owned.pending = true;
            const auto first = f.put_effect(owner, 200);
            f.turn();
            const auto second = f.put_effect(other, 300);
            f.turn();
            for (size_t i : reverse ? std::vector<size_t>{1, 0} : std::vector<size_t>{0, 1}) {
                auto done = f.owned.receipt(i, KILN_GATE_REFUSED);
                f.g->complete(i ? second : first, &done);
            }
            const auto j = journal(*f.g, "owned[e:1.1].ai.target");
            check(has(j, R"("last":null)") && !has(j, R"("kind":"once")"),
                  "review-ai3a: failed overlapping applications leave no speculative prior row");
        }
        for (bool first_succeeds : {false, true}) {
            EffectFixture f;
            const auto owner = f.mod("first"), other = same_owner ? owner : f.mod("other");
            f.owned.pending = true;
            const auto first = f.put_effect(owner, 200);
            f.turn();
            const auto second = f.put_effect(other, 300);
            f.turn();
            f.owned.set_health(1, 123);
            auto done = f.owned.receipt(0, first_succeeds ? KILN_GATE_APPLIED : KILN_GATE_REFUSED);
            f.g->complete(first, &done);
            done = f.owned.receipt(1, first_succeeds ? KILN_GATE_REFUSED : KILN_GATE_APPLIED);
            f.g->complete(second, &done);
            const auto j = journal(*f.g, "owned[e:1.1].ai.target");
            check(has(j, first_succeeds ? R"("last":200)" : R"("last":300)") && has(j, R"("before":123)"),
                  "review-ai3a: overlapping success and failure retain the actual committed receipt");
            f.owned.pending = false;
            f.expire(first_succeeds ? owner : other);
            check(f.owned.get(1).health == 123,
                  "review-ai3a: removal after an overlapping failure restores the actual base");
        }
    }
}

// ai.target 3d: the frame's queued pairs. A pair runs in a step's tracked writes, after the game's programs; that step's
// AFTER_PROGRAMS check queues the next reassertion before the pair's receipt reaches the Gate (at the next Pre). A check
// therefore reads the hold's own reassertion: only the receipts carry the game's value beneath the hold.
struct QueuedPairs {
    EffectFixture& f;
    size_t next = 0;  // the oldest queued application that has not run
    explicit QueuedPairs(EffectFixture& fixture) : f(fixture) { f.owned.pending = true; }
    // The pair's physical application: a hold application reasserts the winning claim, other work writes the scalar it
    // asked (if any). A failed pair changes nothing; `claimed` >= 0 makes its receipt carry that value anyway.
    KilnGateResult run(uint32_t outcome = KILN_GATE_APPLIED, int64_t claimed = -1) {
        const auto e = f.owned.effects.at(next);
        const int64_t before = f.owned.get(1).health;
        int64_t after = before;
        if (outcome == KILN_GATE_APPLIED) {
            if (e.event == KILN_GATE_EFFECT_APPLY && !e.holds.empty()) after = e.holds.back().lo.i;
            else if (e.flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) after = e.value.i;
            f.owned.set_health(1, after);
        }
        return f.owned.receipt(next++, outcome, claimed < 0 ? before : claimed, claimed < 0 ? after : claimed);
    }
    void deliver(size_t i, const KilnGateResult& r) { f.g->complete(f.owned.effects.at(i).ticket, &r); }
    // One world step: the Gate's turn (Pre), the game's programs (game >= 0: they set the field), the oldest queued pair,
    // the AFTER_PROGRAMS check (queues the next reassertion), and that pair's receipt at the next Pre.
    void step(int64_t game = -1, uint32_t outcome = KILN_GATE_APPLIED, int64_t claimed = -1) {
        f.turn();
        if (game >= 0) f.owned.set_health(1, game);
        const size_t i = next;
        const auto r = run(outcome, claimed);
        f.g->run_holds(f.owned.kind_id, f.step);
        deliver(i, r);
    }
    // A release before the next turn: its END_HOLD is queued behind the last reassertion, which the backend drops as
    // superseded (values in its receipt are no evidence), then the END_HOLD's pair runs. The END_HOLD as dispatched.
    std::optional<OwnedEffects::Effect> release(KilnOwner owner, KilnHandle h) {
        f.g->release(owner, h, KILN_GATE_REMOVAL_REVERT);
        f.turn();
        const size_t superseded = next;
        const auto dropped = run(KILN_GATE_DROPPED, 999);
        deliver(superseded, dropped);
        if (f.owned.effects.size() != next + 1 || f.owned.effects.back().event != KILN_GATE_EFFECT_END_HOLD) return std::nullopt;
        const auto end = f.owned.effects.back();
        const auto r = run();
        deliver(next - 1, r);
        return end;
    }
    // What the hold's removal would put back now (the value beneath the holds), as the records report it.
    int64_t beneath() {
        int64_t base = -1;
        f.g->for_each_record(KILN_WORLD_SERVER, false, [&](const kiln::gate::Record& r) {
            if (r.hold) base = r.base.i;
        });
        return base;
    }
};

void test_owned_effect_hold_base_follows_game() {
    const std::string name = "test_owned_effect_hold_base_follows_game: ";
    {
        // The game sets 300 under the hold before every tracked write; every check reads the reasserted 200.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("under");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 3; ++i) q.step();
        for (int i = 0; i < 4; ++i) q.step(300);
        check(f.owned.get(1).health == 200 && has(journal(*f.g, "owned[e:1.1].ai.target"), R"("last":200)"),
              name + "queued reassertions hold 200 over the game's 300");
        check(q.beneath() == 300, name + "older receipts reconcile the value beneath the hold while newer work is queued");
        const auto end = q.release(m, h);
        check(end && end->value.i == 300 && (end->flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) && f.owned.get(1).health == 300 &&
                  has(report(*f.g), R"("outcome":"released: reverted")"),
              name + "REVERT restores the game's value beneath queued reassertions (hold 200, game 300 -> 300)");
    }
    {
        // The game's most recent value stays the value beneath after the game stops writing.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("once");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 3; ++i) q.step();
        q.step(300);
        for (int i = 0; i < 3; ++i) q.step();
        const auto end = q.release(m, h);
        check(end && end->value.i == 300 && f.owned.get(1).health == 300,
              name + "unchanged receipts after one game change keep the game's value beneath");
    }
    {
        // 200->200 receipts are the hold's own reassertions: the value captured at hold start stays.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("unchanged");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 6; ++i) q.step();
        check(q.beneath() == 100, name + "unchanged receipts keep the base captured at hold start");
        const auto end = q.release(m, h);
        check(end && end->value.i == 100 && f.owned.get(1).health == 100,
              name + "REVERT after unchanged receipts restores the value from before the hold");
    }
    {
        // A dropped pair (and the superseded one at release) changes nothing, whatever its receipt claims.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("dropped");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 2; ++i) q.step();
        q.step(-1, KILN_GATE_DROPPED, 999);
        check(q.beneath() == 100 && has(journal(*f.g, "owned[e:1.1].ai.target"), R"("last":200)"),
              name + "a dropped pair is no evidence of a game change");
        for (int i = 0; i < 2; ++i) q.step(300);
        q.step(-1, KILN_GATE_DROPPED, 999);
        q.step();
        const auto end = q.release(m, h);
        check(end && end->value.i == 300 && f.owned.get(1).health == 300,
              name + "dropped and cancelled pairs change neither the base nor the restore");
    }
    {
        // An older pair that failed (the game's 300 stayed): no rollback over the newer check that saw the 300.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("failed");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 2; ++i) q.step();
        q.step(300, KILN_GATE_REFUSED);
        check(has(journal(*f.g, "owned[e:1.1].ai.target"), R"("last":200)") && q.beneath() == 300,
              name + "a failed older application does not restore its speculative state over a newer check");
        for (int i = 0; i < 2; ++i) q.step();
        const auto end = q.release(m, h);
        check(end && end->value.i == 300 && f.owned.get(1).health == 300,
              name + "after a failed older application the actual game value is restored");
    }
    {
        // Receipts reconcile in revision order: one older than a receipt already reconciled is superseded.
        EffectFixture f;
        QueuedPairs q(f);
        const auto m = f.mod("order");
        const auto h = f.pin(m, 200);
        for (int i = 0; i < 2; ++i) q.step();
        f.turn();
        f.g->run_holds(f.owned.kind_id, f.step);  // a second reassertion queued behind the first
        const size_t older = q.next, newer = older + 1;
        check(f.owned.effects.size() == newer + 1, name + "two reassertions are outstanding");
        // the newer one's receipt arrives first (a synchronous application while the older one still waited)
        f.owned.set_health(1, 300);
        const auto later = f.owned.receipt(newer, KILN_GATE_APPLIED, 300, 200);
        f.owned.set_health(1, 200);
        q.deliver(newer, later);
        f.owned.set_health(1, 400);
        const auto earlier = f.owned.receipt(older, KILN_GATE_APPLIED, 400, 200);
        f.owned.set_health(1, 200);
        q.deliver(older, earlier);
        check(q.beneath() == 300, name + "an older receipt delivered after a newer one cannot replace its base");
        q.next = newer + 1;
        f.g->run_holds(f.owned.kind_id, f.step);  // the steady state again: one reassertion queued
        q.step();
        const auto end = q.release(m, h);
        check(end && end->value.i == 300 && f.owned.get(1).health == 300,
              name + "the restore follows the newest revision's receipt");
    }
}

void test_owned_effect_world_end() {
    EffectFixture f;
    const auto m = f.mod("m");
    f.pin(m, 100);
    f.turn();
    f.owned.spawn(1, 2);
    const auto reads = f.owned.reads, memory = f.owned.memory_effects;
    f.g->run_holds(f.owned.kind_id, ++f.step);
    const auto gone = f.last(KILN_GATE_EFFECT_KEY_GONE);
    check(gone && (gone->flags & KILN_GATE_EFFECT_F_NO_MEMORY) && gone->holds.size() == 1 &&
          f.owned.reads == reads && f.owned.memory_effects == memory,
          "test_owned_effect_world_end: key gone invalidates claims without game-memory access");
    f.owned.spawn(1);
    f.owned.pending = true;
    const auto t = f.put_effect(m, 200);
    f.turn();
    const auto n = f.owned.effects.size();
    f.g->world_stopping(KILN_WORLD_CLIENT);
    check(f.owned.effects.size() == n, "test_owned_effect_world_end: another world is unaffected");
    const auto reads2 = f.owned.reads, memory2 = f.owned.memory_effects;
    f.g->world_stopping(KILN_WORLD_SERVER);
    const auto ended = f.last(KILN_GATE_EFFECT_WORLD_END);
    check(ended && (ended->flags & KILN_GATE_EFFECT_F_NO_MEMORY) && ended->session == 42 &&
          f.owned.reads == reads2 && f.owned.memory_effects == memory2,
          "test_owned_effect_world_end: one world-end callback per opted-in cell, no memory");
    f.g->world_started(KILN_WORLD_SERVER, 43);
    f.owned.pending = false;
    f.put_effect(m, 300);
    f.turn();
    KilnGateResult done{};
    done.size = sizeof done; done.outcome = KILN_GATE_APPLIED; done.before = vi(100); done.after = vi(200);
    const auto rc = f.g->complete(t, &done);
    check(rc == KILN_ERR_NOT_FOUND && has(journal(*f.g, "owned[e:1.1].ai.target"), R"("last":300)"),
          "test_owned_effect_world_end: old pending receipt invalidated before entity reuse");
    EffectFixture pending;
    pending.owned.pending = true;
    uint64_t pa = 0, pb = 0;
    pending.pin(pending.mod("a"), 200, &pa);
    pending.pin(pending.mod("b"), 200, &pb);
    pending.turn();
    const auto leader = pending.owned.effects.back().ticket;
    pending.owned.spawn(1, 2);
    pending.g->run_holds(pending.owned.kind_id, ++pending.step);
    check(res(*pending.g, pa).outcome == KILN_GATE_DROPPED && res(*pending.g, pb).outcome == KILN_GATE_DROPPED &&
          pending.g->complete(leader, &done) == KILN_ERR_NOT_FOUND,
          "test_owned_effect_world_end: key-gone invalidates pending leader and followers");
    EffectFixture ending;
    const auto owner = ending.mod("ending");
    ending.pin(owner, 200);
    ending.turn();
    ending.g->session_ending(KILN_WORLD_SERVER);
    ending.expire(owner);
    check(!ending.last(KILN_GATE_EFFECT_END_HOLD) && ending.owned.timer,
          "test_owned_effect_world_end: session ending preserves claims for final save");
    EffectFixture host;
    host.core.side = KILN_SIDE_CLIENT;
    host.core.worlds[KILN_WORLD_CLIENT] = true;
    OwnedEffects client;
    client.world_kind = KILN_WORLD_CLIENT, client.side = KILN_SIDE_CLIENT;
    client.build_owned();
    client.registry = "ownedClient";
    client.kind.registry = ks(client.registry);
    host.g->register_kind(host.svc, &client.kind, &client.kind_id, &client.first);
    client.spawn(1);
    const auto ho = host.mod("host");
    host.pin(ho, 200);
    auto ch = hd(client.first, Creatures::key(1), KILN_GATE_PIN, vi(200));
    KilnHandle client_handle = 0;
    host.g->hold(ho, &ch, &client_handle, nullptr);
    host.turn(); host.turn(KILN_WORLD_CLIENT);
    const auto client_count = client.effects.size();
    host.g->world_stopping(KILN_WORLD_SERVER);
    host.g->run_holds(client.kind_id, ++host.step);
    check(client.timer && client.effects.size() == client_count + 1 &&
          client.effects.back().event == KILN_GATE_EFFECT_APPLY,
          "test_owned_effect_world_end: stopping server leaves hosting client claims and scheduler intact");
}

void test_order_generations() {
    Fixture f;
    f.g->set_mod_order(ks(R"([{"mod":"c","gate":1},{"mod":"b","gate":1},{"mod":"a0","gate":0},{"mod":"z0","gate":0}])"));
    const KilnOwner a0 = f.mod("a0"), z0 = f.mod("z0"), b = f.mod("b"), c = f.mod("c");
    const KilnOwner plug = f.core.make("plugin:aplug");  // not in the order: after every named one, by mod id
    f.g->declare_generation(plug, 1);
    // submission order: plugin, b, c, z0, a0 (all absolute on one field, one turn)
    const uint64_t tp = f.put(plug, 0, 1, vi(10));
    const uint64_t tb = f.put(b, 0, 1, vi(20));
    const uint64_t tc = f.put(c, 0, 1, vi(30));
    const uint64_t tz = f.put(z0, 0, 1, vi(40));
    const uint64_t ta = f.put(a0, 0, 1, vi(50));
    f.turn();
    // order: gen 0 in submission order (z0 40, a0 50), then gen 1 in load order (c 30, b 20), then unnamed (plugin 10)
    check(f.cr.get(1).health == 10, "queue order: gen 0 by submission, then gen 1 by load order, then unnamed mods: plugin wins (10)");
    check(f.cr.count(KILN_GATE_BIND_ONCE) == 1, "one binder write for the turn's result (compare-before-write)");
    const KilnGateResult r = res(*f.g, tb);
    check(r.outcome == KILN_GATE_APPLIED && (r.flags & KILN_GATE_RESULT_SAME_TURN) && r.before.i == 100 && r.after.i == 10,
          "same-turn writes are APPLIED, flagged SAME_TURN, before 100 after 10");
    for (uint64_t t : {tp, tc, tz, ta}) check(res(*f.g, t).outcome == KILN_GATE_APPLIED, "same-turn: never a refusal");
    const std::string rep = report(*f.g);
    check(has(rep, R"("winner":"aplug","loser":"z0")") && has(rep, R"("winner":"aplug","loser":"b")"), "report: sameTurn names winner and loser");
    // relative ops on the value beneath: gen-0 add then gen-1 mul: (10 + 5) * 2 = 30
    const uint64_t t1 = f.put(b, 0, 1, vi(2), KILN_GATE_OP_MUL);
    f.put(a0, 0, 1, vi(5), KILN_GATE_OP_ADD);
    f.turn();
    check(f.cr.get(1).health == 30, "relative ops stack on the value beneath in the normative order ((10+5)*2 = 30)");
    check(res(*f.g, t1).after.i == 30, "a relative write's result is the turn's value");
    // float relative ops and whole-number rounding of a relative result
    f.put(b, 0, 2, vi(3), KILN_GATE_OP_MUL);
    f.put(b, 0, 2, vf(0.5), KILN_GATE_OP_MUL);
    f.turn();
    check(f.cr.get(2).health == 150, "whole-number fields round a relative result (100*3*0.5 = 150)");
    // Kiln's own service owner is generation 1, after named mods (unnamed, by id)
    KilnGateOwnerInfo oi{};
    oi.size = sizeof oi;
    f.g->owner_info(f.svc, &oi);
    check(oi.generation == 1 && oi.kind == KILN_GATE_OWNER_SERVICE && std::string(oi.label) == "kiln.combat",
          "a Kiln service owner: generation 1, labelled kiln.combat");
    oi.size = sizeof oi;
    f.g->owner_info(a0, &oi);
    check(oi.generation == 0 && std::string(oi.mod) == "a0", "a mod's generation from the order rows (a0: 0)");
}

void test_refusals() {
    Fixture f;
    const KilnOwner m = f.mod("m");
    check(res(*f.g, f.put(m, 4, 1, vi(1))).outcome == KILN_GATE_REFUSED && has(res(*f.g, f.put(m, 4, 1, vi(1))).reason, "gate:read_only"),
          "a read-only field: REFUSED gate:read_only, at the call");
    const KilnGateResult un = res(*f.g, f.put(m, 7, 1, vi(1)));
    check(un.outcome == KILN_GATE_REFUSED && has(un.reason, "gate:unproven") && has(un.reason, "not proven"),
          "an unproven field: REFUSED gate:unproven with the binder's reason");
    check(has(res(*f.g, f.put(m, 0, 1, vi(20000))).reason, "gate:range"), "outside the schema range: gate:range");
    check(has(res(*f.g, f.put(m, 0, 1, vf(1.5))).reason, "gate:not_exact"), "a fraction for a whole-number field: gate:not_exact");
    check(has(res(*f.g, f.put(m, 6, 1, vi(1))).reason, "is an action"), "an action field written as ONCE: refused");
    KilnGateWrite w = wr(0, KilnGateKey{}, vi(1));
    w.ref = ks("creatureState[e:1.1].nope");
    uint64_t t = 0;
    check(f.g->write(m, &w, &t) == KILN_OK && has(res(*f.g, t).reason, "gate:unmapped"), "an unknown field by text: gate:unmapped");
    check(f.g->write(0, &w, &t) == KILN_ERR_INVALID_ARGUMENT, "owner 0 (the core) is refused for writes");
    KilnGateWrite bad = wr(f.cr.field(0), Creatures::key(1), vi(1));
    bad.size = 8;
    check(f.g->write(m, &bad, &t) == KILN_ERR_INVALID_ARGUMENT, "a record below v1's size: INVALID_ARGUMENT");
    // stale key: the entity's generation moved on before the turn
    const uint64_t ts = f.put(m, 0, 3, vi(7));
    f.cr.spawn(3, 2);
    f.turn();
    check(res(*f.g, ts).outcome == KILN_GATE_DROPPED && has(res(*f.g, ts).reason, "gate:stale_key"), "a stale key: DROPPED gate:stale_key");
    // a binder refusal (the saves judge)
    f.cr.refuse_key = 4;
    const uint64_t tr = f.put(m, 0, 4, vi(9));
    f.turn();
    check(res(*f.g, tr).outcome == KILN_GATE_REFUSED && has(res(*f.g, tr).reason, "gate:save_check:test"), "a binder refusal reaches the ticket");
    f.cr.refuse_key = 0;
    // each distinct (owner, token, space) logged once
    f.put(m, 4, 1, vi(1));
    size_t n = 0;
    for (auto& l : f.core.log) n += has(l, "gate: m: gate:read_only");
    check(n == 1, "a refusal kind is logged once per world");
    // results: kept until read twice
    const uint64_t tk = f.put(m, 0, 5, vi(11));
    f.turn();
    KilnGateResult r{};
    r.size = sizeof r;
    check(f.g->result(tk, &r) == KILN_OK && f.g->result(tk, &r) == KILN_OK && f.g->result(tk, &r) == KILN_ERR_NOT_FOUND,
          "a result is kept until read twice");
    // the result store is bounded: the oldest finished results go first, open ones stay
    {
        kiln::gate::Config c;
        c.results_max = 4;
        Fixture b(c);
        const KilnOwner bm = b.mod("m");
        std::vector<uint64_t> ts;
        for (int i = 0; i < 10; ++i) ts.push_back(b.put(bm, 0, 1 + (i % 8), vi(i)));
        b.turn();
        const uint64_t open = b.put(bm, 0, 1, vi(99));
        b.turn();  // pruned at the end of this turn: the new ticket is finished here too, the open one was not
        KilnGateResult r{};
        r.size = sizeof r;
        check(b.g->result(ts.front(), &r) == KILN_ERR_NOT_FOUND && b.g->stats(0).results <= 4 && b.g->result(open, &r) == KILN_OK,
              "results_max: the oldest finished results are dropped first (" + std::to_string(b.g->stats(0).results) + " kept)");
    }
    // a queued result is QUEUED
    const uint64_t tq = f.put(m, 0, 5, vi(12));
    check(res(*f.g, tq).outcome == KILN_GATE_QUEUED, "before the turn: QUEUED");
    // the field's world keeps unknown handles out
    KilnGateWrite bh = wr(99999, Creatures::key(1), vi(1));
    check(f.g->write(m, &bh, &t) == KILN_OK && has(res(*f.g, t).reason, "gate:unmapped"), "an unknown handle: gate:unmapped");
}

void test_binder_owner_revoked() {
    Fixture f;
    struct BlockingBinder : Creatures {
        std::promise<void> entered, revoking, revoked;
        bool revoke_waited = false;
        unsigned reads = 0, formats = 0;
    } old;
    old.registry = "ownedKind";
    old.build();
    old.kind.key_alive = nullptr;
    old.kind.format_key = [](void* u, const KilnGateKey*, char*, size_t, size_t*) -> KilnResult {
        ++static_cast<BlockingBinder*>(static_cast<Creatures*>(u))->formats;
        return KILN_ERR_NOT_FOUND;
    };
    old.kind.read = [](void* u, const KilnGateKey*, uint32_t, KilnContentValue* out) -> KilnResult {
        auto& b = *static_cast<BlockingBinder*>(static_cast<Creatures*>(u));
        if (++b.reads == 1) {
            b.entered.set_value();
            if (b.revoking.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready)
                b.revoke_waited = b.revoked.get_future().wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout;
        }
        *out = vi(17);
        return KILN_OK;
    };
    const auto service = f.core.make("service:kiln-owned");
    f.g->register_kind(service, &old.kind, &old.kind_id, &old.first);
    auto entered = old.entered.get_future();
    std::thread revoker([&] {
        if (entered.wait_for(std::chrono::seconds(2)) != std::future_status::ready) return;
        old.revoking.set_value();
        f.core.revoke(service);
        old.revoked.set_value();
    });
    auto key = Creatures::key(1);
    KilnContentValue value{};
    const auto reader = f.mod("reader");
    KilnHandle sub = 0;
    f.g->subscribe(reader, 1u << KILN_GATE_REFUSED, [](const KilnGateResult*, KilnStr, void*) {}, nullptr, &sub);
    auto w = wr(old.first, key, vi(120));
    uint64_t ticket = 0;
    f.g->write(reader, &w, &ticket);
    f.g->read(reader, old.first, &key, &value);
    revoker.join();
    check(old.revoke_waited, "binder owner revoke waits for a running read");
    check(f.g->read(reader, old.first, &key, &value) == KILN_ERR_NOT_FOUND && old.reads == 1,
          "a revoked binder never receives another read");
    Creatures replacement;
    replacement.registry = old.registry;
    check(replacement.add(*f.g, f.core.make("service:kiln-owned")) && replacement.first != old.first,
          "a replacement service registers the same kind with fresh field handles");
    f.turn();
    check(res(*f.g, ticket).outcome == KILN_GATE_REFUSED && old.formats == 0 && old.calls.empty() && replacement.calls.empty(),
          "a queued write and its notice cannot call the retired binder or use its replacement");
}

void test_resolve() {
    Fixture f;
    KilnGateField fl{};
    fl.size = sizeof fl;
    KilnGateKey k{};
    check(f.g->resolve(ks("creatureState[e:4711.3].health"), &fl, &k) == KILN_OK && fl.id == f.cr.field(0) &&
              k.kind == KILN_GATE_KEY_ENTITY && k.a == 4711 && k.b == 3,
          "resolve: creatureState[e:4711.3].health -> its handle and the entity key");
    check(fl.space == KILN_GATE_SPACE_INST && fl.holds == Creatures::ALL && (fl.flags & KILN_GATE_F_HOLD_STEP_LIMIT) &&
              fl.world_kind == KILN_WORLD_SERVER && fl.key_kind == KILN_GATE_KEY_ENTITY && fl.reason[0] == 0,
          "resolve: the field's space, holds, flags, world and key kind");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("creatureState.stamina"), &fl, &k) == KILN_OK && fl.id == f.cr.field(1) && k.kind == KILN_GATE_KEY_NONE,
          "resolve: a field without a key (registry.field)");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("creatureState[e:1.1].healthMax"), &fl, &k) == KILN_OK && has(fl.reason, "gate:read_only"),
          "resolve: a read-only field resolves with its reason");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("nope[x].y"), &fl, &k) == KILN_ERR_NOT_FOUND && has(fl.reason, "no registry nope"), "resolve: an unknown registry");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("creatureState[bad].health"), &fl, &k) == KILN_ERR_NOT_FOUND && has(fl.reason, "gate:no_key"), "resolve: a key the binder cannot read");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("creatureState[e:1.1]"), &fl, &k) == KILN_ERR_INVALID_ARGUMENT, "resolve: no field");
    Items it;
    it.add(*f.g, f.svc);
    fl.size = sizeof fl;
    KilnGateKey k1{}, k2{};
    f.g->resolve(ks("items[game:wood].maxStack"), &fl, &k1);
    fl.size = sizeof fl;
    f.g->resolve(ks("items[game:wood].maxStack"), &fl, &k2);
    check(k1.kind == KILN_GATE_KEY_ID && k1.a && k1.a == k2.a && (fl.flags & KILN_GATE_F_LAYERED) && fl.holds == 0,
          "resolve: a definitions id is interned to one number; the field is LAYERED with no holds");
    fl.size = sizeof fl;
    check(f.g->resolve(ks("raw[addr:0x1000:4]"), &fl, &k) == KILN_OK && fl.space == KILN_GATE_SPACE_RAW && k.a == 0x1000 && k.b == 4,
          "resolve: raw[addr:0x1000:4] -> the raw field, address and length");
    // a second kind with the same registry name is refused
    Creatures dup;
    check(!dup.add(*f.g, f.svc), "register_kind: one kind per registry name");
}

void test_ticketed_hold_limit_release() {
    struct RefusalCore : Core {
        std::promise<void> logging, released;
        bool release_completed = false;
    } core;
    auto env = core.env();
    env.log = [](void* u, int, const char* text) {
        if (!std::strstr(text, "gate:hold_limit")) return;
        auto& c = *static_cast<RefusalCore*>(u);
        c.logging.set_value();
        c.release_completed = c.released.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    };
    kiln::gate::Config cfg;
    cfg.holds_per_owner = 1;
    Gate g(env, cfg);
    Creatures cr;
    cr.add(g, core.make("service:kiln-combat"));
    cr.spawn(1);
    const auto owner = core.make("mod:limited");
    auto pin = hd(cr.field(0), Creatures::key(1), KILN_GATE_PIN, vi(120));
    KilnHandle first = 0, refused = 0;
    uint64_t ticket = 0;
    g.hold(owner, &pin, &first, nullptr);
    g.turn(0, 1);
    auto logging = core.logging.get_future();
    KilnResult released = KILN_ERR_INTERNAL;
    std::thread worker([&] {
        if (logging.wait_for(std::chrono::seconds(2)) != std::future_status::ready) return;
        released = g.release(owner, first, KILN_GATE_REMOVAL_REVERT);
        core.released.set_value();
    });
    const auto rc = g.hold(owner, &pin, &refused, &ticket);
    worker.join();
    g.turn(0, 2);
    check(rc == KILN_ERR_BUFFER_TOO_SMALL && !refused && res(g, ticket).outcome == KILN_GATE_REFUSED,
          "a ticketed hold above the limit produces a refused result");
    check(core.release_completed && released == KILN_OK && g.stats(0).holds == 0,
          "a release can take the handle lock while the hold refusal is recorded");
}

void test_holds_composition() {
    Fixture f;
    f.g->set_mod_order(ks(R"([{"mod":"a","gate":1},{"mod":"b","gate":1}])"));
    const KilnOwner a = f.mod("a"), b = f.mod("b"), c = f.mod("c");
    f.hold(a, 0, 1, KILN_GATE_MIN, vi(150));
    f.turn();
    check(f.cr.get(1).health == 150, "min raises (100 -> 150)");
    f.hold(b, 0, 1, KILN_GATE_MAX, KilnContentValue{}, vi(120));
    f.turn();
    check(f.cr.get(1).health == 120, "max lowers after min in load order (a min 150, b max 120 -> 120)");
    // a once write between them is CLAMPED with the hold's owner named
    const uint64_t t = f.put(c, 0, 1, vi(10));
    f.turn();
    const KilnGateResult r = res(*f.g, t);
    check(f.cr.get(1).health == 120 && r.outcome == KILN_GATE_CLAMPED && has(r.reason, "held by b"),
          "a once a hold changes: CLAMPED, the hold's owner named (held by b)");
    // pin and range
    f.hold(a, 1, 2, KILN_GATE_PIN, vf(77.5));
    f.hold(b, 1, 3, KILN_GATE_RANGE, vf(10), vf(20));
    f.turn();
    check(f.cr.get(2).stamina == 77.5 && f.cr.get(3).stamina == 20, "pin sets (77.5); range clamps (50 -> 20)");
    // a second hold of the same mod on the same cell replaces the first
    f.hold(a, 1, 2, KILN_GATE_PIN, vf(5));
    f.turn();
    check(f.cr.get(2).stamina == 5, "one hold per mod per (field, key): the second replaces the first");
    KilnGateStatus st{};
    st.size = sizeof st;
    f.g->status(&st);
    check(st.holds == 4, "status: four holds");
    // refusals at hold()
    KilnHandle h = 0;
    KilnGateHold bad = hd(f.cr.field(4), Creatures::key(1), KILN_GATE_PIN, vi(1));
    check(f.g->hold(a, &bad, &h, nullptr) == KILN_ERR_UNAVAILABLE, "a hold on a read-only field: UNAVAILABLE");
    KilnGateHold nop = hd(f.cr.field(2), Creatures::key(1), KILN_GATE_MIN, vb(true));
    uint64_t tk = 0;
    check(f.g->hold(a, &nop, &h, &tk) == KILN_ERR_UNAVAILABLE && has(res(*f.g, tk).reason, "gate:no_hold"),
          "a hold kind the binder does not support: gate:no_hold (ticket says why)");
    KilnGateHold rng = hd(f.cr.field(1), Creatures::key(1), KILN_GATE_RANGE, vf(9), vf(1));
    check(f.g->hold(a, &rng, &h, &tk) == KILN_ERR_INVALID_ARGUMENT && has(res(*f.g, tk).reason, "lo <= hi"), "a range hold needs lo <= hi");
    KilnGateHold cad = hd(f.cr.field(0), Creatures::key(1), KILN_GATE_MIN, vi(1));
    cad.cadence = KILN_GATE_CADENCE_INLINE;
    check(f.g->hold(a, &cad, &h, &tk) != KILN_OK && has(res(*f.g, tk).reason, "cadence"), "a cadence the field does not have: refused");
    Items it;
    it.add(*f.g, f.svc);
    KilnGateField fl{};
    fl.size = sizeof fl;
    KilnGateKey ik{};
    f.g->resolve(ks("items[game:wood].maxStack"), &fl, &ik);
    KilnGateHold dh = hd(fl.id, ik, KILN_GATE_PIN, vi(10));
    check(f.g->hold(a, &dh, &h, &tk) == KILN_ERR_UNAVAILABLE && has(res(*f.g, tk).reason, "gate:use_a_layer"), "a definitions hold: gate:use_a_layer");
    // the hold's own ticket: its first application
    uint64_t ht = 0;
    f.hold(c, 1, 4, KILN_GATE_PIN, vf(1), {}, 0, 0, &ht);
    f.turn();
    const KilnGateResult hr = res(*f.g, ht);
    check(hr.outcome == KILN_GATE_APPLIED && (hr.flags & KILN_GATE_RESULT_HOLD) && hr.before.f == 50 && hr.after.f == 1,
          "hold(): its ticket carries the first application (50 -> 1)");
}

void test_cadences() {
    Fixture f;
    const KilnOwner a = f.mod("a");
    // step: the game lowers health; the next turn restores it; the game's change is journaled, coalesced
    f.hold(a, 0, 1, KILN_GATE_MIN, vi(100));
    f.turn();
    f.cr.set_health(1, 40);
    f.turn();
    check(f.cr.get(1).health == 100, "step cadence: the game's change is undone at the next turn");
    f.cr.set_health(1, 30);
    f.turn();
    f.cr.set_health(1, 20);
    f.turn();
    const std::string j = journal(*f.g, "creatureState[e:1.1].health");
    check(has(j, R"("game":{"count":3,"last":20)"), "the game's changes coalesced in the journal (count 3, last 20)");
    check(has(j, R"("hold":"min","lo":100)"), "the journal shows the hold");
    // change: re-applied only when the binder reports a write
    f.hold(a, 3, 2, KILN_GATE_PIN, vi(9));
    f.turn();
    check(f.cr.get(2).level == 9, "change cadence: applied when armed");
    {
        std::lock_guard l(f.cr.mu);
        f.cr.ents[2].level = 1;
    }
    f.turn();
    check(f.cr.get(2).level == 1, "change cadence: not re-applied without a reported write");
    const KilnGateKey k2 = Creatures::key(2);
    const KilnContentValue now = vi(1);
    f.g->foreign(f.cr.field(3), &k2, &now, ks("game"));
    f.turn();
    check(f.cr.get(2).level == 9, "change cadence: re-applied at the turn after foreign() reported the write");
    // inline: the binder is armed with the composed interval, disarmed at release
    const KilnHandle hi = f.hold(a, 2, 3, KILN_GATE_PIN, vb(true));
    f.turn();
    check(f.cr.count(KILN_GATE_BIND_ARM) == 1 && f.cr.get(3).invulnerable, "inline cadence: ARM with the pin (invulnerable)");
    f.g->release(a, hi, 0);
    f.turn();
    check(f.cr.count(KILN_GATE_BIND_DISARM) == 1, "inline cadence: DISARM at release");
    // holds kill switch: the operator turns re-application off
    f.g->config().holds = false;
    f.cr.set_health(1, 5);
    f.turn();
    check(f.cr.get(1).health == 5 && has(report(*f.g), R"("holdsEnabled":false)"), "kill switch: holds off, reported");
    f.g->config().holds = true;
    f.turn();
    check(f.cr.get(1).health == 100, "kill switch off again: the hold is back");
    // AFTER_PROGRAMS hold point: re-applied only from run_holds
    Fixture p;
    p.cr.hold_point = KILN_GATE_POINT_AFTER_PROGRAMS;
    Creatures ecs;
    ecs.registry = "frameTest";
    ecs.hold_point = KILN_GATE_POINT_AFTER_PROGRAMS;
    ecs.add(*p.g, p.svc);
    ecs.spawn(1);
    const KilnOwner pa = p.mod("a");
    KilnGateHold eh = hd(ecs.field(0), Creatures::key(1), KILN_GATE_MIN, vi(300));
    KilnHandle eh_h = 0;
    p.g->hold(pa, &eh, &eh_h, nullptr);
    p.turn();
    check(ecs.get(1).health == 300, "AFTER_PROGRAMS: armed at the turn");
    ecs.set_health(1, 50);
    p.turn();
    check(ecs.get(1).health == 50, "AFTER_PROGRAMS: not re-applied in Pre");
    check(p.g->run_holds(ecs.kind_id, p.step) == KILN_OK && ecs.get(1).health == 300, "AFTER_PROGRAMS: re-applied by run_holds");
}

void test_budget_round_robin() {
    kiln::gate::Config c;
    c.turn_budget_us[0] = 250;
    Fixture f(c);
    const KilnOwner a = f.mod("a");
    f.core.tick_us = 100;  // every clock read advances 100 us
    std::vector<uint64_t> ts;
    for (uint64_t e = 1; e <= 8; ++e) ts.push_back(f.put(a, 0, e, vi(static_cast<int64_t>(1000 + e))));
    const uint64_t later = f.put(a, 0, 1, vi(2000));  // a second write of entity 1: same cell, FIFO
    f.turn();
    size_t done = 0;
    for (uint64_t t : ts) done += res(*f.g, t).outcome == KILN_GATE_APPLIED;
    check(done > 0 && done < 8, "budget: a turn applies what fits and carries the rest (" + std::to_string(done) + " of 8)");
    check(f.cr.get(1).health == 2000, "per-field FIFO kept: both writes of entity 1 applied in one group, the later wins");
    for (int i = 0; i < 10; ++i) f.turn();
    done = 0;
    for (uint64_t t : ts) done += res(*f.g, t).outcome == KILN_GATE_APPLIED;
    check(done == 8 && res(*f.g, later).outcome == KILN_GATE_APPLIED, "carried entries are applied by later turns");
    // round-robin of holds within the hold budget, with lag
    kiln::gate::Config c2;
    c2.hold_budget_us = 250;
    Fixture h(c2);
    const KilnOwner b = h.mod("b");
    for (uint64_t e = 1; e <= 8; ++e) h.hold(b, 0, e, KILN_GATE_MIN, vi(500));
    h.turn();
    for (uint64_t e = 1; e <= 8; ++e) h.cr.set_health(e, 1);
    h.core.tick_us = 100;
    h.turn();
    size_t restored = 0;
    for (uint64_t e = 1; e <= 8; ++e) restored += h.cr.get(e).health == 500;
    check(restored > 0 && restored < 8, "holds: round-robin within the hold budget (" + std::to_string(restored) + " of 8 this step)");
    KilnGateStatus st{};
    st.size = sizeof st;
    h.g->status(&st);
    check(st.hold_lag_max >= 1, "holds not reached report their lag (holdLag " + std::to_string(st.hold_lag_max) + ")");
    for (int i = 0; i < 8; ++i) h.turn();
    restored = 0;
    for (uint64_t e = 1; e <= 8; ++e) restored += h.cr.get(e).health == 500;
    check(restored == 8, "every hold is reached in later steps");
    h.core.tick_us = 0;
    h.turn();
    h.g->status(&st);
    check(st.hold_lag_max == 0, "the whole round fits again, so the world's hold lag is zero");
    for (uint64_t e = 1; e <= 8; ++e)
        check(has(journal(*h.g, "creatureState[e:" + std::to_string(e) + ".1].health"), R"("holdLag":0})"),
              "a checked cell reports zero lag after the hold budget recovers");
    // queue bounds
    kiln::gate::Config c3;
    c3.per_owner_turn = 3;
    Fixture q(c3);
    const KilnOwner m = q.mod("m");
    int ok = 0, full = 0;
    for (int i = 0; i < 5; ++i) {
        KilnGateWrite w = wr(q.cr.field(0), Creatures::key(1), vi(i));
        uint64_t t = 0;
        const KilnResult rc = q.g->write(m, &w, &t);
        ok += rc == KILN_OK;
        full += rc == KILN_ERR_BUFFER_TOO_SMALL;
    }
    check(ok == 3 && full == 2, "4,096 per owner per turn (here 3): past it BUFFER_TOO_SMALL (gate:queue_full)");
    q.turn();
    KilnGateWrite w = wr(q.cr.field(0), Creatures::key(1), vi(9));
    uint64_t t = 0;
    check(q.g->write(m, &w, &t) == KILN_OK, "the owner's bound resets at the next turn");
    kiln::gate::Config c4;
    c4.holds_per_owner = 2;
    Fixture hl(c4);
    const KilnOwner hm = hl.mod("m");
    check(hl.hold(hm, 0, 1, KILN_GATE_MIN, vi(1)) && hl.hold(hm, 0, 2, KILN_GATE_MIN, vi(1)) && !hl.hold(hm, 0, 3, KILN_GATE_MIN, vi(1)),
          "hold limit per owner (here 2): the third is refused (gate:hold_limit)");
}

void test_journal_bounds() {
    kiln::gate::Config c;
    c.journal_records = 4;
    Fixture f(c);
    for (uint64_t e = 9; e <= 20; ++e) f.cr.spawn(e);
    const KilnOwner a = f.mod("a");
    f.hold(a, 0, 1, KILN_GATE_MIN, vi(1));  // a record with a hold is never dropped
    f.turn();
    for (uint64_t e = 2; e <= 20; ++e) f.put(a, 0, e, vi(static_cast<int64_t>(e)));
    f.turn();
    const auto st = f.g->stats(0);
    KilnGateStatus s{};
    s.size = sizeof s;
    f.g->status(&s);
    check(s.journal_fields <= 4 && st.journal_dropped >= 15, "journal bounds: past 4 records the oldest are dropped (" +
                                                                 std::to_string(st.journal_dropped) + " dropped)");
    check(has(journal(*f.g, "creatureState[e:1.1].health"), R"("hold":"min")"), "a record with a hold is never dropped");
    check(has(report(*f.g), R"("journalDropped":)") && s.journal_dropped == st.journal_dropped, "drops are counted in the report and status");
    // D10: an untouched value has no record; the game's changes of it are not journaled
    Fixture u;
    const KilnGateKey k = Creatures::key(5);
    const KilnContentValue v = vi(3);
    u.g->foreign(u.cr.field(0), &k, &v, ks("game"));
    u.turn();
    check(has(journal(*u.g, "creatureState[e:5.1].health"), R"("journal":null)"), "D10: nothing recorded for an untouched value");
}

void test_review_unflagged_journal_budget() {
    kiln::gate::Config cfg;
    cfg.journal_bytes = 6000;
    Fixture f(cfg);
    const auto owner = f.mod("a");
    // At 93bf57d4 these three ordinary rows fit the approximate charge at journal_touch.
    // Owned-effect revision metadata must not move that legacy eviction boundary.
    for (uint64_t entity = 1; entity <= 3; ++entity) {
        f.put(owner, 0, entity, vi(200));
        f.turn();
    }
    check(f.g->stats(0).journal_dropped == 0 && f.g->stats(0).cells == 3,
          "review-ai3a: unflagged journals retain the legacy byte-budget boundary");
}

void test_same_turn_removal_policy() {
    Fixture f;
    const auto owner = f.mod("policy");
    f.put(owner, 0, 1, vi(150));
    f.put(owner, 0, 2, vi(150));
    f.turn();
    const auto keep = Creatures::key(1), revert = Creatures::key(2);
    f.put(owner, 0, 1, vi(200));
    f.g->set_removal(owner, f.cr.field(0), &keep, KILN_GATE_REMOVAL_KEEP);
    f.g->set_removal(owner, f.cr.field(0), &revert, KILN_GATE_REMOVAL_KEEP);
    f.put(owner, 0, 2, vi(200));
    f.turn();
    f.core.revoke(owner);
    f.turn();
    f.turn();
    check(f.cr.get(1).health == 200, "same-turn KEEP after an ONCE preserves the new value");
    check(f.cr.get(2).health == 100, "same-turn ONCE after KEEP selects its own REVERT policy");
}

void test_removal() {
    Fixture f;
    // revert: the field still holds the mod's value
    const KilnOwner a = f.mod("a");
    f.put(a, 0, 1, vi(300));
    f.turn();
    f.core.revoke(a);
    f.turn();  // revoke noted; grace (1 turn)
    f.turn();
    check(f.cr.get(1).health == 100, "removal: a ONCE reverts when the field is still the mod's (300 -> 100)");
    {
        bool named = false;
        for (const auto& c : f.cr.calls) named = named || (c.bind == KILN_GATE_BIND_REVERT && c.a == 1 && c.source == "a");
        check(named, "removal: the binder's revert names the removed mod in source (G5b: kiln.settings drops its widened bound)");
    }
    check(has(report(*f.g), R"("mod":"a","ref":"creatureState[e:1.1].health","outcome":"reverted")"), "report: removed[] says reverted");
    // keep
    const KilnOwner k = f.mod("k");
    f.put(k, 0, 2, vi(400), KILN_GATE_OP_SET, KILN_GATE_REMOVAL_KEEP);
    f.turn();
    f.core.revoke(k);
    f.turn();
    f.turn();
    check(f.cr.get(2).health == 400 && has(report(*f.g), R"("mod":"k","ref":"creatureState[e:2.1].health","outcome":"kept")"),
          "keep: the value stays as plain game data, reported kept");
    // set_removal changes it later
    const KilnOwner s = f.mod("s");
    f.put(s, 0, 3, vi(410));
    f.turn();
    const KilnGateKey k3 = Creatures::key(3);
    f.g->set_removal(s, f.cr.field(0), &k3, KILN_GATE_REMOVAL_KEEP);
    f.turn();
    f.core.revoke(s);
    f.turn();
    f.turn();
    check(f.cr.get(3).health == 410, "set_removal: KEEP chosen after the write is honoured");
    // drifted: the game changed it after the mod's write
    const KilnOwner d = f.mod("d");
    f.put(d, 0, 4, vi(500));
    f.turn();
    f.cr.set_health(4, 77);
    f.core.revoke(d);
    f.turn();
    f.turn();
    check(f.cr.get(4).health == 77 && has(report(*f.g), R"("mod":"d","ref":"creatureState[e:4.1].health","outcome":"drifted")"),
          "drifted: a value no longer the mod's stays, reported drifted");
    // two mods on one field: removing the lower one leaves the later one's value (drifted for the first)
    const KilnOwner x = f.mod("x"), y = f.mod("y");
    f.put(x, 0, 5, vi(600));
    f.turn();
    f.put(y, 0, 5, vi(700));
    f.turn();
    f.core.revoke(x);
    f.turn();
    f.turn();
    check(f.cr.get(5).health == 700, "a mod removed under another mod's later write: the later value stays");
    f.core.revoke(y);
    f.turn();
    f.turn();
    check(f.cr.get(5).health == 600, "then the later mod's removal puts back the value beneath it (600)");
    // a hold removed: released and reverted against the value it left (the game's own value when it changed)
    const KilnOwner h = f.mod("h");
    f.hold(h, 0, 6, KILN_GATE_MIN, vi(900));
    f.turn();
    f.cr.set_health(6, 30);  // the game lowers it; the hold restores 900
    f.turn();
    f.core.revoke(h);
    f.turn();
    f.turn();
    check(f.cr.get(6).health == 30, "a hold's revert puts back the game's own value (its last change, 30), not a stale one");
    // revoked owners: queued writes DROPPED, new calls REVOKED
    const KilnOwner r = f.mod("r");
    const uint64_t t = f.put(r, 0, 7, vi(5));
    f.core.revoke(r);
    f.turn();
    check(res(*f.g, t).outcome == KILN_GATE_DROPPED && has(res(*f.g, t).reason, "gate:revoked"), "owner revoke: its queued writes are DROPPED");
    KilnGateWrite w = wr(f.cr.field(0), Creatures::key(7), vi(1));
    uint64_t t2 = 0;
    check(f.g->write(r, &w, &t2) == KILN_ERR_REVOKED, "owner revoke: later calls are REVOKED");
}

void test_reload_grace() {
    Fixture f;
    const KilnOwner o1 = f.core.make("mod:rel");
    f.hold(o1, 0, 1, KILN_GATE_MIN, vi(800));  // taken again after the reload
    f.hold(o1, 0, 2, KILN_GATE_MIN, vi(800));  // not taken again
    f.put(o1, 1, 3, vf(1.25));                 // a ONCE: not reverted on a reload
    f.turn();
    // hot reload: the old instance's owner goes, a new one of the same mod comes and takes one hold again
    f.core.revoke(o1);
    const KilnOwner o2 = f.core.make("mod:rel");
    f.hold(o2, 0, 1, KILN_GATE_MIN, vi(800));
    f.cr.set_health(1, 10);
    f.cr.set_health(2, 10);
    f.turn();
    check(f.cr.get(1).health == 800 && f.cr.get(2).health == 800, "reload grace: holds stay armed through the reload");
    for (int i = 0; i < 4; ++i) f.turn();
    check(f.cr.get(1).health == 800, "reload: the hold taken again stays");
    check(f.cr.get(2).health == 10, "reload: a hold not taken again is released (reverted to the game's own value)");
    check(f.cr.get(3).stamina == 1.25, "reload: ONCE records are not reverted (the same mod came back)");
    check(has(report(*f.g), "not taken again after a reload"), "report: the released hold says why");
    // mod_reload BEGIN/END: exact grace without a timer
    Fixture g;
    const KilnOwner p1 = g.core.make("mod:x");
    g.hold(p1, 0, 1, KILN_GATE_MIN, vi(700));
    g.turn();
    g.g->mod_reload(ks("x"), KILN_GATE_RELOAD_BEGIN);
    g.core.revoke(p1);
    for (int i = 0; i < 5; ++i) g.turn();
    g.cr.set_health(1, 3);
    g.turn();
    check(g.cr.get(1).health == 700, "mod_reload BEGIN: the hold stays armed however long the reload takes");
    g.g->mod_reload(ks("x"), KILN_GATE_RELOAD_END);
    for (int i = 0; i < 5; ++i) g.turn();
    check(g.cr.get(1).health == 3, "mod_reload END with no new instance: released (reverted)");
    // review of G5a: a ONCE kept through the reload because the new instance is the same mod, not because it took a hold:
    // its new owner is only introduced (Kiln.Host's owner_info when it makes it), it calls nothing else
    Fixture h;
    const KilnOwner q1 = h.core.make("mod:quiet");
    h.put(q1, 1, 4, vf(2.5));
    h.turn();
    const double game = 50;  // the creature's own stamina
    h.g->mod_reload(ks("quiet"), KILN_GATE_RELOAD_BEGIN);
    h.core.revoke(q1);
    for (int i = 0; i < 3; ++i) h.turn();
    const KilnOwner q2 = h.core.make("mod:quiet");
    KilnGateOwnerInfo info{};
    info.size = sizeof info;
    check(h.g->owner_info(q2, &info) == KILN_OK, "the reloaded mod's new owner is introduced");
    h.g->mod_reload(ks("quiet"), KILN_GATE_RELOAD_END);
    for (int i = 0; i < 4; ++i) h.turn();
    check(h.cr.get(4).stamina == 2.5, "reload: a ONCE stays when the new instance only exists (no hold, no write)");
    h.core.revoke(q2);
    for (int i = 0; i < 3; ++i) h.turn();
    check(h.cr.get(4).stamina == game, "...and the reloaded mod's real removal reverts it");
}

// bugs-1206: a Greeneye generation replaced by one that never calls the Gate (no hold, no write, no owner_info, no
// mod_reload). The replacement's owner exists in the core under the same core id ("greeneye:<id>", kiln-greeneye makes it
// before the old one is revoked); the Gate has never met it. Its ONCE stays; the mod's real removal still reverts it.
void test_quiet_replacement() {
    const double game = 50;  // the creature's own stamina
    Fixture h;
    const KilnOwner q1 = h.core.make("greeneye:quiet");
    h.put(q1, 1, 4, vf(2.5));
    h.turn();
    check(h.cr.get(4).stamina == 2.5, "quiet replacement: the first generation's ONCE applies");
    const KilnOwner q2 = h.core.make("greeneye:quiet");  // the generation that took over: made, never introduced
    h.core.revoke(q1);
    for (int i = 0; i < 4; ++i) h.turn();
    check(h.cr.get(4).stamina == 2.5, "quiet replacement: a ONCE stays when the new generation never calls the Gate");
    h.core.revoke(q2);
    for (int i = 0; i < 4; ++i) h.turn();
    check(h.cr.get(4).stamina == game, "...and the mod's real removal (its last owner revoked) reverts it");
    // no replacement (disabled, or its start failed): reverted after the grace
    Fixture d;
    const KilnOwner d1 = d.core.make("greeneye:quiet");
    d.put(d1, 1, 4, vf(2.5));
    d.turn();
    d.core.revoke(d1);
    for (int i = 0; i < 4; ++i) d.turn();
    check(d.cr.get(4).stamina == game, "no replacement: the revoked generation's ONCE reverts");
    // another mod's live owner is not this mod's replacement
    Fixture o;
    const KilnOwner o1 = o.core.make("greeneye:quiet");
    o.core.make("greeneye:other");
    o.put(o1, 1, 4, vf(2.5));
    o.turn();
    o.core.revoke(o1);
    for (int i = 0; i < 4; ++i) o.turn();
    check(o.cr.get(4).stamina == game, "a live owner of another mod does not keep this mod's ONCE");
}

void test_txn_unexpected_pending_completion() {
    Fixture f;
    const auto owner = f.mod("a");
    auto w = wr(f.cr.field(0), Creatures::key(1), vi(150));
    uint64_t child = 0, txn_ticket = 0;
    f.g->txn_begin(owner, &w.txn);
    f.g->write(owner, &w, &child);
    f.g->txn_commit(owner, w.txn, &txn_ticket);
    f.cr.pending = true;  // the registered transactional binder breaks its synchronous-write promise
    f.turn();
    check(res(*f.g, txn_ticket).outcome == KILN_GATE_REFUSED && res(*f.g, child).outcome == KILN_GATE_REFUSED,
          "unexpected PENDING refuses the transaction and its member");
    KilnGateResult done{};
    done.size = sizeof done;
    done.outcome = KILN_GATE_APPLIED;
    done.after = vi(150);
    check(f.g->complete(child, &done) == KILN_ERR_NOT_FOUND, "the refused member rejects a late binder completion");
}

void test_txn() {
    Fixture f;
    const KilnOwner a = f.mod("a");
    uint64_t txn = 0;
    f.g->txn_begin(a, &txn);
    KilnGateWrite w1 = wr(f.cr.field(0), Creatures::key(1), vi(111));
    w1.txn = txn;
    KilnGateWrite w2 = wr(f.cr.field(0), Creatures::key(2), vi(20000));  // out of range
    w2.txn = txn;
    uint64_t t1 = 0, t2 = 0, tt = 0;
    f.g->write(a, &w1, &t1);
    f.g->write(a, &w2, &t2);
    check(res(*f.g, t2).outcome == KILN_GATE_REFUSED, "txn: a write refused at the call is refused at once");
    f.g->txn_commit(a, txn, &tt);
    f.turn();
    check(f.cr.get(1).health == 100 && res(*f.g, tt).outcome == KILN_GATE_REFUSED &&
          res(*f.g, t1).outcome == KILN_GATE_REFUSED, "txn: a refused member prevents its siblings from committing");
    // A joiner's server-owned member must never leave the client while staged.
    {
        Fixture client;
        client.core.side = KILN_SIDE_CLIENT;
        client.core.worlds[0] = false;
        int sent = 0;
        client.g->set_request_sink([](KilnOwner, const KilnGateWrite&, std::string_view, uint64_t, void* count) -> KilnResult {
            ++*static_cast<int*>(count);
            return KILN_OK;
        }, &sent);
        KilnOwner remote = client.mod("remote");
        KilnGateWrite w = wr(client.cr.field(0), Creatures::key(1), vi(111));
        uint64_t child = 0;
        client.g->txn_begin(remote, &w.txn);
        client.g->write(remote, &w, &child);
        client.g->txn_abort(remote, w.txn);
        check(sent == 0, "txn: aborting a server-owned client write sends no request");
    }
    // a txn whose writes all pass the call's checks, and the binder refuses one: all or nothing
    uint64_t txn2 = 0;
    f.g->txn_begin(a, &txn2);
    KilnGateWrite x1 = wr(f.cr.field(0), Creatures::key(3), vi(333));
    x1.txn = txn2;
    KilnGateWrite x2 = wr(f.cr.field(0), Creatures::key(4), vi(444));
    x2.txn = txn2;
    uint64_t u1 = 0, u2 = 0, ut = 0;
    f.g->write(a, &x1, &u1);
    f.g->write(a, &x2, &u2);
    f.cr.refuse_key = 4;
    f.g->txn_commit(a, txn2, &ut);
    f.turn();
    f.cr.refuse_key = 0;
    check(f.cr.get(3).health == 100 && f.cr.get(4).health == 100, "txn: a binder refusal rolls back the applied cell (all or nothing)");
    check(res(*f.g, ut).outcome == KILN_GATE_REFUSED && res(*f.g, u1).outcome == KILN_GATE_REFUSED && (res(*f.g, ut).flags & KILN_GATE_RESULT_TXN),
          "txn: the transaction and every write REFUSED");
    // a good txn: both apply in one turn
    uint64_t txn3 = 0;
    f.g->txn_begin(a, &txn3);
    KilnGateWrite y1 = wr(f.cr.field(0), Creatures::key(5), vi(555));
    y1.txn = txn3;
    KilnGateWrite y2 = wr(f.cr.field(1), Creatures::key(5), vf(5.5));
    y2.txn = txn3;
    uint64_t v1 = 0, v2 = 0, vt = 0;
    f.g->write(a, &y1, &v1);
    f.g->write(a, &y2, &v2);
    check(res(*f.g, v1).outcome == KILN_GATE_QUEUED, "txn: writes wait for the commit");
    f.turn();
    check(f.cr.get(5).health == 100, "txn: nothing applies before the commit");
    f.g->txn_commit(a, txn3, &vt);
    f.turn();
    check(f.cr.get(5).health == 555 && f.cr.get(5).stamina == 5.5 && res(*f.g, vt).outcome == KILN_GATE_APPLIED,
          "txn: commit applies all writes in one turn");
    // abort
    uint64_t txn4 = 0, z = 0;
    f.g->txn_begin(a, &txn4);
    KilnGateWrite z1 = wr(f.cr.field(0), Creatures::key(6), vi(666));
    z1.txn = txn4;
    std::vector<uint64_t> dropped;
    KilnHandle sub = 0;
    f.g->subscribe(a, 1u << KILN_GATE_DROPPED,
                   [](const KilnGateResult* r, KilnStr, void* u) {
                       static_cast<std::vector<uint64_t>*>(u)->push_back(r->ticket);
                   }, &dropped, &sub);
    f.g->write(a, &z1, &z);
    check(res(*f.g, z).outcome == KILN_GATE_QUEUED, "txn_abort: a caller can await its member before the abort");
    f.g->txn_abort(a, txn4);
    f.turn();
    check(dropped == std::vector<uint64_t>{z}, "txn_abort: the next turn delivers the member's DROPPED notice");
    check(f.cr.get(6).health == 100 && res(*f.g, z).outcome == KILN_GATE_DROPPED, "txn_abort: its writes are DROPPED");
}

void test_txn_abort_notice_after_result_eviction() {
    kiln::gate::Config cfg;
    cfg.results_max = 1;
    Fixture f(cfg);
    const KilnOwner mod = f.mod("abort-under-result-pressure");
    uint64_t txn = 0, first = 0, second = 0;
    f.g->txn_begin(mod, &txn);
    KilnGateWrite w = wr(f.cr.field(0), Creatures::key(1), vi(111));
    w.txn = txn;
    f.g->write(mod, &w, &first);
    w.key = Creatures::key(2);
    f.g->write(mod, &w, &second);

    struct Notices {
        Gate* gate;
        uint64_t first, second;
        std::vector<uint64_t> dropped;
    } notices{f.g.get(), first, second, {}};
    KilnHandle sub = 0;
    f.g->subscribe(mod, 1u << KILN_GATE_DROPPED,
                   [](const KilnGateResult* r, KilnStr, void* u) {
                       auto& n = *static_cast<Notices*>(u);
                       n.dropped.push_back(r->ticket);
                       if (r->ticket == n.first) {
                           // Consume the other cached result after notices detach, before its callback.
                           res(*n.gate, n.second);
                           res(*n.gate, n.second);
                       }
                   }, &notices, &sub);
    check(res(*f.g, first).outcome == KILN_GATE_QUEUED && res(*f.g, second).outcome == KILN_GATE_QUEUED,
          "txn abort notices: both member results are awaited while queued");
    f.g->txn_abort(mod, txn);
    f.turn();
    KilnGateResult evicted{};
    evicted.size = sizeof evicted;
    check(f.g->result(first, &evicted) == KILN_ERR_NOT_FOUND,
          "txn abort notices: the oldest result was evicted from the bounded cache");
    check(notices.dropped == std::vector<uint64_t>{first, second},
          "txn abort notices: both awaited members receive DROPPED despite eviction");
    check(f.g->result(second, &evicted) == KILN_ERR_NOT_FOUND,
          "txn abort notices: the read-twice limit still applies during delivery");
}

void test_threads() {
    Fixture f;
    f.core.world_thread[0] = std::thread::id();  // this thread is not the server world's
    const KilnOwner a = f.mod("a");
    KilnGateFrame fr{};
    fr.size = sizeof fr;
    check(f.g->frame_open(a, KILN_WORLD_SERVER, &fr) == KILN_ERR_WRONG_THREAD, "frame_open off the world thread: WRONG_THREAD");
    KilnContentValue v{};
    const KilnGateKey k = Creatures::key(1);
    check(f.g->read(a, f.cr.field(0), &k, &v) == KILN_ERR_WRONG_THREAD, "read off the world thread of an untouched value: WRONG_THREAD");
    check(f.g->run_holds(f.cr.kind_id, 1) == KILN_ERR_WRONG_THREAD, "run_holds off the world thread: WRONG_THREAD");
    // writes queue from any thread
    std::thread th([&] {
        KilnGateWrite w = wr(f.cr.field(0), Creatures::key(1), vi(42));
        uint64_t t = 0;
        f.g->write(a, &w, &t);
    });
    th.join();
    f.core.world_thread[0] = std::this_thread::get_id();
    f.turn();
    check(f.cr.get(1).health == 42, "a write queued from another thread applies at the turn");
    f.core.world_thread[0] = std::thread::id();
    check(f.g->read(a, f.cr.field(0), &k, &v) == KILN_OK && v.i == 42, "read off the world thread: the last turn's published value");
    f.core.world_thread[0] = std::this_thread::get_id();
    // frame leases: budget, soft by default (Q4), strict by the operator
    kiln::gate::Config c;
    c.frame_reads = 3;
    Fixture p(c);
    KilnGateFrameBackend fb{};
    fb.size = sizeof fb;
    static int comp = 7;
    fb.component = [](void*, uint32_t, KilnEntity, uint32_t, const void** out, uint32_t* size) -> KilnResult {
        *out = &comp;
        *size = sizeof comp;
        return KILN_OK;
    };
    p.g->register_frame(p.svc, &fb);
    const KilnOwner pa = p.mod("a");
    p.turn();
    KilnGateFrame lease{};
    lease.size = sizeof lease;
    check(p.g->frame_open(pa, KILN_WORLD_SERVER, &lease) == KILN_OK && lease.reads_left == 3, "frame_open: a lease with the owner's budget");
    const void* ptr = nullptr;
    uint32_t sz = 0;
    int ok = 0;
    for (int i = 0; i < 5; ++i) ok += p.g->frame_component(&lease, 1, 99, &ptr, &sz) == KILN_OK;
    check(ok == 5 && ptr == &comp && p.core.logged("frame budget, soft"), "frame budget soft by default: over it counted and warned once, still served");
    p.g->config().frame_hard = true;
    p.turn();
    p.g->frame_open(pa, KILN_WORLD_SERVER, &lease);
    ok = 0;
    for (int i = 0; i < 5; ++i) ok += p.g->frame_component(&lease, 1, 99, &ptr, &sz) == KILN_OK;
    check(ok == 3, "frame budget strict (operator): past it refused");
    p.g->frame_close(&lease);
    check(p.g->frame_component(&lease, 1, 99, &ptr, &sz) == KILN_ERR_REVOKED, "a closed lease serves nothing");
    p.g->frame_open(pa, KILN_WORLD_SERVER, &lease);
    p.turn();
    check(p.g->frame_component(&lease, 1, 99, &ptr, &sz) == KILN_ERR_REVOKED, "a lease does not outlive its step");
    // in-turn re-entry
    Fixture r;
    static Gate* rg = nullptr;
    static KilnResult in_turn_rc = KILN_OK;
    rg = r.g.get();
    const KilnOwner ra = r.mod("a");
    KilnHandle sub = 0;
    r.g->subscribe(ra, 1u << KILN_GATE_APPLIED, [](const KilnGateResult*, KilnStr, void*) { in_turn_rc = rg->run_holds(1, 1); }, nullptr, &sub);
    r.put(ra, 0, 1, vi(5));
    r.turn();
    check(in_turn_rc == KILN_ERR_WRONG_THREAD, "run_holds from inside a turn (a notice) is refused");
}

void test_sides() {
    // a joined client: server-owned values become requests; without a channel they are refused
    Fixture f;
    f.core.side = KILN_SIDE_CLIENT;
    f.core.worlds[0] = false;
    const KilnOwner a = f.mod("a");
    const uint64_t t = f.put(a, 0, 1, vi(5));
    check(res(*f.g, t).outcome == KILN_GATE_REFUSED && has(res(*f.g, t).reason, "gate:server_owned"), "a client without a request channel: gate:server_owned");
    struct Sent {
        int n = 0;
        uint64_t ticket = 0;
        std::string ref;
    } sent;
    f.g->set_request_sink([](KilnOwner, const KilnGateWrite&, std::string_view ref, uint64_t ticket, void* u) -> KilnResult {
        auto* s = static_cast<Sent*>(u);
        ++s->n, s->ticket = ticket, s->ref.assign(ref);
        return KILN_OK;
    }, &sent);
    const uint64_t t2 = f.put(a, 0, 1, vi(6));
    check(sent.n == 1 && sent.ticket == t2 && sent.ref == "creatureState[e:1.1].health" && res(*f.g, t2).outcome == KILN_GATE_QUEUED,
          "a client's write of a server-owned value becomes a request (sent, QUEUED)");
    KilnGateResult answer{};
    answer.size = sizeof answer;
    answer.outcome = KILN_GATE_APPLIED;
    answer.after = vi(6);
    f.g->complete_request(t2, answer);
    const KilnGateResult r2 = res(*f.g, t2);
    check(r2.outcome == KILN_GATE_APPLIED && (r2.flags & KILN_GATE_RESULT_REQUEST), "the server's answer completes the ticket");
    // a client-owned kind is refused on a server
    Fixture s;
    Camera cam;
    cam.add(*s.g, s.svc);
    const KilnOwner sa = s.mod("a");
    KilnGateWrite cw = wr(cam.first, KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0}, vf(90));
    uint64_t ct = 0;
    s.g->write(sa, &cw, &ct);
    check(has(res(*s.g, ct).reason, "gate:client_owned"), "a client-owned value on a server: gate:client_owned");
    // ...and works on the client, at the client world's turn
    Fixture c;
    c.core.side = KILN_SIDE_CLIENT;
    Camera cam2;
    cam2.add(*c.g, c.svc);
    const KilnOwner ca = c.mod("a");
    KilnGateWrite cw2 = wr(cam2.first, KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0}, vf(90));
    c.g->write(ca, &cw2, &ct);
    c.turn(KILN_WORLD_SERVER);
    check(cam2.fov == 70, "a client-owned value is not applied by the server world's turn");
    c.turn(KILN_WORLD_CLIENT);
    check(cam2.fov == 90, "a client-owned value applies at the client world's turn");
    // the server applies an accepted request under the accepting mod's owner
    Fixture sv;
    const KilnOwner acc = sv.mod("acceptor");
    KilnGateWrite rw = wr(sv.cr.field(0), Creatures::key(1), vi(321));
    uint64_t at = 0;
    sv.g->apply_request(acc, rw, "client:76561198000000000 via acceptor", &at);
    sv.turn();
    check(sv.cr.get(1).health == 321 && has(journal(*sv.g, "creatureState[e:1.1].health"), "client:76561198000000000 via acceptor"),
          "apply_request: applied under the accepting mod, the source names the client");
}

void test_foreign_layered_actions_events() {
    Fixture f;
    // bind_foreign: sub-owners, generation 0, revoked with the host
    const KilnOwner host = f.core.make("plugin:kiln-emf");
    f.g->declare_generation(host, 1);
    KilnOwner sub = 0, sub2 = 0;
    check(f.g->bind_foreign(host, ks("emf"), ks("Big_Stacks"), &sub) == KILN_OK && sub, "bind_foreign: a sub-owner");
    f.g->bind_foreign(host, ks("emf"), ks("big_stacks"), &sub2);
    check(sub == sub2, "bind_foreign: the same three give the same owner");
    KilnGateOwnerInfo oi{};
    oi.size = sizeof oi;
    f.g->owner_info(sub, &oi);
    check(std::string(oi.label) == "emf:big_stacks" && oi.generation == 0 && oi.kind == KILN_GATE_OWNER_HOSTED && oi.host == host,
          "a sub-owner reports as emf:big_stacks, generation 0, hosted");
    check(f.g->declare_generation(sub, 1) == KILN_ERR_INVALID_ARGUMENT, "a hosted package cannot declare generation 1");
    check(f.g->bind_foreign(host, ks("Bad Loader"), ks("x"), &sub2) == KILN_ERR_INVALID_ARGUMENT, "bind_foreign: a loader name is a token");
    f.put(sub, 0, 1, vi(250));
    f.turn();
    check(has(journal(*f.g, "creatureState[e:1.1].health"), R"("who":"emf:big_stacks","generation":0)"), "the journal names emf:big_stacks");
    f.core.revoke(host);
    KilnGateWrite w = wr(f.cr.field(0), Creatures::key(1), vi(1));
    uint64_t t = 0;
    check(f.g->write(sub, &w, &t) == KILN_ERR_REVOKED, "revoking the host revokes its sub-owners");
    // an old-style EMF owner ("emf:<mod>" made by the plugin itself) counts as hosted too
    const KilnOwner emf_old = f.core.make("emf:more_flame");
    oi.size = sizeof oi;
    f.g->owner_info(emf_old, &oi);
    check(oi.kind == KILN_GATE_OWNER_HOSTED && oi.generation == 0, "an owner named emf:<mod> is a hosted package (generation 0)");
    // layered definitions: forwarded with op and generation, never composed
    Items it;
    it.add(*f.g, f.svc);
    f.g->set_mod_order(ks(R"([{"mod":"newsdk","gate":1}])"));
    const KilnOwner gen1 = f.mod("newsdk"), gen0 = f.mod("oldsdk");
    KilnGateWrite lw{};
    lw.size = sizeof lw;
    lw.kind = KILN_GATE_ONCE;
    lw.ref = ks("items[game:wood].maxStack");
    lw.op = KILN_GATE_OP_MUL;
    lw.value = vi(4);
    uint64_t l1 = 0, l2 = 0;
    f.g->write(gen0, &lw, &l1);
    f.g->write(gen1, &lw, &l2);
    f.turn();
    check(it.layers.size() == 2 && it.layers[0].op == KILN_GATE_OP_MUL && it.layers[0].generation == 0 && it.layers[1].generation == 1,
          "a LAYERED kind gets each write as BIND_LAYER with op and the owner's generation");
    check(res(*f.g, l1).outcome == KILN_GATE_APPLIED, "a layer write's result comes from the binder");
    check(has(journal(*f.g, "items[game:wood].maxStack"), "kiln.content"), "a definitions journal is the binder's");
    // actions
    const KilnOwner m = f.mod("m");
    KilnGateWrite aw = wr(f.cr.field(6), Creatures::key(2), vi(0), KILN_GATE_OP_SET, KILN_GATE_ACTION);
    aw.json = ks(R"({"amount": 10})");
    uint64_t at = 0;
    f.g->write(m, &aw, &at);
    f.turn();
    check(f.cr.get(2).health == 110 && res(*f.g, at).outcome == KILN_GATE_APPLIED && res(*f.g, at).after.i == 110,
          "an action runs at the turn through the binder (heal +10), its receipt in the result");
    check(has(report(*f.g), R"("action":"creatureState.heal","who":"m","count":1)"), "actions are counted per (action, owner)");
    // events: written from inside the dispatch only; who overrode whom counted, never a record per cast
    Events ev;
    ev.add(*f.g, f.svc);
    int ctx1 = 0, ctx2 = 0;
    const KilnOwner e1 = f.mod("e1"), e2 = f.mod("e2");
    const KilnContentValue d1 = vf(10), d2 = vf(20);
    check(f.g->event_write(e1, &ctx1, ev.first, &d1) == KILN_ERR_WRONG_THREAD, "event_write outside its dispatch: refused by the binder");
    ev.current = &ctx1;
    check(f.g->event_write(e1, &ctx1, ev.first, &d1) == KILN_OK && f.g->event_write(e2, &ctx1, ev.first, &d2) == KILN_OK && ev.damage == 20,
          "event_write inside the dispatch: applied, the later handler wins");
    ev.current = &ctx2;
    f.g->event_write(e1, &ctx2, ev.first, &d1);
    const std::string rep = report(*f.g);
    check(has(rep, R"("who":"e1","writes":2,"overridden":1,"overriddenBy":"e2")"), "events aggregated per (event, mod): writes and overrides");
    uint64_t et = 0;
    KilnGateWrite ew = wr(ev.first, KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_EVENT, 0, 0}, vf(1));
    f.g->write(e1, &ew, &et);
    check(has(res(*f.g, et).reason, "event_write"), "an event field through write(): refused, use event_write");
}

void test_notice_worker_report() {
    Fixture f;
    struct Notice {
        std::promise<void> started, reported;
        bool worker_finished = false;
    } notice;
    auto started = notice.started.get_future();
    const auto owner = f.mod("reporter");
    KilnHandle sub = 0;
    f.g->subscribe(owner, 1u << KILN_GATE_APPLIED, [](const KilnGateResult*, KilnStr, void* user) {
        auto& n = *static_cast<Notice*>(user);
        n.started.set_value();
        n.worker_finished = n.reported.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    }, &notice, &sub);
    std::thread worker([&] {
        if (started.wait_for(std::chrono::seconds(2)) != std::future_status::ready) return;
        report(*f.g);
        notice.reported.set_value();
    });
    f.put(owner, 0, 1, vi(55));
    f.turn();
    worker.join();
    check(notice.worker_finished, "a notice can wait for another thread to read the committed world report");
    f.g->unsubscribe(sub);

    struct SelfRemoval {
        Gate* g;
        KilnHandle handle = 0;
        int calls = 0;
    } self{f.g.get()};
    f.g->subscribe(owner, 1u << KILN_GATE_APPLIED, [](const KilnGateResult*, KilnStr, void* user) {
        auto& s = *static_cast<SelfRemoval*>(user);
        ++s.calls;
        s.g->unsubscribe(s.handle);
    }, &self, &self.handle);
    f.put(owner, 0, 1, vi(56));
    f.put(owner, 0, 2, vi(57));
    f.turn();
    check(self.calls == 1, "self-unsubscribe skips subsequent notices already in the batch");
}

void test_pending_notices_lists() {
    Fixture f;
    f.cr.pending = true;
    const KilnOwner a = f.mod("a");
    struct Heard {
        std::vector<std::pair<uint32_t, std::string>> got;
    } heard;
    KilnHandle sub = 0;
    f.g->subscribe(a, (1u << KILN_GATE_APPLIED) | (1u << KILN_GATE_PENDING) | (1u << KILN_GATE_REFUSED),
                   [](const KilnGateResult* r, KilnStr ref, void* u) {
                       static_cast<Heard*>(u)->got.emplace_back(r->outcome, std::string(ref.ptr, ref.len));
                   }, &heard, &sub);
    const uint64_t t = f.put(a, 0, 1, vi(55));
    f.turn();
    check(res(*f.g, t).outcome == KILN_GATE_PENDING, "a binder that writes later: PENDING");
    KilnGateResult done{};
    done.size = sizeof done;
    done.outcome = KILN_GATE_APPLIED;
    done.after = vi(55);
    check(f.g->complete(t, &done) == KILN_OK, "complete(): the binder's answer");
    f.turn();
    check(res(*f.g, t).outcome == KILN_GATE_APPLIED, "after complete(): APPLIED");
    check(!heard.got.empty() && heard.got.back().first == KILN_GATE_APPLIED && heard.got.back().second == "creatureState[e:1.1].health",
          "notices: the outcome with the field's ref, in the turn after it is known");
    f.g->unsubscribe(sub);
    const size_t n = heard.got.size();
    f.cr.pending = false;
    f.put(a, 0, 1, vi(56));
    f.turn();
    check(heard.got.size() == n, "unsubscribe: no more notices");
    // another owner's notices only with ALL_OWNERS
    const KilnOwner b = f.mod("b");
    Heard all;
    f.g->subscribe(b, (1u << KILN_GATE_APPLIED) | KILN_GATE_NOTICE_ALL_OWNERS,
                   [](const KilnGateResult* r, KilnStr ref, void* u) {
                       static_cast<Heard*>(u)->got.emplace_back(r->outcome, std::string(ref.ptr, ref.len));
                   }, &all, &sub);
    f.put(a, 0, 1, vi(57));
    f.turn();
    check(all.got.size() == 1, "KILN_GATE_NOTICE_ALL_OWNERS: another owner's results");
    // a faulting subscriber is removed
    KilnHandle bad = 0;
    f.g->subscribe(a, 1u << KILN_GATE_APPLIED, [](const KilnGateResult*, KilnStr, void*) { throw std::runtime_error("x"); }, nullptr, &bad);
    f.put(a, 0, 1, vi(58));
    f.turn();
    check(f.g->unsubscribe(bad) == KILN_ERR_NOT_FOUND && f.core.logged("subscriber faulted"), "a faulting subscriber is removed and logged");
    // lists: json writes and read_json
    KilnGateWrite lw = wr(f.cr.field(5), Creatures::key(2), KilnContentValue{});
    lw.json = ks(R"(["haste"])");
    uint64_t lt = 0;
    f.g->write(a, &lw, &lt);
    f.turn();
    char buf[64];
    size_t len = 0;
    check(f.g->read_json(a, ks("creatureState[e:2.1].buffs"), buf, sizeof buf, &len) == KILN_OK && std::string(buf) == R"(["haste"])",
          "a list field: json write, read_json reads it back");
    // a faulting binder: its kind refuses from then on
    f.cr.fault_next = true;
    const uint64_t ft = f.put(a, 0, 3, vi(1));
    f.turn();
    const uint64_t ft2 = f.put(a, 0, 3, vi(2));
    check(res(*f.g, ft2).outcome == KILN_GATE_REFUSED && has(res(*f.g, ft2).reason, "gate:no_binder") && f.core.logged("faulted"),
          "a binder that faults: its fields refuse gate:no_binder, kiln.log says so");
    (void)ft;
}

void test_session_once_save() {
    Fixture f;
    const auto owner = f.mod("session");
    auto w = wr(f.cr.field(0), Creatures::key(2), vi(222));
    w.flags = KILN_GATE_SESSION;
    uint64_t ticket = 0;
    f.g->write(owner, &w, &ticket);
    f.turn();
    check(res(*f.g, ticket).outcome == KILN_GATE_APPLIED, "session ONCE applies in its world");
    bool flagged = false;
    f.g->for_each_record(0, false, [&](const auto& r) { flagged |= (r.flags & KILN_GATE_SESSION) != 0; });
    check(flagged, "the live ONCE journal retains the session flag");
    std::vector<kiln::gate::Record> saved;
    f.g->for_each_record(0, true, [&](const auto& r) { saved.push_back(r); });
    check(saved.empty(), "a session ONCE has no removal record in the world save");

    f.g->world_stopping(0);
    f.g->world_started(0, 2);
    for (const auto& r : saved) f.g->remove_absent(r);
    f.turn();
    check(f.cr.get(2).health == 222, "an owner absent at restart cannot revert the previous session's write");
}

void test_persistence_seams() {
    Fixture f;
    f.g->set_mod_order(ks(R"([{"mod":"keep","gate":1,"state":"loaded"},{"mod":"broken","gate":1,"state":"failed"}])"));
    check(f.g->mod_state("keep") == kiln::gate::ModState::Loaded && f.g->mod_state("broken") == kiln::gate::ModState::Failed &&
              f.g->mod_state("gone") == kiln::gate::ModState::Absent,
          "mod_state from the order rows: loaded, failed, absent");
    const KilnOwner k = f.mod("keep");
    f.hold(k, 1, 1, KILN_GATE_MIN, vf(80));
    f.put(k, 0, 2, vi(222));
    KilnGateHold sh = hd(f.cr.field(1), Creatures::key(3), KILN_GATE_PIN, vf(1));
    sh.flags = KILN_GATE_SESSION;
    KilnHandle shh = 0;
    f.g->hold(k, &sh, &shh, nullptr);
    f.turn();
    std::vector<kiln::gate::Record> recs;
    f.g->for_each_record(KILN_WORLD_SERVER, true, [&](const kiln::gate::Record& r) { recs.push_back(r); });
    bool hold_rec = false, once_rec = false, session = false;
    for (auto& r : recs) {
        hold_rec |= r.hold && r.mod == "keep" && r.hold_kind == KILN_GATE_MIN && r.lo.f == 80 && r.base.f == 50 && r.field_name == "stamina";
        once_rec |= !r.hold && r.mod == "keep" && r.last.i == 222 && r.base.i == 100;
        session |= r.key.a == 3;
    }
    check(hold_rec && once_rec && !session, "for_each_record: holds and revertible ONCE rows, SESSION ones left out of the save");
    std::string pk;
    check(f.g->persist_key(f.cr.field(0), Creatures::key(2), &pk) == KILN_OK && pk == "t:test@2", "persist_key: the binder's save identity");
    KilnGateKey mk{};
    check(f.g->match_key(f.cr.field(0), "t:test@2", &mk) == KILN_OK && mk.a == 2, "match_key: back to a live key");
    check(f.g->field_by_name("creatureState", "stamina") == f.cr.field(1), "field_by_name");
    // a new world: restore a loaded mod's hold, park a failed mod's, remove an absent mod's ONCE (revert)
    f.g->world_stopping(KILN_WORLD_SERVER);
    f.g->world_started(KILN_WORLD_SERVER, 2);
    for (uint64_t e = 1; e <= 8; ++e) f.cr.spawn(e);
    kiln::gate::Record rh;
    rh.world_kind = 0, rh.field = f.cr.field(1), rh.key = Creatures::key(1), rh.registry = "creatureState", rh.field_name = "stamina";
    rh.mod = "keep", rh.generation = 1, rh.hold = true, rh.hold_kind = KILN_GATE_MIN, rh.lo = vf(80), rh.base = vf(50);
    kiln::gate::Record rp = rh;
    rp.mod = "broken";
    rp.key = Creatures::key(4);
    kiln::gate::Record ra;
    ra.world_kind = 0, ra.field = f.cr.field(0), ra.key = Creatures::key(2), ra.registry = "creatureState", ra.field_name = "health";
    ra.mod = "gone", ra.hold = false, ra.base = vi(100), ra.last = vi(222);
    {
        std::lock_guard l(f.cr.mu);
        f.cr.ents[2].health = 222;  // the save holds the mod's value
    }
    std::string why;
    check(f.g->restore(rh, &why) == KILN_OK && f.g->park(rp) == KILN_OK && f.g->remove_absent(ra) == KILN_OK, "restore / park / remove_absent");
    f.turn();
    check(f.cr.get(1).stamina == 80, "restore: a loaded mod's hold is re-armed at load");
    check(f.cr.get(2).health == 100, "remove_absent: an absent mod's ONCE reverts (compare-before-write against last)");
    {
        bool named = false;
        for (const auto& c : f.cr.calls) named = named || (c.bind == KILN_GATE_BIND_REVERT && c.a == 2 && c.source == "gone");
        check(named, "remove_absent: the binder's revert names the absent mod in source (G5b)");
    }
    check(f.cr.get(4).stamina == 50 && f.g->parked(0).size() == 1, "park: a failed mod's hold is parked (inactive, kept for the next save)");
    const std::string rep = report(*f.g);
    check(has(rep, R"("mod":"broken","ref":"creatureState.stamina","outcome":"parked")") && has(rep, R"("mod":"gone","ref":"creatureState[e:2.1].health","outcome":"reverted")"),
          "report: parked and reverted rows");
    // the restored hold has no owner until the mod's instance appears; then it is the mod's (release works)
    const KilnOwner k2 = f.mod("keep");
    f.hold(k2, 1, 1, KILN_GATE_MIN, vf(85));
    f.turn();
    check(f.cr.get(1).stamina == 85, "the mod's live instance takes over its restored hold");
    std::vector<kiln::gate::HoldView> hv;
    f.g->for_each_hold(0, [&](const kiln::gate::HoldView& v) { hv.push_back(v); });
    check(hv.size() == 1 && hv[0].mod == "keep" && hv[0].lo.f == 85, "for_each_hold: what client views are made of");
    const uint64_t s0 = f.g->change_serial(0);
    f.hold(k2, 1, 2, KILN_GATE_MIN, vf(1));
    f.turn();
    check(f.g->change_serial(0) > s0, "change_serial moves when holds change");
    f.g->report_unmatched("creatureState", "t:x@9", "keep", "no creature within 16 m");
    check(has(report(*f.g), "no creature within 16 m"), "report_unmatched: a parked unmatched row");
    // client views: the server's holds of a key show in the client's journal
    Fixture c;
    c.core.side = KILN_SIDE_CLIENT;
    kiln::gate::HoldView v;
    v.field = c.cr.field(1), v.key = Creatures::key(1), v.mod = "srv", v.label = "srvmod", v.hold_kind = KILN_GATE_PIN, v.lo = vf(9);
    c.g->set_view(c.cr.field(1), Creatures::key(1), {v});
    check(has(journal(*c.g, "creatureState[e:1.1].stamina"), R"("who":"srvmod","generation":0,"hold":"pin","lo":9)"),
          "set_view: the server's hold of a key shows in the client's journal");
}

void test_report_json_and_misc() {
    Fixture f;
    const KilnOwner a = f.mod("a");
    f.put(a, 0, 1, vi(5));
    f.hold(a, 1, 1, KILN_GATE_MIN, vf(1));
    f.turn();
    const std::string rep = report(*f.g);
    FILE* out = std::fopen(std::getenv("GATE_REPORT_OUT") ? std::getenv("GATE_REPORT_OUT") : "/dev/null", "w");
    if (out) {
        std::fputs(rep.c_str(), out);
        std::fclose(out);
    }
    check(has(rep, R"("instance":[)") && has(rep, R"("registry":"creatureState","field":"health")") && has(rep, R"("kind":"hold:min")"),
          "report: instance rows per (registry, field) with writers and hold kinds");
    check(has(rep, R"("kind":"hold:min","generation":0,"keys":1,"removal":"revert","cadence":"step"})"),
          "report: a hold writer of an instance row names its cadence (G14: Conflicts shows holds with owner, kind and cadence)");
    // text out rules
    size_t len = 0;
    char small[8];
    check(f.g->report_json(small, sizeof small, &len) == KILN_ERR_BUFFER_TOO_SMALL && len == rep.size() && small[7] == 0,
          "report_json: cut and NUL-terminated, the whole length out, BUFFER_TOO_SMALL");
    check(f.g->report_json(nullptr, 4, &len) == KILN_ERR_INVALID_ARGUMENT, "report_json: buf NULL with cap > 0");
    // world_stopping drops what is queued
    const uint64_t t = f.put(a, 0, 2, vi(5));
    f.g->world_stopping(KILN_WORLD_SERVER);
    check(res(*f.g, t).outcome == KILN_GATE_DROPPED, "world_stopping: queued writes are DROPPED");
    KilnGateStatus st{};
    st.size = sizeof st;
    f.g->status(&st);
    check(st.holds == 0 && st.journal_fields == 0, "world_stopping: holds and journal of that world are gone");
    // set_mapping: a field proven later becomes writable
    f.g->world_started(0, 2);
    const KilnGateResult before = res(*f.g, f.put(a, 7, 1, vi(1)));
    f.g->set_mapping(f.cr.field(7), 0, ks(""));
    const uint64_t t2 = f.put(a, 7, 1, vi(1));
    check(before.outcome == KILN_GATE_REFUSED && res(*f.g, t2).outcome == KILN_GATE_QUEUED, "set_mapping: a proven field takes writes");
    check(f.g->set_mod_order(ks("not json")) == KILN_ERR_INVALID_ARGUMENT && f.g->set_mod_order(ks(R"([{"gate":1}])")) == KILN_ERR_INVALID_ARGUMENT,
          "set_mod_order: malformed rows are refused");
    // note(): a binder's own write is journaled and revertible
    Fixture n;
    const KilnOwner old = n.mod("oldapi");
    const KilnGateKey k = Creatures::key(1);
    const KilnContentValue b0 = vi(100), a0 = vi(260);
    n.cr.set_health(1, 260);
    n.g->note(old, n.cr.field(0), &k, &b0, &a0, KILN_GATE_ONCE, ks("Combat.SetHealth"));
    n.turn();
    check(has(journal(*n.g, "creatureState[e:1.1].health"), R"("who":"oldapi","generation":0,"kind":"once")"), "note(): the binder's own write is journaled");
    n.core.revoke(old);
    n.turn();
    n.turn();
    check(n.cr.get(1).health == 100, "note(): ... and reverted when its owner goes");
}

// ---- review of G1a (review-gate-g1a): one test per finding ----

// A hold's release or removal puts back the value beneath the holds: never a value no hold produced (another mod's
// write), and a hold that goes takes its own clamp with it when other holds stay.
void test_review_hold_value_beneath() {
    Fixture f;
    f.g->set_mod_order(ks(R"([{"mod":"a","gate":1},{"mod":"b","gate":1}])"));
    const KilnOwner a = f.mod("a"), b = f.mod("b");
    // 1. a max hold that never clamped; another mod's ONCE inside its bound; the release keeps that mod's value
    const KilnHandle h1 = f.hold(a, 0, 1, KILN_GATE_MAX, KilnContentValue{}, vi(500));
    f.turn();
    f.put(b, 0, 1, vi(300));
    f.turn();
    f.g->release(a, h1, 0);
    f.turn();
    check(f.cr.get(1).health == 300, "release: another mod's write the hold never changed stays (300, was reverted to 100)");
    // 2. two holds: min 150 (a) and max 200 (b) over 100; a goes: b alone leaves the game's 100
    const KilnHandle h2 = f.hold(a, 0, 2, KILN_GATE_MIN, vi(150));
    f.hold(b, 0, 2, KILN_GATE_MAX, KilnContentValue{}, vi(200));
    f.turn();
    check(f.cr.get(2).health == 150, "min 150 then max 200 over 100: 150");
    f.g->release(a, h2, 0);
    f.turn();
    f.turn();
    check(f.cr.get(2).health == 100, "release of the min with the max staying: the min's clamp goes with it (100, stayed 150)");
    // 3. a ONCE the hold clamped: the release puts back that write (the value beneath the hold), not the pre-hold value
    const KilnHandle h3 = f.hold(a, 0, 3, KILN_GATE_MIN, vi(150));
    f.turn();
    const uint64_t t3 = f.put(b, 0, 3, vi(120));
    f.turn();
    check(f.cr.get(3).health == 150 && res(*f.g, t3).outcome == KILN_GATE_CLAMPED, "a ONCE under a min hold: CLAMPED (150)");
    f.g->release(a, h3, 0);
    f.turn();
    check(f.cr.get(3).health == 120, "release: the clamped ONCE's value comes back (120), not the value before the hold (100)");
    // 4. kept: a hold released with KEEP leaves its value as plain game data, also under another hold that stays
    const KilnHandle h4 = f.hold(a, 0, 4, KILN_GATE_MIN, vi(150), KilnContentValue{}, KILN_GATE_REMOVAL_KEEP);
    f.hold(b, 0, 4, KILN_GATE_MAX, KilnContentValue{}, vi(200));
    f.turn();
    f.g->release(a, h4, 0);
    for (int i = 0; i < 3; ++i) f.turn();
    check(f.cr.get(4).health == 150, "release with KEEP under another hold: the kept value stays (150)");
    // 5. a ONCE reverted under a hold that stays: the revert goes beneath the hold, the hold still applies
    const KilnOwner c = f.mod("c");
    f.put(c, 0, 5, vi(300));
    f.turn();
    f.hold(b, 0, 5, KILN_GATE_MIN, vi(200));
    f.turn();
    f.core.revoke(c);
    f.turn();
    f.turn();
    check(f.cr.get(5).health == 200, "a ONCE's revert under a min hold: the hold still applies (200, not 100)");
}

// Per-field FIFO: a hold and its release queued in one turn come before a later write of the field.
void test_review_release_fifo() {
    Fixture f;
    const KilnOwner a = f.mod("a"), b = f.mod("b");
    const KilnHandle h = f.hold(a, 0, 1, KILN_GATE_PIN, vi(700));
    f.g->release(a, h, 0);
    const uint64_t t = f.put(b, 0, 1, vi(250));
    f.turn();
    check(f.cr.get(1).health == 250 && res(*f.g, t).outcome == KILN_GATE_APPLIED,
          "hold, release, write in one turn: the write applies after the release (250 APPLIED)");
    check(!has(report(*f.g), R"("mod":"a","ref":"creatureState[e:1.1].health","outcome":"released: drifted")"),
          "a hold released before it applied is not reported drifted");
}

// Same-turn writes of two mods journal as if one came after the other: the later one's revert puts back the earlier one's.
void test_review_same_turn_revert() {
    Fixture f;
    const KilnOwner a = f.mod("a"), b = f.mod("b");
    f.put(a, 0, 1, vi(150));
    f.put(b, 0, 1, vi(200));
    f.turn();
    check(f.cr.get(1).health == 200, "same turn: the later write wins (200)");
    f.core.revoke(b);
    f.turn();
    f.turn();
    check(f.cr.get(1).health == 150, "the later mod removed: the earlier mod's applied write comes back (150, was 100)");
    f.core.revoke(a);
    f.turn();
    f.turn();
    check(f.cr.get(1).health == 100, "then the earlier mod removed: the game's value (100)");
}

void test_saved_once_chain() {
    for (const bool restart : {false, true}) {
        Fixture f;
        const auto a = f.mod("older"), b = f.mod("newer");
        f.put(a, 0, 1, vi(150));
        f.turn();
        f.put(b, 0, 1, vi(200));
        f.turn();
        if (restart) {
            std::vector<kiln::gate::Record> saved;
            f.g->for_each_record(0, true, [&](const auto& r) { saved.push_back(r); });
            check(saved.size() == 2 && saved.front().mod == "older" && saved.back().mod == "newer",
                  "the save contains both ONCE rows in application order");
            f.g->world_stopping(0);
            f.g->world_started(0, 2);
            std::string why;
            for (const auto& r : saved) f.g->restore(r, &why);
            f.turn();
        }
        f.core.revoke(b);
        for (int i = 0; i < 4; ++i) f.turn();
        check(f.cr.get(1).health == 150, "removing the newer ONCE owner reveals the older write");
        f.core.revoke(a);
        for (int i = 0; i < 4; ++i) f.turn();
        check(f.cr.get(1).health == 100, "removing both ONCE owners restores the game value");
    }

    Fixture kept;
    const auto keep = kept.mod("keep"), revert = kept.mod("revert");
    kept.put(keep, 0, 1, vi(150), KILN_GATE_OP_SET, KILN_GATE_REMOVAL_KEEP);
    kept.turn();
    kept.put(revert, 0, 1, vi(200));
    kept.turn();
    std::vector<kiln::gate::Record> policy;
    kept.g->for_each_record(0, true, [&](const auto& r) { policy.push_back(r); });
    check(policy.size() == 2 && policy.front().removal == KILN_GATE_REMOVAL_KEEP,
          "the earlier ONCE row retains its KEEP policy");

    Fixture mixed;
    const auto first = mixed.mod("first"), temporary = mixed.mod("temporary"), last = mixed.mod("last");
    mixed.put(first, 0, 1, vi(150));
    mixed.turn();
    auto session = wr(mixed.cr.field(0), Creatures::key(1), vi(175));
    session.flags = KILN_GATE_SESSION;
    uint64_t ticket = 0;
    mixed.g->write(temporary, &session, &ticket);
    mixed.turn();
    mixed.put(last, 0, 1, vi(200));
    mixed.turn();
    std::vector<kiln::gate::Record> mixed_save;
    mixed.g->for_each_record(0, true, [&](const auto& r) { mixed_save.push_back(r); });
    check(mixed_save.size() == 1 && mixed_save.front().mod == "last" && mixed_save.front().base.i == 175,
          "a session-only write cannot bridge a saved undo chain");

    // A hold can cover both writes at save time. Its release exposes the top of the same undo chain.
    kept.hold(kept.mod("cover"), 0, 1, KILN_GATE_PIN, vi(250));
    kept.turn();
    policy.clear();
    kept.g->for_each_record(0, true, [&](const auto& r) { policy.push_back(r); });
    check(policy.size() == 3, "a covering PIN keeps the ONCE chain that its release will expose");

    Fixture removed;
    const auto older = removed.mod("older"), newer = removed.mod("newer");
    removed.put(older, 0, 1, vi(150));
    removed.turn();
    removed.put(newer, 0, 1, vi(200));
    removed.turn();
    std::vector<kiln::gate::Record> absent;
    removed.g->for_each_record(0, true, [&](const auto& r) { absent.push_back(r); });
    removed.g->world_stopping(0);
    removed.g->world_started(0, 2);
    for (const auto& r : absent) removed.g->remove_absent(r);
    removed.turn();
    check(removed.cr.get(1).health == 100, "two owners absent at load unwind their saved writes newest first");

    Fixture f;
    const auto a = f.mod("first"), b = f.mod("second");
    f.put(a, 0, 1, vi(150));
    f.turn();
    f.cr.set_health(1, 75);
    f.put(b, 0, 1, vi(200));
    f.turn();
    std::vector<kiln::gate::Record> saved;
    f.g->for_each_record(0, true, [&](const auto& r) { saved.push_back(r); });
    check(saved.size() == 1 && saved.front().mod == "second" && saved.front().base.i == 75,
          "a game change between ONCE writes breaks the saved undo chain");
}

// A rolled-back transaction leaves no trace: the published value, the journal, the notices and the counters are as before.
void test_review_txn_rollback() {
    Fixture f;
    const KilnOwner a = f.mod("a");
    struct Heard {
        std::map<uint64_t, int> n;
    } heard;
    KilnHandle sub = 0;
    f.g->subscribe(a, (1u << KILN_GATE_APPLIED) | (1u << KILN_GATE_REFUSED),
                   [](const KilnGateResult* r, KilnStr, void* u) { ++static_cast<Heard*>(u)->n[r->ticket]; }, &heard, &sub);
    const uint64_t applied0 = f.g->stats(0).applied;
    uint64_t txn = 0;
    f.g->txn_begin(a, &txn);
    KilnGateWrite x1 = wr(f.cr.field(0), Creatures::key(3), vi(333));
    x1.txn = txn;
    KilnGateWrite x2 = wr(f.cr.field(0), Creatures::key(4), vi(444));
    x2.txn = txn;
    uint64_t u1 = 0, u2 = 0, ut = 0;
    f.g->write(a, &x1, &u1);
    f.g->write(a, &x2, &u2);
    f.cr.refuse_key = 4;
    f.g->txn_commit(a, txn, &ut);
    f.turn();
    f.cr.refuse_key = 0;
    check(f.cr.get(3).health == 100 && res(*f.g, u1).outcome == KILN_GATE_REFUSED, "txn rolled back (100, REFUSED)");
    f.core.world_thread[0] = std::thread::id();
    KilnContentValue v{};
    const KilnGateKey k3 = Creatures::key(3);
    const KilnResult rc = f.g->read(a, f.cr.field(0), &k3, &v);
    f.core.world_thread[0] = std::this_thread::get_id();
    check(rc != KILN_OK || v.i == 100, "a rolled-back cell's published value is not the rolled-back write (read off-thread: " +
                                           std::to_string(rc == KILN_OK ? v.i : -1) + ")");
    check(!has(journal(*f.g, "creatureState[e:3.1].health"), "333"), "the journal has no row of the rolled-back write");
    check(heard.n[u1] == 1 && heard.n[u2] == 1 && heard.n[ut] == 1, "one notice per ticket of a rolled-back transaction (u1: " +
                                                                        std::to_string(heard.n[u1]) + ")");
    check(f.g->stats(0).applied == applied0, "a rolled-back transaction counts nothing applied");
    // the owner's removal later: nothing to revert, nothing reported drifted for the rolled-back cell
    f.core.revoke(a);
    f.turn();
    f.turn();
    check(!has(report(*f.g), R"("ref":"creatureState[e:3.1].health","outcome":"drifted")"), "no drifted row for a rolled-back cell");
}

void test_txn_world_stop() {
    Fixture f;
    f.core.side = KILN_SIDE_CLIENT;
    f.core.worlds[KILN_WORLD_CLIENT] = true;
    WorldState world;
    Camera camera;
    check(world.add(*f.g, f.svc) && camera.add(*f.g, f.svc), "txn stop: server and client fields registered");
    f.g->world_started(KILN_WORLD_SERVER, 1);
    f.g->world_started(KILN_WORLD_CLIENT, 1);
    const KilnOwner mod = f.mod("survives-world-stop");
    const KilnGateKey world_key{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0};
    KilnGateWrite server_write = wr(world.first, world_key, vf(120));
    KilnGateWrite client_write = wr(camera.first, world_key, vf(90));
    uint64_t server_ticket = 0, client_ticket = 0;
    check(f.g->txn_begin(mod, &server_write.txn) == KILN_OK &&
              f.g->write(mod, &server_write, &server_ticket) == KILN_OK &&
              res(*f.g, server_ticket).outcome == KILN_GATE_QUEUED,
          "txn stop: server write staged");
    check(f.g->txn_begin(mod, &client_write.txn) == KILN_OK &&
              f.g->write(mod, &client_write, &client_ticket) == KILN_OK &&
              res(*f.g, client_ticket).outcome == KILN_GATE_QUEUED,
          "txn stop: client write staged");

    f.g->world_stopping(KILN_WORLD_SERVER);
    world.time_of_day = 60;
    f.g->world_started(KILN_WORLD_SERVER, 2);
    uint64_t parent = 0;
    check(f.g->txn_commit(mod, server_write.txn, &parent) == KILN_ERR_NOT_FOUND,
          "txn stop: an open transaction from the previous world cannot commit");
    check(f.g->txn_commit(mod, client_write.txn, &parent) == KILN_OK,
          "txn stop: the other world's open transaction can still commit");
    f.turn(KILN_WORLD_SERVER);
    f.turn(KILN_WORLD_CLIENT);
    check(res(*f.g, server_ticket).outcome == KILN_GATE_DROPPED && world.time_of_day == 60,
          "txn stop: the prior world's member is dropped and the new world stays at 60");
    check(res(*f.g, client_ticket).outcome == KILN_GATE_APPLIED && camera.fov == 90,
          "txn stop: the other world's member applies normally");
}

// World-thread state is per world: a hosting client's client world stopping leaves the server world's after-programs holds.
void test_review_world_state_per_world() {
    Fixture p;
    p.core.side = KILN_SIDE_CLIENT;
    p.core.worlds[0] = p.core.worlds[2] = true;  // a hosting client: server and client worlds
    Creatures ecs;
    ecs.registry = "frameTest";
    ecs.hold_point = KILN_GATE_POINT_AFTER_PROGRAMS;
    ecs.add(*p.g, p.svc);
    ecs.spawn(1);
    const KilnOwner a = p.mod("a");
    KilnGateHold eh = hd(ecs.field(0), Creatures::key(1), KILN_GATE_MIN, vi(300));
    KilnHandle h = 0;
    p.g->hold(a, &eh, &h, nullptr);
    p.turn(KILN_WORLD_SERVER);
    check(ecs.get(1).health == 300, "server AFTER_PROGRAMS hold armed");
    p.g->world_stopping(KILN_WORLD_CLIENT);
    ecs.set_health(1, 50);
    p.g->run_holds(ecs.kind_id, p.step);
    check(ecs.get(1).health == 300, "the client world stopping leaves the server world's after-programs holds (300, was 50)");
}

// Nothing grows without bound: cells of writes that left no record, published values of a stopped world.
void test_review_cells_published_bounded() {
    Fixture f;
    const KilnOwner a = f.mod("a");
    for (uint64_t e = 100; e < 200; ++e) f.put(a, 0, e, vi(5));  // no such entities: DROPPED (stale key)
    for (uint64_t e = 1; e <= 8; ++e) f.put(a, 0, e, vi(20000 - 1), KILN_GATE_OP_ADD);  // refused at the turn (range)
    f.turn();
    check(f.g->stats(0).cells == 0, "writes that left no journal record keep no cell (" + std::to_string(f.g->stats(0).cells) + " cells)");
    // a stopped world's published values are not the next world's
    f.put(a, 0, 1, vi(300));
    f.turn();
    f.g->world_stopping(KILN_WORLD_SERVER);
    f.g->world_started(KILN_WORLD_SERVER, 2);
    f.core.world_thread[0] = std::thread::id();
    KilnContentValue v{};
    const KilnGateKey k1 = Creatures::key(1);
    const KilnResult rc = f.g->read(a, f.cr.field(0), &k1, &v);
    f.core.world_thread[0] = std::this_thread::get_id();
    check(rc == KILN_ERR_WRONG_THREAD, "after a world stop an off-thread read has no published value of the old world (rc " +
                                           std::to_string(rc) + ")");
}

// Transactions are bounded: writes per transaction (one turn's per-owner bound) and open transactions per owner.
void test_review_txn_bounded() {
    for (bool world_bound : {false, true}) {
        kiln::gate::Config cfg;
        cfg.per_owner_turn = world_bound ? 4 : 1;
        cfg.per_world_queue = world_bound ? 1 : 4;
        Fixture q(cfg);
        const KilnOwner first = q.mod("first"), second = world_bound ? q.mod("second") : first;
        auto stage = [&](KilnOwner owner, int entity) {
            KilnGateWrite w = wr(q.cr.field(0), Creatures::key(entity), vi(80));
            uint64_t t = 0;
            q.g->txn_begin(owner, &w.txn);
            q.g->write(owner, &w, &t);
            return w.txn;
        };
        const uint64_t one = stage(first, 1), two = stage(second, 2);
        uint64_t ticket = 0;
        check(q.g->txn_commit(first, one, &ticket) == KILN_OK &&
              q.g->txn_commit(second, two, &ticket) == KILN_ERR_BUFFER_TOO_SMALL && ticket == 0,
              "txn: the second batch observes the configured queue bound");
        q.turn();
        check(q.cr.get(2).health == 100 && q.g->txn_commit(second, two, &ticket) == KILN_OK,
              "txn: admission refusal preserves the batch for retry");
        q.turn();
        check(q.cr.get(2).health == 80, "txn: retried batch runs");
    }
    kiln::gate::Config pair_cfg;
    pair_cfg.per_owner_turn = 2;
    pair_cfg.per_world_queue = 2;
    Fixture pair(pair_cfg);
    const KilnOwner owner = pair.mod("pair");
    uint64_t batch = 0, ticket = 0;
    pair.g->txn_begin(owner, &batch);
    for (int entity : {1, 2}) {
        KilnGateWrite w = wr(pair.cr.field(0), Creatures::key(entity), vi(80));
        w.txn = batch;
        pair.g->write(owner, &w, &ticket);
    }
    pair.g->txn_commit(owner, batch, &ticket);
    check(pair.g->stats(0).queued == 2 && !pair.put(owner, 0, 3, vi(90)),
          "txn: both members count against admission of ordinary writes");
    pair.turn();
    check(pair.g->stats(0).queued == 0 && pair.put(owner, 0, 3, vi(90)), "txn: the turn releases both slots");
    kiln::gate::Config c;
    c.per_owner_turn = 3;
    Fixture f(c);
    const KilnOwner a = f.mod("a");
    uint64_t txn = 0;
    f.g->txn_begin(a, &txn);
    int ok = 0, full = 0;
    for (int i = 0; i < 5; ++i) {
        KilnGateWrite w = wr(f.cr.field(0), Creatures::key(1 + static_cast<uint64_t>(i)), vi(i + 1));
        w.txn = txn;
        uint64_t t = 0;
        const KilnResult rc = f.g->write(a, &w, &t);
        ok += rc == KILN_OK;
        full += rc == KILN_ERR_BUFFER_TOO_SMALL;
    }
    check(ok == 3 && full == 2, "a transaction takes at most one turn's per-owner bound of writes (3 of 5)");
    uint64_t t2 = 0, t3 = 0;
    int open = 1;
    while (open < 1000 && f.g->txn_begin(a, &t2) == KILN_OK) ++open;
    check(open < 1000, "open transactions per owner are bounded (" + std::to_string(open) + " open)");
    f.g->txn_abort(a, t2);
    check(f.g->txn_begin(a, &t3) == KILN_OK, "an aborted transaction frees its place");
}

// A PENDING result its binder never completes does not stay forever: UNCERTAIN after the results' keep time.
void test_review_pending_timeout() {
    kiln::gate::Config c;
    c.result_keep_us = 1000;
    Fixture f(c);
    f.cr.pending = true;
    const KilnOwner a = f.mod("a");
    const uint64_t t = f.put(a, 0, 1, vi(55));
    f.turn();
    check(res(*f.g, t).outcome == KILN_GATE_PENDING, "PENDING");
    f.core.clock += 5000;
    f.turn();
    f.turn();
    const KilnGateResult r = res(*f.g, t);
    check(r.outcome == KILN_GATE_UNCERTAIN && has(r.reason, "gate:"), "a PENDING never completed: UNCERTAIN after the keep time (outcome " +
                                                                          std::to_string(r.outcome) + ")");
}

// The hold handles of Restore entries that never ran are forgotten (the hold counts per mod stay right).
void test_review_restore_handles() {
    kiln::gate::Config c;
    c.holds_per_owner = 1;
    Fixture f(c);
    kiln::gate::Record rh;
    rh.world_kind = 0, rh.field = f.cr.field(1), rh.key = Creatures::key(1), rh.registry = "creatureState", rh.field_name = "stamina";
    rh.mod = "keep", rh.generation = 1, rh.hold = true, rh.hold_kind = KILN_GATE_MIN, rh.lo = vf(80), rh.base = vf(50);
    std::string why;
    f.g->restore(rh, &why);
    f.g->world_stopping(KILN_WORLD_SERVER);  // the world stops before its first turn
    f.g->world_started(KILN_WORLD_SERVER, 2);
    const KilnOwner k = f.mod("keep");
    check(f.hold(k, 1, 2, KILN_GATE_MIN, vf(1)) != 0, "a dropped Restore entry does not count against the mod's hold limit");
}

void test_late_saved_pin() {
    kiln::gate::Config cfg;
    cfg.holds_per_owner = 1;
    Fixture f(cfg);
    const auto a = f.mod("pin");
    f.hold(a, 0, 1, KILN_GATE_PIN, vi(50));
    f.turn();
    kiln::gate::Record saved;
    f.g->for_each_record(0, true, [&](const auto& r) { saved = r; });
    f.g->world_stopping(0);
    f.g->world_started(0, 2);
    const auto current = f.hold(a, 0, 1, KILN_GATE_PIN, vi(80));
    f.turn();
    std::string why;
    f.g->restore(saved, &why);
    std::vector<kiln::gate::Record> staging;
    f.g->for_each_record(0, true, [&](const auto& r) { staging.push_back(r); });
    check(staging.size() == 1 && staging.front().lo.i == 80, "staging a late match keeps only the current PIN");
    f.turn();
    check(f.g->stats(0).holds == 1 && f.cr.get(1).health == 80, "a late saved PIN yields to the current hold");
    f.g->release(a, current, KILN_GATE_REMOVAL_REVERT);
    f.turn();
    check(f.g->stats(0).holds == 0, "releasing the current handle leaves no saved PIN behind");
    check(f.hold(a, 0, 2, KILN_GATE_PIN, vi(80)) != 0, "a superseded restore frees its hold slot");
}

// The notice list of a world that never turns in this process is bounded (a joined client's refused server holds).
void test_review_notices_bounded() {
    kiln::gate::Config c;
    c.per_world_queue = 64;
    Fixture f(c);
    f.core.side = KILN_SIDE_CLIENT;
    f.core.worlds[0] = false;
    f.core.worlds[2] = true;
    const KilnOwner a = f.mod("a");
    for (int i = 0; i < 200; ++i) {
        KilnGateHold h = hd(f.cr.field(1), Creatures::key(1), KILN_GATE_PIN, vf(1));
        KilnHandle out = 0;
        uint64_t t = 0;
        f.g->hold(a, &h, &out, &t);
    }
    f.turn(KILN_WORLD_CLIENT);
    check(f.g->stats(0).notices <= 64 && f.g->stats(2).notices <= 64, "notices waiting for a world that never turns stay bounded (" +
                                                                            std::to_string(f.g->stats(0).notices) + ")");
}

// D11 for lists: a list write reverts with its owner through the binder (or is kept, and said so).
void test_review_list_removal() {
    Fixture f;
    const KilnOwner a = f.mod("a"), k = f.mod("k");
    KilnGateWrite lw = wr(f.cr.field(5), Creatures::key(2), KilnContentValue{});
    lw.json = ks(R"(["haste"])");
    uint64_t t = 0;
    f.g->write(a, &lw, &t);
    KilnGateWrite kw = wr(f.cr.field(5), Creatures::key(3), KilnContentValue{});
    kw.json = ks(R"(["regen"])");
    kw.removal = KILN_GATE_REMOVAL_KEEP;
    f.g->write(k, &kw, &t);
    f.turn();
    f.core.revoke(a);
    f.core.revoke(k);
    f.turn();
    f.turn();
    const std::string rep = report(*f.g);
    check(f.cr.get(2).buffs == "[]" && has(rep, R"("mod":"a","ref":"creatureState[e:2.1].buffs","outcome":"reverted")"),
          "a list write reverts with its owner through the binder (D11), reported reverted");
    check(f.cr.get(3).buffs == R"(["regen"])" && has(rep, R"("mod":"k","ref":"creatureState[e:3.1].buffs","outcome":"kept")"),
          "a list write marked keep stays, reported kept");
    // a binder that cannot revert a list: kept, and the report says why
    Fixture g;
    const KilnOwner b = g.mod("b");
    KilnGateWrite bw = wr(g.cr.field(5), Creatures::key(4), KilnContentValue{});
    bw.json = ks(R"(["slow"])");
    g.g->write(b, &bw, &t);
    g.turn();
    g.cr.refuse_writes = true;
    g.core.revoke(b);
    g.turn();
    g.turn();
    check(g.cr.get(4).buffs == R"(["slow"])" && has(report(*g.g), R"("mod":"b","ref":"creatureState[e:4.1].buffs","outcome":"kept: )"),
          "a list the binder cannot revert: kept, the report says why");
}

// A saved hold row carries what its removal puts back: the value beneath the holds (G1b's remove_absent reverts to it).
void test_review_saved_hold_base() {
    Fixture f;
    const KilnOwner a = f.mod("a"), b = f.mod("b");
    f.hold(a, 0, 1, KILN_GATE_MAX, KilnContentValue{}, vi(500));  // never clamps
    f.turn();
    f.put(b, 0, 1, vi(300));
    f.turn();
    f.hold(a, 0, 2, KILN_GATE_MIN, vi(150));  // clamps the game's 40
    f.turn();
    f.cr.set_health(2, 40);
    f.turn();
    int64_t base1 = -1, base2 = -1;
    f.g->for_each_record(KILN_WORLD_SERVER, true, [&](const kiln::gate::Record& r) {
        if (r.hold && r.key.a == 1) base1 = r.base.i;
        if (r.hold && r.key.a == 2) base2 = r.base.i;
    });
    check(base1 == 300, "a saved hold that changed nothing: its base is the field as it is (300, was 100)");
    check(base2 == 40, "a saved hold that clamps: its base is the value beneath it (the game's 40, was 100)");
}

void test_restored_hold_base() {
    for (const int health_at_load : {150, 87}) {
        Fixture f;
        const KilnOwner a = f.mod("pin");
        f.hold(a, 0, 1, KILN_GATE_PIN, vi(150));
        f.turn();
        kiln::gate::Record saved;
        f.g->for_each_record(0, true, [&](const auto& r) { saved = r; });
        f.g->world_stopping(0);
        f.g->world_started(0, 2);
        f.cr.set_health(1, health_at_load);
        std::string why;
        f.g->restore(saved, &why);
        f.turn();
        const int expected = health_at_load == 150 ? 100 : health_at_load;
        kiln::gate::Record again;
        f.g->for_each_record(0, true, [&](const auto& r) { again = r; });
        check(again.base.i == expected && again.last.i == 150, "restored PIN saves its underlying " + std::to_string(expected));
        f.core.revoke(a);
        for (int i = 0; i < 4; ++i) f.turn();
        check(f.cr.get(1).health == expected, "removing the restored PIN returns to " + std::to_string(expected));
    }
}

// G5b: report_json "loaders": the hosted loaders' packages from bind_foreign (by loader, live sub-owners only, own code best
// effort for native-code loaders), and a loader installed beside Kiln (note_loader) as an outside, best-effort row
void test_g5b_loaders() {
    Fixture f;
    const KilnOwner emf = f.core.make("plugin:kiln-emf"), set = f.core.make("plugin:kiln-set");
    KilnOwner a = 0, b = 0, c = 0, again = 0;
    auto bind = [&](KilnOwner host, const char* l, const char* p, KilnOwner* out) {
        return f.g->bind_foreign(host, KilnStr{l, std::strlen(l)}, KilnStr{p, std::strlen(p)}, out);
    };
    check(bind(emf, "emf", "big_stacks", &a) == KILN_OK && bind(emf, "emf", "Herald", &b) == KILN_OK && bind(set, "set", "MyHeal", &c) == KILN_OK &&
              bind(emf, "emf", "BIG_STACKS", &again) == KILN_OK && again == a,
          "bind_foreign: sub-owners per package, one per name in any case");
    kiln::gate::Gate::note_loader("shroudlink", "shroudlink_client.dll: installed beside Kiln");
    std::string r = report(*f.g);
    check(has(r, R"("loaders":[{"loader":"emf","how":"hosted","ownCode":"bestEffort","packages":["emf:big_stacks","emf:herald"]})"),
          "loaders: EMF hosted, its packages, their own native code best effort: " + r.substr(r.find("\"loaders\""), 300));
    check(has(r, R"({"loader":"set","how":"hosted","ownCode":"host","packages":["set:myheal"]})"), "loaders: SET's scripts go through Kiln's host");
    check(has(r, R"({"loader":"shroudlink","how":"outside","bestEffort":true,"detail":"shroudlink_client.dll: installed beside Kiln"})"),
          "loaders: a loader installed beside Kiln, best effort");
    // hosted_state: kiln-emf binds every installed EMF package before a world loads, so the packages it bound are there and
    // any other emf:<pkg> was uninstalled (its saved rows revert at load); other loaders cannot say
    using kiln::gate::ModState;
    check(f.g->hosted_state("emf:big_stacks") == ModState::Loaded && f.g->hosted_state("EMF:Herald") == ModState::Loaded &&
              f.g->hosted_state("emf:gone") == ModState::Absent,
          "hosted_state: a bound EMF package is loaded, one kiln-emf did not bind is absent");
    check(!f.g->hosted_state("set:myheal") && !f.g->hosted_state("shroudtopia:x") && !f.g->hosted_state("hello") &&
              !f.g->hosted_state(":x"),
          "hosted_state: other loaders and plain mods: unknown");
    f.core.revoke(emf);
    f.turn();
    check(!f.g->hosted_state("emf:gone") && !f.g->hosted_state("emf:big_stacks"), "hosted_state: no live EMF host: unknown");
    r = report(*f.g);
    check(!has(r, "emf:big_stacks\"]") && !has(r, R"("loader":"emf")") && has(r, R"("loader":"set")"), "a revoked host's packages leave the list");
}

// INT3 (core leftover a, D11): a mod removed mid-session while its value sits on an AWAY key (a character not in game) is
// reverted when the key is back, compare-before-write, never "dropped"; it is saved meanwhile; a key that names nothing by
// then is dropped
void test_int3_away_removal() {
    Fixture f;
    auto row = [&](const std::string& mod, uint64_t e, const std::string& outcome) {
        return has(report(*f.g), R"("mod":")" + mod + R"(","ref":"creatureState[e:)" + std::to_string(e) + R"(.1].health","outcome":")" + outcome);
    };
    // a ONCE
    const KilnOwner a = f.mod("a");
    f.put(a, 0, 1, vi(300));
    f.turn();
    f.cr.away.insert(1);  // the character leaves
    f.core.revoke(a);
    for (int i = 0; i < 4; ++i) f.turn();  // revoke noted, the grace, its end
    check(!row("a", 1, "dropped"), "D11: a ONCE of a mod removed while its key is away is not dropped");
    check(row("a", 1, "pending"), "D11: it is reported pending (reverted when the key is back)");
    bool saved = false;
    f.g->for_each_record(KILN_WORLD_SERVER, true, [&](const kiln::gate::Record& r) { saved = saved || (r.mod == "a" && !r.hold); });
    check(saved, "D11: while it waits it is in the save (a removal at the next load reverts it)");
    f.cr.away.erase(1);  // back
    for (int i = 0; i < 40; ++i) f.turn();
    check(f.cr.get(1).health == 100 && row("a", 1, "reverted"), "D11: reverted when the key is back (300 -> 100), reported reverted");
    // a hold, the last one of its field
    const KilnOwner h = f.mod("h");
    f.hold(h, 0, 2, KILN_GATE_MIN, vi(900));
    f.turn();
    check(f.cr.get(2).health == 900, "a min hold applies (100 -> 900)");
    f.cr.away.insert(2);
    f.core.revoke(h);
    for (int i = 0; i < 4; ++i) f.turn();
    check(!has(report(*f.g), R"(creatureState[e:2.1].health","outcome":"removed: dropped)") && f.cr.get(2).health == 900,
          "D11: a hold removed while its key is away is not dropped");
    f.cr.away.erase(2);
    for (int i = 0; i < 40; ++i) f.turn();
    check(f.cr.get(2).health == 100, "D11: the value beneath the hold comes back when the key is back (900 -> 100)");
    // the thing is gone by then: dropped
    const KilnOwner g = f.mod("g");
    f.put(g, 0, 3, vi(333));
    f.turn();
    f.cr.away.insert(3);
    f.core.revoke(g);
    for (int i = 0; i < 4; ++i) f.turn();
    f.cr.away.erase(3);
    f.cr.spawn(3, 2);  // another thing under the id: the key names nothing now
    for (int i = 0; i < 40; ++i) f.turn();
    check(row("g", 3, "dropped"), "D11: a key that names nothing when it is looked at again: dropped");
    // a removal that keeps: kept at once, away or not
    const KilnOwner k = f.mod("k");
    f.put(k, 0, 4, vi(444), KILN_GATE_OP_SET, KILN_GATE_REMOVAL_KEEP);
    f.turn();
    f.cr.away.insert(4);
    f.core.revoke(k);
    for (int i = 0; i < 4; ++i) f.turn();
    check(row("k", 4, "kept"), "D11: KEEP needs no key: kept at once");
    f.cr.away.erase(4);
    // the mod comes back before the key does: its value is its own again, never reverted
    const KilnOwner m = f.mod("m");
    f.put(m, 0, 5, vi(555));
    f.turn();
    f.cr.away.insert(5);
    f.core.revoke(m);
    for (int i = 0; i < 4; ++i) f.turn();
    const KilnOwner m2 = f.mod("m");
    f.put(m2, 1, 6, vf(2.5));  // its new instance calls the Gate (the Gate knows a live owner of "m")
    for (int i = 0; i < 40; ++i) f.turn();
    f.cr.away.erase(5);
    for (int i = 0; i < 40; ++i) f.turn();
    check(f.cr.get(5).health == 555 && !row("m", 5, "reverted"), "D11: the same mod back before its key: its value stays (its own again)");
}

// INT3 (core leftover b): a write its binder finishes later (PENDING), of which the game keeps another value (CLAMPED, its own
// bounds): complete() puts the kept value into the cell, so a hold neither counts a game change nor sends its value again at
// every check, and a ONCE's removal compares against the value the field holds (reverted, never drifted)
void test_int3_complete_kept() {
    Fixture f;
    f.cr.pending = true;
    f.cr.health_keep_max = 400;
    const KilnOwner a = f.mod("a");
    uint64_t ht = 0;
    f.hold(a, 0, 1, KILN_GATE_PIN, vi(500), KilnContentValue{}, 0, 0, &ht);
    f.turn();
    check(f.cr.get(1).health == 400 && res(*f.g, ht).outcome == KILN_GATE_PENDING, "a pin of 500 the game keeps at 400: PENDING");
    KilnGateResult done{};
    done.size = sizeof done;
    done.outcome = KILN_GATE_CLAMPED;
    done.after = vi(400);
    check(f.g->complete(ht, &done) == KILN_OK && res(*f.g, ht).outcome == KILN_GATE_CLAMPED, "complete(): CLAMPED with the kept 400");
    const size_t sends = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE);
    const auto st0 = f.g->stats(KILN_WORLD_SERVER);
    for (int i = 0; i < 6; ++i) f.turn();
    const auto st1 = f.g->stats(KILN_WORLD_SERVER);
    check(st1.hold_checks > st0.hold_checks, "the hold is checked at every turn");
    check(st1.game_changes == st0.game_changes, "the kept value is no game change (" + std::to_string(st1.game_changes - st0.game_changes) + " counted)");
    check(f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE) == sends,
          "the hold's value is not sent again while the game keeps 400 (" +
              std::to_string(f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE) - sends) + " sends)");
    // the game changes it: a real change, the hold applies again (and the game keeps 400 again)
    f.cr.set_health(1, 50);
    f.turn();
    const auto st2 = f.g->stats(KILN_WORLD_SERVER);
    check(st2.game_changes == st1.game_changes + 1 && f.cr.get(1).health == 400, "a real change: counted once, the pin applies again");
    for (int i = 0; i < 6; ++i) f.turn();
    check(f.g->stats(KILN_WORLD_SERVER).game_changes == st2.game_changes, "...and the kept value after it is no change either");
    // a ONCE the game kept another value of: its removal reverts it
    const KilnOwner b = f.mod("b");
    const uint64_t t = f.put(b, 0, 2, vi(450));
    f.turn();
    check(res(*f.g, t).outcome == KILN_GATE_PENDING && f.cr.get(2).health == 400, "a ONCE of 450 kept at 400: PENDING");
    check(f.g->complete(t, &done) == KILN_OK, "complete(): CLAMPED 400");
    f.turn();
    f.cr.pending = false;
    f.core.revoke(b);
    f.turn();
    f.turn();
    check(f.cr.get(2).health == 100 && has(report(*f.g), R"("mod":"b","ref":"creatureState[e:2.1].health","outcome":"reverted")"),
          "the ONCE's removal compares against the kept 400: reverted (100), not drifted");
}

// review of INT3a: the value the game keeps for a pin (CLAMPED) is not sent again at every check, but it is asked again now
// and then: a bound the game raises later (a level cap, a durability maximum) lets the pin through without the field changing
// first (the kept value was remembered forever: a pin of 500 kept at 400 stayed 400 after the bound went to 1000)
void test_review_int3a_kept_bound_rises() {
    Fixture f;
    f.cr.health_keep_max = 400;
    const KilnOwner a = f.mod("a");
    uint64_t ht = 0;
    f.hold(a, 0, 3, KILN_GATE_PIN, vi(500), KilnContentValue{}, 0, 0, &ht);
    f.turn();
    check(f.cr.get(3).health == 400 && res(*f.g, ht).outcome == KILN_GATE_CLAMPED, "a pin of 500 the game keeps at 400: CLAMPED");
    const size_t sends = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE);
    for (int i = 0; i < 6; ++i) f.turn();
    check(f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE) == sends, "not sent again at every check while kept at 400");
    f.cr.health_keep_max = 1000;  // the game's bound rises; the field itself stays at 400
    const auto st0 = f.g->stats(KILN_WORLD_SERVER);
    for (int i = 0; i < 200 && f.cr.get(3).health != 500; ++i) f.turn();
    check(f.cr.get(3).health == 500, "the pin reaches 500 once the game takes it (health " + std::to_string(f.cr.get(3).health) + ")");
    check(f.g->stats(KILN_WORLD_SERVER).game_changes == st0.game_changes, "asking again is no game change");
    // while the game keeps clamping, the asks stay rare: at most a few in 200 checks, never one per check
    f.cr.health_keep_max = 300;
    f.cr.set_health(3, 300);
    f.turn();
    const size_t s1 = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE);
    for (int i = 0; i < 200; ++i) f.turn();
    const size_t asked = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE) - s1;
    check(f.cr.get(3).health == 300 && asked >= 1 && asked <= 8, "kept at 300: asked again " + std::to_string(asked) + " times in 200 checks");
}

// ... and with a binder that answers PENDING (an ECS tracked write: a durability), whose ask again is answered by no CLAMPED:
// the ask again starts the next 64 steps too, so the hold does not go back to sending its value at every check
void test_review_int3a_kept_pending_retry() {
    Fixture f;
    f.cr.pending = true;
    f.cr.health_keep_max = 400;
    const KilnOwner a = f.mod("a");
    uint64_t ht = 0;
    f.hold(a, 0, 4, KILN_GATE_PIN, vi(500), KilnContentValue{}, 0, 0, &ht);
    f.turn();
    KilnGateResult done{};
    done.size = sizeof done;
    done.outcome = KILN_GATE_CLAMPED;
    done.after = vi(400);
    check(f.g->complete(ht, &done) == KILN_OK && f.cr.get(4).health == 400, "a pin of 500 kept at 400 (PENDING, then complete: CLAMPED)");
    const size_t s0 = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE);
    const auto st0 = f.g->stats(KILN_WORLD_SERVER);
    for (int i = 0; i < 300; ++i) f.turn();
    const size_t asked = f.cr.count(KILN_GATE_BIND_HOLD) + f.cr.count(KILN_GATE_BIND_ONCE) - s0;
    check(asked >= 1 && asked <= 8, "a PENDING binder keeping 400: asked again " + std::to_string(asked) + " times in 300 checks, not at every check");
    check(f.g->stats(KILN_WORLD_SERVER).game_changes == st0.game_changes, "no game change counted for the kept value");
    f.cr.health_keep_max = 1000;
    for (int i = 0; i < 200 && f.cr.get(4).health != 500; ++i) f.turn();
    check(f.cr.get(4).health == 500, "the bound rises: the pin reaches 500 (health " + std::to_string(f.cr.get(4).health) + ")");
}

// INT3: a client world's action asked while no client world runs (the main menu) is refused at once with gate:no_world,
// never queued for the next world (it ran there, in another session: review-gate-g15's seam)
void test_int3_menu_actions() {
    Fixture f;
    f.core.side = KILN_SIDE_CLIENT;
    f.core.worlds[KILN_WORLD_SERVER] = false;
    f.core.worlds[KILN_WORLD_CLIENT] = false;  // the main menu
    Creatures local;
    local.registry = "localThings";
    local.world_kind = KILN_WORLD_CLIENT, local.side = KILN_SIDE_CLIENT;
    check(local.add(*f.g, f.svc), "a client kind with an action registers");
    for (uint64_t i = 1; i <= 2; ++i) local.spawn(i);
    const KilnOwner a = f.mod("a");
    KilnGateWrite aw = wr(local.field(6), Creatures::key(1), vi(0), KILN_GATE_OP_SET, KILN_GATE_ACTION);
    uint64_t t = 0;
    check(f.g->write(a, &aw, &t) == KILN_OK && res(*f.g, t).outcome == KILN_GATE_REFUSED && has(res(*f.g, t).reason, "gate:no_world"),
          "an action in the main menu: REFUSED gate:no_world (" + std::string(res(*f.g, t).reason) + ")");
    f.core.worlds[KILN_WORLD_CLIENT] = true;  // a world starts
    f.turn(KILN_WORLD_CLIENT);
    check(local.get(1).health == 100, "the next world runs no action asked in the menu");
    uint64_t t2 = 0;
    f.g->write(a, &aw, &t2);
    f.turn(KILN_WORLD_CLIENT);
    check(res(*f.g, t2).outcome == KILN_GATE_APPLIED && local.get(1).health == 110, "in a world the action runs at its turn");
}

}  // namespace

int main() {
    test_review_unflagged_journal_budget();
    test_set_only_admission();
    test_owned_effect_equal_apply();
    test_owned_effect_release_and_revert();
    test_owned_effect_claims_and_reload();
    test_owned_effect_completion_receipts();
    test_review_owned_effect_transaction_pending();
    test_review_owned_effect_failed_revisions();
    test_owned_effect_hold_base_follows_game();
    test_owned_effect_world_end();
    test_review_int3a_kept_bound_rises();
    test_review_int3a_kept_pending_retry();
    test_int3_menu_actions();
    test_int3_away_removal();
    test_int3_complete_kept();
    test_g5b_loaders();
    test_review_hold_value_beneath();
    test_review_release_fifo();
    test_review_same_turn_revert();
    test_saved_once_chain();
    test_review_txn_rollback();
    test_txn_world_stop();
    test_review_world_state_per_world();
    test_review_cells_published_bounded();
    test_review_txn_bounded();
    test_review_pending_timeout();
    test_review_restore_handles();
    test_late_saved_pin();
    test_review_notices_bounded();
    test_review_list_removal();
    test_review_saved_hold_base();
    test_restored_hold_base();
    test_order_generations();
    test_refusals();
    test_binder_owner_revoked();
    test_resolve();
    test_ticketed_hold_limit_release();
    test_holds_composition();
    test_cadences();
    test_budget_round_robin();
    test_journal_bounds();
    test_same_turn_removal_policy();
    test_removal();
    test_reload_grace();
    test_quiet_replacement();
    test_txn_unexpected_pending_completion();
    test_txn();
    test_txn_abort_notice_after_result_eviction();
    test_threads();
    test_sides();
    test_foreign_layered_actions_events();
    test_notice_worker_report();
    test_pending_notices_lists();
    test_session_once_save();
    test_persistence_seams();
    test_report_json_and_misc();
    return finish("gate_core_test");
}
