/* SPDX-License-Identifier: MIT
 * Kiln-internal (NOT core/abi, NOT kiln-abi, NOT the SDK): checked with the build stamp, never an ABI promise.
 *
 * kiln.internal.tickstats v1: sections Kiln's own services add to the server world's tick-stats.jsonl line
 * (tick_stats.h Line::sections, since 0.2.0-dev.32.9). The first user is kiln.net's "net" section: the game's network
 * packet pool, the game's own network trouble lines and Kiln's traffic (docs/re/network.md "The receive livelock").
 *  - resolved only through the services' KilnApi (the core's kiln.internal. name rule, api.cpp). The plugin, managed
 *    host and public views never resolve it, and nobody publishes the name, not even a Kiln service;
 *  - add_section(owner, key, fn, user, &handle): `key` is [a-z0-9_], 1 to 32 characters, and not a key the line already
 *    has; one section per key. fn(out, cap, user) writes one JSON object (no newline) into out and returns its length,
 *    0 for "nothing this minute". It is called once a minute on the server world's thread when that line is written
 *    (never on a step), outside every core lock but the line's own; a section that returns more than cap, or text
 *    that is not one object, is left out of that line (the older fields are never touched). The call is the window's
 *    end: fn starts its next window there;
 *  - remove_section(handle): no call after it returns (it waits for a running one). An owner that goes is skipped.
 * Any thread for add/remove; never call them from inside fn.
 *
 * kiln.internal.tickstats.host v1 (since 0.2.0-dev.32.17): the managed host's one table here, resolved through the
 * managed host's KilnApi (api_service_managed_host) and, since 0.2.0-dev.32.25, the services' one (kiln.content's Pre
 * parts, services/content/pre_parts.h); nobody publishes the name, the plugins' view never resolves it.
 *  - note_slow(name, len, ms): Kiln.Host's slowest handler of this step (a Kiln service tick handler, a queued event, a
 *    part of its own step or a mod's Pre; PreTiming.cs) or a part of kiln.content's Pre, called on the world's thread
 *    during its Pre when that handler or part took at least 50 ms. The world's step keeps the slowest it was told (name cut to 63 bytes, copied: `name` need not
 *    outlive the call) and, when the step is the window's worst, tick-stats.jsonl says it as worst.hostSlow
 *    (tick_stats.h). A call off a world's step changes nothing that is written.
 */
#pragma once
#include <cstddef>
#include <cstdint>

#include "kiln_api.h"

#define KILN_TICKSTATS_INTERNAL_SERVICE "kiln.internal.tickstats"
#define KILN_TICKSTATS_INTERNAL_VERSION 1u

extern "C" {

typedef size_t(KILN_CALL* KilnTickStatsSectionFn)(char* out, size_t cap, void* user);

typedef struct KilnTickStatsInternalApi {
    KilnServiceHeader header; /* { sizeof(KilnTickStatsInternalApi), KILN_TICKSTATS_INTERNAL_VERSION } */
    KilnResult(KILN_CALL* add_section)(KilnOwner owner, const char* key, KilnTickStatsSectionFn fn, void* user,
                                       KilnHandle* out);
    KilnResult(KILN_CALL* remove_section)(KilnHandle handle);
} KilnTickStatsInternalApi;

#define KILN_TICKSTATS_HOST_SERVICE "kiln.internal.tickstats.host"
#define KILN_TICKSTATS_HOST_VERSION 1u

typedef struct KilnTickStatsHostApi {
    KilnServiceHeader header; /* { sizeof(KilnTickStatsHostApi), KILN_TICKSTATS_HOST_VERSION } */
    void(KILN_CALL* note_slow)(const char* name, size_t len, float ms);
} KilnTickStatsHostApi;

}  // extern "C"

static_assert(sizeof(KilnTickStatsHostApi) == 16 && offsetof(KilnTickStatsHostApi, note_slow) == 8,
              "kiln.internal.tickstats.host v1 (Kiln.Host's TickStatsHostApi binds this layout)");
static_assert(sizeof(KilnTickStatsInternalApi) == 24 && offsetof(KilnTickStatsInternalApi, add_section) == 8 &&
                  offsetof(KilnTickStatsInternalApi, remove_section) == 16,
              "kiln.internal.tickstats v1 (Kiln-internal; checked with the build stamp, not an ABI promise)");
