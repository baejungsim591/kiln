// SPDX-License-Identifier: MIT
// Greeneye mods' hooks in kiln.hooks' chain: hot.cpp (the production hook owner) against the real registry engine
// (core/src/services/hooks_chain*.cpp), stand-in game functions with unwind data, under Wine, no game.
//
//   native/plugins/greeneye/tests/chain.sh        builds greeneye-chain-test and runs it
//
// What it pins (docs/kiln/engines/greeneye.md "Kiln's hook chain"): a Greeneye hook at a function's start is a raw link of
// the mod's own owner, priority 1, newest first, so a Kiln link on the same function reads the game's call from caller();
// the order against Kiln's links and other mods; hot reloads and declined starts; every case that keeps Greeneye's own
// jump; redirectCall (the case it does not fix); threads calling the function while the hook is written and swapped.
// The assertions do not depend on the chain existing: without KILN_GREENEYE_HAS_CHAIN (greeneye_internal.h) the same
// scenarios run Greeneye's own jump, and the ones that pin the chain fail ("red").
#include "../src/hot.cpp"

#include <atomic>
#include <thread>

#include "chain_host.h"
#include "kiln_hook.hpp"
#include "services/hooks_chain.h"

namespace chain = kiln::hooks::chain;

// ---------------------------------------------------------------------------------------------------------------------
// What the registry engine takes from kiln-core
namespace {
std::mutex g_log_mutex;
std::vector<std::string> g_log;
}  // namespace
namespace kiln::log {
void writef(int level, const char*, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_log_mutex);
    g_log.push_back(std::string(level == KILN_LOG_ERROR ? "E " : level == KILN_LOG_WARN ? "W " : "I ") + buf);
}
}  // namespace kiln::log
namespace kiln {
std::string to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    std::string s(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                                          nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), static_cast<int>(s.size()), nullptr,
                        nullptr);
    return s;
}
std::string utc_now() { return "2026-01-01T00:00:00Z"; }
}  // namespace kiln

// ---------------------------------------------------------------------------------------------------------------------
// The game: functions with unwind data (the real game's have it, and a Greeneye hook is chained only at one that does),
// each with a call site that calls it directly (E8 rel32).
namespace {
std::atomic<int> g_real[24];  // how often game function K really ran
}
extern "C" {
__declspec(noinline) uint64_t touch(uint64_t v) { return v ^ 0x5A5Aull; }
#define GAME(K)                                                                                                       \
    __declspec(noinline) uint64_t game##K(uint64_t a, uint64_t b) { ++g_real[K]; return touch(a * 7 + b + K) + K; }  \
    __declspec(noinline) uint64_t site##K(uint64_t a, uint64_t b) { return game##K(a, b) + 1; }
GAME(1) GAME(2) GAME(3) GAME(4) GAME(5) GAME(6) GAME(7) GAME(8) GAME(9) GAME(10) GAME(11) GAME(12) GAME(13) GAME(14)
GAME(15) GAME(16) GAME(17) GAME(18) GAME(19) GAME(20)
}
// A function Greeneye's loader finds by the pattern of the game's UiCommandLoop (hot::InstallSafePoint), and one with a long
// body of nops that is never run (a place inside a function to hook).
asm(R"(
    .intel_syntax noprefix
    .text
    .globl game_ui_loop
    .def game_ui_loop
    .scl 2
    .type 32
    .endef
    .p2align 4
game_ui_loop:
    .seh_proc game_ui_loop
    .byte 0x40
    push rbx
    .seh_pushreg rbx
    push rbp
    .seh_pushreg rbp
    push rsi
    .seh_pushreg rsi
    push rdi
    .seh_pushreg rdi
    push r12
    .seh_pushreg r12
    push r13
    .seh_pushreg r13
    push r14
    .seh_pushreg r14
    push r15
    .seh_pushreg r15
    sub rsp, 0x98
    .seh_stackalloc 0x98
    .seh_endprologue
    lea rax, [rcx + 0x34F10]
    mov rcx, 1
    call touch
    add rsp, 0x98
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    ret
    .seh_endproc
    .p2align 4
    .globl game_never
    .def game_never
    .scl 2
    .type 32
    .endef
game_never:
    .seh_proc game_never
    sub rsp, 40
    .seh_stackalloc 40
    .seh_endprologue
    .rept 48
    nop
    .endr
    add rsp, 40
    ret
    .seh_endproc
    .att_syntax
)");
extern "C" {
void game_ui_loop(void* app);
void game_never();
}

namespace {
using Fn = uint64_t (*)(uint64_t, uint64_t);
uint8_t* const g_game[] = {nullptr, (uint8_t*)&game1, (uint8_t*)&game2, (uint8_t*)&game3, (uint8_t*)&game4, (uint8_t*)&game5,
                           (uint8_t*)&game6, (uint8_t*)&game7, (uint8_t*)&game8, (uint8_t*)&game9, (uint8_t*)&game10,
                           (uint8_t*)&game11, (uint8_t*)&game12, (uint8_t*)&game13, (uint8_t*)&game14, (uint8_t*)&game15,
                           (uint8_t*)&game16, (uint8_t*)&game17, (uint8_t*)&game18, (uint8_t*)&game19, (uint8_t*)&game20};
const Fn g_site[] = {nullptr, &site1, &site2, &site3, &site4, &site5, &site6, &site7, &site8, &site9, &site10, &site11, &site12,
                     &site13, &site14, &site15, &site16, &site17, &site18, &site19, &site20};
uintptr_t at(int k) { return reinterpret_cast<uintptr_t>(g_game[k]); }
// What game function K gives for (a, b), and what its call site gives.
uint64_t want(int k, uint64_t a, uint64_t b) { return ((a * 7 + b + k) ^ 0x5A5Aull) + k; }

// The return address of site K's call of game K (the address after its E8): what caller() must report.
uintptr_t site_ret(int k) {
    const auto* p = reinterpret_cast<const uint8_t*>(g_site[k]);
    for (size_t i = 0; i + 5 < 64; ++i) {
        int32_t rel;
        std::memcpy(&rel, p + i + 1, 4);
        if (p[i] == 0xE8 && reinterpret_cast<uintptr_t>(p + i + 5) + static_cast<intptr_t>(rel) == at(k))
            return reinterpret_cast<uintptr_t>(p + i + 5);
    }
    return 0;
}
uint8_t* site_call(int k) { return reinterpret_cast<uint8_t*>(site_ret(k) - 5); }

int g_fail = 0, g_pass = 0;
void check(bool ok, const char* what, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    std::fflush(stdout);
    ok ? ++g_pass : ++g_fail;
}

// ---------------------------------------------------------------------------------------------------------------------
// A Greeneye mod's detour, as the mods write them: a lease, then the original (adds `add` to the result).
std::mutex g_trace_mutex;
std::string g_trace;  // the tags of the detours that ran, in order
template <int K>
struct D {
    static inline void* token = nullptr;
    static inline Fn orig = nullptr;
    static inline std::atomic<int> calls{0};
    static inline char tag = '?';
    static uint64_t fn(uint64_t a, uint64_t b) {
        const bool active = hot::Enter(token);
        struct Leave { ~Leave() { hot::Leave(); } } leave;
        if (!active) return orig(a, b);
        ++calls;
        {
            std::lock_guard lock(g_trace_mutex);
            g_trace += tag;
        }
        return orig(a, b) + 1000;
    }
    // GreeneyeModStart's hook() of game function `g`; the original it gets is what the detour calls on.
    static bool hook(const GreeneyeHost* host, uint8_t* target, const uint8_t* prologue = nullptr, size_t prologue_len = 0) {
        token = host->token;
        orig = reinterpret_cast<Fn>(host->hook(target, reinterpret_cast<void*>(&fn), 12, prologue, prologue_len));
        return orig != nullptr;
    }
};

// A Kiln link on game function K at priority `priority`: reads caller() and passes on.
template <int K>
struct P {
    static inline Fn orig = nullptr;
    static inline KilnHandle handle = 0;
    static inline std::atomic<uintptr_t> caller{0};
    static inline std::atomic<int> calls{0};
    static uint64_t fn(uint64_t a, uint64_t b) {
        caller = chain::caller_of(handle);
        ++calls;
        return orig(a, b);
    }
    static bool install(uintptr_t target, int32_t priority = 0) {
        KilnHookOrder o{};
        o.size = sizeof o;
        o.priority = priority;
        o.label = KilnStr{"kiln/probe", 10};
        return gh::g_hooks->raw_detour(1, target, &o, reinterpret_cast<void*>(&fn), reinterpret_cast<void**>(&orig), &handle) ==
               KILN_OK;
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// The registry's own table for Greeneye (the three entries PlaceLink uses, and revoke)
uintptr_t g_image_lo = 0, g_image_hi = 0;
std::vector<uint8_t> g_text_file;  // .text as the exe file has it: the live bytes before any hook, for read_original
uint8_t* g_text = nullptr;
std::atomic<uint32_t> g_pad_targets{0};  // registry targets other users hold (the full and reserve cases)
chain::Order order_of(const KilnHookOrder* o) {
    chain::Order r;
    if (o && o->size >= sizeof(KilnHookOrder)) {
        r.priority = o->priority;
        r.label = std::string(o->label.ptr ? o->label.ptr : "", o->label.ptr ? o->label.len : 0);
        r.newest_first = o->size >= offsetof(KilnHookOrder, flags) + sizeof(o->flags) && (o->flags & KILN_HOOK_NEWEST_FIRST);
    }
    return r;
}
KilnResult KILN_CALL t_raw_detour(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, void* fn, void** original,
                                  KilnHandle* out) {
    if (!fn || target < g_image_lo || target >= g_image_hi) return KILN_ERR_INVALID_ARGUMENT;
    return chain::install_raw(owner, target, order_of(order), fn, original, out);
}
KilnResult KILN_CALL t_revoke(KilnHandle h) { return chain::revoke(h); }
KilnResult KILN_CALL t_stats(KilnHooksStats* out) {
    if (!out || out->size < offsetof(KilnHooksStats, targets_cap) + sizeof(out->targets_cap)) return KILN_ERR_INVALID_ARGUMENT;
    const chain::Stats s = chain::stats();
    out->targets = s.targets + g_pad_targets.load();
    out->targets_cap = s.targets_cap;
    return KILN_OK;
}
KilnResult KILN_CALL t_code_state(uintptr_t address, size_t, uint32_t* state, uint64_t* generation) {
    *state = chain::chain_of(address).empty() ? KILN_CODE_ORIGINAL : KILN_CODE_MANAGED;  // a Kiln detour is on a hooked target
    *generation = 0;
    return KILN_OK;
}
KilnHooksApi make_hooks() {
    KilnHooksApi t{};
    t.header = {sizeof(KilnHooksApi), KILN_HOOKS_VERSION};
    t.raw_detour = &t_raw_detour;
    t.revoke = &t_revoke;
    t.stats = &t_stats;
    t.code_state = &t_code_state;
    return t;
}
const KilnHooksApi g_hooks_table = make_hooks();

constexpr KilnOwner kDeadOwner = 77;
std::string owner_name(KilnOwner o) {
    for (const auto& [id, owner] : gh::g_owners)
        if (owner == o) return "greeneye:" + id;
    return o == 1 ? "kiln-test" : o == 3 ? "greeneye:?" : "owner " + std::to_string(o);
}
bool owner_alive(KilnOwner o) { return o != kDeadOwner; }
bool file_bytes(uintptr_t a, uint8_t* out, size_t n) {  // the registry's and Greeneye's view of the exe file's code
    const auto lo = reinterpret_cast<uintptr_t>(g_text);
    if (a < lo || a + n > lo + g_text_file.size()) return false;
    std::memcpy(out, g_text_file.data() + (a - lo), n);
    return true;
}
bool code_reader(uintptr_t a, void* out, size_t n) { return file_bytes(a, static_cast<uint8_t*>(out), n); }

// The chain on game function K, the labels in order ("greeneye:a,kiln/probe").
std::string order_labels(uintptr_t target) {
    std::string s;
    for (KilnHandle h : chain::chain_of(target)) {
        chain::LinkInfo li;
        if (chain::link_info(h, &li)) s += (s.empty() ? "" : ",") + li.label;
    }
    return s;
}
std::string order_labels(int k) { return order_labels(at(k)); }
chain::Stats stats_now() { return chain::stats(); }
bool bytes_are_jump(uintptr_t target) {  // Greeneye's own jump: mov rax, imm64; jmp rax
    const auto* p = reinterpret_cast<const uint8_t*>(target);
    return p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0;
}

// ---------------------------------------------------------------------------------------------------------------------
// 1. A Kiln link is on the function first, then the mod hooks it
void scenario_kiln_first() {
    std::puts("== 1 kiln-first");
    P<1>::install(at(1));
    gh::g_owners["a"] = 11;
    gh::Mod mod("a");
    D<1>::tag = 'a';
    check(mod.start([](const GreeneyeHost* h) { return D<1>::hook(h, g_game[1]); }), "the mod starts");
    const int real = g_real[1];
    check(site1(2, 3) == want(1, 2, 3) + 1000 + 1, "the call gives the game's value plus the detour's");
    check(g_real[1] == real + 1 && D<1>::calls == 1, "the game ran once, the detour once");
    check(P<1>::caller == site_ret(1), "the Kiln link reads the game's call site from caller()",
          "caller " + std::to_string(P<1>::caller.load()) + ", the site " + std::to_string(site_ret(1)));
    check(order_labels(1) == "greeneye:a,kiln/probe", "chain on the function: the mod's link, then Kiln's", order_labels(1));
    chain::check_foreign();
    check(stats_now().foreign_over == 0, "nobody hooked over Kiln's detour", std::to_string(stats_now().foreign_over));
    check(kgreeneye::logged("a: 1 hook(s) in Kiln's hook chain"), "the start says how many hooks are in the chain");
#ifdef KILN_GREENEYE_HAS_CHAIN
    size_t chained = 0;
    for (const auto& st : hot::Describe())
        if (st.id == "a") chained = st.chained;
    check(chained == 1, "the mod's status counts its chained hook", std::to_string(chained));
#endif
}

// 2. The mod hooks first, then a Kiln link joins
void scenario_greeneye_first() {
    std::puts("== 2 greeneye-first");
    gh::g_owners["b"] = 12;
    gh::Mod mod("b");
    D<2>::tag = 'b';
    check(mod.start([](const GreeneyeHost* h) { return D<2>::hook(h, g_game[2]); }), "the mod starts");
    const uint32_t before = stats_now().foreign_before;
    check(P<2>::install(at(2)), "a Kiln link joins the function afterwards");
    check(order_labels(2) == "greeneye:b,kiln/probe", "chain on the function: the mod's link, then Kiln's", order_labels(2));
    check(stats_now().foreign_before == before, "Kiln found no other module's hook on the function",
          std::to_string(stats_now().foreign_before - before));
    site2(2, 3);
    check(P<2>::caller == site_ret(2), "the Kiln link reads the game's call site from caller()");
    check(D<2>::calls == 1 && g_real[2] == 1, "the detour ran once and the game once");
}

// 3. A hot reload binds the same place again: same link, new detour
void scenario_reload_same_place() {
    std::puts("== 3 reload of the same place");
    gh::g_owners["c"] = 13;
    gh::Mod mod("c");
    D<3>::tag = '1';
    D<4>::tag = '2';
    check(mod.start([](const GreeneyeHost* h) { return D<3>::hook(h, g_game[3]); }), "generation 1 starts");
    const auto links = chain::chain_of(at(3));
    check(links.size() == 1 && order_labels(3) == "greeneye:c", "its hook is one link in the chain", order_labels(3));
    site3(1, 1);
    check(D<3>::calls == 1, "generation 1's detour runs");
    check(mod.reload([](const GreeneyeHost* h) { return D<4>::hook(h, g_game[3]); }), "generation 2 takes over");
    check(chain::chain_of(at(3)) == links, "the same link handle, in the same place");
    site3(1, 1);
    check(D<4>::calls == 1 && D<3>::calls == 1, "generation 2's detour runs, generation 1's does not any more");
    check(site3(2, 3) == want(3, 2, 3) + 1000 + 1 && g_real[3] == 3, "each call still runs the game once");
}

// 4. A reload hooks a place no generation hooked: a pass-through until the swap
void scenario_reload_new_place() {
    std::puts("== 4 reload with a new place");
    gh::g_owners["d"] = 14;
    gh::Mod mod("d");
    static uint64_t through = 0, wanted = 0;
    static int real_before = 0;
    D<5>::tag = '1';
    D<6>::tag = '2';
    D<7>::tag = '3';
    check(mod.start([](const GreeneyeHost* h) { return D<5>::hook(h, g_game[4]); }), "generation 1 starts");
    check(mod.reload([](const GreeneyeHost* h) {
              const bool a = D<6>::hook(h, g_game[4]), b = D<7>::hook(h, g_game[5]);
              // the new place, while generation 2 is still starting: nothing of it runs yet
              real_before = g_real[5];
              through = site5(2, 3);
              wanted = want(5, 2, 3) + 1;
              return a && b;
          }),
          "generation 2 takes over");
    check(through == wanted && g_real[5] == real_before + 1 && D<7>::calls == 0,
          "before the swap the new place passes straight through: the game once, the detour not", std::to_string(through));
    check(site5(2, 3) == wanted + 1000 && D<7>::calls == 1, "after the swap the detour runs");
    check(order_labels(5) == "greeneye:d", "the new place is a link of the mod", order_labels(5));
}

// 5. A start that does not finish revokes what it placed; an original a mod thread kept still works
void scenario_declined_start() {
    std::puts("== 5 declined start");
    gh::g_owners["e"] = 15;
    gh::Mod mod("e");
    static Fn kept = nullptr;
    D<8>::tag = 'x';
    check(!mod.start([](const GreeneyeHost* h) {
              D<8>::hook(h, g_game[6]);
              kept = D<8>::orig;
              return false;
          }),
          "the mod's start returns false: declined");
    check(order_labels(6).empty(), "the link it placed is revoked", order_labels(6));
    const int real = g_real[6];
    check(kept && kept(2, 3) == want(6, 2, 3) && g_real[6] == real + 1, "an original a thread kept still reaches the game, once");
    check(site6(2, 3) == want(6, 2, 3) + 1 && D<8>::calls == 0, "the function runs as the game made it, the detour never");
}

// 6. Order: newest first
void scenario_ordering() {
    std::puts("== 6 ordering");
    gh::g_owners["f1"] = 16;
    gh::g_owners["f2"] = 17;
    gh::g_owners[""] = 18;
    gh::Mod first("f1"), second("f2");
    D<9>::tag = 'A';
    D<10>::tag = 'B';
    D<11>::tag = '1';
    D<12>::tag = '2';
    check(first.start([](const GreeneyeHost* h) { return D<9>::hook(h, g_game[7]); }) &&
              second.start([](const GreeneyeHost* h) { return D<10>::hook(h, g_game[7]); }),
          "two mods hook one function");
    {
        std::lock_guard lock(g_trace_mutex);
        g_trace.clear();
    }
    site7(1, 1);
    check(g_trace == "BA", "the newer mod's detour runs first", g_trace);
    check(order_labels(7) == "greeneye:f2,greeneye:f1", "chain: newest first", order_labels(7));

    gh::g_owners["g"] = 19;
    gh::Mod twice("g");
    check(twice.start([](const GreeneyeHost* h) { return D<11>::hook(h, g_game[8]) && D<12>::hook(h, g_game[8]); }),
          "one mod hooks one function twice");
    {
        std::lock_guard lock(g_trace_mutex);
        g_trace.clear();
    }
    site8(1, 1);
    check(g_trace == "21", "the mod's second hook runs before its first", g_trace);

    // the loader's own safe point on the UI loop: after every mod started, and the newest, so it runs first
    gh::g_owners["h"] = 20;
    gh::Mod ui("h");
    D<13>::tag = 'u';
    D<13>::token = nullptr;
    check(ui.start([](const GreeneyeHost* h) {
              D<13>::token = h->token;
              D<13>::orig = reinterpret_cast<Fn>(h->hook(reinterpret_cast<uint8_t*>(&game_ui_loop),
                                                         reinterpret_cast<void*>(&D<13>::fn), 13, nullptr, 0));
              return D<13>::orig != nullptr;
          }),
          "a mod hooks the UI loop");
    hot::InstallSafePoint();
    check(order_labels(reinterpret_cast<uintptr_t>(&game_ui_loop)) == "greeneye:loader,greeneye:h",
          "the loader's safe point is the newest link: it runs first", order_labels(reinterpret_cast<uintptr_t>(&game_ui_loop)));
}

// 7. Where Greeneye's own jump stays
void scenario_fallbacks() {
    std::puts("== 7 fallbacks keep Greeneye's own jump");
    // an address inside a function
    gh::g_owners["i"] = 21;
    {
        gh::Mod mod("i");
        const auto inside = reinterpret_cast<uintptr_t>(&game_never) + 16;
        D<14>::tag = 'i';
        check(mod.start([](const GreeneyeHost* h) { return D<14>::hook(h, reinterpret_cast<uint8_t*>(&game_never) + 16); }),
              "a hook inside a function starts");
        check(bytes_are_jump(inside) && order_labels(inside).empty(), "it is Greeneye's own jump, no link");
    }
    // a prologue that is not the game's bytes
    gh::g_owners["j"] = 22;
    {
        P<9>::install(at(9));
        static uint8_t other[12];
        std::memcpy(other, g_game[9], 12);
        other[11] ^= 0x90;  // not the file's bytes: a rewrite of the prologue Kiln's trampoline would drop
        gh::Mod mod("j");
        D<15>::tag = 'j';
        const uint32_t over = stats_now().foreign_over;
        check(mod.start([](const GreeneyeHost* h) { return D<15>::hook(h, g_game[9], other, 12); }), "a hook with another prologue starts");
        chain::check_foreign();
        check(order_labels(9) == "kiln/probe" && stats_now().foreign_over == over + 1,
              "it keeps Greeneye's own jump over Kiln's detour (no link)", order_labels(9));
        check(site9(2, 3) != 0 && D<15>::calls == 1 && P<9>::calls == 1 && P<9>::caller != site_ret(9),
              "the detour runs once and Kiln's link runs behind it");
    }
    // the file's own bytes as the prologue chain like no prologue
    gh::g_owners["k"] = 23;
    {
        static uint8_t same[12];
        std::memcpy(same, g_text_file.data() + (at(10) - reinterpret_cast<uintptr_t>(g_text)), 12);
        gh::Mod mod("k");
        D<16>::tag = 'k';
        check(mod.start([](const GreeneyeHost* h) { return D<16>::hook(h, g_game[10], same, 12); }),
              "a hook with the game's own bytes as its prologue starts");
        check(order_labels(10) == "greeneye:k", "it is a link in the chain", order_labels(10));
    }
    // registry full, or only Kiln's reserve left: a new function keeps the own jump, one Kiln hooks already is chained
    gh::g_owners["l"] = 24;
    {
        P<11>::install(at(11));
        gh::Mod mod("l");
        D<17>::tag = 'l';
        g_pad_targets = 495;  // 512 - 17: within the 128 kept for Kiln
        check(mod.start([](const GreeneyeHost* h) { return D<17>::hook(h, g_game[11]) && D<17>::hook(h, g_game[12]); }),
              "a mod hooks one function Kiln hooks and one it does not, with the registry nearly full");
        g_pad_targets = 0;
        check(order_labels(11) == "greeneye:l,kiln/probe", "where Kiln has a detour already the hook is a link", order_labels(11));
        check(order_labels(12).empty() && bytes_are_jump(at(12)), "where it would take a new target slot: the own jump",
              order_labels(12));
        check(kgreeneye::logged("l: 1 hook(s) in Kiln's hook chain, 1 with Greeneye's own jump"),
              "the start says one hook is in the chain and one kept the own jump");
    }
    // the owner was revoked: the hook is refused and the start declined
    gh::g_owners["dead"] = kDeadOwner;
    {
        gh::Mod mod("dead");
        D<18>::tag = 'd';
        const uint8_t first = *g_game[13];
        check(!mod.start([](const GreeneyeHost* h) { return D<18>::hook(h, g_game[13]); }),
              "a hook whose owner was revoked refuses the start");
        check(*g_game[13] == first && order_labels(13).empty(), "nothing was written");
    }
}

// 8. redirectCall: the case the chain does not fix
void scenario_redirect_call() {
    std::puts("== 8 redirectCall (unchanged)");
    P<14>::install(at(14));
    gh::g_owners["m"] = 25;
    gh::Mod mod("m");
    D<19>::tag = 'm';
    check(mod.start([](const GreeneyeHost* h) {
              D<19>::token = h->token;
              D<19>::orig = reinterpret_cast<Fn>(h->redirectCall(site_call(14), reinterpret_cast<void*>(&D<19>::fn)));
              return D<19>::orig != nullptr;
          }),
          "the mod redirects the game's call");
    check(site14(2, 3) == want(14, 2, 3) + 1000 + 1 && D<19>::calls == 1 && P<14>::calls == 1, "the detour runs, then the function");
    const uintptr_t caller = P<14>::caller;
    check(caller != site_ret(14) && caller >= g_image_lo && caller < g_image_hi,
          "the Kiln link reads the mod's code as the caller (what the stack walk is for)");
}

// 9. Threads call the function while the hook is written and while a reload swaps
void scenario_threads() {
    std::puts("== 9 threads");
    gh::g_owners["n"] = 26;
    gh::Mod mod("n");
    D<20>::tag = '1';
    static std::atomic<bool> stop{false};
    static std::atomic<int> issued{0}, wrong{0};
    stop = false;
    issued = 0;
    wrong = 0;
    std::vector<std::thread> callers;
    for (int t = 0; t < 4; ++t)
        callers.emplace_back([] {
            while (!stop) {
                const uint64_t v = site15(3, 4);
                if (v != want(15, 3, 4) + 1 && v != want(15, 3, 4) + 1001) ++wrong;
                ++issued;
            }
        });
    while (issued < 200) Sleep(1);
    const bool a = mod.start([](const GreeneyeHost* h) { return D<20>::hook(h, g_game[15]); });
    const int first = issued;
    while (issued < first + 300) Sleep(1);
    D<21>::tag = '2';
    const bool b = mod.reload([](const GreeneyeHost* h) { return D<21>::hook(h, g_game[15]); });
    const int second = issued;
    while (issued < second + 300) Sleep(1);
    stop = true;
    for (auto& t : callers) t.join();
    check(a && b, "the mod starts and reloads while four threads call the function");
    check(g_real[15] == issued.load(), "every call ran the game's function once", std::to_string(g_real[15].load()) + " vs " +
                                                                                   std::to_string(issued.load()));
    check(wrong == 0, "every call gave the game's value, with or without a detour's", std::to_string(wrong.load()));
    check(D<20>::calls > 0 && D<21>::calls > 0 && D<20>::calls + D<21>::calls <= issued.load(),
          "both generations' detours ran for some of the calls, never more than the calls",
          std::to_string(D<20>::calls.load()) + " + " + std::to_string(D<21>::calls.load()));
}
}  // namespace

int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    g_image_lo = reinterpret_cast<uintptr_t>(base);
    g_image_hi = g_image_lo + nt->OptionalHeader.SizeOfImage;
    size_t text_size = 0;
    if (!hot::TextSection(g_text, text_size)) return std::puts("FAIL no .text"), 1;
    g_text_file.assign(g_text, g_text + text_size);  // before any hook

    chain::Env env;
    env.owner_name = &owner_name;
    env.owner_alive = &owner_alive;
    env.file_bytes = &file_bytes;
    env.image_lo = g_image_lo;
    env.image_hi = g_image_hi;
    if (!chain::init(env)) return std::puts("FAIL the registry engine did not initialise"), 1;
    hot::Init(kGreeneyeClient, L"", true, &code_reader, 65536);
    gh::wire(&g_hooks_table);
    // every scenario's mods start before the reload watcher would: Poll works from now on
    hot::g_starting = false;

    const struct {
        const char* name;
        void (*run)();
    } scenarios[] = {{"kiln-first", scenario_kiln_first},     {"greeneye-first", scenario_greeneye_first},
                     {"reload-same", scenario_reload_same_place}, {"reload-new", scenario_reload_new_place},
                     {"declined", scenario_declined_start},   {"ordering", scenario_ordering},
                     {"fallbacks", scenario_fallbacks},       {"redirect", scenario_redirect_call},
                     {"threads", scenario_threads}};
    for (const auto& s : scenarios)
        if (only.empty() || only == s.name) s.run();
    {
        std::lock_guard lock(g_log_mutex);
        for (const auto& l : g_log)
            if (l[0] == 'E') std::printf("  unexpected kiln.log: %s\n", l.c_str()), ++g_fail;
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    std::puts(g_fail ? "FAILED" : "all passed");
    std::fflush(stdout);
    return g_fail ? 1 : 0;
}
