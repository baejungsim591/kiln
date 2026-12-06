// SPDX-License-Identifier: MIT
// kiln.ui's chat log: the scrollback store (GitHub #44 phase 4, slice S4.1; out/chat-design/DESIGN.md 5). Pure and
// header-only (no Windows, no game memory): chat_log.cpp feeds it from its ChatLogAdd link and from the chat line
// renderer, and hands pages of it to Kiln.Ui (kiln.ui's internal chat_lines slot); the host test is
// tests/chat_log_test.cpp.
//
// Memory only (owner 12-02: the chat log is not kept after the game ends): nothing here touches a file or kiln.log.
//
// What goes in:
//  - add(): every line the client's chat took (the ChatLogAdd call of the client's server-line handler, or a line Kiln
//    adds itself with the local-line flag): type, text, tags, time. kiln-emf's link runs before kiln.ui's (kiln.ui's is
//    the last), so EMF's protocol lines, which it consumes, never get here.
//  - session(): the server link changed (a connect, a disconnect, another world): one separator line.
//  - rich(): a RichLine body for the current link: kept with the line whose tag2 is its id (either order).
//  - sensitive_names(): the commands the server marks sensitive (chat_sensitive.h): a line that runs one, or one of the
//    built-in list, is never kept (#44 leftovers, 0.2.0-dev.32.24); names that arrive later take the lines kept before.
//    Nor is its rich body, before or after the line (the link's refused ids are remembered, at most kRejectedIds).
//  - drawn(): a line the game drew (LineRender): the speaker's name for players' lines (types 0-3), the text the game
//    drew for a line whose text is a loca tag (tag1 != 0; join/leave, emotes), and whether it is the player's own line.
//    A name (and own) goes to every waiting line of that account; the drawn text to the waiting line that is this one
//    ({type, tag1, tag2, account, text}). Names are also kept per account, so a later line of a known speaker has its
//    name at once, and a line the game never drew (a menu was open) gets it when any line of that speaker is drawn
//    within kPendingMs.
// Out: read() packs the lines from a sequence number on (kiln_ui.h KilnUiChatLogPage / KilnUiChatLogRecord).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <algorithm>
#include <unordered_map>
#include <utility>

#include "chat_sensitive.h"

namespace kui::chat_log {

// Kiln's own limits (DESIGN 5), not game values.
inline constexpr size_t kMinLines = 200, kMaxLines = 10000, kDefaultLines = 2000;
inline constexpr size_t kMaxText = 1024;            // the game's own line limit (ChatLogAdd refuses more)
inline constexpr size_t kMaxName = 256;
inline constexpr size_t kMaxDrawn = 1024;
inline constexpr size_t kMaxRichBody = 16 * 1024;   // kiln:chatlines' message cap
inline constexpr size_t kRichBudget = 4u << 20;     // RichLine bytes kept in the whole log (older lines lose theirs)
inline constexpr size_t kRichWaiting = 512;         // bodies of the current link waiting for their line
inline constexpr size_t kRejectedIds = 512;         // ids of the current link's sensitive lines whose bodies are dropped
inline constexpr size_t kPendingLines = 64;         // the newest lines that may still learn a name or drawn text
inline constexpr uint64_t kPendingMs = 60 * 1000;
inline constexpr size_t kNames = 256;               // speakers' names kept per account
inline constexpr uint32_t kIdBit = 1u << 31;         // a Kiln line's tag2 (chat_rich_wire.h)

enum Kind : uint8_t { kLine = 0, kSeparator = 1 };
// Record flags (kiln_ui.h KILN_UI_CHAT_LOG_*).
inline constexpr uint8_t kOwn = 1, kNamed = 2, kDrawn = 4, kLocal = 8, kRich = 16;

// The players' line types: their text is spoken by someone (DESIGN 1.3: 0 text, 1 emote, 2 death, 3 ping).
constexpr bool spoken(uint8_t type) { return type <= 3; }

// FNV-1a 64.
inline uint64_t fnv(std::string_view s, uint64_t h = 0xcbf29ce484222325ull) {
    for (const unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ull;
    }
    return h;
}
template <class T>
uint64_t fnv_value(T v, uint64_t h) {  // an unsigned integer's bytes, low first
    for (size_t i = 0; i < sizeof(T); ++i) {
        h ^= static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
        h *= 0x100000001b3ull;
    }
    return h;
}
// The line's identity across the store and the renderer.
inline uint64_t line_key(uint8_t type, uint32_t tag1, uint32_t tag2, uint64_t account, std::string_view text) {
    uint64_t h = fnv(text);
    h = fnv_value(type, h);
    h = fnv_value(tag1, h);
    h = fnv_value(tag2, h);
    return fnv_value(account, h);
}

// The longest prefix of `s` of at most `cap` bytes that ends on a UTF-8 character boundary.
inline std::string_view cut(std::string_view s, size_t cap) {
    if (s.size() <= cap) return s;
    size_t n = cap;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

// The game's UI markup -> its plain text: tags (`<...>`, including <img ...>) dropped, `\<` and `\\` unescaped (the escape
// the game's LineEscape adds), control characters dropped. Bounded by `cap` bytes.
inline std::string plain_from_markup(std::string_view m, size_t cap = kMaxDrawn) {
    std::string out;
    out.reserve(m.size());
    for (size_t i = 0; i < m.size() && out.size() <= cap; ++i) {
        const char c = m[i];
        if (c == '\\' && i + 1 < m.size() && (m[i + 1] == '<' || m[i + 1] == '\\')) {
            out.push_back(m[++i]);
        } else if (c == '<') {
            const size_t end = m.find('>', i + 1);
            if (end == std::string_view::npos) break;  // an unclosed tag: the rest is markup
            i = end;
        } else if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7f) {
            out.push_back(c);
        }
    }
    return std::string(cut(out, cap));
}

struct Record {
    uint32_t seq = 0;
    uint8_t kind = kLine, type = 0, flags = 0;
    uint32_t tag1 = 0, tag2 = 0;
    uint64_t account = 0;
    uint64_t time_ms = 0;   // Unix time, milliseconds (the caller's clock)
    uint64_t added_ms = 0;  // kiln.ui's clock, for kPendingMs
    uint64_t key = 0;
    uint32_t link = 0;      // the server link it arrived on (rich bodies are per link)
    bool pending = false;   // may still learn its name or drawn text
    std::string text, name, drawn, rich;
};

// The page header and record layout of kiln_ui.h (KilnUiChatLogPage 32 bytes, KilnUiChatLogRecord 32 bytes + bytes,
// each record at a multiple of 8). Little-endian, as the ABI.
inline constexpr size_t kPageHeader = 32, kRecordHeader = 32;
struct Page {
    uint32_t count = 0, first = 0, next = 0, generation = 0, capacity = 0, bytes = 0;
};

inline size_t record_bytes(const Record& r) {
    const size_t n = kRecordHeader + r.text.size() + r.name.size() + r.drawn.size() + r.rich.size();
    return (n + 7) & ~size_t{7};
}

class Store {
public:
    explicit Store(size_t capacity = kDefaultLines) { set_capacity(capacity); }

    static size_t clamp_capacity(size_t n) { return n < kMinLines ? kMinLines : n > kMaxLines ? kMaxLines : n; }
    void set_capacity(size_t n) {
        cap_ = clamp_capacity(n);
        trim();
    }
    size_t capacity() const { return cap_; }
    size_t size() const { return lines_.size(); }
    uint32_t first() const { return lines_.empty() ? next_ : lines_.front().seq; }
    uint32_t next() const { return next_; }
    uint32_t generation() const { return generation_; }
    size_t rich_bytes() const { return rich_bytes_ + waiting_bytes_; }
    const Record* at(size_t i) const { return i < lines_.size() ? &lines_[i] : nullptr; }

    // A line the client's chat took. `local`: Kiln added it itself (the local-line flag).
    void add(uint8_t type, std::string_view text, uint32_t tag1, uint32_t tag2, uint64_t account, uint64_t time_ms,
             uint64_t now_ms, bool local) {
        if (tag1 == 0 && sensitive_.line(text)) {  // a sensitive command's line: kept nowhere, nor its rich body
            if (tag2 & kIdBit) reject(tag2);
            return;
        }
        Record r;
        r.kind = kLine;
        r.type = type;
        r.tag1 = tag1;
        r.tag2 = tag2;
        r.account = account;
        r.time_ms = time_ms;
        r.added_ms = now_ms;
        r.link = link_;
        r.text = std::string(cut(text, kMaxText));
        r.key = line_key(type, tag1, tag2, account, r.text);
        if (local) r.flags |= kLocal;
        if (spoken(type)) {
            if (const auto it = names_.find(account); it != names_.end()) r.name = it->second, r.flags |= kNamed;
            if (have_self_ && account == self_) r.flags |= kOwn;
        }
        r.pending = needs(r);
        if ((tag2 & kIdBit) && tag1 == 0) {
            if (const auto it = waiting_.find(tag2); it != waiting_.end()) {
                waiting_bytes_ -= it->second.size();
                attach(r, std::move(it->second));
                waiting_.erase(it);
            }
        }
        push(std::move(r));
        expire(now_ms);
    }

    // The commands the server marks sensitive (an empty set: the built-in list only). The lines of them kept so far go;
    // when any did, the generation moves (the panel loads the log again). Sequence numbers keep their gap.
    void sensitive_names(chat_sensitive::Names names) {
        sensitive_ = std::move(names);
        const size_t before = lines_.size();
        for (auto it = lines_.begin(); it != lines_.end();) {
            if (it->kind != kLine || it->tag1 != 0 || !sensitive_.line(it->text)) { ++it; continue; }
            if (it->pending) --pending_;
            rich_bytes_ -= it->rich.size();
            if ((it->tag2 & kIdBit) && it->link == link_) reject(it->tag2);  // its body may still come
            it = lines_.erase(it);
        }
        if (lines_.size() != before) ++generation_;
    }

    // The server link changed: one separator, unless the log is empty or ends with one. Bodies of the old link that
    // never found their line are dropped.
    void session(uint32_t link) {
        if (link == link_) return;
        link_ = link;
        waiting_.clear();
        waiting_bytes_ = 0;
        rejected_.clear();
        if (lines_.empty() || lines_.back().kind == kSeparator) return;
        Record r;
        r.kind = kSeparator;
        r.link = link;
        push(std::move(r));
    }
    uint32_t link() const { return link_; }

    // A RichLine body (its id first, as on the wire) for `link`'s line `id`: kept with that line, now or when it comes.
    void rich(uint32_t link, uint32_t id, std::string_view body) {
        if (!(id & kIdBit) || body.size() > kMaxRichBody) return;
        if (link != link_) session(link);
        if (std::find(rejected_.begin(), rejected_.end(), id) != rejected_.end()) return;  // a sensitive line's body
        for (auto it = lines_.rbegin(); it != lines_.rend() && it - lines_.rbegin() < static_cast<ptrdiff_t>(kRichWaiting); ++it) {
            if (it->kind == kSeparator) break;
            if (it->tag2 == id && it->tag1 == 0 && !(it->flags & kRich)) {
                attach(*it, std::string(body));
                budget();
                return;
            }
        }
        const auto old = waiting_.find(id);
        const size_t replaced = old == waiting_.end() ? 0 : old->second.size();
        if (waiting_.size() >= kRichWaiting || waiting_bytes_ - replaced + body.size() > kRichBudget) {
            waiting_.clear();  // a burst of bodies without lines: start over, within the shared byte budget too
            waiting_bytes_ = 0;
        } else {
            waiting_bytes_ -= replaced;
        }
        waiting_[id] = std::string(body);
        waiting_bytes_ += body.size();
        budget();
    }

    // The lines that may still learn something from the renderer (the hook does nothing while there are none).
    size_t pending() const { return pending_; }

    // A line the game drew: its fields, its speaker's name (raw, as the line has it), whether it is the player's own line,
    // and the markup the game drew. Learns the name per account, and fills the oldest pending line that matches.
    void drawn(uint8_t type, uint32_t tag1, uint32_t tag2, uint64_t account, bool own, std::string_view text,
               std::string_view name, std::string_view markup, uint64_t now_ms) {
        const std::string_view speaker = cut(name, kMaxName);
        if (spoken(type)) {
            if (own && !(have_self_ && self_ == account)) {
                have_self_ = true;
                self_ = account;
            }
            if (!speaker.empty()) learn(account, speaker);
        }
        expire(now_ms);
        if (pending_ == 0) return;
        const size_t from = lines_.size() > kPendingLines ? lines_.size() - kPendingLines : 0;
        // the speaker's other waiting lines learn the name (and own) too
        if (spoken(type) && !speaker.empty())
            for (size_t i = from; i < lines_.size() && pending_ > 0; ++i) {
                Record& r = lines_[i];
                if (!r.pending || r.account != account || !spoken(r.type)) continue;
                if (own) r.flags |= kOwn;
                if (!(r.flags & kNamed)) r.name = std::string(speaker), r.flags |= kNamed;
                settle(r);
            }
        if (tag1 == 0 || pending_ == 0) return;
        // a loca-tag line: the oldest waiting line that is this one gets the text the game drew
        const uint64_t key = line_key(type, tag1, tag2, account, cut(text, kMaxText));
        for (size_t i = from; i < lines_.size(); ++i) {
            Record& r = lines_[i];
            if (!r.pending || r.key != key || (r.flags & kDrawn)) continue;
            r.drawn = plain_from_markup(markup);
            if (!r.drawn.empty()) r.flags |= kDrawn;
            settle(r);
            return;
        }
    }

    // Empties the log (the player's Clear); sequence numbers go on, the generation moves.
    void clear() {
        lines_.clear();
        waiting_.clear();
        waiting_bytes_ = 0;
        names_.clear();
        rich_bytes_ = 0;
        pending_ = 0;
        ++generation_;
    }

    // Packs the lines with seq >= `from` (oldest first) into `out` after the page header, as many whole records as fit in
    // `cap` bytes. A sequence number older than the oldest kept starts at the oldest. Returns the header's values.
    Page read(uint32_t from, uint8_t* out, size_t cap) const {
        Page p;
        p.first = first();
        p.next = next_;
        p.generation = generation_;
        p.capacity = static_cast<uint32_t>(cap_);
        if (!out || cap < kPageHeader) return p;
        size_t at = kPageHeader;
        // sequence numbers only grow, with gaps where sensitive lines were taken out (sensitive_names)
        size_t i = static_cast<size_t>(std::lower_bound(lines_.begin(), lines_.end(), from,
                                                        [](const Record& r, uint32_t seq) { return r.seq < seq; }) -
                                       lines_.begin());
        for (; i < lines_.size(); ++i) {
            const Record& r = lines_[i];
            const size_t n = record_bytes(r);
            if (n > cap - at) break;
            write(r, out + at);
            at += n;
            ++p.count;
        }
        p.bytes = static_cast<uint32_t>(at - kPageHeader);
        put32(out + 0, kPageHeader);
        put32(out + 4, p.count);
        put32(out + 8, p.first);
        put32(out + 12, p.next);
        put32(out + 16, p.generation);
        put32(out + 20, p.capacity);
        put32(out + 24, p.bytes);
        put32(out + 28, 0);
        return p;
    }

private:
    static bool needs(const Record& r) {
        return r.kind == kLine && ((spoken(r.type) && !(r.flags & kNamed)) || (r.tag1 != 0 && !(r.flags & kDrawn)));
    }
    void settle(Record& r) {
        if (r.pending && !needs(r)) {
            r.pending = false;
            --pending_;
        }
    }
    void unpend(Record& r) {
        if (r.pending) {
            r.pending = false;
            --pending_;
        }
    }
    // Lines too old to be drawn soon learn nothing more (their names come from the account names at add time).
    void expire(uint64_t now_ms) {
        if (pending_ == 0) return;
        const size_t keep_from = lines_.size() > kPendingLines ? lines_.size() - kPendingLines : 0;
        for (size_t i = 0; i < lines_.size() && pending_ > 0; ++i) {
            Record& r = lines_[i];
            if (r.pending && (i < keep_from || now_ms - r.added_ms > kPendingMs)) unpend(r);
        }
    }
    void forget_waiting(uint32_t id) {
        if (const auto it = waiting_.find(id); it != waiting_.end()) {
            waiting_bytes_ -= it->second.size();
            waiting_.erase(it);
        }
    }
    // A sensitive line's rich id: its body, waiting or still to come on this link, is dropped (the oldest id forgotten
    // past kRejectedIds).
    void reject(uint32_t id) {
        forget_waiting(id);
        if (std::find(rejected_.begin(), rejected_.end(), id) != rejected_.end()) return;
        if (rejected_.size() >= kRejectedIds) rejected_.pop_front();
        rejected_.push_back(id);
    }
    void learn(uint64_t account, std::string_view name) {
        if (const auto it = names_.find(account); it != names_.end()) {
            if (it->second != name) it->second = std::string(name);
            return;
        }
        if (names_.size() >= kNames) names_.clear();  // rare: more speakers than kNames; relearned as they are drawn
        names_.emplace(account, std::string(name));
    }
    void attach(Record& r, std::string body) {
        if (body.size() > kMaxRichBody) return;
        rich_bytes_ += body.size();
        r.rich = std::move(body);
        r.flags |= kRich;
    }
    // The oldest lines lose their RichLine bodies while the log holds more than kRichBudget of them.
    void budget() {
        for (size_t i = 0; i < lines_.size() && rich_bytes() > kRichBudget; ++i) {
            Record& r = lines_[i];
            if (!(r.flags & kRich)) continue;
            rich_bytes_ -= r.rich.size();
            std::string().swap(r.rich);
            r.flags &= static_cast<uint8_t>(~kRich);
        }
    }
    void push(Record r) {
        r.seq = next_++;
        if (r.pending) ++pending_;
        lines_.push_back(std::move(r));
        trim();
        budget();
    }
    void trim() {
        while (lines_.size() > cap_) {
            Record& r = lines_.front();
            if (r.pending) --pending_;
            rich_bytes_ -= r.rich.size();
            lines_.pop_front();
        }
    }
    static void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
    static void put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
    static void write(const Record& r, uint8_t* p) {
        std::memset(p, 0, record_bytes(r));
        put32(p + 0, r.seq);
        p[4] = r.kind;
        p[5] = r.type;
        p[6] = r.flags;
        put32(p + 8, r.tag1);
        put32(p + 12, r.tag2);
        std::memcpy(p + 16, &r.time_ms, 8);
        put16(p + 24, static_cast<uint16_t>(r.text.size()));
        put16(p + 26, static_cast<uint16_t>(r.name.size()));
        put16(p + 28, static_cast<uint16_t>(r.drawn.size()));
        put16(p + 30, static_cast<uint16_t>(r.rich.size()));
        uint8_t* q = p + kRecordHeader;
        for (const std::string* s : {&r.text, &r.name, &r.drawn, &r.rich}) {
            std::memcpy(q, s->data(), s->size());
            q += s->size();
        }
    }

    size_t cap_ = kDefaultLines;
    std::deque<Record> lines_;
    std::unordered_map<uint32_t, std::string> waiting_;  // RichLine bodies of the current link without their line yet
    std::unordered_map<uint64_t, std::string> names_;    // account -> the speaker's name as the game's line has it
    chat_sensitive::Names sensitive_;                    // the commands whose lines are not kept
    std::deque<uint32_t> rejected_;                      // their rich ids on the current link (reject), oldest first
    uint32_t next_ = 1, generation_ = 0, link_ = 0;
    size_t rich_bytes_ = 0, waiting_bytes_ = 0, pending_ = 0;
    bool have_self_ = false;
    uint64_t self_ = 0;
};

// A switch: the environment's 1 or 0 wins (env < 0: unset), else kiln.json's value.
constexpr bool switch_on(int env, bool json) { return env >= 0 ? env == 1 : json; }

}  // namespace kui::chat_log
