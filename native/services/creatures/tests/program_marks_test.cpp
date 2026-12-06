// SPDX-License-Identifier: MIT
// The replication-marks programs (program.cpp) as kiln.world sees them. kiln.world lays a raw program's write slots out by
// name at registration and refuses it in the world when the engine's type-index order differs (layout.h validate).
// 0.2.0-dev.32.23 put DynamicAggro (engine type index #7 client / #8 server, below every other marked component) in
// kiln_creatures_marks, so that world refused the whole program and no Kiln creature write was marked. The indices below
// are copied from the refusal lines of a player's client (build 27093864) and of our 32.23 dedicated-server lab.
#include "../program.cpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <thread>

namespace kcr {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint64_t g_step = 0;
Fns fn;
Features F;
void logf(int, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    std::printf("\n");
    va_end(a);
}
int64_t m_to_fixed(double m) { return static_cast<int64_t>(m * 4294967296.0); }
void motion_emit(const std::function<bool(const KilnNpcCommand&)>&) {}
// mark_request/snapshot/done/expire/pending are the real implementations, linked from layers.cpp.
}  // namespace kcr

namespace {
int checks = 0, failures = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

struct Captured {
    std::string name;
    std::vector<std::string> writes;  // write, then write_optional
    KilnProgramUpdateFn update = nullptr;
    void* user = nullptr;
};
std::vector<Captured> programs;
std::vector<uint32_t> states;
std::string refused;
KilnWorldEventFn lifecycle = nullptr;
void* lifecycle_user = nullptr;
KilnResult KILN_CALL subscribe(KilnOwner, KilnWorldEventFn fn, void* user, KilnHandle* out) {
    lifecycle = fn;
    lifecycle_user = user;
    *out = 1;
    return KILN_OK;
}
void world_event(uint32_t event, uint32_t kind = KILN_WORLD_SERVER) {
    KilnWorldEvent e{};
    e.size = sizeof e;
    e.event = event;
    e.kind = kind;
    if (lifecycle) lifecycle(&e, lifecycle_user);
}

std::string str(KilnStr s) { return std::string(s.ptr, s.len); }
KilnResult KILN_CALL reg(KilnOwner, const KilnProgramDesc* d, KilnHandle* out) {
    Captured c{str(d->name), {}, d->update, d->user};
    for (const KilnNames* n : {&d->write, &d->write_optional})
        for (uint32_t i = 0; i < n->count; ++i) c.writes.push_back(str(n->items[i]));
    if (c.name == refused) return KILN_ERR_UNAVAILABLE;
    programs.push_back(c);
    states.push_back(KILN_PROGRAM_ACTIVE);
    *out = static_cast<KilnHandle>(programs.size());
    return KILN_OK;
}
// kiln.world's name-order layout of a write-only program: 1 + 6 * (rank by "keen::ecs::" name).
std::vector<std::string> by_name(std::vector<std::string> v) {
    std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) { return "keen::ecs::" + a < "keen::ecs::" + b; });
    return v;
}
int32_t KILN_CALL slot(KilnHandle h, int32_t kind, KilnStr name) {
    if (kind != KILN_SLOT_WRITE || !h || h > programs.size()) return -1;
    const auto order = by_name(programs[h - 1].writes);
    const auto it = std::find(order.begin(), order.end(), str(name));
    return it == order.end() ? -1 : static_cast<int32_t>(1 + 6 * (it - order.begin()));
}
KilnResult KILN_CALL info(KilnHandle h, KilnWorldProgramInfo* out) {
    if (!h || h > programs.size()) return KILN_ERR_NOT_FOUND;
    out->state = states[h - 1];
    out->iter_size = static_cast<uint32_t>(8 * (1 + 6 * programs[h - 1].writes.size()));
    return KILN_OK;
}
KilnResult KILN_CALL declare(KilnOwner, KilnStr, const KilnStr*, uint32_t) { return KILN_OK; }
KilnResult KILN_CALL no_symbol(KilnStr, uintptr_t* out) { *out = 0; return KILN_ERR_NOT_FOUND; }

// Fake raw iteration: one entity (7) carrying every component, each write record with a change tracker.
thread_local KilnHandle running = 0;
thread_local int steps = 0;
thread_local KilnEntity entity = 7;
std::mutex written_mu;
std::vector<std::string> written;
std::atomic<int> begins{0};
KilnResult KILN_CALL begin(KilnProgramCtx*, uint64_t* iter, uint32_t size) {
    ++begins;
    std::memset(iter, 0, size);
    for (uint32_t q = 1; q < size / 8; ++q) iter[q] = 0x1000 + q;
    steps = 0;
    return KILN_OK;
}
bool KILN_CALL next(KilnProgramCtx*, uint64_t*, uint32_t) { return steps++ == 0; }
KilnEntity KILN_CALL current(KilnProgramCtx*) { return entity; }
void KILN_CALL mark(KilnProgramCtx*, const uint64_t* record) {
    const auto order = by_name(programs[running - 1].writes);
    std::lock_guard lock(written_mu);
    written.push_back(order[(record[0] - 0x1000 - 1) / 6]);
}

// Engine type indices from the 32.23 refusal lines.
const std::map<std::string, int> kClient27093864 = {
    {"CurrentTransform", 128}, {"DamageMod", 130}, {"DamageSusceptibility", 136}, {"DynamicAggro", 7},
    {"DynamicEnemy01BehaviorState", 162}, {"ExperienceSource", 198}, {"Faction", 200}, {"Level", 302}, {"Movement", 353},
    {"RandomLoot", 455}, {"RandomLootSlotCount", 462}, {"ScaleComponent", 487}, {"SelectedTargets", 490}};
const std::map<std::string, int> kLabServer = {
    {"CurrentTransform", 133}, {"DamageMod", 135}, {"DamageSusceptibility", 141}, {"DynamicAggro", 8},
    {"DynamicEnemy01BehaviorState", 167}, {"ExperienceSource", 203}, {"Faction", 205}, {"Level", 310}, {"Movement", 359},
    {"RandomLoot", 462}, {"RandomLootSlotCount", 469}, {"ScaleComponent", 493}, {"SelectedTargets", 496}};

// layout.h validate for the write group: the engine's order (stable by type index) must equal name order.
bool world_accepts(const Captured& p, const std::map<std::string, int>& index) {
    auto engine = p.writes;
    std::stable_sort(engine.begin(), engine.end(), [&](const std::string& a, const std::string& b) { return index.at(a) < index.at(b); });
    return engine == by_name(p.writes);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) refused = argv[1];
    KilnApi api{};
    api.size = sizeof api;
    api.subscribe_world = &subscribe;
    api.symbol = &no_symbol;
    kcr::g_api = &api;
    KilnWorldApi w{};
    w.header.size = sizeof w;
    w.register_program = &reg;
    w.program_slot = &slot;
    w.program_info = &info;
    w.write_declare = &declare;
    w.iter_begin = &begin;
    w.iter_next = &next;
    w.current_entity = &current;
    w.mark_written = &mark;
    kcr::program_register(&w);
    if (!refused.empty()) {
        CHECK(!kcr::program_marks_active());
        uint32_t all = 0, missing = 0;
        for (const auto& m : kcr::kMarks) {
            all |= m.bit;
            if (refused == m.program) missing = m.bit;
        }
        kcr::mark_request(7, all);
        for (size_t i = 0; i < programs.size(); ++i) {
            running = static_cast<KilnHandle>(i + 1);
            programs[i].update(nullptr, programs[i].user);
        }
        std::unordered_map<KilnEntity, uint32_t> pending;
        kcr::mark_snapshot(&pending);
        CHECK(missing != 0);
        CHECK(pending.size() == 1 && pending.at(7) == missing);
        CHECK(written.size() == kcr::kMarkCount - 1);
        kcr::g_step = 101;
        kcr::marks_expire();
        CHECK(!kcr::marks_pending());
        std::printf("program marks (registration refused): %d checks, %d failures\n", checks, failures);
        return failures ? 1 : 0;
    }
    CHECK(kcr::program_marks_active());
    for (size_t i = 0; i < programs.size(); ++i) {
        if (programs[i].writes.empty()) continue;
        for (uint32_t state : {KILN_PROGRAM_PENDING, KILN_PROGRAM_REFUSED, KILN_PROGRAM_FAULTED}) {
            states[i] = state;
            CHECK(!kcr::program_marks_active());
        }
        states[i] = KILN_PROGRAM_ACTIVE;
    }
    // The world's registry supplies the indices, not the program's descriptor or sigdb. A different build may reorder
    // any pair: one write per program must remain valid for all permutations, not just the two observed builds.
    auto reordered = kClient27093864;
    std::swap(reordered["CurrentTransform"], reordered["ScaleComponent"]);

    std::set<std::string> covered;
    size_t mark_programs = 0;
    for (const auto& p : programs) {
        if (p.writes.empty()) continue;
        ++mark_programs;
        for (const auto& n : p.writes) CHECK(covered.insert(n).second);  // each component in one program only
        const bool client = world_accepts(p, kClient27093864), server = world_accepts(p, kLabServer);
        if (!client || !server) std::printf("program %s would be refused (client %d, server %d)\n", p.name.c_str(), client, server);
        CHECK(client);
        CHECK(server);
        CHECK(world_accepts(p, reordered));
        CHECK(p.writes.size() == 1);
        CHECK(p.update != nullptr);
    }
    CHECK(mark_programs >= 1);
    CHECK(covered.size() == kcr::kMarkCount);  // every marked component is still written by some program
    for (size_t k = 0; k < kcr::kMarkCount; ++k) CHECK(covered.count(kcr::kMarks[k].name));

    // One entity asks for every component: use layers.cpp's real shared queue, checking the bits after EACH program.
    uint32_t remaining = 0;
    for (const auto& m : kcr::kMarks) remaining |= m.bit;
    kcr::mark_request(7, remaining);
    for (size_t i = 0; i < programs.size(); ++i) {
        if (programs[i].writes.empty()) continue;
        uint32_t own = 0;
        for (const auto& m : kcr::kMarks)
            if (std::find(programs[i].writes.begin(), programs[i].writes.end(), m.name) != programs[i].writes.end()) own |= m.bit;
        running = static_cast<KilnHandle>(i + 1);
        programs[i].update(nullptr, programs[i].user);
        remaining &= ~own;
        std::unordered_map<KilnEntity, uint32_t> pending;
        kcr::mark_snapshot(&pending);
        CHECK(remaining ? pending.size() == 1 && pending.at(7) == remaining : pending.empty());
        CHECK(kcr::marks_pending() == (remaining != 0));
    }
    std::sort(written.begin(), written.end());
    CHECK(written == std::vector<std::string>(covered.begin(), covered.end()));
    CHECK(!kcr::marks_pending());
    const int idle_begins = begins.load();
    for (const auto& p : programs) p.update(nullptr, p.user);
    CHECK(begins.load() == idle_begins);  // no work means no iteration

    // Distinct programs and disjoint slices of the SAME program can clear different entities concurrently.
    written.clear();
    uint32_t all = 0;
    for (const auto& m : kcr::kMarks) all |= m.bit;
    kcr::mark_request(7, all);
    kcr::mark_request(8, all);
    std::vector<std::thread> workers;
    for (size_t i = 0; i < programs.size(); ++i)
        for (KilnEntity e : {7u, 8u}) workers.emplace_back([i, e] {
            running = static_cast<KilnHandle>(i + 1);
            entity = e;
            programs[i].update(nullptr, programs[i].user);
        });
    for (auto& worker : workers) worker.join();
    CHECK(!kcr::marks_pending());
    CHECK(written.size() == 2 * covered.size());
    for (const auto& n : covered) CHECK(std::count(written.begin(), written.end(), n) == 2);

    // Pending IDs belong to one server world, even if the next world reuses the same IDs before the 100-step expiry.
    CHECK(lifecycle != nullptr);
    kcr::mark_request(7, kcr::MK_FACTION | kcr::MK_AGGRO);
    world_event(KILN_WORLD_STOPPING, KILN_WORLD_CLIENT);
    CHECK(kcr::marks_pending());
    world_event(KILN_WORLD_STOPPING);
    CHECK(!kcr::marks_pending());
    // STARTED must also clear it when the core cannot report STOPPING (world.lifecycle unavailable).
    world_event(KILN_WORLD_STARTED);
    kcr::mark_request(7, kcr::MK_FACTION);
    world_event(KILN_WORLD_STARTED);
    CHECK(!kcr::marks_pending());
    written.clear();
    for (size_t i = 0; i < programs.size(); ++i) {
        running = static_cast<KilnHandle>(i + 1);
        programs[i].update(nullptr, programs[i].user);
    }
    CHECK(written.empty());
    kcr::mark_request(7, kcr::MK_FACTION);
    running = 1;
    programs[0].update(nullptr, programs[0].user);
    CHECK((written == std::vector<std::string>{"Faction"}));
    CHECK(!kcr::marks_pending());

    std::printf("program marks: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
