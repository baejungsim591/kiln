// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.ui: the fog shader patch's Vulkan hooks (kiln#203; fog_patch.h is the matcher, docs/kiln/render.md the whole picture).
//
// The game makes each compute shader on one of its Task-Shader threads with three calls in a row: vkCreateShaderModule,
// vkCreateComputePipelines (its pipeline cache, no retry that matters) and vkDestroyShaderModule (docs/re/shaders.md
// section 5). Kiln's Vulkan hooks (vk.cpp) see both creates:
//  - fog_create_shader_module: a module that looks like the fog volume's populate pass (fog::candidate, the game's memory
//    read under a fault guard) is copied, patched (fog::patch) and handed to the driver in place of the game's code. The
//    result is cached by (size, hash) with a byte compare, so the same module is patched once.
//  - fog_create_compute_pipelines: the pipeline that uses the patched module is made with a marker file around it
//    (kiln/state/fog-patch.trying). A driver error there makes the pipeline again from the game's own module in the same call.
// Four layers keep a bad patch from costing the player anything: the matcher refuses what it does not fully understand (the
// module stays the game's own); an error from the driver at the module or the pipeline falls back at once and the shader is
// remembered in kiln/state/fog-patch.off (keyed by size, hash and patch version); a start that ended while the marker existed
// adds that shader to the same list at the next start; kiln.json "ui": {"fogPatch": false} or KILN_FOG_PATCH=0 turns it off.
// A shader stays on the list until Kiln's patch version changes or the player deletes the file.
//
// Default on. It rides kiln.ui's overlay install: with the overlay's Vulkan hooks off (kiln.json ui.overlay "off",
// KILN_UI_OVERLAY=0, Streamline or OptiScaler frame generation, the overlay crash guard) nothing is hooked here and the game's
// fog is what it is today.
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "fog_patch.h"
#include "fog_shader.h"
#include "ui.h"

namespace kui {

std::atomic<bool> g_fog_watch{false};

namespace {

constexpr size_t kCacheMax = 16;            // distinct fog-volume candidates remembered (the build has one)
constexpr uint32_t kPresentsWatched = 600;  // presents after which "not found" is said, if no candidate came by

std::atomic<bool> g_on{false};
std::atomic<uint32_t> g_presents{0}, g_candidates{0}, g_patched{0};

// ---- game memory, guarded (no C++ objects in the __try frames) ----
__declspec(noinline) bool seh_candidate(const uint32_t* words, size_t count) {
    __try {
        return fog::candidate(words, count);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
__declspec(noinline) bool seh_copy(void* to, const void* from, size_t bytes) {
    __try {
        std::memcpy(to, from, bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- a shader's identity ----
struct Key {
    uint64_t size = 0, hash = 0;  // bytes of SPIR-V; FNV-1a 64 of them
    bool operator==(const Key& other) const { return size == other.size && hash == other.hash; }
};
uint64_t fnv64(const void* data, size_t bytes) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < bytes; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001b3ull;
    return h;
}
// One line of fog-patch.off and the whole of fog-patch.trying: "<size>-<hash> v<patch version>"
std::string record_of(const Key& key) {
    char b[80];
    std::snprintf(b, sizeof b, "%llu-%016llx v%u", static_cast<unsigned long long>(key.size), static_cast<unsigned long long>(key.hash),
                  fog::kPatchVersion);
    return b;
}
bool parse_record(const std::string& line, Key* key, unsigned* version) {
    unsigned long long size = 0, hash = 0;
    unsigned v = 0;
    if (std::sscanf(line.c_str(), "%llu-%llx v%u", &size, &hash, &v) != 3) return false;
    *key = Key{size, hash};
    *version = v;
    return true;
}

struct Entry {
    Key key;
    std::vector<uint32_t> original;  // the game's code, to rebuild its own module from
    std::vector<uint32_t> patched;   // empty unless the patcher said patched
    uint32_t set = UINT32_MAX, binding = UINT32_MAX;  // the lights buffer, for the log
    std::atomic<bool> usable{false};  // the patched code may be used: not on the off list, not refused since
    std::atomic<bool> told{false};    // the "patched" line was logged
};

std::mutex g_mu;  // the cache, the off list, the marker's users and the files
std::vector<std::unique_ptr<Entry>> g_cache;  // never shrinks: a pointer to an entry stays valid for the process
std::vector<Key> g_off;                       // this patch version's records
std::filesystem::path g_off_path, g_trying_path;
unsigned g_marker_users = 0;
bool g_said_cache_full = false, g_said_marker = false;

// What the game's thread made last: its module, which the next vkCreateComputePipelines should use if it is the patched one.
struct Last {
    VkShaderModule module = VK_NULL_HANDLE;
    Entry* entry = nullptr;
};
thread_local Last t_last;

void say(int level, const char* fmt, ...) {
    char b[400];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    logf(level, "ui: fog patch: %s", b);
}

std::filesystem::path state_file(const char* name) {
    char b[4096];
    size_t n = 0;
    if (!g_api || g_api->path(KILN_PATH_STATE, b, sizeof b, &n) != KILN_OK || n == 0 || n >= sizeof b) return {};
    try {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(b), n)) / name;
    } catch (...) {
        return {};
    }
}
std::string read_text(const std::filesystem::path& file) {
    if (file.empty()) return {};
    try {
        std::ifstream in(file, std::ios::binary);
        return in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string();
    } catch (...) {
        return {};
    }
}
bool write_text(const std::filesystem::path& file, const std::string& text, bool append) {
    if (file.empty()) return false;
    try {
        std::ofstream out(file, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        return bool(out);
    } catch (...) {
        return false;
    }
}
void remove_file(const std::filesystem::path& file) {
    if (file.empty()) return;
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

bool is_off(const Key& key) {  // g_mu held
    for (const Key& k : g_off)
        if (k == key) return true;
    return false;
}
// The shader is the game's own for the rest of the session and, written down, for the next starts.
void add_off(const Key& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!is_off(key)) {
        g_off.push_back(key);
        write_text(g_off_path, record_of(key) + "\n", true);
    }
    for (auto& e : g_cache)
        if (e->key == key) e->usable.store(false, std::memory_order_release);
}

// The crash marker: there exactly while a patched shader is being compiled, by however many threads.
bool marker_begin(const Key& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_marker_users == 0 && !write_text(g_trying_path, record_of(key) + "\n", false)) return false;
    ++g_marker_users;
    return true;
}
void marker_end() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_marker_users && --g_marker_users == 0) remove_file(g_trying_path);
}

// The entry for a shader module the game is about to make, or null when it is not a fog-volume candidate (the patch is off,
// or the call is not one we can read, or the cache is full). Never throws.
Entry* entry_for(const VkShaderModuleCreateInfo* info) noexcept {
    try {
        if (!g_on.load(std::memory_order_acquire) || !info || !info->pCode || info->codeSize < 20 || (info->codeSize & 3)) return nullptr;
        const size_t words = info->codeSize / 4;
        if (!seh_candidate(info->pCode, words)) return nullptr;
        std::vector<uint32_t> code(words);
        if (!seh_copy(code.data(), info->pCode, info->codeSize)) return nullptr;
        g_candidates.fetch_add(1, std::memory_order_relaxed);
        const Key key{info->codeSize, fnv64(code.data(), info->codeSize)};
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& e : g_cache)
            if (e->key == key && e->original == code) return e.get();
        if (g_cache.size() >= kCacheMax) {
            if (!g_said_cache_full) {
                g_said_cache_full = true;
                say(KILN_LOG_WARN, "more than %zu fog-volume shaders: the others stay as the game made them", kCacheMax);
            }
            return nullptr;
        }
        auto e = std::make_unique<Entry>();
        e->key = key;
        e->original = std::move(code);
        if (is_off(key)) {
            say(KILN_LOG_WARN, "a fog-volume shader (%llu B) was left as the game made it: it is on kiln/state/fog-patch.off (delete the file to try again)",
                static_cast<unsigned long long>(key.size));
        } else {
            fog::Info found;
            if (fog::patch(e->original.data(), e->original.size(), &e->patched, &found) == fog::Verdict::patched) {
                e->set = found.set;
                e->binding = found.binding;
                e->usable.store(true, std::memory_order_release);
            } else {
                say(KILN_LOG_WARN, "a fog-volume shader (%llu B) was left as the game made it: %s", static_cast<unsigned long long>(key.size), found.why);
            }
        }
        g_cache.push_back(std::move(e));
        return g_cache.back().get();
    } catch (...) {
        return nullptr;
    }
}

void told_patched(Entry& e) {
    g_patched.fetch_add(1, std::memory_order_relaxed);
    g_fog_watch.store(false, std::memory_order_relaxed);  // nothing left to say at the 600th present
    if (e.told.exchange(true)) return;
    char where[48] = "set and binding unknown";
    if (e.set != UINT32_MAX && e.binding != UINT32_MAX) std::snprintf(where, sizeof where, "set %u binding %u", e.set, e.binding);
    say(KILN_LOG_INFO, "patched the fog volume's light loop (shader %llu B, %s): mod lights' \"fog\" is honoured",
        static_cast<unsigned long long>(e.key.size), where);
}

void told_refused(const Entry& e, VkResult why) {
    say(KILN_LOG_WARN, "the driver refused the patched fog shader (%d): the game's own is used, and stays so for this shader", static_cast<int>(why));
    add_off(e.key);
}

// The pipelines of one create call, made (again) with the game's own module where the patched one was. `made`: an earlier
// call with these infos filled `pipelines` (a failed create sets what it did not make to VK_NULL_HANDLE), and what it made is
// destroyed first; otherwise `pipelines` is the game's uninitialised output and is never read. False: it could not be done
// (nothing was changed, `result` is not set).
bool remake_with_game_module(const FogReal& real, const Last& last, VkDevice device, VkPipelineCache cache, uint32_t count,
                             const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* allocator, VkPipeline* pipelines,
                             bool made, VkResult* result) {
    if (!real.gdpa) return false;
    const auto destroy_pipeline = reinterpret_cast<PFN_vkDestroyPipeline>(real.gdpa(device, "vkDestroyPipeline"));
    const auto destroy_module = reinterpret_cast<PFN_vkDestroyShaderModule>(real.gdpa(device, "vkDestroyShaderModule"));
    if (!destroy_pipeline || !destroy_module) return false;
    std::vector<VkComputePipelineCreateInfo> copy;
    try {
        copy.assign(infos, infos + count);
    } catch (...) {
        return false;
    }
    VkShaderModule own = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    create.codeSize = last.entry->original.size() * 4;
    create.pCode = last.entry->original.data();
    if (real.create_shader_module(device, &create, allocator, &own) != VK_SUCCESS) return false;
    for (VkComputePipelineCreateInfo& c : copy)
        if (c.stage.module == last.module) c.stage.module = own;
    for (uint32_t i = 0; i < count; ++i) {
        if (made && pipelines[i] != VK_NULL_HANDLE) destroy_pipeline(device, pipelines[i], allocator);
        pipelines[i] = VK_NULL_HANDLE;
    }
    *result = real.create_compute_pipelines(device, cache, count, copy.data(), allocator, pipelines);
    destroy_module(device, own, allocator);
    return true;
}

}  // namespace

// ---- start ----
void fog_shader_start() {
    const int forced = chat_env_switch("KILN_FOG_PATCH");
    const bool wanted = forced >= 0 ? forced == 1 : chat_kiln_json_option("fogPatch", true);
    g_off_path = state_file("fog-patch.off");
    g_trying_path = state_file("fog-patch.trying");
    // The game ended while a patched shader was being compiled: that shader goes on the list.
    std::error_code ec;
    if (!g_trying_path.empty() && std::filesystem::exists(g_trying_path, ec)) {
        const std::string trying = read_text(g_trying_path);
        Key key;
        unsigned version = 0;
        const bool known = parse_record(trying, &key, &version);
        if (known) write_text(g_off_path, trying.back() == '\n' ? trying : trying + "\n", true);
        remove_file(g_trying_path);
        if (known)
            say(KILN_LOG_WARN, "the game ended while its patched fog shader was being compiled last time: that shader stays as the game made it (delete kiln/state/fog-patch.off to try again)");
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_off.clear();
        const std::string off = read_text(g_off_path);
        for (size_t at = 0; at < off.size();) {
            size_t end = off.find('\n', at);
            if (end == std::string::npos) end = off.size();
            Key key;
            unsigned version = 0;
            if (parse_record(off.substr(at, end - at), &key, &version) && version == fog::kPatchVersion && !is_off(key)) g_off.push_back(key);
            at = end + 1;
        }
    }
    const bool on = wanted && overlay_drawing_on();
    g_on.store(on, std::memory_order_release);
    g_fog_watch.store(on, std::memory_order_relaxed);
    if (on) {
        say(KILN_LOG_INFO, "on (kiln.json \"ui\": {\"fogPatch\": false} or KILN_FOG_PATCH=0 turns it off)");
    } else if (!wanted) {
        say(KILN_LOG_INFO, "off (%s)", forced == 0 ? "KILN_FOG_PATCH=0" : "kiln.json ui.fogPatch");
    } else {
        say(KILN_LOG_INFO, "off (Kiln's overlay hooks are off: %s)", g_overlay_reason.c_str());
    }
}

bool fog_shader_on() { return g_on.load(std::memory_order_acquire); }

void fog_shader_present() {
    if (g_presents.fetch_add(1, std::memory_order_relaxed) + 1 < kPresentsWatched) return;
    if (!g_fog_watch.exchange(false, std::memory_order_relaxed)) return;
    // A candidate that came by has said why it was left alone; "not found" is for a build with no such shader at all.
    if (g_patched.load(std::memory_order_relaxed) == 0 && g_candidates.load(std::memory_order_relaxed) == 0)
        say(KILN_LOG_WARN, "the fog shader's light loop was not found on this game build: mod lights' \"fog\" has no effect (vanilla fog)");
}

// ---- the hooks ----
VkResult fog_create_shader_module(const FogReal& real, VkDevice device, const VkShaderModuleCreateInfo* info,
                                  const VkAllocationCallbacks* allocator, VkShaderModule* module) {
    t_last = Last{};  // the module this thread makes last is the only one its next pipeline can be about
    Entry* const entry = entry_for(info);
    if (!entry || !entry->usable.load(std::memory_order_acquire) || !module)
        return real.create_shader_module(device, info, allocator, module);
    VkShaderModuleCreateInfo patched = *info;  // pNext and flags as the game made them
    patched.codeSize = entry->patched.size() * 4;
    patched.pCode = entry->patched.data();
    const VkResult r = real.create_shader_module(device, &patched, allocator, module);
    if (r == VK_SUCCESS) {
        t_last = Last{*module, entry};
        told_patched(*entry);
        return r;
    }
    if (r == VK_ERROR_DEVICE_LOST) return r;  // not the shader's fault, and nothing would work after it
    told_refused(*entry, r);
    return real.create_shader_module(device, info, allocator, module);
}

VkResult fog_create_compute_pipelines(const FogReal& real, VkDevice device, VkPipelineCache cache, uint32_t count,
                                      const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* allocator,
                                      VkPipeline* pipelines) {
    const Last last = t_last;
    bool ours = false;
    if (last.module != VK_NULL_HANDLE && infos && pipelines)
        for (uint32_t i = 0; i < count && !ours; ++i) ours = infos[i].stage.module == last.module;
    if (!ours) return real.create_compute_pipelines(device, cache, count, infos, allocator, pipelines);
    t_last = Last{};
    if (!marker_begin(last.entry->key)) {
        // No crash marker, so no patched compile: the shader is the game's own for this start.
        bool say_it = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            say_it = !g_said_marker;
            g_said_marker = true;
        }
        if (say_it) say(KILN_LOG_WARN, "kiln/state/fog-patch.trying cannot be written: the game's own fog shader is used for this start");
        VkResult own = VK_SUCCESS;
        if (remake_with_game_module(real, last, device, cache, count, infos, allocator, pipelines, false, &own)) return own;
        return real.create_compute_pipelines(device, cache, count, infos, allocator, pipelines);  // nothing better to do
    }
    const VkResult r = real.create_compute_pipelines(device, cache, count, infos, allocator, pipelines);
    marker_end();
    if (r >= VK_SUCCESS || r == VK_ERROR_DEVICE_LOST) return r;
    told_refused(*last.entry, r);
    VkResult own = r;
    remake_with_game_module(real, last, device, cache, count, infos, allocator, pipelines, true, &own);
    return own;  // the game's own module's result, or the patched one's error when it could not be tried
}

}  // namespace kui
