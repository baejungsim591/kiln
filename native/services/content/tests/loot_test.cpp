// SPDX-License-Identifier: MIT
// The loot listener loop and copy-on-write registry on the Linux host: no game, Windows or Wine.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <thread>

#include "../loot_logic.h"

using namespace kiln::loot;

static_assert(sizeof(KilnLootRoll) == 40 && alignof(KilnLootRoll) == 4);
static_assert(offsetof(KilnLootRoll, source) == 4 && offsetof(KilnLootRoll, opener) == 8 &&
              offsetof(KilnLootRoll, scene_node) == 12 && offsetof(KilnLootRoll, kind) == 16 &&
              offsetof(KilnLootRoll, base_level) == 20 && offsetof(KilnLootRoll, range_max) == 32);
// v2 only appended: the v1 record is the prefix, the four slot bytes follow it (frozen offsets, managed mirror in Kiln.Content).
static_assert(KILN_LOOT_ROLL_V1_SIZE == 36 && KILN_LOOT_ROLL_V2_SIZE == 40 && KILN_LOOT_VERSION == 2);
static_assert(offsetof(KilnLootRoll, slots_min) == 36 && offsetof(KilnLootRoll, slots_max) == 37 &&
              offsetof(KilnLootRoll, slots_cap) == 38 && offsetof(KilnLootRoll, players) == 39);
static_assert(sizeof(KilnLootStatus) == 176 && offsetof(KilnLootStatus, listeners) == 8 &&
              offsetof(KilnLootStatus, calls) == 16 && offsetof(KilnLootStatus, reason) == 48);
static_assert(sizeof(KilnLootApi) == 32 && offsetof(KilnLootApi, listen) == 8 &&
              offsetof(KilnLootApi, unlisten) == 16 && offsetof(KilnLootApi, status) == 24);

static int pass = 0, fail = 0;
#define CHECK(x) ((x) ? ++pass : (++fail, std::printf("FAIL line %d: %s\n", __LINE__, #x)))

struct Handler {
    Levels target{25, 0, 0, 0};
    bool fault = false, clobber = false, floor = false;
    unsigned calls = 0;
    KilnLootRoll seen{};
};

void KILN_CALL choose(KilnLootRoll* roll, void* user) {
    auto& h = *static_cast<Handler*>(user);
    h.seen = *roll;
    ++h.calls;
    if (h.floor) {
        // A pre-item-clamp floor L requires base + offset + min(range) >= L, not just base >= L.
        const float minimum = roll->level_offset + std::min(roll->range_min, roll->range_max);
        roll->base_level = std::max(roll->base_level, h.target.base_level - minimum);
    } else {
        roll->base_level = h.target.base_level;
        roll->level_offset = h.target.level_offset;
        roll->range_min = h.target.range_min;
        roll->range_max = h.target.range_max;
    }
    if (h.clobber) roll->size = 0, roll->source = 999, roll->opener = 999, roll->scene_node = 999, roll->kind = 999;
}

// Simulate a fault after changes to the local callback record; production returns false on SEH.
bool invoke(const Listener& listener, KilnLootRoll& roll) {
    listener.fn(&roll, listener.user);
    return !static_cast<Handler*>(listener.user)->fault;
}

void run(Listeners& listeners, Levels& levels, Counters& counters, KilnEntity source = 42,
         KilnEntity opener = 7, uint32_t scene_node = 123) {
    if (listeners.empty()) return;
    auto read = listeners.read();
    if (const auto* list = read.get()) apply(levels, source, opener, scene_node, *list, counters, invoke);
}

void basic() {
    Listeners listeners;
    Counters counters;
    struct Context { uint32_t before; Levels levels; uint32_t after; } context{0xABCD, {12, -3, -2, 4}, 0xDCBA};
    const Levels original = context.levels;
    run(listeners, context.levels, counters);
    CHECK(listeners.empty() && same(context.levels, original));
    CHECK(counters.calls == 0 && counters.changed == 0 && counters.refused == 0 && counters.faults == 0);
    Handler h;
    KilnHandle handle = 99;
    CHECK(listeners.listen(10, nullptr, &h, &handle) == KILN_ERR_INVALID_ARGUMENT && handle == 0);
    CHECK(listeners.listen(10, choose, &h, nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(listeners.listen(10, choose, &h, &handle) == KILN_OK && handle != 0);
    CHECK(!listeners.empty() && listeners.count() == 1);
    run(listeners, context.levels, counters);
    CHECK(same(context.levels, h.target) && h.calls == 1);
    CHECK(h.seen.size == KILN_LOOT_ROLL_V1_SIZE && h.seen.source == 42 && h.seen.opener == 7);  // no slots offered: a v1 record
    CHECK(h.seen.scene_node == 123 && h.seen.kind == KILN_LOOT_CONTAINER);
    CHECK(h.seen.base_level == 12 && h.seen.level_offset == -3 && h.seen.range_min == -2 && h.seen.range_max == 4);
    CHECK(context.before == 0xABCD && context.after == 0xDCBA);
    CHECK(counters.calls == 1 && counters.changed == 1 && counters.refused == 0 && counters.faults == 0);
    run(listeners, context.levels, counters);
    CHECK(counters.calls == 2 && counters.changed == 1);  // unchanged answer is not written again
    CHECK(listeners.unlisten(handle) == KILN_OK && listeners.count() == 0);
    CHECK(listeners.unlisten(handle) == KILN_ERR_NOT_FOUND);
    run(listeners, context.levels, counters);
    CHECK(h.calls == 2 && counters.calls == 2 && same(context.levels, h.target));
    CHECK(server_world(KILN_WORLD_SERVER));
    CHECK(!server_world(KILN_WORLD_PREDICTION) && !server_world(KILN_WORLD_CLIENT) && !server_world(255));
}

void floor_and_finite_values() {
    Listeners listeners;
    Counters counters;
    Handler h;
    h.floor = true;
    KilnHandle handle = 0;
    CHECK(listeners.listen(10, choose, &h, &handle) == KILN_OK);
    Levels levels{12, -3, -2, 4};
    run(listeners, levels, counters);
    CHECK(levels.base_level == 30 && levels.level_offset == -3 && levels.range_min == -2 && levels.range_max == 4);
    CHECK(levels.base_level + levels.level_offset + std::min(levels.range_min, levels.range_max) == 25);
    h.floor = false;
    const Levels previous = levels;
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()}) {
        for (int field = 0; field < 4; ++field) {
            h.target = {10, 1, 2, 3};
            switch (field) {
                case 0: h.target.base_level = invalid; break;
                case 1: h.target.level_offset = invalid; break;
                case 2: h.target.range_min = invalid; break;
                case 3: h.target.range_max = invalid; break;
            }
            run(listeners, levels, counters);
            CHECK(same(levels, previous));
        }
    }
    CHECK(counters.refused == 12 && counters.changed == 1 && counters.calls == 13 && counters.faults == 0);
    h.target = {-50, 100, 7, -4};
    run(listeners, levels, counters);
    CHECK(same(levels, h.target) && counters.changed == 2);  // no arbitrary range/order/nonnegative policy
    h.target = {std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), 0, 0};
    run(listeners, levels, counters);
    CHECK(same(levels, h.target) && counters.changed == 3);
}

void order_faults_and_readonly_fields() {
    Listeners listeners;
    Counters counters;
    Handler first, second;
    first.target = {10, 2, -1, 3};
    first.clobber = true;
    second.target = {25, 0, 0, 0};
    KilnHandle a = 0, b = 0;
    CHECK(listeners.listen(10, choose, &first, &a) == KILN_OK);
    CHECK(listeners.listen(20, choose, &second, &b) == KILN_OK && b > a);
    const Levels original{12, -3, -2, 4};
    Levels levels = original;
    run(listeners, levels, counters);
    CHECK(same(levels, second.target) && second.seen.base_level == 10 && second.seen.level_offset == 2);
    CHECK(second.seen.range_min == -1 && second.seen.range_max == 3);
    CHECK(second.seen.size == KILN_LOOT_ROLL_V1_SIZE && second.seen.source == 42 && second.seen.opener == 7);
    CHECK(second.seen.scene_node == 123 && second.seen.kind == KILN_LOOT_CONTAINER);
    CHECK(counters.calls == 1 && counters.changed == 1);
    levels = original;
    second.fault = true;
    run(listeners, levels, counters, 8, 0, 456);
    CHECK(same(levels, first.target) && counters.faults == 1 && counters.changed == 2);
    CHECK(second.seen.source == 8 && second.seen.opener == 0 && second.seen.scene_node == 456);
    levels = original;
    first.fault = true;
    second.fault = false;
    run(listeners, levels, counters);
    CHECK(same(levels, second.target) && second.seen.base_level == original.base_level && counters.faults == 2);
    levels = original;
    first.fault = false;
    second.target.range_max = std::numeric_limits<float>::infinity();
    run(listeners, levels, counters);
    CHECK(same(levels, first.target) && counters.refused == 1 && counters.changed == 4);
    levels = original;
    second.target = original;
    run(listeners, levels, counters);
    CHECK(same(levels, original) && counters.calls == 5 && counters.changed == 4);  // last listener restores the game values
    CHECK(listeners.unlisten(b) == KILN_OK);
    first.fault = true;
    levels = original;
    run(listeners, levels, counters);
    CHECK(same(levels, original) && counters.faults == 3 && counters.changed == 4);
    levels.base_level = std::numeric_limits<float>::quiet_NaN();
    const Levels nonfinite = levels;
    run(listeners, levels, counters);
    CHECK(same(levels, nonfinite) && counters.changed == 4);  // fault-only snapshot never rewrites a preexisting NaN
}

void removal_and_snapshots() {
    Listeners listeners;
    Counters counters;
    Handler first, second;
    first.target = {10, 0, 0, 0};
    KilnHandle a = 0, b = 0;
    CHECK(listeners.listen(10, choose, &first, &a) == KILN_OK);
    auto old = listeners.read();
    CHECK(old.get() && old.get()->size() == 1);
    CHECK(listeners.listen(20, choose, &second, &b) == KILN_OK);
    Levels levels{12, 0, 0, 0};
    apply(levels, 42, 7, 123, *old.get(), counters, invoke);
    CHECK(same(levels, first.target) && second.calls == 0);
    CHECK(listeners.unlisten(a) == KILN_OK);
    levels = {12, 0, 0, 0};
    apply(levels, 42, 7, 123, *old.get(), counters, invoke);
    CHECK(levels.base_level == 12 && first.calls == 1);  // old snapshots cannot admit a removed listener
    CHECK(listeners.listen(10, choose, &first, &a) == KILN_OK);
    KilnHandle c = 0;
    CHECK(listeners.listen(10, choose, &first, &c) == KILN_OK);
    auto before_retire = listeners.read();
    listeners.remove_owner(10);
    CHECK(listeners.count() == 1);
    apply(levels, 42, 7, 123, *before_retire.get(), counters, invoke);
    CHECK(same(levels, second.target) && first.calls == 1 && second.calls == 1);
    CHECK(listeners.unlisten(a) == KILN_ERR_NOT_FOUND && listeners.unlisten(c) == KILN_ERR_NOT_FOUND);
    CHECK(listeners.listen(10, choose, &first, &a) == KILN_ERR_REVOKED && a == 0);
    listeners.remove_owner(30);
    CHECK(listeners.listen(30, choose, &first, &a) == KILN_ERR_REVOKED);
    CHECK(listeners.listen(40, choose, &first, &a, [](KilnOwner) -> KilnResult { return KILN_ERR_REVOKED; }) == KILN_ERR_REVOKED);
    CHECK(listeners.unlisten(b) == KILN_OK && listeners.empty());
    listeners.remove_owner(0);
    CHECK(listeners.listen(0, choose, &first, &a) == KILN_OK);
}

// ---- v2: the container's random-item count (slots_min/slots_max writable, slots_cap/players read-only) ----

// What a mod built against the frozen v1 header sees: 36 bytes, no slot fields. Its callback is the same pointer type.
struct V1Roll {
    uint32_t size;
    KilnEntity source, opener;
    uint32_t scene_node, kind;
    float base_level, level_offset, range_min, range_max;
};
static_assert(sizeof(V1Roll) == KILN_LOOT_ROLL_V1_SIZE && sizeof(V1Roll) == offsetof(KilnLootRoll, slots_min));

struct CountHandler {
    uint8_t want_min = 2, want_max = 2;
    bool fault = false, clobber = false, bad_float = false, offered = false, write = true;
    unsigned calls = 0;
    KilnLootRoll seen{};
};

// A v2 consumer: gates on size before it touches the slot bytes, exactly as the header says.
void KILN_CALL count_listener(KilnLootRoll* roll, void* user) {
    auto& h = *static_cast<CountHandler*>(user);
    ++h.calls;
    h.seen = KilnLootRoll{};
    std::memcpy(&h.seen, roll, std::min<size_t>(roll->size, sizeof h.seen));  // copy only what the record says it has
    h.offered = KILN_LOOT_ROLL_HAS_SLOTS(roll);
    if (!h.offered || !h.write) return;
    roll->slots_min = h.want_min;
    roll->slots_max = h.want_max;
    if (h.clobber) roll->slots_cap = 99, roll->players = 99;
    if (h.bad_float) roll->base_level = std::numeric_limits<float>::quiet_NaN();
}

bool count_invoke(const Listener& l, KilnLootRoll& roll) {
    l.fn(&roll, l.user);
    return !static_cast<CountHandler*>(l.user)->fault;
}

void slots_are_writable_and_gated() {
    Listeners listeners;
    Counters counters;
    CountHandler h;
    KilnHandle handle = 0;
    CHECK(listeners.listen(10, count_listener, &h, &handle) == KILN_OK);
    auto read = listeners.read();
    Levels levels{12, 0, 0, 0};
    Slots slots{1, 2, 8, 1};  // a silver chest for one player: 1..2 item slots, 8 in the box
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(h.offered && h.seen.size == KILN_LOOT_ROLL_V2_SIZE);
    CHECK(h.seen.slots_min == 1 && h.seen.slots_max == 2 && h.seen.slots_cap == 8 && h.seen.players == 1);
    CHECK(slots.slots_min == 2 && slots.slots_max == 2 && slots.slots_cap == 8 && slots.players == 1);
    CHECK(levels.base_level == 12 && counters.changed == 1 && counters.calls == 1);
    // The same answer again changes nothing and is not counted.
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 2 && slots.slots_max == 2 && counters.changed == 1 && counters.calls == 2);
    // cap and players are read-only: a listener that overwrites them changes nothing the game reads.
    h.clobber = true;
    h.want_min = 1;
    h.want_max = 4;
    slots = {1, 2, 8, 3};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 1 && slots.slots_max == 4 && slots.slots_cap == 8 && slots.players == 3);
    CHECK(counters.changed == 2);
    // Kiln clamps nothing (mechanism, not policy): a min above the cap, a max below the min and zeros go through as given.
    h.clobber = false;
    h.want_min = 9;
    h.want_max = 3;
    slots = {1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 9 && slots.slots_max == 3 && slots.slots_cap == 8);
    h.want_min = h.want_max = 0;
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 0 && slots.slots_max == 0 && slots.slots_cap == 8);
    h.want_min = h.want_max = 255;
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 255 && slots.slots_max == 255 && slots.slots_cap == 8);
    CHECK(counters.refused == 0 && counters.faults == 0);
}

void slots_follow_the_listener_rules() {
    Listeners listeners;
    Counters counters;
    CountHandler first, second;
    first.want_min = first.want_max = 3;
    second.write = false;  // a reader only: it must see what the one before it chose
    KilnHandle a = 0, b = 0;
    CHECK(listeners.listen(10, count_listener, &first, &a) == KILN_OK);
    CHECK(listeners.listen(20, count_listener, &second, &b) == KILN_OK);
    auto read = listeners.read();
    Levels levels{12, 0, 0, 0};
    Slots slots{1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(second.seen.slots_min == 3 && second.seen.slots_max == 3 && slots.slots_min == 3 && slots.slots_max == 3);
    // A fault keeps the values from before that listener (here the first listener's answer fails: the game's stay).
    first.fault = true;
    slots = {1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 1 && slots.slots_max == 2 && second.seen.slots_min == 1 && counters.faults == 1);
    // A non-finite float refuses the whole answer, its slot bytes too.
    first.fault = false;
    first.bad_float = true;
    slots = {1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 1 && slots.slots_max == 2 && counters.refused == 1);
    CHECK(levels.base_level == 12);
    // Slot bytes alone count as a change (the floats are equal), and an answer equal to what the game built does not.
    first.bad_float = false;
    const auto changed_before = counters.changed.load();
    slots = {1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(slots.slots_min == 3 && slots.slots_max == 3 && counters.changed == changed_before + 1);
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke, &slots);
    CHECK(counters.changed == changed_before + 1);
}

// An old mod (v1 header) on a v2 core: called as before, edits the floats, cannot change the count, never sees the tail.
void KILN_CALL v1_mod(KilnLootRoll* raw, void* user) {
    auto* roll = reinterpret_cast<V1Roll*>(raw);  // the v1 mod's own view of the same pointer
    *static_cast<uint32_t*>(user) = roll->size;
    roll->base_level = 25;
}

void old_mod_still_works() {
    Listeners listeners;
    Counters counters;
    uint32_t size_seen = 0;
    KilnHandle handle = 0;
    CHECK(listeners.listen(10, v1_mod, &size_seen, &handle) == KILN_OK);
    auto read = listeners.read();
    Levels levels{12, 0, 0, 0};
    Slots slots{1, 2, 8, 1};
    apply(levels, 42, 7, 123, *read.get(), counters,
          [](const Listener& l, KilnLootRoll& roll) { l.fn(&roll, l.user); return true; }, &slots);
    CHECK(levels.base_level == 25 && size_seen >= KILN_LOOT_ROLL_V1_SIZE);
    CHECK(slots.slots_min == 1 && slots.slots_max == 2 && slots.slots_cap == 8 && slots.players == 1);
    CHECK(counters.changed == 1 && counters.faults == 0 && counters.refused == 0);
    // And a core whose inputs are not verified (no slots) hands the same mod the 36-byte record it was built for.
    levels = {12, 0, 0, 0};
    apply(levels, 42, 7, 123, *read.get(), counters,
          [](const Listener& l, KilnLootRoll& roll) { l.fn(&roll, l.user); return true; });
    CHECK(levels.base_level == 25 && size_seen == KILN_LOOT_ROLL_V1_SIZE);
}

// A v2 mod on a core without slots (an older core, or a build Kiln could not verify): size says 36, so it refuses
// without reading or writing a byte past the record. The record here is exactly 36 bytes, so ASan sees any overrun.
bool v2_consumer_refuses(const void* record) {
    const auto* roll = static_cast<const KilnLootRoll*>(record);
    if (roll->size < KILN_LOOT_ROLL_V1_SIZE) return true;
    return !KILN_LOOT_ROLL_HAS_SLOTS(roll);
}

void v2_mod_on_old_core_is_refused() {
    auto* old_core_record = new unsigned char[KILN_LOOT_ROLL_V1_SIZE]();  // exactly what a v1 core allocates and passes
    reinterpret_cast<uint32_t*>(old_core_record)[0] = KILN_LOOT_ROLL_V1_SIZE;
    CHECK(v2_consumer_refuses(old_core_record));
    delete[] old_core_record;
    KilnLootRoll v2{};
    v2.size = KILN_LOOT_ROLL_V2_SIZE;
    CHECK(!v2_consumer_refuses(&v2) && KILN_LOOT_ROLL_HAS_SLOTS(&v2));
    v2.size = KILN_LOOT_ROLL_V1_SIZE + 3;  // a record that stops short of the four bytes has none of them
    CHECK(v2_consumer_refuses(&v2));
    // The core's own gate: no Slots pointer means every listener gets size 36 and a write to the tail is dropped.
    Listeners listeners;
    Counters counters;
    CountHandler h;
    KilnHandle handle = 0;
    CHECK(listeners.listen(10, count_listener, &h, &handle) == KILN_OK);
    auto read = listeners.read();
    Levels levels{12, 0, 0, 0};
    apply(levels, 42, 7, 123, *read.get(), counters, count_invoke);
    CHECK(!h.offered && h.seen.size == KILN_LOOT_ROLL_V1_SIZE && h.calls == 1);
    CHECK(counters.changed == 0 && same(levels, Levels{12, 0, 0, 0}));
}

struct RemoveNext { Listeners* listeners; KilnHandle handle; };
void KILN_CALL remove_next(KilnLootRoll*, void* user) {
    auto& r = *static_cast<RemoveNext*>(user);
    r.listeners->unlisten(r.handle);
}

void removal_during_dispatch() {
    Listeners listeners;
    Counters counters;
    Handler second;
    KilnHandle first = 0, last = 0;
    RemoveNext remove{&listeners, 0};
    CHECK(listeners.listen(10, remove_next, &remove, &first) == KILN_OK);
    CHECK(listeners.listen(20, choose, &second, &last) == KILN_OK);
    remove.handle = last;
    auto read = listeners.read();
    Levels levels{12, 0, 0, 0};
    apply(levels, 42, 7, 123, *read.get(), counters,
          [](const Listener& l, KilnLootRoll& roll) { l.fn(&roll, l.user); return true; });
    CHECK(levels.base_level == 12 && second.calls == 0 && listeners.count() == 1 && counters.changed == 0);
}

void concurrent_publication() {
    Listeners listeners;
    Counters counters;
    std::atomic<bool> done{false}, ok{true};
    std::thread writer([&] {
        for (int i = 0; i < 500; ++i) {
            KilnHandle h = 0;
            if (listeners.listen(10, [](KilnLootRoll* roll, void*) { roll->base_level = 25; }, nullptr, &h) != KILN_OK ||
                listeners.unlisten(h) != KILN_OK) ok = false;
        }
        done = true;
    });
    do {
        auto read = listeners.read();
        Levels levels{12, 0, 0, 0};
        if (const auto* list = read.get())
            apply(levels, 42, 7, 123, *list, counters,
                  [](const Listener& l, KilnLootRoll& roll) { l.fn(&roll, l.user); return true; });
        if (levels.base_level != 12 && levels.base_level != 25) ok = false;
    } while (!done.load());
    writer.join();
    CHECK(ok && listeners.empty() && listeners.count() == 0);
    CHECK(counters.changed <= counters.calls && counters.refused == 0 && counters.faults == 0);
}

int main() {
    basic();
    floor_and_finite_values();
    order_faults_and_readonly_fields();
    removal_and_snapshots();
    removal_during_dispatch();
    slots_are_writable_and_gated();
    slots_follow_the_listener_rules();
    old_mod_still_works();
    v2_mod_on_old_core_is_refused();
    concurrent_publication();
    std::printf("loot_test: %d PASS, %d FAIL\n", pass, fail);
    return fail ? 1 : 0;
}
