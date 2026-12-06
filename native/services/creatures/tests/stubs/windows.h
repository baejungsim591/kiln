// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <chrono>
inline uint64_t g_test_tick_ms = 1000;  // a test moves the clock (prefer_test.cpp: expiry)
inline uint64_t GetTickCount64() { return g_test_tick_ms; }
struct LARGE_INTEGER { int64_t QuadPart = 0; };
inline void QueryPerformanceCounter(LARGE_INTEGER* out) {
    out->QuadPart = std::chrono::steady_clock::now().time_since_epoch().count();
}
inline void QueryPerformanceFrequency(LARGE_INTEGER* out) { out->QuadPart = 1000000000; }

// Declarations only: the marks test links layers.cpp with section GC and never calls its Windows allocation paths.
#include <cstddef>
struct SYSTEM_INFO { uint32_t dwAllocationGranularity; };
struct MEMORY_BASIC_INFORMATION { void* BaseAddress; void* AllocationBase; size_t RegionSize; uint32_t State; };
constexpr uint32_t MEM_FREE = 0x10000, MEM_RESERVE = 0x2000, MEM_COMMIT = 0x1000, MEM_RELEASE = 0x8000;
constexpr uint32_t PAGE_READWRITE = 4;
void GetSystemInfo(SYSTEM_INFO*);
size_t VirtualQuery(const void*, MEMORY_BASIC_INFORMATION*, size_t);
void* VirtualAlloc(void*, size_t, uint32_t, uint32_t);
bool VirtualFree(void*, size_t, uint32_t);
void* _aligned_malloc(size_t, size_t);
void _aligned_free(void*);
int _stricmp(const char*, const char*);
