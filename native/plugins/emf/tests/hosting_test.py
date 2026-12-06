# SPDX-License-Identifier: MIT
# Run the production ownership decision with an already-present EMF loader/core.
from pathlib import Path
import subprocess
import sys
src, out = map(Path, sys.argv[1:])
s = (src / "plugin.cpp").read_text()
a = s.index('    // 1. ')
b = s.index('    // services ', a)
body = s[a:b]
# the startup notice: EMF's own loader running (kiln-core's handoff), else the refusal or an outside EMF module
n0 = s.index("    if (emf_loader_running)")
notice = s[n0:s.index("\n", s.index("core_note(\"EMF's own loader is not needed", n0))]
# Drive the startup decision with the proxy's actual results, rather than re-reading chain files.
boot = (src / "../../../core/src/boot.cpp").read_text()
record = next(line for line in boot.splitlines() if "SetEnvironmentVariableW(kEmfChainNotice" in line)
test = r'''
#include <cassert>
#include <cwchar>
#include <string>
#include "boot_with_chain.h"
#include "emf_loader.h"
static bool flag, running, present; static int hosted, notes, shown; static std::string on_screen;
static void SetEnvironmentVariableW(const wchar_t*, const wchar_t* value) { flag = value != nullptr; }
// the proxy's refusal (kEmfChainNotice), or kiln-core's handoff that EMF's own loader runs (emf_loader.h kRunningVar)
static int GetEnvironmentVariableW(const wchar_t* name, wchar_t* out, int n) {
    const bool set = std::wcscmp(name, kEmfChainNotice) == 0 ? flag : running;
    if (set && out && n > 0) *out = L'1';
    return set;
}
static std::string emf_in_process() { return present || running ? "already loaded" : ""; }
static void proxy(const KilnBootInfo& b) {
    const bool skipped_emf = skipped_emf_chain(b);
''' + record + r'''
}
static void core_note(const char*) { ++notes; }
static void screen_note(const char* text) { ++shown; on_screen = text; }  // kiln.log has kiln-core's line already
static void ready() {
''' + body + notice + r'''
    ++hosted;
}
int main() {
    KilnChainEntry entries[2]{}; KilnBootInfo b{}; b.chain = entries; b.chain_count = 2;
    for (auto& e : entries) { e.status = KILN_CHAIN_REFUSED; e.detail = kEmfChainRefusal; }
    proxy(b); ready(); assert(notes == 1 && hosted == 1);
    b.chain_count = 0; proxy(b); ready(); assert(notes == 1 && hosted == 2); // parked copy after Repair
    present = true; ready(); assert(notes == 2 && hosted == 3); // an outside loader: still host mods
    assert(shown == 0);
    // EMF's own loader running next to Kiln (kiln-core found it): the owner's words on screen, not "not needed"; still host
    running = true; ready(); assert(notes == 2 && shown == 1 && hosted == 4);
    assert(on_screen == "EMF's own loader is running next to Kiln. Press Repair in the Kiln launcher to fix this.");
    b.chain_count = 2; proxy(b); ready(); assert(notes == 2 && shown == 2 && hosted == 5); // refused entries too: one notice
}
'''
f = out / "hosting_test.cpp"
f.write_text(test)
subprocess.run(["clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(src / "../../../core/src"), "-I" + str(src / "../../../core/abi"), str(f), "-o", str(out / "hosting_test")], check=True)
subprocess.run([str(out / "hosting_test")], check=True)
print("EMF host ownership, refusal notice and loader-running notice: 5 checks passed")

# Exercise the actual status-row reason expression and unsupported-call bookkeeping.
import re
util = (src / "util.cpp").read_text()
a = util.index('std::string unsupported_reason(std::string_view id) {')
b = util.index('std::string unsupported_json() {', a)
expr = re.search(r'\{"reason", (.+)\},', s := (src / "plugin.cpp").read_text()).group(1)
code = """#include <cassert>
#include <map>
#include <mutex>
#include <set>
#include <string>
std::mutex g_once_mutex;
std::map<std::string, std::set<std::string>> g_unsupported;
""" + util[a:b] + """
int main() {
 struct Mod { std::string id, reason; } mod{"pet", ""}; auto* m = &mod;
 g_unsupported["path_find"].insert("pet");
 std::string reason = """ + expr + """;
 assert(reason == "Some features are not available on Kiln yet: path_find");
 assert(unsupported_reason("another").empty());
 mod.reason = "needs dependency";
 assert((""" + expr + """) == mod.reason);
}
"""
f = out / "unsupported_test.cpp"
f.write_text(code)
subprocess.run(["clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(f), "-o", str(out / "unsupported_test")], check=True)
subprocess.run([str(out / "unsupported_test")], check=True)
print("EMF per-mod unavailable reason: 3 checks passed")

# A slow start must not consume the notice's display time before the first UI frame.
game = (src / "api_game.cpp").read_text()
note = game[game.index("struct Note {"):game.index("KilnHandle g_frame")]
expiry = game[game.index("    const uint64_t now = now_ms();", game.index("void KILN_CALL hud_frame")):game.index("    const float lh", game.index("void KILN_CALL hud_frame"))]
push = next(line for line in game.splitlines() if "g_notes.push_back({std::string(text)" in line)
f = out / "first_frame_test.cpp"
f.write_text("#include <cassert>\n#include <deque>\n#include <string>\n#include <cstdint>\n" + note +
             "uint64_t clock_ms = 5; uint64_t now_ms() { return clock_ms; }\nvoid frame() {\n" + expiry +
             "}\nint main() { std::string text = \"EMF\";\n" + push +
             "\nclock_ms += 60000; frame(); assert(g_notes.size() == 1); clock_ms += 10001; frame(); assert(g_notes.empty()); }\n")
subprocess.run(["clang++", "-std=c++20", str(f), "-o", str(out / "first_frame_test")], check=True)
subprocess.run([str(out / "first_frame_test")], check=True)
print("EMF notice lifetime: 2 checks passed")
