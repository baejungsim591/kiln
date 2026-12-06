# SPDX-License-Identifier: MIT
# Run the actual boot entry with fake services: the private handoff lasts through the callbacks, not beyond boot.
from pathlib import Path
import subprocess
import sys

src, out = map(Path, sys.argv[1:])
s = (src / "boot.cpp").read_text()
a = s.index('extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_boot_with_chain(')
b = s.index('\nextern "C" KILN_EXPORT KilnResult KILN_CALL kiln_boot(', a)
callbacks = s.index('if (hooks) load_plugins();')
clear = s.index('SetEnvironmentVariableW(emf_loader::kRunningVar, nullptr);', callbacks)
assert callbacks < clear < s.index('if (allow_mods) native_mods::plugins_ready();', callbacks)
code = r'''
#include <cassert>
#include <exception>
#include <stdexcept>
#include <string>
#include "emf_loader.h"
#define KILN_EXPORT
#define KILN_CALL
using KilnResult = int;
constexpr int KILN_OK = 0, KILN_ERR_INTERNAL = -1, KILN_LOG_ERROR = 1;
struct KilnBootInfo {};
using PrepareChainFn = void(*)();
static bool handoff = true, callback_saw_handoff = false;
static int failure = 0;
[[maybe_unused]] static void SetEnvironmentVariableW(const wchar_t*, const wchar_t* value) { handoff = value != nullptr; }
namespace kiln {
static bool g_booted;
static PrepareChainFn g_prepare_chain;
static const KilnBootInfo* g_proxy_boot_info;
static void take_boot_info(const KilnBootInfo*) {}
static void boot() {
    if (failure == 1) throw std::runtime_error("before chain");
    handoff = true;
    callback_saw_handoff = handoff;
    if (failure == 2) throw std::runtime_error("after chain");
}
static void start_proxy_chain_after_failure() { handoff = true; }
namespace log { template<class... T> void writef(T...) {} }
namespace caps { void boot_complete() {} }
namespace progress_state { void failed(const std::string&) {} }
}
''' + s[a:b] + r'''
int main() {
    for (failure = 0; failure < 3; ++failure) {
        kiln::g_booted = false; handoff = true; callback_saw_handoff = false;
        assert(kiln_boot_with_chain(nullptr, nullptr) == (failure ? KILN_ERR_INTERNAL : KILN_OK));
        if (failure != 1) assert(callback_saw_handoff);
        assert(!handoff); // includes safe-idle/normal return and failure fallback
    }
    assert(!kiln::g_prepare_chain && !kiln::g_proxy_boot_info);
    puts("emf_handoff_test: 3 boot paths passed");
}
'''
f = out / "emf_handoff_test.cpp"
f.write_text(code)
subprocess.run(["clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(src), str(f), "-o", str(out / "emf_handoff_test")], check=True)
subprocess.run([str(out / "emf_handoff_test")], check=True)
