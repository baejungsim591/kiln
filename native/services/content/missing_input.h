// SPDX-License-Identifier: MIT
// null-item (Part 6): the client's input release for an item it lacks. A Kiln client that shows an item as "Missing mod item" holds
// the null item in its hand; the server refuses what the real item would do (attack, shoot, use: MissingItemsGate), so the client
// must not predict the swing, the draw or the shot the server cancels. Plain logic, so a host test checks it without the game.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace kc::missing {

// Bits of KilnGameInputSample.release: (1u << KILN_GAME_ACTION_PRIMARY_ATTACK) | (1u << KILN_GAME_ACTION_SECONDARY_ATTACK)
// (kiln_client_game_input.h; newcontent.cpp pins the numbers). Block, dodge, jump and interact stay with the player.
constexpr uint32_t kAttackActions = 0x3u;

// The actions to release at this input sample: the attacks while the held item is one this client lacks (`lacking` is the
// immutable sorted set kc::g_lacking holds, or null), else none.
inline uint32_t attack_release(const std::vector<uint32_t>* lacking, uint32_t held_item) {
    if (!lacking || lacking->empty() || !held_item) return 0;
    return std::binary_search(lacking->begin(), lacking->end(), held_item) ? kAttackActions : 0u;
}

}  // namespace kc::missing
