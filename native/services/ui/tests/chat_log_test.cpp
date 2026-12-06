// SPDX-License-Identifier: MIT
// kiln.ui's chat log store (chat_log.h, GitHub #44 phase 4 S4.1): the ring's bounds (200-10000 lines, oldest out first,
// sequence numbers that go on through a clear), separators when the server link changes, speakers' names and the drawn
// text of loca-tag lines learned from the renderer (matched line by line, and per account for lines never drawn), the
// player's own lines, RichLine bodies kept with their lines (either order, per link, within a byte budget), the markup to
// plain text, and the packed pages Kiln.Ui reads (kiln_ui.h KilnUiChatLogPage / KilnUiChatLogRecord).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../chat_log.h"
#include "../chat_sensitive.h"

using namespace kui::chat_log;

static int g_checks = 0;
#define CHECK(x)                                                                         \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(x)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x);   \
            std::abort();                                                                \
        }                                                                                \
    } while (0)

constexpr uint64_t kAlice = 0x1100000000000001ull, kBob = 0x1100000000000002ull;
constexpr uint32_t kJoin = 0x2fec0cdf;  // a loca tag (the join notice's)

static uint32_t u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
static uint16_t u16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
static uint64_t u64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

struct Parsed {
    uint32_t seq, tag1, tag2;
    uint8_t kind, type, flags;
    uint64_t time;
    std::string text, name, drawn, rich;
};
static std::vector<Parsed> parse(const std::vector<uint8_t>& buf, Page* page) {
    std::vector<Parsed> out;
    const uint8_t* p = buf.data();
    CHECK(u32(p) == kPageHeader);
    page->count = u32(p + 4), page->first = u32(p + 8), page->next = u32(p + 12), page->generation = u32(p + 16);
    page->capacity = u32(p + 20), page->bytes = u32(p + 24);
    size_t at = kPageHeader;
    for (uint32_t i = 0; i < page->count; ++i) {
        const uint8_t* r = p + at;
        Parsed x{u32(r), u32(r + 8), u32(r + 12), r[4], r[5], r[6], u64(r + 16), {}, {}, {}, {}};
        const uint16_t lens[4] = {u16(r + 24), u16(r + 26), u16(r + 28), u16(r + 30)};
        const char* q = reinterpret_cast<const char*>(r + kRecordHeader);
        std::string* dst[4] = {&x.text, &x.name, &x.drawn, &x.rich};
        for (int k = 0; k < 4; ++k) {
            dst[k]->assign(q, lens[k]);
            q += lens[k];
        }
        const size_t n = (kRecordHeader + lens[0] + lens[1] + lens[2] + lens[3] + 7) & ~size_t{7};
        at += n;
        out.push_back(x);
    }
    CHECK(at == kPageHeader + page->bytes);
    return out;
}
static std::vector<Parsed> read_all(const Store& s, uint32_t from = 0, Page* page = nullptr) {
    std::vector<uint8_t> buf(1 << 22);
    Page p = s.read(from, buf.data(), buf.size());
    Page parsed;
    auto out = parse(buf, &parsed);
    CHECK(parsed.count == p.count && parsed.first == p.first && parsed.next == p.next && parsed.bytes == p.bytes);
    if (page) *page = parsed;
    return out;
}

static void test_ring() {
    CHECK(Store::clamp_capacity(10) == kMinLines && Store::clamp_capacity(50000) == kMaxLines);
    CHECK(Store::clamp_capacity(2000) == 2000);
    Store s(100);  // clamped to 200
    CHECK(s.capacity() == 200);
    for (int i = 0; i < 250; ++i) s.add(4, "line " + std::to_string(i), 0, 0, kAlice, 1000 + i, 0, false);
    CHECK(s.size() == 200 && s.first() == 51 && s.next() == 251);
    Page page;
    auto all = read_all(s, 0, &page);
    CHECK(all.size() == 200 && page.first == 51 && page.next == 251 && page.capacity == 200);
    CHECK(all.front().seq == 51 && all.front().text == "line 50" && all.front().time == 1050);
    CHECK(all.back().seq == 250 && all.back().text == "line 249");
    // from a sequence number: the rest; from one in the past: the oldest kept; from the next: nothing
    auto tail = read_all(s, 245);
    CHECK(tail.size() == 6 && tail.front().seq == 245);
    CHECK(read_all(s, 3).front().seq == 51);
    CHECK(read_all(s, 251).empty());
    // capacity at 10000 holds 10000 and no more
    Store big(kMaxLines);
    for (size_t i = 0; i < kMaxLines + 10; ++i) big.add(4, "x", 0, 0, 0, 0, 0, false);
    CHECK(big.size() == kMaxLines && big.first() == 11);
    // a text over the game's 1024-byte limit is cut at a character boundary
    std::string longer(1023, 'a');
    longer += "\xC3\xA9tail";  // a two-byte character across the limit
    s.add(4, longer, 0, 0, 0, 0, 0, false);
    CHECK(read_all(s, 251).front().text.size() == 1023);
    // clear: empty, the generation moves, sequence numbers go on
    const uint32_t gen = s.generation();
    s.clear();
    CHECK(s.size() == 0 && s.generation() == gen + 1 && s.first() == s.next());
    s.add(4, "after", 0, 0, 0, 0, 0, false);
    CHECK(read_all(s).front().seq == 252);
}

static void test_page_bounds() {
    Store s;
    s.add(4, "hello", 0, 0, 0, 5, 0, false);
    s.add(4, std::string(500, 'b'), 0, 0, 0, 6, 0, false);
    std::vector<uint8_t> buf(kPageHeader + kRecordHeader + 8);  // room for the first record only
    Page p = s.read(0, buf.data(), buf.size());
    CHECK(p.count == 1 && p.bytes == kRecordHeader + 8 && u32(buf.data() + 4) == 1);
    std::vector<uint8_t> tiny(kPageHeader + 4);
    CHECK(s.read(0, tiny.data(), tiny.size()).count == 0);
    CHECK(s.read(0, nullptr, 0).count == 0);
    // records start at multiples of 8
    auto all = read_all(s);
    CHECK(all.size() == 2 && all[1].text.size() == 500);
}

static void test_separators() {
    Store s;
    s.session(1);  // empty log: no separator
    CHECK(s.size() == 0);
    s.add(4, "a", 0, 0, 0, 0, 0, false);
    s.session(1);  // same link: nothing
    CHECK(s.size() == 1);
    s.session(2);
    CHECK(s.size() == 2 && s.at(1)->kind == kSeparator);
    s.session(3);  // right after a separator: no second one
    CHECK(s.size() == 2);
    s.add(4, "b", 0, 0, 0, 0, 0, false);
    s.session(0);  // a disconnect
    auto all = read_all(s);
    CHECK(all.size() == 4 && all[1].kind == kSeparator && all[3].kind == kSeparator && all[3].text.empty());
}

static void test_names_and_drawn() {
    Store s;
    // Alice speaks before the game drew any line of hers: no name yet, the line waits for the renderer
    s.add(0, "hi all", 0, 0, kAlice, 1, 100, false);
    CHECK(s.pending() == 1);
    // the renderer draws another player's line: nothing of Alice's is filled, but Bob's name is learned
    s.drawn(0, 0, 0, kBob, false, "yo", "Bob", "<chatNameOther>Bob:</chatNameOther> yo", 110);
    CHECK(s.pending() == 1);
    // now Alice's line: her name lands on it
    s.drawn(0, 0, 0, kAlice, false, "hi all", "Alice", "<chatNameOther>Alice:</chatNameOther> hi all", 120);
    CHECK(s.pending() == 0);
    // Bob's next line gets his name at once (learned per account), and so does a line of Alice's
    s.add(0, "later", 0, 0, kBob, 2, 130, false);
    s.add(1, "waves", 0, 0, kAlice, 3, 130, false);
    CHECK(s.pending() == 0);
    // the player's own line: the renderer says so; afterwards the player's account marks own lines at once
    s.add(0, "me", 0, 0, 0x99, 4, 140, false);
    s.drawn(0, 0, 0, 0x99, true, "me", "Me", "<chatNameSelf>Me:</chatNameSelf> me", 150);
    s.add(0, "me again", 0, 0, 0x99, 5, 160, false);
    // a join notice (a loca tag): the drawn text, as plain text
    s.add(4, "", kJoin, 0, kBob, 6, 170, false);
    CHECK(s.pending() == 1);
    s.drawn(4, kJoin, 0, kBob, false, "", "", "<img info_circle> <b>Bob</b> joined \\<3 \\\\o/", 180);
    CHECK(s.pending() == 0);
    // Kiln's own server notice (type 4, no loca tag): nothing to learn
    s.add(4, "[Server] Welcome", 0, 0x80000001u, 0x99, 7, 190, false);
    CHECK(s.pending() == 0);
    auto all = read_all(s);
    CHECK(all.size() == 7);
    CHECK(all[0].name == "Alice" && (all[0].flags & kNamed) && !(all[0].flags & kOwn));
    CHECK(all[1].name == "Bob" && all[2].name == "Alice" && all[2].type == 1);
    CHECK((all[3].flags & kOwn) && all[3].name == "Me");
    CHECK((all[4].flags & kOwn) && all[4].name == "Me");
    CHECK(all[5].drawn == " Bob joined <3 \\o/" && (all[5].flags & kDrawn) && all[5].tag1 == kJoin);
    CHECK(!(all[6].flags & (kOwn | kNamed | kDrawn)));  // a server line spoken "by" the player is not the player's own
    // two equal lines: each drawing fills the oldest still waiting
    Store t;
    t.add(0, "gg", 0, 0, kAlice, 1, 0, false);
    t.add(0, "gg", 0, 0, kAlice, 2, 0, false);
    CHECK(t.pending() == 2);
    t.drawn(0, 0, 0, kAlice, false, "gg", "Alice", "", 1);
    CHECK(t.pending() == 0);  // the name is Alice's: both learn it (the second through the account)
}

static void test_pending_bounds() {
    Store s;
    s.add(0, "old", 0, 0, kAlice, 0, 0, false);
    CHECK(s.pending() == 1);
    // a minute without being drawn: it waits no more (a menu was open); later drawing does not reach it
    s.drawn(0, 0, 0, kBob, false, "x", "", "", kPendingMs + 1);
    CHECK(s.pending() == 0);
    // only the newest kPendingLines lines wait
    Store t;
    for (size_t i = 0; i < kPendingLines + 10; ++i) t.add(0, "l" + std::to_string(i), 0, 0, 1000 + i, 0, 0, false);
    CHECK(t.pending() == kPendingLines);
    // lines pushed out of the ring stop waiting too
    Store u(kMinLines);
    for (size_t i = 0; i < kMinLines + 5; ++i) u.add(0, "q", 0, 0, 5000 + i, 0, 0, false);
    CHECK(u.pending() <= kPendingLines);
    u.clear();
    CHECK(u.pending() == 0);
}

static std::string body(uint32_t id, size_t n) {
    std::string b(4, '\0');
    std::memcpy(b.data(), &id, 4);
    b.append(n, 'r');
    return b;
}

static void test_rich() {
    Store s;
    s.session(7);
    // the RichLine first (Kiln sends it before the line), then the line
    s.rich(7, 0x80000001u, body(0x80000001u, 10));
    s.add(4, "plain one", 0, 0x80000001u, 0, 0, 0, false);
    // the line first, then its RichLine
    s.add(4, "plain two", 0, 0x80000002u, 0, 0, 0, false);
    s.rich(7, 0x80000002u, body(0x80000002u, 20));
    // not a Kiln id, another link's line, or too big: not kept
    s.rich(7, 0x00000003u, body(3, 5));
    s.add(4, "vanilla", 0, 0, 0, 0, 0, false);
    auto all = read_all(s);
    CHECK(all.size() == 3);
    CHECK((all[0].flags & kRich) && all[0].rich == body(0x80000001u, 10));
    CHECK((all[1].flags & kRich) && all[1].rich.size() == 24);
    CHECK(!(all[2].flags & kRich));
    s.rich(7, 0x80000004u, std::string(kMaxRichBody + 1, 'x'));
    s.add(4, "big", 0, 0x80000004u, 0, 0, 0, false);
    CHECK(!(read_all(s).back().flags & kRich));
    // a body that waited on link 7 does not attach to link 8's line with the same id
    s.rich(7, 0x80000005u, body(0x80000005u, 4));
    s.session(8);
    s.add(4, "next server", 0, 0x80000005u, 0, 0, 0, false);
    CHECK(!(read_all(s).back().flags & kRich));
    // a line with a loca tag is never a Kiln line, whatever its tag2
    s.rich(8, 0x80000006u, body(0x80000006u, 4));
    s.add(4, "", kJoin, 0x80000006u, 0, 0, 0, false);
    CHECK(!(read_all(s).back().flags & kRich));
    // the byte budget: the oldest lines lose their bodies first
    Store b(kMaxLines);
    const size_t each = kMaxRichBody - 4;
    const size_t n = kRichBudget / (each + 4) + 10;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t id = 0x80000000u | static_cast<uint32_t>(i + 1);
        b.rich(0, id, body(id, each));
        b.add(4, "r", 0, id, 0, 0, 0, false);
    }
    CHECK(b.rich_bytes() <= kRichBudget);
    auto rows = read_all(b);
    CHECK(!(rows.front().flags & kRich) && (rows.back().flags & kRich));
    b.clear();
    CHECK(b.rich_bytes() == 0);
}

static void test_waiting_rich_budget() {
    Store s(kMaxLines);
    const size_t n = kRichBudget / kMaxRichBody;
    // Fill the attached budget, then receive bodies before their game chat lines arrive.
    for (size_t i = 0; i < n; ++i) {
        const uint32_t id = kIdBit | static_cast<uint32_t>(i + 1);
        s.rich(0, id, body(id, kMaxRichBody - 4));
        s.add(4, "attached", 0, id, 0, 0, 0, false);
    }
    CHECK(s.rich_bytes() == kRichBudget);
    for (size_t i = 0; i < n + 10; ++i) {
        const uint32_t id = kIdBit | static_cast<uint32_t>(n + i + 1);
        s.rich(0, id, body(id, kMaxRichBody - 4));
        CHECK(s.rich_bytes() <= kRichBudget);
    }
    // Replacing a waiting id must neither leak accounting nor count its old body twice.
    const uint32_t last = kIdBit | static_cast<uint32_t>(2 * n + 10);
    const size_t before = s.rich_bytes();
    s.rich(0, last, body(last, 10));
    CHECK(s.rich_bytes() == before - kMaxRichBody + 14);
    s.add(4, "newest", 0, last, 0, 0, 0, false);
    CHECK(s.at(s.size() - 1)->rich == body(last, 10));
    CHECK(s.rich_bytes() == before - kMaxRichBody + 14);  // waiting -> attached moves, not copies
    s.session(1);
    CHECK(s.rich_bytes() == 14);  // only the attached newest body remains
    s.clear();
    CHECK(s.rich_bytes() == 0);
}

static void test_markup() {
    CHECK(plain_from_markup("plain") == "plain");
    CHECK(plain_from_markup("<chatNameSelf>Me:</chatNameSelf> hi") == "Me: hi");
    CHECK(plain_from_markup("a \\< b \\\\ c \\x") == "a < b \\ c \\x");
    CHECK(plain_from_markup("<img info_circle>joined") == "joined");
    CHECK(plain_from_markup("cut <b unclosed") == "cut ");
    CHECK(plain_from_markup("tab\there\x7f") == "tabhere");
    CHECK(plain_from_markup(std::string(2000, 'z')).size() == kMaxDrawn);
    CHECK(plain_from_markup("\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9");  // cut at a character boundary
    CHECK(cut("abc", 5) == "abc" && cut("abcdef", 3) == "abc");
    CHECK(line_key(0, 0, 0, 1, "x") != line_key(0, 0, 0, 2, "x"));
    CHECK(line_key(0, 0, 0, 1, "x") != line_key(1, 0, 0, 1, "x"));
    CHECK(line_key(4, kJoin, 0, 1, "") != line_key(4, 0, 0, 1, ""));
    CHECK(switch_on(-1, true) && !switch_on(-1, false) && switch_on(1, false) && !switch_on(0, true));
}

static void test_local_lines() {
    Store s;
    s.add(4, "offline reply", 0, 0, 0, 0, 0, true);
    CHECK(read_all(s).front().flags & kLocal);
}

// GitHub #44 leftovers (0.2.0-dev.32.24): a line that runs a sensitive command (the built-in list, or a name the server
// marked) is not kept; names that arrive later take the lines already kept (the generation moves, the panel reloads), and
// paging goes on over the gap they leave.
static kui::chat_sensitive::Names names_of(const std::string& prefix, const std::vector<std::string>& names) {
    std::vector<uint8_t> w{static_cast<uint8_t>(prefix.size())};
    w.insert(w.end(), prefix.begin(), prefix.end());
    w.push_back(static_cast<uint8_t>(names.size()));
    w.push_back(0);
    for (const auto& n : names) {
        w.push_back(static_cast<uint8_t>(n.size()));
        w.insert(w.end(), n.begin(), n.end());
    }
    kui::chat_sensitive::Names out;
    CHECK(out.replace(w.data(), w.size()));
    return out;
}

static void test_sensitive() {
    Store s;
    s.add(0, "/login hunter2", 0, 0, kAlice, 1, 0, false);   // the built-in list: never kept
    s.add(0, "/AUTH x", 0, 0, kBob, 2, 0, false);
    CHECK(s.size() == 0);
    s.add(0, "before", 0, 0, kAlice, 3, 0, false);           // seq 1
    s.add(0, "/setpin 1234", 0, 0, kAlice, 4, 0, false);     // seq 2: kept, the server's names are not known yet
    s.add(0, "/vault open", 0, 0, kBob, 5, 0, false);        // seq 3
    s.add(4, "Bob joined.", 0, 0, kBob, 6, 0, false);        // seq 4
    s.add(0, "after", 0, 0, kAlice, 7, 0, false);            // seq 5
    CHECK(s.size() == 5);
    const uint32_t gen = s.generation();
    s.sensitive_names(names_of("/", {"setpin", "vault"}));
    CHECK(s.size() == 3 && s.generation() == gen + 1);       // taken out: the panel loads the log again
    auto all = read_all(s);
    CHECK(all.size() == 3 && all[0].text == "before" && all[1].text == "Bob joined." && all[2].text == "after");
    // paging over the gap: from a sequence number that was taken out, the next kept line
    auto from2 = read_all(s, 2);
    CHECK(from2.size() == 2 && from2.front().seq == 4);
    CHECK(read_all(s, 5).size() == 1 && read_all(s, 6).empty());
    // a later line of a sensitive command is not kept, in any case; the name as an argument is
    s.add(0, "/SetPin 9", 0, 0, kAlice, 8, 0, false);
    s.add(0, "/home vault", 0, 0, kAlice, 9, 0, false);
    CHECK(s.size() == 4 && read_all(s).back().text == "/home vault");
    // the same names again: nothing taken, the generation stays
    const uint32_t gen2 = s.generation();
    s.sensitive_names(names_of("/", {"setpin", "vault"}));
    CHECK(s.generation() == gen2 && s.size() == 4);
    // no server names (another server): its lines are kept again, the built-ins still not
    s.sensitive_names(kui::chat_sensitive::Names{});
    s.add(0, "/setpin 5", 0, 0, kAlice, 10, 0, false);
    s.add(0, "/password x", 0, 0, kAlice, 11, 0, false);
    CHECK(s.size() == 5 && read_all(s).back().text == "/setpin 5");
    // a loca-tag line's text is a tag, not typed text: never matched
    s.add(4, "/login", kJoin, 0, kBob, 12, 0, false);
    CHECK(s.size() == 6);
    // a rich body waiting for a line that is not kept does not stay behind
    Store r;
    r.sensitive_names(names_of("/", {"setpin"}));
    const uint32_t id = kIdBit | 7;
    std::string body(4, '\0');
    std::memcpy(body.data(), &id, 4);
    body += "rich";
    r.rich(0, id, body);
    CHECK(r.rich_bytes() == body.size());
    r.add(0, "/setpin 1", 0, id, kAlice, 1, 0, false);
    CHECK(r.size() == 0 && r.rich_bytes() == 0);
    // a line with a rich body, taken out later: its bytes go with it
    Store q;
    q.rich(0, id, body);
    q.add(0, "/setpin 1", 0, id, kAlice, 1, 0, false);
    CHECK(q.size() == 1 && q.rich_bytes() == body.size());
    q.sensitive_names(names_of("/", {"setpin"}));
    CHECK(q.size() == 0 && q.rich_bytes() == 0);
}

// Review 12-06 (chat-extras-fix): a rich body that arrives after its line was refused, or taken out, is dropped too: the
// store remembers the refused ids of the link (at most kRejectedIds, the oldest forgotten first) until the link changes.
// The line itself is matched by the same rule as the history (chat_history_test's sensitive_matching): quotes, escapes.
static void test_sensitive_rich_late() {
    const auto body_of = [](uint32_t id) {
        std::string body(4, '\0');
        std::memcpy(body.data(), &id, 4);
        return body + "rich";
    };
    const uint32_t a = kIdBit | 21, b = kIdBit | 22, c = kIdBit | 23;
    Store s;
    s.sensitive_names(names_of("/", {"setpin"}));
    s.add(0, "/\"setpin\" 1234", 0, a, kAlice, 1, 0, false);   // quoted: Kiln.Commands runs /setpin, so not kept
    s.add(0, "/set\\pin 1234", 0, b, kAlice, 2, 0, false);      // escaped: the same
    CHECK(s.size() == 0);
    s.rich(0, a, body_of(a));                                   // the bodies come after their refused lines: dropped
    s.rich(0, b, body_of(b));
    CHECK(s.rich_bytes() == 0);
    s.add(0, "/vault open", 0, c, kBob, 3, 0, false);           // kept: no names for it yet, its body not here yet
    CHECK(s.size() == 1);
    s.sensitive_names(names_of("/", {"setpin", "vault"}));       // taken out before its body came
    CHECK(s.size() == 0);
    s.rich(0, c, body_of(c));
    CHECK(s.rich_bytes() == 0);
    // another link: its ids are other lines, nothing remembered
    s.session(2);
    s.rich(2, a, body_of(a));
    CHECK(s.rich_bytes() == body_of(a).size());
    // bounded: past kRejectedIds refused ids, the oldest is forgotten (its body waits again, as any unknown id)
    Store t;
    t.sensitive_names(names_of("/", {"setpin"}));
    for (uint32_t i = 0; i <= kRejectedIds; ++i) t.add(0, "/setpin 1", 0, kIdBit | (100 + i), kAlice, i, 0, false);
    t.rich(0, kIdBit | (100 + kRejectedIds), body_of(kIdBit | (100 + kRejectedIds)));
    CHECK(t.rich_bytes() == 0);
    t.rich(0, kIdBit | 100, body_of(kIdBit | 100));
    CHECK(t.rich_bytes() == 8);
}

int main() {
    test_ring();
    test_page_bounds();
    test_separators();
    test_names_and_drawn();
    test_pending_bounds();
    test_rich();
    test_waiting_rich_budget();
    test_markup();
    test_local_lines();
    test_sensitive();
    test_sensitive_rich_late();
    std::printf("chat_log_test: %d checks passed\n", g_checks);
    return 0;
}
