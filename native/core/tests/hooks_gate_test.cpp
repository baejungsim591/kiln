// SPDX-License-Identifier: MIT
// The Native tier through the Gate (dev.32 round 3, G5a) under Wine, no game: the real kiln.hooks (hooks*.cpp), its
// Native tier (hooks_gate.cpp), and the real Gate (gate_core.cpp + gate_service.cpp), with the rest of kiln-core
// stubbed. The "game" is this exe (its .text, .rdata and .data); gate-native-mod.dll plays an old native mod calling
// kiln.hooks' old members, kiln-gate-own.dll a kiln/services DLL of this build (Kiln's own binder code: api.cpp's loader
// tells the Native tier), kiln-gate-plugin.dll a plugin with a kiln-*.dll name (a caller like any other).
//  - classification of real memory: the exe's code, read-only data and data, private and executable pages, reserved,
//    no-access and guard pages, another module's and Kiln's own image, a range over two classes;
//  - the old write lands when it is made (any thread) and is recorded at the next turn as the calling module's raw entry
//    ("hooks:gate-native-mod.dll"), kept when that module goes; Kiln's own module is not recorded; unmapped memory still
//    answers KILN_ERR_NOT_FOUND;
//  - write_owned: a generation-0 owner's lands now, recorded and reverted at its removal (compare-before-write); a
//    generation-1 owner's is the Gate's RAW_WRITE (queued off the world thread, at once on it, refused for game code);
//  - the old read is a guarded copy as before, counted per module; read_owned is a Gate raw view (classified, budgeted,
//    REVOKED for a gone owner); pages that turn guarded, no-access or decommitted after a read saw them are refused on the
//    next read, PAGE_GUARD kept and the destination untouched, across a page boundary too (Codex R2-01); a readable source
//    and a destination that cannot be written: the normal read refusal (read_owned KILN_ERR_NOT_FOUND, kiln.gate raw_read
//    KILN_ERR_UNAVAILABLE), no fault out of either table (Codex R3-01);
//  - fix-read-perf (0.2.0-dev.32.1): reads after a working-set trim, a trimmed page turned guard, a page made executable,
//    freed memory and its addresses taken by guard pages, a region split by a protection change, reads across region
//    boundaries and another thread's stack guard page (never touched); read_owned costs the same anywhere in a 344 MB
//    uniform region (budget: 20 µs on Windows, where dev.32 took 0.5 ms at its start; 100 µs under Wine), also while the
//    thread reads 24 other allocations in turn (10 µs), and KilnApi.world from JIT code is priced;
//  - module-unload (0.2.0-dev.32.2): gate-unload-mod.dll loaded, read and freed: the loader tells the unload while the image
//    is still mapped (a classification then does not keep it), its old range is asked of the system afterwards (unmapped:
//    refused without a fault; guard pages there: PAGE_GUARD kept; private memory there: game data), and KilnApi.world from
//    code there now is not the gone DLL's;
//  - patch is the owner's raw patch, closed by unpatch ("unpatched") and revoke_owner ("restored"); a RAW_PATCH through
//    kiln.gate is restored when its owner retires;
//  - "sym:" refs through sigdb; KilnApi's advanced members counted per module in hooks.json "nativeTier";
//  - without the Gate, every member as before;
//  - note_owned (G5b): a hosted loader's own write (bytes already there) becomes its sub-owner's raw entry
//    ("emf:<pkg>" from kiln.gate bind_foreign), notes of one place coalesce, revoking the host reverts what still holds the
//    noted bytes (compare-before-write) and keeps a KEEP note; refused arguments; UNAVAILABLE without the Gate.
//   native/core/tests/test-hooks-gate.sh
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "guard.h"
#include "image.h"
#include "log.h"
#include "registry.h"
#include "services/gate_host.h"
#include "services/hooks_chain.h"
#include "services/hooks_internal.h"
#include "services/kiln_gate.h"
#include "services/kiln_hooks.h"
#include "services/service.h"
#include "sigdb.h"
#include "tick.h"
#include "worldinfo.h"

// ---------------------------------------------------------------------------------------------------------------------
// Stubs for the rest of kiln-core
namespace {
std::mutex g_log_mutex;
std::vector<std::string> g_lines;
std::mutex& g_map_mutex = *new std::mutex;
std::vector<std::string>& g_map_writes = *new std::vector<std::string>;
std::filesystem::path g_state_dir;
std::vector<kiln::svc::Service*> g_services;
std::mutex g_owner_mutex;
std::map<KilnOwner, std::string> g_owner_names = {{0, "kiln"}};
std::set<KilnOwner> g_retired;
KilnOwner g_next_owner = 100;
struct Observer {
    KilnOwner observer;
    void(KILN_CALL* fn)(KilnOwner, void*);
    void* user;
};
std::vector<Observer> g_observers;
DWORD g_world_thread = 0;  // the server world's thread (the test's main thread)
uintptr_t g_counter = 0;   // the sigdb symbol "test/counter" (a VirtualAlloc'd page)
}  // namespace

namespace kiln {
ImageInfo g_image;
const ImageInfo& image() { return g_image; }
const Paths& paths() {
    static Paths p;
    p.state = g_state_dir;
    return p;
}
std::string to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    std::string s(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                                          nullptr, nullptr)),
                  0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), static_cast<int>(s.size()), nullptr,
                        nullptr);
    return s;
}
std::wstring to_wide(std::string_view s) {
    if (s.empty()) return {};
    std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)),
                   0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), static_cast<int>(w.size()));
    return w;
}
double now_ms() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return 1000.0 * static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}
std::string utc_now() { return "2026-01-01T00:00:00Z"; }
bool write_file_atomic(const std::filesystem::path& file, std::string_view text) {
    if (file.filename() == L"hooks.json") {
        std::lock_guard lock(g_map_mutex);
        g_map_writes.emplace_back(text);
    }
    return true;
}
bool read_file(const std::filesystem::path&, std::string*) { return false; }
std::string jsonc_to_json(std::string_view text) { return std::string(text); }
namespace log {
void writef(int level, const char*, const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_log_mutex);
    g_lines.push_back(std::string(level == KILN_LOG_ERROR ? "E " : level == KILN_LOG_WARN ? "W " : "I ") + buf);
}
}  // namespace log
namespace guard {
bool task(KilnTaskFn fn, void* user, unsigned long* code) {
    __try {
        fn(user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}
}  // namespace guard
namespace reg {
KilnOwner owner_create(std::string_view id) {
    std::lock_guard l(g_owner_mutex);
    const KilnOwner o = ++g_next_owner;
    g_owner_names[o] = std::string(id);
    return o;
}
std::string owner_name(KilnOwner o) {
    std::lock_guard l(g_owner_mutex);
    auto it = g_owner_names.find(o);
    return it == g_owner_names.end() || g_retired.count(o) ? "(revoked)" : it->second;
}
bool owner_alive(KilnOwner o) {
    std::lock_guard l(g_owner_mutex);
    return o && g_owner_names.count(o) && !g_retired.count(o);
}
KilnOwner owner_find(std::string_view id) {  // registry.cpp's: the newest live owner with exactly this id
    std::lock_guard l(g_owner_mutex);
    KilnOwner best = 0;
    for (const auto& [o, name] : g_owner_names)
        if (o > best && name == id && !g_retired.count(o)) best = o;
    return best;
}
void owner_revoke(KilnOwner o) {
    std::vector<Observer> obs;
    {
        std::lock_guard l(g_owner_mutex);
        if (!g_owner_names.count(o) || !g_retired.insert(o).second) return;
        obs = g_observers;
    }
    for (const Observer& x : obs)
        if (x.observer != o) x.fn(o, x.user);
}
KilnResult add_owner_retiring(KilnOwner observer, OwnerRetiringFn fn, void* user, KilnHandle*) {
    std::lock_guard l(g_owner_mutex);
    g_observers.push_back(Observer{observer, fn, user});
    return KILN_OK;
}
KilnResult remove_owner_retiring(KilnHandle) { return KILN_ERR_NOT_FOUND; }
}  // namespace reg
namespace tick {
bool typed_install_pre() { return false; }
KilnResult session(KilnSessionInfo* out) { *out = {}; out->size = sizeof *out; return KILN_OK; }
KilnResult subscribe_world(KilnOwner, KilnWorldEventFn, void*, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
bool on_world_thread(uint32_t kind) { return kind == KILN_WORLD_SERVER && GetCurrentThreadId() == g_world_thread; }
}  // namespace tick
namespace worldinfo {
uintptr_t world(uint32_t kind) { return kind == KILN_WORLD_SERVER ? 0x1000 : 0; }
uintptr_t singleton(uintptr_t, std::string_view name) { return name == "ServerPlayers" ? 0x2000 : 0; }
}  // namespace worldinfo
namespace sigdb {
bool symbol(std::string_view name, uintptr_t* out) {
    if (name != "test/counter" || !g_counter) return false;
    *out = g_counter;
    return true;
}
bool constant(std::string_view name, int64_t* out) {
    if (name != "test/size") return false;
    *out = 42;
    return true;
}
bool any_symbol(std::string_view name, uintptr_t* out) { return symbol(name, out); }
bool any_constant(std::string_view name, int64_t* out) { return constant(name, out); }
std::vector<uintptr_t> scan_code(const Pattern&, size_t) { return {}; }
bool hole_value_at(const Pattern&, uintptr_t, std::string_view, int64_t*) { return false; }
bool load_fragment(std::string_view, const std::filesystem::path&, const std::filesystem::path&, FragmentSummary*,
                   std::string*, KilnOwner) {
    return false;
}
bool unload_fragment(std::string_view) { return false; }
bool file_bytes(uintptr_t a, uint8_t* out, size_t n) {
    std::memcpy(out, reinterpret_cast<const void*>(a), n);
    return true;
}
std::string code_difference_note(uintptr_t, const uint8_t*, const uint8_t*, size_t, size_t) { return {}; }
std::string symbol_name_at(uintptr_t) { return {}; }
std::vector<LiveDiff> live_differs() { return {}; }
uint64_t sig_revision() { return 1; }
bool sig(std::string_view, SigInfo*) { return false; }
bool sig_status(std::string_view, uintptr_t*, SigStatus*, std::string*) { return false; }
bool sig_at(uintptr_t, SigInfo*) { return false; }
bool fingerprint(uintptr_t, hooks::fp::Fingerprint*) { return false; }
}  // namespace sigdb
namespace caps {
void fragment_rows(std::string_view) {}
void fragment_gone(std::string_view) {}
}  // namespace caps
namespace svc {
Registrar::Registrar(Service* s) { g_services.push_back(s); }
}  // namespace svc
}  // namespace kiln

// ---------------------------------------------------------------------------------------------------------------------
namespace {

int g_fail = 0, g_pass = 0;
void check(bool ok, const char* what, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    std::fflush(stdout);
    ok ? ++g_pass : ++g_fail;
}
bool log_has(const std::string& needle) {
    std::lock_guard lock(g_log_mutex);
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}
bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

kiln::svc::Service* service(const char* name) {
    for (auto* s : g_services)
        if (std::strcmp(s->name, name) == 0) return s;
    return nullptr;
}

using WriteFn = KilnResult (*)(const KilnHooksApi*, uintptr_t, const void*, size_t);
using ReadFn = KilnResult (*)(const KilnHooksApi*, uintptr_t, void*, size_t);
using PatchFn = KilnResult (*)(const KilnHooksApi*, KilnOwner, uintptr_t, const void*, size_t, KilnHandle*);
using CodeFn = const void* (*)();
struct Mod {
    HMODULE h = nullptr;
    WriteFn write = nullptr;
    ReadFn read = nullptr;
    PatchFn patch = nullptr;
    CodeFn code = nullptr;
};
Mod load_mod(const wchar_t* file) {
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const auto path = std::filesystem::path(std::wstring(exe, n)).parent_path() / file;
    Mod m;
    m.h = LoadLibraryW(path.c_str());
    if (!m.h) return m;
    m.write = reinterpret_cast<WriteFn>(GetProcAddress(m.h, "mod_write"));
    m.read = reinterpret_cast<ReadFn>(GetProcAddress(m.h, "mod_read"));
    m.patch = reinterpret_cast<PatchFn>(GetProcAddress(m.h, "mod_patch"));
    m.code = reinterpret_cast<CodeFn>(GetProcAddress(m.h, "mod_code"));
    return m;
}

const KilnHooksApi* H = nullptr;
uint64_t g_step = 0;
void turn() { kiln::gate::turn(KILN_WORLD_SERVER, ++g_step); }
std::string report() {
    const KilnGateApi* g = kiln::gate::table();
    size_t len = 0;
    g->report_json(nullptr, 0, &len);
    std::string s(len + 1, '\0');
    g->report_json(s.data(), s.size(), &len);
    s.resize(len);
    return s;
}
std::string addr(uintptr_t a, size_t n) {
    char b[64];
    std::snprintf(b, sizeof b, "addr:0x%llx:%zu", static_cast<unsigned long long>(a), n);
    return b;
}
uint32_t u32(uintptr_t a) {
    uint32_t v;
    std::memcpy(&v, reinterpret_cast<const void*>(a), 4);
    return v;
}

// the game: this exe's sections
int g_data_var = 7;                                // .data
const char g_rodata[] = "kiln-gate-test read-only";  // .rdata
__declspec(noinline) int game_code(int x) { return x * 3 + g_data_var; }

void setup_image() {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    kiln::g_image.base = base;
    kiln::g_image.size = nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if ((sh[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) && !kiln::g_image.text) {
            kiln::g_image.text = reinterpret_cast<const uint8_t*>(base + sh[i].VirtualAddress);
            kiln::g_image.text_size = sh[i].Misc.VirtualSize;
        }
    kiln::g_image.side = KILN_SIDE_SERVER;
}

void test_without_gate(const Mod& mod) {
    // kiln.gate is not running yet (an early plugin, safe idle): every member as before the Gate, nothing recorded
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const uint32_t v = 0x1234;
    check(mod.write(H, reinterpret_cast<uintptr_t>(page), &v, 4) == KILN_OK && u32(reinterpret_cast<uintptr_t>(page)) == 0x1234,
          "no Gate: the old write lands as before");
    uint32_t r = 0;
    check(mod.read(H, reinterpret_cast<uintptr_t>(page), &r, 4) == KILN_OK && r == 0x1234, "no Gate: the old read reads as before");
    check(mod.read(H, 0x10, &r, 4) == KILN_ERR_NOT_FOUND, "no Gate: an unreadable address is KILN_ERR_NOT_FOUND as before");
    const KilnOwner o = kiln::reg::owner_create("mod:early");
    check(H->write_owned(o, reinterpret_cast<uintptr_t>(page) + 4, &v, 4) == KILN_OK && u32(reinterpret_cast<uintptr_t>(page) + 4) == 0x1234,
          "no Gate: write_owned writes now");
    check(H->read_owned(o, reinterpret_cast<uintptr_t>(page), &r, 4) == KILN_OK && r == 0x1234, "no Gate: read_owned reads");
    const uint32_t before = 0;
    check(H->note_owned(o, reinterpret_cast<uintptr_t>(page) + 4, &before, &v, 4, KILN_GATE_REMOVAL_REVERT, KilnStr{nullptr, 0}) ==
              KILN_ERR_UNAVAILABLE,
          "no Gate: note_owned records nothing (KILN_ERR_UNAVAILABLE)");
    VirtualFree(page, 0, MEM_RELEASE);
}

// note_owned (G5b): a hosted loader's own write, as kiln-set, kiln-shroudtopia and kiln-emf's get_component diff make them
void test_noted() {
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(page);
    const KilnGateApi* G = kiln::gate::table();
    const KilnOwner host = kiln::reg::owner_create("plugin:kiln-emf");
    KilnOwner sub = 0, same = 0, other = 0;
    const KilnStr emf{"emf", 3}, pkg{"Big_Stacks", 10}, pkg2{"herald", 6};
    check(G->bind_foreign(host, emf, pkg, &sub) == KILN_OK && sub && G->bind_foreign(host, emf, KilnStr{"big_stacks", 10}, &same) == KILN_OK &&
              same == sub && G->bind_foreign(host, emf, pkg2, &other) == KILN_OK && other && other != sub,
          "bind_foreign: one sub-owner per package (names fold to lower case), another for another package");
    // the host's own write, then the note: the bytes are not written again
    const uint32_t zero = 0, a = 0x41, b = 0x42, c = 0x43;
    std::memcpy(page, &a, 4);
    const std::string src = "emf get_component CurrentTransform e:7";
    check(H->note_owned(sub, p, &zero, &a, 4, KILN_GATE_REMOVAL_REVERT, KilnStr{src.data(), src.size()}) == KILN_OK && u32(p) == 0x41,
          "note_owned records the host's write without writing");
    std::memcpy(page, &b, 4);
    check(H->note_owned(sub, p, &a, &b, 4, KILN_GATE_REMOVAL_REVERT, KilnStr{src.data(), src.size()}) == KILN_OK, "a second note of the place");
    std::memcpy(page + 8, &a, 4);
    H->note_owned(sub, p + 8, &zero, &a, 4, KILN_GATE_REMOVAL_REVERT, KilnStr{nullptr, 0});
    std::memcpy(page + 16, &a, 4);
    H->note_owned(sub, p + 16, &zero, &a, 4, KILN_GATE_REMOVAL_KEEP, KilnStr{nullptr, 0});
    std::memcpy(page + 24, &c, 4);
    H->note_owned(other, p + 24, &zero, &c, 4, KILN_GATE_REMOVAL_REVERT, KilnStr{nullptr, 0});
    turn();
    const std::string r = report();
    check(has(r, "{\"ref\":\"" + addr(p, 4) + "\",\"kind\":\"write\",\"who\":\"emf:big_stacks\",\"generation\":0"),
          "...as the package's raw entry, generation 0, named emf:<pkg>", r.substr(0, 600));
    check(has(r, "\"source\":\"" + src + "\"") && has(r, "\"writes\":2"), "...with the host's label; two notes of one place: one row, 2 writes");
    check(has(r, "\"who\":\"emf:herald\""), "another package's note is its own row");
    // the game changes one of them; then the host goes: its packages go with it
    std::memcpy(page + 8, &c, 4);
    kiln::reg::owner_revoke(host);
    turn();
    turn();
    check(u32(p) == 0 && u32(p + 24) == 0, "revoking the host reverts its packages' noted bytes still in place (the first before)");
    check(u32(p + 8) == 0x43, "...keeps a place the game changed since (drifted)");
    check(u32(p + 16) == 0x41, "...and keeps a KEEP note's bytes (the host puts them back itself)");
    // refusals
    check(H->note_owned(0, p, &zero, &a, 4, 0, KilnStr{nullptr, 0}) == KILN_ERR_INVALID_ARGUMENT &&
              H->note_owned(other, p, nullptr, &a, 4, 0, KilnStr{nullptr, 0}) == KILN_ERR_INVALID_ARGUMENT &&
              H->note_owned(other, p, &zero, &a, 0, 0, KilnStr{nullptr, 0}) == KILN_ERR_INVALID_ARGUMENT &&
              H->note_owned(other, p, &zero, &a, 4097, 0, KilnStr{nullptr, 0}) == KILN_ERR_INVALID_ARGUMENT &&
              H->note_owned(other, p, &zero, &a, 4, 7, KilnStr{nullptr, 0}) == KILN_ERR_INVALID_ARGUMENT,
          "note_owned refuses owner 0, NULL bytes, 0 or over 4096 bytes and a bad removal");
    check(H->note_owned(other, p, &zero, &a, 4, 0, KilnStr{nullptr, 0}) == KILN_ERR_REVOKED, "a revoked package: KILN_ERR_REVOKED");
    const KilnOwner live = kiln::reg::owner_create("mod:old2");
    check(H->note_owned(live, p, reinterpret_cast<const void*>(0x10), &a, 4, 0, KilnStr{nullptr, 0}) == KILN_ERR_NOT_FOUND,
          "unreadable before bytes: KILN_ERR_NOT_FOUND");
    VirtualFree(page, 0, MEM_RELEASE);
}

void test_classification(const Mod& mod, const Mod& own) {
    using kiln::hooks::raw_classify;
    check(raw_classify(reinterpret_cast<uintptr_t>(&game_code), 4) == KILN_GATE_RAW_GAME_CODE, "the exe's code: game code");
    check(raw_classify(reinterpret_cast<uintptr_t>(&g_data_var), 4) == KILN_GATE_RAW_GAME_DATA, "the exe's .data: game data");
    check(raw_classify(reinterpret_cast<uintptr_t>(g_rodata), 4) == KILN_GATE_RAW_GAME_RDATA, "the exe's .rdata: game read-only data");
    check(raw_classify(kiln::g_image.base, 2) == KILN_GATE_RAW_GAME_RDATA, "the exe's headers: read-only");
    auto* rw = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    auto* rx = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    auto* res = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE, PAGE_NOACCESS));
    auto* na = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS));
    auto* guard = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE | PAGE_GUARD));
    check(raw_classify(reinterpret_cast<uintptr_t>(rw) + 100, 8) == KILN_GATE_RAW_GAME_DATA, "private read/write memory: game data");
    check(raw_classify(reinterpret_cast<uintptr_t>(rx), 8) == KILN_GATE_RAW_OTHER_IMAGE,
          "executable memory outside any module: another module's (JIT, trampolines), not game data");
    check(raw_classify(reinterpret_cast<uintptr_t>(res), 4) == KILN_GATE_RAW_UNMAPPED, "reserved memory: unmapped");
    check(raw_classify(reinterpret_cast<uintptr_t>(na), 4) == KILN_GATE_RAW_UNMAPPED, "no-access pages: unmapped");
    check(raw_classify(reinterpret_cast<uintptr_t>(guard), 4) == KILN_GATE_RAW_UNMAPPED, "guard pages: unmapped");
    check(raw_classify(0, 4) == KILN_GATE_RAW_UNMAPPED && raw_classify(0x10, 4) == KILN_GATE_RAW_UNMAPPED, "null and low memory: unmapped");
    check(raw_classify(reinterpret_cast<uintptr_t>(GetModuleHandleW(L"kernel32.dll")) + 0x1000, 4) == KILN_GATE_RAW_OTHER_IMAGE,
          "another module's image");
    check(raw_classify(reinterpret_cast<uintptr_t>(mod.code()), 4) == KILN_GATE_RAW_OTHER_IMAGE, "a native mod's DLL: another module's image");
    check(raw_classify(reinterpret_cast<uintptr_t>(own.code()), 4) == KILN_GATE_RAW_KILN_IMAGE, "a kiln-*.dll: Kiln's own image");
    // a range over two regions takes the more restrictive class (data, then no-access)
    auto* two = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    DWORD old = 0;
    VirtualProtect(two + 4096, 4096, PAGE_NOACCESS, &old);
    check(raw_classify(reinterpret_cast<uintptr_t>(two) + 4090, 12) == KILN_GATE_RAW_UNMAPPED, "data running into a no-access page: unmapped");
    check(raw_classify(reinterpret_cast<uintptr_t>(two) + 4000, 90) == KILN_GATE_RAW_GAME_DATA, "...and data alone: game data");
    VirtualFree(rx, 0, MEM_RELEASE);
    VirtualFree(res, 0, MEM_RELEASE);
    VirtualFree(na, 0, MEM_RELEASE);
    VirtualFree(guard, 0, MEM_RELEASE);
    VirtualFree(two, 0, MEM_RELEASE);
    VirtualFree(rw, 0, MEM_RELEASE);
    // symbol refs
    uintptr_t a = 0;
    size_t n = 0;
    check(kiln::hooks::raw_symbol_ref("sym:test/counter+0x10:4", &a, &n) && a == g_counter + 0x10 && n == 4, "sym:<name>+0x10:4");
    check(kiln::hooks::raw_symbol_ref("sym:test/counter:8", &a, &n) && a == g_counter && n == 8, "sym:<name>:8 (no offset)");
    check(kiln::hooks::raw_symbol_ref("sym:test/counter-0x8:2", &a, &n) && a == g_counter - 8, "sym:<name>-0x8:2");
    check(!kiln::hooks::raw_symbol_ref("sym:nope+0:4", &a, &n) && !kiln::hooks::raw_symbol_ref("sym:test/counter+0x10", &a, &n) &&
              !kiln::hooks::raw_symbol_ref("sym:test/counter:0", &a, &n) && !kiln::hooks::raw_symbol_ref("game:items/wood/maxStack:4", &a, &n),
          "an unknown symbol, no length, a zero length and a game path resolve to nothing here");
}

void test_old_members(const Mod& mod, const Mod& own, const Mod& plug) {
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(page);
    // the old write from a job thread: lands before the call returns, recorded at the next turn
    std::atomic<bool> landed{false};
    std::thread job([&] {
        const uint32_t v = 0xabcd;
        landed = mod.write(H, p + 16, &v, 4) == KILN_OK && u32(p + 16) == 0xabcd;
    });
    job.join();
    check(landed, "the old write from another thread lands when it is made (as before the Gate)");
    check(!has(report(), addr(p + 16, 4)), "...nothing recorded before the Gate's turn");
    turn();
    const std::string rep = report();
    check(has(rep, "{\"ref\":\"" + addr(p + 16, 4) + "\",\"kind\":\"write\",\"who\":\"hooks:gate-native-mod.dll\",\"generation\":0,\"class\":\"data\""),
          "at the turn it is a raw entry of the module that wrote it", rep.substr(0, 600));
    check(has(rep, "\"source\":\"kiln.hooks write\""), "its source names the old member");
    // the same through Kiln's own module: binder access, not recorded
    const uint32_t w = 0x5555;
    check(own.write(H, p + 32, &w, 4) == KILN_OK && u32(p + 32) == 0x5555, "Kiln's own module writes as before");
    turn();
    check(!has(report(), addr(p + 32, 4)), "...and is no mod's raw entry");
    // a plugin's DLL named kiln-*.dll is no service of Kiln's: its write is its raw entry
    check(plug.write(H, p + 40, &w, 4) == KILN_OK, "a kiln-*.dll plugin writes");
    turn();
    check(has(report(), "\"ref\":\"" + addr(p + 40, 4) + "\",\"kind\":\"write\",\"who\":\"hooks:kiln-gate-plugin.dll\""),
          "...recorded as its raw entry: a file name makes no module Kiln's own");
    // results as before
    check(mod.write(H, 0x10, &w, 4) == KILN_ERR_NOT_FOUND, "the old write into unmapped memory: KILN_ERR_NOT_FOUND as before");
    uint32_t r = 0;
    check(mod.read(H, p + 16, &r, 4) == KILN_OK && r == 0xabcd, "the old read reads as before (counted per module)");
    check(mod.read(H, 0x10, &r, 4) == KILN_ERR_NOT_FOUND, "the old read of unmapped memory: KILN_ERR_NOT_FOUND as before");
    check(own.read(H, p + 32, &r, 4) == KILN_OK && r == 0x5555, "Kiln's own module reads as before");
    // the module's write is kept when the module goes (no owner to revert for)
    VirtualFree(page, 0, MEM_RELEASE);
}

void test_owned(const Mod&) {
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(page);
    const KilnOwner old = kiln::reg::owner_create("mod:old"), nw = kiln::reg::owner_create("mod:new");
    const uint32_t a = 0x11, b = 0x22, c = 0x33;
    // generation 0: now, recorded, reverted at removal
    std::atomic<bool> now{false};
    std::thread job([&] { now = H->write_owned(old, p, &a, 4) == KILN_OK && u32(p) == 0x11; });
    job.join();
    check(now, "write_owned of a generation-0 owner lands at once on any thread");
    H->write_owned(old, p + 4, &b, 4);
    turn();
    check(has(report(), "{\"ref\":\"" + addr(p, 4) + "\",\"kind\":\"write\",\"who\":\"old\",\"generation\":0,\"class\":\"data\""),
          "...recorded as the owner's raw entry");
    std::memcpy(page + 4, &c, 4);  // the game changed the second one since
    kiln::reg::owner_revoke(old);
    turn();
    turn();
    check(u32(p) == 0 && u32(p + 4) == 0x33, "its removal reverts what still holds its bytes and keeps what the game changed");
    check(has(report(), "drifted") && has(report(), "reverted"), "...reported reverted and drifted");
    // generation 1: kiln.gate's RAW_WRITE
    std::atomic<KilnResult> rc{KILN_ERR_INTERNAL};
    std::thread job2([&] { rc = H->write_owned(nw, p + 8, &a, 4); });
    job2.join();
    check(rc == KILN_OK && u32(p + 8) == 0, "write_owned of a generation-1 owner off the world thread: queued for the Gate's turn");
    turn();
    check(u32(p + 8) == 0x11, "...applied at the turn");
    check(H->write_owned(nw, p + 12, &b, 4) == KILN_OK && u32(p + 12) == 0x22, "on the world thread: at once (NOW)");
    uint8_t ret = 0xc3;
    check(H->write_owned(nw, reinterpret_cast<uintptr_t>(&game_code), &ret, 1) == KILN_ERR_UNAVAILABLE &&
              *reinterpret_cast<const uint8_t*>(&game_code) != 0xc3,
          "a generation-1 data write into game code is refused (gate:raw_unsafe), nothing written");
    std::vector<uint8_t> big(5000, 1);
    check(H->write_owned(nw, p, big.data(), big.size()) == KILN_ERR_INVALID_ARGUMENT, "generation 1: more than 4096 bytes is refused");
    // read_owned: a raw view
    uint32_t r = 0;
    check(H->read_owned(nw, p + 8, &r, 4) == KILN_OK && r == 0x11, "read_owned reads through the Gate");
    check(H->read_owned(nw, 0x10, &r, 4) == KILN_ERR_NOT_FOUND, "read_owned of unmapped memory: KILN_ERR_NOT_FOUND");
    check(H->read_owned(old, p, &r, 4) == KILN_ERR_REVOKED, "read_owned of a gone owner: KILN_ERR_REVOKED");
    check(H->read_owned(nw, p, &r, (size_t{1} << 20) + 1) == KILN_ERR_INVALID_ARGUMENT, "read_owned over 1 MiB: KILN_ERR_INVALID_ARGUMENT");
    check(H->write_owned(0, p, &a, 4) == KILN_ERR_INVALID_ARGUMENT && H->read_owned(0, p, &r, 4) == KILN_ERR_INVALID_ARGUMENT,
          "owner 0: KILN_ERR_INVALID_ARGUMENT");
    // a symbol ref through kiln.gate's raw tier, resolved by the back-end
    const std::string ref = "raw[sym:test/counter+0x10:4]";
    KilnGateWrite gw{};
    gw.size = sizeof gw;
    gw.kind = KILN_GATE_RAW_WRITE;
    gw.ref = KilnStr{ref.data(), ref.size()};
    gw.value.type = KILN_CV_INT;
    gw.value.i = 0x77;
    uint64_t t = 0;
    kiln::gate::table()->write(nw, &gw, &t);
    turn();
    check(u32(g_counter + 0x10) == 0x77 && has(report(), "\"ref\":\"sym:test/counter+0x10:4\""),
          "kiln.gate raw[sym:...] resolved through sigdb, named by its symbol in the report");
    VirtualFree(page, 0, MEM_RELEASE);
}

// Codex R2-01: read_owned asks about the pages it reads at every read (nothing remembered between reads)
void test_read_changes() {
    auto* two = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(two);
    std::memset(two, 0x5a, 8192);
    const KilnOwner o = kiln::reg::owner_create("mod:reader");
    constexpr uint64_t kAsWas = 0xeeeeeeeeeeeeeeeeull, kData = 0x5a5a5a5a5a5a5a5aull;
    uint64_t v = 0;
    auto read = [&](uintptr_t a) {
        v = kAsWas;
        return H->read_owned(o, a, &v, 8);
    };
    auto guarded = [](uintptr_t a) {
        MEMORY_BASIC_INFORMATION m{};
        return VirtualQuery(reinterpret_cast<const void*>(a), &m, sizeof m) && (m.Protect & PAGE_GUARD);
    };
    DWORD was = 0;
    check(read(p + 8) == KILN_OK && v == kData, "read_owned of fresh data");
    VirtualProtect(two, 4096, PAGE_READWRITE | PAGE_GUARD, &was);
    check(read(p + 8) == KILN_ERR_NOT_FOUND && read(p + 8) == KILN_ERR_NOT_FOUND && v == kAsWas && guarded(p),
          "...a guard page since: refused twice, PAGE_GUARD kept, nothing copied");
    VirtualProtect(two, 4096, PAGE_READWRITE, &was);
    check(read(p + 8) == KILN_OK && v == kData, "...readable again: reads");
    VirtualProtect(two, 4096, PAGE_NOACCESS, &was);
    check(read(p + 8) == KILN_ERR_NOT_FOUND && v == kAsWas, "...no-access since: refused, nothing copied");
    VirtualProtect(two, 4096, PAGE_READWRITE, &was);
    check(read(p + 4092) == KILN_OK && v == kData, "a read across two pages");
    VirtualFree(two + 4096, 4096, MEM_DECOMMIT);
    check(read(p + 4092) == KILN_ERR_NOT_FOUND && v == kAsWas, "...its second page decommitted since: refused, nothing copied");
    VirtualAlloc(two + 4096, 4096, MEM_COMMIT, PAGE_READWRITE);
    std::memset(two + 4096, 0x5a, 4096);
    check(read(p + 4092) == KILN_OK && v == kData, "...committed again: reads");
    VirtualProtect(two + 4096, 4096, PAGE_READWRITE | PAGE_GUARD, &was);
    check(read(p + 4092) == KILN_ERR_NOT_FOUND && v == kAsWas && guarded(p + 4096),
          "...its second page a guard page since: refused, nothing copied, PAGE_GUARD kept");
    VirtualProtect(two + 4096, 4096, PAGE_READWRITE, &was);
    // fix-read-perf: pages outside the working set (trimmed) are asked of VirtualQuery; one that turned guard while it was
    // out is refused like any other
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    check(read(p + 8) == KILN_OK && v == kData, "after a working-set trim: reads");
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    VirtualProtect(two, 4096, PAGE_READWRITE | PAGE_GUARD, &was);
    check(read(p + 8) == KILN_ERR_NOT_FOUND && v == kAsWas && guarded(p), "...a trimmed page made a guard page since: refused, PAGE_GUARD kept");
    VirtualProtect(two, 4096, PAGE_READWRITE, &was);
    check(read(p + 8) == KILN_OK && v == kData, "...readable again: reads");
    // the page's protection now names the class: made executable since, it is another module's (JIT), still readable
    VirtualProtect(two, 4096, PAGE_EXECUTE_READ, &was);
    check(kiln::hooks::raw_classify(p + 8, 8) == KILN_GATE_RAW_OTHER_IMAGE && read(p + 8) == KILN_OK && v == kData,
          "made executable since: another module's, read");
    VirtualProtect(two, 4096, PAGE_READWRITE, &was);
    check(kiln::hooks::raw_classify(p + 8, 8) == KILN_GATE_RAW_GAME_DATA, "...read/write again: game data");
    // freed since, then its addresses taken by a guard page (an allocation's addresses used again: a new thread's stack)
    VirtualFree(two, 0, MEM_RELEASE);
    check(read(p + 8) == KILN_ERR_NOT_FOUND && v == kAsWas, "freed since: refused, nothing copied");
    auto* again = static_cast<uint8_t*>(VirtualAlloc(two, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE | PAGE_GUARD));
    if (again == two)
        check(read(p + 8) == KILN_ERR_NOT_FOUND && v == kAsWas && guarded(p) && read(p + 4100) == KILN_ERR_NOT_FOUND && guarded(p + 4096),
              "...its addresses a guard page now: refused, PAGE_GUARD kept on both pages");
    else
        check(true, "...its addresses a guard page now: not checked (the address was taken meanwhile)");
    if (again) VirtualFree(again, 0, MEM_RELEASE);
}

// fix-read-perf: a region split by a protection change after reads saw it whole, and reads across a region boundary
void test_read_regions() {
    auto* r = static_cast<uint8_t*>(VirtualAlloc(nullptr, 3 * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(r);
    std::memset(r, 0x5a, 3 * 4096);
    const KilnOwner o = kiln::reg::owner_create("mod:regions");
    constexpr uint64_t kAsWas = 0xeeeeeeeeeeeeeeeeull, kData = 0x5a5a5a5a5a5a5a5aull;
    uint64_t v = 0;
    auto read = [&](uintptr_t a) {
        v = kAsWas;
        return H->read_owned(o, a, &v, 8);
    };
    check(read(p + 8) == KILN_OK && read(p + 4096 + 8) == KILN_OK && read(p + 2 * 4096 + 8) == KILN_OK && v == kData,
          "three pages of one region read");
    DWORD was = 0;
    VirtualProtect(r + 4096, 4096, PAGE_NOACCESS, &was);  // one region becomes three
    check(read(p + 8) == KILN_OK && v == kData && read(p + 2 * 4096 + 8) == KILN_OK && v == kData,
          "its middle page made no-access since: the first and last pages still read");
    check(read(p + 4096 + 8) == KILN_ERR_NOT_FOUND && v == kAsWas, "...the middle page is refused, nothing copied");
    check(read(p + 4092) == KILN_ERR_NOT_FOUND && v == kAsWas && read(p + 2 * 4096 - 4) == KILN_ERR_NOT_FOUND && v == kAsWas,
          "...a read running into it from either side is refused, nothing copied");
    VirtualProtect(r + 4096, 4096, PAGE_READONLY, &was);  // read/write, read-only, read/write: three readable regions
    check(read(p + 4092) == KILN_OK && v == kData && read(p + 2 * 4096 - 4) == KILN_OK && v == kData,
          "read-only now: reads across both region boundaries");
    // another thread's stack guard page: never touched
    std::atomic<uintptr_t> guard_page{0};
    std::atomic<bool> done{false};
    std::thread t([&] {
        const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
        guard_page = reinterpret_cast<uintptr_t>(tib->StackLimit) - 4096;
        while (!done) Sleep(1);
    });
    while (!guard_page) Sleep(1);
    auto guard_now = [&] {
        MEMORY_BASIC_INFORMATION m{};
        return VirtualQuery(reinterpret_cast<const void*>(guard_page.load()), &m, sizeof m) && (m.Protect & PAGE_GUARD);
    };
    if (guard_now())
        check(read(guard_page + 8) == KILN_ERR_NOT_FOUND && v == kAsWas && read(guard_page + 8) == KILN_ERR_NOT_FOUND && guard_now(),
              "another thread's stack guard page: refused twice, its PAGE_GUARD kept");
    else
        check(true, "another thread's stack guard page: not checked (no guard page below its stack limit here)");
    done = true;
    t.join();
    VirtualFree(r, 0, MEM_RELEASE);
}

// fix-read-perf: a read of game data costs the same anywhere in a large uniform region. dev.32's VirtualQuery per read
// walked the region from the read to its end: 0.55 ms at the start of a 344 MB one on Windows (HadToRegister's item data,
// 5 FPS), 5-10 µs under Wine. Budget: 20 µs a read on Windows, 100 µs under Wine (a loaded build machine), and the start no
// dearer than the end, 2x plus 2 µs (under Wine a short run is asked of VirtualQuery, about half QueryWorkingSetEx's cost;
// dev.32 under Wine: 5.4 µs at the start, 0.8 µs at the end). Reads at the start, middle and end, best of five batches.
void test_read_cost_large() {
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    const size_t size = size_t{344} << 20;
    auto* r = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!r) return check(false, "a 344 MB region for the read cost");
    for (size_t off = 0; off < size; off += 4096) r[off] = static_cast<uint8_t>(off >> 12);
    DWORD was = 0;
    VirtualProtect(r, size, PAGE_READONLY, &was);  // one uniform region, as the game's item data
    const auto p = reinterpret_cast<uintptr_t>(r);
    const KilnOwner o = kiln::reg::owner_create("mod:large");
    turn();
    uint64_t v = 0;
    auto per_read = [&](uintptr_t at) {
        double best = 1e18;
        for (int batch = 0; batch < 5; ++batch) {
            LARGE_INTEGER fq, a, b;
            QueryPerformanceFrequency(&fq);
            QueryPerformanceCounter(&a);
            for (int i = 0; i < 200; ++i) H->read_owned(o, at + (i % 16) * 8, &v, 8);
            QueryPerformanceCounter(&b);
            best = std::min(best, 1e9 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(fq.QuadPart) / 200);
        }
        return best;
    };
    const uintptr_t start = p + 64, middle = p + size / 2 + 64, end = p + size - 4096 + 64;
    bool ok = H->read_owned(o, start, &v, 8) == KILN_OK && H->read_owned(o, middle, &v, 8) == KILN_OK && H->read_owned(o, end, &v, 8) == KILN_OK;
    const double s = per_read(start), m = per_read(middle), e = per_read(end);
    char line[300];
    std::snprintf(line, sizeof line, "%s: %.0f ns at the start of a 344 MB read-only region, %.0f ns in the middle, %.0f ns at the end",
                  wine ? "Wine" : "Windows", s, m, e);
    const double budget = wine ? 100000 : 20000;
    check(ok && s < budget && m < budget && e < budget, "read_owned in a large uniform region stays within its budget", line);
    check(s < 2 * e + 2000 && m < 2 * e + 2000, "...and costs the same at its start as at its end", line);
    // The same thread also reads 24 other allocations in turn (a mod following pointers into the heap). What the thread
    // remembers about the region must stay while it keeps reading there: forgotten, its next read pays VirtualQuery's walk
    // again (a first-in-first-out list of 16 forgot it after any 16 other allocations: about 31 µs a read on average on
    // Windows). Budget: 10 µs a read of the region on Windows, 100 µs under Wine; best of five batches of 320 rounds.
    std::vector<uint8_t*> others;
    for (int i = 0; i < 24; ++i)
        if (auto* x = static_cast<uint8_t*>(VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) x[64] = 1, others.push_back(x);
    double mixed = 1e18;
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    for (int batch = 0; batch < 5 && others.size() == 24; ++batch) {
        LONGLONG ticks = 0;
        for (int i = 0; i < 320; ++i) {
            LARGE_INTEGER a, b;
            QueryPerformanceCounter(&a);
            H->read_owned(o, start + (i % 16) * 8, &v, 8);
            QueryPerformanceCounter(&b);
            ticks += b.QuadPart - a.QuadPart;
            H->read_owned(o, reinterpret_cast<uintptr_t>(others[i % others.size()]) + 64, &v, 8);
        }
        mixed = std::min(mixed, 1e9 * static_cast<double>(ticks) / static_cast<double>(fq.QuadPart) / 320);
    }
    std::snprintf(line, sizeof line, "%s: %.0f ns a read at the start of the 344 MB region, between reads of 24 other allocations",
                  wine ? "Wine" : "Windows", mixed);
    check(others.size() == 24 && mixed < (wine ? 100000 : 10000),
          "...and stays within its budget while the thread reads 24 other allocations in turn", line);
    for (uint8_t* x : others) VirtualFree(x, 0, MEM_RELEASE);
    VirtualFree(r, 0, MEM_RELEASE);
}

// ---- module-unload (0.2.0-dev.32.2): Kiln's module table forgets a DLL that unloads ----------------------------------------
// this thread's access and guard-page faults (the guarded copy still handles them): a read that touches nothing has none
std::atomic<DWORD> g_fault_thread{0};
std::atomic<int> g_faults{0};
LONG CALLBACK count_faults(EXCEPTION_POINTERS* e) {
    const DWORD c = e->ExceptionRecord->ExceptionCode;
    if (GetCurrentThreadId() == g_fault_thread.load() && (c == EXCEPTION_ACCESS_VIOLATION || c == STATUS_GUARD_PAGE_VIOLATION)) ++g_faults;
    return EXCEPTION_CONTINUE_SEARCH;
}
// The loader tells the unload before it unmaps the image (DllMain's detach, the notification, the unmap): another
// notification callback, registered after Kiln's, runs in that window and classifies the image and calls KilnApi.world from
// its code (each would add the module to the table again before 0.2.0-dev.32.2's tombstone). review-mu: the image is
// tombstoned then, so only the queried readable run of it may answer: a guard or no-access page in it is never touched
struct UnloadWindow {
    uintptr_t base = 0, code = 0;
    bool told = false, mapped = false;
    uint32_t cls = 0;
    KilnOwner owner = 0;
    bool guard_refused = false, crossing_refused = false, noaccess_refused = false;
};
UnloadWindow g_window;
void CALLBACK on_test_unload(ULONG reason, const void* data, void*) {
    struct Notice {  // LDR_DLL_UNLOADED_NOTIFICATION_DATA
        ULONG flags;
        const void* full_name;
        const void* base_name;
        void* base;
        ULONG size;
    };
    const auto* d = static_cast<const Notice*>(data);
    if (reason != 2 || !d || reinterpret_cast<uintptr_t>(d->base) != g_window.base) return;
    MEMORY_BASIC_INFORMATION m{};
    g_window.told = true;
    g_window.mapped = VirtualQuery(d->base, &m, sizeof m) && m.State == MEM_COMMIT && m.Type == MEM_IMAGE;
    g_window.cls = kiln::hooks::raw_classify(g_window.code, 8);
    kiln::hooks::native_world(reinterpret_cast<const void*>(g_window.code), KILN_WORLD_SERVER);
    // The tombstoned image is still mapped. Only its current readable run may answer, not SizeOfImage: a guard or
    // no-access page in it must not be touched, including when a read starts on the readable page just before it.
    const uintptr_t page = g_window.code & ~uintptr_t{4095};
    DWORD was = 0, ignored = 0;
    constexpr uint64_t kAsWas = 0xeeeeeeeeeeeeeeeeull;
    auto refused = [&](uintptr_t a) {
        uint64_t v = kAsWas;
        const int faults = g_faults.load();
        const uint32_t cls = kiln::hooks::raw_classify(a, 8);
        const KilnResult rc = H->read_owned(g_window.owner, a, &v, 8);
        return cls == KILN_GATE_RAW_UNMAPPED && rc == KILN_ERR_NOT_FOUND && v == kAsWas && g_faults == faults;
    };
    if (VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_EXECUTE_READ | PAGE_GUARD, &was)) {
        const bool no_touch = refused(g_window.code);
        VirtualQuery(reinterpret_cast<void*>(page), &m, sizeof m);
        g_window.guard_refused = no_touch && (m.Protect & PAGE_GUARD);
        VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_EXECUTE_READ | PAGE_GUARD, &ignored);
        const bool no_crossing = page > g_window.base && refused(page - 4);
        VirtualQuery(reinterpret_cast<void*>(page), &m, sizeof m);
        g_window.crossing_refused = no_crossing && (m.Protect & PAGE_GUARD);
        VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_NOACCESS, &ignored);
        g_window.noaccess_refused = refused(g_window.code);
        VirtualProtect(reinterpret_cast<void*>(page), 4096, was, &ignored);
    }
}

// gate-unload-mod.dll loaded, read (its image in the module table, and module_caller's memory), freed: between the
// notification and the unmap a guard or no-access page of its image is refused untouched, also by a read that starts on
// the readable page before it (review-mu); its old range is asked of the system after FreeLibrary (unmapped: refused
// without a fault; guard pages there: refused, PAGE_GUARD kept; private memory there: game data, read), and KilnApi.world
// from code there now is not the gone module's
void test_module_unload() {
    const Mod dll = load_mod(L"gate-unload-mod.dll");
    if (!dll.h || !dll.code) return check(false, "gate-unload-mod.dll loads");
    const auto base = reinterpret_cast<uintptr_t>(dll.h);
    const auto code = reinterpret_cast<uintptr_t>(dll.code());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const size_t size = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage;
    const KilnOwner o = kiln::reg::owner_create("mod:unload-reader");
    constexpr uint64_t kAsWas = 0xeeeeeeeeeeeeeeeeull;
    uint64_t v = 0;
    check(kiln::hooks::raw_classify(code, 8) == KILN_GATE_RAW_OTHER_IMAGE && H->read_owned(o, code, &v, 8) == KILN_OK,
          "a DLL's code: another module's image, read (kept in the module table)");
    uint32_t r = 0;
    dll.read(H, reinterpret_cast<uintptr_t>(&g_data_var), &r, 4);
    kiln::hooks::native_world(reinterpret_cast<const void*>(code), KILN_WORLD_SERVER);  // this thread remembers the DLL
    using Callback = void(CALLBACK*)(ULONG, const void*, void*);
    using Register = LONG(NTAPI*)(ULONG, Callback, void*, void**);
    using Unregister = LONG(NTAPI*)(void*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto reg = reinterpret_cast<Register>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    const auto unreg = reinterpret_cast<Unregister>(GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    void* cookie = nullptr;
    g_window = UnloadWindow{base, code};
    g_window.owner = o;
    void* veh = AddVectoredExceptionHandler(1, &count_faults);
    g_fault_thread = GetCurrentThreadId();
    g_faults = 0;
    const bool watching = reg && unreg && reg(0, &on_test_unload, nullptr, &cookie) >= 0;
    FreeLibrary(dll.h);
    if (watching) unreg(cookie);
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(base), &mbi, sizeof mbi) || mbi.State != MEM_FREE) {
        RemoveVectoredExceptionHandler(veh);
        return check(false, "FreeLibrary unmapped gate-unload-mod.dll");
    }
    char line[200];
    std::snprintf(line, sizeof line, "told %d, still mapped %d, class %u", g_window.told, g_window.mapped, g_window.cls);
    check(watching && g_window.told && g_window.mapped && g_window.cls == KILN_GATE_RAW_OTHER_IMAGE,
          "the loader tells the unload while the image is still mapped; a classification then: another module's image", line);
    check(g_window.guard_refused, "in the unload window: an image guard page is refused without a fault, PAGE_GUARD kept");
    check(g_window.crossing_refused, "...a read crossing from a readable image page into the guard is refused without touching it");
    check(g_window.noaccess_refused, "...a no-access image page is refused without a fault");
    // its old range now: asked, never the table's
    g_faults = 0;
    auto read = [&] {
        v = kAsWas;
        return H->read_owned(o, code, &v, 8);
    };
    auto guarded = [](uintptr_t a) {
        MEMORY_BASIC_INFORMATION m{};
        return VirtualQuery(reinterpret_cast<const void*>(a), &m, sizeof m) && (m.Protect & PAGE_GUARD);
    };
    check(kiln::hooks::raw_classify(code, 8) == KILN_GATE_RAW_UNMAPPED, "after FreeLibrary its old range is unmapped (asked of the system)");
    check(read() == KILN_ERR_NOT_FOUND && v == kAsWas && g_faults == 0, "...a read there is refused without a fault");
    auto* at = reinterpret_cast<void*>(base);
    if (void* g = VirtualAlloc(at, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE | PAGE_GUARD); g == at) {
        check(read() == KILN_ERR_NOT_FOUND && v == kAsWas && guarded(code) && g_faults == 0,
              "...its addresses guard pages now: refused, PAGE_GUARD kept, never touched");
        VirtualFree(g, 0, MEM_RELEASE);
    } else {
        if (g) VirtualFree(g, 0, MEM_RELEASE);
        check(true, "...its addresses guard pages now: not checked (the address was taken meanwhile)");
    }
    if (auto* p = static_cast<uint8_t*>(VirtualAlloc(at, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); p == at) {
        std::memset(p, 0x5a, size);
        check(kiln::hooks::raw_classify(code, 8) == KILN_GATE_RAW_GAME_DATA && read() == KILN_OK && v == 0x5a5a5a5a5a5a5a5aull && g_faults == 0,
              "...private memory there now: game data, read");
        DWORD was = 0;
        VirtualProtect(p, size, PAGE_EXECUTE_READ, &was);  // JIT code there now
        for (int i = 0; i < 3; ++i) kiln::hooks::native_world(reinterpret_cast<const void*>(code), KILN_WORLD_SERVER);
        VirtualFree(p, 0, MEM_RELEASE);
        kiln::hooks::write_map("test");
        std::string last;
        {
            std::lock_guard lock(g_map_mutex);
            if (!g_map_writes.empty()) last = g_map_writes.back();
        }
        last.erase(std::remove_if(last.begin(), last.end(), [](char ch) { return ch == ' ' || ch == '\n' || ch == '\r'; }), last.end());
        const size_t at_row = last.find("\"who\":\"hooks:gate-unload-mod.dll\"");
        const std::string row = at_row == std::string::npos ? std::string() : last.substr(at_row, last.find('}', at_row) - at_row);
        check(has(row, "\"worlds\":2"), "...KilnApi.world from code there now is not counted as the gone DLL's (2: before, and in the window)", row);
    } else {
        if (p) VirtualFree(p, 0, MEM_RELEASE);
        check(true, "...private memory there now: not checked (the address was taken meanwhile)");
    }
    RemoveVectoredExceptionHandler(veh);
}

// review: an image mapped without the loader (no module load notification) where a private allocation this thread
// classified was. Its pages are shared, and a shared page of private memory answers game data only when it is in no image
// now (Windows' page combining shares private pages too): this one is asked of VirtualQuery, another module's image.
void test_image_over_private() {
    auto* r = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(r);
    r[8] = 1;
    check(kiln::hooks::raw_classify(p + 8, 8) == KILN_GATE_RAW_GAME_DATA, "a private allocation: game data");
    VirtualFree(r, 0, MEM_RELEASE);
    wchar_t path[MAX_PATH];
    const UINT n = GetSystemDirectoryW(path, MAX_PATH);
    wcscpy_s(path + n, MAX_PATH - n, L"\\msimg32.dll");
    HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    HANDLE s = f != INVALID_HANDLE_VALUE ? CreateFileMappingW(f, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr) : nullptr;
    void* v = s ? MapViewOfFileEx(s, FILE_MAP_READ, 0, 0, 0, r) : nullptr;
    if (v == r) {
        volatile uint8_t sink = r[8];  // in the working set: valid, shared (an image page)
        (void)sink;
        check(kiln::hooks::raw_classify(p + 8, 8) == KILN_GATE_RAW_OTHER_IMAGE,
              "...an image mapped there since, without the loader: another module's image");
    } else {
        check(true, "...an image mapped there since, without the loader: not checked (the address was taken meanwhile)");
    }
    if (v) UnmapViewOfFile(v);
    if (s) CloseHandle(s);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

// Codex R3-01: a readable source and a destination that cannot be written (a read-only page): the read's normal refusal,
// 31.33's KILN_ERR_NOT_FOUND through kiln.hooks read_owned and KILN_ERR_UNAVAILABLE through kiln.gate raw_read (whose table
// has no exception handler: the fault used to leave it), for a read through the stack's bounce buffer and the heap's
void test_read_destination() {
    auto* src = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    auto* dst = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto s = reinterpret_cast<uintptr_t>(src);
    std::memset(src, 0x5a, 8192);
    std::memset(dst, 0xee, 8192);
    DWORD was = 0;
    VirtualProtect(dst, 8192, PAGE_READONLY, &was);
    const KilnOwner o = kiln::reg::owner_create("mod:reader-ro");
    const KilnGateApi* g = kiln::gate::table();
    check(H->read_owned(o, s + 8, dst, 8) == KILN_ERR_NOT_FOUND, "read_owned into a read-only destination: KILN_ERR_NOT_FOUND");
    check(H->read_owned(o, s, dst + 4096, 4096) == KILN_ERR_NOT_FOUND, "...4 KiB (the heap's bounce buffer) too");
    check(g->raw_read(o, KilnStr{nullptr, 0}, s + 8, dst, 8) == KILN_ERR_UNAVAILABLE,
          "kiln.gate raw_read into it: KILN_ERR_UNAVAILABLE, no fault out of the table");
    check(g->raw_read(o, KilnStr{nullptr, 0}, s, dst + 4096, 4096) == KILN_ERR_UNAVAILABLE, "...4 KiB too");
    check(!log_has("read_owned failed"), "...none of them reached kiln.hooks' exception guard (KILN_ERR_INTERNAL)");
    VirtualProtect(dst, 8192, PAGE_READWRITE, &was);
    check(std::all_of(dst, dst + 8192, [](uint8_t x) { return x == 0xee; }), "the read-only destination holds what it held");
    uint64_t v = 0;
    check(H->read_owned(o, s + 8, &v, 8) == KILN_OK && v == 0x5a5a5a5a5a5a5a5aull, "the same read into a writable destination answers");
    VirtualFree(dst, 0, MEM_RELEASE);
    VirtualFree(src, 0, MEM_RELEASE);
}

void test_patches(const Mod& mod) {
    auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READ));
    const auto p = reinterpret_cast<uintptr_t>(code);
    const KilnOwner o = kiln::reg::owner_create("native:patcher");
    const uint8_t nop[2] = {0x90, 0x90};
    KilnHandle h1 = 0, h2 = 0;
    check(mod.patch(H, o, p, nop, 2, &h1) == KILN_OK && code[0] == 0x90 && h1, "the old patch lands now and gives its handle");
    mod.patch(H, o, p + 8, nop, 2, &h2);
    turn();
    check(has(report(), "{\"ref\":\"" + addr(p, 2) + "\",\"kind\":\"patch\",\"who\":\"patcher\""), "it is the owner's raw patch");
    check(H->unpatch(h1) == KILN_OK && code[0] == 0, "unpatch restores it as before");
    turn();
    check(has(report(), "\"outcome\":\"unpatched\""), "...and its raw entry closes, unpatched");
    check(H->revoke_owner(o) == KILN_OK && code[8] == 0, "revoke_owner restores the rest");
    turn();
    check(has(report(), "\"outcome\":\"restored\""), "...closed, restored");
    // a RAW_PATCH of game code through kiln.gate (a generation-1 owner): restored when its owner retires
    const KilnOwner g = kiln::reg::owner_create("mod:new");
    const auto target = reinterpret_cast<uintptr_t>(&game_code);
    const uint8_t was = *reinterpret_cast<const uint8_t*>(target);
    const std::string ref = addr(target, 1);
    KilnGateWrite gw{};
    gw.size = sizeof gw;
    gw.kind = KILN_GATE_RAW_PATCH;
    gw.ref = KilnStr{ref.data(), ref.size()};
    gw.value.type = KILN_CV_INT;
    gw.value.i = 0xc3;
    uint64_t t = 0;
    kiln::gate::table()->write(g, &gw, &t);
    KilnGateResult r{};
    r.size = sizeof r;
    kiln::gate::table()->result(t, &r);
    check(r.outcome == KILN_GATE_APPLIED && *reinterpret_cast<const uint8_t*>(target) == 0xc3,
          "kiln.gate RAW_PATCH of game code: applied at once by the back-end", r.reason);
    kiln::reg::owner_revoke(g);
    check(*reinterpret_cast<const uint8_t*>(target) == was, "its owner retired: the back-end restores the patch");
    turn();
    check(has(report(), "\"kind\":\"patch\",\"who\":\"new\",\"generation\":1,\"class\":\"code\",\"outcome\":\"restored\""),
          "...reported restored");
    VirtualFree(code, 0, MEM_RELEASE);
}

void test_views_report(const Mod& mod) {
    uintptr_t a = 0;
    check(kiln::hooks::native_symbol(mod.code(), "test/counter", &a) == KILN_OK && a == g_counter, "symbol: the same answer");
    int64_t c = 0;
    check(kiln::hooks::native_constant(mod.code(), "test/size", &c) == KILN_OK && c == 42, "constant: the same answer");
    check(kiln::hooks::native_singleton(mod.code(), 0x1000, "ServerPlayers") == 0x2000 && kiln::hooks::native_server_world(mod.code()) == 0x1000,
          "singleton and server_world: the same answers");
    check(kiln::hooks::native_world(mod.code(), KILN_WORLD_SERVER) == 0x1000 && kiln::hooks::native_world(mod.code(), KILN_WORLD_CLIENT) == 0,
          "world(kind) and kiln.client's client_world: the same answers");
    kiln::hooks::write_map("test");
    std::string last;
    {
        std::lock_guard lock(g_map_mutex);
        if (!g_map_writes.empty()) last = g_map_writes.back();
    }
    last.erase(std::remove_if(last.begin(), last.end(), [](char ch) { return ch == ' ' || ch == '\n' || ch == '\r'; }), last.end());
    check(has(last, "\"nativeTier\"") && has(last, "\"who\":\"hooks:gate-native-mod.dll\"") && has(last, "\"symbols\":2") &&
              has(last, "\"singletons\":1") && has(last, "\"worlds\":3"),
          "hooks.json nativeTier: the module, its reads, writes, symbol, singleton and world lookups", last.substr(0, 800));
    check(!has(last, "kiln-gate-own.dll"), "...never Kiln's own modules");
}

// ---- G14 (D13): a module outside Kiln that hooks over one of Kiln's detours is named in kiln.gate's report (loaders[]) as
// an outside loader, best effort, by the hook check at boot end ----
__declspec(noinline) int outside_target(int x) {
    volatile int y = x;
    for (int i = 0; i < 3; ++i) y = y * 3 + i;
    return y;
}
int (*g_outside_orig)(int) = nullptr;
int outside_detour(int x) { return g_outside_orig(x); }
uint8_t* near_alloc(const void* where, size_t n) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(where) & ~uintptr_t{0xFFFF};
    for (uintptr_t d = 0x10000; d < 0x70000000; d += 0x10000)
        for (int dir = 0; dir < 2; ++dir) {
            void* p = VirtualAlloc(reinterpret_cast<void*>(dir ? base + d : base - d), n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p) return static_cast<uint8_t*>(p);
        }
    return nullptr;
}
// before boot end: Kiln's detour on outside_target, then another module's jump over it (E9 to a relay, the relay to
// gate-native-mod.dll's code: the module the hook check names)
void hook_over_kiln(const Mod& mod) {
    const KilnOwner o = kiln::reg::owner_create("mod:outside-test");
    KilnHookOrder order{};
    order.size = sizeof order;
    order.label = KilnStr{"t/outside", 9};
    auto* f = reinterpret_cast<uint8_t*>(&outside_target);
    check(H->raw_detour(o, reinterpret_cast<uintptr_t>(f), &order, reinterpret_cast<void*>(&outside_detour), reinterpret_cast<void**>(&g_outside_orig),
                        nullptr) == KILN_OK,
          "outside hookers: Kiln's detour on a function");
    uint8_t* relay = near_alloc(f, 0x1000);
    if (!relay) return check(false, "outside hookers: a relay page near the function");
    relay[0] = 0xFF, relay[1] = 0x25;  // jmp [rip+0] -> gate-native-mod.dll
    std::memset(relay + 2, 0, 4);
    const uint64_t to = reinterpret_cast<uint64_t>(mod.code());
    std::memcpy(relay + 6, &to, 8);
    DWORD old = 0;
    VirtualProtect(f, 16, PAGE_EXECUTE_READWRITE, &old);
    f[0] = 0xE9;
    const int32_t rel = static_cast<int32_t>(relay - (f + 5));
    std::memcpy(f + 1, &rel, 4);
    FlushInstructionCache(GetCurrentProcess(), f, 16);
}
void test_outside_hookers() {
    const std::string rep = report();
    check(has(rep, R"("loader":"gate-native-mod.dll","how":"outside","bestEffort":true)") && has(rep, "hooks over Kiln's detour"),
          "outside hookers: the module hooking over Kiln's detour is an outside, best-effort loader in kiln.gate's report", rep.substr(std::min(rep.find("\"loaders\""), rep.size())));
}

// the Native tier's cost (printed, loosely bounded: Wine on a loaded build machine): an old read and write through the
// tier against the plain bodies, read_owned, and a Gate turn recording 1,000 noted writes
// The Native tier's cost, run twice: before any module unloaded, and after test_module_unload left a tombstone live
// (review-mu: a lookup that finds a module in the table, a "table hit", must not pay for live tombstones). Table hits:
// raw_classify and read_owned in a DLL's image, KilnApi.world from two modules in turn (each call misses the thread's
// memory of its last module and asks the table).
struct Cost {
    double image_classify = 0, image_read = 0, world_two = 0;
};
Cost g_cost_before;
void test_cost(const Mod& mod, const Mod& own, const Mod& plug, bool after_unload) {
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096 * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const auto p = reinterpret_cast<uintptr_t>(page);
    static const KilnOwner o = kiln::reg::owner_create("mod:old");
    auto ns = [](auto&& f, int n) {
        LARGE_INTEGER fq, a, b;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&a);
        for (int i = 0; i < n; ++i) f(i);
        QueryPerformanceCounter(&b);
        return 1e9 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(fq.QuadPart) / n;
    };
    uint32_t v = 0;
    const double plain_read = ns([&](int i) { own.read(H, p + (i % 1000) * 4, &v, 4); }, 20000);
    const double tier_read = ns([&](int i) { mod.read(H, p + (i % 1000) * 4, &v, 4); }, 20000);
    const double owned_read = ns([&](int i) { H->read_owned(o, p + (i % 1000) * 4, &v, 4); }, 20000);
    turn();  // a new step: the frame budget counts per step
    const double plain_write = ns([&](int i) { const uint32_t x = i; own.write(H, p + (i % 1000) * 4, &x, 4); }, 1000);
    const double tier_write = ns([&](int i) { const uint32_t x = i; mod.write(H, p + 4096 + (i % 1000) * 4, &x, 4); }, 1000);
    LARGE_INTEGER fq, a, b;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&a);
    turn();  // records the 1,000 noted writes
    QueryPerformanceCounter(&b);
    const double turn_us = 1e6 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(fq.QuadPart);
    // fix-read-perf: KilnApi.world from code outside any module (a managed mod's JIT code) and the same through a module
    auto* jit = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READ));
    const double world_jit = ns([&](int) { kiln::hooks::native_world(jit + 16, KILN_WORLD_SERVER); }, 20000);
    const double world_mod = ns([&](int) { kiln::hooks::native_world(mod.code(), KILN_WORLD_SERVER); }, 20000);
    VirtualFree(jit, 0, MEM_RELEASE);
    // table hits
    const auto code = reinterpret_cast<uintptr_t>(mod.code());
    uint64_t w = 0;
    Cost c;
    c.image_classify = ns([&](int i) { kiln::hooks::raw_classify(code + (i % 32) * 8, 8); }, 20000);
    c.image_read = ns([&](int i) { H->read_owned(o, code + (i % 32) * 8, &w, 8); }, 20000);
    c.world_two = ns([&](int i) { kiln::hooks::native_world(i % 2 ? plug.code() : mod.code(), KILN_WORLD_SERVER); }, 20000);
    char line[700];
    std::snprintf(line, sizeof line,
                  "old read: %.0f ns plain, %.0f ns through the tier; read_owned %.0f ns; old write: %.0f ns plain, %.0f ns "
                  "through the tier; the turn recording 1,000 noted writes: %.0f us; KilnApi.world %.0f ns from JIT code, %.0f ns "
                  "from a module; table hits (%zu tombstones live): raw_classify in a DLL's image %.0f ns, read_owned there %.0f ns, "
                  "KilnApi.world from two modules in turn %.0f ns",
                  plain_read, tier_read, owned_read, plain_write, tier_write, turn_us, world_jit, world_mod,
                  kiln::hooks::module_tombstones(), c.image_classify, c.image_read, c.world_two);
    if (!after_unload) {
        g_cost_before = c;
        check(tier_read < 200000 && tier_write < 200000 && kiln::hooks::module_tombstones() == 0, "the Native tier's cost", line);
    } else {
        const Cost& b0 = g_cost_before;
        check(tier_read < 200000 && tier_write < 200000 && kiln::hooks::module_tombstones() > 0 &&
                  c.image_classify < 2 * b0.image_classify + 50 && c.image_read < 2 * b0.image_read + 50 &&
                  c.world_two < 2 * b0.world_two + 50,
              "...after an unload (a tombstone live): table hits cost what they did", line);
    }
    VirtualFree(page, 0, MEM_RELEASE);
}

}  // namespace

int main() {
    g_world_thread = GetCurrentThreadId();
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    g_state_dir = std::filesystem::path(tmp) / L"kiln-hooks-gate-test";
    setup_image();
    g_counter = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    const Mod mod = load_mod(L"gate-native-mod.dll"), own = load_mod(L"kiln-gate-own.dll"), plug = load_mod(L"kiln-gate-plugin.dll");
    check(mod.h && own.h && plug.h && mod.write && own.write && plug.write, "the test DLLs load");
    if (!mod.h || !own.h || !plug.h) return 1;
    kiln::hooks::native_own_module(reinterpret_cast<uintptr_t>(own.h));  // as api.cpp's load_one for a kiln/services DLL
    auto* hooks = service("kiln.hooks");
    auto* gate = service("kiln.gate");
    check(hooks && gate, "kiln.hooks and kiln.gate are registered services");
    H = static_cast<const KilnHooksApi*>(hooks->table);
    check(H->header.size == sizeof(KilnHooksApi) && offsetof(KilnHooksApi, write_owned) == 328 &&
              offsetof(KilnHooksApi, read_owned) == 336 && offsetof(KilnHooksApi, note_owned) == 344 && sizeof(KilnHooksApi) == 352,
          "kiln.hooks gains write_owned (328), read_owned (336) and note_owned (344): 352 bytes");
    check(hooks->init(), "kiln.hooks starts before kiln.gate");
    test_without_gate(mod);
    check(gate->init(), "kiln.gate starts");
    hook_over_kiln(mod);
    kiln::hooks::boot_complete();  // boot end: kiln.gate runs, the Native tier registers its back-end
    check(log_has("the Native tier answers through kiln.gate's raw tier"), "at boot end the back-end is registered with kiln.gate");
    const std::string order = R"([{"mod":"old","gate":0},{"mod":"new","gate":1}])";
    check(kiln::gate::table_internal()->set_mod_order(KilnStr{order.data(), order.size()}) == KILN_OK, "the load order: old (0), new (1)");
    kiln::gate::world_started(KILN_WORLD_SERVER, 1);
    test_classification(mod, own);
    test_old_members(mod, own, plug);
    test_owned(mod);
    test_read_changes();
    test_read_regions();
    test_read_cost_large();
    test_read_destination();
    test_noted();
    test_patches(mod);
    test_views_report(mod);
    test_outside_hookers();
    test_cost(mod, own, plug, false);
    test_module_unload();
    test_cost(mod, own, plug, true);  // a tombstone live now (review-mu)
    test_image_over_private();  // last: module_at keeps the unmapped image in its table (no loader notification tells)
    std::printf("hooks_gate_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
