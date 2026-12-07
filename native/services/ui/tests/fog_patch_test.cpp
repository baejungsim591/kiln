// SPDX-License-Identifier: MIT
// The fog shader patcher (fog_patch.h) on its own, under ASan and UBSan: the fixture stand-in for the game's populate pass
// (fixtures/fog_min.hlsl), its refusals, Kiln's own modules (never candidates), truncations and random mutations (no crash,
// no read outside the module), and the scale the inserted code computes. usage:
//   fog_patch_test FIXTURES_DIR KILN_SHADERS_BUILD_DIR OUT_DIR
// It writes OUT_DIR/fog_min.patched.spv for fog_patch_test.sh to run spirv-val on.
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../fog_patch.h"
#include "kiln_vfx_params.h"

using namespace kui::fog;

// The cook's constants (kiln_vfx_params.h), once the fog field's lane has added them (KL_FOG_SHIFT / KL_FOG_MASK): the bits
// the cook writes are the bits this patcher reads.
#if defined(KL_FOG_SHIFT)
static_assert(KL_FOG_SHIFT == kFogShift, "kiln_vfx_params.h's KL_FOG_SHIFT is the patcher's kFogShift");
static_assert((KL_FOG_MASK >> KL_FOG_SHIFT) == kFogMask && (KL_FOG_MASK & ~(kFogMask << kFogShift)) == 0,
              "kiln_vfx_params.h's KL_FOG_MASK is the patcher's kFogMask << kFogShift");
#endif
static_assert(kLightStride == 52 && kFlagsOffset == 44, "PointLightData: 52-byte records, the flags word at +44");

namespace {

int g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failed;                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                              \
    } while (0)

std::vector<uint32_t> read_words(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> w(bytes.size() / 4);
    if (!w.empty()) std::memcpy(w.data(), bytes.data(), w.size() * 4);
    return w;
}

// The word offset of the first instruction with this opcode (and, when `result` is given, that result id at word 2).
size_t find_op(const std::vector<uint32_t>& w, uint32_t op, uint32_t result = 0) {
    for (size_t i = 5; i < w.size(); i += w[i] >> 16) {
        if ((w[i] & 0xffff) == op && (!result || w[i + 2] == result)) return i;
        if ((w[i] >> 16) == 0) break;
    }
    return SIZE_MAX;
}

// What the inserted code computes for a cut byte k (bits 8-15 of the flags word).
float scale(uint32_t k) { return float(255 - k) * std::bit_cast<float>(kInverse255Bits); }

struct Result {
    Verdict verdict;
    Info info;
    std::vector<uint32_t> out;
};
const std::vector<uint32_t> kSentinel = {0xDEADBEEF, 1, 2, 3};
Result run(const std::vector<uint32_t>& w) {
    Result r;
    r.out = kSentinel;
    r.verdict = patch(w.data(), w.size(), &r.out, &r.info);
    return r;
}

void refused(const char* what, const std::vector<uint32_t>& w, Verdict expected) {
    const Result r = run(w);
    if (r.verdict != expected) std::fprintf(stderr, "  %s: got %s, wanted %s\n", what, verdict_name(r.verdict), verdict_name(expected));
    CHECK(r.verdict == expected);
    CHECK(r.verdict == r.info.verdict);
    CHECK(r.out == kSentinel);  // untouched
}

void patched_fixture(const std::string& dir, const std::string& out_dir) {
    const std::vector<uint32_t> w = read_words(dir + "/fog_min.spv");
    CHECK(w.size() > 100);
    CHECK(candidate(w.data(), w.size()));
    const Result r = run(w);
    CHECK(r.verdict == Verdict::patched);
    CHECK(r.info.sites == 1 && r.info.set == 2 && r.info.binding == 33 && r.info.why[0] == 0);
    CHECK(r.out.size() == w.size() + 41);
    CHECK(r.out[3] == w[3] + 9);
    if (r.verdict != Verdict::patched) return;
    {
        std::ofstream o(out_dir + "/fog_min.patched.spv", std::ios::binary);
        o.write(reinterpret_cast<const char*>(r.out.data()), std::streamsize(r.out.size() * 4));
        CHECK(bool(o));
    }
    // The difference is exactly: three constants before the first function, six instructions before the sum, one operand of
    // the sum changed, the id bound. Nothing else.
    const size_t fn = find_op(w, 54), sum = find_op(w, 129, r.info.sum_id);
    CHECK(fn != SIZE_MAX && sum != SIZE_MAX && fn < sum);
    if (fn == SIZE_MAX || sum == SIZE_MAX) return;
    CHECK(std::equal(w.begin() + 4, w.begin() + fn, r.out.begin() + 4));                          // the preamble
    CHECK(std::equal(w.begin() + fn, w.begin() + sum, r.out.begin() + fn + 12));                  // up to the sum
    CHECK(std::equal(w.begin() + sum + 5, w.end(), r.out.begin() + sum + 41 + 5));                // after it
    CHECK(std::equal(w.begin(), w.begin() + 3, r.out.begin()));                                    // magic, version, generator
    CHECK(r.out[4] == 0);
    // the new constants: uint 8, uint 255, float 1/255, with the ids the old bound gave out
    const uint32_t b = w[3];
    const uint32_t uint_t = r.out[fn + 1], float_t = r.out[fn + 8 + 1];
    CHECK(r.out[fn] == (4u << 16 | 43) && r.out[fn + 2] == b && r.out[fn + 3] == 8);
    CHECK(r.out[fn + 4] == (4u << 16 | 43) && r.out[fn + 5] == uint_t && r.out[fn + 6] == b + 1 && r.out[fn + 7] == 255);
    CHECK(r.out[fn + 8] == (4u << 16 | 43) && r.out[fn + 10] == b + 2 && r.out[fn + 11] == kInverse255Bits);
    // the six instructions
    const size_t at = sum + 12;
    const uint32_t flags = r.info.flags_id;
    CHECK(r.out[at] == (5u << 16 | 194) && r.out[at + 1] == uint_t && r.out[at + 2] == b + 3 && r.out[at + 3] == flags && r.out[at + 4] == b);
    CHECK(r.out[at + 5] == (5u << 16 | 199) && r.out[at + 7] == b + 4 && r.out[at + 8] == b + 3 && r.out[at + 9] == b + 1);
    CHECK(r.out[at + 10] == (5u << 16 | 130) && r.out[at + 12] == b + 5 && r.out[at + 13] == b + 1 && r.out[at + 14] == b + 4);
    CHECK(r.out[at + 15] == (4u << 16 | 112) && r.out[at + 16] == float_t && r.out[at + 17] == b + 6 && r.out[at + 18] == b + 5);
    CHECK(r.out[at + 19] == (5u << 16 | 133) && r.out[at + 20] == float_t && r.out[at + 21] == b + 7 && r.out[at + 22] == b + 6 && r.out[at + 23] == b + 2);
    CHECK(r.out[at + 24] == (5u << 16 | 142) && r.out[at + 25] == w[sum + 1] && r.out[at + 26] == b + 8 && r.out[at + 28] == b + 7);
    // the sum itself: one operand is now the product, the other is what it was
    const uint32_t was_a = w[sum + 3], was_b = w[sum + 4], now_a = r.out[sum + 41 + 3], now_b = r.out[sum + 41 + 4];
    CHECK((now_a == was_a && now_b == b + 8 && was_b == r.out[at + 27]) || (now_b == was_b && now_a == b + 8 && was_a == r.out[at + 27]));
    // deterministic
    CHECK(run(w).out == r.out);
    // an already-patched module is refused: the inserted F >> 8 is a use of the flags word that is not an AND
    CHECK(candidate(r.out.data(), r.out.size()));
    refused("patched twice", r.out, Verdict::reserved_bits);
}

void refusals(const std::string& dir) {
    const std::vector<uint32_t> plain = read_words(dir + "/fog_min.spv");
    const std::vector<uint32_t> two = read_words(dir + "/fog_min_two_loops.spv");
    const std::vector<uint32_t> high = read_words(dir + "/fog_min_high_bits.spv");
    refused("two loops", two, Verdict::ambiguous);
    CHECK(run(two).info.sites == 2);
    refused("flags read in the branch", read_words(dir + "/fog_min_flags_in_branch.spv"), Verdict::no_site);
    refused("flag bit 8 read", high, Verdict::reserved_bits);
    CHECK(run(high).info.sites == 1 && run(high).info.why[0] != 0);

    // the flags offset is not 44: the constant's value (then nothing in the preamble says "populate": not a candidate) ...
    std::vector<uint32_t> w = plain;
    size_t c44 = SIZE_MAX;
    for (size_t i = 5; i < w.size(); i += w[i] >> 16)
        if ((w[i] & 0xffff) == 43 && (w[i] >> 16) == 4 && w[i + 3] == 44) c44 = i;
    CHECK(c44 != SIZE_MAX);
    if (c44 != SIZE_MAX) {
        w[c44 + 3] = 40;
        CHECK(!candidate(w.data(), w.size()));
        refused("constant 44 -> 40", w, Verdict::not_candidate);
        // ... and the access that adds it reading another constant while a 44 is still declared: a candidate with no site
        w = plain;
        size_t c52 = SIZE_MAX;
        for (size_t i = 5; i < w.size(); i += w[i] >> 16)
            if ((w[i] & 0xffff) == 43 && (w[i] >> 16) == 4 && w[i + 3] == 52 && w[i + 1] == w[c44 + 1]) c52 = i;
        CHECK(c52 != SIZE_MAX);
        bool changed = false;
        for (size_t i = 5; c52 != SIZE_MAX && i < w.size(); i += w[i] >> 16)
            if ((w[i] & 0xffff) == 128 && (w[i] >> 16) == 5 && (w[i + 3] == w[c44 + 2] || w[i + 4] == w[c44 + 2])) {
                (w[i + 3] == w[c44 + 2] ? w[i + 3] : w[i + 4]) = w[c52 + 2];  // base + 52 instead of base + 44
                changed = true;
            }
        CHECK(changed);
        CHECK(candidate(w.data(), w.size()));
        refused("flags at +52", w, Verdict::no_site);
    }

    // a module with a duplicate id, a branch to nowhere and a function that never ends: malformed
    w = plain;
    const size_t fn = find_op(w, 54);
    CHECK(fn != SIZE_MAX);
    if (fn != SIZE_MAX) {
        std::vector<uint32_t> noend = w;
        noend.resize(noend.size() - 1);  // the last instruction (OpFunctionEnd, one word)
        refused("no OpFunctionEnd", noend, Verdict::malformed);
        std::vector<uint32_t> nowhere = w;
        const size_t br = find_op(nowhere, 249);
        CHECK(br != SIZE_MAX);
        if (br != SIZE_MAX) {
            nowhere[br + 1] = nowhere[fn + 2];  // an id that is not a label (the function's own)
            refused("branch to nowhere", nowhere, Verdict::malformed);
        }
        std::vector<uint32_t> dup = w;
        const size_t lab = find_op(dup, 248);
        const size_t lab2 = lab == SIZE_MAX ? lab : [&] { size_t k = lab + 2; while ((dup[k] & 0xffff) != 248) k += dup[k] >> 16; return k; }();
        CHECK(lab != SIZE_MAX);
        if (lab != SIZE_MAX) {
            dup[lab2 + 1] = dup[lab + 1];  // two blocks with one label
            refused("duplicate label", dup, Verdict::malformed);
        }
    }

    // the id bound: nine more ids must still fit
    w = plain;
    w[3] = 0x3FFFFF - 9;
    CHECK(run(w).verdict == Verdict::patched && run(w).out[3] == 0x3FFFFF);
    w[3] = 0x3FFFFF - 8;
    refused("bound too high", w, Verdict::not_candidate);
    w = plain;
    w[3] = 0;
    refused("bound 0", w, Verdict::not_candidate);
    w = plain;
    w[1] = 0x00010700;
    refused("a newer SPIR-V version", w, Verdict::not_candidate);
    w = plain;
    w[4] = 1;
    refused("schema word", w, Verdict::not_candidate);
    w = plain;
    w[0] = 0x03022307;  // the other byte order
    refused("byte-swapped magic", w, Verdict::not_candidate);
    refused("empty", {}, Verdict::not_candidate);
    refused("header only", {0x07230203, 0x00010500, 0, 1, 0}, Verdict::not_candidate);
    CHECK(!candidate(nullptr, 100) && !candidate(plain.data(), 4));
}

void kiln_modules(const std::string& dir) {
    for (const char* name : {"kiln_light", "kiln_sprite", "kiln_sprite_hooked"}) {
        const std::vector<uint32_t> w = read_words(dir + "/" + name + ".spv");
        CHECK(w.size() > 50);
        CHECK(!candidate(w.data(), w.size()));
        refused(name, w, Verdict::not_candidate);
    }
}

// A deterministic stream (a 64-bit LCG), so a failure reproduces.
struct Rng {
    uint64_t s;
    uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return uint32_t(s >> 33);
    }
};

void truncations(const std::vector<uint32_t>& w, const char* name) {
    unsigned counts[7] = {};
    for (size_t n = 0; n <= w.size(); ++n) {
        std::vector<uint32_t> cut(w.begin(), w.begin() + n);  // exact size: ASan sees any read past n words
        const bool cand = candidate(cut.data(), cut.size());
        std::vector<uint32_t> out;
        Info info;
        const Verdict v = patch(cut.data(), cut.size(), &out, &info);
        ++counts[unsigned(v)];
        CHECK(cand || v == Verdict::not_candidate);
        CHECK(v != Verdict::patched || out.size() == n + 41);
        CHECK(n == w.size() || v != Verdict::patched);  // a module cut short is never patched
    }
    std::printf("  %s: %zu truncations: %u patched, %u not candidate, %u malformed, %u no site\n", name, w.size() + 1,
                counts[unsigned(Verdict::patched)], counts[unsigned(Verdict::not_candidate)], counts[unsigned(Verdict::malformed)],
                counts[unsigned(Verdict::no_site)]);
}

void mutations(const std::vector<uint32_t>& w, const char* name, unsigned count, uint64_t seed) {
    Rng rng{seed};
    unsigned counts[7] = {};
    for (unsigned k = 0; k < count; ++k) {
        std::vector<uint32_t> m(w);  // a fresh exact-size copy each time
        const size_t at = rng.next() % m.size();
        switch (rng.next() % 4) {
            case 0: m[at] = rng.next(); break;
            case 1: m[at] ^= 1u << (rng.next() % 32); break;
            case 2: m[at] = rng.next() % 600; break;                 // small ids, counts, constants
            default: m[at] = (m[at] & 0xffff) | (rng.next() % 8) << 16; break;  // the word count of an instruction
        }
        std::vector<uint32_t> out;
        Info info;
        const Verdict v = patch(m.data(), m.size(), &out, &info);
        ++counts[unsigned(v)];
        CHECK(v == info.verdict);
        CHECK(v != Verdict::patched || out.size() == m.size() + 41);
        CHECK(v == Verdict::patched || out.empty());
    }
    std::printf("  %s: %u mutations: %u patched, %u not candidate, %u no site, %u ambiguous, %u reserved bits, %u malformed, %u refused\n",
                name, count, counts[unsigned(Verdict::patched)], counts[unsigned(Verdict::not_candidate)], counts[unsigned(Verdict::no_site)],
                counts[unsigned(Verdict::ambiguous)], counts[unsigned(Verdict::reserved_bits)], counts[unsigned(Verdict::malformed)],
                counts[unsigned(Verdict::refused)]);
}

void scale_curve() {
    CHECK(std::bit_cast<float>(kInverse255Bits) == 1.0f / 255.0f);  // the constant is the float nearest 1/255
    CHECK(scale(0) == 1.0f);  // the default: exactly 1.0, so every vanilla number is unchanged
    CHECK(scale(255) == 0.0f);
    bool steady = true;
    for (uint32_t k = 1; k <= 255; ++k) steady &= scale(k) < scale(k - 1);
    CHECK(steady);
    CHECK(scale(127) > 0.5f && scale(128) < 0.5f);  // fog 0.5 is a cut of 128: just under half
    CHECK(scale(128) * 8 == 3.98431396484375f);     // what tests/fog_patch_gpu.py's light reads back
    // the cook writes cut << 8; the shader reads it back through the same shift and mask
    for (uint32_t cut = 0; cut <= 255; ++cut) CHECK((((cut << kFogShift) | 3u) >> kFogShift & kFogMask) == cut);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: fog_patch_test FIXTURES_DIR KILN_SHADERS_BUILD_DIR OUT_DIR\n");
        return 2;
    }
    const std::string fixtures = argv[1], shaders = argv[2], out = argv[3];
    std::puts("fog_patch_test");
    patched_fixture(fixtures, out);
    refusals(fixtures);
    kiln_modules(shaders);
    scale_curve();
    const std::vector<uint32_t> plain = read_words(fixtures + "/fog_min.spv");
    truncations(plain, "fog_min");
    truncations(read_words(fixtures + "/fog_min_two_loops.spv"), "fog_min_two_loops");
    mutations(plain, "fog_min", 2000, 1);
    mutations(read_words(fixtures + "/fog_min_two_loops.spv"), "fog_min_two_loops", 500, 2);
    mutations(read_words(fixtures + "/fog_min_high_bits.spv"), "fog_min_high_bits", 500, 3);
    mutations(read_words(fixtures + "/fog_min_flags_in_branch.spv"), "fog_min_flags_in_branch", 500, 4);
    std::printf("fog_patch_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
