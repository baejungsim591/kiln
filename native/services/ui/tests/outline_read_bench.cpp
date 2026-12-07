// SPDX-License-Identifier: MIT
// kiln#202 (fix-outline-read): what kiln.ui's through-walls outlines cost each client step in game-memory reads, before and
// after. A Windows microbench (build: native/spikes/hooksv2, target outline_read_bench; run it on Windows: Wine's timings
// are not Windows' timings). It runs N outlines (1, 2, 8, 32) for many steps through the production code:
//  - kout::read_shape (outline_core.h), the stage's per-entity read: the instance's resource, the resource's model pointer,
//    the instance's pose and the model's root (4 reads), the model's head too when the model changed;
//  - "after": kout::OwnedMem (outline_mem.h, what outline.cpp reads with now) over the REAL kiln.hooks read_owned and the
//    real Gate (hooks_gate_test.cpp's harness: hooks.cpp, hooks_gate.cpp, gate_core.cpp, with the rest of kiln-core stubbed);
//  - "before": GameMem of 0.2.0-dev.32.13 to .27, copied here verbatim (VirtualQuery before every read).
// The memory is fake but real Windows pages: instances, resources and models laid out as the host test lays them, in one
// 344 MB uniform region (as the game's item data: VirtualQuery walks from the address to the region's end) or in 3 allocations
// per outline (a heap of many blocks). "start": the outlines' memory is the first MBs of the region, VirtualQuery's worst
// case; "spread": over the region.
// Build: native/build.sh outline_read_bench (cross-build, target in native/spikes/hooksv2); run the .exe on Windows. On
// kiln-win1 that is tools/release/lib/remote-win1-native.sh with a test suite like its "hooks" one that builds this target and
// runs bin/hooksv2/outline_read_bench.exe. Exit 0 = every check passed.
#define main hooks_gate_test_main
#include "../../../core/tests/hooks_gate_test.cpp"
#undef main

#include <cmath>

#include "../outline_mem.h"

namespace {

// 0.2.0-dev.32.13 to .27's GameMem, verbatim (native/services/ui/outline.cpp at 59c23c66): VirtualQuery for every read
bool seh_copy(uintptr_t at, void* out, size_t n) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(at), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
struct OldGameMem final : kout::MemIo {
    bool read(uintptr_t at, void* out, size_t n) override {
        if (!at || !n || n > kout::kMaxHead || n > UINTPTR_MAX - at) return false;
        const uintptr_t end = at + n;
        for (uintptr_t p = at; p < end;) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(p), &mbi, sizeof mbi) != sizeof mbi ||
                mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
            const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                   PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if (!(mbi.Protect & readable)) return false;
            const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            if (mbi.RegionSize > UINTPTR_MAX - base || base + mbi.RegionSize <= p) return false;
            p = base + mbi.RegionSize;
        }
        return seh_copy(at, out, n);
    }
};

struct CountingMem final : kout::MemIo {
    kout::MemIo& in;
    uint64_t reads = 0;
    explicit CountingMem(kout::MemIo& m) : in(m) {}
    bool read(uintptr_t at, void* out, size_t n) override { return ++reads, in.read(at, out, n); }
};

// the layout the host test uses (kiln.types on clients 26430625..27063612)
kout::ShapeLayout layout() {
    kout::ShapeLayout l;
    l.inst_resource = 0x108, l.res_model = 0x38, l.inst_pose = 0x38;
    l.model_size = 352, l.mesh_size = 56, l.lod_size = 12, l.pose_size = 56, l.meshes = 108, l.lods = 116;
    for (int k = 0; k < 3; ++k) l.pos[k] = 8 * k, l.scl[k] = 40 + 4 * k;
    for (int k = 0; k < 4; ++k) l.rot[k] = 24 + 4 * k;
    return l;
}

template <class T>
void put(uintptr_t at, T v) {
    std::memcpy(reinterpret_cast<void*>(at), &v, sizeof v);
}

// one outline's memory at three addresses (the instance 0x200 bytes, the resource 0x100, the model 2000)
void make_outline(uintptr_t inst, uintptr_t res, uintptr_t model, int i) {
    put<uint64_t>(inst + 0x108, res);
    put<uint64_t>(res + 0x38, model);
    put<int64_t>(inst + 0x38, int64_t(512 + i) << 32);
    put<int64_t>(inst + 0x40, int64_t(41) << 32);
    put<int64_t>(inst + 0x48, int64_t(2048 + i) << 32);
    put<float>(inst + 0x38 + 36, 1.0f);
    for (int k = 0; k < 3; ++k) put<float>(inst + 0x38 + 40 + 4 * k, 1.0f);
    put<int32_t>(model + 108, 400 - 108), put<uint32_t>(model + 112, 2);
    put<int32_t>(model + 116, 512 - 116), put<uint32_t>(model + 120, 1);
    put<uint32_t>(model + 0, 0xC0FFEE + static_cast<uint32_t>(i));
}

struct Outline {
    uintptr_t inst = 0;
    kout::HeadCache cache;
};

double now_us() {
    static const double per = 1e6 / [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * per;
}

uint64_t g_sink = 0;  // keeps the reads from being optimized away

// one client step: every outline's shape, as read_shapes does (the head cache of each kept between steps)
bool step_once(kout::MemIo& mem, const kout::ShapeLayout& l, std::vector<Outline>& os) {
    bool faulted_any = false;
    for (Outline& o : os) {
        kout::Shape sh;
        bool copied = false, faulted = false;
        kout::read_shape(mem, l, o.inst, o.cache, sh, &copied, &faulted);
        faulted_any |= faulted || sh.state != KILN_RENDER_SHAPE_OK;
        g_sink += sh.key + static_cast<uint64_t>(sh.pos[0]);
    }
    return !faulted_any;
}

// µs for one step with every outline's head cached (best of 3 batches of at least min_steps steps and 100 ms); the first
// step (heads copied, thread's memory types learned) is not counted
double per_step(kout::MemIo& mem, const kout::ShapeLayout& l, std::vector<Outline>& os, int min_steps, bool* ok) {
    for (Outline& o : os) o.cache = {};
    *ok = step_once(mem, l, os);
    double best = 1e18;
    for (int batch = 0; batch < 3; ++batch) {
        double spent = 0;
        int steps = 0;
        while (steps < min_steps || spent < 100000) {
            const double a = now_us();
            *ok &= step_once(mem, l, os);
            spent += now_us() - a;
            ++steps;
            turn();  // the gate's step moves on, as the world's does (not timed)
        }
        best = std::min(best, spent / steps);
    }
    return best;
}

std::vector<Outline> in_region(uint8_t* region, size_t size, int n, bool spread) {
    std::vector<Outline> os(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        // three blocks 64 KB apart; "spread": each outline's at its own part of the region, else the region's first MBs
        const size_t at = spread ? (size / static_cast<size_t>(n)) * static_cast<size_t>(i) + 4096 : static_cast<size_t>(i) * 4 * 65536;
        const auto base = reinterpret_cast<uintptr_t>(region) + at;
        make_outline(base, base + 65536, base + 2 * 65536, i);
        os[static_cast<size_t>(i)].inst = base;
    }
    return os;
}

}  // namespace

int main() {
    g_world_thread = GetCurrentThreadId();
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    g_state_dir = std::filesystem::path(tmp) / L"kiln-outline-read-bench";
    setup_image();
    g_counter = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    auto* hooks = service("kiln.hooks");
    auto* gate = service("kiln.gate");
    check(hooks && gate, "kiln.hooks and kiln.gate are registered services");
    if (!hooks || !gate) return 1;
    H = static_cast<const KilnHooksApi*>(hooks->table);
    check(hooks->init() && gate->init(), "kiln.hooks and kiln.gate start");
    kiln::hooks::boot_complete();
    check(log_has("the Native tier answers through kiln.gate's raw tier"), "the Native tier's raw back-end is registered with kiln.gate");
    kiln::gate::world_started(KILN_WORLD_SERVER, 1);
    const KilnOwner owner = kiln::reg::owner_create("kiln.ui");
    turn();
    check(kout::OwnedMem::usable(H), "the real kiln.hooks has read_owned (kout::OwnedMem::usable)");

    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    const kout::ShapeLayout l = layout();
    check(l.ok(), "the layout is usable");
    const size_t size = size_t{344} << 20;
    auto* region = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    check(region != nullptr, "a 344 MB region (the game's heap)");
    if (!region) return 1;
    for (size_t off = 0; off < size; off += 4096) region[off] = 1;  // every page in the working set, one uniform region

    kout::OwnedMem after(H, owner);
    OldGameMem before;
    std::printf("\n%s: outline_read_bench, %d logical CPUs; per step = every outline's read_shape, heads cached (4 reads each)\n",
                wine ? "WINE (not Windows' timings)" : "Windows", static_cast<int>(std::thread::hardware_concurrency()));
    std::printf("%-26s %3s  %14s %14s  %9s  %s\n", "memory", "N", "before us/step", "after us/step", "speedup", "after ns/read");

    struct Case {
        const char* name;
        bool spread, many;
    };
    const Case cases[] = {{"344 MB region, start", false, false}, {"344 MB region, spread", true, false}, {"3 allocations per outline", false, true}};
    double worst_after = 0, least_gain = 1e18;  // 32 outlines: the dearest step after; the smallest before/after in the big region
    for (const Case& c : cases) {
        for (const int n : {1, 2, 8, 32}) {
            std::vector<uint8_t*> blocks;
            std::vector<Outline> os;
            if (!c.many) {
                os = in_region(region, size, n, c.spread);
            } else {
                os.resize(static_cast<size_t>(n));
                for (int i = 0; i < n; ++i) {
                    uint8_t* b[3];
                    for (auto& x : b) {
                        x = static_cast<uint8_t*>(VirtualAlloc(nullptr, 262144, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                        if (!x) return check(false, "an allocation for the heap-of-blocks case"), 1;
                        x[0] = 1;
                        blocks.push_back(x);
                    }
                    make_outline(reinterpret_cast<uintptr_t>(b[0]), reinterpret_cast<uintptr_t>(b[1]), reinterpret_cast<uintptr_t>(b[2]), i);
                    os[static_cast<size_t>(i)].inst = reinterpret_cast<uintptr_t>(b[0]);
                }
            }
            // the same shapes both ways, and 4 reads an outline a step
            CountingMem counted(after);
            for (Outline& o : os) o.cache = {};
            bool same = step_once(counted, l, os);
            const uint64_t first_reads = counted.reads;
            counted.reads = 0;
            same &= step_once(counted, l, os);
            char what[160];
            std::snprintf(what, sizeof what, "%s, N=%d: %llu reads in the first step, %llu in a later one", c.name, n,
                          static_cast<unsigned long long>(first_reads), static_cast<unsigned long long>(counted.reads));
            check(same && first_reads == 5u * static_cast<unsigned>(n) && counted.reads == 4u * static_cast<unsigned>(n),
                  "5 reads an outline in its first step (head copied), 4 after", what);
            std::vector<Outline> a = os, b = os;
            for (Outline& o : a) o.cache = {};
            for (Outline& o : b) o.cache = {};
            bool eq = true;
            for (size_t i = 0; i < os.size(); ++i) {
                kout::Shape sa, sb;
                kout::read_shape(before, l, os[i].inst, a[i].cache, sa);
                kout::read_shape(after, l, os[i].inst, b[i].cache, sb);
                eq &= sa.state == KILN_RENDER_SHAPE_OK && sb.state == KILN_RENDER_SHAPE_OK && sa.key == sb.key && sa.pos[0] == sb.pos[0] &&
                      sa.pos[2] == sb.pos[2] && sa.head && sb.head && *sa.head == *sb.head;
            }
            check(eq, "the old read and the new one give the same shapes", c.name);
            bool ok_b = true, ok_a = true;
            const double tb = per_step(before, l, os, n >= 8 ? 3 : 10, &ok_b);
            const double ta = per_step(after, l, os, 200, &ok_a);
            check(ok_b && ok_a, "no read of either was refused", c.name);
            std::printf("%-26s %3d  %14.1f %14.1f  %8.0fx  %.0f\n", c.name, n, tb, ta, tb / ta, 1000 * ta / (4.0 * n));
            std::fflush(stdout);
            if (n == 32) {
                worst_after = std::max(worst_after, ta);
                if (!c.many) least_gain = std::min(least_gain, tb / ta);
            }
            for (uint8_t* x : blocks) VirtualFree(x, 0, MEM_RELEASE);
        }
    }
    // budgets (Windows only; Wine's pagemap reads and VirtualQuery cost otherwise)
    std::printf("\n32 outlines: the dearest step after is %.1f us; in the 344 MB region read_owned is at least %.0fx cheaper\n", worst_after,
                least_gain);
    check(wine || worst_after < 2000, "32 outlines cost under 2 ms a step through read_owned (Windows)", std::to_string(worst_after) + " us");
    check(wine || least_gain > 10, "...and in a big uniform region over 10 times less than VirtualQuery per read did (Windows)",
          std::to_string(least_gain) + "x");
    VirtualFree(region, 0, MEM_RELEASE);
    std::printf("outline_read_bench: %d passed, %d failed (sink %llu)\n", g_pass, g_fail, static_cast<unsigned long long>(g_sink));
    return g_fail ? 1 : 0;
}
