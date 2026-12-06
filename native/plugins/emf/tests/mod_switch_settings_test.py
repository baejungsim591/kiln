# SPDX-License-Identifier: MIT
# Production ini import, switch seed/read and persistence with in-memory files (no game or Wine). Also: EMF's UTF-16LE
# (BOM) and UTF-8 BOM files import (bugs-1206 item 2), and a drop-in takes EMF's switch once when EMF's loader wrote its
# file after Kiln's (item 3).
from pathlib import Path
import subprocess
import sys
src, out = map(Path, sys.argv[1:])
s = (src / "settings.cpp").read_text()
def part(start, end):
    return s[s.index(start):s.index(end, s.index(start))]
code = r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#if __has_include("ini_lock.h")
#include "ini_lock.h"
#endif
#include <vector>
#include "mod_switch.h"
struct SettingDef { std::string key; };
''' + part("struct Store {", "std::mutex g_mutex;") + r'''
std::mutex g_mutex; std::map<std::string, Store> g_stores;
struct { std::filesystem::path config = "profile/config", emf = "game/emf"; } P;
struct Mod { std::string id = "sample"; bool enabled_default; std::string origin; };
std::map<std::filesystem::path, std::string> files;
std::mutex files_mutex;
std::function<void(const std::filesystem::path&)> after_read;
std::string lower(std::string_view s) { std::string r(s); for (char& c : r) c = std::tolower(static_cast<unsigned char>(c)); return r; }
bool iequals(std::string_view a, std::string_view b) { return lower(a) == lower(b); }
std::wstring to_wide(const std::string& s) { return {s.begin(), s.end()}; }
std::string path_utf8(const std::filesystem::path& p) { return p.generic_string(); }
bool read_file(const std::filesystem::path& p, std::string* s) {
    { std::lock_guard lock(files_mutex); auto it = files.find(p); if (it == files.end()) return false; *s = it->second; }
    if (after_read) after_read(p);
    return true;
}
bool write_file_atomic(const std::filesystem::path& p, const std::string& s) { std::lock_guard lock(files_mutex); files[p] = s; return true; }
std::map<std::filesystem::path, int> mtimes;  // fake last write times
bool file_newer(const std::filesystem::path& a, const std::filesystem::path& b) { return files.count(a) && files.count(b) && mtimes[a] > mtimes[b]; }
constexpr int KILN_LOG_WARN = 1, KILN_LOG_INFO = 2;
void logf(int, const char*, ...) {}
bool defer_io = false;
std::vector<std::function<void()>> jobs;
void io_post(const char*, std::function<void()> job) { if (defer_io) jobs.push_back(std::move(job)); else job(); }
''' + part("using Section =", "// ---------------------------------------------------------------------------------------------- values") + part("bool parse_bool(", "// Checks / normalizes") + part("Store* store_of(", "const SettingDef* def_of(") + part("Store& make_store(", "// Adds or replaces") + r'''
const SettingDef* def_of(const Store*, std::string_view) { return nullptr; }
bool normalize(const SettingDef&, std::string_view, bool, std::string*, std::string*) { return false; }
void queue_change(const std::string&, const std::string&) {}
''' + part("bool set_locked(", "bool api_setting_set(") + part("bool settings_enabled(", "// docs/kiln/launcher") + r'''
int main(int argc, char** argv) {
    assert(argc == 2);
    P.config = std::filesystem::path(argv[1]) / "lock-fixture/config";
    P.emf = std::filesystem::path(argv[1]) / "lock-fixture/game/emf";
    const auto ini = P.config / "emf/sample.ini", mirror = P.emf / "config/sample.ini";
    int failures = 0, regressions = 0;
    auto verify = [&](bool ok, const char* what) { ++regressions; if (!ok) { ++failures; std::fprintf(stderr, "FAIL: %s\n", what); } };
    auto reset = [&] { files.clear(); mtimes.clear(); g_stores.clear(); after_read = {}; };
    // An explicit switch write is one operation, not permission to overwrite every later menu toggle.
    reset(); files[ini] = "[sample]\nenabled=1\nvalue=7\n";
    {
        Store& st = make_store("sample"); std::string why;
        assert(set_locked("sample", "enabled", "1", &why));
        files[ini] = "[sample]\nenabled=0\nvalue=7\n";
        st.values["value"] = "8"; persist(st);
        verify(files.at(ini).find("enabled=0\nvalue=8\n") != std::string::npos, "unrelated save after explicit switch preserves a later menu toggle");
        assert(set_locked("sample", "enabled", "1", &why));
        verify(files.at(ini).find("enabled=1\n") != std::string::npos, "repeated explicit assignment still writes after a menu toggle");
    }
    // Queued snapshots share only their explicit operation's completion, not a session-wide override.
    reset(); files[ini] = "[sample]\nenabled=0\nvalue=7\n";
    {
        Store& st = make_store("sample"); std::string why;
        defer_io = true; st.values["value"] = "8"; persist(st);
        assert(set_locked("sample", "enabled", "1", &why));
        st.values["value"] = "9"; persist(st); defer_io = false;
        assert(jobs.size() == 3); jobs[0]();
        verify(files.at(ini).find("enabled=0\n") != std::string::npos, "an older queued save cannot inherit a later explicit switch operation");
        jobs[1](); files[ini] = "[sample]\nenabled=0\nvalue=8\n"; jobs[2](); jobs.clear();
        verify(files.at(ini).find("enabled=0\nvalue=9\n") != std::string::npos, "a queued ordinary save preserves a menu edit after explicit switch completion");
    }
    // A native lock timeout changes nothing in the authoritative ini; the explicit operation retries on the next save.
    reset(); files[ini] = "[sample]\nenabled=0\nvalue=7\n";
    {
        Store& st = make_store("sample"); std::string why;
        std::filesystem::create_directories(ini.parent_path());
        int fd = open((ini.string() + ".lock").c_str(), O_CREAT | O_RDWR, 0600); assert(fd >= 0 && flock(fd, LOCK_EX) == 0);
        assert(set_locked("sample", "enabled", "1", &why));
        verify(files.at(ini).find("enabled=0\n") != std::string::npos, "native busy-lock failure leaves the authoritative ini unchanged");
        assert(flock(fd, LOCK_UN) == 0); close(fd); persist(st);
        verify(files.at(ini).find("enabled=1\n") != std::string::npos, "failed explicit switch retries on the next save");
        files[ini] = "[sample]\nenabled=0\nvalue=7\n"; persist(st);
        verify(files.at(ini).find("enabled=0\n") != std::string::npos, "successful retry no longer overrides later menu edits");
    }
    // Import overrides the old ini once, durably, without taking other values from EMF.
    reset(); files[ini] = "[sample]\nenabled=0\nvalue=7\n"; mtimes[ini] = 1;
    files[mirror] = "[sample]\r\nenabled=1\r\nvalue=9\r\n"; mtimes[mirror] = 2;
    {
        Store& st = make_store("sample"); persist(st);
        verify(files.at(ini).find("enabled=1\n") != std::string::npos && files.at(ini).find("value=7\n") != std::string::npos, "import overrides the old Kiln switch when persisted");
        auto& text = files[ini]; auto at = text.find("enabled="); text.replace(at + 8, 1, "0");
        files[mirror] = "[sample]\r\nenabled=1\r\n"; mtimes[ini] = 3; mtimes[mirror] = 4;
        g_stores.clear();
        verify(make_store("sample").values.at("enabled") == "0", "durable import marker prevents a second EMF import after restart");
    }
    // Only the final enabled value counts, and only native boolean spellings may be imported.
    for (const auto* invalid : {"maybe", "", "1 ; comment", "2"}) {
        reset(); files[ini] = "[sample]\nenabled=0\nvalue=7\n"; mtimes[ini] = 1;
        files[mirror] = std::string("[sample]\r\nenabled=1\r\nEnabled=") + invalid + "\r\n"; mtimes[mirror] = 2;
        Store& st = make_store("sample");
        verify(st.values.at("enabled") == "0", "invalid final EMF enabled value does not override Kiln");
        persist(st);
        verify(files.at(ini).find("enabled=0\n") != std::string::npos, "invalid imported switch is not persisted");
    }
    // A menu writer holds the sidecar across its read/edit/rename. The native writer must wait BEFORE reading.
    reset(); files[ini] = "[sample]\nenabled=1\nvalue=7\n";
    {
        Store& st = make_store("sample"); st.values["value"] = "8";
        std::filesystem::create_directories(ini.parent_path());
        int fd = open((ini.string() + ".lock").c_str(), O_CREAT | O_RDWR, 0600); assert(fd >= 0 && flock(fd, LOCK_EX) == 0);
        std::atomic<bool> started{false}, read{false}, finish_read{false};
        after_read = [&](const auto& path) { if (path == ini) { read = true; while (!finish_read) std::this_thread::yield(); } };
        std::thread writer([&] { started = true; persist(st); });
        while (!started) std::this_thread::yield();
        for (int i = 0; i < 100 && !read; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const bool read_while_locked = read;
        { std::lock_guard lock(files_mutex); files[ini] = "[sample]\nenabled=0\nvalue=7\n"; }
        finish_read = true; assert(flock(fd, LOCK_UN) == 0); close(fd); writer.join(); after_read = {};
        verify(!read_while_locked, "native writer must not read while the menu writer holds the sidecar lock");
        verify(files.at(ini).find("enabled=0\nvalue=8\n") != std::string::npos, "two serialized writers retain the menu switch and native setting");
    }
    std::printf("EMF combined settings regressions: %d checks, %d failures\n", regressions, failures);
    if (failures) return 1;
    reset();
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
    // The Kiln menu's switch (Mods page) writes enabled in Kiln's ini while the game runs. A later save of the mod's other
    // values keeps that newer switch; a switch kiln-emf itself sets (emf.set <mod> enabled) is written.
    for (std::string menu : {"0", "1"}) {
        files.clear(); g_stores.clear(); Mod mod{"sample", true, "legacy"}; auto* m = &mod;
        files[P.config / "emf" / "sample.ini"] = "[sample]\nenabled=" + std::string(menu == "0" ? "1" : "0") + "\nvalue=7\n";
        Store& st = make_store(m->id); persist(st);
        files[P.config / "emf" / "sample.ini"] = "; mine\n[sample]\nEnabled = " + menu + "\nvalue=7\n";
        st.values["value"] = "8"; persist(st);
        if (files.at(st.ini).find("\nenabled=" + menu + "\nvalue=8\n") == std::string::npos) {
            std::fprintf(stderr, "FAIL: a save of another value put back the switch the menu changed to %s:\n%s", menu.c_str(), files.at(st.ini).c_str()); return 1;
        }
        std::string why;
        assert(set_locked("sample", "enabled", menu == "0" ? "1" : "0", &why));
        assert(files.at(st.ini).find(std::string("\nenabled=") + (menu == "0" ? "1" : "0") + "\n") != std::string::npos);
        ++cases;
    }
    std::printf("EMF switch ini import/read/persistence: %d scenarios passed\n", cases);

    const auto kini = P.config / "emf" / "sample.ini", mir = P.emf / "config" / "sample.ini";
    auto u16 = [](std::u16string t) { std::string b = "\xFF\xFE"; for (char16_t c : t) { b += char(c & 0xFF); b += char(c >> 8); } return b; };
    auto start = [&](bool profile_entry) -> Store& { g_stores.clear(); return make_store("sample", profile_entry); };
    auto check = [](bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); } };
    // item 2: EMF rewrites its file as UTF-16LE with a BOM once a value is not ASCII (upstream make_unicode)
    files.clear(); mtimes.clear();
    files[mir] = u16(u"[sample]\r\nenabled=1\r\nname=Café \U0001F525\r\nvalue=7\r\n");
    {
        Store& st = start(false);
        check(st.values.count("enabled") && st.values.at("enabled") == "1", "UTF-16 import: enabled");
        check(st.values.count("name") && st.values.at("name") == "Caf\xC3\xA9 \xF0\x9F\x94\xA5", "UTF-16 import: non-ASCII value as UTF-8");
        check(st.values.count("value") && st.values.at("value") == "7", "UTF-16 import: value");
        persist(st);
        check(files.at(kini).find("\nname=Caf\xC3\xA9 \xF0\x9F\x94\xA5\n") != std::string::npos, "Kiln's own file stays UTF-8");
        check(files.at(mir).find('\0') == std::string::npos && files.at(mir).find("\nvalue=7\n") != std::string::npos,
              "the mirror is rewritten as Kiln writes it, with its values");
    }
    files.clear(); files[mir] = "\xEF\xBB\xBF[sample]\r\nenabled=1\r\nvalue=5\r\n";
    check(start(false).values.at("value") == "5", "UTF-8 BOM import");
    // item 3: a drop-in takes `enabled` from EMF's file once, when EMF's loader wrote it after Kiln's file
    struct Case { const char* what; const char* kiln; std::string emf; int kt, et; bool profile; const char* expect; };
    const Case cases3[] = {
        {"EMF newer, 1", "0", "[sample]\r\nenabled=1\r\nvalue=9\r\n", 1, 2, false, "1"},
        {"EMF newer, 0 (UTF-16)", "1", u16(u"[sample]\r\nenabled=0\r\nvalue=9\r\n"), 1, 2, false, "0"},
        {"EMF older", "0", "[sample]\r\nenabled=1\r\n", 2, 1, false, "0"},
        {"EMF file missing", "0", "", 1, 2, false, "0"},
        {"newer but written by Kiln (another profile)", "0", "[sample]\nenabled=1\nvalue=7\n", 1, 2, false, "0"},
        {"profile entry: its own ini wins", "0", "[sample]\r\nenabled=1\r\n", 1, 2, true, "0"},
    };
    for (const auto& c : cases3) {
        files.clear(); mtimes.clear();
        files[kini] = std::string("[sample]\nenabled=") + c.kiln + "\nvalue=7\n"; mtimes[kini] = c.kt;
        if (!c.emf.empty()) { files[mir] = c.emf; mtimes[mir] = c.et; }
        Store& st = start(c.profile);
        if (st.values.at("enabled") != c.expect || st.values.at("value") != "7") {
            std::fprintf(stderr, "FAIL: item 3 %s: enabled=%s value=%s\n", c.what, st.values.at("enabled").c_str(), st.values.at("value").c_str());
            return 1;
        }
        if (std::string(c.what) == "EMF newer, 1") {  // once: Kiln's next write makes both files Kiln's, and Kiln's wins
            persist(st);
            check(files.at(kini).find("\nenabled=1\n") != std::string::npos && files.at(mir).find('\r') == std::string::npos, "import persisted");
            mtimes[kini] = 3; mtimes[mir] = 4;  // Kiln writes its file, then the mirror
            files[kini] = "[sample]\nenabled=0\nvalue=7\n";  // later switched off in Kiln
            check(start(false).values.at("enabled") == "0", "after the import Kiln's file wins");
        }
    }
    std::printf("EMF UTF-16/BOM import and EMF-ran-last drop-in switch: %zu scenarios passed\n", std::size(cases3) + 2);
}
'''
f = out / "mod_switch_settings_test.cpp"
f.write_text(code)
subprocess.run(["g++", "-std=c++20", "-pthread", "-Wall", "-Wextra", "-I" + str(src), str(f), "-o", str(out / "mod_switch_settings_test")], check=True)
subprocess.run([str(out / "mod_switch_settings_test"), str(out.resolve())], check=True)
