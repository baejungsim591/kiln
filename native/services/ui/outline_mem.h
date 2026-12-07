// SPDX-License-Identifier: MIT
// The game memory the outline stage reads for through-walls shapes (outline.cpp; the host test and the Windows bench run this
// class too): core's checked read, kiln.hooks' read_owned. Core classifies the pages a read touches with one QueryWorkingSetEx
// (about 0.3 us on Windows whatever the size of the region around them), refuses a guard, no-access or freed page before it is
// touched, and copies under a structured-exception guard into the destination only when every byte was read (raw_read_path.h,
// fix-read-perf, 0.2.0-dev.32.1). 0.2.0-dev.32.13 to .27 asked VirtualQuery before each read here instead: it walks the whole
// uniform region after the address (0.5 ms at the start of a 344 MB one on Windows, 5 ms in a 2.5 GB one), 4 times for each
// through-walls outline at every client step (kiln#202: two chests took a player from 45 to 9 FPS).
#pragma once
#include <cstddef>
#include <cstdint>

#include "outline_core.h"
#include "services/kiln_gate.h"
#include "services/kiln_hooks.h"

namespace kout {

struct OwnedMem final : MemIo {
    const KilnHooksApi* hooks;
    KilnOwner owner;
    OwnedMem(const KilnHooksApi* h, KilnOwner o) : hooks(h), owner(o) {}

    // kiln.hooks has read_owned (a table written before 0.2.0-dev.32 ends earlier)
    static bool usable(const KilnHooksApi* h) {
        return h && h->header.size >= offsetof(KilnHooksApi, read_owned) + sizeof(void*) && h->read_owned;
    }

    bool read(uintptr_t at, void* out, size_t n) override {
        if (!at || !n || n > kMaxHead || n > UINTPTR_MAX - at || !usable(hooks)) return false;
        return hooks->read_owned(owner, at, out, n) == KILN_OK;
    }
};

// Whether kiln.gate says `owner`'s frame-read budget is spent in this step of `world` (the world's thread, asked after a
// refused read). read_owned answers a strict budget's refusal (kiln.json gate.frameBudget.hard, never the default) as it
// answers unreadable memory, and 0.2.0-dev.32.27 had no budget here: the stage turns shapes off for the memory only, and
// a spent budget cuts the step short instead (review-outline-read). No kiln.gate, a table without leases, a lease it does
// not open (another thread, a revoked owner): not spent, the refusal is the memory's.
inline bool budget_spent(const KilnGateApi* g, KilnOwner owner, uint32_t world) {
    if (!g || g->header.size < offsetof(KilnGateApi, frame_close) + sizeof(void*) || !g->frame_open || !g->frame_close) return false;
    KilnGateFrame f{};
    f.size = sizeof f;
    if (g->frame_open(owner, world, &f) != KILN_OK) return false;
    const bool spent = f.reads_left == 0;
    g->frame_close(&f);
    return spent;
}

}  // namespace kout
