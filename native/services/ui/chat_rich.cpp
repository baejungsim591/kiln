// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// Rich lines in the game's own chat (GitHub issue 44 phase 2; out/chat-design/DESIGN.md 4.1 and 10; sigdb
// client.d/chatui-rich.json). A Kiln server sends a rich peer its line as a plain notice whose tag2 is the line's id, and
// the line's components on kiln:chatlines (RichLine). Kiln.Ui hands every RichLine here (kiln.ui's internal chat_lines
// slot); when the game draws a line with that id, kiln.ui gives the line the game's own markup (bold, italic, the
// nearest style colour per span, the game's images) and the line's own colour, exact, on its text object.
//
// How, all on the game's UI thread, inside the chat line renderer (chat_rich_hooks.h):
//  - a mid hook right after its text escape (chatui/LineTextEscapeReturn) replaces the escaped text of a Kiln line with
//    Kiln's markup (chat_rich_markup.h: every text piece escaped by Kiln, only the build's own tags, at most 2 KiB);
//  - a mid hook right after its main NativeTextLine call (chatui/LineTextReturn, feature chat.ui.linecolor) sets the
//    line's colour on the text object as the main menu footer does.
// Neither LineEscape (about 40 callers) nor NativeTextLine (Building Tools scans its entry) is hooked: only these two
// points inside LineRender. Every other line, of the game, of players, of EMF or ShroudForge, is not touched.
//
// Off, each with one kiln.log line and the Caps flags lowered (the server then sends plain lines): kiln.json "ui":
// {"chatRich": false} or KILN_CHAT_RICH=0; a build without chat.ui.rich (chat.ui.linecolor: only the line colours); the
// crash guard (kiln/state/chat-rich.trying found at start: off for that start); a fault reading or writing the game's
// line, or a frame not laid out as the build says (off for the process). Nothing of a line's text is ever logged.
// Phase 5 (chat_colors.cpp, installed from here once rich lines are on): the 10 extra named colours and players' name
// colours.
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "chat_colors_api.h"
#include "chat_rich_cache.h"
#include "chat_rich_hooks.h"
#include "chat_rich_markup.h"
#include "chat_rich_wire.h"
#include "chat_setting.h"
#include "kiln_hook.hpp"
#include "look_palette.h"
#include "services/kiln_assets.h"
#include "services/kiln_types.h"
#include "ui.h"

namespace kui {
namespace {

namespace cr = chat_rich;

constexpr uintptr_t kNullPageLimit = uintptr_t{1} << 16;  // not a game value: Windows' lowest valid address

// ---- game memory, guarded (no C++ objects in the __try frames) ----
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

struct GameMem final : cr::Mem {
    bool read(uintptr_t at, void* out, size_t n) const override { return seh_copy(out, reinterpret_cast<const void*>(at), n); }
    bool write(uintptr_t at, const void* in, size_t n) const override { return seh_copy(reinterpret_cast<void*>(at), in, n); }
};
const GameMem kMem;

cr::Layout L;
kiln::MidHook2 g_escape_hook, g_text_hook;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_rich_live{false}, g_colour_live{false}, g_images{false};
std::atomic<uint32_t> g_changes{0};
std::atomic<bool> g_said_off{false};

// The cache (render or network thread puts, UI thread reads)
std::mutex g_mu;
cr::Cache g_cache;
std::shared_ptr<const cr::KeyLabels> g_key_labels = std::make_shared<const cr::KeyLabels>();
std::atomic<bool> g_put_seen{false};
std::atomic<uint32_t> g_refused{0};

// UI thread only
cr::Pins g_pins;
thread_local cr::Handoff t_handoff;
std::atomic<uint64_t> g_drawn{0};  // substituted lines drawn (diagnostics: counts only)

// The vocabulary: the tags and images read at install, the colours on a worker once a RichLine came.
std::mutex g_vocab_mu;
cr::Vocabulary g_vocab_base;
std::shared_ptr<const cr::Vocabulary> g_vocab;  // final (with or without colours); null until then
std::atomic<int> g_vocab_state{0};              // 0 not read, 1 reading, 2 final
std::atomic<int> g_vocab_tries{0};
std::atomic<uint64_t> g_vocab_retry_at{0};
constexpr int kVocabTries = 4;
constexpr uint64_t kVocabRetryMs = 5000;

// The crash guard (UI thread, and the exit call's thread)
std::mutex g_guard_mu;
cr::Guard g_guard;
std::wstring g_trying;

void bump() { g_changes.fetch_add(1, std::memory_order_acq_rel); }

// Off for the rest of the process (a fault, a frame not as the build says, the guard's marker not written).
void rich_off(const char* why) {
    const bool rich = g_rich_live.exchange(false), colour = g_colour_live.exchange(false);
    if (rich || colour) bump();
    if (!g_said_off.exchange(true))
        logf(KILN_LOG_WARN, "ui: rich chat lines off for this game: %s; Kiln's lines show as plain text (the server is told)", why);
}
void colour_off(const char* why) {
    if (!g_colour_live.exchange(false)) return;
    bump();
    logf(KILN_LOG_WARN, "ui: chat line colours off for this game: %s", why);
}

bool sym(const char* n, uintptr_t* out) { return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out; }
bool cst(const char* n, int64_t* out) { return g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; }
bool feat(const char* n) { return g_api->feature(KilnStr{n, std::strlen(n)}); }

int env_switch(const char* name) {
    char env[8]{};
    const DWORD n = GetEnvironmentVariableA(name, env, sizeof env);
    if (n != 1) return -1;
    return env[0] == '1' ? 1 : env[0] == '0' ? 0 : -1;
}

bool kiln_json_option(const char* key, bool fallback) {
    char buffer[4096]{};
    size_t length = 0;
    if (g_api->path(KILN_PATH_KILN, buffer, sizeof buffer, &length) != KILN_OK || !length || length >= sizeof buffer)
        return fallback;
    try {
        const std::u8string utf8(reinterpret_cast<const char8_t*>(buffer), length);
        std::ifstream in(std::filesystem::path(utf8) / "kiln.json", std::ios::binary);
        if (!in) return fallback;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return chat_setting(text, key, fallback);
    } catch (...) {
        return fallback;
    }
}

// ---- the crash guard's marker ----
std::wstring state_file(const wchar_t* name) {
    char b[4096];
    size_t n = 0;
    if (g_api->path(KILN_PATH_STATE, b, sizeof b, &n) != KILN_OK || n == 0 || n >= sizeof b) return {};
    try {
        const std::u8string utf8(reinterpret_cast<const char8_t*>(b), n);
        return (std::filesystem::path(utf8) / name).wstring();
    } catch (...) {
        return {};
    }
}
bool write_marker() {
    const HANDLE h = CreateFileW(g_trying.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    static const char kText[] = "kiln.ui rich chat lines: being drawn (an end of the game now turns them off for one start)\n";
    DWORD wrote = 0;
    const bool ok = WriteFile(h, kText, sizeof kText - 1, &wrote, nullptr) && wrote == sizeof kText - 1;
    CloseHandle(h);
    return ok;
}
void delete_marker() {
    if (!g_trying.empty()) DeleteFileW(g_trying.c_str());
}
// Before Kiln writes into a line of the game (UI thread): the marker is on the disk first.
bool guard_before() {
    bool write = false;
    {
        std::lock_guard lk(g_guard_mu);
        write = cr::guard_begin(g_guard);
    }
    if (!write || write_marker()) return true;
    rich_off("its crash guard could not write kiln/state/chat-rich.trying");
    return false;
}

// ---- the vocabulary's colours (a worker; kiln.types offsets, kiln.assets bytes of keen::FbUiBundle) ----
const KilnAssetsApi* assets_api() {
    return static_cast<const KilnAssetsApi*>(g_api->service(KilnStr{KILN_ASSETS_SERVICE, sizeof(KILN_ASSETS_SERVICE) - 1}, 1));
}

// The offset of `path` ("namedStyles.warning.color.value") below `type`: own fields, then base classes.
bool field_offset(const KilnTypesApi* tp, const KilnType* type, const std::string& path, uint64_t* out) {
    uint64_t at = 0;
    const KilnType* t = type;
    std::string rest = path;
    while (t) {
        const size_t dot = rest.find('.');
        const std::string name = rest.substr(0, dot);
        bool found = false;
        for (const KilnType* cur = t; cur && !found;) {
            KilnTypeInfo info{};
            info.size = sizeof info;
            if (tp->type_info(cur, &info) != KILN_OK) return false;
            for (uint32_t i = 0; i < info.field_count && i < 4096; ++i) {
                KilnTypeField f{};
                if (tp->type_field(cur, i, &f) != KILN_OK) continue;
                if (f.name.len == name.size() && std::memcmp(f.name.ptr, name.data(), name.size()) == 0) {
                    at += f.offset;
                    t = f.type;
                    found = true;
                    break;
                }
            }
            cur = found ? nullptr : (info.kind == KILN_TYPE_STRUCT ? info.inner : nullptr);
        }
        if (!found) return false;
        if (dot == std::string::npos) {
            *out = at;
            return true;
        }
        rest = rest.substr(dot + 1);
    }
    return false;
}

void publish(cr::Vocabulary v, const char* note) {
    const size_t colours = [&] {
        size_t n = 0;
        for (const auto& s : v.styles) n += s.colour ? 1 : 0;
        return n;
    }();
    {
        std::lock_guard lk(g_vocab_mu);
        g_vocab = std::make_shared<const cr::Vocabulary>(std::move(v));
    }
    g_vocab_state.store(2, std::memory_order_release);
    logf(KILN_LOG_INFO, "ui: rich chat lines: %zu of the game's style colours read (%s)", colours, note);
}

void read_colours() {
    cr::Vocabulary v;
    {
        std::lock_guard lk(g_vocab_mu);
        v = g_vocab_base;
    }
    auto final_without = [&](const char* why) { publish(std::move(v), why); };
    auto not_yet = [&](const char* why) {
        if (g_vocab_tries.fetch_add(1) + 1 >= kVocabTries) return final_without(why);
        g_vocab_retry_at.store(now_ms() + kVocabRetryMs);
        g_vocab_state.store(0, std::memory_order_release);
    };
    const auto* tp = static_cast<const KilnTypesApi*>(g_api->service(KilnStr{KILN_TYPES_SERVICE, sizeof(KILN_TYPES_SERVICE) - 1}, 1));
    if (!tp || tp->header.size < offsetof(KilnTypesApi, type_field) + sizeof(void*) || !tp->type_by_name || !tp->type_info ||
        !tp->type_field)
        return final_without("no kiln.types: spans are bold, the line colour is still exact");
    const auto* a = assets_api();
    if (!a) return final_without("no kiln.assets: spans are bold, the line colour is still exact");
    static const char kBundle[] = "keen::FbUiBundle";
    const KilnType* bundle = tp->type_by_name(KilnStr{kBundle, sizeof(kBundle) - 1});
    KilnTypeInfo bi{};
    bi.size = sizeof bi;
    if (!bundle || tp->type_info(bundle, &bi) != KILN_OK) return final_without("keen::FbUiBundle not in the reflection");
    KilnAssetKey keys[4]{};
    size_t n = 0;
    const uint32_t hash = bi.hash ? bi.hash : look::fnv1a(kBundle);  // the resource type's id, as style.cpp asks for it
    if (a->resource_list(hash, keys, 4, &n) != KILN_OK || n == 0) return not_yet("no keen::FbUiBundle resource yet");
    size_t len = 0;
    a->resource_read(&keys[0], nullptr, 0, &len);
    if (len < bi.type_size || len > (16u << 20)) return final_without("keen::FbUiBundle unreadable");
    std::vector<uint8_t> res(len);
    if (a->resource_read(&keys[0], res.data(), res.size(), &len) != KILN_OK || len < bi.type_size)
        return final_without("keen::FbUiBundle unreadable");
    // phase 5 (chat_colors.cpp): the extra styles the build's markup can resolve, their colours read below with the rest
    struct TypesFields final : chat_colors::Fields {
        const KilnTypesApi* tp;
        const KilnType* bundle;
        TypesFields(const KilnTypesApi* t, const KilnType* b) : tp(t), bundle(b) {}
        bool offset(const std::string& path, uint64_t* at) const override { return field_offset(tp, bundle, path, at); }
    };
    const TypesFields fields(tp, bundle);
    chat_colors_extend(v, chat_colors::Bundle{res.data(), len, &fields}, tp);
    auto byte_at = [&](const std::string& path, uint8_t* out) {
        uint64_t at = 0;
        if (!field_offset(tp, bundle, path, &at) || at >= len) return false;
        *out = res[static_cast<size_t>(at)];
        return true;
    };
    for (cr::Style& s : v.styles) {
        uint8_t active = 0, sized = 0, variant = 0, bold = 0, upper_on = 0, upper = 0;
        uint64_t at = 0;
        if (!byte_at(s.field + ".activeProperties.color", &active) || !field_offset(tp, bundle, s.field + ".color.value", &at) ||
            at + 4 > len)
            continue;
        uint32_t abgr = 0;
        std::memcpy(&abgr, res.data() + at, 4);
        s.colour = active != 0;
        s.rgb = (abgr & 255u) << 16 | (abgr >> 8 & 255u) << 8 | (abgr >> 16 & 255u);  // keen::Color is A B G R
        s.sized = byte_at(s.field + ".activeProperties.size", &sized) && sized != 0;
        s.bold = byte_at(s.field + ".activeProperties.variant", &variant) && variant && byte_at(s.field + ".bold", &bold) && bold;
        s.upper = byte_at(s.field + ".activeProperties.uppercase", &upper_on) && upper_on &&
                  byte_at(s.field + ".uppercase", &upper) && upper;
        if (s.colour) v.colours = true;
    }
    const char* note = v.colours ? "keen::FbUiBundle" : "none of the styles sets a colour";
    publish(std::move(v), note);
}

// The final vocabulary, or null (not read yet: the line stays plain for now).
std::shared_ptr<const cr::Vocabulary> vocabulary() {
    if (g_vocab_state.load(std::memory_order_acquire) != 2) return nullptr;
    std::lock_guard lk(g_vocab_mu);
    return g_vocab;
}

cr::BuildOptions build_options() {
    cr::BuildOptions o;
    o.line_colour = g_colour_live.load(std::memory_order_relaxed);
    o.images = g_images.load(std::memory_order_relaxed);
    o.extensions = chat_colors_markup_live();
    return o;
}

// ---- the two mid hooks (UI thread) ----
void on_text_escaped(KilnRegisters& r) {
    t_handoff = cr::Handoff{};
    if (!g_rich_live.load(std::memory_order_relaxed)) return;
    uint32_t id = 0;
    switch (cr::line_ids(kMem, L, r.rbx, &id)) {
        case cr::Seen::other: return;
        case cr::Seen::fault: return rich_off("the chat line could not be read where this build keeps its tags");
        case cr::Seen::kiln: break;
    }
    std::shared_ptr<cr::Entry> e;
    std::shared_ptr<const cr::KeyLabels> keys;
    {
        std::lock_guard lk(g_mu);
        e = g_cache.find(id, now_ms());
        keys = g_key_labels;
    }
    if (!e) return;
    const auto v = vocabulary();
    if (!v) return;
    auto options = build_options();
    options.key_labels = keys.get();
    cr::prepare(*e, *v, options);
    g_pins.hold(e);
    t_handoff = cr::Handoff{true, r.rbp, r.rbx, e->line_colour && g_colour_live.load(std::memory_order_relaxed), e->rgb};
    if (!e->ok || !guard_before()) return;
    switch (cr::substitute(kMem, L, r.rbp, r.rax, e->markup.data(), e->markup.size(), e->hash)) {
        case cr::Put::done:
            if (g_drawn.fetch_add(1, std::memory_order_relaxed) == 0)
                logf(KILN_LOG_INFO, "ui: rich chat lines: the first Kiln line drawn with the game's markup (no text logged)");
            return;
        case cr::Put::frame: return rich_off("the chat line renderer's frame is not as this build's sigdb says (escape result)");
        case cr::Put::fault: return rich_off("writing the chat line's text faulted");
    }
}

void on_text_built(KilnRegisters& r) {
    uint32_t rgb = 0;
    if (!cr::take(t_handoff, r.rbp, r.rbx, &rgb) || !g_colour_live.load(std::memory_order_relaxed)) return;
    if (!guard_before()) return;
    switch (cr::colour(kMem, L, r.rbp, r.rax, rgb)) {
        case cr::Put::done: return;
        case cr::Put::frame: return colour_off("the chat line renderer's frame is not as this build's sigdb says (text object)");
        case cr::Put::fault: return colour_off("writing the chat line's colour faulted");
    }
}

// The exe's image, for the tables' strings.
bool exe_range(uintptr_t* lo, uintptr_t* hi) {
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!base || !seh_copy(&dos, base, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        !seh_copy(&nt, base + dos.e_lfanew, sizeof nt) || nt.Signature != IMAGE_NT_SIGNATURE)
        return false;
    *lo = reinterpret_cast<uintptr_t>(base);
    *hi = *lo + nt.OptionalHeader.SizeOfImage;
    return true;
}

// The build's markup vocabulary: its tag aliases (needed) and legacy image names (chat.ui.images).
bool read_vocabulary(std::string* why) {
    uintptr_t lo = 0, hi = 0, tags = 0, images = 0;
    int64_t stride = 0, count = 0, path = 0;
    if (!exe_range(&lo, &hi)) return *why = "the game's image could not be read", false;
    if (!sym("chatui/MarkupTags", &tags) || !cst("chatui/markup.tag_stride", &stride) || !cst("chatui/markup.tag_count", &count) ||
        !cst("chatui/markup.tag_path", &path))
        return *why = "the markup's tag table did not resolve", false;
    cr::Vocabulary v;
    size_t added = 0;
    cr::read_table(kMem, tags, static_cast<uint64_t>(count), static_cast<uint64_t>(stride), static_cast<uint64_t>(path), lo, hi,
                   [&](std::string_view name, std::string_view p) { added += cr::add_tag(v, name, p) ? 1 : 0; });
    if (added == 0) return *why = "the markup's tag table could not be read", false;
    if (feat("chat.ui.images") && sym("chatui/MarkupImages", &images) && cst("chatui/markup.image_stride", &stride) &&
        cst("chatui/markup.image_count", &count))
        cr::read_table(kMem, images, static_cast<uint64_t>(count), static_cast<uint64_t>(stride), 0, lo, hi,
                       [&](std::string_view legacy, std::string_view) { cr::add_image(v, legacy); });
    g_images.store(!v.images.empty());
    std::lock_guard lk(g_vocab_mu);
    g_vocab_base = std::move(v);
    return true;
}

bool colour_layout(std::string* why) {
    int64_t textobj = 0, text = 0, color = 0, flags = 0, bits = 0, flag = 0, bit = 0;
    if (!feat("chat.ui.linecolor")) return *why = "this game build lacks feature chat.ui.linecolor", false;
    if (!cst("chatui/lr.textobj", &textobj) || !cst("ui/footer.text", &text) || !cst("ui/footer.text_color", &color) ||
        !cst("ui/footer.text_flags", &flags) || !cst("ui/footer.text_bits", &bits) || !cst("chatui/textobj.color_flag", &flag) ||
        !cst("chatui/textobj.color_bit", &bit) || !cr::layout_colour(textobj, text, color, flags, bits, flag, bit, &L))
        return *why = "its text object layout is not usable", false;
    return true;
}

}  // namespace

// For chat_colors.cpp (chat_colors_api.h): the final vocabulary, a request to read it, whether rich lines are on.
std::shared_ptr<const cr::Vocabulary> chat_rich_vocabulary() { return vocabulary(); }
void chat_rich_want_vocabulary() { g_put_seen.store(true, std::memory_order_relaxed); }
bool chat_rich_live() { return g_rich_live.load(std::memory_order_acquire); }

// game_install: rich lines on unless the player switched them off; everything checked before a hook goes in.
bool chat_rich_install() {
    const int forced = env_switch("KILN_CHAT_RICH");
    if (!cr::switch_on(forced, forced >= 0 || kiln_json_option("chatRich", true))) {
        logf(KILN_LOG_INFO, "ui: rich chat lines off (%s): Kiln's lines show as plain text",
             forced == 0 ? "KILN_CHAT_RICH=0" : "kiln.json ui.chatRich");
        return false;
    }
    if (!feat("chat.ui.rich")) {
        logf(KILN_LOG_INFO, "ui: rich chat lines off: this game build lacks feature chat.ui.rich; Kiln's lines show as plain text");
        return false;
    }
    int64_t tag1 = 0, tag2 = 0, result = 0, result_text = 0;
    uintptr_t escape_site = 0, text_site = 0;
    if (!sym("chatui/LineTextEscapeReturn", &escape_site) || !cst("chatui/line.tag1", &tag1) || !cst("chatui/line.tag2", &tag2) ||
        !cst("chatui/lr.text_result", &result) || !cst("chatui/lr.text_result_text", &result_text) ||
        !cr::layout_rich(tag1, tag2, result, result_text, &L)) {
        logf(KILN_LOG_WARN, "ui: rich chat lines off: chat.ui.rich's layout is not usable on this build");
        return false;
    }
    std::string why;
    if (!read_vocabulary(&why)) {
        logf(KILN_LOG_WARN, "ui: rich chat lines off: %s", why.c_str());
        return false;
    }
    g_trying = state_file(L"chat-rich.trying");
    if (g_trying.empty()) {
        logf(KILN_LOG_WARN, "ui: rich chat lines off: no kiln/state folder for their crash guard");
        return false;
    }
    if (GetFileAttributesW(g_trying.c_str()) != INVALID_FILE_ATTRIBUTES) {
        delete_marker();
        logf(KILN_LOG_WARN, "ui: rich chat lines off for this start: the game ended while Kiln's lines were being drawn "
                            "(kiln/state/chat-rich.trying); the next start tries again");
        return false;
    }
    if (!g_escape_hook.install_checked(g_api, g_owner, escape_site, &on_text_escaped, "chatui/LineTextEscapeReturn")) {
        logf(KILN_LOG_WARN, "ui: rich chat lines off: the hook in the chat line renderer failed (%s)",
             g_escape_hook.error() ? g_escape_hook.error() : "no reason given");
        return false;
    }
    std::string colour_why;
    bool colours = colour_layout(&colour_why) && sym("chatui/LineTextReturn", &text_site);
    if (colours && !g_text_hook.install_checked(g_api, g_owner, text_site, &on_text_built, "chatui/LineTextReturn")) {
        colour_why = g_text_hook.error() ? g_text_hook.error() : "its hook failed";
        colours = false;
    }
    g_colour_live.store(colours);
    g_rich_live.store(true);
    g_installed.store(true);
    bump();
    size_t tags = 0, images = 0;
    {
        std::lock_guard lk(g_vocab_mu);
        tags = g_vocab_base.styles.size() + !g_vocab_base.bold_tag.empty() + !g_vocab_base.italic_tag.empty();
        images = g_vocab_base.images.size();
    }
    logf(KILN_LOG_INFO, "ui: rich chat lines on (%s): %zu of the game's markup tags, %zu images; line colours %s%s",
         forced == 1 ? "KILN_CHAT_RICH=1" : "kiln.json ui.chatRich", tags, images, colours ? "on" : "off: ",
         colours ? "" : colour_why.c_str());
    chat_colors_install();  // phase 5: the extra colours and players' name colours (chat_colors.cpp)
    return true;
}

// After each UI frame (game.cpp after_frame).
void chat_rich_after_frame() {
    if (!g_installed.load(std::memory_order_acquire)) return;
    chat_colors_after_frame();
    g_pins.frame();
    bool clear = false;
    {
        std::lock_guard lk(g_guard_mu);
        clear = cr::guard_frame(g_guard);
    }
    if (clear) delete_marker();
    if (g_rich_live.load(std::memory_order_relaxed) && g_put_seen.load(std::memory_order_relaxed) &&
        g_vocab_state.load(std::memory_order_acquire) == 0 && now_ms() >= g_vocab_retry_at.load()) {
        int idle = 0;
        if (g_vocab_state.compare_exchange_strong(idle, 1)) std::thread(read_colours).detach();
    }
}

// on_unload: an orderly exit clears the crash guard's marker.
void chat_rich_exit() {
    chat_colors_exit();
    bool clear = false;
    {
        std::lock_guard lk(g_guard_mu);
        clear = cr::guard_exit(g_guard);
    }
    if (clear) delete_marker();
}

// Kiln.Ui's chat_lines slot (ui.cpp refuses native plugins). Any thread.
KilnResult chat_lines_io(KilnUiChatLines* io) {
    if (!io || io->size < sizeof(KilnUiChatLines)) return KILN_ERR_INVALID_ARGUMENT;
    switch (io->operation) {
        case KILN_UI_CHAT_LINES_PUT: {
            io->reason = 0;
            if (!g_rich_live.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
            auto e = std::make_shared<cr::Entry>();
            const cr::Error err = io->data_len > cr::kMaxMessageBytes ? cr::Error::too_big
                                                                       : cr::decode(io->data, io->data_len, &e->line);
            if (err != cr::Error::none) {
                io->reason = static_cast<uint32_t>(err);
                if (g_refused.fetch_add(1, std::memory_order_relaxed) < 4)
                    logf(KILN_LOG_WARN, "ui: rich chat lines: a RichLine was refused (%s); its line shows as plain text",
                         cr::error_name(err));
                return KILN_ERR_INVALID_ARGUMENT;
            }
            {
                std::lock_guard lk(g_mu);
                g_cache.put(io->link, std::move(e), now_ms());
            }
            g_put_seen.store(true, std::memory_order_relaxed);
            chat_log_rich(io->link, io->data, io->data_len);  // the chat log keeps the body with its line (chat_log.cpp)
            return KILN_OK;
        }
        case KILN_UI_CHAT_LINES_KEYLABELS: {
            auto labels = std::make_shared<cr::KeyLabels>();
            if (!labels->replace(io->data, io->data_len)) return KILN_ERR_INVALID_ARGUMENT;
            std::lock_guard lk(g_mu);
            g_key_labels = std::move(labels);
            return KILN_OK;
        }
        case KILN_UI_CHAT_LINES_RESET: {
            {
                std::lock_guard lk(g_mu);
                g_cache.reset(io->link);
            }
            chat_log_session(io->link);  // a separator in the chat log when the link changed
            return KILN_OK;
        }
        case KILN_UI_CHAT_LINES_FEATURES:
            // clickable lines (chat_click.cpp), the chat log (chat_log.cpp) and phase 5's name colours (chat_colors.cpp) add
            // theirs; their changes count too
            io->flags = cr::features(g_rich_live.load(std::memory_order_acquire), g_colour_live.load(std::memory_order_acquire)) |
                        chat_click_features() | chat_log_features() | chat_colors_features();
            io->changes = g_changes.load(std::memory_order_acquire) + chat_click_changes() + chat_log_changes() +
                          chat_colors_changes();
            return KILN_OK;
        case KILN_UI_CHAT_LINES_RECTS: return chat_click_io(io);
        case KILN_UI_CHAT_LINES_LOG_READ:
        case KILN_UI_CHAT_LINES_LOG_CLEAR: return chat_log_io(io);
        case KILN_UI_CHAT_LINES_NAMES: return chat_colors_io(io);
        case kChatLinesSensitive:
        case kChatLinesHistory:
        case kChatLinesHistoryClear: return chat_history_io(io);  // #44 leftovers (chat_input_probe.cpp)
        default:
            return KILN_ERR_INVALID_ARGUMENT;
    }
}

}  // namespace kui
