// SPDX-License-Identifier: MIT
// kiln.abilities: the impact pool watch's pure parts (since 0.2.0-dev.29.19; inbox 116). The game takes every impact's
// stack, hit memory and collision arrays from one 16 MiB allocator per ImpactSystem; once it is full each new impact
// fails ("[impact] Impact System could not allocate impact (collisions)"), hits are lost, the world crawls and the game
// can crash. The watch reads the pool's counters, warns in kiln.log at 50/75/90 % and names the programs that fill it
// (impact_watch.cpp; layout and evidence: docs/re/impact.md "The impact memory pool"). Everything here is plain C++ so
// a host test drives it (tests/impact_watch_test.cpp): no Windows, no game memory, no allocation.
#pragma once
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace kab::iw {

// ---- one reading of the pool: five numbers ----
struct Reading {
    uint64_t used;       // allocator bytes in use
    uint64_t peak;       // the allocator's peak bytes
    uint64_t capacity;   // the allocator's size (16 MiB on every build seen)
    uint64_t live;       // live impact instances (the slot pool's count)
    uint64_t live_peak;  // their peak
};

// The check made once per ImpactSystem before the watch trusts its offsets: a capacity that is a power of two between
// 1 MiB and 1 GiB, used <= peak <= capacity, live <= live_peak < 2^24. Anything else: the layout is not the one the
// offsets were read from, and the watch stays off for that world.
enum class Layout { Ok, BadCapacity, UsedOverCapacity, PeakUnderUsed, LiveOverPeak };
inline Layout check_layout(const Reading& r) {
    constexpr uint64_t kMin = 1ull << 20, kMax = 1ull << 30;
    if (r.capacity < kMin || r.capacity > kMax || (r.capacity & (r.capacity - 1)) != 0) return Layout::BadCapacity;
    if (r.used > r.capacity || r.peak > r.capacity) return Layout::UsedOverCapacity;
    if (r.peak < r.used) return Layout::PeakUnderUsed;
    if (r.live > r.live_peak || r.live_peak >= (1ull << 24)) return Layout::LiveOverPeak;
    return Layout::Ok;
}
inline const char* layout_text(Layout l) {
    switch (l) {
        case Layout::Ok: return "ok";
        case Layout::BadCapacity: return "the capacity is not a power of two between 1 MiB and 1 GiB";
        case Layout::UsedOverCapacity: return "bytes in use (or their peak) exceed the capacity";
        case Layout::PeakUnderUsed: return "the peak is below the bytes in use";
        case Layout::LiveOverPeak: return "live instances exceed their peak (or the peak is absurd)";
    }
    return "?";
}
inline double used_pct(const Reading& r) { return r.capacity ? static_cast<double>(r.used) * 100.0 / static_cast<double>(r.capacity) : 0.0; }
inline double peak_pct(const Reading& r) { return r.capacity ? static_cast<double>(r.peak) * 100.0 / static_cast<double>(r.capacity) : 0.0; }

// ---- warnings: each level once per session; one "recovered" line when it falls under 40 % after reaching 75 % ----
enum : uint32_t { kNone = 0, kWarn50 = 1, kWarn75 = 2, kWarn90 = 4, kRecovered = 8 };
struct Thresholds {
    bool w50 = false, w75 = false, w90 = false, recovered = false;
    // The events of one reading (several levels at once when the pool jumped past them between two readings).
    uint32_t step(double pct) {
        uint32_t ev = kNone;
        if (pct >= 50.0 && !w50) w50 = true, ev |= kWarn50;
        if (pct >= 75.0 && !w75) w75 = true, ev |= kWarn75;
        if (pct >= 90.0 && !w90) w90 = true, ev |= kWarn90;
        if (w75 && !recovered && pct < 40.0) recovered = true, ev |= kRecovered;
        return ev;
    }
    void reset() { *this = Thresholds{}; }
};
inline int highest(uint32_t ev) { return (ev & kWarn90) ? 90 : (ev & kWarn75) ? 75 : (ev & kWarn50) ? 50 : 0; }

// ---- live instances per program: a fixed open-addressing table (N a power of two), filled by one walk ----
struct Top {
    uint32_t id;
    uint32_t count;
};
template <size_t N>
struct ProgramCounts {
    static_assert(N >= 2 && (N & (N - 1)) == 0, "N: a power of two");
    uint32_t ids[N] = {};
    uint32_t counts[N] = {};  // 0 = free
    size_t n = 0;
    uint32_t sum = 0, over = 0;
    void clear() {
        std::fill(std::begin(counts), std::end(counts), 0u);
        n = 0;
        sum = over = 0;
    }
    void add(uint32_t id) {
        ++sum;
        size_t i = (id * 0x9E3779B1u) & (N - 1);
        for (size_t p = 0; p < N; ++p, i = (i + 1) & (N - 1)) {
            if (counts[i] && ids[i] == id) {
                ++counts[i];
                return;
            }
            if (!counts[i]) {
                if (n == N) break;
                ids[i] = id;
                counts[i] = 1;
                ++n;
                return;
            }
        }
        ++over;  // more distinct programs than the table holds
    }
    // The k with the most instances, most first; ties: the lower id first. Returns how many were written.
    size_t top(Top* out, size_t k) const {
        size_t got = 0;
        for (size_t i = 0; i < N; ++i) {
            if (!counts[i]) continue;
            const Top t{ids[i], counts[i]};
            size_t pos = got;
            while (pos > 0 && (out[pos - 1].count < t.count || (out[pos - 1].count == t.count && out[pos - 1].id > t.id))) {
                if (pos < k) out[pos] = out[pos - 1];
                --pos;
            }
            if (pos < k) {
                out[pos] = t;
                if (got < k) ++got;
            }
        }
        return got;
    }
    uint32_t total() const { return sum; }
    size_t distinct() const { return n; }
    uint32_t overflow() const { return over; }
};

// ---- the K oldest of a stream (smallest creation time first; unknown ages after every known one, first seen first) ----
constexpr int64_t kUnknownAge = INT64_MAX;
struct Aged {
    uint64_t key;  // what the caller needs to find the instance again (its slot address)
    int64_t t;     // creation time, or kUnknownAge
};
template <size_t K>
struct OldestK {
    Aged v[K] = {};
    size_t n = 0;
    void clear() { n = 0; }
    void offer(uint64_t key, int64_t t) {
        size_t pos = n;
        while (pos > 0 && v[pos - 1].t > t) --pos;  // strictly older moves ahead; equal times keep arrival order
        if (pos >= K) return;
        const size_t last = n < K ? n : K - 1;
        for (size_t i = last; i > pos; --i) v[i] = v[i - 1];
        v[pos] = Aged{key, t};
        if (n < K) ++n;
    }
    size_t size() const { return n; }
    Aged at(size_t i) const { return v[i]; }
};

// ---- creation times: a fixed, lock-free table the game's job threads write in createImpactInstance ----
// key: (system index << 32) | the id's slot part (the low 24 bits: block and slot; the top byte is the slot's
// generation), so a reused slot overwrites its entry and the table never holds more keys than the pools have slots.
// stamp: (creation time in ms, 32-bit wrapping) << 32 | the full id, one atomic word, so a reader never sees the time
// of one instance with the id of another. A reader trusts an entry only when its id is the instance's current id.
inline uint64_t key_of(uint32_t system_index, uint32_t id) { return (static_cast<uint64_t>(system_index) << 32) | (id & 0x00FFFFFFu); }
inline uint64_t make_stamp(uint32_t ms, uint32_t id) { return (static_cast<uint64_t>(ms) << 32) | id; }
inline uint32_t stamp_id(uint64_t s) { return static_cast<uint32_t>(s); }
inline uint32_t stamp_ms(uint64_t s) { return static_cast<uint32_t>(s >> 32); }
inline uint32_t age_ms(uint32_t then, uint32_t now) { return now - then; }  // modulo 2^32: right across the clock's wrap

template <size_t N, size_t Probe>
struct AgeTable {
    static_assert(N >= 2 && (N & (N - 1)) == 0 && Probe >= 1 && Probe <= N, "N: a power of two");
    static constexpr uint64_t kEmpty = 0, kTomb = ~0ull;  // system index 0 is never used, so no key is 0 or ~0
    struct Entry {
        std::atomic<uint64_t> key{kEmpty};
        std::atomic<uint64_t> stamp{0};
    };
    Entry e[N];
    std::atomic<uint64_t> refused{0};

    static size_t home(uint64_t k) {
        k ^= k >> 33;
        k *= 0xff51afd7ed558ccdull;
        k ^= k >> 33;
        return static_cast<size_t>(k & (N - 1));
    }
    // Any thread, never blocks: the key's entry gets the stamp (an existing entry, else the first tombstone or empty
    // slot of its probe window). False when the window is full of other keys (counted in full()).
    bool insert_id(uint64_t key, uint32_t id, uint32_t ms) { return put(key, make_stamp(ms, id)); }
    bool insert(uint64_t key, uint32_t ms) { return insert_id(key, static_cast<uint32_t>(key), ms); }  // tests: id = slot part
    const Entry* find(uint64_t key) const {
        size_t i = home(key);
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1)) {
            const uint64_t k = e[i].key.load(std::memory_order_acquire);
            if (k == key) return &e[i];
            if (k == kEmpty) return nullptr;
        }
        return nullptr;
    }
    size_t slot_of(uint64_t key) const {
        const Entry* x = find(key);
        return x ? static_cast<size_t>(x - e) : N;
    }
    void remove(uint64_t key) {
        if (const Entry* x = find(key)) const_cast<Entry*>(x)->key.store(kTomb, std::memory_order_release);
    }
    // Tombstones every entry of one system (its world ended: a new session starts with nothing).
    void clear_system(uint32_t system_index) {
        for (auto& x : e) {
            uint64_t k = x.key.load(std::memory_order_acquire);
            if (k != kEmpty && k != kTomb && (k >> 32) == system_index) x.key.compare_exchange_strong(k, kTomb);
        }
    }
    size_t used() const {
        size_t c = 0;
        for (const auto& x : e) {
            const uint64_t k = x.key.load(std::memory_order_relaxed);
            c += k != kEmpty && k != kTomb;
        }
        return c;
    }
    uint64_t full() const { return refused.load(std::memory_order_relaxed); }

private:
    bool put(uint64_t key, uint64_t stamp) {
        size_t i = home(key), tomb = N;
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1)) {
            uint64_t k = e[i].key.load(std::memory_order_acquire);
            if (k == key) {
                e[i].stamp.store(stamp, std::memory_order_release);
                return true;
            }
            if (k == kTomb) {
                if (tomb == N) tomb = i;
                continue;
            }
            if (k == kEmpty) {
                if (claim(tomb != N ? tomb : i, tomb != N ? kTomb : kEmpty, key, stamp)) return true;
                if (claim(i, kEmpty, key, stamp)) return true;  // the tombstone went to another writer: this slot then
                k = e[i].key.load(std::memory_order_acquire);
                if (k == key) {  // another writer claimed it for the same key just now
                    e[i].stamp.store(stamp, std::memory_order_release);
                    return true;
                }
            }
        }
        if (tomb != N && claim(tomb, kTomb, key, stamp)) return true;
        refused.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    bool claim(size_t i, uint64_t expect, uint64_t key, uint64_t stamp) {
        if (!e[i].key.compare_exchange_strong(expect, key, std::memory_order_acq_rel)) return false;
        e[i].stamp.store(stamp, std::memory_order_release);
        return true;
    }
};

// ---- <game>/kiln/control/impacts: "dump" (once, while the game runs) or "off" (no watch) ----
enum class Control { None, Dump, Off };
inline Control parse_control(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    auto is = [&](std::string_view w) {
        if (b - a != w.size()) return false;
        for (size_t i = 0; i < w.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(s[a + i])) != w[i]) return false;
        return true;
    };
    return is("dump") ? Control::Dump : is("off") ? Control::Off : Control::None;
}

// ==== since 0.2.0-dev.31.33 (kiln#116, Fuzen777): who made each instance, and the ones the game can no longer end ====
// How an instance ends (docs/re/impact.md section 10, "How an instance ends"): its entity's Impact component
// {program +0 (16 B), programId +0x10, impactId +0x14} is what the game ends it through. The component's destroy
// callback (registered for keen::ecs::Impact at world setup) and impact_cleanup (an instance that ran DSELF) put the
// impactId on the ImpactSystem's pending list and set ShutdownScheduled; impact_simulation drains that list at the start
// of its next run: the shutdown code runs, the memory is freed, the slot goes back to the pool. An instance whose entity
// is gone, or whose entity's Impact now holds another instance, is on no list and never will be: it stays for the
// session. That is the leak of kiln#116.
constexpr uint8_t kShutdownScheduled = 0x80;  // keen::impact::Flags::ShutdownSheduled (instance +0x1F2)
constexpr uint32_t kImpactComponent = 0xd6086b0du;  // keen::ecs::Impact (FNV-1a-32 of the name)
enum class Fate : uint8_t { Owned, Ending, Replaced, Gone };
// flags: the instance's; have_impact: its entity has an Impact component; impact_id: that component's impactId.
inline Fate fate_of(uint8_t flags, bool have_impact, uint32_t impact_id, uint32_t id) {
    if (flags & kShutdownScheduled) return Fate::Ending;
    if (!have_impact) return Fate::Gone;
    return impact_id == id ? Fate::Owned : Fate::Replaced;
}
inline bool orphaned(Fate f) { return f == Fate::Gone || f == Fate::Replaced; }
inline const char* fate_text(Fate f) {
    switch (f) {
        case Fate::Owned: return "its impact entity runs it";
        case Fate::Ending: return "ending (on the game's end list)";
        case Fate::Replaced: return "its impact entity runs another instance";
        case Fate::Gone: return "impact entity gone";
    }
    return "?";
}

// ---- the creation ring: what createImpactInstance's detour saw, for the world's thread to look at in its next Pre ----
// Writers: the game's job threads, wait-free (one fetch_add, one compare-exchange, five stores; no lock, no
// allocation). One reader per ring. seq of slot t % N: 2t+1 while ticket t is written, 2t+2 when it is done; a reader N
// behind loses the oldest. A writer claims its slot only from a finished, older ticket's seq, so one writer at a time
// writes a slot: a ticket whose slot another lap's writer holds is dropped (the reader counts it lost) rather than
// written over that one's fields, which a reader would then take as one creation made of two (review of kiln#116: with
// a plain store a lap in flight tore entries; tests/impact_watch_test.cpp test_made_ring_laps).
struct Made {
    uint32_t id, program, entity, ms;
};
template <size_t N>
struct MadeRing {
    static_assert(N >= 2 && (N & (N - 1)) == 0, "N: a power of two");
    struct Slot {
        std::atomic<uint64_t> seq{0};
        std::atomic<uint32_t> id{0}, program{0}, entity{0}, ms{0};
    };
    Slot s[N];
    std::atomic<uint64_t> head{0};
    void push(uint32_t id, uint32_t program, uint32_t entity, uint32_t ms) {
        const uint64_t t = head.fetch_add(1, std::memory_order_relaxed);
        Slot& x = s[t & (N - 1)];
        uint64_t was = x.seq.load(std::memory_order_relaxed);
        if ((was & 1) || was > 2 * t || !x.seq.compare_exchange_strong(was, 2 * t + 1, std::memory_order_relaxed))
            return;  // another lap's writer has the slot (or a later ticket wrote it): this one is lost
        std::atomic_thread_fence(std::memory_order_release);
        x.id.store(id, std::memory_order_relaxed);
        x.program.store(program, std::memory_order_relaxed);
        x.entity.store(entity, std::memory_order_relaxed);
        x.ms.store(ms, std::memory_order_relaxed);
        x.seq.store(2 * t + 2, std::memory_order_release);
    }
};
template <size_t N>
struct MadeReader {
    uint64_t tail = 0, lost = 0;
    // The next creation in order; false: none yet (or the next one is still being written: next time).
    bool pop(MadeRing<N>& r, Made* out) {
        for (;;) {
            const uint64_t h = r.head.load(std::memory_order_acquire);
            if (tail >= h) return false;
            if (h - tail > N) {
                lost += h - N - tail;
                tail = h - N;
            }
            auto& x = r.s[tail & (N - 1)];
            const uint64_t want = 2 * tail + 2, s1 = x.seq.load(std::memory_order_acquire);
            if (s1 == want) {
                const Made m{x.id.load(std::memory_order_relaxed), x.program.load(std::memory_order_relaxed),
                             x.entity.load(std::memory_order_relaxed), x.ms.load(std::memory_order_relaxed)};
                std::atomic_thread_fence(std::memory_order_acquire);
                if (x.seq.load(std::memory_order_relaxed) == want) {
                    *out = m;
                    ++tail;
                    return true;
                }
            } else if (s1 < want) {
                return false;  // its writer has the ticket and has not finished
            }
            ++lost;  // a later ticket took the slot while this one was read
            ++tail;
        }
    }
};
// Sampled resolution: of `queued` creations popped in one Pre, which are looked at with a budget of `budget` (an even
// stride from the first); every one while they fit.
inline bool sample(uint64_t i, uint64_t queued, uint32_t budget) {
    if (!budget) return false;
    if (queued <= budget) return true;
    const uint64_t stride = (queued + budget - 1) / budget;
    return i % stride == 0;
}
constexpr uint32_t kNever = UINT32_MAX;
// Milliseconds from `then` to `now` on the wrapping 32-bit clock; kNever stays kNever, and so does a `then` after `now`
// (a teleport reported in the Post of the step that made the instance).
inline uint32_t since(uint32_t now, uint32_t then) {
    return then == kNever || static_cast<int32_t>(now - then) < 0 ? kNever : now - then;
}

// ---- makers: (the hit entity's template, its hierarchy root's template) pairs, interned; index 0 = not sampled ----
template <size_t N>
struct MakerSet {
    static_assert(N >= 2, "N: at least one maker");
    uint8_t h[N][16] = {}, r[N][16] = {};
    uint32_t n = 1, over = 0;
    uint16_t intern(const uint8_t hit[16], const uint8_t root[16]) {
        for (uint32_t i = 1; i < n; ++i)
            if (std::memcmp(h[i], hit, 16) == 0 && std::memcmp(r[i], root, 16) == 0) return static_cast<uint16_t>(i);
        if (n == N) return ++over, 0;
        std::memcpy(h[n], hit, 16);
        std::memcpy(r[n], root, 16);
        return static_cast<uint16_t>(n++);
    }
    const uint8_t* hit(uint32_t i) const { return h[i < n ? i : 0]; }
    const uint8_t* root(uint32_t i) const { return r[i < n ? i : 0]; }
    uint32_t size() const { return n; }
    void clear() { n = 1, over = 0; }
};

// ---- one instance's maker, looked at in the Pre after its creation (one world's thread only) ----
struct MadeInfo {
    uint16_t maker = 0;      // MakerSet index (0: none known)
    uint8_t first = 0;       // Fate at that first look
    uint8_t has_pos = 0;
    uint32_t root = 0;       // the hit entity's ImpactHierarchy root
    float pos[3] = {};       // the hit entity's position then (metres)
    uint32_t after_load = kNever, after_teleport = kNever;  // ms from the world's start / the last teleport to the creation
};
// Keyed like the age table (system and slot, key_of): a reused slot's new instance takes its entry; the full id is
// checked on every get. A full probe window gives up its home entry (counted in evicted).
template <size_t N, size_t Probe>
struct InfoTable {
    static_assert(N >= 2 && (N & (N - 1)) == 0 && Probe >= 1 && Probe <= N, "N: a power of two");
    struct Entry {
        uint64_t key = 0;  // 0: free (system index 0 is never used)
        uint32_t id = 0;
        MadeInfo v;
    };
    Entry e[N];
    uint64_t evicted = 0;
    static size_t home(uint64_t k) {
        k ^= k >> 33;
        k *= 0xc4ceb9fe1a85ec53ull;
        k ^= k >> 33;
        return static_cast<size_t>(k & (N - 1));
    }
    void put(uint64_t key, uint32_t id, const MadeInfo& v) {
        size_t i = home(key), free = N;
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1)) {
            if (e[i].key == key) return void(e[i] = Entry{key, id, v});
            if (!e[i].key && free == N) free = i;
        }
        if (free == N) ++evicted, free = home(key);
        e[free] = Entry{key, id, v};
    }
    const MadeInfo* get(uint64_t key, uint32_t id) const {
        size_t i = home(key);
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1))
            if (e[i].key == key) return e[i].id == id ? &e[i].v : nullptr;
        return nullptr;
    }
    size_t used() const {
        size_t c = 0;
        for (const auto& x : e) c += x.key != 0;
        return c;
    }
    void clear() {
        for (auto& x : e) x = Entry{};
        evicted = 0;
    }
};

// ---- orphaned instances by (program, maker): a fixed open-addressing table, filled by one walk ----
struct PairTop {
    uint32_t program;
    uint16_t maker;
    uint32_t count;
};
template <size_t N>
struct PairCounts {
    static_assert(N >= 2 && (N & (N - 1)) == 0, "N: a power of two");
    uint64_t keys[N] = {};
    uint32_t counts[N] = {};  // 0 = free
    size_t n = 0;
    uint32_t sum = 0, over = 0;
    void clear() {
        std::fill(std::begin(counts), std::end(counts), 0u);
        n = 0;
        sum = over = 0;
    }
    void add(uint32_t program, uint16_t maker) {
        ++sum;
        const uint64_t k = (static_cast<uint64_t>(program) << 16) | maker;
        size_t i = static_cast<size_t>((k * 0x9E3779B97F4A7C15ull) >> 40) & (N - 1);
        for (size_t p = 0; p < N; ++p, i = (i + 1) & (N - 1)) {
            if (counts[i] && keys[i] == k) return void(++counts[i]);
            if (!counts[i]) {
                if (n == N) break;
                keys[i] = k, counts[i] = 1, ++n;
                return;
            }
        }
        ++over;
    }
    // The k largest, largest first; ties: the lower (program, maker) first.
    size_t top(PairTop* out, size_t k) const {
        size_t got = 0;
        for (size_t i = 0; i < N; ++i) {
            if (!counts[i]) continue;
            const PairTop t{static_cast<uint32_t>(keys[i] >> 16), static_cast<uint16_t>(keys[i] & 0xffff), counts[i]};
            auto before = [](const PairTop& a, const PairTop& b) {
                return a.count > b.count || (a.count == b.count && (a.program < b.program || (a.program == b.program && a.maker < b.maker)));
            };
            size_t pos = got;
            while (pos > 0 && before(t, out[pos - 1])) {
                if (pos < k) out[pos] = out[pos - 1];
                --pos;
            }
            if (pos < k) {
                out[pos] = t;
                if (got < k) ++got;
            }
        }
        return got;
    }
    uint32_t total() const { return sum; }
    size_t distinct() const { return n; }
    uint32_t overflow() const { return over; }
};

// ---- the second look (kiln#116): the instances one Pre looked at, again at the next Pre ----
// A second look records whether an instance that belonged to its impact entity at the first look still does. If the
// impact entity now runs another instance, this instance is orphaned; the observation does not identify the cause.
// In particular, a full command buffer only delays ImpactInitialized: impact_initialize re-queues that tag rather
// than creating another instance while the current one is live and Initialized (docs/re/impact.md section 10).
constexpr uint32_t kImpactInitialized = 0xadf19f25u;  // keen::ecs::ImpactInitialized (FNV-1a-32 of the name)
struct Again {
    uint32_t id, entity, program;
    uint16_t maker;
    uint8_t marked;  // the entity carried ImpactInitialized at the first look
};
// Two halves, swapped at each Pre (one world's thread): the half the last Pre filled is read, the other one filled.
template <size_t N>
struct AgainList {
    Again v[2][N] = {};
    uint32_t n[2] = {0, 0}, cur = 0;
    uint64_t over = 0;
    void push(const Again& a) {
        if (n[cur] == N) return void(++over);
        v[cur][n[cur]++] = a;
    }
    // The last Pre's list (valid until the next swap); this Pre's starts empty.
    const Again* swap(uint32_t* count) {
        const uint32_t last = cur;
        cur ^= 1;
        n[cur] = 0;
        *count = n[last];
        return v[last];
    }
    void clear() { n[0] = n[1] = 0, over = 0; }
};

// ---- the orphan cleanup (kiln.json "impacts": {"orphanCleanup": true}; off by default) ----
// Instances seen orphaned by the counts (one world's thread): since when. An instance that is not seen orphaned in a
// count drops out (prune), so its time starts again if it is orphaned later; a full probe window tracks no more (and
// so ends none of them) rather than drop the time of one it tracks.
template <size_t N, size_t Probe>
struct Suspects {
    static_assert(N >= 2 && (N & (N - 1)) == 0 && Probe >= 1 && Probe <= N, "N: a power of two");
    struct Entry {
        uint64_t key = 0;  // 0: free
        uint32_t id = 0, since = 0, gen = 0;
    };
    Entry e[N];
    uint64_t full = 0;
    static size_t home(uint64_t k) {
        k ^= k >> 31;
        k *= 0x9E3779B97F4A7C15ull;
        k ^= k >> 29;
        return static_cast<size_t>(k & (N - 1));
    }
    // The instance (key, id) is orphaned in count `gen` at `now`: how long it has been (0 the first time; kNever when
    // the table has no room for it).
    uint32_t seen(uint64_t key, uint32_t id, uint32_t now, uint32_t gen) {
        size_t i = home(key), free = N;
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1)) {
            Entry& x = e[i];
            if (x.key == key) {
                if (x.id != id) x.id = id, x.since = now;  // the slot's next instance
                x.gen = gen;
                return now - x.since;
            }
            if (!x.key && free == N) free = i;
        }
        if (free == N) return ++full, kNever;
        e[free] = Entry{key, id, now, gen};
        return 0;
    }
    void forget(uint64_t key) {
        size_t i = home(key);
        for (size_t p = 0; p < Probe; ++p, i = (i + 1) & (N - 1))
            if (e[i].key == key) return void(e[i] = Entry{});
    }
    void prune(uint32_t gen) {
        for (auto& x : e)
            if (x.key && x.gen != gen) x = Entry{};
    }
    size_t used() const {
        size_t c = 0;
        for (const auto& x : e) c += x.key != 0;
        return c;
    }
    void clear() {
        for (auto& x : e) x = Entry{};
        full = 0;
    }
};
// Whether the cleanup ends an orphan: only one whose impact entity is gone (no Impact component), that the game set up
// whole (Initialized: the game's own Impact destroy callback asks the same before it calls ScheduleEnd, S 0x994bd0 /
// C 0x123dcf0), that has been orphaned for after_ms, and whose entity id names no entity at all (an id the world gave
// to another entity since is left alone). no_entity() is a kiln.spawn lookup, so it is asked last: only for an orphan
// that is otherwise due. A replaced one is left alone: its entity lives, and its shutdown code would run on that entity.
constexpr uint8_t kInitialized = 0x01;  // keen::impact::Flags::Initialized (instance +0x1F2), set by a complete create
template <class NoEntity>
inline bool cleanup_ends(Fate f, uint8_t flags, uint32_t orphaned_ms, uint32_t after_ms, NoEntity&& no_entity) {
    return f == Fate::Gone && (flags & kInitialized) && orphaned_ms != kNever && orphaned_ms >= after_ms && no_entity();
}

// ---- the Windows side (impact_watch.cpp), called by abilities.cpp ----
// is_vanilla(program, &known): whether the game's own ImpactRegistry list holds the program (known false: no list).
using VanillaFn = bool (*)(uint32_t program, bool* known);
}  // namespace kab::iw

#ifdef KILN_ABI_VERSION
namespace kab::iw {
// From kiln_plugin_main, after kab::E is filled: resolves the offsets and subscribes the server and client worlds' Pre.
void init(const KilnApi* api, KilnOwner owner, VanillaFn is_vanilla);
// createImpactInstance's detour (job threads), after the game returned the new instance's id (program and entity: the
// detour's arguments).
void on_created(uintptr_t system, uint32_t id, uint32_t program, uint32_t entity);
}  // namespace kab::iw
#endif
