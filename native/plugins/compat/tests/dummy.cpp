// SPDX-License-Identifier: MIT
// An empty DLL for compathost: a mod DLL without an entry, or a plain DLL that is only named shroudtopia.dll (a mod's own,
// kiln#201). Shroudtopia's loader is FAKE_LOADER below.
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
#ifdef FAKE_FLAME
// Stands in for Flame's loader: its file names the entry point it calls without exporting it.
extern "C" __declspec(dllexport) const char compat_fake_loader_marker[] = "FlameStartRuntime";
#endif
#ifdef FAKE_SHROUD
extern "C" __declspec(dllexport) const char compat_fake_shroud_marker[] = "Shroudtopia";
#endif
#ifdef FAKE_LOADER
// Stands in for Shroudtopia's shroudtopia.dll: a loader's file names the entry point it looks up in every mod
// ("CreateModInstance") without exporting it.
extern "C" __declspec(dllexport) const char compat_fake_entry_marker[] = "CreateModInstance";
#endif
