// SPDX-License-Identifier: MIT
// kiln.ui: the fog shader patch's Vulkan hooks (fog_shader.cpp; docs/kiln/render.md "The fog shader patch"). vk.cpp hands
// the game these two functions for vkCreateShaderModule and vkCreateComputePipelines (the proc-address wrappers on Windows,
// inline hooks on winevulkan's exports on Wine) and calls fog_shader_after_present once per present.
#pragma once
#include <atomic>
#include <cstdint>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

namespace kui {

// The driver's own functions, as vk.cpp found them: the hooks call these, never the game's pointers.
struct FogReal {
    PFN_vkCreateShaderModule create_shader_module = nullptr;
    PFN_vkCreateComputePipelines create_compute_pipelines = nullptr;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;  // for vkDestroyShaderModule and vkDestroyPipeline when a patched shader falls back
};

// Any thread (the game's seven Task-Shader threads at start-up). With the patch off, or the call not a fog shader, they are the
// driver's function and one thread-local test.
VkResult fog_create_shader_module(const FogReal& real, VkDevice device, const VkShaderModuleCreateInfo* info,
                                  const VkAllocationCallbacks* allocator, VkShaderModule* module);
VkResult fog_create_compute_pipelines(const FogReal& real, VkDevice device, VkPipelineCache cache, uint32_t count,
                                      const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* allocator,
                                      VkPipeline* pipelines);

// vk.cpp's present hook, after the game's present: one relaxed load once the patch has said all it has to say.
extern std::atomic<bool> g_fog_watch;
void fog_shader_present();
inline void fog_shader_after_present() {
    if (g_fog_watch.load(std::memory_order_relaxed)) fog_shader_present();
}

}  // namespace kui
