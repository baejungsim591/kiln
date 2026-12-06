/* SPDX-License-Identifier: MIT
 * Kiln's way in for Greeneye mods (since 0.2.0-dev.32.17; docs/kiln/engines/greeneye.md "Reaching Kiln from a Greeneye
 * mod"). kiln-greeneye.dll, the Kiln plugin that runs unmodified Greeneye Loader mods, exports kiln_greeneye_bridge.
 * A Greeneye mod that wants a Kiln service (kiln.render's GPU frame clock, say) calls it with its own GreeneyeHost's
 * token and gets the Kiln API and a Kiln owner of its own generation, named "greeneye:<mod id>" (the name of the mod's
 * Gate sub-owner), so owner-scoped calls (render textures, world faces, ...) are the mod's and end with that generation.
 * Under Greeneye's own loader there is no kiln-greeneye.dll: the lookup finds nothing and the mod keeps its own path.
 * Nothing of GreeneyeHost changes (it stays Greeneye Loader's API 2).
 *
 *   HMODULE kg = GetModuleHandleA(KILN_GREENEYE_DLL);
 *   KilnGreeneyeBridgeFn bridge = kg ? (KilnGreeneyeBridgeFn)GetProcAddress(kg, KILN_GREENEYE_BRIDGE_EXPORT) : NULL;
 *   KilnGreeneyeBridge kiln = {sizeof kiln};
 *   if (bridge && bridge(host->token, &kiln) == KILN_OK) {
 *       const KilnRenderApi* render = (const KilnRenderApi*)kiln.api->service(
 *           (KilnStr){KILN_RENDER_SERVICE, sizeof KILN_RENDER_SERVICE - 1}, 8);  // v8: gpu_frames
 *       ...
 *   }
 *
 * The token is the `token` of the GreeneyeHost kiln-greeneye handed the calling generation; anything else is refused.
 * Any thread, from GreeneyeModStart on. `api` stays valid for the life of the process (kiln-greeneye is never unloaded).
 * `owner` is the calling generation's own (bugs-1206): under hot reload each generation gets its own, with the same name.
 * It is revoked when that generation stops for good: after the next generation took over (hot reload), or when its own
 * start failed (the mod does not run). Kiln then takes back registrations covered by owner retirement (hooks and patches
 * through kiln.hooks, tick subscriptions, posted tasks, owner-scoped UI callbacks, render textures, ...; see the guide
 * for services still needing explicit cleanup). Owner-checking services refuse calls with it (KILN_ERR_REVOKED or their
 * own refusal), and so does the bridge for that generation's token. Ask in every generation (GreeneyeModStart is a good
 * place) and never carry the owner over a reload (host->keep): the new generation's own owner is the one that stays. `api` and the
 * service tables it finds are Kiln's for the life of the process, so pointers to them kept across a reload stay valid, and
 * calls that take no owner (kiln.render's gpu_frames, service lookups, ...) are answered as before; only calls made with
 * the revoked owner are refused. The revoke runs at Kiln's next tick where Kiln runs mods (the server world's; on a client
 * without one, the client world's next step), so until then the old owner's registrations are still in place.
 * Compatibility: this replaces 32.17's process-lifetime, shared Gate sub-owner contract, also for version 1 mods.
 * A v1 mod retaining its old owner across a reload has it revoked too: owner-checking services return KILN_ERR_REVOKED
 * (or their own refusal), and a bridge call with the old token gets KILN_ERR_REVOKED. The 24-byte v1 layout is unchanged.
 */
#ifndef KILN_GREENEYE_H
#define KILN_GREENEYE_H

#include "kiln_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KILN_GREENEYE_BRIDGE_VERSION 1u                     /* KilnGreeneyeBridge.version of this header */
#define KILN_GREENEYE_BRIDGE_V1_SIZE 24u                    /* version 1's struct: the smallest any kiln-greeneye answers */
#define KILN_GREENEYE_BRIDGE_EXPORT "kiln_greeneye_bridge"  /* the export's name in kiln-greeneye.dll */
#define KILN_GREENEYE_DLL "kiln-greeneye.dll"               /* the plugin's module name (GetModuleHandleA) */

/* What kiln_greeneye_bridge fills. Later versions append fields: a caller sets size to the struct it knows, and the
 * plugin fills the smaller of that and its own struct, writing no byte past the caller's size. Every kiln-greeneye
 * answers a caller whose size is at least KILN_GREENEYE_BRIDGE_V1_SIZE, so a mod built against version 1 keeps getting
 * version 1's fields (the owner lifetime change above still applies); a newer mod on an older plugin sees the older
 * version and size. */
typedef struct KilnGreeneyeBridge {
    uint32_t size;      /* set by the caller to sizeof(KilnGreeneyeBridge); on KILN_OK, the bytes the plugin filled */
    uint32_t version;   /* KILN_GREENEYE_BRIDGE_VERSION of the plugin that filled it */
    const KilnApi* api; /* the Kiln API: KilnApi.service finds every Kiln service; the same table Kiln's plugins get */
    KilnOwner owner;    /* the calling generation's own Kiln owner, "greeneye:<mod id>"; revoked when that generation
                           stops (see the top); never 0 on KILN_OK */
} KilnGreeneyeBridge;   /* 24 bytes */

/* kiln_greeneye_bridge(token, out):
 *   KILN_OK: out filled (version, api, owner; size set to what was filled).
 *   KILN_ERR_INVALID_ARGUMENT: out NULL, out->size below KILN_GREENEYE_BRIDGE_V1_SIZE (nothing written then), or
 *     token NULL.
 *   KILN_ERR_NOT_FOUND: token is not one kiln-greeneye handed a mod.
 *   KILN_ERR_REVOKED: token is a generation that stopped (the next one took over, or its start failed); its owner is
 *     revoked and none is handed out for it again.
 *   KILN_ERR_UNAVAILABLE: kiln-greeneye could not make the generation's owner (a core without owners).
 * On an error with a usable out, api and owner are left 0. */
typedef KilnResult(KILN_CALL* KilnGreeneyeBridgeFn)(const void* token, KilnGreeneyeBridge* out);

#ifdef __cplusplus
}
static_assert(offsetof(KilnGreeneyeBridge, api) == 8 && offsetof(KilnGreeneyeBridge, owner) == 16 &&
                  sizeof(KilnGreeneyeBridge) == 24 && sizeof(KilnGreeneyeBridge) >= KILN_GREENEYE_BRIDGE_V1_SIZE,
              "KilnGreeneyeBridge is 24 bytes (version 1)");
#endif

#endif /* KILN_GREENEYE_H */
