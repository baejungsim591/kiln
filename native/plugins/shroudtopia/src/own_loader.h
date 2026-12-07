// SPDX-License-Identifier: MIT
// Shared preflight so the core never waits for an external Shroudtopia loader.
#pragma once
#include "../../compat/compat.h"
#include <psapi.h>

namespace kshroud {
// The PDB path in a 64-bit PE file's debug directory is the folder it was built in, not what the file is: a mod built
// under a folder named for Shroudtopia (or a build tree named for a lane) must not read as Shroudtopia's loader. Zeroes
// every CodeView record of `d`, the file's bytes; anything unreadable leaves `d` as it was.
inline void blank_build_path(std::string& d) {
    auto in = [&](size_t o, size_t n) { return o <= d.size() && n <= d.size() - o; };
    auto u16 = [&](size_t o) -> size_t { return in(o, 2) ? static_cast<uint8_t>(d[o]) | static_cast<uint8_t>(d[o + 1]) << 8 : 0; };
    auto u32 = [&](size_t o) -> size_t { return u16(o) | u16(o + 2) << 16; };
    if (d.size() < 64 || d[0] != 'M' || d[1] != 'Z') return;
    const size_t pe = u32(0x3C), opt = pe + 24;
    if (!in(pe, 24) || u32(pe) != 0x00004550) return;
    const size_t sections = u16(pe + 6), opt_size = u16(pe + 20), sec0 = opt + opt_size;
    if (!in(opt, opt_size) || opt_size < 168 || u16(opt) != 0x20B || u32(opt + 108) < 7 || !in(sec0, sections * 40)) return;
    const size_t rva = u32(opt + 160), count = std::min<size_t>(u32(opt + 164) / 28, 32);  // IMAGE_DEBUG_DIRECTORY: 28 bytes
    for (size_t i = 0; i < sections; ++i) {
        const size_t s = sec0 + i * 40, va = u32(s + 12), size = u32(s + 16), raw = u32(s + 20);
        if (rva < va || rva - va >= size) continue;
        for (size_t e = raw + (rva - va), end = e + count * 28; e < end && in(e, 28); e += 28) {
            const size_t at = u32(e + 24), n = u32(e + 16);
            if (u32(e + 12) == 2 /* IMAGE_DEBUG_TYPE_CODEVIEW */ && in(at, n)) d.replace(at, n, n, '\0');
        }
        return;
    }
}

// Whether the text of a loader file (read from disk, build path ignored) names Shroudtopia or Shroudweave.
inline bool names_shroudtopia(std::string& d) {
    blank_build_path(d);
    const std::string l = kcompat::lower(d);
    return l.find("shroudtopia") != std::string::npos || l.find("shroudweave") != std::string::npos;
}

inline std::string own_loader_in_process(const std::filesystem::path& game) {
    HMODULE modules[2048]{};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) return {};
    const auto count = std::min<size_t>(needed / sizeof(HMODULE), std::size(modules));
    for (size_t i = 0; i < count; ++i) {
        if (modules[i] == GetModuleHandleW(nullptr)) continue;
        wchar_t p[32768]{};
        const auto n = GetModuleFileNameW(modules[i], p, static_cast<DWORD>(std::size(p)));
        if (!n || n == std::size(p)) continue;
        const std::filesystem::path file(p);
        // Wine's builtin winmm.dll reports a game-folder winmm.dll's path without running that file.
        if (!kcompat::module_is_file(modules[i], file)) continue;
        if (kcompat::kiln_own_module(modules[i], file)) continue;  // Kiln's proxy and plugins name every engine
        if (kcompat::lower(kcompat::path_utf8(file.filename())) == "shroudtopia.dll" &&
            !kcompat::pe_exports_name(file, "CreateModInstance"))
            return "Shroudtopia's loader is loaded (" + kcompat::to_utf8(p) + ")";
        std::error_code ec;
        const bool in_game = std::filesystem::equivalent(file.parent_path(), game, ec);
        const bool chain = std::filesystem::equivalent(file.parent_path(), game / L"kiln" / L"chain", ec);
        if (!in_game && !chain) continue;
        // Exclude our own plugin and mods with the API strings; a loader is a process-level proxy, not a
        // CreateModInstance-exporting mod. Chain DLLs may be renamed, so inspect every eligible module path.
        if (modules[i] == GetModuleHandleW(L"kiln-shroudtopia.dll") ||
            kcompat::pe_exports_name(file, KILN_PLUGIN_MAIN) || kcompat::pe_exports_name(file, "CreateModInstance")) continue;
        std::string d;
        kcompat::read_file(p, &d);
        if (names_shroudtopia(d))
            return "a Shroudtopia loader proxy is loaded (" + kcompat::to_utf8(p) + ")";
    }
    return {};
}

}  // namespace kshroud
