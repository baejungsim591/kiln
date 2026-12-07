// SPDX-License-Identifier: MIT
// kiln.repl.net's snapshot step as pure functions (no game call, no global state), shared by filter.cpp, remap.cpp and
// the host tests (tests/repl_net_test.cpp): the item remap over one component's sites, the list-1 mask test, one
// filter call under its own guard. Not an ABI.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "services/kiln_repl.h"

namespace repl {

// clear: the bytes from an id to the end of its slot struct (KilnReplItemSite.clear), zeroed with an id that becomes 0;
// under 4, the id alone.
struct RemapSite {
    uint16_t offset, count, stride, clear;
};

// The bytes an id at s clears when it becomes 0: its clear, never under the id's 4.
inline uint32_t clear_span(const RemapSite& s) { return s.clear > 4 ? s.clear : 4u; }

// remap_set's check of one site of a component of size bytes (count 0 counts as 1): every id and its clear inside the
// component; in an array a stride of at least an id and a clear no longer than the stride (one slot's clear never reaches
// the next slot's id).
inline bool site_fits(uint32_t offset, uint32_t count, uint32_t stride, uint32_t clear, uint32_t size) {
    const uint32_t n = count ? count : 1;
    const uint32_t span = clear > 4 ? clear : 4;
    if (n > 1 && (stride < 4 || span > stride)) return false;
    return uint64_t{offset} + uint64_t{n - 1} * stride + span <= size;
}

// The ids at one component's sites (data: size bytes): 0 and a game id (game: sorted) stay; a Kiln-only id in map
// (sorted by from) becomes its look-alike when that is a game id; anything else becomes 0, and with it the rest of its
// slot (the site's clear: an ItemStack's count and item entity, an ItemInstanceInfo's item entity and state), so the game
// reads an empty slot and never an item entity without its item (the 12-06 client crash). A look-alike keeps the slot.
// Never reads or writes past size. remapped / zeroed count the ids replaced.
inline void remap_ids(const RemapSite* sites, uint32_t n, const uint32_t* game, size_t ngame, const KilnReplItemMap* map,
                      size_t nmap, uint8_t* data, uint32_t size, uint64_t* remapped, uint64_t* zeroed) {
    const auto is_game = [&](uint32_t id) { return std::binary_search(game, game + ngame, id); };
    for (uint32_t k = 0; k < n; ++k) {
        const RemapSite& s = sites[k];
        const uint32_t count = s.count ? s.count : 1;
        for (uint32_t j = 0; j < count; ++j) {
            const uint64_t off = uint64_t{s.offset} + uint64_t{j} * s.stride;
            if (off + 4 > size) break;
            uint32_t id;
            std::memcpy(&id, data + off, 4);
            if (!id || is_game(id)) continue;
            const KilnReplItemMap* it =
                std::lower_bound(map, map + nmap, id, [](const KilnReplItemMap& m, uint32_t v) { return m.from < v; });
            const uint32_t to = it != map + nmap && it->from == id && it->to && is_game(it->to) ? it->to : 0;
            if (to) {
                std::memcpy(data + off, &to, 4);
                ++*remapped;
            } else {
                std::memset(data + off, 0, static_cast<size_t>(std::min<uint64_t>(clear_span(s), size - off)));
                ++*zeroed;
            }
        }
    }
}

// Every id at the sites becomes 0 with the rest of its slot (the remap's fail-closed path): every slot reads empty.
inline void zero_ids(const RemapSite* sites, uint32_t n, uint8_t* data, uint32_t size) {
    for (uint32_t k = 0; k < n; ++k) {
        const RemapSite& s = sites[k];
        const uint32_t count = s.count ? s.count : 1;
        for (uint32_t j = 0; j < count; ++j) {
            const uint64_t off = uint64_t{s.offset} + uint64_t{j} * s.stride;
            if (off + 4 > size) break;
            std::memset(data + off, 0, static_cast<size_t>(std::min<uint64_t>(clear_span(s), size - off)));
        }
    }
}

// The snapshot hook's first test: 1 when a component of the state's list 1 has its bit in mask, 0 when none, -1 when
// the list is malformed (an index past reg_count, or past the blob). versioned(i): a version byte follows index i.
template <class Versioned>
inline int list1_match(const uint64_t* mask, const uint8_t* s, uint32_t reg_count, Versioned&& versioned) {
    uint16_t total, count;
    std::memcpy(&total, s, 2);
    std::memcpy(&count, s + 2, 2);
    uint32_t o = 8;
    for (uint32_t k = 0; k < count; ++k) {
        if (o + 2 > total) return -1;
        uint16_t i;
        std::memcpy(&i, s + o, 2);
        o += 2;
        if (i >= reg_count) return -1;
        if (versioned(i)) o += 1;
        if ((mask[i >> 6] >> (i & 63)) & 1) return 1;
    }
    return 0;
}

namespace snap_detail {
inline int note(EXCEPTION_POINTERS* e, uintptr_t* where) {
    *where = reinterpret_cast<uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}
}  // namespace snap_detail

// One filter under its own guard: true when it returned normally and did not set *ctx->failed. A fault sets *where.
inline bool call_filter(KilnReplFilterFn fn, uint8_t* scratch, uint32_t size, KilnReplFilterCtx* ctx, void* user, uintptr_t* where) {
    uint32_t failed = 0;
    ctx->failed = &failed;
    __try {
        fn(scratch, size, ctx, user);
    } __except (snap_detail::note(GetExceptionInformation(), where)) {
        if (!*where) *where = 1;
        ctx->failed = nullptr;
        return false;
    }
    ctx->failed = nullptr;
    return failed == 0;
}


// Fails closed for a remapped peer when a state cannot be placed (StateIndex faulted): every byte of the state's
// component data (after the header, list 1 and the whole-set part) becomes 0; the lists stay intact so the client still
// reads a well-formed state. false when even that walk is malformed (the caller then reports the remap broken).
template <class Versioned>
inline bool blank_state(uint8_t* s, uint32_t reg_count, Versioned&& versioned) {
    uint16_t total, count;
    std::memcpy(&total, s, 2);
    std::memcpy(&count, s + 2, 2);
    uint32_t o = 8;
    for (uint32_t k = 0; k < count; ++k) {
        if (o + 2 > total) return false;
        uint16_t i;
        std::memcpy(&i, s + o, 2);
        o += 2;
        if (i >= reg_count) return false;
        if (versioned(i)) o += 1;
    }
    if (o + 1 > total) return false;
    const uint8_t form = s[o++];
    if (form == 0) {
        if (o + 1 > total) return false;
        o += 1 + 2u * s[o];
    } else if (form == 1) {
        o += 80;
    } else {
        return false;
    }
    if (o > total) return false;
    std::memset(s + o, 0, total - o);
    return true;
}


// What the snapshot step does after a fault (review recheck A): a remapped peer's state is blanked when its machine is
// known; and whenever a remapped machine exists the remap counts as stopped (a fault is a stop per the ruling, also
// when the blank worked), so vanillaWithoutRemap applies.
struct FaultOutcome {
    bool blank, stop;
};
inline FaultOutcome after_fault(bool any_remapped, bool machine_known, bool machine_remapped) {
    return FaultOutcome{machine_known && machine_remapped, any_remapped};
}

// Lab servers only (recheck F): kiln/config/repl-lab.json {"forceBlank": true} blanks every remapped loopback fake's
// states, as a state that cannot be placed, so a lab proves the game's own decoder takes a blanked state.
inline bool lab_blanks(bool remap_here, bool forced, uint8_t peer_flags) {
    return remap_here && forced && (peer_flags & KILN_REPL_PEER_FAKE) != 0;
}

// The machines the item remap applies to (remap.cpp keeps one; plain code here for the host test). Kiln.Replication
// publishes the peers to remap (publish), once per step; now[m] is the peer behind machine m as the last Pre saw it (0 =
// none). A machine is remapped when its peer is listed, and also while its peer is NOT CLASSIFIED: it was not behind that
// machine at the last publication (a client that just joined, a slot another peer took), so nobody has said yet whether it
// has the Kiln-only items. Fail closed: such a peer gets every Kiln-only id as its look-alike or empty until the next
// publication; a Kiln client that turns out to have them then leaves the set and is sent the real ids (a touch).
// Nothing is remapped before the first publication (the remap was not started).
struct RemapSet {
    static constexpr uint32_t kMachines = KILN_REPL_MACHINES;
    uint32_t listed[kMachines] = {};
    uint32_t listed_count = 0;
    uint32_t classified[kMachines] = {};  // the peer behind each machine at the last publication
    bool published = false;
    uint32_t machines = 0;                // as of the last resolve

    void publish(const uint32_t* peers, uint32_t n, const uint32_t* now) {
        listed_count = n < kMachines ? n : kMachines;
        for (uint32_t i = 0; i < listed_count; ++i) listed[i] = peers[i];
        for (uint32_t m = 0; m < kMachines; ++m) classified[m] = now[m];
        published = true;
    }
    // The server world stops: the next world's peers are new to the remap until a publication classifies them.
    void forget() {
        for (uint32_t m = 0; m < kMachines; ++m) classified[m] = 0;
    }
    // The machines with a peer behind them now.
    static uint32_t present(const uint32_t* now) {
        uint32_t m = 0;
        for (uint32_t k = 0; k < kMachines; ++k)
            if (now[k]) m |= 1u << k;
        return m;
    }
    // Recomputes `machines` for the peers behind the machines now. local: the machines that are a hosted world's own client
    // (it has every item; never remapped for being new). Returns the machines that entered or left (0: none).
    uint32_t resolve(const uint32_t* now, uint32_t local = 0) {
        uint32_t m = 0;
        if (published)
            for (uint32_t k = 0; k < kMachines; ++k) {
                if (!now[k]) continue;
                bool in_list = false;
                for (uint32_t i = 0; i < listed_count && !in_list; ++i) in_list = listed[i] == now[k];
                if (in_list || (classified[k] != now[k] && !((local >> k) & 1))) m |= 1u << k;
            }
        const uint32_t changed = m ^ machines;
        machines = m;
        return changed;
    }
};
}  // namespace repl
