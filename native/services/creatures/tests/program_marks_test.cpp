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
std::unordered_map<KilnEntity, uint32_t> pending;
std::vector<std::pair<KilnEntity, uint32_t>> done_calls;
void mark_snapshot(std::unordered_map<KilnEntity, uint32_t>* out) { *out = pending; }
void mark_done(const std::vector<KilnEntity>& done, uint32_t bits) {
    for (KilnEntity e : done) done_calls.emplace_back(e, bits);
}
bool marks_pending() { return !pending.empty(); }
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

std::string str(KilnStr s) { return std::string(s.ptr, s.len); }
KilnResult KILN_CALL reg(KilnOwner, const KilnProgramDesc* d, KilnHandle* out) {
    Captured c{str(d->name), {}, d->update, d->user};
    for (const KilnNames* n : {&d->write, &d->write_optional})
        for (uint32_t i = 0; i < n->count; ++i) c.writes.push_back(str(n->items[i]));
    programs.push_back(c);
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
KilnResult KILN_CALL declare(KilnOwner, KilnStr, const KilnStr*, uint32_t) { return KILN_OK; }
KilnResult KILN_CALL no_symbol(KilnStr, uintptr_t* out) { *out = 0; return KILN_ERR_NOT_FOUND; }

// Fake raw iteration: one entity (7) carrying every component, each write record with a change tracker.
KilnHandle running = 0;
int steps = 0;
std::vector<std::string> written;
KilnResult KILN_CALL begin(KilnProgramCtx*, uint64_t* iter, uint32_t size) {
    std::memset(iter, 0, size);
    for (uint32_t q = 1; q < size / 8; ++q) iter[q] = 0x1000 + q;
    steps = 0;
    return KILN_OK;
}
bool KILN_CALL next(KilnProgramCtx*, uint64_t*, uint32_t) { return steps++ == 0; }
KilnEntity KILN_CALL current(KilnProgramCtx*) { return 7; }
void KILN_CALL mark(KilnProgramCtx*, const uint64_t* record) {
    const auto order = by_name(programs[running - 1].writes);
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

int main() {
    KilnApi api{};
    api.symbol = &no_symbol;
    kcr::g_api = &api;
    KilnWorldApi w{};
    w.header.size = sizeof w;
    w.register_program = &reg;
    w.program_slot = &slot;
    w.write_declare = &declare;
    w.iter_begin = &begin;
    w.iter_next = &next;
    w.current_entity = &current;
    w.mark_written = &mark;
    kcr::program_register(&w);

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
        CHECK(p.update != nullptr);
    }
    CHECK(mark_programs >= 1);
    CHECK(covered.size() == kcr::kMarkCount);  // every marked component is still written by some program
    for (size_t k = 0; k < kcr::kMarkCount; ++k) CHECK(covered.count(kcr::kMarks[k].name));

    // One entity asks for Faction and DynamicAggro: each program marks only its own and clears only its own bits.
    kcr::pending = {{7, kcr::MK_FACTION | kcr::MK_AGGRO}};
    for (size_t i = 0; i < programs.size(); ++i) {
        if (programs[i].writes.empty()) continue;
        running = static_cast<KilnHandle>(i + 1);
        programs[i].update(nullptr, programs[i].user);
    }
    std::sort(written.begin(), written.end());
    CHECK((written == std::vector<std::string>{"DynamicAggro", "Faction"}));
    uint32_t cleared = 0;
    for (const auto& [e, bits] : kcr::done_calls) {
        CHECK(e == 7);
        CHECK(!(cleared & bits));  // no two programs clear the same bit
        cleared |= bits;
    }
    CHECK((cleared & (kcr::MK_FACTION | kcr::MK_AGGRO)) == (kcr::MK_FACTION | kcr::MK_AGGRO));

    std::printf("program marks: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
