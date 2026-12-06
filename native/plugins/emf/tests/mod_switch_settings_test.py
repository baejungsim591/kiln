# SPDX-License-Identifier: MIT
# Production ini import, switch seed/read and persistence with in-memory files (no game or Wine).
from pathlib import Path
import subprocess
import sys
src, out = map(Path, sys.argv[1:])
s = (src / "settings.cpp").read_text()
def part(start, end):
    return s[s.index(start):s.index(end, s.index(start))]
code = r'''
#include <cassert>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "mod_switch.h"
struct SettingDef { std::string key; };
''' + part("struct Store {", "std::mutex g_mutex;") + r'''
std::mutex g_mutex; std::map<std::string, Store> g_stores;
struct { std::filesystem::path config = "profile/config", emf = "game/emf"; } P;
struct Mod { std::string id = "sample"; bool enabled_default; std::string origin; };
std::map<std::filesystem::path, std::string> files;
std::string lower(std::string_view s) { std::string r(s); for (char& c : r) c = std::tolower(static_cast<unsigned char>(c)); return r; }
bool iequals(std::string_view a, std::string_view b) { return lower(a) == lower(b); }
std::wstring to_wide(const std::string& s) { return {s.begin(), s.end()}; }
std::string path_utf8(const std::filesystem::path& p) { return p.generic_string(); }
bool read_file(const std::filesystem::path& p, std::string* s) { auto it = files.find(p); if (it == files.end()) return false; *s = it->second; return true; }
bool write_file_atomic(const std::filesystem::path& p, const std::string& s) { files[p] = s; return true; }
constexpr int KILN_LOG_WARN = 1, KILN_LOG_INFO = 2;
void logf(int, const char*, ...) {}
void io_post(const char*, std::function<void()> job) { job(); }
''' + part("using Section =", "// ---------------------------------------------------------------------------------------------- values") + part("bool parse_bool(", "// Checks / normalizes") + part("Store* store_of(", "const SettingDef* def_of(") + part("Store& make_store(", "// Adds or replaces") + part("bool settings_enabled(", "// docs/kiln/launcher") + r'''
int main() {
    int cases = 0;
    for (int profile : {1, 0, -1}) for (bool manifest : {false, true}) for (bool mirror : {false, true})
    for (const char* key : {"enabled", "Enabled", "ENABLED"}) for (std::string saved : {"0", "1", ""}) {
        files.clear(); g_stores.clear(); Mod mod{"sample", kemf::mod_switch::at_scan(profile, manifest).enabled_default, profile >= 0 ? "profile" : "legacy"}; auto* m = &mod;
        if (!saved.empty()) files[(mirror ? P.emf / "config" : P.config / "emf") / "sample.ini"] = "[sample]\n" + std::string(key) + "=" + saved + "\nvalue=7\n";
''' + next(line for line in s.splitlines() if 'Store& st = make_store(m->id' in line) + '\n' + next(line for line in s.splitlines() if 'if (st.values.find("enabled") == st.values.end())' in line) + r'''
        const bool expected = saved.empty() || (mirror && profile >= 0) ? m->enabled_default : saved == "1";
        if (!saved.empty()) assert(st.values.at("value") == "7");
        if (settings_enabled(m, m->enabled_default) != expected) {
            std::fprintf(stderr, "FAIL: profile=%d manifest=%d mirror=%d %s=%s: expected enabled=%d\n", profile, manifest, mirror, key, saved.c_str(), expected); return 1;
        }
        persist(st);
        for (const auto& file : {st.ini, st.mirror}) assert(files.at(file).find(std::string("\nenabled=") + (expected ? "1\n" : "0\n")) != std::string::npos);
        ++cases;
    }
    std::printf("EMF switch ini import/read/persistence: %d scenarios passed\n", cases);
}
'''
f = out / "mod_switch_settings_test.cpp"
f.write_text(code)
subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-I" + str(src), str(f), "-o", str(out / "mod_switch_settings_test")], check=True)
subprocess.run([str(out / "mod_switch_settings_test")], check=True)
