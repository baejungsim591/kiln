// SPDX-License-Identifier: MIT
// Which of Kiln's own plugins (kiln/plugins/kiln-*.dll) a start loads at the early step and at the plugin step
// (src/early_plugins.h own_plugin_loads), on the host: tests/test-early-plugins.sh.
#include "../src/early_plugins.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

int main() {
    using kiln::early_plugins::own_plugin_loads;
    constexpr bool early = true, plugin_step = false;
    const auto writers = {"kiln-eml.dll", "KILN-EML.DLL", "kiln-shroudforge.dll", "Kiln-ShroudForge.DLL"};
    const auto others = {"kiln-emf.dll", "kiln-set.dll", "kiln-greeneye.dll", "kiln-shroudtopia.dll", "kiln-shroudlink.dll",
                         "kiln-flame.dll", "kiln-sfi.dll", "kiln-eml.dll.bak", "kiln-eml", "kiln-eml2.dll",
                         "kiln-shroudforge-x.dll", "kiln-shroudforg.dll"};

    // "Play once: Without mods" (KILN_PROFILE_NO_MODS): the early step loads Kiln's two game-data writers and nothing
    // else; they put the clean game data back (restore-only) and run no mod
    for (const char* name : writers) assert(own_plugin_loads(true, KILN_PROFILE_NO_MODS, name, early));
    for (const char* name : others) assert(!own_plugin_loads(true, KILN_PROFILE_NO_MODS, name, early));
    // ... and the plugin step loads none, as before (the writers' restore ran in the early step)
    for (const char* name : writers) assert(!own_plugin_loads(true, KILN_PROFILE_NO_MODS, name, plugin_step));
    for (const char* name : others) assert(!own_plugin_loads(true, KILN_PROFILE_NO_MODS, name, plugin_step));

    // kiln.json "plugins": false loads none, in every mode and at both steps
    for (uint32_t mode : {KILN_PROFILE_LEGACY, KILN_PROFILE_ACTIVE, KILN_PROFILE_ONCE, KILN_PROFILE_NO_MODS, KILN_PROFILE_INVALID})
        for (bool step : {early, plugin_step}) {
            for (const char* name : writers) assert(!own_plugin_loads(false, mode, name, step));
            for (const char* name : others) assert(!own_plugin_loads(false, mode, name, step));
        }

    // the other modes as before: every one of Kiln's own plugins at both steps; an invalid profile none early, all at
    // the plugin step
    for (uint32_t mode : {KILN_PROFILE_LEGACY, KILN_PROFILE_ACTIVE, KILN_PROFILE_ONCE})
        for (bool step : {early, plugin_step}) {
            for (const char* name : writers) assert(own_plugin_loads(true, mode, name, step));
            for (const char* name : others) assert(own_plugin_loads(true, mode, name, step));
        }
    for (const char* name : writers) assert(!own_plugin_loads(true, KILN_PROFILE_INVALID, name, early));
    for (const char* name : writers) assert(own_plugin_loads(true, KILN_PROFILE_INVALID, name, plugin_step));
    for (const char* name : others) assert(own_plugin_loads(true, KILN_PROFILE_INVALID, name, plugin_step));

    std::puts("early_plugins_test: ok");
    return 0;
}
