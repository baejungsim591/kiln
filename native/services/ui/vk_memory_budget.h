// SPDX-License-Identifier: MIT
// Overlay-only memory-budget reads; no change to the game's device or enabled extensions.
#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>

namespace kui::vkmem {
inline VkDeviceSize local_size(const VkPhysicalDeviceMemoryProperties& p) {
    VkDeviceSize total = 0;
    for (uint32_t i = 0; i < p.memoryHeapCount; ++i)
        if (p.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) total += p.memoryHeaps[i].size;
    return total;
}
// Check the heap of the memory type the backend actually selected: on discrete GPUs staging/draw buffers normally
// use host memory, not VRAM. Unknown/zero budget data must fail open; the allocator remains authoritative.
inline VkDeviceSize headroom(const VkPhysicalDeviceMemoryProperties& p, const VkPhysicalDeviceMemoryBudgetPropertiesEXT& b,
                             uint32_t memory_type) {
    if (memory_type >= p.memoryTypeCount || memory_type >= VK_MAX_MEMORY_TYPES) return UINT64_MAX;
    const uint32_t heap = p.memoryTypes[memory_type].heapIndex;
    if (heap >= p.memoryHeapCount || heap >= VK_MAX_MEMORY_HEAPS || !b.heapBudget[heap]) return UINT64_MAX;
    return b.heapBudget[heap] > b.heapUsage[heap] ? b.heapBudget[heap] - b.heapUsage[heap] : VkDeviceSize{0};
}
// The size of the heap `memory_type` lives in; 0 when the type is unknown (slack() then uses its floor).
inline VkDeviceSize heap_size(const VkPhysicalDeviceMemoryProperties& p, uint32_t memory_type) {
    if (memory_type >= p.memoryTypeCount || memory_type >= VK_MAX_MEMORY_TYPES) return 0;
    const uint32_t heap = p.memoryTypes[memory_type].heapIndex;
    return heap < p.memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS ? p.memoryHeaps[heap].size : VkDeviceSize{0};
}
// How far over the driver's budget for a heap the overlay's allocation may go: max(256 MiB, an eighth of the heap). A game
// that already sits at its budget (a 4 GB card) leaves headroom 0, and Windows (WDDM) pages memory over budget out to system
// memory instead of failing, so the budget alone refused every overlay allocation there (0.2.0-dev.32.28 and before, since
// 0.2.0-dev.32.21). The check refuses only beyond this.
inline constexpr VkDeviceSize kSlackFloor = VkDeviceSize{256} << 20;
inline VkDeviceSize slack(VkDeviceSize heap_bytes) {
    const VkDeviceSize eighth = heap_bytes / 8;
    return eighth > kSlackFloor ? eighth : kSlackFloor;
}
// The overlay's rule: `bytes <= available + slack(heap_bytes)`, written so that an unreported budget (UINT64_MAX) cannot wrap.
inline bool allowed(uint64_t bytes, VkDeviceSize available, VkDeviceSize heap_bytes) {
    return bytes <= available || bytes - available <= slack(heap_bytes);
}
}
