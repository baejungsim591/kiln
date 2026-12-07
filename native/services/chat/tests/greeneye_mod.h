// SPDX-License-Identifier: MIT
// A Greeneye mod for chat_layers_test: hooks ChatLogAdd through hot.cpp, the production hook owner (greeneye_mod.cpp).
#pragma once

#include <atomic>
#include <cstdint>

#include "kiln_api.h"
#include "services/kiln_hooks.h"

namespace greeneye_mod {
// Starts the mod "gtest" (owner 5) and hooks `target` with a detour that forwards all nine arguments to its original. The
// hook is placed in the kiln.hooks table `hooks` when hot.cpp has the chain (KILN_GREENEYE_HAS_CHAIN), else Greeneye writes
// its own jump. True when the generation started.
bool start(const KilnHooksApi* hooks, uint8_t* target);
extern std::atomic<int> calls;  // how often the detour ran
}  // namespace greeneye_mod
