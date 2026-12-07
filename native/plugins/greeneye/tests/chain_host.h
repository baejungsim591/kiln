// SPDX-License-Identifier: MIT
// A Greeneye mod's life in a test, through hot.cpp's production code: its first start (hot::Activate: staging, Commit,
// Swap), a hot reload (hot::Poll, as the game's UI frame offers it) and a declined start. Included after hot.cpp in the
// same translation unit (retire_test.cpp does the same); the test exe plays every mod's DLL, hot::Activate takes the
// GreeneyeModStart export from it. The hooks are placed in the real kiln.hooks registry engine (hooks_chain.cpp) through
// hot.cpp's chain wiring when hot.cpp has one (KILN_GREENEYE_HAS_CHAIN, greeneye_internal.h). Without it the same tests
// run Greeneye's own jump, which is how they are red before the chain exists.
#pragma once

#include <cstdarg>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef KILN_GREENEYE_HAS_CHAIN
#include "../src/chain_place.h"
#endif

namespace kgreeneye {
inline std::mutex g_lines_mutex;
inline std::vector<std::string> g_lines;  // what hot.cpp logged (the per-mod summary line is one)
void Log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_lines_mutex);
    g_lines.push_back(buf);
}
void ModLog(size_t, const char*) {}
std::string Narrow(const std::wstring& w) { return std::string(w.begin(), w.end()); }
inline bool logged(const std::string& part) {
    std::lock_guard lock(g_lines_mutex);
    for (const auto& l : g_lines)
        if (l.find(part) != std::string::npos) return true;
    return false;
}
}  // namespace kgreeneye

namespace gh {

using StartFn = bool (*)(const GreeneyeHost*);
inline std::map<const void*, StartFn> g_starts;  // generation token -> its GreeneyeModStart

// Greeneye's wiring to a kiln.hooks table (plugin.cpp's chain_place and chain_revoke, over the same PlaceLink).
inline const KilnHooksApi* g_hooks = nullptr;
inline std::map<std::string, KilnOwner> g_owners;  // mod id -> the owner its links belong to (3: unknown ids)
#ifdef KILN_GREENEYE_HAS_CHAIN
inline KilnResult place(const std::string& id, uintptr_t target, void* fn, void** original, KilnHandle* link,
                        const char** why) {
    const auto it = g_owners.find(id);
    return kgreeneye::PlaceLink(g_hooks, it == g_owners.end() ? 3 : it->second, id, target, fn, original, link, why);
}
inline void revoke(KilnHandle link) { g_hooks->revoke(link); }
#endif
inline void wire(const KilnHooksApi* hooks) {
    g_hooks = hooks;
#ifdef KILN_GREENEYE_HAS_CHAIN
    static const hot::ChainFns fns{&place, &revoke};
    hot::SetChain(&fns);
#endif
}

// One Greeneye mod: lives in hot::g_mods like a started mod.
struct Mod {
    hot::Mod* mod;
    explicit Mod(const char* id) {
        auto m = std::make_unique<hot::Mod>();
        m->info.id = id;
        m->info.name = id;
        m->info.dir = std::wstring(L"gh-") + std::wstring(id, id + std::strlen(id)) + L"\\";  // hotload.status goes nowhere
        m->info.index = hot::g_mods.size();
        mod = m.get();
        hot::g_mods.push_back(std::move(m));
    }
    // A generation whose GreeneyeModStart is `fn`, with the host table hot.cpp's Load makes.
    hot::Generation* generation(StartFn fn) const {
        auto g = std::make_unique<hot::Generation>();
        g->mod = mod;
        g->number = ++mod->serial;
        g->module = GetModuleHandleW(nullptr);
        GreeneyeHost& h = g->host;
        h.size = sizeof h;
        h.apiVersion = kGreeneyeApiVersion;
        h.side = hot::g_side;
        h.token = g.get();
        h.enter = &hot::Enter;
        h.leave = &hot::Leave;
        h.find = &hot::Find;
        h.read = &hot::Read;
        h.hook = &hot::Hook;
        h.redirectCall = &hot::RedirectCall;
        h.poll = &hot::Poll;
        h.keep = &hot::Keep;
        hot::Generation* raw = g.get();
        mod->generations.push_back(std::move(g));
        g_starts[raw] = fn;
        return raw;
    }
    // The first start (hot::StartMod without the DLL). True when the generation became the active one.
    bool start(StartFn fn) const {
        hot::Generation* g = generation(fn);
        std::string outcome;
        hot::Activate(g, outcome);
        return mod->active.load() == g;
    }
    // A hot reload: the new generation is pending and the next safe point swaps it in.
    bool reload(StartFn fn) const {
        hot::Generation* g = generation(fn);
        mod->pending = g;
        // a thread inside the mod's detours holds the swap back (the gate): the next safe point tries again, as the UI frame does
        for (int i = 0; i < 5000 && mod->active.load() != g && (mod->pending == g || hot::g_committing); ++i) {
            hot::Poll();
            Sleep(1);
        }
        return mod->active.load() == g;
    }
};

}  // namespace gh

// The exe plays the mod's DLL.
GREENEYE_MOD_START {
    return gh::g_starts.at(host->token)(host);
}
