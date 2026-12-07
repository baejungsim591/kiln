// SPDX-License-Identifier: MIT
// kiln.chat, kiln-emf and kiln.ui's chat log on ONE function, in the real kiln.hooks v2 registry, under Wine, no game.
//
// The dev.20 review found that kiln-emf's ChatLogAdd hook, layered in front of kiln.chat's safetyhook detour, made
// kiln.chat's `_ReturnAddress() == receive call + 5` test see kiln-emf's detour instead of the game's receive loop: players'
// lines were no longer held back and never reached mods. Both now are raw links in one chain and kiln.chat reads
// caller(). This test builds the production code of both sides:
//   - native/services/chat/chat.cpp (kiln_plugin_main, its hooks, Pre delivery, inject),
//   - native/plugins/emf/src/api_net_client.cpp (net_client_install: ChatLogAdd after kiln.chat, ClientOutboxFlush),
//   - native/services/ui/chat_log.cpp (kiln.ui's chat log: the last link, keeps the lines of the client's receive call),
//   - the registry engine core/src/services/hooks_chain*.cpp (the C table below is the three entries this test needs),
// against a stand-in game: a "receive loop" that adds a player's line to the chat inbox with ChatLogAdd from one call site,
// the client's server-line handler that adds a line from another, and other call sites that add notices and EMF-marked lines.
//
//   native/services/chat/tests/run.sh       runs the modes below, one process each (chat.cpp keeps process-wide state)
//   chat_layers_test.exe chat-first         kiln.chat links first, then kiln-emf's
//   chat_layers_test.exe emf-first          kiln-emf's link first (its `after kiln.chat` puts kiln.chat in front)
//   chat_layers_test.exe front              an extra link (an EMF mod's hook) in front of both, installed first
//   chat_layers_test.exe front-last         the same link added last, to a live chain (an EMF mod loads after both)
//   chat_layers_test.exe foreign            another module's detour over the function's entry that CALLS its trampoline
//                                           (Radiance, Map Teleport: player report ewabsgm-1207): caller() is its code
//   chat_layers_test.exe foreign-bare       the same without unwind data: the game's call cannot be traced, nothing is held
//   chat_layers_test.exe greeneye           a Greeneye mod hooks ChatLogAdd last (greeneye_mod.cpp: hot.cpp, the production
//                                           hook owner), after a Kiln link that reads caller() ahead of kiln.chat's. Its hook
//                                           is a link of its own, so kiln.chat, that Kiln link and kiln.ui's chat log see the
//                                           game's call
//   chat_layers_test.exe greeneye-first     the Greeneye mod hooks before kiln.chat and kiln-emf install
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "emf_internal.h"
#include "net/net_line.h"
#include "net_bridge.h"
#include "kiln_hook.hpp"
#include "services/hooks_chain.h"
#include "greeneye_mod.h"
#include "services/kiln_chat.h"
#include "services/kiln_ui.h"

namespace chain = kiln::hooks::chain;

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info);
namespace kui {  // kiln.ui's chat log (chat_log.cpp, production); its ui.h helpers are stubbed below the KilnApi
bool chat_log_install();
KilnResult chat_log_io(KilnUiChatLines* io);
}  // namespace kui

// ---------------------------------------------------------------------------------------------------------------------
// Stubs for the rest of kiln-core (the registry engine needs only its log)
namespace {
std::mutex g_log_mutex;
std::vector<std::string> g_lines;
}  // namespace
namespace kiln::log {
void writef(int level, const char*, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_log_mutex);
    g_lines.push_back(std::string(level == KILN_LOG_ERROR ? "E " : level == KILN_LOG_WARN ? "W " : "I ") + buf);
}
}  // namespace kiln::log
namespace kiln {
std::string to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    std::string s(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                                          nullptr, nullptr)),
                  0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), static_cast<int>(s.size()), nullptr,
                        nullptr);
    return s;
}
std::string utc_now() { return "2026-01-01T00:00:00Z"; }
}  // namespace kiln

// ---------------------------------------------------------------------------------------------------------------------
// Stubs for kiln-emf's internals that api_net_client.cpp uses (net_test.cpp has the full host versions)
namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
uint32_t g_side = KILN_SIDE_CLIENT;
std::atomic<int> g_marked_taken{0};
std::vector<std::string> g_taken_lines;
std::mutex g_taken_mutex;
void logf(int level, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_log_mutex);
    g_lines.push_back(std::string(level == KILN_LOG_WARN ? "W emf: " : "I emf: ") + buf);
}
bool seh_copy(void* dst, const void* src, size_t n) {
    if (!dst || !src) return false;
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// The EMF side of a marked line: counted and recorded, the line is "for this client".
bool net_client_line(std::string_view line, uint64_t) {
    std::lock_guard lock(g_taken_mutex);
    g_taken_lines.emplace_back(line);
    ++g_marked_taken;
    return true;
}
std::vector<std::string> net_client_take(size_t) { return {}; }
void net_client_put_back(std::vector<std::string>) {}
void net_client_reset() {}
void net_client_new_world() {}  // a new client world on the same connection (api_net.cpp): nothing to start over here
}  // namespace kemf

// ---------------------------------------------------------------------------------------------------------------------
// The game: the chat inbox function and the places that call it
namespace {
struct ChatResult {
    uint8_t code;
    uint8_t pad[3];
    uint32_t value;
};
struct StrView {
    const char* data;
    uint64_t size;
};
struct OptTime {
    uint64_t time;
    uint8_t has;
    uint8_t pad[7];
};

struct Line {
    int type;
    std::string text;
    uint8_t* sys;
    uint32_t handle;
    uint64_t account;
    uint32_t tag1 = 0, tag2 = 0;
    uint64_t time = 0;
    int has_time = -1;  // -1: no time pointer
    bool operator==(const Line&) const = default;
};
std::mutex g_game_mutex;
std::vector<Line> g_inbox;                // lines the game's own ChatLogAdd really added
std::atomic<int> g_flushes{0}, g_sends{0};
// The stand-in functions USE every argument they are given: clang knows an unused argument of an external function is
// dead in this program and then does not load its register at the call (the hook would see garbage).
uint8_t* volatile g_last_gc = nullptr;
uint8_t g_sys_storage[512];               // the "ChatMessagesSystem" the hooks pass around
uint8_t* const g_sys = g_sys_storage + 64;
uint8_t g_gs_storage[512];                // the "GameServer": +0x20 holds the chat system pointer (chat/gs.chat)
uint8_t g_client_storage[0x110];          // the "GameClient": +0xF8 holds the chat system pointer
}  // namespace

extern "C" {
// ChatLogAdd(result, sys, type, text, tag1, tag2, connection, account, time): 4 register + 5 stack arguments.
__declspec(noinline) ChatResult* game_chat_log_add(ChatResult* out, uint8_t* sys, uint8_t type, const StrView* text,
                                                   uint32_t tag1, uint32_t tag2, uint32_t handle, uint64_t account,
                                                   const OptTime* time) {
    {
        std::lock_guard lock(g_game_mutex);
        g_inbox.push_back({type, std::string(text->data, static_cast<size_t>(text->size)), sys, handle, account, tag1, tag2,
                           time ? time->time : 0, time ? time->has : -1});
    }
    out->code = 0;
    out->value = tag1 + tag2 + (time ? static_cast<uint32_t>(time->has) : 7u);
    return out;
}

// The receive loop: a player's typed line enters the inbox from THIS call site (the return address kiln.chat looks for).
__declspec(noinline) uintptr_t game_chat_receive(uint8_t* gs, uintptr_t line, uintptr_t kind, uintptr_t connection) {
    const char* text = reinterpret_cast<const char*>(line);
    ChatResult r{};
    StrView v{text, std::strlen(text)};
    OptTime t{};
    t.time = 0x5EC0DE00ull + static_cast<uint64_t>(gs[0x40]);  // a time the game set: kiln.chat must add the line back with it
    t.has = 1;
    uint8_t* sys = nullptr;
    std::memcpy(&sys, gs + 0x20, sizeof sys);
    game_chat_log_add(&r, sys, static_cast<uint8_t>(kind), &v, 3, 5, static_cast<uint32_t>(connection), 4242, &t);
    return r.code + 1000;  // used after the call: no tail jump
}

// Another place that adds lines (the game's own notices, the client's network receive): never the receive loop.
__declspec(noinline) uintptr_t game_chat_notice(uint8_t* sys, const char* text, uint8_t type) {
    ChatResult r{};
    StrView v{text, std::strlen(text)};
    OptTime t{};
    game_chat_log_add(&r, sys, type, &v, 0, 0, 7, 99, &t);
    return r.code + 2000;
}

// The client's server-line handler: every line a server sends this client enters the client's chat from THIS call site
// (chatui/ClientReceiveAddLine is its return point; kiln.ui's chat log keeps these lines).
__declspec(noinline) uintptr_t game_client_receive(uint8_t* sys, const char* text) {
    ChatResult r{};
    StrView v{text, std::strlen(text)};
    OptTime t{};
    game_chat_log_add(&r, sys, 0, &v, 0, 0, 9, 777, &t);
    return r.code + 3000;
}

__declspec(noinline) void game_client_flush(uint8_t* gc) {
    g_last_gc = gc;
    ++g_flushes;
}
__declspec(noinline) uint8_t* game_client_send(uint8_t* out, uint8_t* sys, uint8_t kind, const void* text, uint32_t a,
                                               uint32_t b) {
    g_last_gc = sys;
    ++g_sends;
    out[0] = static_cast<uint8_t>(kind + a + b + (text ? 0 : 1));
    out[0] = 0;
    return out;
}
}

// ---------------------------------------------------------------------------------------------------------------------
// A kiln.hooks v2 table on the real registry engine (hooks.cpp is the production wrapper; its stubs are larger)
namespace {
chain::Order order_of(const KilnHookOrder* o) {
    chain::Order r;
    if (o && o->size >= sizeof(KilnHookOrder)) {
        r.priority = o->priority;
        r.newest_first = o->size >= offsetof(KilnHookOrder, flags) + sizeof(o->flags) && (o->flags & KILN_HOOK_NEWEST_FIRST);
        r.label = std::string(o->label.ptr ? o->label.ptr : "", o->label.ptr ? o->label.len : 0);
        r.before = std::string(o->before.ptr ? o->before.ptr : "", o->before.ptr ? o->before.len : 0);
        r.after = std::string(o->after.ptr ? o->after.ptr : "", o->after.ptr ? o->after.len : 0);
    }
    return r;
}
uintptr_t g_image_lo = 0, g_image_hi = 0;
uint8_t* g_text = nullptr;
std::vector<uint8_t> g_text_file;  // .text as the exe file has it (the live bytes before any hook): the registry's file view
bool file_bytes(uintptr_t a, uint8_t* out, size_t n) {
    const auto lo = reinterpret_cast<uintptr_t>(g_text);
    if (a < lo || a + n > lo + g_text_file.size()) return false;
    std::memcpy(out, g_text_file.data() + (a - lo), n);
    return true;
}
KilnResult KILN_CALL t_raw_detour(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, void* fn, void** original,
                                  KilnHandle* out) {
    if (!fn || target < g_image_lo || target >= g_image_hi) return KILN_ERR_INVALID_ARGUMENT;
    return chain::install_raw(owner, target, order_of(order), fn, original, out);
}
uintptr_t KILN_CALL t_caller(KilnHandle h) { return chain::caller_of(h); }
KilnResult KILN_CALL t_revoke(KilnHandle h) { return chain::revoke(h); }
KilnResult KILN_CALL t_stats(KilnHooksStats* out) {
    if (!out || out->size < offsetof(KilnHooksStats, targets_cap) + sizeof(out->targets_cap)) return KILN_ERR_INVALID_ARGUMENT;
    const chain::Stats s = chain::stats();
    out->targets = s.targets;
    out->targets_cap = s.targets_cap;
    return KILN_OK;
}
KilnResult KILN_CALL t_code_state(uintptr_t address, size_t, uint32_t* state, uint64_t* generation) {
    *state = chain::chain_of(address).empty() ? KILN_CODE_ORIGINAL : KILN_CODE_MANAGED;
    *generation = 0;
    return KILN_OK;
}
// kiln.hooks' read_original: the exe's own bytes (the stand-in game's call sites are never patched, only entries are)
KilnResult KILN_CALL t_read_original(uintptr_t address, void* out, size_t size) {
    if (!out || !size || address < g_image_lo || address + size > g_image_hi) return KILN_ERR_INVALID_ARGUMENT;
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return KILN_OK;
}
KilnOwnerRetiringFn g_retiring = nullptr;  // kiln.chat's owner-retiring observer (bugs-1206)
KilnResult KILN_CALL t_subscribe_owner_retiring(KilnOwner, KilnOwnerRetiringFn fn, void*, KilnHandle* out) {
    g_retiring = fn;
    *out = 3;
    return KILN_OK;
}

KilnHooksApi make_hooks() {
    KilnHooksApi t{};
    t.header = {sizeof(KilnHooksApi), KILN_HOOKS_VERSION};
    t.raw_detour = &t_raw_detour;
    t.caller = &t_caller;
    t.revoke = &t_revoke;
    t.stats = &t_stats;
    t.code_state = &t_code_state;
    t.subscribe_owner_retiring = &t_subscribe_owner_retiring;
    t.read_original = &t_read_original;
    return t;
}
const KilnHooksApi g_hooks_table = make_hooks();

std::map<KilnOwner, std::string> g_owner_names = {{0, "kiln"}, {1, "service:kiln-chat.dll"}, {2, "plugin:kiln-emf.dll"},
                                                  {3, "emf:frontmod"}, {4, "service:kiln-ui.dll"}, {5, "greeneye:gtest"}};
std::string owner_name(KilnOwner o) {
    auto it = g_owner_names.find(o);
    return it == g_owner_names.end() ? "(revoked)" : it->second;
}

// ---------------------------------------------------------------------------------------------------------------------
// A KilnApi for the two plugins
std::mutex g_api_mutex;
const void* g_chat_table = nullptr;
KilnTickFn g_pre = nullptr;
std::vector<std::string> g_kiln_log;

KilnStr KILN_CALL a_version() { return KilnStr{"0.0.0-chat-layers", 17}; }
void KILN_CALL a_log(KilnOwner, int32_t level, KilnStr text) {
    std::lock_guard lock(g_api_mutex);
    g_kiln_log.push_back(std::string(level == KILN_LOG_ERROR ? "E " : level == KILN_LOG_WARN ? "W " : "I ") +
                         std::string(text.ptr, text.len));
}
KilnResult KILN_CALL a_build_info(KilnBuildInfo* out) {
    // kiln-emf's client hooks need a verified, hook-enabled build whose exe hash is on its allowlist (1285601 here)
    std::strcpy(out->exe_sha256, "ce6fdba63e27744943b695921383a29133285d359e07671f6ca33a47e2147618");
    out->verified = 1;
    out->hooks_enabled = 1;
    out->side = KILN_SIDE_CLIENT;
    return KILN_OK;
}
bool KILN_CALL a_feature(KilnStr name) {
    const std::string n(name.ptr, name.len);
    // qualified/emf.net_client: this image is one of emf.net_client's reviewed ones (sigdb client.d/emf-net.json)
    return n == "chat.receive" || n == "chat.send" || n == "qualified/emf.net_client" || n == "chat.ui.log";
}
// The first `call rel32` to ChatLogAdd inside fn (E8 + rel32; the return address is the call + 5), 0 when none.
uintptr_t add_call_in(const void* fn) {
    const auto* p = static_cast<const uint8_t*>(fn);
    for (size_t i = 0; i + 5 < 256; ++i) {  // the first one: the function after it has a call of its own
        int32_t rel;
        std::memcpy(&rel, p + i + 1, 4);
        if (p[i] == 0xE8 && reinterpret_cast<uintptr_t>(p + i + 5) + static_cast<intptr_t>(rel) ==
                                 reinterpret_cast<uintptr_t>(&game_chat_log_add))
            return reinterpret_cast<uintptr_t>(p + i);
    }
    return 0;
}
KilnResult KILN_CALL a_symbol(KilnStr name, uintptr_t* out) {
    const std::string n(name.ptr, name.len);
    uintptr_t v = 0;
    if (n == "chat/ChatLogAdd") v = reinterpret_cast<uintptr_t>(&game_chat_log_add);
    else if (n == "chat/ServerReceive") v = reinterpret_cast<uintptr_t>(&game_chat_receive);
    else if (n == "chat/MarkSent") v = reinterpret_cast<uintptr_t>(&game_chat_notice);
    else if (n == "emf/ClientOutboxFlush") v = reinterpret_cast<uintptr_t>(&game_client_flush);
    else if (n == "emf/ChatClientSend") v = reinterpret_cast<uintptr_t>(&game_client_send);
    else if (n == "chat/ReceiveAddLine") v = add_call_in(reinterpret_cast<const void*>(&game_chat_receive));  // the call
    else if (n == "chatui/ClientReceiveAddLine") {  // the return point of the client handler's call
        const uintptr_t c = add_call_in(reinterpret_cast<const void*>(&game_client_receive));
        v = c ? c + 5 : 0;
    }
    if (!v) return KILN_ERR_NOT_FOUND;
    *out = v;
    return KILN_OK;
}
KilnResult KILN_CALL a_constant(KilnStr name, int64_t* out) {
    static const std::map<std::string, int64_t> k = {
        {"chat/gs.chat", 0x20},       {"chat/max_text", 1024},       {"chat/sys.inbox_tail", 8},
        {"chat/sys.inbox_count", 16}, {"chat/sys.reader_active", 32}, {"chat/sys.reader_gen", 36},
        {"chat/sys.reader_pending", 40}, {"chat/sys.reader_stride", 16}, {"chat/sys.readers", 2},
        {"chat/node.len", 8},         {"chat/node.handle", 12},      {"chat/node.account", 16},
        {"chat/node.mask", 24},       {"chat/node.text", 28},
        // kiln-emf's client chat layout: the GameClient's chat slot (g_client_storage) and ChatResult.value's offset
        {"emf/gc.chat", 0xF8},        {"emf/chat_add.value", offsetof(ChatResult, value)}};
    auto it = k.find(std::string(name.ptr, name.len));
    if (it == k.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}
const void* KILN_CALL a_service(KilnStr name, uint32_t min_version) {
    if (std::string(name.ptr, name.len) == KILN_HOOKS_SERVICE && min_version <= KILN_HOOKS_VERSION) return &g_hooks_table;
    return nullptr;
}
KilnResult KILN_CALL a_register_service(KilnOwner, KilnStr name, const void* table) {
    if (std::string(name.ptr, name.len) == KILN_CHAT_SERVICE) g_chat_table = table;
    return KILN_OK;
}
KilnResult KILN_CALL a_subscribe_tick(KilnOwner, int32_t phase, KilnTickFn fn, void*, KilnHandle* out) {
    if (phase == KILN_TICK_PRE) g_pre = fn;
    if (out) *out = 1;
    return KILN_OK;
}
KilnResult KILN_CALL a_subscribe_world(KilnOwner, KilnWorldEventFn, void*, KilnHandle* out) {
    if (out) *out = 2;
    return KILN_OK;
}
bool KILN_CALL a_on_tick_thread() { return true; }
KilnOwner KILN_CALL a_owner_create(KilnStr) { return 9; }

KilnApi make_api() {
    KilnApi a{};
    a.size = sizeof a;
    a.abi_version = KILN_ABI_VERSION;
    a.version = &a_version;
    a.log = &a_log;
    a.build_info = &a_build_info;
    a.feature = &a_feature;
    a.symbol = &a_symbol;
    a.constant = &a_constant;
    a.service = &a_service;
    a.register_service = &a_register_service;
    a.subscribe_tick = &a_subscribe_tick;
    a.subscribe_world = &a_subscribe_world;
    a.on_tick_thread = &a_on_tick_thread;
    a.owner_create = &a_owner_create;
    return a;
}
KilnApi g_api = make_api();
}  // namespace

// kiln.ui's own helpers (ui.h) that chat_log.cpp uses: its log goes to the same kiln.log as kiln.chat's, as in the game
namespace kui {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
void logf(int level, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    a_log(4, level, KilnStr{buf, n < 0 ? 0 : std::min(static_cast<size_t>(n), sizeof buf - 1)});
}
uint64_t now_ms() { return GetTickCount64(); }
int chat_env_switch(const char*) { return -1; }
bool chat_kiln_json_option(const char*, bool fallback) { return fallback; }
long long chat_kiln_json_number(const char*, long long fallback) { return fallback; }
void chat_input_log_reset() {}
}  // namespace kui

namespace {
// The texts kiln.ui's chat log keeps, oldest first (chat_lines op 6, as Kiln.Ui's ChatLogNative reads them).
std::vector<std::string> chat_log_texts() {
    static uint8_t page[64 * 1024];
    KilnUiChatLines io{};
    io.size = sizeof io;
    io.operation = KILN_UI_CHAT_LINES_LOG_READ;
    io.data = page;
    io.data_len = sizeof page;
    std::vector<std::string> texts;
    if (kui::chat_log_io(&io) != KILN_OK) return {"<chat log off>"};
    KilnUiChatLogPage head;
    std::memcpy(&head, page, sizeof head);
    size_t at = head.size;
    for (uint32_t i = 0; i < head.count && at + sizeof(KilnUiChatLogRecord) <= sizeof page; ++i) {
        KilnUiChatLogRecord r;
        std::memcpy(&r, page + at, sizeof r);
        texts.emplace_back(reinterpret_cast<const char*>(page + at + sizeof r), r.text_len);
        at += (sizeof r + r.text_len + r.name_len + r.drawn_len + r.rich_len + 7) & ~size_t{7};
    }
    return texts;
}
size_t count_log(const char* prefix, const char* part) {
    std::lock_guard lock(g_api_mutex);
    size_t n = 0;
    for (const auto& l : g_kiln_log) n += l.rfind(prefix, 0) == 0 && l.find(part) != std::string::npos;
    return n;
}

// ---------------------------------------------------------------------------------------------------------------------
int g_fail = 0, g_pass = 0;
void check(bool ok, const char* what, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    std::fflush(stdout);
    ok ? ++g_pass : ++g_fail;
}

// A subscriber of kiln.chat (a mod): records the lines it is handed; consumes the ones that say "swallow", and, as
// Kiln.Chat does, a slash line naming one of its commands ("/kt-known"). Any other slash line is not its business.
std::vector<std::string> g_heard;
bool KILN_CALL on_chat(const KilnChatMessage* m, void*) {
    std::string t(m->text.ptr, m->text.len);
    g_heard.push_back(t);
    return t.find("swallow") != std::string::npos || t.rfind("/kt-known", 0) == 0;
}

size_t inbox_size() {
    std::lock_guard lock(g_game_mutex);
    return g_inbox.size();
}
std::string inbox_text(size_t i) {
    std::lock_guard lock(g_game_mutex);
    return i < g_inbox.size() ? g_inbox[i].text : std::string("<none>");
}
bool contains(const std::string& label_order, const std::string& want) { return label_order.find(want) != std::string::npos; }

// A pass-through raw link, as an EMF mod's `hook("ChatLogAdd", ...)` would be: ahead of the others.
void* g_front_original = nullptr;
std::atomic<int> g_front_calls{0};
KilnHandle g_front_handle = 0;
std::mutex g_caller_mutex;
std::vector<uintptr_t> g_front_callers;
std::vector<std::string> g_front_texts;
ChatResult* front_hook(ChatResult* out, uint8_t* sys, uint8_t type, const StrView* text, uint32_t tag1, uint32_t tag2,
                       uint32_t handle, uint64_t account, const OptTime* time) {
    ++g_front_calls;
    {
        const uintptr_t c = chain::caller_of(g_front_handle);
        std::lock_guard lock(g_caller_mutex);
        if (g_front_callers.size() < 8) g_front_callers.push_back(c);
        if (text && text->data && text->size && text->data[0] == '/')
            g_front_texts.emplace_back(text->data, static_cast<size_t>(text->size));
    }
    return reinterpret_cast<ChatResult* (*)(ChatResult*, uint8_t*, uint8_t, const StrView*, uint32_t, uint32_t, uint32_t,
                                            uint64_t, const OptTime*)>(g_front_original)(out, sys, type, text, tag1, tag2,
                                                                                         handle, account, time);
}

// Another module's detour over `target`, as a DLL's hook of the game's function would be: its code lives outside the exe, has
// unwind data, passes its nine arguments on and CALLS its trampoline (the trampoline jumps into whatever the entry held
// before it: here Kiln's registry stub). The stub then records the detour's return address as caller(), not the game's.
int* g_foreign_hits = nullptr;  // in the detour's page: how often it ran
bool install_foreign(uintptr_t target, bool unwind_data) {
    uint8_t* page = nullptr;
    for (uintptr_t a = (g_image_hi + 0xFFFF) & ~uintptr_t{0xFFFF}; !page && a < g_image_hi + (256u << 20); a += 0x10000)
        page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    const auto* entry = reinterpret_cast<const uint8_t*>(target);
    uint64_t stub = 0;  // where the entry (Kiln's patch: E9 rel32, or FF 25 abs64) goes
    if (page && entry[0] == 0xE9) {
        int32_t rel;
        std::memcpy(&rel, entry + 1, 4);
        stub = target + 5 + static_cast<intptr_t>(rel);
    } else if (page && entry[0] == 0xFF && entry[1] == 0x25) {
        std::memcpy(&stub, entry + 6, 8);
    }
    if (!stub) return false;
    g_foreign_hits = reinterpret_cast<int*>(page + 0x340);
    std::vector<uint8_t> c;
    auto put = [&](std::initializer_list<int> b) { for (int x : b) c.push_back(static_cast<uint8_t>(x)); };
    auto imm64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) c.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    put({0x48, 0x83, 0xEC, 0x48});                 // sub rsp,0x48: the unwind data's only prolog instruction
    put({0x48, 0xB8}), imm64(reinterpret_cast<uint64_t>(g_foreign_hits));
    put({0xF0, 0xFF, 0x00});                       // lock inc dword [rax]
    for (int i = 0; i < 5; ++i) {                  // stack arguments 5..9: [rsp+0x70+8i] -> [rsp+0x20+8i]
        put({0x48, 0x8B, 0x84, 0x24, 0x70 + 8 * i, 0, 0, 0});
        put({0x48, 0x89, 0x84, 0x24, 0x20 + 8 * i, 0, 0, 0});
    }
    put({0x48, 0xB8}), imm64(reinterpret_cast<uint64_t>(page + 0x100));
    put({0xFF, 0xD0});                             // call rax: the trampoline
    put({0x48, 0x83, 0xC4, 0x48, 0xC3});           // add rsp,0x48; ret
    std::memcpy(page, c.data(), c.size());
    const uint8_t tramp[6] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp [rip+0] -> stub
    std::memcpy(page + 0x100, tramp, 6), std::memcpy(page + 0x106, &stub, 8);
    const uint8_t unwind[8] = {0x01, 0x04, 0x01, 0x00, 0x04, 0x82, 0x00, 0x00};  // v1, prolog 4, one code: alloc 0x48 at 4
    std::memcpy(page + 0x200, unwind, 8);
    const uint32_t rf[3] = {0, static_cast<uint32_t>(c.size()), 0x200};
    std::memcpy(page + 0x300, rf, 12);
    if (unwind_data &&
        !RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(page + 0x300), 1, reinterpret_cast<DWORD64>(page)))
        return false;
    const intptr_t rel = reinterpret_cast<intptr_t>(page) - static_cast<intptr_t>(target + 5);
    if (rel != static_cast<int32_t>(rel)) return false;
    DWORD old = 0;
    if (!VirtualProtect(const_cast<uint8_t*>(entry), 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t r32 = static_cast<int32_t>(rel);
    const_cast<uint8_t*>(entry)[0] = 0xE9;
    std::memcpy(const_cast<uint8_t*>(entry) + 1, &r32, 4);
    VirtualProtect(const_cast<uint8_t*>(entry), 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), entry, 5);
    return true;
}

std::string order_labels() {
    std::string s;
    for (KilnHandle h : chain::chain_of(reinterpret_cast<uintptr_t>(&game_chat_log_add))) {
        chain::LinkInfo li;
        if (chain::link_info(h, &li)) s += (s.empty() ? "" : ",") + li.label;
    }
    return s;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "chat-first";
    std::printf("chat_layers_test: mode %s\n", mode.c_str());
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    g_image_lo = reinterpret_cast<uintptr_t>(base);
    g_image_hi = g_image_lo + nt->OptionalHeader.SizeOfImage;

    size_t text_size = 0;
    {
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
            if (std::memcmp(sec->Name, ".text", 5) == 0) g_text = base + sec->VirtualAddress, text_size = sec->Misc.VirtualSize;
        if (!g_text) return std::puts("FAIL no .text"), 1;
        g_text_file.assign(g_text, g_text + text_size);  // before any hook
    }
    chain::Env env;
    env.owner_name = &owner_name;
    env.file_bytes = &file_bytes;
    env.image_lo = g_image_lo;
    env.image_hi = g_image_hi;
    if (!chain::init(env)) {
        std::puts("FAIL the registry engine did not initialise");
        return 1;
    }
    kemf::g_api = &g_api;
    kemf::g_owner = 2;
    kui::g_api = &g_api;
    kui::g_owner = 4;
    const uintptr_t add = reinterpret_cast<uintptr_t>(&game_chat_log_add);
    const uintptr_t receive_site = [] {
        uintptr_t v = 0;
        a_symbol(KilnStr{"chat/ReceiveAddLine", 19}, &v);
        return v;
    }();
    check(receive_site != 0, "the stand-in receive loop has a call rel32 to ChatLogAdd");

    // GameServer+0x20 (chat/gs.chat) and GameClient+0xF8 hold the chat system pointer
    uint8_t* sys = g_sys;
    std::memcpy(g_gs_storage + 0x20, &sys, sizeof sys);
    std::memcpy(g_client_storage + 0xF8, &sys, sizeof sys);

    // ---- install order: the three modes ----
    KilnHandle front_handle = 0;
    // The Greeneye modes' probe: a Kiln link at priority 0 that reads caller() ahead of kiln.chat's link, which is installed
    // after it (kiln.ui's chat log, priority -100, is the last link in every mode)
    const bool greeneye = mode == "greeneye" || mode == "greeneye-first";
    auto install_front = [&] {
        KilnHookOrder o{};
        o.size = sizeof o;
        o.priority = greeneye ? 0 : 5;
        o.label = greeneye ? KilnStr{"kiln/probe", 10} : KilnStr{"emfmod/ChatLogAdd", 17};
        check(chain::install_raw(greeneye ? 1 : 3, add, order_of(&o), reinterpret_cast<void*>(&front_hook), &g_front_original,
                                 &front_handle) == KILN_OK,
              greeneye ? "a Kiln link (priority 0) that reads caller() goes in" : "an EMF mod's hook (priority 5) goes in front");
        g_front_handle = front_handle;
    };
    auto install_greeneye = [&] {
        check(greeneye_mod::start(&g_hooks_table, reinterpret_cast<uint8_t*>(add)), "a Greeneye mod hooks ChatLogAdd (hot.cpp)");
    };
    auto install_chat = [&] {
        KilnPluginInfo info{};
        info.size = sizeof info;
        check(kiln_plugin_main(&g_api, 1, &info) == KILN_OK && g_chat_table, "kiln.chat starts and registers its service");
    };
    auto install_emf = [&] {
        check(kemf::net_client_install(), "kiln-emf installs its client hooks (ChatLogAdd, ClientOutboxFlush)");
    };
    if (mode == "front") install_front();
    if (mode == "greeneye-first") install_greeneye();
    if (greeneye) install_front();
    if (mode == "emf-first") {
        install_emf();
        install_chat();
    } else {
        install_chat();
        install_emf();
    }
    check(kui::chat_log_install(), "kiln.ui's chat log links ChatLogAdd (the last link, as in the game)");
    if (mode == "front-last") install_front();
    if (mode == "greeneye") install_greeneye();
    const bool front = mode == "front" || mode == "front-last" || greeneye;
    const std::string want_order = std::string(greeneye ? "greeneye:gtest,kiln/probe," : front ? "emfmod/ChatLogAdd," : "") +
                                   "chat/ChatLogAdd,emf/ChatLogAdd,kiln.ui/chat log (ChatLogAdd)";
    check(order_labels() == want_order,
          greeneye ? "chain on ChatLogAdd: the Greeneye mod's own link first, then the Kiln links in their order (kiln.ui's chat "
                     "log last)"
                   : "chain on ChatLogAdd: kiln.chat's link, then kiln-emf's (after kiln.chat), then kiln.ui's chat log",
          order_labels());
    if (greeneye) {
        // nobody's jump is over Kiln's detour, and Kiln did not find another module's hook when it hooked the function
        chain::check_foreign();
        check(chain::stats().foreign_over == 0, "no other module hooked over Kiln's detour", std::to_string(chain::stats().foreign_over));
        check(chain::stats().foreign_before == 0, "no other module's hook was on the function when Kiln hooked it",
              std::to_string(chain::stats().foreign_before));
    }

    const auto* chat = static_cast<const KilnChatApi*>(g_chat_table);
    KilnHandle sub = 0;
    check(chat && chat->subscribe(5, &on_chat, nullptr, &sub) == KILN_OK, "a mod subscribes to players' lines");
    KilnChatStatus st{};
    st.size = sizeof st;
    check(chat->status(&st) == KILN_OK && st.receive_hooked == 1 && st.subscribers == 1, "kiln.chat reports receive hooked");
    check(g_pre != nullptr, "kiln.chat subscribed to Pre");
    const bool foreign = mode == "foreign" || mode == "foreign-bare";
    if (foreign)
        check(install_foreign(add, mode == "foreign"), "another module's detour goes over the function's entry, after Kiln's chain");
    if (mode == "foreign-bare") {  // its code has no unwind data: the stack walk stops there, so the line is NOT held back
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("hello there"), 0, 0x41);
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("hello again"), 0, 0x41);
        const size_t untraced = count_log("I chat: ", "could not be traced");
        check(*g_foreign_hits == 2 && inbox_size() == 2 && g_heard.empty() && untraced == 1,
              "no unwind data behind the foreign code: nothing is guessed, the lines go to the game as before; logged once",
              "inbox " + std::to_string(inbox_size()) + ", logged " + std::to_string(untraced));
        game_client_receive(g_sys, "from the server");
        const auto kept = chat_log_texts();
        check(*g_foreign_hits == 3 && inbox_size() == 3 && kept.empty() && count_log("I ui: chat log: ", "no game call") == 1,
              "kiln.ui's chat log does not guess either: the client's line is not kept, one kiln.log line says why",
              std::to_string(kept.size()) + " kept");
        std::printf("%d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }

    // ---- 1. a player's line through the receive loop is held back, handed to the mod, then added ----
    const uintptr_t r1 = game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("hello there"), 0, 0x41);
    check(r1 == 1000, "the receive loop got its success result", std::to_string(r1));
    if (foreign)
        check(g_foreign_hits && *g_foreign_hits == 1, "the foreign detour ran for it (caller() is its code, not the game's)");
    check(inbox_size() == 0 && g_heard.empty(),
          "player line held back: kiln.chat saw the receive loop as the caller (caller(), not _ReturnAddress())",
          "inbox " + std::to_string(inbox_size()));
    g_pre(nullptr, nullptr);
    check(g_heard.size() == 1 && g_heard[0] == "hello there", "the subscriber got the line in Pre");
    check(inbox_size() == 1 && inbox_text(0) == "hello there",
          "not consumed: added back through the rest of the chain and the game's function");
    {
        std::lock_guard lock(g_game_mutex);
        check(!g_inbox.empty() && g_inbox[0].sys == g_sys && g_inbox[0].handle == 0x41 && g_inbox[0].account == 4242,
              "the game's function got the original arguments (system, connection, account)");
    }

    // ---- 2. other call sites are never held back ----
    const int mod_calls = greeneye_mod::calls.load();
    game_chat_notice(g_sys, "Bob joined.", 4);
    game_chat_notice(g_sys, "typed somewhere else", 0);
    check(inbox_size() == 3 && inbox_text(1) == "Bob joined." && inbox_text(2) == "typed somewhere else" && g_heard.size() == 1,
          "notices and type-0 lines from other call sites pass straight through");
    if (greeneye)
        check(greeneye_mod::calls.load() == mod_calls + 2 && inbox_size() == 3,
              "the Greeneye detour ran once per call and each notice reached the game once",
              std::to_string(greeneye_mod::calls.load() - mod_calls));

    // ---- 3. a subscriber consumes a line ----
    game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("please swallow this"), 0, 0x41);
    g_pre(nullptr, nullptr);
    check(g_heard.size() == 2 && inbox_size() == 3, "a consumed line never reaches the game's chat");

    // ---- 4. kiln-emf's client hooks work in the same chain ----
    game_client_flush(g_client_storage);
    check(g_flushes.load() == 1, "ClientOutboxFlush: the game's function still ran through the link");
    const std::string marked = "#!emf1 M 1 test/x@1 0/1 t hi";
    game_chat_notice(g_sys, marked.c_str(), 0);
    check(kemf::g_marked_taken.load() == 1 && inbox_size() == 3,
          "an EMF-marked line (another call site) is taken by kiln-emf's link after kiln.chat's",
          "taken " + std::to_string(kemf::g_marked_taken.load()) + ", inbox " + std::to_string(inbox_size()) +
              ", is_marked " + std::to_string(emf::core::net::is_marked(marked)));
    game_chat_notice(g_sys, "plain line", 0);
    check(kemf::g_marked_taken.load() == 1 && inbox_size() == 4 && inbox_text(3) == "plain line",
          "an ordinary line passes kiln-emf's link into the game");

    // ---- 5. a marked line a player typed: held back by kiln.chat, then taken by kiln-emf in Pre's redelivery ----
    game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>(marked.c_str()), 0, 0x41);
    check(inbox_size() == 4 && kemf::g_marked_taken.load() == 1, "typed marked line held back first");
    g_pre(nullptr, nullptr);
    check(g_heard.size() == 3 && kemf::g_marked_taken.load() == 2 && inbox_size() == 4,
          "redelivery goes through the rest of the chain: kiln-emf's link takes it");

    // ---- 5b. another mod's server line (inbox 73): its own call site, typed or notice, a "/" line, one player's
    // connection, a word the subscriber would consume: added at once, never held back, never shown to subscribers ----
    {
        const size_t inbox_before = inbox_size(), heard_before = g_heard.size();
        game_chat_notice(g_sys, "/cm swallow: this server runs Creative Mode", 0);
        game_chat_notice(g_sys, "/cm swallow: answered", 4);
        const bool at_once = inbox_size() == inbox_before + 2 &&
                             inbox_text(inbox_before) == "/cm swallow: this server runs Creative Mode" &&
                             inbox_text(inbox_before + 1) == "/cm swallow: answered";
        g_pre(nullptr, nullptr);
        check(at_once && inbox_size() == inbox_before + 2 && g_heard.size() == heard_before,
              "a mod's own '/' lines from another call site reach the game at once, untouched, and no subscriber sees them",
              "inbox +" + std::to_string(inbox_size() - inbox_before) + ", heard +" + std::to_string(g_heard.size() - heard_before));
    }

    // ---- 5c. kiln.ui's chat log keeps the lines of the client's receive call, and only those ----
    {
        const size_t inbox_before = inbox_size(), heard_before = g_heard.size();
        const uintptr_t rc = game_client_receive(g_sys, "Ann: from the server");
        const auto kept = chat_log_texts();
        std::string all;
        for (const auto& t : kept) all += (all.empty() ? "" : " | ") + t;
        check(rc == 3000 && inbox_size() == inbox_before + 1 && inbox_text(inbox_before) == "Ann: from the server" &&
                  g_heard.size() == heard_before,
              "the client's receive line reaches the game's chat at once (kiln.chat does not hold it back)");
        check(kept.size() == 1 && kept[0] == "Ann: from the server",
              "kiln.ui's chat log keeps the client's receive line, not the receive loop's or other call sites' lines",
              all.empty() ? "nothing kept" : all);
    }

    // ---- 6. threads: caller() is per thread ----
    {
        const size_t inbox_before = inbox_size(), heard_before = g_heard.size();
        std::atomic<int> notices{0};
        std::vector<std::thread> th;
        for (int t = 0; t < 4; ++t)
            th.emplace_back([&, t] {
                char text[64];
                for (int i = 0; i < 50; ++i) {
                    std::snprintf(text, sizeof text, "T%d line %d", t, i);
                    game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>(text), 0, 0x41);
                    game_chat_notice(g_sys, "other site", 0);
                    ++notices;
                }
            });
        for (auto& x : th) x.join();
        size_t typed_in_inbox = 0;
        {
            std::lock_guard lock(g_game_mutex);
            for (size_t i = inbox_before; i < g_inbox.size(); ++i) typed_in_inbox += g_inbox[i].text[0] == 'T';
        }
        check(inbox_size() == inbox_before + static_cast<size_t>(notices.load()) && typed_in_inbox == 0,
              "4 threads x 50: every receive-loop line held back, every other-site line added at once",
              "inbox +" + std::to_string(inbox_size() - inbox_before) + " (want +" + std::to_string(notices.load()) +
                  "), typed lines already added: " + std::to_string(typed_in_inbox));
        g_pre(nullptr, nullptr);
        check(g_heard.size() == heard_before + 200 && inbox_size() == inbox_before + static_cast<size_t>(notices.load()) + 200,
              "all 200 held lines were delivered and added", "heard +" + std::to_string(g_heard.size() - heard_before));
    }
    // ---- 7. pass-through: a slash line naming no Kiln command (another loader's, an EMF Lua or native mod's) ----
    // Kiln.Chat's default (0.2.0-dev.29.17): its subscriber does not consume it, so the line reaches the game exactly as
    // an unhooked line would: the same bytes and arguments (time included), in the same Pre, so the same frame's send
    // step sends it; the links after kiln.chat's get it once, a link in front saw only the game's own call.
    const std::string slash_text = "/lua print('hi')";
    {
        const size_t inbox_before = inbox_size(), heard_before = g_heard.size();
        g_gs_storage[0x40] = 7;  // the stand-in game's time for this line
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>(slash_text.c_str()), 0, 0x41);
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("/kt-known 1 2"), 0, 0x41);
        check(inbox_size() == inbox_before && g_heard.size() == heard_before, "both slash lines held back for the subscriber");
        g_pre(nullptr, nullptr);  // ONE Pre: no second pass needed
        Line got{}, want{0, slash_text, g_sys, 0x41, 4242, 3, 5, 0x5EC0DE07ull, 1};
        {
            std::lock_guard lock(g_game_mutex);
            if (g_inbox.size() == inbox_before + 1) got = g_inbox.back();
        }
        check(g_heard.size() == heard_before + 2 && inbox_size() == inbox_before + 1 && got == want,
              "an unknown slash line, not consumed, is added back in the same Pre with the original text and arguments "
              "(type, tags, connection, account, the game's time); a known command is consumed",
              "inbox +" + std::to_string(inbox_size() - inbox_before) + ", text '" + got.text + "', tags " +
                  std::to_string(got.tag1) + "/" + std::to_string(got.tag2) + ", time " + std::to_string(got.time) + "/" +
                  std::to_string(got.has_time));
        g_pre(nullptr, nullptr);
        check(inbox_size() == inbox_before + 1, "nothing is added a step later");

        // the same line with nobody subscribed (an unhooked line): what the game gets is identical
        check(chat->unsubscribe(sub) == KILN_OK, "the mod unsubscribes");
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>(slash_text.c_str()), 0, 0x41);
        Line direct{};
        {
            std::lock_guard lock(g_game_mutex);
            if (g_inbox.size() == inbox_before + 2) direct = g_inbox.back();
        }
        check(inbox_size() == inbox_before + 2 && direct == got,
              "unhooked, the receive loop adds the same line with the same arguments: pass-through is indistinguishable",
              "inbox +" + std::to_string(inbox_size() - inbox_before));
        if (front) {
            std::lock_guard lock(g_caller_mutex);
            const auto n = std::count(g_front_texts.begin(), g_front_texts.end(), slash_text);
            check(n == 2, "the mod link in front saw the line once per typing (the game's call), not again on the add-back",
                  std::to_string(n));
        }
    }

    // ---- bugs-1206: the core revokes a subscriber's owner: it hears no more lines, its later subscribe is refused ----
    {
        static int revoked_heard = 0;
        const KilnChatReceiveFn counted = [](const KilnChatMessage*, void*) -> bool { return ++revoked_heard, false; };
        chat->unsubscribe(sub);  // owner 5's subscriber, if still there (NOT_FOUND otherwise)
        KilnHandle s6 = 0, again = 0;
        check(g_retiring && chat->subscribe(6, counted, nullptr, &s6) == KILN_OK, "kiln.chat observes owner retirement");
        g_retiring(6, nullptr);
        game_chat_receive(g_gs_storage, reinterpret_cast<uintptr_t>("after the revoke"), 0, 0x41);
        g_pre(nullptr, nullptr);
        check(revoked_heard == 0, "a revoked owner's subscriber hears no line", std::to_string(revoked_heard));
        check(chat->subscribe(6, counted, nullptr, &again) == KILN_ERR_REVOKED && chat->unsubscribe(s6) == KILN_ERR_NOT_FOUND,
              "a revoked owner's subscribe is refused (KILN_ERR_REVOKED), its old handle is gone");
    }

    if (front) check(g_front_calls.load() > 0, "the mod link in front saw the calls");
    if (front) {
        std::lock_guard lock(g_caller_mutex);
        check(!g_front_callers.empty() && g_front_callers[0] == receive_site + 5,
              "the mod link in front read the receive loop's call site from caller() too");
    }
    if (front)
        for (uintptr_t c : g_front_callers) std::printf("  front caller %p (receive site+5 = %p)\n", reinterpret_cast<void*>(c), reinterpret_cast<void*>(receive_site + 5));

    // ---- log ----
    {
        std::lock_guard lock(g_api_mutex);
        bool on = false, bad = false;
        for (const auto& l : g_kiln_log) {
            if (l.find("chat: hooks on ChatReceive") != std::string::npos) on = true;
            if (l[0] == 'E') bad = true, std::printf("  unexpected kiln.log: %s\n", l.c_str());
        }
        check(on, "kiln.chat logged its hooks line");
        if (foreign) {
            size_t noted = 0;
            for (const auto& l : g_kiln_log) noted += l.rfind("I chat: ", 0) == 0 && l.find("another module's code") != std::string::npos;
            check(noted == 1, "kiln.chat says once that another module's code stands between it and the game's call",
                  std::to_string(noted));
        }
        check(!bad, "no error lines");
    }
    {
        std::lock_guard lock(g_log_mutex);
        for (const auto& l : g_lines) std::printf("  log: %s\n", l.c_str());
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    std::puts(g_fail ? "FAILED" : "all passed");
    std::fflush(stdout);
    return g_fail ? 1 : 0;
}
