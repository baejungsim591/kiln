// SPDX-License-Identifier: MIT
// gate: binder frame worldState (kiln.queries: per-frame reads of live state, the Gate's frame views; the game's water writes, since 0.2.0-dev.32.17)
#ifndef KILN_QUERIES_SEH_H
#define KILN_QUERIES_SEH_H
#include <cstddef>
#include <cstdint>

namespace kq {
// Structured-exception guards around every read of game memory and every call into the game. False: it faulted.
bool seh_copy(uintptr_t address, void* out, size_t n);
bool seh_ray(uintptr_t fn, void* hit, uintptr_t grid, const float* from, const float* to, const uint8_t* options, unsigned long* code);
// queries/WaterInside(resource, const i64 position[3]): *inside is its answer (since 0.2.0-dev.32.14)
bool seh_water(uintptr_t fn, void* resource, const int64_t* position, uint8_t* inside, unsigned long* code);
// The water writes (since 0.2.0-dev.32.17; InArea is called through seh_water, the same shape). False: it faulted.
// queries/WaterAdd(void* result, resource, const i64 position[3], u32 units, f32 radius, u8 asSphere); result is the
// caller's scratch (kWaterAddResultBytes, 16-byte aligned)
bool seh_water_add(uintptr_t fn, void* resource, const int64_t* position, uint32_t units, float radius, uint8_t sphere, void* result,
                   unsigned long* code);
// queries/WaterRemove(resource, const i64 position[3], u32 units, f32 radius) -> u32 units removed
bool seh_water_remove(uintptr_t fn, void* resource, const int64_t* position, uint32_t units, float radius, uint32_t* removed,
                      unsigned long* code);
// queries/WaterClearBox(resource, const f32 box[8]); box 16-byte aligned
bool seh_water_clear(uintptr_t fn, void* resource, const float* box, unsigned long* code);
// queries/FogSample(void* answer, const FogQuery* query, const i64 position[3]) (kiln#142 G2); answer is the caller's
// scratch (kFogAnswerBytes, 16-byte aligned). False: it faulted.
bool seh_fog(uintptr_t fn, void* answer, const void* query, const int64_t* position, unsigned long* code);
}  // namespace kq
#endif

namespace kq {
// The game's path query calls (chapter 02 section 2.1). False: the call faulted.
bool seh_path_defaults(uintptr_t fn, void* query);
bool seh_path_create(uintptr_t fn, void* command_buffer, uint32_t* id, const void* query);
bool seh_path_result(uintptr_t fn, void* ctx, void* out, uint32_t id, bool* readable);
bool seh_path_destroy(uintptr_t fn, void* command_buffer, uint32_t owner, uint32_t id, bool* queued);
}  // namespace kq
