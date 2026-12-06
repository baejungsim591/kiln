// SPDX-License-Identifier: MIT
// EMF's own loader in this process anyway, under any file name (fix-emf-beside, 0.2.0-dev.32.24). Kiln's proxy never
// chains it (0.2.0-dev.32.23), but EMF's installer may put its dinput8.dll back with Kiln's proxy in its own chain, or
// a leftover older Kiln proxy may start it. Then EMF's loader can build the game's mod data next to Kiln's. It is known
// by the names it exports (EMF 0.6.22 src/loader/dllmain.cpp: emf_loader_identity, emf_loader_play_once; EMF 0.5's
// loader has the first), whatever its file is called. compat.cpp note_emf_loader asks Windows for the modules and
// their exports, writes kiln.log's line and hands the loader's file to kiln-emf (the in-game notice) and kiln-eml
// (kiln/state/eml.json "emfLoader") through a private environment variable. kiln-eml keeps running and kiln-emf keeps
// hosting EMF mods: Repair in the launcher is the fix.
// Header only and free of Windows calls (tests/emf_loader_test.cpp, tests/test-emf-loader.sh).
#pragma once
#include <vector>

namespace kiln::emf_loader {

inline constexpr const char* kExports[] = {"emf_loader_identity", "emf_loader_play_once"};

// The player's words, in kiln.log and on screen (owner 2026-12-06).
inline constexpr char kRunningText[] = "EMF's own loader is running next to Kiln. Press Repair in the Kiln launcher to fix this.";

// Private, process-local handoff, not a mod API (as boot_with_chain.h kEmfChainNotice): the loader's file, set by
// kiln-core before the early plugins run, unset when there is none. kiln-eml snapshots the same name at plugin start
// (plugin.rs EMF_LOADER_VAR); the core clears it on every boot exit, after kiln-emf's on_ready, so it is not inherited
// by later children.
inline constexpr wchar_t kRunningVar[] = L"KILN_INTERNAL_EMF_LOADER_RUNNING";

// Whether a module is EMF's loader; `exports(name)`: whether it exports that name.
template <class Exports>
bool is_loader(Exports&& exports) {
    for (const char* name : kExports)
        if (exports(name)) return true;
    return false;
}

// The index of the first of `modules` (load order) that is EMF's loader, -1 when none; `exports(module, name)`.
template <class Module, class Exports>
int find(const std::vector<Module>& modules, Exports&& exports) {
    for (size_t i = 0; i < modules.size(); ++i)
        if (is_loader([&](const char* name) { return exports(modules[i], name); })) return static_cast<int>(i);
    return -1;
}

}  // namespace kiln::emf_loader
