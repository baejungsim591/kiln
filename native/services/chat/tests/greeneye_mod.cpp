// SPDX-License-Identifier: MIT
// A Greeneye mod hooking ChatLogAdd, through hot.cpp (the production hook owner) in the chat layers test.
#include "../../../plugins/greeneye/src/hot.cpp"

#include "../../../plugins/greeneye/tests/chain_host.h"
#include "greeneye_mod.h"

namespace greeneye_mod {
std::atomic<int> calls{0};

namespace {
using Add = void* (*)(void*, void*, uint8_t, const void*, uint32_t, uint32_t, uint32_t, uint64_t, const void*);
void* g_token = nullptr;
Add g_original = nullptr;
uint8_t* g_target = nullptr;

// ChatLogAdd(result, sys, type, text, tag1, tag2, connection, account, time): nine arguments, five of them on the stack. As a
// mod writes it: a lease, then the original with every argument.
void* detour(void* out, void* sys, uint8_t type, const void* text, uint32_t tag1, uint32_t tag2, uint32_t connection,
             uint64_t account, const void* time) {
    const bool active = hot::Enter(g_token);
    struct Leave { ~Leave() { hot::Leave(); } } leave;
    if (active) ++calls;
    return g_original(out, sys, type, text, tag1, tag2, connection, account, time);
}
}  // namespace

bool start(const KilnHooksApi* hooks, uint8_t* target) {
    hot::Init(kGreeneyeClient, L"", false, nullptr, 0);
    gh::g_owners["gtest"] = 5;  // 4 is kiln.ui's (chat_layers_test.cpp g_owner_names)
    gh::wire(hooks);
    static gh::Mod mod("gtest");
    g_target = target;
    return mod.start([](const GreeneyeHost* h) {
        g_token = h->token;
        g_original = reinterpret_cast<Add>(h->hook(g_target, reinterpret_cast<void*>(&detour), 13, nullptr, 0));
        return g_original != nullptr;
    });
}
}  // namespace greeneye_mod
