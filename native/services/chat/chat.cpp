// SPDX-License-Identifier: MIT
// gate: binder chat (kiln.chat: chat[world].send/say/inject, actions of the Gate)
// kiln.chat: players' chat lines in, server lines out (docs/re/chat.md).
//
// Game side:
//  - The GameServer frame (one function, the tick thread) runs, in order: the receive loop ChatReceive(GameServer)
//    -> ... -> the server world's sim step (Kiln Pre/Post) -> weather -> the chat send step. The receive loop adds a
//    player's typed line to the ChatMessagesSystem inbox with ChatLogAdd(result, sys, type, text, tag1, tag2,
//    connectionHandle, accountHash, time); the send step sends every inbox line to each player reader whose bit in
//    the line's mask is clear.
//  - Kiln hooks ChatLogAdd (a kiln.hooks v2 raw link) and recognises the receive loop's call by the return address of
//    the game call that entered it, from caller(): other links on the same function (kiln-emf's, an EMF mod's)
//    cannot disturb it, and a module's own inline hook over the entry that calls its trampoline (Radiance's) is
//    looked behind on the stack (from_receive_loop). While someone subscribed, such a line is held back (the hook
//    reports success without adding it) and delivered in the next Pre, which runs in the same server frame before the send step. Unless a subscriber
//    consumes it, Kiln then adds it with the original arguments, the time included (through the rest of the chain and
//    then the game's function), so it reaches everyone exactly as it would have. This is also how a slash line naming no
//    Kiln command goes on (Kiln.Chat's default since 0.2.0-dev.29.17): Kiln.Chat does not consume it, so the game and
//    the links after this one get it unchanged, in the same frame's send step. Whether a line is a Kiln command is
//    managed state (registered names, handlers' cancels and rewrites), so the line is held and decided in Pre rather
//    than in the game's receive loop.
//  - Server lines: ChatLogAdd with the recipient's connection handle and account (a line with no speaker is sent
//    but not shown by clients), then the line is marked as already sent (the game's own MarkSent) for every other
//    reader, so only the recipient gets it. They are notices (type 4, no loca tag): the client's chat shows such a
//    line as its text alone, in the style of its own "Player X joined." notices, without a speaker's name (client
//    26430625, the chat line renderer 0xb72890: type 4 with tag1 0 draws the line's text). Typed lines are type 0
//    and show as "<speaker>: <text>".
//  - Connection records (ServerPlayers, GameServer+0x1E0, 16 x 0x148 B): +0 handle (index = handle & 0x3F),
//    +4 peer handle (reader = peer & 0x7F), +0xA state, +0x10 permission bits, +0x18 player entity, +0x20 name
//    {ptr, len}, +0x48 account hash. The GameServer pointer comes from the ChatReceive hook (every frame).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../../core/src/gate_actions.h"

#include "kiln_api.h"
#include "kiln_call_site.hpp"
#include "kiln_hook.hpp"
#include "services/kiln_chat.h"
#include "../owner_retire.h"

namespace {

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
uintptr_t g_base = 0;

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
static_assert(sizeof(ChatResult) == 8 && sizeof(StrView) == 16 && sizeof(OptTime) == 16);

using MarkSentFn = void(__fastcall*)(void* sys, void* node, uint32_t reader, uint32_t size);

struct SysOffsets {
    int64_t max_text = 0x400, inbox_tail = -1, inbox_count = -1, r_active = -1, r_gen = -1, r_pending = -1,
            r_stride = -1, readers = -1, n_len = -1, n_handle = -1, n_account = -1, n_mask = -1, n_text = -1,
            n_tag2 = -1;  // optional (chat/node.tag2): last_line reports a line's tag2
} C;
struct PlayerOffsets {
    int64_t gs_chat = -1, gs_players = -1, stride = -1, size = -1, peer = -1, perms = -1, name = -1, entity = -1,
            account = -1, state = -1;
} P;

kiln::RawHook g_add_hook, g_recv_hook;  // links of the kiln.hooks v2 chains on ChatLogAdd and ChatReceive
MarkSentFn g_mark_sent = nullptr;
uintptr_t g_receive_ret = 0;  // return address of the receive loop's ChatLogAdd call
uintptr_t g_add_target = 0;   // ChatLogAdd itself: the game's call is the E8 that targets it
bool g_can_receive = false, g_can_send = false, g_can_players = false;
std::atomic<uint8_t*> g_gs{nullptr};
bool g_logged_ready = false;

struct Pending {
    uint8_t type;
    bool injected;
    uint32_t tag1, tag2, handle;
    uint64_t account;
    std::string text;
    OptTime time{};         // the receive loop's time argument, copied: the line is added back with it
    bool has_time = true;   // false: the receive loop passed no time pointer (added back with none either)
};
std::mutex g_queue_mutex;
std::vector<Pending> g_queue;
constexpr size_t kMaxQueue = 256;

struct Sub {
    KilnHandle handle;
    KilnOwner owner;
    KilnChatReceiveFn fn;
    void* user;
    std::atomic<bool> live{true};
};
std::mutex g_subs_mutex;
std::vector<std::shared_ptr<Sub>> g_subs;
std::atomic<uint32_t> g_sub_count{0};
uint64_t g_next_handle = 0x4348415400000001ull;  // "CHAT"

std::atomic<uint64_t> g_received{0}, g_consumed{0}, g_sent{0}, g_ids{0};

void logf(int32_t level, const char* fmt, ...) {
    char buf[1536];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}

template <typename T>
T& at(uint8_t* p, int64_t off) {
    return *reinterpret_cast<T*>(p + off);
}

// ---- guarded helpers (no C++ objects with destructors, as __try requires) ----
bool guarded_copy(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guarded_sub(KilnChatReceiveFn fn, const KilnChatMessage* m, void* user, bool* consume, unsigned long* code) {
    __try {
        *consume = fn(m, user);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guarded_add(ChatResult* r, uint8_t* sys, uint8_t type, const StrView* v, uint32_t tag1, uint32_t tag2,
                 uint32_t handle, uint64_t account, const OptTime* t) {
    __try {
        g_add_hook.call<ChatResult*>(r, sys, type, v, tag1, tag2, handle, account, t);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guarded_mark(uint8_t* sys, uint8_t* node, uint32_t reader, uint32_t size) {
    __try {
        g_mark_sent(sys, node, reader, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint8_t* chat_sys() {
    uint8_t* gs = g_gs.load(std::memory_order_relaxed);
    if (!gs || P.gs_chat < 0) return nullptr;
    uint8_t* sys = nullptr;
    if (!guarded_copy(&sys, gs + P.gs_chat, sizeof sys)) return nullptr;
    return sys;
}

// Cuts UTF-8 text to `max` bytes at a character boundary.
size_t clip_utf8(const char* s, size_t n, size_t max) {
    if (n <= max) return n;
    size_t k = max;
    while (k > 0 && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80) --k;
    return k;
}

// ---- connection records ----
uint32_t record_count() {
    if (!g_can_players || P.stride <= 0) return 0;
    return static_cast<uint32_t>(std::min<int64_t>(P.size / P.stride, 64));
}

bool read_record(uint8_t* gs, uint32_t index, KilnChatPlayer* out) {
    uint8_t rec[0x60];
    const int64_t need = std::max({P.peer + 4, P.perms + 1, P.entity + 4, P.name + 16, P.account + 8, P.state + 1,
                                   int64_t{4}});
    if (need > static_cast<int64_t>(sizeof rec)) return false;
    if (!guarded_copy(rec, gs + P.gs_players + static_cast<int64_t>(index) * P.stride, static_cast<size_t>(need)))
        return false;
    const uint32_t handle = at<uint32_t>(rec, 0);
    if (handle == 0 || (handle & 0x3F) != index) return false;
    KilnChatPlayer p{};
    p.size = sizeof p;
    p.connection = handle;
    p.reader = at<uint32_t>(rec, P.peer) & 0x7F;
    p.permissions = at<uint8_t>(rec, P.perms);
    p.entity = at<uint32_t>(rec, P.entity);
    if (p.entity > 1023) p.entity = 0;
    p.account = at<uint64_t>(rec, P.account);
    p.state = at<uint8_t>(rec, P.state);
    const char* name = at<const char*>(rec, P.name);
    uint64_t len = at<uint64_t>(rec, P.name + 8);
    if (name && len) {
        const size_t n = clip_utf8(name, static_cast<size_t>(std::min<uint64_t>(len, 63)), 63);
        if (!guarded_copy(p.name, name, n)) p.name[0] = 0;
        else p.name[n] = 0;
    }
    *out = p;
    return true;
}

uint32_t collect_players(KilnChatPlayer* out, uint32_t capacity) {
    uint8_t* gs = g_gs.load(std::memory_order_relaxed);
    if (!gs) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0, count = record_count(); i < count; ++i) {
        KilnChatPlayer p{};
        if (!read_record(gs, i, &p)) continue;
        if (out && n < capacity) out[n] = p;
        ++n;
    }
    return n;
}

bool find_by(uint32_t handle, KilnEntity entity, KilnChatPlayer* out) {
    KilnChatPlayer all[64];
    const uint32_t n = std::min<uint32_t>(collect_players(all, 64), 64);
    for (uint32_t i = 0; i < n; ++i) {
        if ((handle && all[i].connection == handle) || (entity && all[i].entity == entity)) {
            *out = all[i];
            return true;
        }
    }
    return false;
}

// ---- adding lines ----
// The game's chat line types Kiln writes: a player's typed line ("<speaker>: <text>"), and a notice with no loca tag
// (its text alone, as the game's join and leave notices).
constexpr uint8_t kLineTyped = 0, kLineNotice = 4;

// Adds a line of `type` spoken by (handle, account), with tag2 (0 for every line but a Kiln rich line's: tag1 stays 0, so
// the client's renderer never reads tag2). only_reader >= 0 narrows it to that reader.
// Returns false when the game refused it; *addressed = the target reader will be sent the line.
bool add_line(uint8_t* sys, uint8_t type, uint32_t handle, uint64_t account, const char* text, size_t len, int only_reader,
              bool* addressed, uint32_t tag2 = 0) {
    *addressed = false;
    ChatResult r{};
    StrView v{text, len};
    OptTime none{};
    if (!guarded_add(&r, sys, type, &v, 0, tag2, handle, account, &none) || r.code != 0) {
        logf(KILN_LOG_WARN, "chat: ChatLogAdd refused a line (code %u)", r.code);
        return false;
    }
    g_sent.fetch_add(1);
    uint8_t* node = nullptr;
    if (!guarded_copy(&node, sys + C.inbox_tail, sizeof node) || !node) return true;
    if (at<uint32_t>(node, C.n_handle) != handle || at<uint32_t>(node, C.n_len) != len) {
        logf(KILN_LOG_WARN, "chat: newest inbox line is not the one just added; not narrowed");
        return true;
    }
    if (only_reader < 0) {
        *addressed = true;
        return true;
    }
    // ChatLogAdd added this size to every active reader's pending count; MarkSent takes it off again.
    uint32_t size = static_cast<uint32_t>(len) + 0x17;
    if (size & 3) size = (size & ~3u) + 4;
    const uint32_t readers = static_cast<uint32_t>(std::min<int64_t>(C.readers, 32));
    for (uint32_t i = 0; i < readers; ++i) {
        if (static_cast<int>(i) == only_reader) continue;
        if (at<uint32_t>(node, C.n_mask) & (1u << i)) continue;  // inactive reader or already done
        guarded_mark(sys, node, i, size);
    }
    *addressed = only_reader < 32 && !(at<uint32_t>(node, C.n_mask) & (1u << only_reader));
    return true;
}

// ---- hooks ----
bool enqueue(uint8_t type, const char* text, size_t len, uint32_t tag1, uint32_t tag2, uint32_t handle,
             uint64_t account, bool injected, const OptTime* time) {
    Pending p{type, injected, tag1, tag2, handle, account, std::string()};
    p.text.resize(len);
    if (len && !guarded_copy(p.text.data(), text, len)) return false;
    if (!injected) {
        p.has_time = time != nullptr;
        if (time && !guarded_copy(&p.time, time, sizeof p.time)) return false;
    }
    std::lock_guard lock(g_queue_mutex);
    if (g_queue.size() >= kMaxQueue) return false;
    g_queue.push_back(std::move(p));
    return true;
}

// Is this ChatLogAdd call the receive loop's? caller() is the return address of the call that entered the function, right
// whatever Kiln link runs before this one (kiln-emf's, an EMF mod's). Another module's detour over the function's entry
// that CALLS its trampoline (Radiance's hook on ChatLogAdd, in a player's state/hooks.json) makes it that module's address:
// then the game's call is looked for behind that code on this thread's stack (kiln_call_site.hpp: unwind data on every
// frame in between, and the exe file's bytes there a direct call of ChatLogAdd), never guessed. Read it before calling the
// original or any other hooked function. Each module is named in kiln.log once.
bool from_receive_loop() {
    const uintptr_t ret = g_add_hook.caller();
    if (ret == g_receive_ret) return true;
    const auto* h = kiln::hooks_v2(g_api);
    const bool readable = h && h->header.size >= offsetof(KilnHooksApi, read_original) + sizeof(h->read_original) && h->read_original;
    const uintptr_t site = kiln::game_call_of(ret, g_add_target, [&](uintptr_t at, void* out, size_t n) {
        return readable && h->read_original(at, out, n) == KILN_OK;
    });
    if (site == ret) return false;  // the game's own call: not the receive loop's
    char name[64];
    kiln::module_name(ret, name, sizeof name);
    static std::mutex m;
    static std::vector<std::string> noted;
    bool first = false;
    {
        std::lock_guard lock(m);
        const std::string key = std::string(name) + (site ? "|g" : "|-");
        if (noted.size() < 16 && std::find(noted.begin(), noted.end(), key) == noted.end()) noted.push_back(key), first = true;
    }
    if (first && site)
        logf(KILN_LOG_INFO, "chat: ChatLogAdd is entered through another module's code (%s): the game's call at rva 0x%llx "
             "is found behind it on the stack", name, static_cast<unsigned long long>(site - g_base));
    else if (first)
        logf(KILN_LOG_INFO, "chat: ChatLogAdd is called from %s, and the game's call behind it could not be traced: a line "
             "that arrives this way is not held back for Kiln.Chat", name);
    return site == g_receive_ret;
}

ChatResult* __fastcall hk_chat_log_add(ChatResult* out, uint8_t* sys, uint8_t type, const StrView* text, uint32_t tag1,
                                       uint32_t tag2, uint32_t handle, uint64_t account, const OptTime* time) {
    if (g_receive_ret && type == 0 && g_sub_count.load(std::memory_order_relaxed) > 0 && text && text->data &&
        text->size > 0 && text->size <= static_cast<uint64_t>(C.max_text) && from_receive_loop()) {
        if (enqueue(type, text->data, static_cast<size_t>(text->size), tag1, tag2, handle, account, false, time)) {
            out->code = 0;  // what ChatLogAdd returns on success; the caller does not look at it anyway
            out->value = 0;
            return out;
        }
    }
    return g_add_hook.call<ChatResult*>(out, sys, type, text, tag1, tag2, handle, account, time);
}

uintptr_t __fastcall hk_chat_receive(uint8_t* gs, uintptr_t a, uintptr_t b, uintptr_t c) {
    if (g_gs.load(std::memory_order_relaxed) != gs) {
        g_gs.store(gs);
        logf(KILN_LOG_INFO, "chat: GameServer at %p", static_cast<void*>(gs));
    }
    return g_recv_hook.call<uintptr_t>(gs, a, b, c);
}

// ---- delivery (tick thread, Pre) ----
void deliver(Pending& p) {
    g_received.fetch_add(1);
    KilnChatMessage m{};
    m.size = sizeof m;
    m.type = p.type;
    m.id = g_ids.fetch_add(1) + 1;
    m.text = KilnStr{p.text.data(), p.text.size()};
    if (!find_by(p.handle, 0, &m.sender)) {
        m.sender = KilnChatPlayer{};
        m.sender.size = sizeof m.sender;
        m.sender.connection = p.handle;
        m.sender.account = p.account;
    }
    if (p.injected && !p.account) p.account = m.sender.account;

    std::vector<std::shared_ptr<Sub>> subs;
    {
        std::lock_guard lock(g_subs_mutex);
        subs = g_subs;
    }
    bool consume = false;
    for (auto& s : subs) {
        if (!s->live.load()) continue;
        bool c = false;
        unsigned long code = 0;
        if (!guarded_sub(s->fn, &m, s->user, &c, &code)) {
            s->live.store(false);
            logf(KILN_LOG_ERROR, "chat: subscriber faulted (0x%08lx) and was removed", code);
            continue;
        }
        consume = consume || c;
    }
    const char* who = m.sender.name[0] ? m.sender.name : "?";
    if (consume) {
        g_consumed.fetch_add(1);
        logf(KILN_LOG_INFO, "chat: line #%llu from %s (entity %u, connection 0x%x) consumed: %.*s",
             static_cast<unsigned long long>(m.id), who, m.sender.entity, p.handle, static_cast<int>(p.text.size()),
             p.text.data());
        return;
    }
    uint8_t* sys = chat_sys();
    if (!sys) {
        logf(KILN_LOG_WARN, "chat: chat system unknown; line #%llu dropped", static_cast<unsigned long long>(m.id));
        return;
    }
    ChatResult r{};
    StrView v{p.text.data(), p.text.size()};
    const bool ok =
        guarded_add(&r, sys, p.type, &v, p.tag1, p.tag2, p.handle, p.account, p.has_time ? &p.time : nullptr) && r.code == 0;
    logf(KILN_LOG_DEBUG, "chat: line #%llu from %s (entity %u) %s: %.*s", static_cast<unsigned long long>(m.id), who,
         m.sender.entity, ok ? "passed on" : "REFUSED by the game", static_cast<int>(p.text.size()), p.text.data());
}

void KILN_CALL on_pre(const KilnTickInfo*, void*) {
    if (!g_logged_ready) {
        uint8_t* sys = chat_sys();
        if (sys) {
            g_logged_ready = true;
            uint32_t active = 0;
            for (int64_t i = 0; i < std::min<int64_t>(C.readers, 32); ++i)
                if (at<uint8_t>(sys, C.r_active + i * C.r_stride)) ++active;
            logf(KILN_LOG_INFO, "chat: chat system %p ready: inbox %llu lines, %u active readers, %u players connected",
                 static_cast<void*>(sys), static_cast<unsigned long long>(at<uint64_t>(sys, C.inbox_count)), active,
                 collect_players(nullptr, 0));
        }
    }
    std::vector<Pending> q;
    {
        std::lock_guard lock(g_queue_mutex);
        if (g_queue.empty()) return;
        q.swap(g_queue);
    }
    for (auto& p : q) deliver(p);
}

// ---- world sessions ----
// A game client hosts one server world after another: when the game closes the server world (or a new one starts
// without a close), the GameServer and the lines queued for it belong to the old world. ChatReceive gives the new
// GameServer at its first call.
void drop_world(const char* why) {
    size_t dropped = 0;
    {
        std::lock_guard lock(g_queue_mutex);
        dropped = g_queue.size();
        g_queue.clear();
    }
    g_gs.store(nullptr);
    g_logged_ready = false;
    logf(KILN_LOG_INFO, "chat: server world closed (%s); GameServer released, %zu queued line(s) dropped", why, dropped);
}

bool g_closed = false;  // tick thread: the last server world was closed with a STOPPING

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (ev->kind != KILN_WORLD_SERVER) return;
    if (ev->event == KILN_WORLD_STOPPING) {
        drop_world("the game is closing it");
        g_closed = true;
    } else if (ev->event == KILN_WORLD_STARTED) {
        if (ev->session > 1 && !g_closed) drop_world("a new server world started");
        g_closed = false;
    }
}

// ---- table ----
KilnResult KILN_CALL subscribe(KilnOwner owner, KilnChatReceiveFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_can_receive) return KILN_ERR_UNAVAILABLE;
    auto s = std::make_shared<Sub>();
    s->owner = owner;
    s->fn = fn;
    s->user = user;
    std::lock_guard lock(g_subs_mutex);
    // bugs-1206: under the list's lock, which the owner-retiring observer takes after its mark: a subscribe racing the
    // revoke is refused here, or listed before the observer takes the lock and removed by it
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;
    s->handle = g_next_handle++;
    g_subs.push_back(s);
    g_sub_count.store(static_cast<uint32_t>(g_subs.size()));
    if (out) *out = s->handle;
    return KILN_OK;
}

KilnResult KILN_CALL unsubscribe(KilnHandle handle) {
    std::lock_guard lock(g_subs_mutex);
    auto it = std::find_if(g_subs.begin(), g_subs.end(), [&](auto& s) { return s->handle == handle; });
    if (it == g_subs.end()) return KILN_ERR_NOT_FOUND;
    (*it)->live.store(false);
    g_subs.erase(it);
    g_sub_count.store(static_cast<uint32_t>(g_subs.size()));
    return KILN_OK;
}

// bugs-1206 (services/owner_retire.h): a revoked owner's subscribers go as on unsubscribe (any thread, the list's lock,
// never waits): a delivery that took its copy of the list before skips them (live), none after has them.
void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    std::lock_guard lock(g_subs_mutex);
    std::erase_if(g_subs, [&](const std::shared_ptr<Sub>& s) { return s->owner == owner && (s->live.store(false), true); });
    g_sub_count.store(static_cast<uint32_t>(g_subs.size()));
}

KilnResult KILN_CALL send_tagged(KilnEntity to, KilnStr text, uint32_t tag2, uint32_t* delivered) {
    if (delivered) *delivered = 0;
    if (!text.ptr || !text.len) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_can_send || !g_can_players) return KILN_ERR_UNAVAILABLE;
    uint8_t* sys = chat_sys();
    if (!sys) return KILN_ERR_UNAVAILABLE;
    const size_t len = clip_utf8(text.ptr, text.len, static_cast<size_t>(C.max_text));
    KilnChatPlayer all[64];
    const uint32_t n = std::min<uint32_t>(collect_players(all, 64), 64);
    uint32_t count = 0, matched = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (to && all[i].entity != to) continue;
        ++matched;
        bool addressed = false;
        if (add_line(sys, kLineNotice, all[i].connection, all[i].account, text.ptr, len, static_cast<int>(all[i].reader), &addressed,
                     tag2) &&
            addressed)
            ++count;
    }
    if (delivered) *delivered = count;
    if (to && !matched) return KILN_ERR_NOT_FOUND;
    logf(KILN_LOG_DEBUG, "chat: server line to %s: %u of %u players addressed (tag2 0x%x): %.*s", to ? "one player" : "all",
         count, matched, tag2, static_cast<int>(len), text.ptr);
    return KILN_OK;
}

KilnResult KILN_CALL send(KilnEntity to, KilnStr text, uint32_t* delivered) { return send_tagged(to, text, 0, delivered); }

KilnResult KILN_CALL say(KilnEntity speaker, KilnStr text, KilnEntity to) {
    if (!text.ptr || !text.len || !speaker) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_can_send || !g_can_players) return KILN_ERR_UNAVAILABLE;
    uint8_t* sys = chat_sys();
    if (!sys) return KILN_ERR_UNAVAILABLE;
    KilnChatPlayer s{}, t{};
    if (!find_by(0, speaker, &s)) return KILN_ERR_NOT_FOUND;
    if (to && !find_by(0, to, &t)) return KILN_ERR_NOT_FOUND;
    const size_t len = clip_utf8(text.ptr, text.len, static_cast<size_t>(C.max_text));
    bool addressed = false;
    if (!add_line(sys, kLineTyped, s.connection, s.account, text.ptr, len, to ? static_cast<int>(t.reader) : -1, &addressed))
        return KILN_ERR_INTERNAL;
    return KILN_OK;
}

KilnResult KILN_CALL players(KilnChatPlayer* out, uint32_t capacity, uint32_t* count) {
    if (!g_can_players) return KILN_ERR_UNAVAILABLE;
    const uint32_t n = collect_players(out, out ? capacity : 0);
    if (count) *count = n;
    return out && n > capacity ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnResult KILN_CALL find_player(KilnEntity entity, KilnChatPlayer* out) {
    if (!entity || !out) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_can_players) return KILN_ERR_UNAVAILABLE;
    return find_by(0, entity, out) ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL status(KilnChatStatus* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    KilnChatStatus s{};
    s.size = sizeof s;
    s.receive_hooked = g_can_receive ? 1 : 0;
    uint8_t* sys = chat_sys();
    s.send_ready = (g_can_send && sys) ? 1 : 0;
    s.players = collect_players(nullptr, 0);
    s.subscribers = g_sub_count.load();
    s.received = g_received.load();
    s.consumed = g_consumed.load();
    s.sent = g_sent.load();
    if (sys && C.inbox_count >= 0) guarded_copy(&s.inbox_count, sys + C.inbox_count, sizeof s.inbox_count);
    *out = s;
    return KILN_OK;
}

KilnResult KILN_CALL inject(uint32_t connection, KilnStr text) {
    if (!text.ptr || !text.len) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_can_send) return KILN_ERR_UNAVAILABLE;
    const size_t len = clip_utf8(text.ptr, text.len, static_cast<size_t>(C.max_text));
    return enqueue(0, text.ptr, len, 0, 0, connection, 0, true, nullptr) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL last_line(KilnChatLineInfo* info, char* text, size_t capacity) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_can_send) return KILN_ERR_UNAVAILABLE;
    uint8_t* sys = chat_sys();
    if (!sys) return KILN_ERR_UNAVAILABLE;
    uint8_t* node = nullptr;
    if (!guarded_copy(&node, sys + C.inbox_tail, sizeof node)) return KILN_ERR_INTERNAL;
    if (!node) return KILN_ERR_NOT_FOUND;
    KilnChatLineInfo li{};
    li.size = sizeof li;
    li.type = at<uint8_t>(node, 0);
    li.connection = at<uint32_t>(node, C.n_handle);
    li.account = at<uint64_t>(node, C.n_account);
    li.reader_mask = at<uint32_t>(node, C.n_mask);
    li.text_len = at<uint32_t>(node, C.n_len);
    li.tag2 = C.n_tag2 >= 0 ? at<uint32_t>(node, C.n_tag2) : 0;
    if (info) *info = li;
    if (text && capacity) {
        const size_t n = std::min<size_t>(li.text_len, capacity - 1);
        if (!guarded_copy(text, node + C.n_text, n)) return KILN_ERR_INTERNAL;
        text[n] = 0;
    }
    return KILN_OK;
}

// ---- the Gate (lane G10): chat lines are actions of the "chat" kind, owned and recorded (D4, decision 12: server) ----
// chat[world].send {text, to?}, chat[world].say {speaker, text, to?}, chat[world].inject {text, connection?}. A Gate
// action runs the call at the turn; the old members run at once as before and are recorded as noted calls (kiln.chat's
// own owner; the *_by members: the caller's).
enum : uint32_t { kChatSend = 0, kChatSay, kChatInject, kChatFields };
const KilnGateActionArg kSendArgs[] = {
    {{"text", 4}, KILN_GATE_ARG_STRING, KILN_GATE_ARG_REQUIRED, 1, 0, {nullptr, 0}, {"the line (cut to the game's length)", 35}},
    {{"to", 2}, KILN_GATE_ARG_KEY, 0, 1, 0, {nullptr, 0}, {"one player's entity (e:<id>); every player when left out", 56}},
};
const KilnGateActionArg kSayArgs[] = {
    {{"speaker", 7}, KILN_GATE_ARG_KEY, KILN_GATE_ARG_REQUIRED, 1, 0, {nullptr, 0}, {"the speaking player's entity", 28}},
    {{"text", 4}, KILN_GATE_ARG_STRING, KILN_GATE_ARG_REQUIRED, 1, 0, {nullptr, 0}, {nullptr, 0}},
    {{"to", 2}, KILN_GATE_ARG_KEY, 0, 1, 0, {nullptr, 0}, {"one player; everyone when left out", 34}},
};
const KilnGateActionArg kInjectArgs[] = {
    {{"text", 4}, KILN_GATE_ARG_STRING, KILN_GATE_ARG_REQUIRED, 1, 0, {nullptr, 0}, {nullptr, 0}},
    {{"connection", 10}, KILN_GATE_ARG_INT, 0, 0, 4294967295.0, {nullptr, 0}, {"the sender's connection handle (0: nobody)", 42}},
};
const KilnGateActionDesc kChatActions[] = {
    {sizeof(KilnGateActionDesc), kChatSend, {"send", 4}, {"A server line to one player or to every connected player", 56},
     {R"({"delivered":"int"})", 19}, kSendArgs, 2, KILN_GATE_ACTION_F_RECEIPT},
    {sizeof(KilnGateActionDesc), kChatSay, {"say", 3}, {"A line spoken by a player, shown to everyone or to one player", 61}, {nullptr, 0},
     kSayArgs, 3, 0},
    {sizeof(KilnGateActionDesc), kChatInject, {"inject", 6}, {"A line queued as if a player had typed it (tests, tools)", 56},
     {nullptr, 0}, kInjectArgs, 2, 0},
};
KilnGateFieldDesc chat_field(const char* name) {
    KilnGateFieldDesc d{};
    d.name = KilnStr{name, std::strlen(name)};
    d.type = KILN_REGISTRY_TYPE_INT;
    d.applies = KILN_REGISTRY_APPLIES_NOW;
    d.flags = KILN_GATE_F_ACTION;
    d.save = KILN_GATE_SAVE_SESSION;
    d.min = 1, d.max = 0;
    return d;
}
const KilnGateFieldDesc kChatFieldDescs[] = {chat_field("send"), chat_field("say"), chat_field("inject")};
kiln::gate::actions::Table g_chat_actions{kChatActions, 3};
KilnGateKindDesc g_chat_kind{};

KilnEntity key_entity(const std::string& text) {
    unsigned long long a = 0;
    return std::sscanf(text.c_str(), "e:%llu", &a) == 1 && a <= 0xffffffffull ? static_cast<KilnEntity>(a) : 0;
}
std::string args_text(const char* name, std::string_view text, const char* extra_name, uint64_t extra) {
    nlohmann::json j;
    j[name] = std::string(text);
    if (extra_name && extra) j[extra_name] = extra_name[0] == 'c' ? nlohmann::json(extra) : nlohmann::json("e:" + std::to_string(extra));
    return j.dump();
}
void noted(KilnOwner owner, uint32_t action, std::string_view args, std::string_view receipt, std::string_view source,
           KilnResult rc) {
    const KilnGateKey world{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0};
    g_chat_actions.noted(owner ? owner : g_owner, action, world, 0, args, receipt, source,
                         rc == KILN_OK ? KILN_GATE_APPLIED : KILN_GATE_REFUSED,
                         rc == KILN_OK ? std::string_view() : std::string_view("gate:refused: kiln.chat refused the line"));
}

KilnResult KILN_CALL send_by(KilnOwner owner, KilnEntity to, KilnStr text, uint32_t* delivered) {
    uint32_t n = 0;
    const KilnResult rc = send(to, text, &n);
    if (delivered) *delivered = n;
    if (text.ptr) noted(owner, kChatSend, args_text("text", std::string_view(text.ptr, text.len), "to", to),
                        "{\"delivered\":" + std::to_string(n) + "}", "Chat.Send", rc);
    return rc;
}
KilnResult KILN_CALL say_by(KilnOwner owner, KilnEntity speaker, KilnStr text, KilnEntity to) {
    const KilnResult rc = say(speaker, text, to);
    if (text.ptr) noted(owner, kChatSay, args_text("text", std::string_view(text.ptr, text.len), "to", to), {}, "Chat.Say", rc);
    return rc;
}
// a rich line's plain notice (Kiln.Chat): recorded as a send of its owner, with its tag2
KilnResult KILN_CALL send_tagged_by(KilnOwner owner, KilnEntity to, KilnStr text, uint32_t tag2, uint32_t* delivered) {
    uint32_t n = 0;
    const KilnResult rc = send_tagged(to, text, tag2, &n);
    if (delivered) *delivered = n;
    if (text.ptr) noted(owner, kChatSend, args_text("text", std::string_view(text.ptr, text.len), "to", to),
                        "{\"delivered\":" + std::to_string(n) + "}", "Chat.Send", rc);
    return rc;
}
KilnResult KILN_CALL inject_by(KilnOwner owner, uint32_t connection, KilnStr text) {
    const KilnResult rc = inject(connection, text);
    if (text.ptr)
        noted(owner, kChatInject, args_text("text", std::string_view(text.ptr, text.len), "connection", connection), {}, "Chat.Inject", rc);
    return rc;
}
// the old members: recorded for kiln.chat itself
KilnResult KILN_CALL send_old(KilnEntity to, KilnStr text, uint32_t* delivered) { return send_by(0, to, text, delivered); }
KilnResult KILN_CALL say_old(KilnEntity speaker, KilnStr text, KilnEntity to) { return say_by(0, speaker, text, to); }
KilnResult KILN_CALL inject_old(uint32_t connection, KilnStr text) { return inject_by(0, connection, text); }

// a Gate action at the turn (the tick thread, Pre)
void run_send(void*, kiln::gate::actions::Call& c) {
    const std::string text = c.args.text("text");
    KilnEntity to = 0;
    if (c.args.has("to") && !(to = key_entity(c.args.text("to")))) return c.refuse("gate:range: send: \"to\" is a player's entity (e:<id>)");
    uint32_t n = 0;
    const KilnResult rc = send(to, KilnStr{text.data(), text.size()}, &n);
    if (rc == KILN_ERR_NOT_FOUND) return c.drop("gate:no_key: send: \"to\" is not a connected player");
    if (rc != KILN_OK) return c.refuse("gate:refused: kiln.chat could not send now (rc " + std::to_string(rc) + ")");
    c.applied("{\"delivered\":" + std::to_string(n) + "}");
}
void run_say(void*, kiln::gate::actions::Call& c) {
    const KilnEntity speaker = key_entity(c.args.text("speaker"));
    if (!speaker) return c.refuse("gate:range: say: \"speaker\" is a player's entity (e:<id>)");
    KilnEntity to = 0;
    if (c.args.has("to") && !(to = key_entity(c.args.text("to")))) return c.refuse("gate:range: say: \"to\" is a player's entity (e:<id>)");
    const std::string text = c.args.text("text");
    const KilnResult rc = say(speaker, KilnStr{text.data(), text.size()}, to);
    if (rc == KILN_ERR_NOT_FOUND) return c.drop("gate:no_key: say: the speaker or the reader is not a connected player");
    if (rc != KILN_OK) return c.refuse("gate:refused: kiln.chat could not say it now (rc " + std::to_string(rc) + ")");
}
void run_inject(void*, kiln::gate::actions::Call& c) {
    const std::string text = c.args.text("text");
    const KilnResult rc = inject(static_cast<uint32_t>(c.args.integer("connection")), KilnStr{text.data(), text.size()});
    if (rc != KILN_OK) c.refuse("gate:queue_full: kiln.chat's queue is full (rc " + std::to_string(rc) + ")");
}

KilnResult KILN_CALL chat_action(void*, const KilnGateKey* k, const KilnGateBindWrite* w, KilnGateResult* out) {
    return g_chat_actions.dispatch(k, w, out);
}

void KILN_CALL on_ready(void*) {
    const auto* gi = static_cast<const KilnGateInternalApi*>(
        g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof KILN_GATE_INTERNAL_SERVICE - 1}, KILN_GATE_INTERNAL_VERSION));
    const auto* ga = static_cast<const KilnGateActionsInternalApi*>(g_api->service(
        KilnStr{KILN_GATE_ACTIONS_INTERNAL_SERVICE, sizeof KILN_GATE_ACTIONS_INTERNAL_SERVICE - 1}, KILN_GATE_ACTIONS_INTERNAL_VERSION));
    if (!gi || gi->kind_desc_size != sizeof(KilnGateKindDesc) || gi->bind_write_size != sizeof(KilnGateBindWrite)) return;
    g_chat_kind.size = sizeof g_chat_kind;
    g_chat_kind.space = KILN_GATE_SPACE_INST;
    g_chat_kind.registry = KilnStr{"chat", 4};
    g_chat_kind.fields = kChatFieldDescs;
    g_chat_kind.field_count = kChatFields;
    g_chat_kind.key_kind = KILN_GATE_KEY_WORLD;
    g_chat_kind.world_kind = KILN_WORLD_SERVER;
    g_chat_kind.side = KILN_SIDE_SERVER;
    g_chat_kind.flags = KILN_GATE_KIND_NO_SAVE;
    g_chat_kind.resolve_key = [](void*, KilnStr t, KilnGateKey* out) -> KilnResult {
        if (std::string_view(t.ptr ? t.ptr : "", t.len) != "world") return KILN_ERR_NOT_FOUND;
        *out = KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_WORLD, 0, 0};
        return KILN_OK;
    };
    g_chat_kind.key_alive = [](void*, const KilnGateKey*) -> int32_t { return 1; };
    g_chat_kind.read = [](void*, const KilnGateKey*, uint32_t, KilnContentValue*) -> KilnResult { return KILN_ERR_UNAVAILABLE; };
    g_chat_kind.action = &chat_action;
    g_chat_actions.on(kChatSend, &run_send, nullptr);
    g_chat_actions.on(kChatSay, &run_say, nullptr);
    g_chat_actions.on(kChatInject, &run_inject, nullptr);
    uint32_t kind = 0, first = 0;
    if (gi->register_kind(g_owner, &g_chat_kind, &kind, &first) != KILN_OK) {
        logf(KILN_LOG_WARN, "chat: the Gate did not take the chat kind; chat lines are not recorded");
        return;
    }
    g_chat_actions.attach(ga, g_owner, g_chat_kind, first);
    logf(KILN_LOG_INFO, "chat: chat lines are actions of the Gate (chat[world].send, say, inject)");
}

const KilnChatApi kTable = {{sizeof(KilnChatApi), KILN_CHAT_VERSION},
                            &subscribe,
                            &unsubscribe,
                            &send_old,
                            &say_old,
                            &players,
                            &find_player,
                            &status,
                            &inject_old,
                            &last_line,
                            &send_by,
                            &say_by,
                            &inject_by,
                            &send_tagged_by};

bool sym(const char* name, uintptr_t* out) { return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

// A link on `target` in kiln.hooks' chain, labelled like the sigdb symbol so kiln.log and state/hooks.json name it.
bool hook(kiln::RawHook& h, uintptr_t target, void* detour, const char* what, const char* label) {
    if (!h.install(g_api, g_owner, target, detour, label)) {
        logf(KILN_LOG_ERROR, "chat: hooking %s at rva 0x%llx failed (%s)", what,
             static_cast<unsigned long long>(target - g_base), h.error() ? h.error() : "unknown");
        return false;
    }
    return true;
}

}  // namespace

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < sizeof(KilnApi)) return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    info->id = KilnStr{KILN_CHAT_SERVICE, sizeof(KILN_CHAT_SERVICE) - 1};
    info->version = KilnStr{"1", 1};
    if (info->size >= offsetof(KilnPluginInfo, on_ready) + sizeof(info->on_ready)) info->on_ready = &on_ready;

    uintptr_t add = 0, receive = 0, receive_call = 0, mark = 0;
    if (!sym("chat/ChatLogAdd", &add) || !sym("chat/ServerReceive", &receive) || !cst("chat/gs.chat", &P.gs_chat) ||
        !cst("chat/max_text", &C.max_text)) {
        logf(KILN_LOG_WARN, "chat: ChatLogAdd / ChatReceive unresolved on this build; kiln.chat is off");
        return KILN_ERR_UNAVAILABLE;
    }
    g_can_send = feat("chat.send") && sym("chat/MarkSent", &mark) && cst("chat/sys.inbox_tail", &C.inbox_tail) &&
                 cst("chat/sys.inbox_count", &C.inbox_count) && cst("chat/sys.reader_active", &C.r_active) &&
                 cst("chat/sys.reader_gen", &C.r_gen) && cst("chat/sys.reader_pending", &C.r_pending) &&
                 cst("chat/sys.reader_stride", &C.r_stride) && cst("chat/sys.readers", &C.readers) &&
                 cst("chat/node.len", &C.n_len) && cst("chat/node.handle", &C.n_handle) &&
                 cst("chat/node.account", &C.n_account) && cst("chat/node.mask", &C.n_mask) &&
                 cst("chat/node.text", &C.n_text);
    if (g_can_send && !cst("chat/node.tag2", &C.n_tag2)) C.n_tag2 = -1;  // optional: only last_line's tag2
    g_mark_sent = reinterpret_cast<MarkSentFn>(mark);
    g_can_players = feat("chat.players") && cst("chat/gs.players", &P.gs_players) &&
                    cst("chat/gs.player_stride", &P.stride) && cst("chat/gs.players_size", &P.size) &&
                    cst("chat/player.peer", &P.peer) && cst("chat/player.permissions", &P.perms) &&
                    cst("chat/player.name", &P.name) && cst("chat/player.entity", &P.entity) &&
                    cst("chat/player.account", &P.account) && cst("chat/player.state", &P.state);
    const bool receive_ok = feat("chat.receive") && sym("chat/ReceiveAddLine", &receive_call);
    g_receive_ret = receive_ok ? receive_call + 5 : 0;  // return address after the E8 rel32 call
    g_add_target = add;

    if (!hook(g_recv_hook, receive, reinterpret_cast<void*>(&hk_chat_receive), "ChatReceive", "chat/ChatReceive"))
        return KILN_ERR_UNAVAILABLE;
    if (receive_ok || g_can_send) {
        if (!hook(g_add_hook, add, reinterpret_cast<void*>(&hk_chat_log_add), "ChatLogAdd", "chat/ChatLogAdd")) {
            g_can_send = false;
        } else {
            g_can_receive = receive_ok;
        }
    }
    KilnHandle h = 0;
    api->subscribe_world(owner, &on_world, nullptr, &h);
    api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &h);
    logf(KILN_LOG_INFO, "chat: hooks on ChatReceive rva 0x%llx, ChatLogAdd rva 0x%llx (receive call rva 0x%llx); "
         "receive %s, send %s, players %s, line tag2 %s",
         static_cast<unsigned long long>(receive - g_base), static_cast<unsigned long long>(add - g_base),
         static_cast<unsigned long long>(receive_call ? receive_call - g_base : 0), g_can_receive ? "on" : "off",
         g_can_send ? "on" : "off", g_can_players ? "on" : "off", C.n_tag2 >= 0 ? "read" : "not read (no chat/node.tag2)");
    if (!kiln::retire::attach(api, owner, &owner_retiring))
        logf(KILN_LOG_WARN, "chat: kiln.hooks has no owner cleanup: a revoked owner's subscribers stay until it unsubscribes");
    return api->register_service(owner, KilnStr{KILN_CHAT_SERVICE, sizeof(KILN_CHAT_SERVICE) - 1}, &kTable);
}
