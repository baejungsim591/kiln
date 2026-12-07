// SPDX-License-Identifier: MIT
// Host test of the fog shader patch's Vulkan hooks (fog_shader.cpp, kiln#203) over a fake driver and a temporary kiln/state
// folder (fog_host/windows.h stands in for the Windows calls). Each case runs in a child process of its own (the hooks keep
// their state per process, as in the game). usage: fog_shader_test FIXTURES_DIR KILN_SHADERS_BUILD_DIR WORK_DIR
#include <sys/wait.h>
#include <unistd.h>

#include <cstdarg>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../fog_shader.cpp"

namespace kui {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
std::vector<std::string> g_log;
void logf(int, const char* fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    g_log.push_back(b);
}
int g_json_fog = -1;  // kiln.json "ui": {"fogPatch": ...}: -1 absent, 0 false, 1 true
int chat_env_switch(const char* name) {
    char env[8]{};
    const DWORD n = GetEnvironmentVariableA(name, env, sizeof env);
    return n != 1 ? -1 : env[0] == '1' ? 1 : env[0] == '0' ? 0 : -1;
}
bool chat_kiln_json_option(const char* key, bool fallback) {
    return std::string(key) == "fogPatch" && g_json_fog >= 0 ? g_json_fog == 1 : fallback;
}
}  // namespace kui

namespace {
namespace fs = std::filesystem;
using namespace kui;

std::string g_fixtures, g_kiln_shaders;
fs::path g_state;
int g_failed = 0;
#define EXPECT(cond)                                                                   \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            ++g_failed;                                                                \
            std::printf("  FAIL line %d: %s\n", __LINE__, #cond);                      \
        }                                                                              \
    } while (0)

KilnResult KILN_CALL fake_path(int32_t kind, char* buffer, size_t capacity, size_t* out_len) {
    if (kind != KILN_PATH_STATE) return KILN_ERR_NOT_FOUND;
    const std::string s = g_state.string();
    *out_len = s.size();
    if (!buffer || capacity < s.size()) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, s.data(), s.size());
    return KILN_OK;
}

std::vector<uint32_t> read_words(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> w(bytes.size() / 4);
    std::memcpy(w.data(), bytes.data(), w.size() * 4);
    return w;
}
std::string text_of(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string("(none)");
}
unsigned logged(const std::string& part) {
    unsigned n = 0;
    for (const auto& line : g_log) n += line.find(part) != std::string::npos;
    return n;
}

// ---- the fake driver ----
struct Driver {
    struct ModuleCall { std::vector<uint32_t> code; VkShaderModule handle; VkResult result; };
    struct PipeCall { VkShaderModule module; std::string marker; VkResult result; };
    std::vector<ModuleCall> modules;
    std::vector<PipeCall> pipelines;
    std::vector<VkShaderModule> destroyed_modules;
    std::vector<VkPipeline> destroyed_pipelines;
    std::function<VkResult(const std::vector<uint32_t>&)> module_result = [](const std::vector<uint32_t>&) { return VK_SUCCESS; };
    std::function<VkResult(size_t call)> pipeline_result = [](size_t) { return VK_SUCCESS; };
    uint64_t next = 0x1000;
    std::vector<uint32_t> last_code;
} D;

VkShaderModule handle(uint64_t v) { return reinterpret_cast<VkShaderModule>(static_cast<uintptr_t>(v)); }
VkResult fake_create_module(VkDevice, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks*, VkShaderModule* out) {
    std::vector<uint32_t> code(info->codeSize / 4);
    std::memcpy(code.data(), info->pCode, info->codeSize);
    const VkResult r = D.module_result(code);
    *out = r == VK_SUCCESS ? handle(D.next += 16) : VK_NULL_HANDLE;
    D.modules.push_back({code, *out, r});
    return r;
}
VkResult fake_create_pipelines(VkDevice, VkPipelineCache, uint32_t count, const VkComputePipelineCreateInfo* infos,
                               const VkAllocationCallbacks*, VkPipeline* out) {
    const size_t call = D.pipelines.size();
    const VkResult r = D.pipeline_result(call);
    D.pipelines.push_back({infos[0].stage.module, text_of(g_state / "fog-patch.trying"), r});
    for (uint32_t i = 0; i < count; ++i) out[i] = r == VK_SUCCESS ? reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x9000 + call)) : VK_NULL_HANDLE;
    if (r != VK_SUCCESS && call == 0 && count) out[0] = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x7777));  // one it did make
    return r;
}
void fake_destroy_module(VkDevice, VkShaderModule m, const VkAllocationCallbacks*) { D.destroyed_modules.push_back(m); }
void fake_destroy_pipeline(VkDevice, VkPipeline p, const VkAllocationCallbacks*) { D.destroyed_pipelines.push_back(p); }
PFN_vkVoidFunction fake_gdpa(VkDevice, const char* name) {
    if (!std::strcmp(name, "vkDestroyShaderModule")) return reinterpret_cast<PFN_vkVoidFunction>(&fake_destroy_module);
    if (!std::strcmp(name, "vkDestroyPipeline")) return reinterpret_cast<PFN_vkVoidFunction>(&fake_destroy_pipeline);
    return nullptr;
}
const FogReal kReal = {&fake_create_module, &fake_create_pipelines, &fake_gdpa};

VkShaderModuleCreateInfo info_of(const std::vector<uint32_t>& w) {
    VkShaderModuleCreateInfo i{};
    i.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    i.codeSize = w.size() * 4;
    i.pCode = w.data();
    return i;
}
// The game's three calls: a module, then a pipeline made from it. Returns the pipeline call's result.
VkResult game_makes(const std::vector<uint32_t>& code, VkShaderModule* module = nullptr, VkPipeline* pipeline = nullptr) {
    const VkShaderModuleCreateInfo info = info_of(code);
    VkShaderModule m = VK_NULL_HANDLE;
    const VkResult r = fog_create_shader_module(kReal, nullptr, &info, nullptr, &m);
    if (module) *module = m;
    if (r != VK_SUCCESS) return r;
    VkComputePipelineCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    ci.stage.module = m;
    VkPipeline p = VK_NULL_HANDLE;
    const VkResult pr = fog_create_compute_pipelines(kReal, nullptr, VK_NULL_HANDLE, 1, &ci, nullptr, &p);
    if (pipeline) *pipeline = p;
    return pr;
}

// ---- the cases ----
std::vector<uint32_t> fog_module() { return read_words(g_fixtures + "/fog_min.spv"); }
std::string key_record(const std::vector<uint32_t>& w) {
    char b[80];
    std::snprintf(b, sizeof b, "%zu-%016llx v%u", w.size() * 4, static_cast<unsigned long long>(fnv64(w.data(), w.size() * 4)), fog::kPatchVersion);
    return b;
}
size_t patched_size() {
    std::vector<uint32_t> out;
    const auto w = fog_module();
    fog::patch(w.data(), w.size(), &out, nullptr);
    return out.size() * 4;
}
void start() { fog_shader_start(); }

void case_switches() {
    const auto w = fog_module();
    setenv("KILN_FOG_PATCH", "0", 1);
    start();
    EXPECT(!fog_shader_on());
    EXPECT(logged("off (KILN_FOG_PATCH=0)") == 1);
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == w);  // the game's own, untouched
    setenv("KILN_FOG_PATCH", "1", 1);  // the environment wins over kiln.json
    g_json_fog = 0;
    start();
    EXPECT(fog_shader_on());
    unsetenv("KILN_FOG_PATCH");
    start();  // kiln.json false
    EXPECT(!fog_shader_on() && logged("off (kiln.json ui.fogPatch)") == 1);
    g_json_fog = -1;
    start();  // the default is on
    EXPECT(fog_shader_on() && logged("on (") >= 1);
    g_overlay_mode = OverlayMode::drawing_off;
    g_overlay_reason = "the overlay's drawing is off: KILN_UI_OVERLAY=0";
    start();  // the overlay's hooks are off: so is this
    EXPECT(!fog_shader_on() && logged("Kiln's overlay hooks are off: the overlay's drawing is off: KILN_UI_OVERLAY=0") == 1);
}

void case_patched() {
    start();
    const auto w = fog_module();
    VkShaderModule m = VK_NULL_HANDLE;
    VkPipeline p = VK_NULL_HANDLE;
    EXPECT(game_makes(w, &m, &p) == VK_SUCCESS);
    EXPECT(D.modules.size() == 1 && D.modules[0].code.size() * 4 == patched_size());  // the driver was given the patched code
    EXPECT(D.modules[0].code != w);
    EXPECT(D.pipelines.size() == 1 && D.pipelines[0].module == m && D.pipelines[0].module == D.modules[0].handle);
    EXPECT(D.pipelines[0].marker == key_record(w) + "\n");            // the crash marker was there during the compile
    EXPECT(!fs::exists(g_state / "fog-patch.trying"));                 // and is gone
    EXPECT(!fs::exists(g_state / "fog-patch.off"));
    EXPECT(logged("patched the fog volume's light loop (shader 3008 B, set 2 binding 33)") == 1);
    EXPECT(!g_fog_watch.load());  // nothing left to say at the 600th present
    // the same module again: the cached patch, the line not repeated
    D.modules.clear();
    D.pipelines.clear();
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code.size() * 4 == patched_size());
    EXPECT(logged("patched the fog volume's light loop") == 1);
    // other shaders go straight through, the game's own bytes: Kiln's light module is no candidate
    D.modules.clear();
    D.pipelines.clear();
    const auto other = read_words(g_kiln_shaders + "/kiln_light.spv");
    EXPECT(game_makes(other) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == other);
    EXPECT(D.pipelines.size() == 1 && D.pipelines[0].marker == "(none)");
}

void case_no_site_is_logged_once() {
    start();
    const auto w = read_words(g_fixtures + "/fog_min_flags_in_branch.spv");
    EXPECT(game_makes(w) == VK_SUCCESS && game_makes(w) == VK_SUCCESS);
    EXPECT(D.modules.size() == 2 && D.modules[0].code == w && D.modules[1].code == w);
    EXPECT(logged("a fog-volume shader (3008 B) was left as the game made it: no light sum") == 1);
    EXPECT(logged("patched the fog") == 0 && g_fog_watch.load());  // still watching: nothing was patched
    for (int i = 0; i < 700; ++i) fog_shader_after_present();
    EXPECT(logged("was not found") == 0);  // a candidate came by and said why it was left alone
}

void case_module_refused() {
    start();
    const auto w = fog_module();
    D.module_result = [&](const std::vector<uint32_t>& code) { return code == w ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED; };
    EXPECT(game_makes(w) == VK_SUCCESS);
    EXPECT(D.modules.size() == 2 && D.modules[0].result == VK_ERROR_INITIALIZATION_FAILED && D.modules[1].code == w);  // then the game's own
    EXPECT(text_of(g_state / "fog-patch.off") == key_record(w) + "\n");
    EXPECT(logged("the driver refused the patched fog shader (-3)") == 1);
    EXPECT(D.pipelines.size() == 1 && D.pipelines[0].marker == "(none)" && D.pipelines[0].module == D.modules[1].handle);
    D.modules.clear();
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == w);  // it stays so for this session
}

void case_device_lost() {
    start();
    const auto w = fog_module();
    D.module_result = [&](const std::vector<uint32_t>&) { return VK_ERROR_DEVICE_LOST; };
    EXPECT(game_makes(w) == VK_ERROR_DEVICE_LOST);
    EXPECT(D.modules.size() == 1 && !fs::exists(g_state / "fog-patch.off"));  // not the shader's fault: no retry, no record
}

void case_pipeline_refused() {
    start();
    const auto w = fog_module();
    D.pipeline_result = [](size_t call) { return call == 0 ? VK_ERROR_INITIALIZATION_FAILED : VK_SUCCESS; };
    VkShaderModule patched_module = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    EXPECT(game_makes(w, &patched_module, &pipeline) == VK_SUCCESS);
    EXPECT(D.modules.size() == 2 && D.modules[0].code.size() * 4 == patched_size() && D.modules[1].code == w);  // the game's own, made again
    EXPECT(D.pipelines.size() == 2 && D.pipelines[0].module == patched_module && D.pipelines[1].module == D.modules[1].handle);
    EXPECT(D.pipelines[0].marker == key_record(w) + "\n" && D.pipelines[1].marker == "(none)" && !fs::exists(g_state / "fog-patch.trying"));
    EXPECT(D.destroyed_modules.size() == 1 && D.destroyed_modules[0] == D.modules[1].handle);  // its own temporary module
    EXPECT(D.destroyed_pipelines.size() == 1);                                                    // what the failed call did make
    EXPECT(pipeline == reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x9000 + 1)));         // the second call's pipeline
    EXPECT(text_of(g_state / "fog-patch.off") == key_record(w) + "\n");
    EXPECT(logged("the driver refused the patched fog shader (-3)") == 1);
    D.modules.clear();
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == w);  // the next time: the game's own at once
}

void case_off_list() {
    const auto w = fog_module();
    // an earlier start's record of this shader, one of a patch version that is gone, one that is not a record at all
    std::ofstream(g_state / "fog-patch.off") << key_record(w) << "\n" << "3008-0000000000000000 v0\nnot a record\n";
    start();
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == w);
    EXPECT(logged("it is on kiln/state/fog-patch.off (delete the file to try again)") == 1);
}

void case_old_version_ignored() {
    const auto w = fog_module();
    std::ofstream(g_state / "fog-patch.off") << "3008-" << key_record(w).substr(5, 16) << " v0\n";
    start();
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules[0].code.size() * 4 == patched_size());  // a Kiln update tries again
}

void case_crash_marker() {
    const auto w = fog_module();
    std::ofstream(g_state / "fog-patch.trying") << key_record(w) << "\n";  // the last start ended inside the compile
    start();
    EXPECT(!fs::exists(g_state / "fog-patch.trying"));
    EXPECT(text_of(g_state / "fog-patch.off") == key_record(w) + "\n");
    EXPECT(logged("the game ended while its patched fog shader was being compiled last time") == 1);
    EXPECT(game_makes(w) == VK_SUCCESS && D.modules[0].code == w);
    std::ofstream(g_state / "fog-patch.trying") << "garbage";  // a marker nothing can be learnt from goes without a record
    start();
    EXPECT(!fs::exists(g_state / "fog-patch.trying") && logged("the game ended while") == 1);
}

void case_marker_not_writable() {
    g_state = g_state / "no" / "such" / "folder";  // kiln/state cannot be written
    start();
    const auto w = fog_module();
    VkShaderModule patched_module = VK_NULL_HANDLE;
    EXPECT(game_makes(w, &patched_module) == VK_SUCCESS);
    EXPECT(D.modules.size() == 2 && D.modules[1].code == w);              // the module the pipeline is made from is the game's own
    EXPECT(D.pipelines.size() == 1 && D.pipelines[0].module == D.modules[1].handle && D.pipelines[0].module != patched_module);
    EXPECT(logged("fog-patch.trying cannot be written") == 1);
    EXPECT(D.destroyed_pipelines.empty());
    // the game's output array holds whatever was there before the call: nothing in it is Kiln's to destroy
    const VkShaderModuleCreateInfo info = info_of(w);
    VkShaderModule m = VK_NULL_HANDLE;
    EXPECT(fog_create_shader_module(kReal, nullptr, &info, nullptr, &m) == VK_SUCCESS && m == D.modules[2].handle);
    VkComputePipelineCreateInfo ci{};
    ci.stage.module = m;
    VkPipeline p = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0xBAD0BAD0));
    EXPECT(fog_create_compute_pipelines(kReal, nullptr, VK_NULL_HANDLE, 1, &ci, nullptr, &p) == VK_SUCCESS);
    EXPECT(D.destroyed_pipelines.empty());
    EXPECT(D.pipelines.size() == 2 && D.pipelines[1].module == D.modules[3].handle && D.modules[3].code == w);
}

// The game passes back what it was handed: an already-patched module is never patched again (fog_patch_test checks the
// patcher's verdict; here the hooks hand the driver those bytes unchanged).
void case_patched_input_not_repatched() {
    start();
    std::vector<uint32_t> once;
    const auto w = fog_module();
    EXPECT(fog::patch(w.data(), w.size(), &once, nullptr) == fog::Verdict::patched);
    EXPECT(game_makes(once) == VK_SUCCESS && D.modules.size() == 1 && D.modules[0].code == once);
    EXPECT(logged("was left as the game made it: the game reads flag bits 8-15") == 1);
}

void case_other_thread() {
    start();
    const auto w = fog_module();
    const VkShaderModuleCreateInfo info = info_of(w);
    VkShaderModule m = VK_NULL_HANDLE;
    EXPECT(fog_create_shader_module(kReal, nullptr, &info, nullptr, &m) == VK_SUCCESS);
    VkComputePipelineCreateInfo ci{};
    ci.stage.module = m;
    VkPipeline p = VK_NULL_HANDLE;
    std::thread([&] { EXPECT(fog_create_compute_pipelines(kReal, nullptr, VK_NULL_HANDLE, 1, &ci, nullptr, &p) == VK_SUCCESS); }).join();
    EXPECT(D.pipelines.size() == 1 && D.pipelines[0].marker == "(none)");  // another thread's module is not this thread's business
    // and a module made after it clears the first: its pipeline is not the patched one's
    VkShaderModule m2 = VK_NULL_HANDLE;
    const auto other = read_words(g_kiln_shaders + "/kiln_light.spv");
    const VkShaderModuleCreateInfo info2 = info_of(other);
    EXPECT(fog_create_shader_module(kReal, nullptr, &info2, nullptr, &m2) == VK_SUCCESS);
    ci.stage.module = m;
    EXPECT(fog_create_compute_pipelines(kReal, nullptr, VK_NULL_HANDLE, 1, &ci, nullptr, &p) == VK_SUCCESS);
    EXPECT(D.pipelines.size() == 2 && D.pipelines[1].marker == "(none)");
}

void case_not_found_at_600() {
    start();
    for (int i = 0; i < 599; ++i) fog_shader_after_present();
    EXPECT(logged("was not found") == 0);
    fog_shader_after_present();
    EXPECT(logged("the fog shader's light loop was not found on this game build: mod lights' \"fog\" has no effect (vanilla fog)") == 1);
    for (int i = 0; i < 1000; ++i) fog_shader_after_present();
    EXPECT(logged("was not found") == 1 && !g_fog_watch.load());
}

void case_off_costs_nothing() {
    setenv("KILN_FOG_PATCH", "0", 1);
    start();
    for (int i = 0; i < 1000; ++i) fog_shader_after_present();
    EXPECT(!g_fog_watch.load() && logged("was not found") == 0);
}

struct Case {
    const char* name;
    void (*run)();
};
bool run_case(const Case& c, const fs::path& work) {
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        g_state = work / c.name;
        fs::create_directories(g_state);
        static KilnApi api{};
        api.path = &fake_path;
        g_api = &api;
        unsetenv("KILN_FOG_PATCH");
        c.run();
        std::fflush(stdout);
        _exit(g_failed ? 1 : 0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", c.name);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: fog_shader_test FIXTURES_DIR KILN_SHADERS_BUILD_DIR WORK_DIR\n");
        return 2;
    }
    g_fixtures = argv[1];
    g_kiln_shaders = argv[2];
    const fs::path work = fs::path(argv[3]) / "fog-shader-state";
    fs::remove_all(work);
    const Case cases[] = {{"switches", case_switches}, {"patched", case_patched}, {"no_site_is_logged_once", case_no_site_is_logged_once},
                          {"module_refused", case_module_refused}, {"device_lost", case_device_lost}, {"pipeline_refused", case_pipeline_refused},
                          {"off_list", case_off_list}, {"old_version_ignored", case_old_version_ignored}, {"crash_marker", case_crash_marker},
                          {"marker_not_writable", case_marker_not_writable}, {"patched_input_not_repatched", case_patched_input_not_repatched},
                          {"other_thread", case_other_thread},
                          {"not_found_at_600", case_not_found_at_600}, {"off_costs_nothing", case_off_costs_nothing}};
    unsigned bad = 0;
    for (const Case& c : cases) bad += !run_case(c, work);
    std::printf("fog_shader_test: %zu cases, %u failed\n", sizeof cases / sizeof cases[0], bad);
    return bad ? 1 : 0;
}
