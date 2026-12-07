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

}  // namespace kout
