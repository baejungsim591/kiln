// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.ui's chat log, the scrollback's store (GitHub issue 44 phase 4, slice S4.1; out/chat-design/DESIGN.md 5; sigdb
// client.d/chatui-rich.json feature chat.ui.log). The store is chat_log.h (host test tests/chat_log_test.cpp); this file
// is its raw link on chat/ChatLogAdd and its locks. Kiln.Ui reads it through kiln.ui's internal chat_lines slot (ops 6
// read, 7 clear) for the scrollback panel attached to the game's chat field (slice S4.2).
//
// The link takes a line only when the game's call comes from the client's server-line handler (chatui/
// ClientReceiveAddLine: every line a server sends this client, the in-process server's too; behind another module's detour
// over ChatLogAdd too, from_client_receive) or while a ChatLogLocalLine lives on the calling thread (a line Kiln adds on
// this client itself), and only after the game took it. It runs after
// every other link on ChatLogAdd (kiln.chat's, kiln-emf's, mods' through their engines), so a line one of them consumes
// (EMF's #!emf1 protocol lines) never gets here. It never changes a line: it calls the original first.
//
// Memory only (owner 12-02): no file, no kiln.log line with chat text; the log ends with the game's process. Off with one
// kiln.log line: kiln.json "ui": {"chatLog": false} or KILN_CHAT_LOG=0, or a build without chat.ui.log. Size: kiln.json
// "ui": {"chatLogLines": N}, 200-10000, default 2000.
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>

#include "chat_log.h"
#include "kiln_call_site.hpp"
#include "kiln_hook.hpp"
#include "ui.h"

namespace kui {
namespace {

namespace cl = chat_log;

constexpr uintptr_t kNullPageLimit = uintptr_t{1} << 16;  // not a game value: Windows' lowest valid address
constexpr int kAfterEveryLink = -100;  // below kiln.chat's and kiln-emf's (0) and mods' engines' (1): the last link

// ChatLogAdd(result, system, type, text, tag1, tag2, handle, account, time) as kiln.chat and kiln-emf link it: the
// result's first byte is 0 when the game took the line; the text is the engine's {data, length} string view.
struct StrView {
    const char* data;
    uint64_t size;
};

__declspec(noinline) bool seh_copy(void* dst, const void* src, size_t n) {
    if (!dst || !src || reinterpret_cast<uintptr_t>(dst) < kNullPageLimit || reinterpret_cast<uintptr_t>(src) < kNullPageLimit)
        return false;
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::mutex g_mu;
cl::Store g_store;
std::atomic<size_t> g_pending{0};  // g_store.pending(), for the renderer hook's cheap test
std::atomic<bool> g_on{false};
std::atomic<uint32_t> g_changes{0};
kiln::RawHook g_add_hook;
uintptr_t g_client_ret = 0;
uintptr_t g_add_fn = 0;  // ChatLogAdd itself: the game's call is the E8 that targets it
thread_local int t_local = 0;

uint64_t unix_ms() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    const uint64_t t = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;  // 100 ns since 1601
    constexpr uint64_t kEpoch = 116444736000000000ull;                                      // 1970 in those units
    return t > kEpoch ? (t - kEpoch) / 10000 : 0;
}

void add(uint8_t type, const char* text, size_t len, uint32_t tag1, uint32_t tag2, uint64_t account, bool local) {
    try {
        std::lock_guard lk(g_mu);
        g_store.add(type, std::string_view(text, len), tag1, tag2, account, unix_ms(), now_ms(), local);
        g_pending.store(g_store.pending(), std::memory_order_relaxed);
    } catch (...) {
    }
}

// Is this the client's server-line handler's call? ret: caller(), read before the original (kiln_hook.hpp: right whatever
// link ran before this one). Another module's detour over ChatLogAdd's entry that CALLS its trampoline (a Greeneye mod's,
// Radiance's in report ewabsgm-1207) makes it that module's address: then the game's call is looked for behind that code
// on this thread's stack, as kiln.chat does (kiln_call_site.hpp: unwind data on every frame in between, the exe file's
// bytes there a direct call of ChatLogAdd), never guessed; otherwise the line is not kept, as before. The frames above
// this hook are the same after the original returned. Each such caller is named in kiln.log once (a line Kiln adds through
// the rest of the chain carries the thread's earlier record, which is not on the stack then: "no game call ... behind it").
bool from_client_receive(uintptr_t ret) {
    if (ret == g_client_ret) return true;
    const auto* h = kiln::hooks_v2(g_api);
    const bool readable = h && h->header.size >= offsetof(KilnHooksApi, read_original) + sizeof(h->read_original) && h->read_original;
    const uintptr_t site = kiln::game_call_of(ret, g_add_fn, [&](uintptr_t at, void* out, size_t n) {
        return readable && h->read_original(at, out, n) == KILN_OK;
    });
    if (site == ret) return false;  // the game's own call (or no record): not the client's server-line handler
    static kiln::FirstCallers<8> noted;
    if (noted.first(ret, site != 0)) {
        char name[64];
        kiln::module_name(ret, name, sizeof name);
        if (site)
            logf(KILN_LOG_INFO, "ui: chat log: ChatLogAdd is entered through %s's code; the game's call behind it is found on "
                 "the stack", name);
        else
            logf(KILN_LOG_INFO, "ui: chat log: ChatLogAdd is called from %s with no game call of it that Kiln can trace behind "
                 "it on the stack: the chat log does not keep such a line", name);
    }
    return site == g_client_ret;
}

// The game's return address is read before anything else (kiln_hook.hpp: right whatever link ran before this one).
uint8_t* __fastcall hk_chat_log_add(uint8_t* out, uint8_t* sys, uint8_t type, const StrView* text, uint32_t tag1, uint32_t tag2,
                                    uint32_t handle, uint64_t account, const void* time) {
    const uintptr_t caller = g_add_hook.caller();
    uint8_t* const r = g_add_hook.call<uint8_t*>(out, sys, type, text, tag1, tag2, handle, account, time);
    if (!g_on.load(std::memory_order_relaxed) || !(t_local > 0 || from_client_receive(caller))) return r;
    uint8_t code = 1;
    StrView v{};
    if (!seh_copy(&code, out, 1) || code != 0) return r;  // the game refused it: not in its chat either
    if (!seh_copy(&v, text, sizeof v) || v.size > cl::kMaxText) return r;
    char bytes[cl::kMaxText];
    if (v.size > 0 && !seh_copy(bytes, v.data, static_cast<size_t>(v.size))) return r;
    add(type, bytes, static_cast<size_t>(v.size), tag1, tag2, account, t_local > 0);
    return r;
}

}  // namespace

ChatLogLocalLine::ChatLogLocalLine() { ++t_local; }
ChatLogLocalLine::~ChatLogLocalLine() { --t_local; }

// game_install: on unless the player switched it off.
bool chat_log_install() {
    const int forced = chat_env_switch("KILN_CHAT_LOG");
    if (!cl::switch_on(forced, forced >= 0 || chat_kiln_json_option("chatLog", true))) {
        logf(KILN_LOG_INFO, "ui: chat log off (%s)", forced == 0 ? "KILN_CHAT_LOG=0" : "kiln.json ui.chatLog");
        return false;
    }
    uintptr_t add_fn = 0;
    if (!g_api->feature(KilnStr{"chat.ui.log", sizeof("chat.ui.log") - 1}) ||
        g_api->symbol(KilnStr{"chat/ChatLogAdd", sizeof("chat/ChatLogAdd") - 1}, &add_fn) != KILN_OK || !add_fn ||
        g_api->symbol(KilnStr{"chatui/ClientReceiveAddLine", sizeof("chatui/ClientReceiveAddLine") - 1}, &g_client_ret) !=
            KILN_OK ||
        !g_client_ret) {
        logf(KILN_LOG_INFO, "ui: chat log off: this game build lacks feature chat.ui.log");
        return false;
    }
    g_add_fn = add_fn;
    const long long lines = chat_kiln_json_number("chatLogLines", static_cast<long long>(cl::kDefaultLines));
    const size_t capacity = cl::Store::clamp_capacity(lines < 0 ? 0 : static_cast<size_t>(lines));
    {
        std::lock_guard lk(g_mu);
        g_store.set_capacity(capacity);
    }
    if (!g_add_hook.install(g_api, g_owner, add_fn, reinterpret_cast<void*>(&hk_chat_log_add), "kiln.ui/chat log (ChatLogAdd)",
                            kAfterEveryLink)) {
        logf(KILN_LOG_WARN, "ui: chat log off: its link on ChatLogAdd was refused (%s)",
             g_add_hook.error() ? g_add_hook.error() : "no reason given");
        return false;
    }
    g_on.store(true, std::memory_order_release);
    g_changes.fetch_add(1, std::memory_order_acq_rel);
    logf(KILN_LOG_INFO, "ui: chat log on: the last %zu lines of the game's chat, in memory only (cleared when the game ends)",
         capacity);
    return true;
}

bool chat_log_on() { return g_on.load(std::memory_order_acquire); }
size_t chat_log_pending() { return g_pending.load(std::memory_order_relaxed); }

void chat_log_drawn(uint8_t type, uint32_t tag1, uint32_t tag2, uint64_t account, bool own, std::string_view text,
                    std::string_view name, std::string_view markup) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(g_mu);
    g_store.drawn(type, tag1, tag2, account, own, text, name, markup, now_ms());
    g_pending.store(g_store.pending(), std::memory_order_relaxed);
}

void chat_log_session(uint32_t link) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    try {
        bool changed;
        {
            std::lock_guard lk(g_mu);
            changed = g_store.link() != link;
            g_store.session(link);
        }
        if (changed) chat_input_log_reset();
    } catch (...) {
    }
}

void chat_log_rich(uint32_t link, const uint8_t* body, size_t len) {
    if (!g_on.load(std::memory_order_relaxed) || !body || len < 4) return;
    uint32_t id = 0;
    std::memcpy(&id, body, 4);
    try {
        std::lock_guard lk(g_mu);
        g_store.rich(link, id, std::string_view(reinterpret_cast<const char*>(body), len));
    } catch (...) {
    }
}

// chat_lines op 9 (chat_input_probe.cpp's chat_history_io): the server's sensitive commands. A line that runs one, or one
// of chat_sensitive.h's built-in list, is not kept, and the lines of them kept so far go. Any thread.
void chat_log_sensitive(const chat_sensitive::Names& names) {
    try {
        std::lock_guard lk(g_mu);
        g_store.sensitive_names(names);
        g_pending.store(g_store.pending(), std::memory_order_relaxed);
    } catch (...) {
    }
}

// chat_lines ops 6 (read) and 7 (clear). Any thread.
KilnResult chat_log_io(KilnUiChatLines* io) {
    if (!g_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    if (io->operation == KILN_UI_CHAT_LINES_LOG_CLEAR) {
        std::lock_guard lk(g_mu);
        g_store.clear();
        g_pending.store(0, std::memory_order_relaxed);
        return KILN_OK;
    }
    if (!io->data || io->data_len < sizeof(KilnUiChatLogPage)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lk(g_mu);
    g_store.read(io->link, const_cast<uint8_t*>(io->data), io->data_len);
    return KILN_OK;
}

uint32_t chat_log_features() { return g_on.load(std::memory_order_acquire) ? static_cast<uint32_t>(KILN_UI_CHAT_FEATURE_LOG) : 0u; }
uint32_t chat_log_changes() { return g_changes.load(std::memory_order_acquire); }

static_assert(sizeof(KilnUiChatLogPage) == cl::kPageHeader && sizeof(KilnUiChatLogRecord) == cl::kRecordHeader &&
                  offsetof(KilnUiChatLogRecord, tag1) == 8 && offsetof(KilnUiChatLogRecord, time_ms) == 16 &&
                  offsetof(KilnUiChatLogRecord, text_len) == 24 && offsetof(KilnUiChatLogRecord, rich_len) == 30,
              "kiln_ui.h's chat log page and record are what chat_log.h writes (Kiln.Ui ChatLogNative.cs reads them)");
static_assert(cl::kOwn == KILN_UI_CHAT_LOG_OWN && cl::kNamed == KILN_UI_CHAT_LOG_NAMED && cl::kDrawn == KILN_UI_CHAT_LOG_DRAWN &&
                  cl::kLocal == KILN_UI_CHAT_LOG_LOCAL && cl::kRich == KILN_UI_CHAT_LOG_RICH &&
                  cl::kSeparator == KILN_UI_CHAT_LOG_SEPARATOR,
              "chat_log.h's flags are kiln_ui.h's");

}  // namespace kui
