// SPDX-License-Identifier: MIT
// missing_input.h: the attacks released at an input sample while the held item is one this client lacks (the plain logic of Part 6:
// the subscription itself is checked in itemfind_test.cpp over a fake kiln.client.game_input).
#include <cstdio>
#include <vector>

#include "../missing_input.h"

namespace mi = kc::missing;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                     \
    do {                                                             \
        ++g_checks;                                                  \
        if (!(c)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

int main() {
    const std::vector<uint32_t> set = {5, 40962, 0x0BADF00D, 0xD115F667};  // sorted, as g_lacking holds it
    // the primary and secondary attack are bits 0 and 1 of the game input's actions; block, dodge, jump and interact are not touched
    CHECK(mi::kAttackActions == 0x3u);
    CHECK(mi::attack_release(&set, 0x0BADF00D) == 0x3u);
    CHECK(mi::attack_release(&set, 5) == 0x3u && mi::attack_release(&set, 0xD115F667) == 0x3u);  // the ends of the set
    CHECK(mi::attack_release(&set, 6) == 0 && mi::attack_release(&set, 0xFFFFFFFF) == 0);
    CHECK(mi::attack_release(&set, 0) == 0);  // nothing in hand
    CHECK(mi::attack_release(nullptr, 5) == 0);
    const std::vector<uint32_t> none;
    CHECK(mi::attack_release(&none, 5) == 0);
    std::vector<uint32_t> big;
    for (uint32_t i = 1; i <= 2048; ++i) big.push_back(i * 3);
    CHECK(mi::attack_release(&big, 3 * 2048) == 0x3u && mi::attack_release(&big, 3 * 2048 + 1) == 0 && mi::attack_release(&big, 3 * 100) == 0x3u);
    std::printf("missing-input-test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
