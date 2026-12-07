// SPDX-License-Identifier: MIT
// Reader-local key labels: bounded atomic replacement, escaped map hits, readable misses, and new-line snapshots.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../../../core/abi/services/kiln_ui.h"
#include "../chat_rich_cache.h"
#include "../chat_rich_keylabels.h"
#include "chat_rich_fixture.h"

using namespace kui::chat_rich;
using chat_rich_test::W;
static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); std::abort(); } } while (0)

static W table(std::string_view id, std::string_view label) {
    W w;
    w.u16(1).str(id).str(label);
    return w;
}
static Entry key_line(uint32_t id = 0x80000001u, std::string_view binding = "kiln.commands") {
    W w;
    w.u32(id).u8(0).str("kiln").node(4, binding, kBold, 0, "", kNoAction, 0).u8(0);
    Entry e;
    CHECK(decode(w.b.data(), w.b.size(), &e.line) == Error::none);
    return e;
}
int main() {
    static_assert(KILN_UI_CHAT_LINES_KEYLABELS == 4);
    static_assert(sizeof(KilnUiChatLines) == 40 && sizeof(KilnUiApi) == 1136);  // draw scopes after chat_lines (0.2.0-dev.32.17), then is_window_hovered (0.2.0-dev.32.28)
    KeyLabels labels;
    auto w = table("kiln.commands", "Ctrl+K");
    CHECK(chat_rich_test::hex(w.b) == "01000d6b696c6e2e636f6d6d616e6473064374726c2b4b");
    CHECK(labels.replace(w.b.data(), w.b.size()));
    CHECK(labels.label("kiln.commands") == "Ctrl+K");
    CHECK(labels.label("missing.open_menu") == "Open Menu");
    CHECK(labels.label("kiln.") == "Key");
    Vocabulary v;
    CHECK(add_tag(v, "b", "bold"));
    BuildOptions o;
    o.key_labels = &labels;
    auto first = key_line();
    prepare(first, v, o);
    CHECK(first.ok && first.markup == "<b>Ctrl+K</b>");
    auto escaped = table("kiln.commands", "<B>\\");
    CHECK(labels.replace(escaped.b.data(), escaped.b.size()));
    auto second = key_line(0x80000002u);
    prepare(second, v, o);
    CHECK(second.ok && second.markup == "<b>\\<B>\\\\</b>");
    CHECK(first.markup == "<b>Ctrl+K</b>");  // already-pinned markup remains immutable
    auto missing = key_line(0x80000003u, "mod.OPEN-MENU");
    prepare(missing, v, o);
    CHECK(missing.markup == "<b>Open Menu</b>");
    CHECK(flatten(missing.line) == "[Open Menu]");
    // Replacements are all-or-nothing. Oversized strings/counts, duplicates, UTF-8/control errors and trailing bytes fail.
    for (auto bad : {table(std::string(65, 'i'), "F1"), table("kiln.commands", std::string(33, 'L')),
                     table("kiln.commands", "bad\nlabel"), table("kiln.commands", "\xC0\xAF")}) {
        CHECK(!labels.replace(bad.b.data(), bad.b.size()));
        CHECK(labels.label("kiln.commands") == "<B>\\");
    }
    W too_many;
    too_many.u16(257);
    for (int i = 0; i < 257; ++i) too_many.str("mod." + std::to_string(i)).str("F1");
    CHECK(!labels.replace(too_many.b.data(), too_many.b.size()));
    W duplicate;
    duplicate.u16(2).str("kiln.commands").str("F1").str("kiln.commands").str("F2");
    CHECK(!labels.replace(duplicate.b.data(), duplicate.b.size()));
    w.b.push_back(0);
    CHECK(!labels.replace(w.b.data(), w.b.size()));
    CHECK(!labels.replace(nullptr, 1));
    CHECK(!labels.replace(nullptr, 0));
    W maximum;
    maximum.u16(256);
    for (int i = 0; i < 256; ++i) maximum.str("mod." + std::to_string(i)).str(std::string(32, 'L'));
    CHECK(labels.replace(maximum.b.data(), maximum.b.size()));
    CHECK(labels.label("mod.255") == std::string(32, 'L'));
    const std::string unicode_label = std::string(30, 'x') + "\xC3\x9C";  // exactly 32 UTF-8 bytes
    auto utf8 = table(std::string(64, 'i'), unicode_label);
    CHECK(labels.replace(utf8.b.data(), utf8.b.size()));
    CHECK(labels.label(std::string(64, 'i')) == unicode_label);
    W empty;
    empty.u16(0);
    CHECK(labels.replace(empty.b.data(), empty.b.size()));
    CHECK(labels.label("kiln.commands") == "Commands");
    std::printf("chat_rich_keys_test: %d checks passed\n", checks);
}
