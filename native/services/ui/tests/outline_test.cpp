// SPDX-License-Identifier: MIT
// kiln.render's outlines without the game (outline_core.h): a fake renderer with instances (group byte, generation),
// several mods on one entity, the game's own highlight, a despawn, an unload, a world change, the colour groups, the
// palette and the player's kiln.json switch. Build: tests/run.sh.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "../outline_core.h"
#include "../outline_mem.h"

namespace {
int g_fail = 0, g_pass = 0;
void check(bool ok, const char* what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL: %s\n", what);
    }
}

// Game memory for the shapes: blocks at addresses, read like seh_copy (a miss = false).
struct ShapeMem : kout::MemIo {
    std::map<uintptr_t, std::vector<uint8_t>> blocks;
    int reads = 0;
    bool read(uintptr_t at, void* out, size_t n) override {
        ++reads;
        for (auto& [base, b] : blocks)
            if (at >= base && at + n <= base + b.size()) {
                std::memcpy(out, b.data() + (at - base), n);
                return true;
            }
        return false;
    }
    template <class T> void put(uintptr_t at, T v) {
        for (auto& [base, b] : blocks)
            if (at >= base && at + sizeof v <= base + b.size()) std::memcpy(b.data() + (at - base), &v, sizeof v);
    }
};

// The game's renderer: handle = generation << 24 | index; an instance's group byte; SetGroups writes when it differs.
struct FakeRenderer : kout::RendererIo {
    struct Inst {
        uint8_t gen = 1;
        uint8_t group = 0;
        bool alive = true;
    };
    std::map<uint32_t, Inst> inst;  // index -> instance
    uint64_t writes = 0, calls = 0;
    uint32_t make(uint32_t index) {
        Inst& i = inst[index];
        i.alive = true;
        i.group = 0;
        return uint32_t(i.gen) << 24 | index;
    }
    void destroy(uint32_t handle) {
        Inst& i = inst[handle & 0xFFFFFF];
        i.alive = false;
        ++i.gen;
    }
    Inst* find(uint32_t handle) {
        if (!handle) return nullptr;
        auto it = inst.find(handle & 0xFFFFFF);
        if (it == inst.end() || !it->second.alive || it->second.gen != (handle >> 24)) return nullptr;
        return &it->second;
    }
    int group(uint32_t model) override {
        Inst* i = find(model);
        return i ? i->group : -1;
    }
    void set(const uint32_t* models, const uint8_t* groups, size_t n) override {
        ++calls;
        for (size_t k = 0; k < n; ++k)
            if (Inst* i = find(models[k]); i && i->group != groups[k]) i->group = groups[k], ++writes;
    }
    int at(uint32_t handle) { return group(handle); }
};

KilnRenderOutline opts(uint32_t rgba, int32_t prio = 0, uint32_t flags = 0, uint32_t ms = 0) {
    KilnRenderOutline o{};
    o.size = sizeof o;
    o.rgba = rgba;
    o.priority = prio;
    o.flags = flags;
    o.duration_ms = ms;
    return o;
}

KilnRenderOutlineInfo info(kout::Book& b, KilnHandle h) {
    KilnRenderOutlineInfo i{};
    i.size = sizeof i;
    if (b.info(h, &i) != KILN_OK) i.state = 0xFFFF;
    return i;
}

// One client step: the plan on the main thread, the stage's apply, the results back.
struct World {
    kout::Book book;
    FakeRenderer r;
    kout::Applied applied;
    std::unordered_map<KilnEntity, uint32_t> models;
    kout::Book::Slot slots[2];
    kout::Setting setting = kout::kGameFirst;
    uintptr_t renderer = 0x1000;
    kout::Plan last;
    std::vector<uint8_t> res;  // the latest step's results per target (kShown ...)
    void step() {
        last = book.plan(models, setting, slots);
        res.clear();
        kout::apply(r, renderer, last, applied, res, nullptr, true);
        book.results(last.generation, res);
    }
};
}  // namespace

int main() {
    const uint32_t gold = 0xFFC440FFu, green = 0x46FF6EFFu, blue = 0x3070FFFFu;
    // ---- through walls (0.2.0-dev.30.5): the position of a through-walls request's entity in outline_info ----
    {
        World w;
        check(KILN_RENDER_OUTLINE_THROUGH_WALLS == 2u && sizeof(KilnRenderOutlineInfo) == 56 &&
                  offsetof(KilnRenderOutlineInfo, position) == 32,
              "through walls: the flag, and the record grown by the position (56 bytes)");
        w.book.add(11, 1001, opts(gold, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 1);
        w.book.add(11, 1002, opts(gold), 0, 2);
        w.book.add(12, 1001, opts(green, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS | KILN_RENDER_OUTLINE_PULSE), 0, 3);
        check(w.book.wall_entities() == std::vector<KilnEntity>{1001}, "through walls: the entities to read, once each");
        check(info(w.book, 1).position_ok == 0, "through walls: no position before the first read");
        const double at[3] = {512.25, 41.5, 2048.0};
        w.book.set_position(1001, true, at, 7);
        const auto i1 = info(w.book, 1), i3 = info(w.book, 3), i2 = info(w.book, 2);
        check(i1.position_ok == 1 && i1.position[0] == 512.25 && i1.position[1] == 41.5 && i1.position[2] == 2048.0 &&
                  i1.position_step == 7 && i3.position_ok == 1 && i2.position_ok == 0,
              "through walls: every through-walls request of the entity has its position; a plain outline none");
        const double far[3] = {512.25, 9000.0, 2048.0};
        w.book.set_position(1001, true, far, 8);
        check(info(w.book, 1).position_ok == 0, "through walls: a position outside the game's range is not one");
        w.book.set_position(1001, true, at, 9);
        w.book.remove(1);
        w.book.remove(3);
        w.book.keep_positions(w.book.wall_entities());
        check(w.book.wall_entities().empty() && info(w.book, 1).position_ok == 0, "through walls: an ended request has none");
    }
    // ---- mesh shapes (kiln.render v5, 0.2.0-dev.32.13): read_shape over fake memory, the Book's answer ----
    {
        // the layout kiln.types gives on clients 26430625..27063612 (the dump of keen::RenderModel, WorldTransform, ...)
        kout::ShapeLayout l;
        l.inst_resource = 0x108, l.res_model = 0x38, l.inst_pose = 0x38;
        l.model_size = 352, l.mesh_size = 56, l.lod_size = 12, l.pose_size = 56, l.meshes = 108, l.lods = 116;
        for (int k = 0; k < 3; ++k) l.pos[k] = 8 * k, l.scl[k] = 40 + 4 * k;
        for (int k = 0; k < 4; ++k) l.rot[k] = 24 + 4 * k;
        check(l.ok(), "shapes: the layout of the current builds is usable");
        auto bad = l;
        bad.pos[0] = UINT64_MAX;
        check(!bad.ok(), "shapes: every component offset is checked without overflow");
        bad = l;
        bad.inst_resource = INT64_MAX;
        check(!bad.ok(), "shapes: sigdb offsets have a bounded range");
        bad = l;
        bad.model_size = UINT32_MAX;
        check(!bad.ok(), "shapes: allocation sizes are bounded before a read");
        ShapeMem m;
        const uintptr_t inst = 0x10000, res = 0x20000, model = 0x30000;
        m.blocks[inst] = std::vector<uint8_t>(0x200);
        m.blocks[res] = std::vector<uint8_t>(0x100);
        m.blocks[model] = std::vector<uint8_t>(2000);
        m.put<uint64_t>(inst + 0x108, res);
        m.put<uint64_t>(res + 0x38, model);
        m.put<int64_t>(inst + 0x38, int64_t(512) << 32);          // x 512 m
        m.put<int64_t>(inst + 0x40, int64_t(41) << 32 | 1u << 31); // y 41.5 m
        m.put<int64_t>(inst + 0x48, int64_t(2048) << 32);         // z 2048 m
        m.put<float>(inst + 0x38 + 36, 1.0f);                     // w: no rotation
        for (int k = 0; k < 3; ++k) m.put<float>(inst + 0x38 + 40 + 4 * k, 1.0f);
        m.put<int32_t>(model + 108, 400 - 108), m.put<uint32_t>(model + 112, 2);  // 2 meshes at 400..512
        m.put<int32_t>(model + 116, 512 - 116), m.put<uint32_t>(model + 120, 1);  // 1 lod at 512..524
        m.put<uint32_t>(model + 0, 0xC0FFEE);
        kout::HeadCache cache;
        kout::Shape sh;
        bool copied = false;
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(sh.state == KILN_RENDER_SHAPE_OK && copied && sh.head && sh.head->size() == 524 && sh.pos[0] == 512 &&
                  sh.pos[1] == 41.5 && sh.pos[2] == 2048 && sh.rot[3] == 1 && sh.scale[1] == 1 && sh.key != 0,
              "shapes: the pose and the model head through the end of its lods");
        const uint64_t key = sh.key;
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(sh.state == KILN_RENDER_SHAPE_OK && !copied && sh.key == key, "shapes: an unchanged model is not copied again");
        m.put<uint32_t>(model + 0, 0xBEEF);
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(copied && sh.key != key, "shapes: a changed model is copied again and has another key");
        m.put<uint32_t>(model + 112, 100000);
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(sh.state == KILN_RENDER_SHAPE_UNREADABLE, "shapes: an array past Kiln's bounds is unreadable, not read");
        m.put<uint32_t>(model + 112, 2);
        m.put<float>(inst + 0x38 + 36, 3.0f);
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(sh.state == KILN_RENDER_SHAPE_UNREADABLE, "shapes: a pose without a unit rotation is unreadable");
        m.put<float>(inst + 0x38 + 36, 1.0f);
        m.put<uint64_t>(res + 0x38, 0x99990000);
        kout::read_shape(m, l, inst, cache, sh, &copied);
        check(sh.state == KILN_RENDER_SHAPE_UNREADABLE, "shapes: a model that cannot be read is unreadable");
        m.put<uint64_t>(res + 0x38, model);
        kout::read_shape(m, l, inst, cache, sh, &copied);

        const int before = m.reads;
        kout::read_shape(m, l, UINTPTR_MAX - static_cast<uintptr_t>(l.inst_resource) + 17, cache, sh);
        check(sh.state == KILN_RENDER_SHAPE_UNREADABLE && m.reads == before,
              "shapes: overflowing instance addresses are rejected before dereference");
        kout::read_shape(m, l, inst, cache, sh);

        // the Book: only a shown through-walls request answers; the head on request, a short buffer refused
        World w;
        w.models[1001] = w.r.make(7);
        w.models[1002] = w.r.make(8);
        w.book.add(11, 1001, opts(gold, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 1);
        w.book.add(11, 1002, opts(gold), 0, 2);
        w.step();
        check(w.last.targets.size() == 2 && w.last.targets[0].wall && !w.last.targets[1].wall,
              "shapes: the plan marks the entities a through-walls request names");
        std::unordered_map<KilnEntity, kout::Shape> shapes;
        shapes[1001] = sh;
        w.book.set_shapes(shapes);
        const auto blank = [] {
            KilnRenderOutlineShape b{};
            b.size = sizeof b;
            b.state = KILN_RENDER_SHAPE_NONE;
            return b;
        };
        KilnRenderOutlineShape o = blank();
        check(w.book.shape(1, &o, nullptr, 0, false) == KILN_OK && o.state == KILN_RENDER_SHAPE_OK && o.head_bytes == 524 &&
                  o.model_key == sh.key && o.position[1] == 41.5 && o.rotation[3] == 1,
              "shapes: a shown through-walls request has its entity's shape");
        std::vector<uint8_t> buf(600);
        check(w.book.shape(1, &o, buf.data(), 100, false) == KILN_ERR_BUFFER_TOO_SMALL, "shapes: a short head buffer is refused");
        check(w.book.shape(1, &o, buf.data(), 600, false) == KILN_OK && std::memcmp(buf.data(), sh.head->data(), 524) == 0,
              "shapes: the head is copied");
        o = blank();
        check(w.book.shape(2, &o, nullptr, 0, false) == KILN_OK && o.state == KILN_RENDER_SHAPE_NONE,
              "shapes: a plain outline has none");
        o = blank();
        check(w.book.shape(1, &o, nullptr, 0, true) == KILN_OK && o.state == KILN_RENDER_SHAPE_OFF, "shapes: off on this build");
        check(w.book.shape(77, &o, nullptr, 0, false) == KILN_ERR_NOT_FOUND, "shapes: an unknown handle");
        w.book.clear(11);
        check(w.book.shape_count() == 0, "shapes: unloading the last owner releases cached heads without another stage");
        o = blank();
        check(w.book.shape(1, &o, nullptr, 0, false) == KILN_ERR_NOT_FOUND || o.state == KILN_RENDER_SHAPE_NONE,
              "shapes: a cleared owner's request has none (its mod unloaded)");

        // ---- the box skip (outline-box-skip, 0.2.0-dev.32.28): KILN_RENDER_OUTLINE_NO_SHAPES ----
        check(KILN_RENDER_OUTLINE_NO_SHAPES == 4u && KILN_RENDER_OUTLINE_NO_SHAPES != KILN_RENDER_OUTLINE_PULSE &&
                  KILN_RENDER_OUTLINE_NO_SHAPES != KILN_RENDER_OUTLINE_THROUGH_WALLS &&
                  kout::kKnownFlags == (KILN_RENDER_OUTLINE_PULSE | KILN_RENDER_OUTLINE_THROUGH_WALLS | KILN_RENDER_OUTLINE_NO_SHAPES) &&
                  (8u & ~kout::kKnownFlags) != 0,
              "box skip: the next free flag bit; outline_add takes it and still refuses a bit after it");
        // the stage's loop (outline.cpp read_shapes): each shown target the plan marks reads its shape through read_shape
        auto stage = [&](World& s) {
            m.reads = 0;
            size_t n = 0;
            for (size_t i = 0; i < s.last.targets.size() && i < s.res.size(); ++i) {
                if (!kout::reads_shape(s.last.targets[i], s.res[i])) continue;
                kout::HeadCache c;
                kout::Shape x;
                bool copied = false;
                kout::read_shape(m, l, inst, c, x, &copied);
                ++n;
            }
            return n;
        };
        constexpr uint32_t kBox = KILN_RENDER_OUTLINE_THROUGH_WALLS | KILN_RENDER_OUTLINE_NO_SHAPES;
        World auto_w;
        auto_w.models[1001] = auto_w.r.make(7);
        auto_w.book.add(11, 1001, opts(gold, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 1);
        auto_w.step();
        check(auto_w.res.size() == 1 && auto_w.res[0] == kout::kShown && stage(auto_w) == 1 && m.reads == 5,
              "box skip: a shown through-walls target without the flag reads its shape (the first step's 5 reads)");
        World box;
        box.models[1001] = box.r.make(7);
        box.book.add(11, 1001, opts(gold, 0, kBox), 0, 1);
        box.step();
        check(box.res.size() == 1 && box.res[0] == kout::kShown && box.last.targets.size() == 1 && !box.last.targets[0].wall,
              "box skip: the box target shows and the plan does not mark it for a shape read");
        check(stage(box) == 0 && m.reads == 0, "box skip: a through-walls target with NO_SHAPES makes no shape reads");
        check(box.book.wall_entities() == std::vector<KilnEntity>{1001}, "box skip: the box still has its position read");
        const double box_at[3] = {512.25, 41.5, 2048.0};
        box.book.set_position(1001, true, box_at, 7);
        check(info(box.book, 1).position_ok == 1 && info(box.book, 1).position[2] == 2048.0,
              "box skip: and outline_info still carries it");
        shapes.clear();
        shapes[1001] = sh;
        box.book.set_shapes(shapes);
        check(box.book.shape_count() == 0, "box skip: a shape of an entity only NO_SHAPES requests name is not kept");
        o = blank();
        check(box.book.shape(1, &o, nullptr, 0, false) == KILN_OK && o.state == KILN_RENDER_SHAPE_NONE &&
                  box.book.shape(1, &o, nullptr, 0, true) == KILN_OK && o.state == KILN_RENDER_SHAPE_NONE,
              "box skip: its outline_shape says none, also where mesh shapes are off");
        // NO_SHAPES alone means nothing: no through-walls request, no position, no shape
        World bare;
        bare.models[1001] = bare.r.make(7);
        bare.book.add(11, 1001, opts(gold, 0, KILN_RENDER_OUTLINE_NO_SHAPES), 0, 1);
        bare.step();
        check(!bare.last.targets[0].wall && bare.book.wall_entities().empty() && stage(bare) == 0,
              "box skip: the flag without THROUGH_WALLS changes nothing");
        // two requests on one entity: the one that wants the shape keeps it read, and only that one answers it
        World mixed;
        mixed.models[1001] = mixed.r.make(7);
        mixed.book.add(11, 1001, opts(gold, 5, kBox), 0, 1);  // wins the entity: shown
        mixed.book.add(12, 1001, opts(green, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 2);  // waits (outshone)
        mixed.step();
        check(mixed.last.targets.size() == 1 && mixed.last.targets[0].wall && stage(mixed) == 1 && m.reads == 5,
              "box skip: an entity a box request and a mesh request both name is read once, for the mesh request");
        mixed.book.set_shapes(shapes);
        o = blank();
        check(mixed.book.shape_count() == 1 && mixed.book.shape(1, &o, nullptr, 0, false) == KILN_OK &&
                  o.state == KILN_RENDER_SHAPE_NONE,
              "box skip: the box request that shows has none, though the entity's shape is held for the other");
        mixed.book.remove(1);
        mixed.step();
        mixed.book.set_shapes(shapes);
        o = blank();
        check(mixed.book.shape(2, &o, nullptr, 0, false) == KILN_OK && o.state == KILN_RENDER_SHAPE_OK && stage(mixed) == 1,
              "box skip: the box request ended: the mesh request shows and has the entity's shape");
        mixed.book.remove(2);
        mixed.step();
        check(mixed.book.shape_count() == 0 && mixed.last.targets.empty() && stage(mixed) == 0 && m.reads == 0,
              "box skip: the last request that wants the shape ends: the entity's shape goes and nothing is read");
    }
    // ---- the stage's game memory (outline_mem.h, fix-outline-read): core's checked read, one call per read ----
    {
        // a stand-in for kiln.hooks' read_owned: serves ShapeMem's blocks as a Gate raw view does (a miss: NOT_FOUND)
        struct Hooks {
            KilnHooksApi api{};
            ShapeMem mem;
            int calls = 0;
            KilnOwner owner = 0;
            KilnResult force = KILN_OK;
        };
        static Hooks h;  // read_owned has no user pointer
        h = Hooks{};
        h.api.header.size = sizeof h.api;
        h.api.header.version = 2;
        h.api.read_owned = [](KilnOwner o, uintptr_t at, void* out, size_t n) -> KilnResult {
            ++h.calls;
            h.owner = o;
            if (h.force != KILN_OK) return h.force;
            return h.mem.read(at, out, n) ? KILN_OK : KILN_ERR_NOT_FOUND;
        };
        h.mem.blocks[0x1000] = std::vector<uint8_t>(0x100);
        h.mem.put<uint64_t>(0x1010, 0x1122334455667788ull);
        kout::OwnedMem mem(&h.api, 77);
        uint64_t v = 0;
        check(mem.read(0x1010, &v, sizeof v) && v == 0x1122334455667788ull && h.calls == 1 && h.owner == 77,
              "memory: a read is one read_owned call for kiln.ui's owner");
        check(!mem.read(0x9000, &v, sizeof v) && h.calls == 2, "memory: unreadable memory is a refused read");
        for (const KilnResult rc : {KILN_ERR_NOT_FOUND, KILN_ERR_REVOKED, KILN_ERR_UNAVAILABLE, KILN_ERR_INTERNAL}) {
            h.force = rc;
            check(!mem.read(0x1010, &v, sizeof v), "memory: any answer but OK is a refused read");
        }
        h.force = KILN_OK;
        h.calls = 0;
        check(!mem.read(0, &v, 8) && !mem.read(0x1010, &v, 0) && !mem.read(0x1010, &v, kout::kMaxHead + 1) &&
                  !mem.read(UINTPTR_MAX - 3, &v, 8) && h.calls == 0,
              "memory: a null address, no bytes, more than Kiln's bound or an address overflow are refused before core is asked");
        KilnHooksApi old = h.api;  // a kiln-core whose table ends before read_owned
        old.header.size = offsetof(KilnHooksApi, read_owned);
        check(!kout::OwnedMem::usable(&old) && !kout::OwnedMem(&old, 77).read(0x1010, &v, 8) && h.calls == 0,
              "memory: a kiln.hooks table without read_owned reads nothing");
        old = h.api;
        old.read_owned = nullptr;
        check(!kout::OwnedMem::usable(&old) && !kout::OwnedMem::usable(nullptr) && kout::OwnedMem::usable(&h.api),
              "memory: usable() asks for the member itself");
        // read_shape through it: the same shape as straight over the bytes, and the reads it costs per outline and step
        kout::ShapeLayout l;
        l.inst_resource = 0x108, l.res_model = 0x38, l.inst_pose = 0x38;
        l.model_size = 352, l.mesh_size = 56, l.lod_size = 12, l.pose_size = 56, l.meshes = 108, l.lods = 116;
        for (int k = 0; k < 3; ++k) l.pos[k] = 8 * k, l.scl[k] = 40 + 4 * k;
        for (int k = 0; k < 4; ++k) l.rot[k] = 24 + 4 * k;
        const uintptr_t inst = 0x10000, res = 0x20000, model = 0x30000;
        h.mem.blocks[inst] = std::vector<uint8_t>(0x200);
        h.mem.blocks[res] = std::vector<uint8_t>(0x100);
        h.mem.blocks[model] = std::vector<uint8_t>(2000);
        h.mem.put<uint64_t>(inst + 0x108, res);
        h.mem.put<uint64_t>(res + 0x38, model);
        h.mem.put<int64_t>(inst + 0x38, int64_t(512) << 32);
        h.mem.put<int64_t>(inst + 0x40, int64_t(41) << 32);
        h.mem.put<int64_t>(inst + 0x48, int64_t(2048) << 32);
        h.mem.put<float>(inst + 0x38 + 36, 1.0f);
        for (int k = 0; k < 3; ++k) h.mem.put<float>(inst + 0x38 + 40 + 4 * k, 1.0f);
        h.mem.put<int32_t>(model + 108, 400 - 108), h.mem.put<uint32_t>(model + 112, 2);
        h.mem.put<int32_t>(model + 116, 512 - 116), h.mem.put<uint32_t>(model + 120, 1);
        kout::HeadCache cache;
        kout::Shape sh;
        bool copied = false, faulted = true;
        h.calls = 0;
        kout::read_shape(mem, l, inst, cache, sh, &copied, &faulted);
        check(sh.state == KILN_RENDER_SHAPE_OK && copied && !faulted && sh.pos[0] == 512 && sh.head && sh.head->size() == 524,
              "memory: read_shape works through core's read");
        check(h.calls == 5, "memory: an outline's first step reads the resource, the model pointer, the pose, the root and the head");
        h.calls = 0;
        kout::read_shape(mem, l, inst, cache, sh, &copied, &faulted);
        check(sh.state == KILN_RENDER_SHAPE_OK && !copied && h.calls == 4,
              "memory: every later step is 4 reads per outline (resource, model pointer, pose, root)");
        h.force = KILN_ERR_NOT_FOUND;
        kout::read_shape(mem, l, inst, cache, sh, &copied, &faulted);
        check(sh.state == KILN_RENDER_SHAPE_UNREADABLE && faulted, "memory: a refused read is the faulted answer the stage turns shapes off on");

        // review-outline-read: a strict frame budget (kiln.json gate.frameBudget.hard) refuses a read the way unreadable
        // memory does; kiln.gate's lease tells the two apart, and a spent budget never turns shapes off
        struct Gate {
            KilnGateApi api{};
            uint32_t left = 0;
            KilnResult open = KILN_OK;
            int opens = 0, closes = 0;
            KilnOwner owner = 0;
            uint32_t world = 99;
        };
        static Gate g;
        g = Gate{};
        g.api.header.size = sizeof g.api;
        g.api.header.version = KILN_GATE_VERSION;
        g.api.frame_open = [](KilnOwner o, uint32_t wk, KilnGateFrame* f) -> KilnResult {
            ++g.opens, g.owner = o, g.world = wk;
            if (g.open != KILN_OK) return g.open;
            *f = KilnGateFrame{};
            f->size = sizeof *f, f->world_kind = wk, f->reads_left = g.left;
            return KILN_OK;
        };
        g.api.frame_close = [](KilnGateFrame*) { ++g.closes; };
        check(kout::budget_spent(&g.api, 77, KILN_WORLD_CLIENT) && g.opens == 1 && g.closes == 1 && g.owner == 77 &&
                  g.world == KILN_WORLD_CLIENT,
              "budget: no reads left in this step is a spent budget (the lease is closed again)");
        g.left = 3;
        check(!kout::budget_spent(&g.api, 77, KILN_WORLD_CLIENT), "budget: reads left: the refusal was the memory's");
        g.left = 0, g.open = KILN_ERR_WRONG_THREAD;
        check(!kout::budget_spent(&g.api, 77, KILN_WORLD_CLIENT) && g.closes == 2,
              "budget: a lease kiln.gate does not open (another thread, a revoked owner) is not a spent budget");
        KilnGateApi short_gate = g.api;
        short_gate.header.size = offsetof(KilnGateApi, frame_open);
        g.open = KILN_OK;
        const int opens = g.opens;
        check(!kout::budget_spent(nullptr, 77, KILN_WORLD_CLIENT) && !kout::budget_spent(&short_gate, 77, KILN_WORLD_CLIENT) &&
                  g.opens == opens,
              "budget: no kiln.gate, or a table without leases: not a spent budget (and nothing is asked)");

        // the stage's answer to a spent budget: the shapes it read this step, the last step's for the ones it did not read
        World w;
        w.models[1001] = w.r.make(7);
        w.models[1002] = w.r.make(8);
        w.book.add(11, 1001, opts(gold, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 1);
        w.book.add(11, 1002, opts(gold, 0, KILN_RENDER_OUTLINE_THROUGH_WALLS), 0, 2);
        w.step();
        kout::Shape a = sh, b = sh;
        a.state = b.state = KILN_RENDER_SHAPE_OK;
        a.head = b.head = cache.head;
        a.step = 1, b.step = 1;
        std::unordered_map<KilnEntity, kout::Shape> both{{1001, a}, {1002, b}};
        w.book.set_shapes(both);
        a.step = 2;
        w.book.set_shapes({{1001, a}}, true);
        KilnRenderOutlineShape o1{}, o2{};
        o1.size = o2.size = sizeof o1;
        o1.state = o2.state = KILN_RENDER_SHAPE_NONE;
        check(w.book.shape(1, &o1, nullptr, 0, false) == KILN_OK && o1.state == KILN_RENDER_SHAPE_OK && o1.step == 2 &&
                  w.book.shape(2, &o2, nullptr, 0, false) == KILN_OK && o2.state == KILN_RENDER_SHAPE_OK && o2.step == 1,
              "budget: a step cut short keeps the last step's shape for an outline it did not read");
        w.book.set_shapes({{1001, a}});
        o2 = KilnRenderOutlineShape{};
        o2.size = sizeof o2, o2.state = KILN_RENDER_SHAPE_NONE;
        check(w.book.shape(2, &o2, nullptr, 0, false) == KILN_OK && o2.state == KILN_RENDER_SHAPE_NONE,
              "budget: a whole step still drops the shapes it did not read");
    }
    // ---- one mod, one chest: shown, then removed and given back ----
    {
        World w;
        const uint32_t chest = w.r.make(7);
        w.models[1001] = chest;
        check(w.book.add(11, 1001, opts(gold), 0, 1) == KILN_OK, "add");
        check(info(w.book, 1).state == KILN_RENDER_OUTLINE_WAITING && info(w.book, 1).reason == KILN_RENDER_OUTLINE_PENDING,
              "a new request waits for the next step");
        w.step();
        check(w.r.at(chest) == 4, "the chest's instance shows Kiln's first group");
        check(info(w.book, 1).state == KILN_RENDER_OUTLINE_SHOWN && info(w.book, 1).group == 4, "state shown, group 4");
        check(w.slots[0].used && w.slots[0].rgba == gold && !w.slots[1].used, "group 4 is gold, group 5 unused");
        const uint64_t writes = w.r.writes;
        w.step();
        check(w.r.writes == writes, "a shown outline is not written again every step");
        check(w.book.remove(1) == KILN_OK && info(w.book, 1).state == KILN_RENDER_OUTLINE_ENDED &&
                  info(w.book, 1).reason == KILN_RENDER_OUTLINE_REMOVED, "remove ends it (REMOVED)");
        w.step();
        check(w.r.at(chest) == 0, "the instance is given back to no highlight");
        check(w.applied.groups.empty(), "the stage forgets it");
        check(w.book.remove(1) == KILN_OK, "removing an ended request again is fine");
        check(w.book.remove(999) == KILN_ERR_NOT_FOUND, "an unknown handle: NOT_FOUND");
    }
    // ---- several mods on one entity: priority, then newest; the loser takes over when the winner goes ----
    {
        World w;
        const uint32_t chest = w.r.make(3);
        w.models[50] = chest;
        w.book.add(1, 50, opts(gold, 0), 0, 10);
        w.book.add(2, 50, opts(green, 5), 0, 11);
        w.book.add(3, 50, opts(blue, 5), 0, 12);
        w.step();
        check(info(w.book, 12).state == KILN_RENDER_OUTLINE_SHOWN, "highest priority, newest wins (blue)");
        check(info(w.book, 11).reason == KILN_RENDER_OUTLINE_OUTSHONE && info(w.book, 10).reason == KILN_RENDER_OUTLINE_OUTSHONE,
              "the others wait, outshone");
        check(w.slots[0].rgba == blue && !w.slots[1].used, "only the winner's colour takes a group");
        w.book.clear(3);
        w.step();
        check(info(w.book, 11).state == KILN_RENDER_OUTLINE_SHOWN, "mod 3 unloads: mod 2 (green) shows");
        check(w.r.at(chest) == 4 || w.r.at(chest) == 5, "the chest keeps a Kiln group");
        const int g = w.r.at(chest);
        check((g == 4 ? w.slots[0] : w.slots[1]).rgba == green, "its group is green now");
        check(info(w.book, 12).state == KILN_RENDER_OUTLINE_ENDED && info(w.book, 12).reason == KILN_RENDER_OUTLINE_REMOVED,
              "clear ends the owner's requests");
        w.book.clear(3);
        check(info(w.book, 12).state == 0xFFFF, "a second clear forgets the owner's ended requests");
    }
    // ---- the game's own highlight goes first; Kiln takes over when it is back to 0 ----
    {
        World w;
        const uint32_t chest = w.r.make(9);
        w.models[77] = chest;
        w.book.add(1, 77, opts(gold), 0, 1);
        w.r.inst[9].group = 2;  // the building cursor hovers it (ValidState)
        w.step();
        check(w.r.at(chest) == 2 && info(w.book, 1).state == KILN_RENDER_OUTLINE_GAME, "the game's ValidState stays, state GAME");
        w.r.inst[9].group = 0;  // the hover ended
        w.step();
        check(w.r.at(chest) == 4 && info(w.book, 1).state == KILN_RENDER_OUTLINE_SHOWN, "then Kiln's group shows");
        w.r.inst[9].group = 1;  // the cursor again (InvalidState) while Kiln's group is on
        w.step();
        check(w.r.at(chest) == 1 && info(w.book, 1).state == KILN_RENDER_OUTLINE_GAME, "a game group over Kiln's wins again");
        w.book.remove(1);
        w.step();
        check(w.r.at(chest) == 1, "ending the outline does not take the game's group away");
        // another tool's group (Greeneye's Find uses 7)
        w.r.inst[9].group = 7;
        w.book.add(1, 77, opts(gold), 0, 2);
        w.step();
        check(w.r.at(chest) == 7 && info(w.book, 2).state == KILN_RENDER_OUTLINE_GAME, "another tool's group is left alone");
    }
    // ---- mods first (kiln.json ui.outlines) ----
    {
        World w;
        w.setting = kout::kModsFirst;
        const uint32_t chest = w.r.make(4);
        w.models[5] = chest;
        w.r.inst[4].group = 2;
        w.book.add(1, 5, opts(gold), 0, 1);
        w.step();
        check(w.r.at(chest) == 4 && info(w.book, 1).state == KILN_RENDER_OUTLINE_SHOWN, "mods-first: Kiln's group over the game's");
        // a partial apply (the stage's later slices) re-applies only the listed targets
        w.r.inst[4].group = 2;
        std::vector<uint8_t> res;
        std::vector<size_t> which{0};
        kout::apply(w.r, w.renderer, w.last, w.applied, res, &which, false);
        check(w.r.at(chest) == 4 && res[0] == kout::kShown, "mods-first: a later slice takes it back");
        // another tool's group is never taken, mods first or not (Greeneye's Quick Deposit 6, Find and TWMM 7)
        const uint32_t qd = w.r.make(6), find = w.r.make(7);
        w.models[6] = qd;
        w.models[7] = find;
        w.r.inst[6].group = 6;
        w.r.inst[7].group = 7;
        w.book.add(1, 6, opts(gold), 0, 2);
        w.book.add(1, 7, opts(gold), 0, 3);
        w.step();
        check(w.r.at(qd) == 6 && w.r.at(find) == 7, "mods-first: Quick Deposit's 6 and Find's 7 are left alone");
        check(info(w.book, 2).state == KILN_RENDER_OUTLINE_GAME && info(w.book, 3).state == KILN_RENDER_OUTLINE_GAME,
              "mods-first: another tool's group shows instead (GAME)");
        res.clear();
        which = {w.last.index.at(6), w.last.index.at(7)};
        kout::apply(w.r, w.renderer, w.last, w.applied, res, &which, false);
        check(w.r.at(qd) == 6 && w.r.at(find) == 7, "mods-first: a later slice leaves them alone too");
        w.book.remove(2);
        w.book.remove(3);
        w.step();
        check(w.r.at(qd) == 6 && w.r.at(find) == 7, "ending the outlines leaves another tool's groups as they were");
        w.r.inst[6].group = 0;  // Quick Deposit let go
        w.book.add(1, 6, opts(gold), 0, 4);
        w.step();
        check(w.r.at(qd) == 4, "then the model is Kiln's to take");
    }
    // ---- the slice's targets (the stage's later slices) ----
    {
        kout::Plan p;
        p.targets = {{100, 1, 4}, {205, 2, 4}, {300, 3, 5}};
        p.index = {{100, 0}, {205, 1}, {300, 2}};
        struct Row {
            uint32_t id;
            uint32_t pad[3];
        };
        const Row rows[5] = {{7, {}}, {300, {}}, {205, {}}, {9, {}}, {100, {}}};
        std::vector<size_t> which{42};
        kout::slice_targets(p, rows, 5, sizeof(Row), which);
        check((which == std::vector<size_t>{2, 1, 0}), "slice_targets: the plan's targets in the slice's row order (stride 16)");
        kout::slice_targets(p, rows, 1, sizeof(Row), which);
        check(which.empty(), "slice_targets: none in the slice");
        kout::slice_targets(p, nullptr, 0, sizeof(Row), which);
        check(which.empty(), "slice_targets: an empty slice");
    }
    // ---- the model handles between steps (ModelCache) ----
    {
        kout::ModelCache c;
        std::map<KilnEntity, uint32_t> world;  // the entities' ModelComponent handles
        std::map<KilnEntity, int> reads;
        auto read = [&](KilnEntity e) {
            ++reads[e];
            return world.count(e) ? world[e] : 0u;
        };
        std::vector<KilnEntity> ents;
        for (KilnEntity e = 1000; e < 1100; ++e) ents.push_back(e), world[e] = 0x01000000u | e;
        std::unordered_map<KilnEntity, uint32_t> out;
        uint64_t step = 1;
        check(c.update(ents, step++, read, out) == kout::kModelReadsPerStep, "a step reads at most 64 handles");
        check(out.size() == kout::kModelReadsPerStep, "the ones read are planned");
        out.clear();
        check(c.update(ents, step++, read, out) <= kout::kModelReadsPerStep, "the rest the next step");
        check(out.size() == 100 && out.at(1099) == (0x01000000u | 1099), "every handle known");
        reads.clear();
        uint32_t total = 0;
        for (int s = 0; s < int(kout::kModelRefreshSteps); ++s) {
            out.clear();
            total += c.update(ents, step++, read, out);
            if (out.size() != 100) check(false, "every known handle is planned at every step");
        }
        bool once = reads.size() == 100;
        for (const auto& [e, n] : reads) once = once && n == 1;
        check(total == 100 && once, "then each handle is read once per 16 steps");
        // the stage found 1005's handle destroyed: the component names a new model now
        world[1005] = 0x02000000u | 1005;
        c.stale(1005, 0x01000000u | 1005);
        out.clear();
        reads.clear();
        c.update(ents, step, read, out);
        check(reads[1005] == 1 && out.at(1005) == (0x02000000u | 1005), "a stale handle is read again at once");
        // hidden: the component still names the destroyed instance
        c.stale(1006, 0x01000000u | 1006);
        out.clear();
        c.update(ents, ++step, read, out);
        check(!out.count(1006), "a handle still named after the stage found it destroyed is planned as no model");
        c.stale(1006, 0x01000000u | 1006);
        reads.clear();
        out.clear();
        c.update(ents, ++step, read, out);
        check(reads[1006] == 0, "and is not read every step for it");
        world[1006] = 0x03000000u | 1006;  // shown again: a new model
        out.clear();
        for (int s = 0; s < int(kout::kModelRefreshSteps) && !out.count(1006); ++s) {
            out.clear();
            c.update(ents, ++step, read, out);
        }
        check(out.count(1006) && out.at(1006) == (0x03000000u | 1006), "its new model is found by the refresh round");
        // stale ones go first when the budget is short
        kout::ModelCache d;
        std::vector<KilnEntity> high;
        for (KilnEntity e = 500; e < 564; ++e) high.push_back(e), world[e] = 0x01000000u | e;
        out.clear();
        check(d.update(high, 1, read, out) == 64 && out.size() == 64, "64 handles read");
        std::vector<KilnEntity> many;
        for (KilnEntity e = 1; e <= 200; ++e) many.push_back(e), world[e] = 0x01000000u | e;
        many.insert(many.end(), high.begin(), high.end());  // sorted: 200 new ones before them
        world[563] = 0x05000000u | 563;
        d.stale(563, 0x01000000u | 563);
        d.stale(500, 0);  // a handle 0 is never stale
        reads.clear();
        out.clear();
        check(d.update(many, 2, read, out) == kout::kModelReadsPerStep, "a full step");
        check(reads[563] == 1 && out.at(563) == (0x05000000u | 563), "a stale handle is read before 200 new ones");
        check(reads[500] == 0 && out.at(500) == (0x01000000u | 500), "the others keep their handles");
        // entities without a request any more are forgotten
        d.update({1, 2}, 3, read, out);
        check(d.size() == 2, "entities the book dropped are forgotten");
    }
    // ---- off ----
    {
        World w;
        w.setting = kout::kOff;
        const uint32_t chest = w.r.make(4);
        w.models[5] = chest;
        w.book.add(1, 5, opts(gold), 0, 1);
        w.step();
        check(w.r.at(chest) == 0 && info(w.book, 1).reason == KILN_RENDER_OUTLINE_SWITCHED_OFF, "off: nothing set, SWITCHED_OFF");
        check(!w.slots[0].used && !w.slots[1].used, "off: no group coloured");
        w.setting = kout::kGameFirst;
        w.step();
        check(w.r.at(chest) == 4, "back on: shown");
        w.setting = kout::kOff;
        w.step();
        check(w.r.at(chest) == 0, "switched off while shown: given back");
    }
    // ---- no model, a model made later, a model remade (new handle) ----
    {
        World w;
        w.book.add(1, 42, opts(gold), 0, 1);
        w.step();
        check(info(w.book, 1).state == KILN_RENDER_OUTLINE_WAITING && info(w.book, 1).reason == KILN_RENDER_OUTLINE_NO_MODEL,
              "no model known: NO_MODEL");
        const uint32_t m1 = w.r.make(20);
        w.models[42] = m1;
        w.step();
        check(w.r.at(m1) == 4, "the model appears: shown");
        w.r.destroy(m1);  // hidden or streamed out: the instance is destroyed, the handle is stale
        w.step();
        check(info(w.book, 1).reason == KILN_RENDER_OUTLINE_NO_MODEL, "a stale handle: NO_MODEL, nothing written");
        const uint32_t m2 = w.r.make(20);  // the game makes it again (same index, next generation)
        check(m2 != m1, "a new generation");
        w.models[42] = m2;
        w.step();
        check(w.r.at(m2) == 4 && info(w.book, 1).state == KILN_RENDER_OUTLINE_SHOWN, "the new model shows it");
    }
    // ---- despawn, world change, owner revoked, expiry ----
    {
        World w;
        const uint32_t a = w.r.make(1), b = w.r.make(2), c = w.r.make(3);
        w.models[100] = a, w.models[200] = b, w.models[300] = c;
        w.book.add(1, 100, opts(gold), 0, 1);
        w.book.add(2, 200, opts(gold), 0, 2);
        w.book.add(3, 300, opts(gold, 0, 0, 500), 1000, 3);
        w.step();
        check(w.r.at(a) == 4 && w.r.at(b) == 4 && w.r.at(c) == 4, "three outlines shown");
        w.book.end_entity(100, KILN_RENDER_OUTLINE_DESPAWNED);
        w.r.destroy(a);
        w.models.erase(100);
        w.step();
        check(info(w.book, 1).reason == KILN_RENDER_OUTLINE_DESPAWNED && w.applied.groups.size() == 2, "despawn ends it");
        w.book.end_owner(2, KILN_RENDER_OUTLINE_OWNER);
        w.step();
        check(info(w.book, 2).reason == KILN_RENDER_OUTLINE_OWNER && w.r.at(b) == 0, "owner revoked: ended, given back");
        w.book.expire(1499);
        check(info(w.book, 3).state != KILN_RENDER_OUTLINE_ENDED, "not expired at 499 ms");
        w.book.expire(1500);
        check(info(w.book, 3).reason == KILN_RENDER_OUTLINE_EXPIRED, "expired at 500 ms");
        w.step();
        check(w.r.at(c) == 0, "an expired outline is given back");
        // world change: the stage meets another renderer; what Kiln set in the old one is forgotten, not written
        w.book.add(4, 300, opts(gold), 0, 4);
        w.step();
        check(w.r.at(c) == 4, "shown again");
        w.book.end_all(KILN_RENDER_OUTLINE_WORLD);
        check(info(w.book, 4).reason == KILN_RENDER_OUTLINE_WORLD, "the client world ended: WORLD");
        FakeRenderer other;
        kout::Plan p = w.book.plan(w.models, w.setting, w.slots);
        std::vector<uint8_t> res;
        kout::apply(other, 0x2000, p, w.applied, res, nullptr, true);
        check(w.applied.groups.empty() && other.calls == 0, "a new renderer: nothing restored into it");
        // the next world's renderer at the old address: the session tells them apart
        w.book.add(5, 300, opts(gold), 0, 5);
        const uint32_t c2 = w.r.make(3);
        w.models[300] = c2;
        p = w.book.plan(w.models, w.setting, w.slots, 1);
        kout::apply(w.r, w.renderer, p, w.applied, res, nullptr, true);
        check(w.r.at(c2) == 4 && w.applied.session == 1, "session 1 shown");
        w.book.end_all(KILN_RENDER_OUTLINE_WORLD);
        w.r.inst[3].group = 4;  // the new world's instance at the same handle shows group 4 (say, another outline of it)
        p = w.book.plan(w.models, w.setting, w.slots, 2);
        const uint64_t before = w.r.writes;
        kout::apply(w.r, w.renderer, p, w.applied, res, nullptr, true);
        check(w.r.writes == before && w.applied.groups.empty(), "session 2 at the same renderer address: nothing of session 1 restored");
    }
    // ---- colours: two groups, a third pair shares the nearest; pairs keep their group ----
    {
        World w;
        for (uint32_t i = 1; i <= 4; ++i) w.models[i] = w.r.make(i);
        w.book.add(1, 1, opts(gold, 3), 0, 1);
        w.book.add(1, 2, opts(green, 2), 0, 2);
        w.step();
        const int g_gold = w.r.at(w.models[1]), g_green = w.r.at(w.models[2]);
        check(g_gold != g_green && (g_gold == 4 || g_gold == 5) && (g_green == 4 || g_green == 5), "two colours, two groups");
        w.book.add(1, 3, opts(0xFFD040FFu, 1), 0, 3);  // nearly gold, lowest priority
        w.step();
        check(w.r.at(w.models[3]) == g_gold && info(w.book, 3).merged == 1, "a third colour shares the nearest group (merged)");
        check(w.r.at(w.models[1]) == g_gold && w.r.at(w.models[2]) == g_green, "the first two keep their groups");
        w.book.add(1, 4, opts(green, 0, KILN_RENDER_OUTLINE_PULSE), 0, 4);  // green but pulsing: another pair
        w.step();
        check(info(w.book, 4).merged == 1 && info(w.book, 1).merged == 0, "a pulsing green is its own pair (merged here)");
        w.book.remove(1);  // gold goes: the near-gold pair and the pulsing green compete for gold's group
        w.step();
        check(info(w.book, 2).merged == 0 && w.r.at(w.models[2]) == g_green, "green keeps its group");
        check(info(w.book, 3).merged == 0 && w.r.at(w.models[3]) == g_gold, "near-gold (priority 1) takes gold's free group");
        check(info(w.book, 4).merged == 1, "the pulsing green (priority 0) still shares");
    }
    // ---- palette ----
    {
        check(kout::to_game_color(0xFF000080u) == 0x800000FFu, "RGBA red -> the game's AABBGGRR");
        const uint64_t on = kout::slot_word(0x40C4FFFFu, false);
        check(kout::palette_value(0, 0x11223344u, 0) == 0x11223344u, "an unused group passes the game's colour through");
        check(kout::palette_value(on, 0, 123) == kout::to_game_color(0x40C4FFFFu), "a used group gets Kiln's colour");
        const uint64_t pulse = kout::slot_word(0xC8C8C8FFu, true);
        uint32_t lo = 255, hi = 0;
        for (uint64_t t = 0; t < kout::kPulseMs; t += 10) {
            const uint32_t v = kout::palette_value(pulse, 0, t);
            lo = std::min(lo, v & 0xFF), hi = std::max(hi, v & 0xFF);
            if ((v >> 24) != 0xFF) check(false, "a pulse keeps alpha");
        }
        check(lo >= 79 && lo <= 81 && hi >= 199 && hi <= 200, "a pulse breathes from 40 % to 100 %");
    }
    // ---- the player's switch ----
    {
        check(kout::parse_setting("") == kout::kGameFirst, "no kiln.json: game first");
        check(kout::parse_setting(R"({"ui": {"outlines": "mods-first"}})") == kout::kModsFirst, "mods-first");
        check(kout::parse_setting(R"({ // comment
            "ui": {"outlines": "off"}})") == kout::kOff, "off, with a comment");
        check(kout::parse_setting(R"({"ui": {"outlines": 3}})") == kout::kGameFirst, "a wrong type: game first");
        check(kout::parse_setting("{not json") == kout::kGameFirst, "broken json: game first");
    }
    // ---- budget, kept ended requests ----
    {
        kout::Book b;
        for (uint32_t i = 0; i < kout::kMaxPerOwner; ++i) b.add(9, 1 + i, opts(gold), 0, 1 + i);
        check(b.add(9, 5000, opts(gold), 0, 5000) == KILN_ERR_BUFFER_TOO_SMALL, "1024 live requests per owner");
        check(b.add(8, 5000, opts(gold), 0, 5001) == KILN_OK, "another owner is not limited by it");
        b.end_owner(9, KILN_RENDER_OUTLINE_OWNER);
        check(b.add(9, 5000, opts(gold), 0, 5002) == KILN_OK, "ended requests do not count");
        for (uint32_t i = 0; i < kout::kEndedKeep + 10; ++i) {
            b.add(7, 1, opts(gold), 0, 10000 + i);
            b.remove(10000 + i);
        }
        check(info(b, 1).state == 0xFFFF && info(b, 10000 + kout::kEndedKeep + 9).state == KILN_RENDER_OUTLINE_ENDED,
              "only the newest 4096 ended requests are kept");
        const auto c = b.counts();
        check(c.requests == 2 && c.entities == 1, "counts");
    }
    std::printf("outline_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
