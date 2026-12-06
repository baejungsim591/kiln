/* SPDX-License-Identifier: MIT
 * kiln.map v4's layer slots and structs (abi/services/kiln_map.h, kiln#184) and the internal seam kiln.ui.native_image v1
 * (abi/services/kiln_native_image.h): every size, alignment, offset and value, compiled as C11 and C++20 by
 * test-abi-headers.sh (also for Windows x64 when cc is clang) and by the native build (kiln-abi-headers, MSVC on Windows).
 * The v1-v3 members keep their offsets: a v3 caller's 96-byte table reads the same. A change here is an ABI break, never a
 * test update. */
#include <stddef.h>

#include "services/kiln_map.h"
#include "services/kiln_native_image.h"

#ifdef __cplusplus
#define KILN_TEST_ASSERT static_assert
#define KILN_TEST_ALIGNOF alignof
#else
#define KILN_TEST_ASSERT _Static_assert
#define KILN_TEST_ALIGNOF _Alignof
#endif

KILN_TEST_ASSERT(KILN_MAP_VERSION == 4u && KILN_MAP_V4_SIZE == 160u && KILN_MAP_LAYER_NAME == 128u, "kiln.map v4");
KILN_TEST_ASSERT(sizeof(KilnMapApi) == KILN_MAP_V4_SIZE && KILN_TEST_ALIGNOF(KilnMapApi) == 8, "KilnMapApi");
KILN_TEST_ASSERT(offsetof(KilnMapApi, view) == 8 && offsetof(KilnMapApi, state) == 16 && offsetof(KilnMapApi, request) == 24,
                 "KilnMapApi v1/v2");
KILN_TEST_ASSERT(offsetof(KilnMapApi, fog) == 32 && offsetof(KilnMapApi, zoom_steps) == 64 &&
                 offsetof(KilnMapApi, invalidate_markers) == 72 && offsetof(KilnMapApi, cursor) == 80 &&
                 offsetof(KilnMapApi, fog_extent) == 88, "KilnMapApi v3 and its tail (96 bytes)");
KILN_TEST_ASSERT(offsetof(KilnMapApi, layer_create) == 96 && offsetof(KilnMapApi, layer_update) == 104 &&
                 offsetof(KilnMapApi, layer_destroy) == 112 && offsetof(KilnMapApi, layer_draw_tile) == 120 &&
                 offsetof(KilnMapApi, layer_supply) == 128 && offsetof(KilnMapApi, layer_release_tile) == 136 &&
                 offsetof(KilnMapApi, layer_clear) == 144 && offsetof(KilnMapApi, layer_info) == 152, "KilnMapApi v4 slots");

KILN_TEST_ASSERT(sizeof(KilnMapLayerDesc) == 40 && KILN_TEST_ALIGNOF(KilnMapLayerDesc) == 8, "KilnMapLayerDesc");
KILN_TEST_ASSERT(offsetof(KilnMapLayerDesc, fog) == 4 && offsetof(KilnMapLayerDesc, display_name) == 8 &&
                 offsetof(KilnMapLayerDesc, sort_order) == 24 && offsetof(KilnMapLayerDesc, transparency) == 28 &&
                 offsetof(KilnMapLayerDesc, flags) == 32 && offsetof(KilnMapLayerDesc, reserved) == 36, "KilnMapLayerDesc fields");
KILN_TEST_ASSERT(sizeof(KilnMapWorldBounds) == 32 && offsetof(KilnMapWorldBounds, min_z) == 8 &&
                 offsetof(KilnMapWorldBounds, max_x) == 16 && offsetof(KilnMapWorldBounds, max_z) == 24, "KilnMapWorldBounds");
KILN_TEST_ASSERT(sizeof(KilnMapLayerFrame) == 80 && offsetof(KilnMapLayerFrame, screen) == 4 &&
                 offsetof(KilnMapLayerFrame, layer) == 8 && offsetof(KilnMapLayerFrame, view) == 16 &&
                 offsetof(KilnMapLayerFrame, frame) == 24 && offsetof(KilnMapLayerFrame, visible) == 32 &&
                 offsetof(KilnMapLayerFrame, pixels_per_metre) == 64 && offsetof(KilnMapLayerFrame, generation) == 72,
                 "KilnMapLayerFrame");
KILN_TEST_ASSERT(sizeof(KilnMapLayerInfo) == 344 && offsetof(KilnMapLayerInfo, available) == 4 &&
                 offsetof(KilnMapLayerInfo, sort_order) == 16 && offsetof(KilnMapLayerInfo, transparency) == 20 &&
                 offsetof(KilnMapLayerInfo, tiles) == 24 && offsetof(KilnMapLayerInfo, pending) == 28 &&
                 offsetof(KilnMapLayerInfo, gpu_bytes) == 32 && offsetof(KilnMapLayerInfo, uploaded) == 40 &&
                 offsetof(KilnMapLayerInfo, evicted) == 48 && offsetof(KilnMapLayerInfo, display_name) == 56 &&
                 offsetof(KilnMapLayerInfo, reason) == 184, "KilnMapLayerInfo");
KILN_TEST_ASSERT(KILN_MAP_LAYER_BELOW_FOG == 0u && KILN_MAP_LAYER_ABOVE_FOG == 1u && KILN_MAP_LAYER_HIDDEN == 1u, "layer values");
KILN_TEST_ASSERT(KILN_MAP_TILE_DRAWN == 1u && KILN_MAP_TILE_PENDING == 2u && KILN_MAP_TILE_MISSING == 3u, "tile values");
KILN_TEST_ASSERT(KILN_MAP_SUPPLY_ACCEPTED == 1u && KILN_MAP_SUPPLY_DEFERRED == 2u && KILN_MAP_SUPPLY_REFUSED == 3u,
                 "supply status values");
KILN_TEST_ASSERT(KILN_MAP_SUPPLY_WHY_NONE == 0u && KILN_MAP_SUPPLY_WHY_BAD_SIZE == 1u && KILN_MAP_SUPPLY_WHY_BAD_STRIDE == 2u &&
                 KILN_MAP_SUPPLY_WHY_TOO_LARGE == 3u && KILN_MAP_SUPPLY_WHY_NOT_READY == 4u &&
                 KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY == 5u && KILN_MAP_SUPPLY_WHY_LAYER_REMOVED == 6u &&
                 KILN_MAP_SUPPLY_WHY_BAD_KEY == 7u && KILN_MAP_SUPPLY_WHY_STALE == 8u &&
                 KILN_MAP_SUPPLY_WHY_SHORT_BUFFER == 9u && KILN_MAP_SUPPLY_WHY_BUSY == 10u, "supply reason values");

KILN_TEST_ASSERT(KILN_NATIVE_IMAGE_VERSION == 1u && KILN_NIMG_MISSING == 0u && KILN_NIMG_PENDING == 1u &&
                 KILN_NIMG_READY == 2u, "kiln.ui.native_image v1");
KILN_TEST_ASSERT(sizeof(KilnNativeImageUse) == 24 && offsetof(KilnNativeImageUse, state) == 4 &&
                 offsetof(KilnNativeImageUse, ui_id) == 8 && offsetof(KilnNativeImageUse, width) == 12 &&
                 offsetof(KilnNativeImageUse, height) == 16 && offsetof(KilnNativeImageUse, epoch) == 20, "KilnNativeImageUse");
KILN_TEST_ASSERT(sizeof(KilnNativeImageStatus) == 216 && offsetof(KilnNativeImageStatus, available) == 4 &&
                 offsetof(KilnNativeImageStatus, images) == 8 && offsetof(KilnNativeImageStatus, pending) == 12 &&
                 offsetof(KilnNativeImageStatus, gpu_bytes) == 16 && offsetof(KilnNativeImageStatus, uploaded) == 24 &&
                 offsetof(KilnNativeImageStatus, evicted) == 32 &&
                 offsetof(KilnNativeImageStatus, upload_bytes_last_frame) == 40 &&
                 offsetof(KilnNativeImageStatus, reason) == 48 && offsetof(KilnNativeImageStatus, tiles) == 208 &&
                 offsetof(KilnNativeImageStatus, reserved) == 212 && KILN_NATIVE_IMAGE_STATUS_V1_SIZE == 208u,
                 "KilnNativeImageStatus");
KILN_TEST_ASSERT(sizeof(KilnNativeImageApi) == 72 && offsetof(KilnNativeImageApi, pool_create) == 8 &&
                 offsetof(KilnNativeImageApi, pool_destroy) == 16 && offsetof(KilnNativeImageApi, supply) == 24 &&
                 offsetof(KilnNativeImageApi, release) == 32 && offsetof(KilnNativeImageApi, clear) == 40 &&
                 offsetof(KilnNativeImageApi, resolve) == 48 && offsetof(KilnNativeImageApi, set_idle) == 56 &&
                 offsetof(KilnNativeImageApi, status) == 64, "KilnNativeImageApi");

/* the v4 slots' exact signatures (a changed parameter list fails here, not only in a caller) */
static KilnResult KILN_CALL t_create(KilnOwner o, const KilnMapLayerDesc* d, KilnMapLayerDrawFn f, KilnMapLayerReleaseFn r,
                                     void* u, KilnHandle* out) { (void)o, (void)d, (void)f, (void)r, (void)u, (void)out; return KILN_OK; }
static KilnResult KILN_CALL t_supply(KilnHandle l, uint64_t g, uint64_t k, uint32_t w, uint32_t h, const uint8_t* px,
                                     uint64_t n, uint32_t st, uint32_t* s, uint32_t* y) {
    (void)l, (void)g, (void)k, (void)w, (void)h, (void)px, (void)n, (void)st, (void)s, (void)y;
    return KILN_OK;
}
static void KILN_CALL t_release(void* u) { (void)u; }
void kiln_test_map_layer_slots(KilnMapApi* api);
void kiln_test_map_layer_slots(KilnMapApi* api) {
    KilnMapLayerReleaseFn r = &t_release;
    (void)r;
    api->layer_create = &t_create;
    api->layer_supply = &t_supply;
}
