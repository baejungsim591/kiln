// SPDX-License-Identifier: MIT
// kiln.content gamedata, host tests: gamedata_api.cpp (the kiln.gamedata table) as a translation unit of its own, with the Windows
// names its world-ready log line reads. gamedata_gate_writes_test.sh links it with the test's fakes of the rest of kiln.gamedata
// and reaches the table as kiln.content registers it (gd_boot).
#include <windows.h>

#include "../gamedata.h"

struct MEMORY_BASIC_INFORMATION {
    void* BaseAddress = nullptr;
    void* AllocationBase = nullptr;
    size_t RegionSize = 0;
    unsigned long Protect = 0, Type = 0;
};
constexpr unsigned long MEM_PRIVATE = 0x20000, MEM_IMAGE = 0x1000000;
inline size_t VirtualQuery(const void*, MEMORY_BASIC_INFORMATION*, size_t) { return 0; }

#include "../gamedata_api.cpp"
