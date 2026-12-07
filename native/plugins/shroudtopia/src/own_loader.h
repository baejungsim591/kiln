// SPDX-License-Identifier: MIT
// Shared preflight so the core never waits for an external Shroudtopia loader.
#pragma once
#include "../../compat/compat.h"
#include <psapi.h>

namespace kshroud {
// The PDB path in a PE file's debug directory is the folder it was built in, not what the file is: a mod built under a
// folder named for Shroudtopia (or a build tree named for a lane) must not read as Shroudtopia's loader. Zeroes the path
// of every CodeView record ("RSDS", or the older "NB10") of `d`, the file's bytes, and nothing else; the file is untrusted
// (a player's game folder), so every offset is checked and anything unreadable leaves `d` as it was.
inline void blank_build_path(std::string& d) {
    auto in = [&](size_t o, size_t n) { return o <= d.size() && n <= d.size() - o; };
    auto u16 = [&](size_t o) -> size_t { return in(o, 2) ? static_cast<uint8_t>(d[o]) | static_cast<uint8_t>(d[o + 1]) << 8 : 0; };
    // kiln-game-value: not a game value: the high half of a little-endian 32-bit read
    auto u32 = [&](size_t o) -> size_t { return u16(o) | u16(o + 2) << 16; };
    if (d.size() < 64 || d[0] != 'M' || d[1] != 'Z') return;
    const size_t pe = u32(0x3C), opt = pe + 24;
    if (!in(pe, 24) || u32(pe) != 0x00004550) return;
    // kiln-game-value: not a game value: the PE format's IMAGE_FILE_HEADER (NumberOfSections, SizeOfOptionalHeader)
    const size_t sections = u16(pe + 6), opt_size = u16(pe + 20), sec0 = opt + opt_size;
    const size_t dirs = u16(opt) == 0x20B ? 112 : u16(opt) == 0x10B ? 96 : 0;  // data directories: PE32+ / PE32
    if (!dirs || !in(opt, opt_size) || opt_size < dirs + 56 || u32(opt + dirs - 4) < 7 || !in(sec0, sections * 40)) return;
    const size_t rva = u32(opt + dirs + 48), count = std::min<size_t>(u32(opt + dirs + 52) / 28, 32);  // 28-byte entries
    for (size_t i = 0; i < sections; ++i) {
        // kiln-game-value: not a game value: the PE format's IMAGE_SECTION_HEADER (VirtualAddress, SizeOfRawData, PointerToRawData)
        const size_t s = sec0 + i * 40, va = u32(s + 12), size = u32(s + 16), raw = u32(s + 20);
        if (rva < va || rva - va >= size) continue;
        for (size_t e = raw + (rva - va), end = e + count * 28; e < end && in(e, 28); e += 28) {
            // kiln-game-value: not a game value: the PE format's IMAGE_DEBUG_DIRECTORY (SizeOfData, PointerToRawData)
            const size_t at = u32(e + 24), n = u32(e + 16);
            // kiln-game-value: not a game value: the PE format's IMAGE_DEBUG_DIRECTORY (Type)
            if (u32(e + 12) != 2 /* IMAGE_DEBUG_TYPE_CODEVIEW */ || !in(at, n) || n < 24) continue;
            const size_t path = d.compare(at, 4, "RSDS") == 0 ? 24 : d.compare(at, 4, "NB10") == 0 ? 16 : 0;
            for (size_t c = at + path; path && c < at + n && d[c]; ++c) d[c] = '\0';
        }
        return;
    }
}

// Whether the text of a loader file (read from disk, build path ignored) names Shroudtopia or Shroudweave. `entry`: also
// whether it names the mods' entry point, "CreateModInstance": a loader looks it up in every mod without exporting it.
inline bool names_shroudtopia(std::string& d, bool entry = false) {
    blank_build_path(d);
    const std::string l = kcompat::lower(d);
    return l.find("shroudtopia") != std::string::npos || l.find("shroudweave") != std::string::npos ||
           (entry && l.find("createmodinstance") != std::string::npos);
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
        // A file named shroudtopia.dll is the loader by its text, not its name: the RU voice mod ships a shroudtopia.dll of
        // its own (kiln#201: F3, a SoundStart hook) whose text names none of the three. A mod exporting CreateModInstance is not.
        // A file whose text cannot be read is taken by its name, as before: unread is not proof it is some other mod's.
        if (kcompat::lower(kcompat::path_utf8(file.filename())) == "shroudtopia.dll" &&
            !kcompat::pe_exports_name(file, "CreateModInstance")) {
            std::string d;
            if (!kcompat::read_file(p, &d) || names_shroudtopia(d, true))
                return "Shroudtopia's loader is loaded (" + kcompat::to_utf8(p) + ")";
            continue;  // below, only text naming Shroudtopia or Shroudweave counts: none of it here
        }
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
