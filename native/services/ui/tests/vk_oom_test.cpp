// SPDX-License-Identifier: MIT
// Real ImGui Vulkan backend, fake driver: allocation failure must unwind without using a partial resource,
// submitting or waiting. No Vulkan loader, GPU, game or Wine. The callback has Kiln's fail-fast contract.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <type_traits>
#include <vector>
#include "../imgui_vulkan_memory.h"
#include "../vk_memory_budget.h"
#include "../vk_external.h"
#include "../vk_swap_resources.h"
#include "../overlay_color.h"
#include "services/kiln_render.h"
#include "../../../third_party/imgui/backends/imgui_impl_vulkan.cpp"

// The extracted render-texture sample entry point receives this fake registry's descriptor ID.
namespace kui::vk {
bool external_sample(ExternalTexture id, uint64_t* tex_id) {
    if (tex_id) *tex_id = id;
    return id != 0;
}
}

namespace {
int checks = 0, errors = 0, allocations = 0, fail_at = 0, after_failure = 0;
bool failed = false;
VkResult injected_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
const char* error_call = nullptr;
bool upload_in_flight = false;
uint32_t last_output_mode = 0;
VkShaderModule last_fragment = VK_NULL_HANDLE;
VkPipeline bound_pipeline = VK_NULL_HANDLE;
std::map<VkPipeline, uint32_t> pipeline_modes;
std::map<VkPipeline, VkShaderModule> pipeline_fragments;
std::vector<uint32_t> drawn_modes;
uintptr_t next_handle = 32;
std::map<uintptr_t, std::vector<unsigned char>> live;
void check(bool ok, const char* why) {
    ++checks;
    if (!ok) { ++errors; std::fprintf(stderr, "FAIL: %s\n", why); }
}
void called() { if (failed) ++after_failure; }
VkResult result() {
    called();
    if (++allocations == fail_at) { failed = true; return injected_result; }
    return VK_SUCCESS;
}
template<class H> H handle() {
    H h = reinterpret_cast<H>(++next_handle);
    live[reinterpret_cast<uintptr_t>(h)] = {};
    return h;
}
template<class H, class I> VkResult VKAPI_CALL create(VkDevice, const I*, const VkAllocationCallbacks*, H* out) {
    const VkResult r = result();
    *out = r == VK_SUCCESS ? handle<H>() : reinterpret_cast<H>(uintptr_t{0xBAD}); // failed outputs are not owned handles
    return r;
}
template<class H> void VKAPI_CALL destroy(VkDevice, H h, const VkAllocationCallbacks*) {
    if (h) { check(!upload_in_flight, "never free a submitted upload before the game completes it"); check(live.erase(reinterpret_cast<uintptr_t>(h)) == 1, "destroyed handle was live (not twice)"); }
}
template<class F> struct Noop;
template<class R, class... A> struct Noop<R (VKAPI_PTR*)(A...)> {
    static R VKAPI_CALL call(A...) {
        called();
        if constexpr (!std::is_void_v<R>) return static_cast<R>(VK_SUCCESS);
    }
};
void callback(VkResult r) { if (r < 0) failed = true; kui::vkmem::stop_on_error(r); }
void VKAPI_CALL properties(VkPhysicalDevice, VkPhysicalDeviceProperties* p) {
    called(); *p = {}; p->limits.nonCoherentAtomSize = 64;
}
void VKAPI_CALL memory_properties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* p) {
    called(); *p = {}; p->memoryTypeCount = 2;
    p->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    p->memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    p->memoryTypes[1].heapIndex = 1;
}
template<class H> void VKAPI_CALL requirements(VkDevice, H, VkMemoryRequirements* r) {
    called(); *r = {4096, 64, 3};
}
VkResult VKAPI_CALL memory(VkDevice, const VkMemoryAllocateInfo* i, const VkAllocationCallbacks*, VkDeviceMemory* out) {
    const VkResult r = result();
    *out = r == VK_SUCCESS ? handle<VkDeviceMemory>() : reinterpret_cast<VkDeviceMemory>(uintptr_t{0xBAD});
    if (r == VK_SUCCESS) live[reinterpret_cast<uintptr_t>(*out)].resize(i->allocationSize);
    return r;
}
VkResult VKAPI_CALL map(VkDevice, VkDeviceMemory h, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** out) {
    const VkResult r = result();
    *out = r == VK_SUCCESS ? live.at(reinterpret_cast<uintptr_t>(h)).data() : nullptr;
    return r;
}
VkResult VKAPI_CALL descriptor(VkDevice, const VkDescriptorSetAllocateInfo*, VkDescriptorSet* out) {
    const VkResult r = result(); *out = r == VK_SUCCESS ? reinterpret_cast<VkDescriptorSet>(uintptr_t{9}) : VK_NULL_HANDLE;
    return r;  // owned by the pool
}
VkResult VKAPI_CALL free_descriptor(VkDevice, VkDescriptorPool, uint32_t, const VkDescriptorSet*) { return VK_SUCCESS; }
VkResult VKAPI_CALL commands(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
    const VkResult r = result(); *out = r == VK_SUCCESS ? reinterpret_cast<VkCommandBuffer>(uintptr_t{10}) : VK_NULL_HANDLE;
    return r;  // owned by the pool
}
void VKAPI_CALL free_commands(VkDevice, VkCommandPool, uint32_t, const VkCommandBuffer*) {}
VkResult VKAPI_CALL pipelines(VkDevice d, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo* i,
                             const VkAllocationCallbacks* a, VkPipeline* out) {
    last_fragment = i->pStages[1].module;
    const auto* spec = i->pStages[1].pSpecializationInfo;
    last_output_mode = 0;
    if (spec) {
        check(spec->mapEntryCount == 1 && spec->pMapEntries[0].constantID == 0 && spec->dataSize == 4,
              "HDR output mode is fragment specialization constant 0");
        std::memcpy(&last_output_mode, spec->pData, sizeof last_output_mode);
    }
    const VkResult r = create(d, i, a, out);
    if (r != VK_SUCCESS) *out = VK_NULL_HANDLE; // pipeline creation explicitly defines failed elements as null
    else { pipeline_modes[*out] = last_output_mode; pipeline_fragments[*out] = last_fragment; }
    return r;
}
void VKAPI_CALL bind_pipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline pipe) { bound_pipeline = pipe; }
void VKAPI_CALL draw_indexed(VkCommandBuffer, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {
    drawn_modes.push_back(pipeline_modes.at(bound_pipeline));
}
VkResult maybe_fail(const char* name) {
    called();
    if (error_call && std::strcmp(error_call, name) == 0) { failed = true; return injected_result; }
    return VK_SUCCESS;
}
VkResult VKAPI_CALL bind_image(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return maybe_fail("bind_image"); }
VkResult VKAPI_CALL bind_buffer(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return maybe_fail("bind_buffer"); }
VkResult VKAPI_CALL flush(VkDevice, uint32_t, const VkMappedMemoryRange*) { return maybe_fail("flush"); }
VkResult VKAPI_CALL reset_pool(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return maybe_fail("reset_pool"); }
VkResult VKAPI_CALL begin(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return maybe_fail("begin"); }
VkResult VKAPI_CALL end(VkCommandBuffer) { return maybe_fail("end"); }
VkResult VKAPI_CALL submit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
    const VkResult r = maybe_fail("submit"); if (r == VK_SUCCESS) upload_in_flight = true; return r;
}
VkResult VKAPI_CALL idle(VkQueue) {
    const VkResult r = maybe_fail("idle"); if (r == VK_SUCCESS) upload_in_flight = false; return r;
}
void functions() {
#define FAKE(n) ImGuiImplVulkanFuncs.pfn_##n = &Noop<PFN_##n>::call;
    IMGUI_VULKAN_FUNC_MAP(FAKE)
#undef FAKE
#define CREATE(n, h, i) ImGuiImplVulkanFuncs.pfn_##n = &create<h, i>;
    CREATE(vkCreateBuffer, VkBuffer, VkBufferCreateInfo)
    CREATE(vkCreateImage, VkImage, VkImageCreateInfo)
    CREATE(vkCreateImageView, VkImageView, VkImageViewCreateInfo)
    CREATE(vkCreateDescriptorPool, VkDescriptorPool, VkDescriptorPoolCreateInfo)
    CREATE(vkCreateDescriptorSetLayout, VkDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo)
    CREATE(vkCreateSampler, VkSampler, VkSamplerCreateInfo)
    CREATE(vkCreatePipelineLayout, VkPipelineLayout, VkPipelineLayoutCreateInfo)
    CREATE(vkCreateShaderModule, VkShaderModule, VkShaderModuleCreateInfo)
    CREATE(vkCreateCommandPool, VkCommandPool, VkCommandPoolCreateInfo)
#undef CREATE
#define DESTROY(n, h) ImGuiImplVulkanFuncs.pfn_##n = &destroy<h>;
    DESTROY(vkDestroyBuffer, VkBuffer)
    DESTROY(vkDestroyImage, VkImage)
    DESTROY(vkDestroyImageView, VkImageView)
    DESTROY(vkDestroyDescriptorPool, VkDescriptorPool)
    DESTROY(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout)
    DESTROY(vkDestroySampler, VkSampler)
    DESTROY(vkDestroyPipelineLayout, VkPipelineLayout)
    DESTROY(vkDestroyShaderModule, VkShaderModule)
    DESTROY(vkDestroyCommandPool, VkCommandPool)
    DESTROY(vkDestroyPipeline, VkPipeline)
    DESTROY(vkFreeMemory, VkDeviceMemory)
#undef DESTROY
    ImGuiImplVulkanFuncs.pfn_vkGetPhysicalDeviceProperties = properties;
    ImGuiImplVulkanFuncs.pfn_vkGetPhysicalDeviceMemoryProperties = memory_properties;
    ImGuiImplVulkanFuncs.pfn_vkGetBufferMemoryRequirements = requirements<VkBuffer>;
    ImGuiImplVulkanFuncs.pfn_vkGetImageMemoryRequirements = requirements<VkImage>;
    ImGuiImplVulkanFuncs.pfn_vkAllocateMemory = memory;
    ImGuiImplVulkanFuncs.pfn_vkMapMemory = map;
    ImGuiImplVulkanFuncs.pfn_vkAllocateDescriptorSets = descriptor;
    ImGuiImplVulkanFuncs.pfn_vkFreeDescriptorSets = free_descriptor;
    ImGuiImplVulkanFuncs.pfn_vkAllocateCommandBuffers = commands;
    ImGuiImplVulkanFuncs.pfn_vkFreeCommandBuffers = free_commands;
    ImGuiImplVulkanFuncs.pfn_vkCreateGraphicsPipelines = pipelines;
    ImGuiImplVulkanFuncs.pfn_vkBindImageMemory = bind_image;
    ImGuiImplVulkanFuncs.pfn_vkBindBufferMemory = bind_buffer;
    ImGuiImplVulkanFuncs.pfn_vkFlushMappedMemoryRanges = flush;
    ImGuiImplVulkanFuncs.pfn_vkResetCommandPool = reset_pool;
    ImGuiImplVulkanFuncs.pfn_vkBeginCommandBuffer = begin;
    ImGuiImplVulkanFuncs.pfn_vkEndCommandBuffer = end;
    ImGuiImplVulkanFuncs.pfn_vkQueueSubmit = submit;
    ImGuiImplVulkanFuncs.pfn_vkQueueWaitIdle = idle;
    ImGuiImplVulkanFuncs.pfn_vkCmdBindPipeline = bind_pipeline;
    ImGuiImplVulkanFuncs.pfn_vkCmdDrawIndexed = draw_indexed;
    g_FunctionsLoaded = true;
}
void reset(int at) { allocations = after_failure = 0; fail_at = at; failed = false; }
ImGui_ImplVulkan_InitInfo info() {
    ImGui_ImplVulkan_InitInfo i{};
    i.ApiVersion = VK_API_VERSION_1_0;
    i.Instance = reinterpret_cast<VkInstance>(uintptr_t{1});
    i.PhysicalDevice = reinterpret_cast<VkPhysicalDevice>(uintptr_t{2});
    i.Device = reinterpret_cast<VkDevice>(uintptr_t{3});
    i.Queue = reinterpret_cast<VkQueue>(uintptr_t{4});
    i.MinImageCount = i.ImageCount = 2; i.DescriptorPoolSize = 1024;
    i.PipelineInfoMain.RenderPass = reinterpret_cast<VkRenderPass>(uintptr_t{5});
    i.CheckVkResultFn = callback;
    return i;
}
void start() { ImGui::CreateContext(); functions(); reset(0); auto i = info(); ImGui_ImplVulkan_Init(&i); }
void finish() {
    failed = false;
    if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplVulkan_Shutdown();
    ImGui::DestroyContext();
    check(live.empty(), "all backend resources freed"); live.clear();
}
// Keep the regression runnable against the old backend too: it silently selected SDR for both HDR outputs.
template<class P> void output_mode(P& p, uint32_t mode) {
    if constexpr (requires { p.KilnOutputMode; }) p.KilnOutputMode = mode;
}
void output_pipelines() {
    for (VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                            VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}) {
        const bool floating = format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_R32G32B32A32_SFLOAT;
        check(kui::color::output_mode(format, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) == 0, "SDR format keeps original output");
        check(kui::color::output_mode(format, VK_COLOR_SPACE_HDR10_ST2084_EXT) == 1, "HDR10 selects PQ output");
        check(kui::color::output_mode(format, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) == (floating ? 2u : 0u), "only floating scRGB selects 80-nit linear output");
        check(kui::color::output_mode(format, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT) == 0, "other spaces keep existing output");
    }
    start();
    const size_t before = live.size();
    const auto sdr = ImGui_ImplVulkan_GetBackendData()->ShaderModuleFrag;
    for (uint32_t mode : {0u, 1u, 2u, 1u, 0u}) {
        auto p = info().PipelineInfoMain; output_mode(p, mode);
        ImGui_ImplVulkan_CreateMainPipeline(&p);
        const auto main = ImGui_ImplVulkan_GetBackendData()->Pipeline;
        check(pipeline_modes.at(main) == mode, "PQ and scRGB pipelines select their HDR output transfer");
        check(mode ? pipeline_fragments.at(main) != sdr : pipeline_fragments.at(main) == sdr, "SDR keeps the original shader; HDR uses its conversion shader");
        check(live.size() == before + (mode ? 1 : 0), "pipeline rebuild owns only the main and HDR-native pipelines, no temporary shader module");
    }
    finish();
    for (uint32_t mode : {1u, 2u}) for (int at : {1, 2, 3}) {
        start(); const size_t before_failure = live.size(); reset(at);
        auto p = info().PipelineInfoMain; output_mode(p, mode);
        bool caught = false;
        try { ImGui_ImplVulkan_CreateMainPipeline(&p); } catch (VkResult) { caught = true; }
        check(caught && after_failure == 0, "HDR shader/pipeline failure stops without further driver work");
        check(live.size() + (at < 3 ? 1 : 0) == before_failure, "failed HDR rebuild frees its shader and replaced pipelines; a completed main pipeline stays owned until teardown");
        finish();
    }
}
// Dependent lookup keeps the regression executable on the reviewed backend, before it could tag native captures.
template<class T> void tag_output(T set, uint32_t mode) {
    if constexpr (requires { ImGui_ImplVulkan_KilnSetTextureOutputMode(set, mode); })
        ImGui_ImplVulkan_KilnSetTextureOutputMode(set, mode);
}
namespace captured_source {
struct Gpu { VkFormat format; VkColorSpaceKHR colorspace; uint64_t ext; };
namespace krtex { struct Texture { uint32_t state = KILN_RENDER_TEXTURE_READY; void* gpu = nullptr; }; }
struct Core {
    krtex::Texture texture;
    krtex::Texture* by_image(KilnHandle image) { return image == 1 ? &texture : nullptr; }
} g_core;
std::mutex g_rt_mu;
#include "texture_sample_under_test.inc"
}
void captured_output() {
    start();
    const auto capture = reinterpret_cast<VkDescriptorSet>(uintptr_t{101});
    ImDrawList list(nullptr); // hand-built commands, no shared draw-list state or vertex uploads
    for (ImTextureID texture : {102u, 101u, 102u, 0u, 101u}) {
        ImDrawCmd cmd; cmd.ClipRect = {0, 0, 1280, 720}; cmd.ElemCount = 3;
        if (texture) cmd.TexRef = ImTextureRef(texture);
        else cmd.UserCallback = ImGui_ImplVulkan_DrawCallback_ResetRenderState;
        list.CmdBuffer.push_back(cmd);
    }
    ImDrawData dd; dd.DisplaySize = {1280, 720}; dd.FramebufferScale = {1, 1};
    dd.CmdLists.push_back(&list); dd.CmdListsCount = 1;
    auto draw = [&]() {
        drawn_modes.clear();
        ImGui_ImplVulkan_RenderDrawData(&dd, reinterpret_cast<VkCommandBuffer>(uintptr_t{10}));
    };
    for (uint32_t mode : {1u, 2u, 0u, 1u}) {
        auto p = info().PipelineInfoMain; output_mode(p, mode);
        ImGui_ImplVulkan_CreateMainPipeline(&p);
        captured_source::Gpu source{mode == 2 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_A2B10G10R10_UNORM_PACK32,
            mode == 1 ? VK_COLOR_SPACE_HDR10_ST2084_EXT : mode == 2 ? VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, 101};
        captured_source::g_core.texture.gpu = &source;
        uint64_t tex_id = 0;
        check(captured_source::texture_sample(1, &tex_id) && tex_id == 101, "real render-texture sample entry tags the native descriptor");
        draw();
        check(drawn_modes == std::vector<uint32_t>{mode, 0, mode, 0},
              "native HDR capture bypasses conversion; ordinary UI and reset callbacks retain their output mode");
        if (mode) {
            tag_output(capture, mode == 1 ? 2 : 1); draw();
            check(drawn_modes == std::vector<uint32_t>{mode, mode, mode, mode}, "only matching output-encoded textures bypass conversion");
            tag_output(capture, mode);
        }
        ImGui_ImplVulkan_RemoveTexture(capture); draw();
        check(drawn_modes == std::vector<uint32_t>{mode, mode, mode, mode}, "descriptor removal clears its native-output tag before handle reuse");
    }
    finish();
}
namespace faces_output {
struct Retired { VkPipeline pipeline = VK_NULL_HANDLE; uint64_t after = 0; };
struct Gpu {
    VkDevice device = VK_NULL_HANDLE;
    struct { PFN_vkCreateGraphicsPipelines vkCreateGraphicsPipelines = &pipelines; } fn;
    VkShaderModule vert = VK_NULL_HANDLE, frag = reinterpret_cast<VkShaderModule>(uintptr_t{20}), frag_hdr = VK_NULL_HANDLE;
    VkPipelineLayout draw_pl = VK_NULL_HANDLE;
    std::vector<std::pair<std::pair<VkRenderPass, uint32_t>, VkPipeline>> pipes;
    std::vector<Retired> retired;
};
VkShaderModule make_module(Gpu*, const uint32_t* code, size_t bytes) {
    check(code == kui::color::kFacesHdrFragSpv && bytes == sizeof kui::color::kFacesHdrFragSpv, "world faces use their HDR shader blob");
    VkShaderModule m = VK_NULL_HANDLE;
    return create<VkShaderModule, VkShaderModuleCreateInfo>(VK_NULL_HANDLE, nullptr, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}
#include "faces_pipeline_under_test.inc"
void cleanup(Gpu& g) {
    for (const auto& p : g.pipes) destroy(g.device, p.second, nullptr);
    for (const auto& p : g.retired) destroy(g.device, p.pipeline, nullptr);
    destroy(g.device, g.frag_hdr, nullptr);
    check(live.empty(), "world-face HDR test owns no leaked shader or pipeline");
}
void test() {
    Gpu g; reset(0);
    const auto pass = reinterpret_cast<VkRenderPass>(uintptr_t{10});
    std::vector<VkPipeline> variants;
    for (uint32_t mode : {0u, 1u, 2u}) {
        variants.push_back(pipeline_locked(&g, pass, 1, mode));
        check(last_output_mode == mode && last_fragment == (mode ? g.frag_hdr : g.frag), "world faces select SDR/PQ/scRGB shader and constants");
    }
    check(variants[0] != variants[1] && variants[1] != variants[2], "same render pass caches distinct output variants");
    const int before = allocations;
    check(pipeline_locked(&g, pass, 2, 1) == variants[1] && allocations == before, "world-face HDR pipeline is reused");
    pipeline_locked(&g, reinterpret_cast<VkRenderPass>(uintptr_t{11}), 3, 1);
    pipeline_locked(&g, reinterpret_cast<VkRenderPass>(uintptr_t{12}), 4, 2);
    check(g.pipes.size() == 4 && g.retired.size() == 1 && g.retired[0].pipeline == variants[0], "old output variant retires with its original pipeline");
    cleanup(g);
    for (int at : {1, 2}) {
        Gpu bad; reset(at);
        check(!pipeline_locked(&bad, pass, 1, 1) && after_failure == 0 && bad.pipes.empty(), "world-face HDR module/pipeline failure does not draw or cache a failed handle");
        reset(0); cleanup(bad);
    }
}
} // namespace faces_output
void texture_failure(int at) {
    start();
    const size_t before = live.size();
    ImTextureData tex; tex.Create(ImTextureFormat_RGBA32, 16, 16);
    reset(at);
    bool caught = false;
    try { ImGui_ImplVulkan_UpdateTexture(&tex); } catch (VkResult r) { caught = r == injected_result; }
    check(caught, "texture allocation failure returned to the overlay's fail boundary");
    check(after_failure == 0, "no driver use, submit or wait after texture failure (cleanup only)");
    check(live.size() == before, "partial texture and staging resources freed");
    check(tex.BackendUserData == nullptr && tex.TexID == ImTextureID_Invalid, "failed texture not published");
    // The pre-fix backend may have published it before the staging failure.
    if (tex.BackendUserData) ImGui_ImplVulkan_DestroyTexture(&tex);
    tex.DestroyPixels(); finish();
}
void draw_buffer_failure() {
    for (int at : {0, 3, 4}) { // control, then vertex succeeds but index buffer or its memory fails
        start(); const size_t before = live.size(); reset(at);
        ImDrawData dd; dd.DisplaySize = {1280, 720}; dd.FramebufferScale = {1, 1};
        dd.TotalVtxCount = dd.TotalIdxCount = 3;
        bool caught = false;
        try { ImGui_ImplVulkan_RenderDrawData(&dd, reinterpret_cast<VkCommandBuffer>(uintptr_t{10})); }
        catch (VkResult) { caught = true; }
        if (at) {
            check(caught && after_failure == 0, "index allocation failure stops the frame before any driver use");
            check(live.size() == before, "failed frame freed new vertex buffer when index allocation failed");
        } else {
            check(!caught && live.size() == before + 4, "successful draw keeps its vertex/index buffers for later frames");
        }
        finish();
    }
}
void upload_error(const char* name) {
    start(); const size_t before = live.size();
    ImTextureData tex; tex.Create(ImTextureFormat_RGBA32, 16, 16); reset(0); error_call = name;
    bool caught = false;
    try { ImGui_ImplVulkan_UpdateTexture(&tex); } catch (VkResult) { caught = true; }
    check(caught && after_failure == 0, "bind/map/record/submit/wait errors stop without further driver use");
    if (std::strcmp(name, "idle") == 0) {
        check(upload_in_flight && live.size() == before + 5, "a submitted upload is retained, not freed while possibly in flight");
        upload_in_flight = false; // the game's orderly device teardown has completed its work
        ImGui_ImplVulkan_DestroyTexture(&tex);
    }
    check(live.size() == before && tex.BackendUserData == nullptr, "failed operation's resources freed without leaking");
    error_call = nullptr; tex.DestroyPixels(); finish();
}
void successful_upload() {
    start(); const size_t before = live.size();
    ImTextureData tex; tex.Create(ImTextureFormat_RGBA32, 16, 16); reset(0);
    ImGui_ImplVulkan_UpdateTexture(&tex);
    check(tex.Status == ImTextureStatus_OK && tex.TexID != ImTextureID_Invalid, "successful upload still publishes its texture");
    check(live.size() == before + 3, "successful staging buffer/memory freed, image/memory/view kept");
    tex.UpdateRect = {0, 0, 2, 2}; tex.SetStatus(ImTextureStatus_WantUpdates);
    kui::vkmem::check_budget = +[](uint64_t bytes, uint32_t type) { check(bytes == 4096 && type == 1, "glyph-update preflight checks staging requirements on the host heap"); return true; };
    ImGui_ImplVulkan_UpdateTexture(&tex);
    kui::vkmem::check_budget = nullptr;
    check(tex.Status == ImTextureStatus_OK && live.size() == before + 3, "incremental glyph upload preserves texture ownership");
    ImGui_ImplVulkan_DestroyTexture(&tex);
    check(live.size() == before, "successful texture ownership is unchanged");
    tex.DestroyPixels(); finish();
    for (VkResult r : {VK_SUCCESS, VK_NOT_READY, VK_TIMEOUT}) {
        bool threw = false;
        try { kui::vkmem::stop_on_error(r); } catch (...) { threw = true; }
        check(!threw, "success and positive results do not disable drawing");
    }
}
void budget_allocation_requests() {
    start();
    ImTextureData tex; tex.Create(ImTextureFormat_RGBA32, 16, 16);
    using Request = std::pair<uint64_t, uint32_t>;
    std::vector<Request> requests;
    static std::vector<Request>* seen;
    seen = &requests;
    kui::vkmem::check_budget = +[](uint64_t bytes, uint32_t type) { seen->emplace_back(bytes, type); return true; };
    ImGui_ImplVulkan_UpdateTexture(&tex);
    check(requests == std::vector<Request>{{4096, 0}, {4096, 1}}, "preflight checks image and staging requirements on their own heaps");
    requests.clear();
    ImDrawData dd; dd.DisplaySize = {1280, 720}; dd.FramebufferScale = {1, 1};
    dd.TotalVtxCount = dd.TotalIdxCount = 3;
    ImGui_ImplVulkan_RenderDrawData(&dd, reinterpret_cast<VkCommandBuffer>(uintptr_t{10}));
    check(requests == std::vector<Request>{{4096, 1}, {4096, 1}}, "draw-buffer preflight uses host heap requirements, not VRAM");
    kui::vkmem::check_budget = nullptr;
    ImGui_ImplVulkan_DestroyTexture(&tex);
    tex.DestroyPixels(); finish();
}
void budget_tests() {
    using namespace kui::vkmem;
    VkPhysicalDeviceMemoryProperties p{};
    p.memoryHeapCount = p.memoryTypeCount = 2;
    p.memoryTypes[0].heapIndex = 0; p.memoryTypes[1].heapIndex = 1;
    p.memoryHeaps[0] = {4096, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    p.memoryHeaps[1] = {8192, 0}; // staging/draw buffers can use this host heap, but images cannot borrow it
    VkPhysicalDeviceMemoryBudgetPropertiesEXT b{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    b.heapBudget[0] = 1024; b.heapUsage[0] = 1024;
    b.heapBudget[1] = 8192;
    check(local_size(p) == 4096, "VRAM log counts only device-local heaps");
    check(heap_size(p, 0) == 4096 && heap_size(p, 1) == 8192, "the selected memory type's own heap size");
    check(heap_size(p, UINT32_MAX) == 0, "an unknown memory type has no heap size (the slack falls back to its floor)");
    check(headroom(p, b, 0) == 0, "exhausted image heap cannot borrow an unrelated host heap");
    check(headroom(p, b, 1) == 8192, "host staging/draw allocations are not refused for exhausted VRAM");
    b.heapUsage[0] = 2048;
    check(headroom(p, b, 0) == 0, "usage over budget does not wrap around");
    b.heapUsage[0] = 512;
    check(headroom(p, b, 0) == 512, "remaining budget read correctly");
    p.memoryHeaps[1].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
    check(headroom(p, b, 0) == 512, "a second local heap cannot hide exhaustion of the selected heap");
    b.heapBudget[0] = 0;
    check(headroom(p, b, 0) == UINT64_MAX, "unreported zero budget cannot disable a normal machine");
    check(headroom(p, b, UINT32_MAX) == UINT64_MAX, "unknown memory type leaves allocation failure authoritative");
    // UMA: image, staging and draw buffers all select the same device-local/host-visible heap.
    p.memoryTypes[1].heapIndex = 0; b.heapBudget[0] = 4096; b.heapUsage[0] = 2048;
    check(headroom(p, b, 0) == 2048 && headroom(p, b, 1) == 2048, "UMA allocations check the shared heap");
    check(heap_size(p, 0) == 4096 && heap_size(p, 1) == 4096, "UMA allocations size their slack by the shared heap");
    start();
    ImTextureData tex; tex.Create(ImTextureFormat_RGBA32, 16, 16);
    reset(0);
    check_budget = +[](uint64_t bytes, uint32_t type) { check(bytes == 4096 && type == 0, "preflight uses actual image requirements before allocating memory"); return false; };
    bool caught = false;
    try { ImGui_ImplVulkan_UpdateTexture(&tex); } catch (VkResult r) { caught = r == VK_ERROR_OUT_OF_DEVICE_MEMORY; }
    check(caught && failed, "budget refusal cleanly turns off the operation");
    check(allocations == 1 && after_failure == 0, "budget refusal creates only the image handle, no memory or follow-on driver work");
    check(tex.BackendUserData == nullptr, "budget refusal creates no partial texture");
    check_budget = nullptr;
    tex.DestroyPixels(); finish();
    check(allow(UINT64_MAX, 0), "missing budget extension leaves normal allocation checks in control");
}
// The overlay may go over the driver's budget by max(256 MiB, heap / 8) (the 4 GB cards of 0.2.0-dev.32.28: the game fills
// the budget, headroom is 0, and every Kiln window was gone). Exact edges, no overflow.
void budget_slack() {
    using namespace kui::vkmem;
    constexpr uint64_t MiB = uint64_t{1} << 20;
    check(slack(0) == 256 * MiB && slack(1024 * MiB) == 256 * MiB, "a small heap: the 256 MiB floor");
    check(slack(2048 * MiB) == 256 * MiB, "a 2 GiB heap: heap / 8 is the floor exactly");
    check(slack(2048 * MiB + 8) == 256 * MiB + 1, "just past 2 GiB: heap / 8 takes over");
    check(slack(4096 * MiB) == 512 * MiB && slack(24576 * MiB) == 3072 * MiB, "bigger heaps: an eighth of the heap");
    // available 0 on a 4 GiB card (the game already sits at its budget): a small overlay allocation passes
    check(allowed(1, 0, 4096 * MiB) && allowed(4096, 0, 4096 * MiB) && allowed(64 * MiB, 0, 4096 * MiB),
          "no headroom at all: a small overlay allocation is allowed");
    check(allowed(512 * MiB, 0, 4096 * MiB), "exactly the slack over the budget is allowed (4 GiB heap: 512 MiB)");
    check(!allowed(512 * MiB + 1, 0, 4096 * MiB), "one byte past the slack is refused");
    check(allowed(100 * MiB + 512 * MiB, 100 * MiB, 4096 * MiB) && !allowed(100 * MiB + 512 * MiB + 1, 100 * MiB, 4096 * MiB),
          "headroom plus the slack is the limit");
    check(allowed(256 * MiB, 0, 1024 * MiB) && !allowed(256 * MiB + 1, 0, 1024 * MiB), "a 1 GiB heap: the 256 MiB floor is the limit");
    check(allowed(256 * MiB, 0, 0) && !allowed(256 * MiB + 1, 0, 0), "an unknown heap size: the 256 MiB floor is the limit");
    check(allowed(1, 1, 4096 * MiB) && allowed(UINT64_MAX, UINT64_MAX, 0) && allowed(7, UINT64_MAX, 4096 * MiB),
          "headroom within the request needs no slack; an unreported budget (UINT64_MAX) does not overflow");
    check(!allowed(UINT64_MAX, 0, 4096 * MiB) && !allowed(UINT64_MAX, 512 * MiB, 4096 * MiB), "a request beyond everything is refused");
    // the real shape: the selected heap is 4 GiB, its budget used up (usage over budget gives headroom 0)
    VkPhysicalDeviceMemoryProperties p{};
    p.memoryHeapCount = p.memoryTypeCount = 1;
    p.memoryHeaps[0] = {4096 * MiB, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    VkPhysicalDeviceMemoryBudgetPropertiesEXT b{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    b.heapBudget[0] = 3600 * MiB; b.heapUsage[0] = 3700 * MiB;
    check(headroom(p, b, 0) == 0 && allowed(128 * MiB, headroom(p, b, 0), heap_size(p, 0)),
          "a GTX 1650 shaped heap (4 GiB, game over its budget): the overlay's 128 MiB still goes ahead");
}
void swap_teardown() {
    struct Swap {
        bool ready = false, submitted = false;
        uint32_t pending_fences = 0;
        VkRenderPass pass = VK_NULL_HANDLE;
        std::vector<VkFramebuffer> framebuffers;
        std::vector<VkImageView> views;
        std::vector<VkFence> fences;
        std::vector<VkSemaphore> done;
        std::vector<VkCommandBuffer> commands;
        std::vector<VkImage> images;
    };
    struct Device {
        VkDevice device = reinterpret_cast<VkDevice>(uintptr_t{3});
        VkCommandPool pool = reinterpret_cast<VkCommandPool>(uintptr_t{4});
        VkRenderPass imgui_pass = VK_NULL_HANDLE;
        struct {
            PFN_vkWaitForFences vkWaitForFences = nullptr;
            PFN_vkDestroyFramebuffer vkDestroyFramebuffer = &destroy<VkFramebuffer>;
            PFN_vkDestroyImageView vkDestroyImageView = &destroy<VkImageView>;
            PFN_vkDestroyFence vkDestroyFence = &destroy<VkFence>;
            PFN_vkDestroySemaphore vkDestroySemaphore = &destroy<VkSemaphore>;
            PFN_vkDestroyRenderPass vkDestroyRenderPass = &destroy<VkRenderPass>;
            PFN_vkFreeCommandBuffers vkFreeCommandBuffers = +[](VkDevice, VkCommandPool, uint32_t n, const VkCommandBuffer* buffers) {
                for (uint32_t i = 0; i < n; ++i) destroy<VkCommandBuffer>(VK_NULL_HANDLE, buffers[i], nullptr);
            };
        } fn;
    } d;
    struct Completion {
        int waits = 0, completed = 0;
        VkResult result = VK_SUCCESS;
        VkResult wait_fences(VkDevice, const std::vector<VkFence>& fences, PFN_vkWaitForFences) {
            ++waits;
            if (result < 0) return result;
            completed += static_cast<int>(fences.size()); upload_in_flight = false;
            return result;
        }
        void fence_waited(VkFence) { ++completed; }
    } external;
    auto make_swap = [] {
        Swap s; s.ready = s.submitted = true; s.pending_fences = 1;
        s.pass = handle<VkRenderPass>();
        s.views = {handle<VkImageView>(), VK_NULL_HANDLE};
        s.framebuffers = {handle<VkFramebuffer>(), VK_NULL_HANDLE};
        s.fences = {handle<VkFence>(), VK_NULL_HANDLE};
        s.done = {handle<VkSemaphore>(), VK_NULL_HANDLE};
        s.commands = {handle<VkCommandBuffer>()};
        return s;
    };
    auto s = make_swap();
    const size_t before = live.size();
    upload_in_flight = true;
    check(!kui::vkswap::destroy_resources(d, s, external, true), "failed-overlay swapchain recreation defers submitted resources");
    check(live.size() == before && s.submitted && external.completed == 0 && external.waits == 0,
          "retired swapchain retains all handles and completion markers, without waits");
    upload_in_flight = false; // the game's valid vkDestroyDevice requires all submitted work complete
    check(kui::vkswap::destroy_resources(d, s, external, true, true), "game device teardown frees retained resources");
    check(live.empty() && external.waits == 0, "device teardown frees exactly once without querying/waiting after failure");
    kui::vkswap::destroy_resources(d, s, external, true, true);
    check(live.empty(), "repeat cleanup does not double destroy");
    s = make_swap(); s.ready = s.submitted = false; // partial, unsubmitted allocation chain
    check(kui::vkswap::destroy_resources(d, s, external, true) && live.empty(), "partial swap resources free immediately after failure");
    s = make_swap(); upload_in_flight = true;
    check(kui::vkswap::destroy_resources(d, s, external, false) && live.empty() && external.waits == 1,
          "normal submitted teardown still waits before freeing");
    s = make_swap(); upload_in_flight = true; failed = false;
    const size_t submitted_handles = live.size();
    external.result = VK_ERROR_OUT_OF_HOST_MEMORY;
    check(!kui::vkswap::destroy_resources(d, s, external, false, false, +[](VkResult r) {
        check(r == VK_ERROR_OUT_OF_HOST_MEMORY, "teardown forwards the wait error to the overlay"); failed = true;
    }), "failed teardown wait retains submitted resources");
    check(failed && live.size() == submitted_handles && external.waits == 2,
          "failed wait latches drawing off, with no freeing or second device call");
    std::vector<Swap> retired;
    retired.push_back(std::move(s)); kui::vkswap::clear_resources(s);
    check(!s.submitted && !s.pass && s.commands.empty(), "retirement transfers handle ownership out of the live swapchain");
    kui::vkswap::destroy_resources(d, s, external, true);
    upload_in_flight = false;
    kui::vkswap::destroy_resources(d, retired.front(), external, true, true);
    check(live.empty() && external.waits == 2, "retired resources are freed once at game teardown, without another wait");
    failed = false;
}
void external_failure() {
    struct Ops final : kui::vkext::Ops {
        bool live_view = false;
        VkDevice device() const override { return reinterpret_cast<VkDevice>(uintptr_t{3}); }
        bool create_view(const VkImageViewCreateInfo&, VkImageView* out) override {
            live_view = true; *out = reinterpret_cast<VkImageView>(uintptr_t{44}); return true;
        }
        void destroy_view(VkImageView) override { check(live_view, "partial external view destroyed once"); live_view = false; }
        uint64_t add_texture(VkImageView, VkImageLayout) override { return 0; }
        void remove_texture(uint64_t) override { check(false, "no set to remove after failed allocation"); }
    } ops;
    kui::vkext::Registry registry;
    kui::vkext::Desc d;
    d.device = ops.device(); d.image = reinterpret_cast<VkImage>(uintptr_t{11});
    d.extent = {16, 16}; d.format = d.view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    const auto id = registry.add(d);
    registry.prepare(ops);
    check(!ops.live_view, "external descriptor failure frees its new view without polling or waiting");
    check(registry.state(id) == kui::vkext::State::failed, "external image is not published ready");
    const auto serial = registry.begin_frame(ops.device());
    const auto fence = reinterpret_cast<VkFence>(uintptr_t{55});
    registry.submitted(ops.device(), fence, +[](VkDevice, VkFence) -> VkResult {
        check(false, "no completion poll after drawing failed"); return VK_SUCCESS;
    });
    registry.end_frame(false);
    registry.stop_polling();
    check(!registry.done(serial), "stopped polls do not pretend an in-flight image is complete");
    registry.fence_waited(fence); // game's orderly teardown completes it, with no new driver wait of Kiln's
    check(registry.done(serial), "teardown forgets a completed fence without querying a destroyed handle");
}
} // namespace
int main() {
    output_pipelines(); captured_output(); faces_output::test();
    for (uint32_t mode : {1u, 2u}) for (int at = 1; at <= 15; ++at) {
        ImGui::CreateContext(); functions(); reset(at); auto i = info(); output_mode(i.PipelineInfoMain, mode);
        bool caught = false;
        try { ImGui_ImplVulkan_Init(&i); } catch (VkResult) { caught = true; }
        check(caught && after_failure == 0, "HDR init failure, including native passthrough pipeline, stops further driver work");
        check(ImGui::GetIO().BackendRendererUserData == nullptr, "failed HDR init releases both pipelines and detaches backend");
        finish();
    }
    successful_upload(); budget_allocation_requests(); budget_tests(); budget_slack(); external_failure(); draw_buffer_failure(); swap_teardown();
    for (VkResult r : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_VALIDATION_FAILED_EXT, VK_ERROR_DEVICE_LOST, VK_ERROR_UNKNOWN}) {
        injected_result = r; texture_failure(2);
    }
    injected_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    for (const char* name : {"bind_image", "bind_buffer", "flush", "reset_pool", "begin", "end", "submit", "idle"}) upload_error(name);
    for (int at = 1; at <= 7; ++at) texture_failure(at); // image, memory, view, descriptor, staging buffer/memory, map
    for (int at = 1; at <= 13; ++at) {
        ImGui::CreateContext(); functions(); reset(at); auto i = info();
        bool caught = false;
        try { ImGui_ImplVulkan_Init(&i); } catch (VkResult) { caught = true; }
        check(caught, "init allocation failure returned to fail boundary");
        check(after_failure == 0, "no driver use after init failure (cleanup only)");
        check(ImGui::GetIO().BackendRendererUserData == nullptr, "failed init detached and freed partial backend");
        finish();
    }
    start();
    for (int at = 1; at <= 2; ++at) {
        VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; VkDeviceSize size = 0;
        const size_t before = live.size(); reset(at);
        try { CreateOrResizeBuffer(b, m, size, 256, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT); } catch (VkResult) {}
        check(after_failure == 0, "no driver use after draw-buffer failure");
        check(live.size() == before && !b && !m && !size, "partial draw buffer freed and cleared");
    }
    finish();
    std::printf("vk_oom: %d checks, %d failures\n", checks, errors);
    return errors ? 1 : 0;
}
