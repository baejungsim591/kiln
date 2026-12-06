/* SPDX-License-Identifier: MIT
 * kiln.ui.native_image v1 (kiln#184; INTERNAL: not in the public docs or the API reference until the owner decides):
 * Kiln-owned native GPU images for the game's own UI. kiln-ui publishes it; kiln.map (the core) looks it up lazily, the
 * first time a map layer draws. The seam between the two lanes of kiln#184, built exactly as
 * dev32/out/map-layer-design/PLAN.md section 1 specifies. It follows the public ABI rules all the same: appended slots,
 * size guards, an owner on every call that creates state.
 *
 *   supply   copies the pixels (8-bit RGBA, straight alpha, row 0 the top) for `key` of `pool` and queues them for
 *            upload; *status and *why are kiln.map's public KILN_MAP_SUPPLY_* / KILN_MAP_SUPPLY_WHY_* numbers.
 *   resolve  (the game's main thread, in a draw pass) finds the game's UI image registry from `widget` (MapCanvasDraw's
 *            scope), registers the image there once and binds it again on every use, stamps its last use with the GPU
 *            frame clock's next frame; answers READY with the UI image id for this UI frame, PENDING or MISSING. It never
 *            calls a draw function: the caller draws with ui_id.
 *   set_idle a hint: the pool's layer is hidden (its images are evicted first under pressure).
 * Pools and keys map one to one onto kiln.map's layers and tile keys.
 */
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
    uint32_t reserved;                  /* 20 */
} KilnNativeImageUse;                   /* 24 bytes */

typedef struct KilnNativeImageStatus {
    uint32_t size, available;           /*  0, 4 */
    uint32_t images, pending;           /*  8, 12  (pool 0: all pools) */
    uint64_t gpu_bytes, uploaded, evicted, upload_bytes_last_frame; /* 16..47 */
    char reason[160];                   /* 48  why available is 0 */
} KilnNativeImageStatus;                /* 208 bytes */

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

#ifdef __cplusplus
}
static_assert(sizeof(KilnNativeImageUse) == 24 && offsetof(KilnNativeImageUse, ui_id) == 8 &&
                  offsetof(KilnNativeImageUse, width) == 12 && offsetof(KilnNativeImageUse, reserved) == 20,
              "KilnNativeImageUse v1 layout");
static_assert(sizeof(KilnNativeImageStatus) == 208 && offsetof(KilnNativeImageStatus, images) == 8 &&
                  offsetof(KilnNativeImageStatus, gpu_bytes) == 16 &&
                  offsetof(KilnNativeImageStatus, upload_bytes_last_frame) == 40 &&
                  offsetof(KilnNativeImageStatus, reason) == 48,
              "KilnNativeImageStatus v1 layout");
static_assert(sizeof(KilnNativeImageApi) == 72 && offsetof(KilnNativeImageApi, pool_create) == 8 &&
                  offsetof(KilnNativeImageApi, supply) == 24 && offsetof(KilnNativeImageApi, resolve) == 48 &&
                  offsetof(KilnNativeImageApi, status) == 64,
              "KilnNativeImageApi v1 layout");
#endif
#endif
