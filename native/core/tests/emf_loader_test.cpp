// SPDX-License-Identifier: MIT
// Host test of EMF's own loader found in the process under any file name (../src/emf_loader.h; compat.cpp asks Windows
// for the modules and their exports). tests/test-emf-loader.sh builds and runs it. Made-up modules, no Windows.
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "emf_loader.h"

namespace el = kiln::emf_loader;
static int failures = 0, checks = 0;

#define EXPECT(cond)                                                    \
    do {                                                                \
        ++checks;                                                       \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

struct Module {
    std::string path;
    std::set<std::string> exports;
};

static int find(const std::vector<Module>& mods) {
    return el::find(mods, [](const Module& m, const char* name) { return m.exports.count(name) > 0; });
}

int main() {
    const Module game{"C:\\Game\\enshrouded.exe", {}};
    const Module kiln{"C:\\Game\\dinput8.dll", {"DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo", "kiln_boot"}};
    const Module core{"C:\\Game\\emf\\emf_core.dll", {"emf_core_start"}};  // EMF's core: not its loader
    const Module kernel{"C:\\Windows\\System32\\kernel32.dll", {"GetProcAddress"}};
    // EMF 0.6.22's loader (src/loader/dllmain.cpp) exports both names; older ones the first only
    const Module emf{"C:\\Game\\dinput8.dll", {"DirectInput8Create", "ShroudforgeSetDinput8Provider", "emf_loader_identity", "emf_loader_play_once"}};
    const Module renamed{"C:\\Game\\kiln\\chain\\anything-at-all.dll", {"emf_loader_identity"}};
    const Module play_once_only{"D:\\Other\\x.asi", {"emf_loader_play_once"}};

    // a normal Kiln start: Kiln's proxy, EMF's core (kiln-emf hosts EMF mods), no EMF loader
    EXPECT(find({game, kernel, kiln, core}) == -1);
    EXPECT(find({}) == -1);
    // EMF's installer put its dinput8.dll back and chains Kiln's proxy
    EXPECT(find({game, emf, kernel, kiln}) == 1);
    // any file name, either export
    EXPECT(find({game, kiln, renamed}) == 2);
    EXPECT(find({play_once_only}) == 0);
    // the first one in load order
    EXPECT(find({game, renamed, emf}) == 1);
    // one module at a time
    EXPECT(el::is_loader([](const char* n) { return std::string(n) == "emf_loader_identity"; }));
    EXPECT(el::is_loader([](const char* n) { return std::string(n) == "emf_loader_play_once"; }));
    EXPECT(!el::is_loader([](const char* n) { return std::string(n) == "emf_core_start"; }));
    EXPECT(!el::is_loader([](const char*) { return false; }));

    // the player's words (owner 2026-12-06) and the private handoff to kiln-emf and kiln-eml
    EXPECT(std::string(el::kRunningText) ==
           "EMF's own loader is running next to Kiln. Press Repair in the Kiln launcher to fix this.");
    EXPECT(std::wstring(el::kRunningVar) == L"KILN_INTERNAL_EMF_LOADER_RUNNING");

    std::printf("emf_loader_test: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
