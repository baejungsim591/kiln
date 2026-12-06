// SPDX-License-Identifier: MIT
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

#include "../combat_internal.h"
#include "../factions.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat_shelter.h"
#include "services/kiln_hooks.h"
#include "services/kiln_world.h"

namespace kc {
HitOffsets H;  // the captured hit fields shelter.cpp's drops_hit reads (combat.cpp's resolve() sets them)
void* component(uintptr_t, uint32_t, uint32_t, uint64_t*) { std::abort(); }
bool read_u8(const void*, uint8_t*) { std::abort(); }
bool read_u32(const void*, uint32_t*) { std::abort(); }
bool copy_bytes(void*, const void*, size_t) { std::abort(); }
namespace shelter {
void boot(const KilnApi*, KilnOwner, bool);
void on_ready();
}
}

// argv[1] "no-factions" (since 0.2.0-dev.32.16): Ready on a build whose reflection lacks a keen::FactionType name the
// rules compare (combat.cpp read none): the shelter turns off at Ready with the names in its row and status, and refuses
// holds. Otherwise the factions are as all 7 builds have them and the row ends on kiln.world's reason.
static std::string g_last;
static const KilnCombatShelterApi* g_table = nullptr;

// argv[1] "owner-retire" (bugs-1206): an owner's hold ends when the core revokes it (kiln.hooks' owner-retiring observer
// that boot subscribed), and its later hold is refused with KILN_ERR_REVOKED; another owner's hold stays.
// argv[1] "owner-retire-race" (owner-retire-p1): a hold of owner 5 is past its early revoked check when another thread
// revokes the owner and the observer returns; then the hold goes on. It must be refused (the final check is the holds'
// own, under their lock) or ended, never kept.
static KilnOwnerRetiringFn g_retiring = nullptr;
static bool g_race = false;
static int owner_retire(KilnApi& api, KilnCapsApi& caps) {
    static KilnHooksApi hooks{};
    hooks.header = {sizeof hooks, 2};
    hooks.subscribe_owner_retiring = [](KilnOwner, KilnOwnerRetiringFn fn, void*, KilnHandle* h) -> KilnResult {
        g_retiring = fn, *h = 1;
        return KILN_OK;
    };
    static KilnWorldApi world{};
    world.header = {sizeof world, KILN_WORLD_VERSION};
    world.exists = [](KilnEntity) { return true; };
    world.find = [](uint32_t, KilnEntity*, uint32_t, uint32_t*) -> KilnResult { return KILN_ERR_UNAVAILABLE; };
    static KilnCapsApi* c = &caps;
    api.service = [](KilnStr name, uint32_t) -> const void* {
        const std::string_view n(name.ptr, name.len);
        return n == KILN_CAPS_SERVICE ? static_cast<const void*>(c) : n == KILN_HOOKS_SERVICE ? static_cast<const void*>(&hooks)
             : n == KILN_WORLD_SERVICE ? static_cast<const void*>(&world) : nullptr;
    };
    api.on_tick_thread = [] { return true; };
    api.server_world = []() -> uintptr_t { return 0x1000; };
    kc::shelter::boot(&api, 1, true);
    kc::shelter::on_ready();
    if (!g_retiring || !g_table) return 10;
    uint64_t a = 0, b = 0, later = 0;
    if (g_race) {
        static bool armed = true;
        api.server_world = []() -> uintptr_t {  // t_hold asks for the world after its early check: the revoke lands here
            if (armed) {
                armed = false;
                std::thread revoker([] { g_retiring(5, nullptr); });
                revoker.join();
            }
            return 0x1000;
        };
        const KilnResult rc = g_table->hold(5, 1, &a);
        const uint32_t live = g_table->sheltered(1);
        std::printf("hold resumed after the observer returned: rc=%d hold=%llu sheltered=%u (expected refused or ended)\n", rc,
                    static_cast<unsigned long long>(a), live);
        if (armed) return 20;  // the revoke never happened
        if (rc == KILN_OK && live) return 21;
        if (rc != KILN_ERR_REVOKED || a != 0) return 22;
        return g_table->hold(6, 1, &b) == KILN_OK && g_table->sheltered(1) ? 0 : 23;
    }
    if (g_table->hold(5, 1, &a) != KILN_OK || g_table->hold(6, 2, &b) != KILN_OK || !g_table->sheltered(1)) return 11;
    g_retiring(5, nullptr);  // the core revokes owner 5
    if (g_table->sheltered(1) || !g_table->sheltered(2)) return 12;
    if (g_table->hold(5, 1, &later) != KILN_ERR_REVOKED || later != 0) return 13;
    if (g_table->hold(6, 1, &later) != KILN_OK) return 14;
    return 0;
}

int main(int argc, char** argv) {
    const bool no_factions = argc > 1 && std::strcmp(argv[1], "no-factions") == 0;
    g_race = argc > 1 && std::strcmp(argv[1], "owner-retire-race") == 0;
    const bool retire = g_race || (argc > 1 && std::strcmp(argv[1], "owner-retire") == 0);
    if (!no_factions) {
        kc::Factions& f = kc::game_factions();
        f.player = 7, f.automated_player = 8, f.player_ally = 11, f.environment = 0, f.hit_all = 1, f.hit_others = 9;
    }
    static KilnCapsApi caps{};
    caps.report = [](KilnOwner, KilnStr, uint32_t, uint32_t, KilnStr detail) -> KilnResult {
        g_last.assign(detail.ptr, detail.len);
        return KILN_OK;
    };
    KilnApi api{};
    api.service = [](KilnStr name, uint32_t) -> const void* {
        return std::string_view(name.ptr, name.len) == KILN_CAPS_SERVICE ? &caps : nullptr;
    };
    api.feature = [](KilnStr) { return false; };
    api.log = [](KilnOwner, int32_t, KilnStr) {};
    api.register_service = [](KilnOwner, KilnStr name, const void* table) -> KilnResult {
        if (std::string_view(name.ptr, name.len) == KILN_COMBAT_SHELTER_SERVICE) g_table = static_cast<const KilnCombatShelterApi*>(table);
        return KILN_OK;
    };
    if (retire) return owner_retire(api, caps);
    kc::shelter::boot(&api, 1, true);
    kc::shelter::on_ready();
    if (!no_factions) return g_last.find("kiln.world is not here") != std::string::npos ? 0 : 1;
    // the row: off, with the names (kiln.world's later report keeps them); the status: no hits, the same detail; a hold:
    // refused before anything else is asked
    const std::string want = "the shelter is off: keen::FactionType has no Player, AutomatedPlayer, PlayerAlly, Environment, "
                             "HitAll, HitOthers on this build (kiln.types)";
    if (g_last != want) return 2;
    KilnShelterStatus st{};
    st.size = sizeof st;
    if (!g_table || g_table->status(&st) != KILN_OK || st.hits != 0 || std::string_view(st.detail) != want) return 3;
    uint64_t hold = 0;
    if (g_table->hold(1, 1, &hold) != KILN_ERR_UNAVAILABLE || hold != 0) return 4;
    return 0;
}
