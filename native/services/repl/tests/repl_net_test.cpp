// SPDX-License-Identifier: MIT
// kiln.repl.net host tests (no game; clang-cl, run under plain Wine by tests/run.sh, so SEH is the real thing): the
// layout of kiln.repl.net's records; the item remap over a component's sites (game ids and 0 stay, a mapped Kiln-only id
// becomes its look-alike, anything else becomes 0 with the rest of its slot, arrays by stride, never past the component);
// the list-1 mask test
// of the snapshot hook (versioned components, a malformed list); a filter call under its own guard (a forced access
// violation and a filter that says it failed both count as a failure, a normal one does not).
#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../snapcore.h"
#include "services/kiln_repl.h"

namespace {

int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL %s\n", what);
    }
}
#define CHECK(x) check((x), #x)

uint32_t u32(const std::vector<uint8_t>& d, size_t off) {
    uint32_t v;
    std::memcpy(&v, d.data() + off, 4);
    return v;
}
void put(std::vector<uint8_t>& d, size_t off, uint32_t v) { std::memcpy(d.data() + off, &v, 4); }

void abi() {
    static_assert(offsetof(KilnReplNetApi, capabilities) == 8 && offsetof(KilnReplNetApi, remove) == 16 &&
                  offsetof(KilnReplNetApi, track) == 24 && offsetof(KilnReplNetApi, filter_add) == 40 &&
                  offsetof(KilnReplNetApi, touch) == 56 && offsetof(KilnReplNetApi, remap_set) == 64 &&
                  offsetof(KilnReplNetApi, message_hook) == 88 && offsetof(KilnReplNetApi, schema_find) == 104 &&
                  offsetof(KilnReplNetApi, schema_encode) == 128 && offsetof(KilnReplNetApi, peers) == 136);
    static_assert(offsetof(KilnReplFilterCtx, entity) == 12 && offsetof(KilnReplFilterCtx, component_hash) == 20 &&
                  offsetof(KilnReplFilterCtx, failed) == 32);
    static_assert(offsetof(KilnReplItemSite, offset) == 4 && offsetof(KilnReplItemSite, stride) == 8 &&
                  offsetof(KilnReplItemSite, clear) == 10);
    CHECK(KILN_REPL_NET_CAP_FILTER == 4 && KILN_REPL_NET_CAP_REMAP == 16 && KILN_REPL_TRACK_GAP == 5);
}

void remap() {
    // a 40-byte component: one id at 0, an array of 3 ids at 8 (stride 8), one id at 36
    const repl::RemapSite sites[] = {{0, 1, 0}, {8, 3, 8}, {36, 1, 0}};
    const uint32_t game[] = {100, 200, 300};                   // sorted
    const KilnReplItemMap map[] = {{5000, 200}, {6000, 0}, {7000, 999}};  // sorted; 999 is not a game item
    std::vector<uint8_t> d(40, 0xee);
    put(d, 0, 5000);   // mapped -> 200
    put(d, 8, 100);    // game id stays
    put(d, 16, 6000);  // mapped to 0 (no look-alike) -> 0
    put(d, 24, 0);     // empty stays
    put(d, 36, 8000);  // neither a game item nor mapped -> 0 (fails closed)
    put(d, 4, 5000);   // not a site: untouched
    uint64_t remapped = 0, zeroed = 0;
    repl::remap_ids(sites, 3, game, 3, map, 3, d.data(), 40, &remapped, &zeroed);
    CHECK(u32(d, 0) == 200);
    CHECK(u32(d, 8) == 100);
    CHECK(u32(d, 16) == 0);
    CHECK(u32(d, 24) == 0);
    CHECK(u32(d, 36) == 0);
    CHECK(u32(d, 4) == 5000);
    CHECK(remapped == 1 && zeroed == 2);
    // a look-alike that is not a game item is not trusted: 0
    put(d, 0, 7000);
    remapped = zeroed = 0;
    repl::remap_ids(sites, 1, game, 3, map, 3, d.data(), 40, &remapped, &zeroed);
    CHECK(u32(d, 0) == 0 && zeroed == 1 && remapped == 0);
    // never past the component: a site array that would run out of a 20-byte component stops at its end
    std::vector<uint8_t> small(20, 0);
    put(small, 8, 8000);
    put(small, 16, 8000);
    remapped = zeroed = 0;
    repl::remap_ids(sites + 1, 1, game, 3, map, 3, small.data(), 20, &remapped, &zeroed);
    CHECK(u32(small, 8) == 0 && u32(small, 16) == 0 && zeroed == 2);
    // zero_ids: every site of the component, nothing else
    std::vector<uint8_t> z(40, 0x11);
    repl::zero_ids(sites, 3, z.data(), 40);
    CHECK(u32(z, 0) == 0 && u32(z, 8) == 0 && u32(z, 16) == 0 && u32(z, 24) == 0 && u32(z, 36) == 0);
    CHECK(u32(z, 4) == 0x11111111u && u32(z, 12) == 0x11111111u);
}

// The item remap's slots (the 12-06 client crash: an id the remap turned into 0 kept its slot's count and item entity, and
// the game's armour step read that item's perks from a null ItemInfo): a site's clear, the bytes from the id to the end of
// its slot struct, goes to 0 with an id that becomes 0, so the game reads an empty slot. A look-alike or a game id leaves
// the slot as it is; never past the component.
void remap_slots() {
    // keen::ecs::Inventory: 8 x keen::ItemStack {ItemId id; ItemData {u32 count; EntityId pide}} (96 bytes)
    const repl::RemapSite inv[] = {{0, 8, 12, 12}};
    const uint32_t game[] = {100, 200};                        // sorted
    const KilnReplItemMap map[] = {{5000, 200}, {6000, 0}};    // sorted
    std::vector<uint8_t> d(100, 0);                            // 96 bytes and 4 the remap must never touch
    const auto stack = [&](int i, uint32_t id, uint32_t count, uint32_t pide) {
        put(d, i * 12, id);
        put(d, i * 12 + 4, count);
        put(d, i * 12 + 8, pide);
    };
    const auto is = [&](int i, uint32_t id, uint32_t count, uint32_t pide) {
        return u32(d, i * 12) == id && u32(d, i * 12 + 4) == count && u32(d, i * 12 + 8) == pide;
    };
    stack(0, 100, 5, 0);      // a game item: stays
    stack(1, 5000, 1, 7001);  // a look-alike: the id changes, its count and item entity stay
    stack(2, 6000, 1, 7167);  // no look-alike (the crash's wand: Level 2, one perk): an empty slot
    stack(3, 8000, 20, 0);    // neither a game item nor mapped (fails closed): an empty slot, count too
    stack(4, 0, 3, 7400);     // id 0 is the game's own: not the remap's to touch
    stack(7, 6000, 1, 7300);  // the last slot: its clear ends at the component's end
    put(d, 96, 0xabababab);
    uint64_t remapped = 0, zeroed = 0;
    repl::remap_ids(inv, 1, game, 2, map, 2, d.data(), 96, &remapped, &zeroed);
    CHECK(is(0, 100, 5, 0));
    CHECK(is(1, 200, 1, 7001));
    CHECK(is(2, 0, 0, 0));
    CHECK(is(3, 0, 0, 0));
    CHECK(is(4, 0, 3, 7400));
    CHECK(is(7, 0, 0, 0));
    CHECK(u32(d, 96) == 0xababababu);
    CHECK(remapped == 1 && zeroed == 3);  // the counters count ids, not cleared bytes

    // keen::ecs::SlotSelection.actionItem at 168: keen::ItemInstanceInfo {InventorySlotId slotId; ItemId itemId @8;
    // EntityId pide @12; ItemStateMask stateMask @16} (20 bytes): the id at 176 clears 12 bytes, the slot it names stays
    std::vector<uint8_t> sel(216, 0xcc);
    const repl::RemapSite act[] = {{176, 1, 0, 12}};
    put(sel, 168, 7174);
    put(sel, 172, 2);
    put(sel, 176, 6000);
    put(sel, 180, 7167);
    put(sel, 184, 1);
    remapped = zeroed = 0;
    repl::remap_ids(act, 1, game, 2, map, 2, sel.data(), 216, &remapped, &zeroed);
    CHECK(u32(sel, 168) == 7174 && u32(sel, 172) == 2);
    CHECK(u32(sel, 176) == 0 && u32(sel, 180) == 0 && u32(sel, 184) == 0);
    CHECK(sel[188] == 0xcc && sel[167] == 0xcc);
    CHECK(zeroed == 1 && remapped == 0);

    // never past the component: a clear that would run out of a 20-byte component stops at its end
    std::vector<uint8_t> cut(24, 0x11);
    const repl::RemapSite over[] = {{8, 1, 0, 40}};
    put(cut, 8, 6000);
    remapped = zeroed = 0;
    repl::remap_ids(over, 1, game, 2, map, 2, cut.data(), 20, &remapped, &zeroed);
    CHECK(u32(cut, 4) == 0x11111111u && u32(cut, 8) == 0 && u32(cut, 16) == 0 && u32(cut, 20) == 0x11111111u);

    // clear 0 (and anything below an id's 4 bytes): the id alone, as before
    std::vector<uint8_t> one(12, 0);
    const repl::RemapSite bare[] = {{0, 1, 0, 0}, {0, 1, 0, 3}};
    for (const repl::RemapSite& s : bare) {
        put(one, 0, 6000);
        put(one, 4, 1);
        put(one, 8, 7167);
        repl::remap_ids(&s, 1, game, 2, map, 2, one.data(), 12, &remapped, &zeroed);
        CHECK(u32(one, 0) == 0 && u32(one, 4) == 1 && u32(one, 8) == 7167);
    }

    // zero_ids (a fault's fail-closed path): every slot empty, nothing past the component
    std::vector<uint8_t> z(100, 0x11);
    repl::zero_ids(inv, 1, z.data(), 96);
    bool empty = true;
    for (size_t i = 0; i < 96; ++i) empty = empty && z[i] == 0;
    CHECK(empty && u32(z, 96) == 0x11111111u);
    std::vector<uint8_t> zs(216, 0xcc);
    repl::zero_ids(act, 1, zs.data(), 216);
    CHECK(zs[175] == 0xcc && u32(zs, 176) == 0 && u32(zs, 180) == 0 && u32(zs, 184) == 0 && zs[188] == 0xcc);

    // the table's check of a site (remap_set): an id and its clear inside the component; in an array a clear no longer
    // than the stride, so one slot's clear never reaches the next slot's id
    CHECK(repl::site_fits(0, 8, 12, 12, 96));
    CHECK(!repl::site_fits(0, 8, 12, 12, 95));
    CHECK(!repl::site_fits(0, 8, 12, 13, 120));  // past its own slot
    CHECK(repl::site_fits(176, 1, 0, 12, 216) && repl::site_fits(204, 1, 0, 12, 216) && !repl::site_fits(205, 1, 0, 12, 216));
    CHECK(repl::site_fits(212, 1, 0, 0, 216) && !repl::site_fits(213, 1, 0, 0, 216));  // no clear: the id alone
    CHECK(!repl::site_fits(0, 3, 2, 0, 96));     // an array with a stride under an id
    CHECK(repl::site_fits(0, 3, 0, 0, 96) == false);
}

// A peer that joined and is not classified yet (Kiln.Replication publishes the peers to remap once per step, a step or two
// after the peer shows up behind a machine) is remapped all the same: a vanilla client never gets a Kiln-only id raw
// (lab-3225: a vanilla fake that joined decoded the raw id for 8+ s, as the touch of its new set came before its first
// snapshot and its hot set only a step later).
void remap_join() {
    using repl::RemapSet;
    const uint32_t P = 0x10005, Q = 0x10006, R = 0x10007;
    uint32_t now[KILN_REPL_MACHINES] = {};
    const auto bit = [](uint32_t m) { return 1u << m; };
    RemapSet s;
    // before the first publication nobody is remapped (nothing started the remap)
    now[5] = P;
    CHECK(s.resolve(now) == 0 && s.machines == 0);
    // a step with nobody connected
    now[5] = 0;
    s.publish(nullptr, 0, now);
    CHECK(s.resolve(now) == 0 && s.machines == 0);
    // a vanilla peer takes machine 5: remapped at once, before any publication names it
    now[5] = P;
    CHECK(s.resolve(now) == bit(5) && s.machines == bit(5));
    // the publication that lists it: still remapped, nothing changes (no touch)
    s.publish(&P, 1, now);
    CHECK(s.resolve(now) == 0 && s.machines == bit(5));
    // a Kiln peer with the content takes machine 6: remapped until a publication that does not list it, then it leaves
    now[6] = Q;
    CHECK(s.resolve(now) == bit(6) && s.machines == (bit(5) | bit(6)));
    s.publish(&P, 1, now);
    CHECK(s.resolve(now) == bit(6) && s.machines == bit(5));
    // a slot taken by another peer within a step (5: P left, R came): R is not classified, so it is remapped
    now[5] = R;
    CHECK(s.resolve(now) == 0 && s.machines == bit(5));  // still in the set: R takes the place of P
    s.publish(nullptr, 0, now);                           // the next publication: R is a Kiln peer with the content
    CHECK(s.resolve(now) == bit(5) && s.machines == 0);
    // a peer that left: out of the set (and nothing to touch on a machine without a peer)
    now[6] = 0;
    now[5] = P;
    s.publish(&P, 1, now);
    s.resolve(now);
    CHECK(s.machines == bit(5));
    now[5] = 0;
    CHECK(s.resolve(now) == bit(5) && s.machines == 0);
    CHECK(RemapSet::present(now) == 0);
    now[5] = P;
    now[9] = Q;
    CHECK(RemapSet::present(now) == (bit(5) | bit(9)));
    // a hosted world's own client (machine 0, local) is never remapped for being new: it has every item
    RemapSet host;
    uint32_t hn[KILN_REPL_MACHINES] = {};
    host.publish(nullptr, 0, hn);
    hn[0] = 0x10000;
    CHECK(host.resolve(hn, bit(0)) == 0 && host.machines == 0);
    CHECK(host.resolve(hn) == bit(0) && host.machines == bit(0));  // the same peer on a dedicated server's machine 0 would be new
    // the world stops: the next world's peers are new again, also one under a handle the last world had classified
    RemapSet w;
    uint32_t wn[KILN_REPL_MACHINES] = {};
    wn[3] = Q;
    w.publish(nullptr, 0, wn);  // Q: a Kiln peer with the content, classified and not listed
    CHECK(w.resolve(wn) == 0 && w.machines == 0);
    w.forget();
    CHECK(w.resolve(wn) == bit(3) && w.machines == bit(3));
    w.publish(nullptr, 0, wn);
    CHECK(w.resolve(wn) == bit(3) && w.machines == 0);
    // more peers than machines: the list is cut, never overrun
    uint32_t many[40];
    for (uint32_t i = 0; i < 40; ++i) many[i] = 0x20000 + i;
    s.publish(many, 40, now);
    CHECK(s.listed_count == KILN_REPL_MACHINES);
}

// a state blob {u16 size, u16 count, u32 tick, list 1 (u16 index [+ u8 version])...}
std::vector<uint8_t> state(const std::vector<uint16_t>& idx, const std::vector<bool>& versioned) {
    std::vector<uint8_t> s(8, 0);
    for (uint16_t i : idx) {
        s.push_back(static_cast<uint8_t>(i));
        s.push_back(static_cast<uint8_t>(i >> 8));
        if (versioned[i]) s.push_back(7);
    }
    s.resize(s.size() + 16, 0);
    const uint16_t total = static_cast<uint16_t>(s.size()), count = static_cast<uint16_t>(idx.size());
    std::memcpy(s.data(), &total, 2);
    std::memcpy(s.data() + 2, &count, 2);
    return s;
}

void mask_test() {
    std::vector<bool> versioned(640, false);
    versioned[3] = true;
    auto ver = [&](uint32_t i) { return static_cast<bool>(versioned[i]); };
    uint64_t mask[10] = {};
    mask[0] |= 1ull << 9;    // a filter on index 9
    mask[1] |= 1ull << 1;    // and on index 65
    CHECK(repl::list1_match(mask, state({1, 2, 3}, versioned).data(), 640, ver) == 0);
    CHECK(repl::list1_match(mask, state({3, 9}, versioned).data(), 640, ver) == 1);   // after a versioned index
    CHECK(repl::list1_match(mask, state({65}, versioned).data(), 640, ver) == 1);
    CHECK(repl::list1_match(mask, state({}, versioned).data(), 640, ver) == 0);
    // an index past the registry: malformed
    CHECK(repl::list1_match(mask, state({700}, versioned).data(), 640, ver) == -1);
    // a count longer than the blob: malformed
    std::vector<uint8_t> cut = state({1, 2}, versioned);
    const uint16_t total = 10, count = 40;
    std::memcpy(cut.data(), &total, 2);
    std::memcpy(cut.data() + 2, &count, 2);
    CHECK(repl::list1_match(mask, cut.data(), 640, ver) == -1);
}

int g_calls = 0;
void KILN_CALL ok_filter(uint8_t* s, uint32_t n, const KilnReplFilterCtx*, void*) {
    ++g_calls;
    if (n) s[0] = 0x42;
}
void KILN_CALL faulting_filter(uint8_t* s, uint32_t, const KilnReplFilterCtx*, void*) {
    ++g_calls;
    s[0] = 0x43;
    *reinterpret_cast<volatile int*>(static_cast<uintptr_t>(0x10)) = 1;  // access violation
}
void KILN_CALL failing_filter(uint8_t*, uint32_t, const KilnReplFilterCtx* ctx, void*) {
    ++g_calls;
    *ctx->failed = 1;
}

void filter_calls() {
    uint8_t scratch[8] = {};
    KilnReplFilterCtx ctx{};
    ctx.size = sizeof ctx;
    uintptr_t where = 0;
    CHECK(repl::call_filter(&ok_filter, scratch, 8, &ctx, nullptr, &where) && scratch[0] == 0x42 && where == 0);
    CHECK(!repl::call_filter(&faulting_filter, scratch, 8, &ctx, nullptr, &where) && where != 0);
    where = 0;
    CHECK(!repl::call_filter(&failing_filter, scratch, 8, &ctx, nullptr, &where));
    CHECK(g_calls == 3);
}

}  // namespace

void blanking() {
    // a state: header, list 1 {3 (versioned), 9}, whole set small form {u8 0, u8 2, u16 3, u16 9}, data 12 bytes
    std::vector<bool> versioned(640, false);
    versioned[3] = true;
    auto ver = [&](uint32_t i) { return static_cast<bool>(versioned[i]); };
    std::vector<uint8_t> s = {0, 0, 2, 0, 0, 0, 0, 0, 3, 0, 7, 9, 0, 0, 2, 3, 0, 9, 0};
    const size_t data_at = s.size();
    for (int i = 0; i < 12; ++i) s.push_back(static_cast<uint8_t>(0xa0 + i));
    const uint16_t total = static_cast<uint16_t>(s.size());
    std::memcpy(s.data(), &total, 2);
    const std::vector<uint8_t> before = s;
    CHECK(repl::blank_state(s.data(), 640, ver));
    CHECK(std::memcmp(s.data(), before.data(), data_at) == 0);  // header and lists intact
    bool zero = true;
    for (size_t i = data_at; i < s.size(); ++i) zero = zero && s[i] == 0;
    CHECK(zero);
    // the mask form (40+ components): u8 1 + 80 bytes of mask
    std::vector<uint8_t> m = {0, 0, 1, 0, 0, 0, 0, 0, 9, 0, 1};
    m.resize(m.size() + 80, 0x11);
    const size_t mdata = m.size();
    m.resize(m.size() + 8, 0xee);
    const uint16_t mt = static_cast<uint16_t>(m.size());
    std::memcpy(m.data(), &mt, 2);
    CHECK(repl::blank_state(m.data(), 640, ver));
    CHECK(m[mdata - 1] == 0x11 && m[mdata] == 0 && m[m.size() - 1] == 0);
    // malformed (a count past the blob): refused, nothing written
    std::vector<uint8_t> bad = {12, 0, 40, 0, 0, 0, 0, 0, 1, 0, 2, 0};
    const std::vector<uint8_t> bad0 = bad;
    CHECK(!repl::blank_state(bad.data(), 640, ver) && bad == bad0);
}

void fault_outcomes() {
    // recheck A: a fault while a remapped machine exists always stops the remap; the state is blanked when its machine is
    // known and remapped
    const auto a = repl::after_fault(true, true, true);
    CHECK(a.blank && a.stop);
    const auto b = repl::after_fault(true, false, false);
    CHECK(!b.blank && b.stop);
    const auto c = repl::after_fault(true, true, false);  // another peer's state: kept, but the remap stops all the same
    CHECK(!c.blank && c.stop);
    const auto d = repl::after_fault(false, true, false);  // nobody is remapped: nothing to stop
    CHECK(!d.blank && !d.stop);
}

void lab_blanking() {
    CHECK(repl::lab_blanks(true, true, KILN_REPL_PEER_FAKE));
    CHECK(repl::lab_blanks(true, true, KILN_REPL_PEER_FAKE | KILN_REPL_PEER_BOUND));
    CHECK(!repl::lab_blanks(true, true, 0));                    // a real player: never
    CHECK(!repl::lab_blanks(true, true, KILN_REPL_PEER_LOCAL));
    CHECK(!repl::lab_blanks(false, true, KILN_REPL_PEER_FAKE));  // not remapped
    CHECK(!repl::lab_blanks(true, false, KILN_REPL_PEER_FAKE));  // the switch off
}

int main() {
    fault_outcomes();
    lab_blanking();
    blanking();
    abi();
    remap();
    remap_slots();
    remap_join();
    mask_test();
    filter_calls();
    std::printf("repl.net host tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
