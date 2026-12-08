// SPDX-License-Identifier: MIT
// gate: binder frame worldState (kiln.queries: per-frame reads of live state, the Gate's frame views; the game's water writes, since 0.2.0-dev.32.17)
// No frame here holds a C++ object with a destructor, as __try requires.
#include <windows.h>

#include <cstring>

#include "seh.h"

namespace kq {

bool seh_copy(uintptr_t address, void* out, size_t n) {
    if (address < 0x10000) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_ray(uintptr_t fn, void* hit, uintptr_t grid, const float* from, const float* to, const uint8_t* options, unsigned long* code) {
    // void* VoxelRay(void* hit, void* voxelGrid, const float from[4], const float to[4], const uint8_t options[4])
    using Fn = void* (*)(void*, void*, const float*, const float*, const uint8_t*);
    __try {
        reinterpret_cast<Fn>(fn)(hit, reinterpret_cast<void*>(grid), from, to, options);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_water(uintptr_t fn, void* resource, const int64_t* position, uint8_t* inside, unsigned long* code) {
    // u8 WaterInside(void* waterSimulationServer, const i64 position[3]) (Town Portals 2.0.4's is_in_water)
    using Fn = uint8_t (*)(void*, const int64_t*);
    __try {
        *inside = reinterpret_cast<Fn>(fn)(resource, position);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_water_add(uintptr_t fn, void* resource, const int64_t* position, uint32_t units, float radius, uint8_t sphere, void* result,
                   unsigned long* code) {
    // Result* Add(Result* out, Handle* sim, const i64 position[3], u32 units, f32 radius, u8 asSphere)
    using Fn = void* (*)(void*, void*, const int64_t*, uint32_t, float, uint8_t);
    __try {
        reinterpret_cast<Fn>(fn)(result, resource, position, units, radius, sphere);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_water_remove(uintptr_t fn, void* resource, const int64_t* position, uint32_t units, float radius, uint32_t* removed,
                      unsigned long* code) {
    // u32 Remove(Handle* sim, const i64 position[3], u32 units, f32 radius)
    using Fn = uint32_t (*)(void*, const int64_t*, uint32_t, float);
    __try {
        *removed = reinterpret_cast<Fn>(fn)(resource, position, units, radius);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_water_clear(uintptr_t fn, void* resource, const float* box, unsigned long* code) {
    // void ClearBox(Handle* sim, const f32 box[8])
    using Fn = void (*)(void*, const float*);
    __try {
        reinterpret_cast<Fn>(fn)(resource, box);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_fog(uintptr_t fn, void* answer, const void* query, const int64_t* position, unsigned long* code) {
    // void FogSample(void* answer, const FogQuery* query, const i64 position[3]) (EMF's FogSample; kiln#142 G2)
    using Fn = void (*)(void*, const void*, const int64_t*);
    __try {
        reinterpret_cast<Fn>(fn)(answer, query, position);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_path_defaults(uintptr_t fn, void* query) {
    using Fn = void* (*)(void*);
    __try {
        reinterpret_cast<Fn>(fn)(query);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_path_create(uintptr_t fn, void* command_buffer, uint32_t* id, const void* query) {
    using Fn = uint32_t* (*)(void*, uint32_t*, const void*);
    __try {
        reinterpret_cast<Fn>(fn)(command_buffer, id, query);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_path_result(uintptr_t fn, void* ctx, void* out, uint32_t id, bool* readable) {
    using Fn = bool (*)(void*, void*, uint32_t, bool);
    __try {
        *readable = reinterpret_cast<Fn>(fn)(ctx, out, id, false);  // acceptDirty = false: never a stale route
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_path_destroy(uintptr_t fn, void* command_buffer, uint32_t owner, uint32_t id, bool* queued) {
    using Fn = bool (*)(void*, uint32_t, uint32_t);
    __try {
        *queued = reinterpret_cast<Fn>(fn)(command_buffer, owner, id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace kq
