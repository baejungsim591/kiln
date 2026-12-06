/* SPDX-License-Identifier: MIT
 * kiln.ui.native_image v1 (client only, kiln#184): Kiln-owned native game images for Kiln's own services. kiln-ui
 * publishes it (native/services/ui/native_images.cpp); kiln.map's layers (kiln-core) look it up the first time a layer
 * draws. The seam of the map-layers design (dev32 map-layer-design PLAN.md section 1), built as written there.
 *
 * Kiln-internal: it is not in the SDK's headers or the docs' API pages and is no mod API (the owner's decision for
 * 0.2.0-dev.32: mods get map layers, kiln.map v4, not this table). Its layout follows the public ABI rules all the
 * same: slots are only ever appended, every struct starts with its size, and every call that creates state takes an
 * owner.
 *
 * What it does
 *  - A pool (one per map layer) holds keyed RGBA8 pixels. supply copies them from any thread; kiln-ui uploads them into
 *    the game's own GPU images on the game's render thread at a pace the game's upload memory takes, and recycles an
 *    image only once the game's GPU frame clock (kiln.render gpu_frames) says no frame that drew it is in flight.
 *  - resolve (the game's main thread, inside a UI draw pass) answers READY with the game's UI image id of the key's
 *    image in the UI image registry of `widget` for this UI frame (registered once, bound again on every use, its last
 *    use stamped), PENDING while the newest copy uploads, or MISSING. It never draws.
 *  - Keys are the caller's (0 is none) and immutable (v1): supplying a key held in any state (waiting, uploading or
 *    READY) again answers accepted and changes nothing (no copy, no upload). release it first to change it.
 *  - Keys are dropped (resolve answers MISSING) at a client world change, when the game's render-graph owner changes,
 *    at eviction (only when the game cannot make another image or UI id), when their copy cannot land (the game's
 *    Upload gave no memory, or the game makes no image and none of Kiln's can go) and with their pool (pool_destroy,
 *    or its owner retiring). The caller supplies a dropped key again; that is how a failed upload is reported back.
 *  - Epoch: every resolve answer carries the service's epoch (KilnNativeImageUse.epoch, one number for all pools). It
 *    moves at a client world change, a render-graph owner change, the game destroying a UI image registry and the
 *    service going off after a fault; compare it for inequality (it wraps). A caller that sees it move treats every
 *    image it drew as gone (kiln.map bumps the layer's generation and supplies its tiles again).
 *  - supply's *status and *why are kiln.map's public KILN_MAP_SUPPLY_* numbers (kiln_map.h v4): 1 accepted,
 *    2 deferred, 3 refused; why 0 none, 1 bad size, 2 bad stride, 3 too large, 4 not ready, 5 out of memory,
 *    6 layer removed, 7 bad key, 10 busy.
 * Threads: every call on any thread except resolve (the game's main thread, in a UI draw pass). */
#ifndef KILN_NATIVE_IMAGE_H
#define KILN_NATIVE_IMAGE_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_NATIVE_IMAGE_SERVICE "kiln.ui.native_image"
#define KILN_NATIVE_IMAGE_VERSION 1u
enum { KILN_NIMG_MISSING = 0u, KILN_NIMG_PENDING = 1u, KILN_NIMG_READY = 2u };   /* KilnNativeImageUse.state */

typedef struct KilnNativeImageUse {     /* resolve's answer for this UI frame */
    uint32_t size;                      /*  0 sizeof */
    uint32_t state;                     /*  4 KILN_NIMG_* */
    uint32_t ui_id;                     /*  8 READY: the game's UI image id in this widget's registry, for this frame only */
    uint32_t width, height;             /* 12 the image's pixels */
    uint32_t epoch;                     /* 20 moves when images were dropped or forgotten: see "Epoch" above */
} KilnNativeImageUse;                   /* 24 bytes */

/* The first record (up to and including reason): status takes any size from this one up. */
#define KILN_NATIVE_IMAGE_STATUS_V1_SIZE 208u

typedef struct KilnNativeImageStatus {
    uint32_t size, available;           /*  0, 4  size: in, the caller's struct; out, the bytes status filled */
    uint32_t images, pending;           /*  8, 12  GPU images (a diagnostic; pool 0: every one Kiln holds, retired and
                                                    kept-free ones too); keys waiting for or in upload (pool 0: all pools) */
    uint64_t gpu_bytes, uploaded, evicted, upload_bytes_last_frame; /* 16..47 */
    char reason[160];                   /* 48  why available is 0 */
    /* appended (216 bytes, 0.2.0-dev.32.25): */
    uint32_t tiles;                     /* 208 keys held: queued, uploading, uploaded or READY (pool 0: all pools) */
    uint32_t reserved;                  /* 212 0 */
} KilnNativeImageStatus;                /* 216 bytes */

typedef struct KilnNativeImageApi {
    KilnServiceHeader header;                                                                      /*  0 */
    KilnResult(KILN_CALL* pool_create)(KilnOwner owner, KilnHandle* out);                         /*  8 any thread */
    KilnResult(KILN_CALL* pool_destroy)(KilnHandle pool);                                         /* 16 any thread */
    KilnResult(KILN_CALL* supply)(KilnHandle pool, uint64_t key, uint32_t width, uint32_t height,
                                  const uint8_t* rgba8, uint32_t stride, uint32_t* status, uint32_t* why); /* 24 any thread */
    KilnResult(KILN_CALL* release)(KilnHandle pool, uint64_t key);                                /* 32 any thread */
    KilnResult(KILN_CALL* clear)(KilnHandle pool);                                                /* 40 any thread */
    KilnResult(KILN_CALL* resolve)(KilnHandle pool, uint64_t key, const void* widget,
                                   KilnNativeImageUse* out);                                      /* 48 main thread, draw pass */
    KilnResult(KILN_CALL* set_idle)(KilnHandle pool, uint32_t idle);                              /* 56 hint: hidden layer, evict first */
    KilnResult(KILN_CALL* status)(KilnHandle pool, KilnNativeImageStatus* out);                   /* 64 any thread */
} KilnNativeImageApi;                                                                              /* 72 bytes */

/* The calls (KILN_ERR_* from kiln_api.h):
 *  pool_create: KILN_OK and *out; INVALID_ARGUMENT for owner 0 or out NULL; REVOKED for an owner that is retiring. A
 *    pool can be made while images are unavailable (it then holds nothing and every key is MISSING).
 *  pool_destroy: KILN_OK (its keys go, its images retire once the GPU is done with them); NOT_FOUND for an unknown or
 *    already destroyed pool.
 *  supply: KILN_OK with *status and *why set (refusals and deferrals are KILN_OK too); INVALID_ARGUMENT for rgba8,
 *    status or why NULL; NOT_FOUND for an unknown pool. Every answer but a fresh accepted one comes before any read.
 *    Otherwise it reads (height - 1) * stride + width * 4 bytes of rgba8 before it returns (stride 0: width * 4; the
 *    caller checks its buffer holds that many) and keeps no pointer. Deferred/BUSY while the copies waiting for
 *    upload hold the largest upload heap limit seen of Kiln's memory (one copy is always taken when none waits);
 *    Deferred/OUT_OF_MEMORY when the game has no image room and none of Kiln's can go, or Kiln cannot hold the copy.
 *  release, clear: KILN_OK, also for a key not held; NOT_FOUND for an unknown pool.
 *  resolve: KILN_OK with *out filled, epoch included (out->size >= 24, set by the caller); INVALID_ARGUMENT for out
 *    NULL, a short out or widget NULL; NOT_FOUND for an unknown pool. MISSING while images are unavailable.
 *  set_idle: KILN_OK; NOT_FOUND for an unknown pool.
 *  status: KILN_OK with *out filled; pool 0 is the service as a whole; INVALID_ARGUMENT for out NULL or out->size
 *    below KILN_NATIVE_IMAGE_STATUS_V1_SIZE; NOT_FOUND for an unknown pool. It fills the largest record it knows that
 *    fits out->size (208 or 216 bytes), writes nothing past it and sets out->size to it: read tiles after checking
 *    out->size >= 216. */

#ifdef __cplusplus
}
static_assert(sizeof(KilnNativeImageUse) == 24 && offsetof(KilnNativeImageUse, ui_id) == 8 &&
                  offsetof(KilnNativeImageUse, width) == 12 && offsetof(KilnNativeImageUse, epoch) == 20,
              "KilnNativeImageUse is 24 bytes");
static_assert(sizeof(KilnNativeImageStatus) == 216 && offsetof(KilnNativeImageStatus, images) == 8 &&
                  offsetof(KilnNativeImageStatus, gpu_bytes) == 16 &&
                  offsetof(KilnNativeImageStatus, upload_bytes_last_frame) == 40 && offsetof(KilnNativeImageStatus, reason) == 48 &&
                  offsetof(KilnNativeImageStatus, tiles) == KILN_NATIVE_IMAGE_STATUS_V1_SIZE,
              "KilnNativeImageStatus is 216 bytes, tiles appended at 208");
static_assert(offsetof(KilnNativeImageApi, pool_create) == 8 && offsetof(KilnNativeImageApi, supply) == 24 &&
                  offsetof(KilnNativeImageApi, resolve) == 48 && offsetof(KilnNativeImageApi, status) == 64 &&
                  sizeof(KilnNativeImageApi) == 72,
              "KilnNativeImageApi v1 is 72 bytes");
#else
_Static_assert(sizeof(KilnNativeImageUse) == 24 && offsetof(KilnNativeImageUse, ui_id) == 8 &&
                   offsetof(KilnNativeImageUse, width) == 12 && offsetof(KilnNativeImageUse, epoch) == 20,
               "KilnNativeImageUse is 24 bytes");
_Static_assert(sizeof(KilnNativeImageStatus) == 216 && offsetof(KilnNativeImageStatus, images) == 8 &&
                   offsetof(KilnNativeImageStatus, gpu_bytes) == 16 &&
                   offsetof(KilnNativeImageStatus, upload_bytes_last_frame) == 40 && offsetof(KilnNativeImageStatus, reason) == 48 &&
                   offsetof(KilnNativeImageStatus, tiles) == KILN_NATIVE_IMAGE_STATUS_V1_SIZE,
               "KilnNativeImageStatus is 216 bytes, tiles appended at 208");
_Static_assert(offsetof(KilnNativeImageApi, pool_create) == 8 && offsetof(KilnNativeImageApi, supply) == 24 &&
                   offsetof(KilnNativeImageApi, resolve) == 48 && offsetof(KilnNativeImageApi, status) == 64 &&
                   sizeof(KilnNativeImageApi) == 72,
               "KilnNativeImageApi v1 is 72 bytes");
#endif

#endif /* KILN_NATIVE_IMAGE_H */
