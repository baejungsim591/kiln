// SPDX-License-Identifier: MIT
// kiln.ui: the fog shader patch's SPIR-V matcher and rewriter (fog_patch.h; docs/kiln/render.md "The fog shader patch").
//
// What it looks for, in the game's VolumetricFog3ViewVolumePopulate (docs/re/shaders.md section 5):
//   F  the flags word of the light the loop is on:  OpLoad uint32 of  lights[0][(i * 52 + 44) >> 2]  (a StorageBuffer)
//   S  the loop's running sum of light:             OpFAdd float3 (OpPhi of the loop header, R)   with S itself one of the
//                                                   phi's incoming values and R the light's radiance
// where the loop header dominates F, F dominates S and (in one block) F comes first. Exactly one such pair must exist.
// The patch inserts, right before S, the six instructions that turn F's bits 8-15 into a scale and multiply R by it:
//     k1 = F >> 8;  k2 = k1 & 255;  k3 = 255 - k2;  k4 = float(k3);  k5 = k4 * (1/255);  k6 = R * k5
// and makes S add k6 instead of R. Nothing else in the module changes: three constants join the others before the first
// function, the id bound grows by nine, and the module is 41 words longer. No spirv-val at run time: what makes the new code
// valid (its types come from F and S, its ids are above the old bound, it sits before a non-phi instruction in a block F
// dominates, it uses only ids defined before it) is exactly what the checks below establish, and the post-check at the end
// runs the same matcher on the result.
#include "fog_patch.h"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <utility>

namespace kui::fog {
namespace {

constexpr uint32_t kMagic = 0x07230203, kMaxVersion = 0x00010600, kMaxId = 0x3FFFFF;
constexpr uint32_t kNewIds = 9, kAddedWords = 41;
constexpr size_t kMaxWords = size_t{1} << 26;
constexpr uint32_t kNone = UINT32_MAX;

// SPIR-V opcodes and enumerants this file reads or writes.
enum : uint32_t {
    OpEntryPoint = 15, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeImage = 25, OpTypePointer = 32,
    OpConstant = 43, OpFunction = 54, OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpAccessChain = 65,
    OpDecorate = 71, OpConvertUToF = 112, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpIMul = 132, OpFMul = 133,
    OpVectorTimesScalar = 142, OpShiftRightLogical = 194, OpBitwiseAnd = 199, OpPhi = 245, OpLoopMerge = 246,
    OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpSwitch = 251,
};
constexpr uint32_t kModelGLCompute = 5, kStorageBuffer = 12, kDim3D = 2, kSampledStorage = 2;
constexpr uint32_t kDecBinding = 33, kDecDescriptorSet = 34;

constexpr uint32_t pack4(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}
constexpr uint32_t kCsMain0 = pack4('c', 's', '_', 'm'), kCsMain1 = pack4('a', 'i', 'n', 0);  // "cs_main", padded

constexpr uint32_t inst(uint32_t count, uint32_t op) { return count << 16 | op; }

// An input's id bound must leave room for nine more ids; an output's bound is at most 0x3FFFFF.
bool header_ok(const uint32_t* w, size_t n, uint32_t max_bound = kMaxId - kNewIds) {
    return w && n >= 5 && n <= kMaxWords && w[0] == kMagic && w[1] <= kMaxVersion && w[4] == 0 && w[3] >= 1 && w[3] <= max_bound;
}

struct Rec {  // an instruction whose result the matcher reads
    uint32_t id, off, fn, block;  // fn and block: kNone for the module's own section
    uint16_t op, wc;
};
struct Block {
    uint32_t label, fn, succ_begin, succ_count;
    bool loop;  // has an OpLoopMerge
};
struct Func {
    uint32_t begin, end, first_block, block_count;  // word offsets of its OpFunction and just past its OpFunctionEnd
};
struct Site {
    uint32_t sum, flags;  // indices into recs
    uint32_t radiance;    // the id of R
    uint32_t operand;     // 3 or 4: where R is among S's words, relative to its first
    uint32_t var;         // the lights buffer's variable
};

struct Analysis {
    const uint32_t* w = nullptr;
    size_t n = 0;
    uint32_t bound = 0, first_function = kNone;
    std::vector<Rec> recs;
    std::unordered_map<uint32_t, uint32_t> rec_of, set_of, binding_of, label_block;
    std::vector<Func> funcs;
    std::vector<Block> blocks;
    std::vector<uint32_t> succ_label;
    std::vector<uint8_t> succ_strict;  // a branch's target (must be a block of this function), not a switch's literal
    std::vector<std::vector<uint32_t>> edges;

    bool run(const uint32_t* words, size_t count, uint32_t max_bound = kMaxId - kNewIds);
    const Rec* find(uint32_t id) const {
        const auto it = rec_of.find(id);
        return it == rec_of.end() ? nullptr : &recs[it->second];
    }
    bool is_u32(uint32_t t) const {
        const Rec* r = find(t);
        return r && r->op == OpTypeInt && r->wc == 4 && w[r->off + 2] == 32 && w[r->off + 3] == 0;
    }
    bool is_f32(uint32_t t) const {
        const Rec* r = find(t);
        return r && r->op == OpTypeFloat && w[r->off + 2] == 32;
    }
    std::optional<uint32_t> cval(uint32_t id) const {  // an int32 OpConstant's value
        const Rec* r = find(id);
        const Rec* t = r && r->op == OpConstant && r->wc == 4 ? find(w[r->off + 1]) : nullptr;
        if (!t || t->op != OpTypeInt || t->wc != 4 || w[t->off + 2] != 32) return std::nullopt;
        return w[r->off + 3];
    }
    bool add(uint32_t id, uint32_t op, uint32_t wc, uint32_t off, uint32_t fn, uint32_t block) {
        if (id == 0 || id >= bound) return false;
        if (!rec_of.emplace(id, uint32_t(recs.size())).second) return false;  // an id defined twice
        recs.push_back({id, off, fn, block, uint16_t(op), uint16_t(wc)});
        return true;
    }
    bool reach(uint32_t fn, uint32_t avoid, uint32_t target) const;
    bool dominates(uint32_t fn, uint32_t a, uint32_t b) const {
        if (a == b || funcs[fn].first_block == a) return true;
        return !reach(fn, a, b);
    }
    bool flags_load(const Rec& load, uint32_t* var) const;
    std::vector<Site> sites() const;
    bool only_low_bits(const Rec& flags) const;
};

bool Analysis::run(const uint32_t* words, size_t count, uint32_t max_bound) {
    w = words;
    n = count;
    if (!header_ok(w, n, max_bound)) return false;
    bound = w[3];
    uint32_t fn = kNone, block = kNone;
    for (size_t i = 5; i < n;) {
        const uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;
        if (wc == 0 || wc > n - i) return false;
        const uint32_t off = uint32_t(i);
        const bool local = fn != kNone;
        switch (op) {
            case OpDecorate:
                if (wc == 4 && w[i + 2] == kDecBinding) binding_of[w[i + 1]] = w[i + 3];
                if (wc == 4 && w[i + 2] == kDecDescriptorSet) set_of[w[i + 1]] = w[i + 3];
                break;
            case OpTypeInt: case OpTypeVector: case OpTypePointer:
                if (wc == 4 && !add(w[i + 1], op, wc, off, kNone, kNone)) return false;
                break;
            case OpTypeFloat:
                if (wc >= 3 && !add(w[i + 1], op, wc, off, kNone, kNone)) return false;
                break;
            case OpConstant:
                if (wc >= 4 && !add(w[i + 2], op, wc, off, kNone, kNone)) return false;
                break;
            case OpVariable:  // only the module's own (a function's variables are never what is looked for)
                if (!local && wc >= 4 && !add(w[i + 2], op, wc, off, kNone, kNone)) return false;
                break;
            case OpFunction:
                if (local || wc != 5) return false;
                if (first_function == kNone) first_function = off;
                funcs.push_back({off, 0, uint32_t(blocks.size()), 0});
                fn = uint32_t(funcs.size() - 1);
                block = kNone;
                break;
            case OpFunctionEnd:
                if (!local) return false;
                funcs[fn].end = off + wc;
                fn = block = kNone;
                break;
            case OpLabel: {
                if (!local || wc != 2 || w[i + 1] == 0 || w[i + 1] >= bound) return false;
                if (!label_block.emplace(w[i + 1], uint32_t(blocks.size())).second) return false;
                blocks.push_back({w[i + 1], fn, uint32_t(succ_label.size()), 0, false});
                block = uint32_t(blocks.size() - 1);
                ++funcs[fn].block_count;
                break;
            }
            case OpLoopMerge:
                if (block == kNone) return false;
                blocks[block].loop = true;
                break;
            case OpBranch: case OpBranchConditional: case OpSwitch: {
                if (block == kNone) return false;
                // a switch's words after the default are (literal, label) pairs: all of them count as edges, which only
                // ever makes a dominance answer more cautious
                if ((op == OpBranch && wc != 2) || (op == OpBranchConditional && wc < 4) || (op == OpSwitch && wc < 3))
                    return false;
                const uint32_t first = op == OpBranch ? 1 : 2;
                const uint32_t last = op == OpBranch ? 2 : op == OpBranchConditional ? 4 : wc;
                for (uint32_t k = first; k < last; ++k) {
                    succ_label.push_back(w[i + k]);
                    succ_strict.push_back(op != OpSwitch || k == 2);
                    ++blocks[block].succ_count;
                }
                break;
            }
            case OpLoad: case OpAccessChain: case OpIAdd: case OpIMul: case OpShiftRightLogical: case OpFAdd: case OpPhi: {
                if (!local || block == kNone) return false;
                const bool shaped = op == OpLoad ? wc >= 4 : op == OpAccessChain ? wc >= 5 : op == OpPhi ? wc >= 3 && (wc & 1) : wc == 5;
                if (shaped && !add(w[i + 2], op, wc, off, fn, block)) return false;
                break;
            }
            default: break;
        }
        i += wc;
    }
    if (fn != kNone) return false;  // an OpFunction never ended
    edges.assign(blocks.size(), {});
    for (uint32_t b = 0; b < blocks.size(); ++b) {
        for (uint32_t k = 0; k < blocks[b].succ_count; ++k) {
            const uint32_t at = blocks[b].succ_begin + k;
            const auto it = label_block.find(succ_label[at]);
            const bool same = it != label_block.end() && blocks[it->second].fn == blocks[b].fn;
            if (same) edges[b].push_back(it->second);
            else if (succ_strict[at]) return false;  // a branch to nowhere
        }
    }
    return true;
}

// Can `target` be reached from the function's entry block without entering `avoid` (kNone: no restriction)?
bool Analysis::reach(uint32_t fn, uint32_t avoid, uint32_t target) const {
    const Func& f = funcs[fn];
    if (f.block_count == 0) return false;
    std::vector<uint8_t> seen(f.block_count, 0);
    std::vector<uint32_t> stack;
    const uint32_t entry = f.first_block;
    if (entry == avoid) return false;
    seen[0] = 1;
    stack.push_back(entry);
    while (!stack.empty()) {
        const uint32_t x = stack.back();
        stack.pop_back();
        if (x == target) return true;
        for (const uint32_t s : edges[x]) {
            if (s == avoid || seen[s - f.first_block]) continue;
            seen[s - f.first_block] = 1;
            stack.push_back(s);
        }
    }
    return false;
}

// D. `load` reads the flags word of a light: uint32 at  lights[0][((i * 52) + 44) >> 2]  of a StorageBuffer variable.
bool Analysis::flags_load(const Rec& load, uint32_t* var) const {
    if (load.op != OpLoad || load.wc < 4 || !is_u32(w[load.off + 1])) return false;
    const Rec* chain = find(w[load.off + 3]);
    if (!chain || chain->op != OpAccessChain || chain->wc != 6) return false;
    const Rec* ptr = find(w[chain->off + 1]);
    if (!ptr || ptr->op != OpTypePointer || w[ptr->off + 2] != kStorageBuffer || !is_u32(w[ptr->off + 3])) return false;
    const Rec* base = find(w[chain->off + 3]);
    if (!base || base->op != OpVariable || w[base->off + 3] != kStorageBuffer) return false;
    if (cval(w[chain->off + 4]) != 0u) return false;
    const Rec* shr = find(w[chain->off + 5]);
    if (!shr || shr->op != OpShiftRightLogical || cval(w[shr->off + 4]) != 2u) return false;
    const Rec* add = find(w[shr->off + 3]);
    if (!add || add->op != OpIAdd) return false;
    const uint32_t x = w[add->off + 3], y = w[add->off + 4];
    const uint32_t scaled = cval(y) == kFlagsOffset ? x : cval(x) == kFlagsOffset ? y : 0;
    const Rec* mul = scaled ? find(scaled) : nullptr;
    if (!mul || mul->op != OpIMul) return false;
    if (cval(w[mul->off + 3]) != kLightStride && cval(w[mul->off + 4]) != kLightStride) return false;
    *var = w[chain->off + 3];
    return true;
}

// E and F. Every (S, F) pair in the module.
std::vector<Site> Analysis::sites() const {
    std::vector<uint32_t> loads;
    std::vector<uint32_t> vars;
    for (uint32_t i = 0; i < recs.size(); ++i) {
        uint32_t var = 0;
        if (recs[i].op == OpLoad && flags_load(recs[i], &var)) {
            loads.push_back(i);
            vars.push_back(var);
        }
    }
    std::vector<Site> out;
    if (loads.empty()) return out;
    for (const Rec& s : recs) {
        if (s.op != OpFAdd || s.wc != 5) continue;
        const Rec* vec = find(w[s.off + 1]);
        if (!vec || vec->op != OpTypeVector || w[vec->off + 3] != 3 || !is_f32(w[vec->off + 2])) continue;
        for (uint32_t operand = 3; operand <= 4; ++operand) {
            const uint32_t p = w[s.off + operand], r = w[s.off + 7 - operand];
            const Rec* phi = find(p);
            if (!phi || phi->op != OpPhi || phi->fn != s.fn || w[phi->off + 1] != w[s.off + 1] || p == r) continue;
            if (!blocks[phi->block].loop) continue;
            bool carried = false;
            for (uint32_t k = 3; k + 1 < phi->wc; k += 2) carried |= w[phi->off + k] == s.id;
            if (!carried) continue;
            for (size_t j = 0; j < loads.size(); ++j) {
                const Rec& f = recs[loads[j]];
                if (f.fn != s.fn) continue;
                if (!dominates(s.fn, phi->block, f.block) || !dominates(s.fn, f.block, s.block)) continue;
                if (f.block == s.block && f.off >= s.off) continue;
                if (!reach(s.fn, kNone, s.block)) continue;
                // the sum is the one that follows F's own word: R is the other operand (operand 3 or 4 is R when P is the other)
                out.push_back({uint32_t(&s - recs.data()), loads[j], r, operand == 3 ? 4u : 3u, vars[j]});
            }
        }
    }
    return out;
}

// G. Every use of the flags word in its function is `& constant` with bits 8-15 of the constant clear.
bool Analysis::only_low_bits(const Rec& flags) const {
    const uint32_t high = kFogMask << kFogShift;
    const Func& f = funcs[flags.fn];
    for (size_t i = f.begin; i < f.end;) {
        const uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;
        for (uint32_t k = 1; k < wc; ++k) {
            if (w[i + k] != flags.id || (i == flags.off && k == 2)) continue;
            if (op == OpBitwiseAnd && wc == 5 && (k == 3 || k == 4)) {
                const std::optional<uint32_t> mask = cval(w[i + (k == 3 ? 4 : 3)]);
                if (mask && (*mask & high) == 0) continue;
            }
            return false;
        }
        i += wc;
    }
    return true;
}

Verdict done(Info& info, Verdict v, const char* why = "") {
    info.verdict = v;
    std::snprintf(info.why, sizeof info.why, "%s", why);
    return v;
}

}  // namespace

const char* verdict_name(Verdict v) {
    switch (v) {
        case Verdict::not_candidate: return "not_candidate";
        case Verdict::patched: return "patched";
        case Verdict::no_site: return "no_site";
        case Verdict::ambiguous: return "ambiguous";
        case Verdict::reserved_bits: return "reserved_bits";
        case Verdict::malformed: return "malformed";
        case Verdict::refused: return "refused";
    }
    return "?";
}

bool candidate(const uint32_t* w, size_t n) {
    if (!header_ok(w, n)) return false;
    uint32_t entries = 0, ints[4], int_count = 0;
    bool compute_main = false, image = false, c52 = false, c44 = false;
    for (size_t i = 5; i < n;) {
        const uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;
        if (wc == 0 || wc > n - i) return false;
        if (op == OpFunction) break;
        if (op == OpEntryPoint) {
            if (++entries > 1) return false;
            compute_main = wc >= 5 && w[i + 1] == kModelGLCompute && w[i + 3] == kCsMain0 && w[i + 4] == kCsMain1;
            if (!compute_main) return false;
        } else if (op == OpTypeInt) {
            if (wc == 4 && w[i + 2] == 32 && int_count < 4) ints[int_count++] = w[i + 1];
        } else if (op == OpTypeImage) {
            if (wc >= 9 && w[i + 3] == kDim3D && w[i + 7] == kSampledStorage) image = true;
        } else if (op == OpConstant && wc == 4) {
            for (uint32_t k = 0; k < int_count; ++k) {
                if (w[i + 1] != ints[k]) continue;
                c52 |= w[i + 3] == kLightStride;
                c44 |= w[i + 3] == kFlagsOffset;
            }
        }
        i += wc;
    }
    return entries == 1 && compute_main && image && c52 && c44;
}

Verdict patch(const uint32_t* w, size_t n, std::vector<uint32_t>* out, Info* info) {
    Info local;
    Info& I = info ? *info : local;
    I = Info{};
    if (!candidate(w, n)) return done(I, Verdict::not_candidate);
    Analysis a;
    if (!a.run(w, n)) return done(I, Verdict::malformed, "malformed");
    const std::vector<Site> found = a.sites();
    I.sites = uint32_t(found.size());
    if (found.empty()) return done(I, Verdict::no_site, "no light sum");
    if (found.size() > 1) {
        char why[sizeof I.why];
        std::snprintf(why, sizeof why, "%u light sums", I.sites);
        return done(I, Verdict::ambiguous, why);
    }
    const Site& site = found[0];
    const Rec& sum = a.recs[site.sum];
    const Rec& flags = a.recs[site.flags];
    I.sum_id = sum.id;
    I.flags_id = flags.id;
    if (const auto it = a.set_of.find(site.var); it != a.set_of.end()) I.set = it->second;
    if (const auto it = a.binding_of.find(site.var); it != a.binding_of.end()) I.binding = it->second;
    if (!a.only_low_bits(flags)) return done(I, Verdict::reserved_bits, "the game reads flag bits 8-15");

    // I. The patch.
    const uint32_t uint_t = w[flags.off + 1], vec_t = w[sum.off + 1], float_t = w[a.find(vec_t)->off + 2];
    const uint32_t c8 = a.bound, c255 = c8 + 1, c_inv = c8 + 2, k1 = c8 + 3, k2 = c8 + 4, k3 = c8 + 5, k4 = c8 + 6,
                   k5 = c8 + 7, k6 = c8 + 8;
    const uint32_t constants[] = {inst(4, OpConstant), uint_t, c8, kFogShift, inst(4, OpConstant), uint_t, c255, 255,
                                  inst(4, OpConstant), float_t, c_inv, kInverse255Bits};
    const uint32_t body[] = {inst(5, OpShiftRightLogical), uint_t, k1, flags.id, c8,
                             inst(5, OpBitwiseAnd), uint_t, k2, k1, c255,
                             inst(5, OpISub), uint_t, k3, c255, k2,
                             inst(4, OpConvertUToF), float_t, k4, k3,
                             inst(5, OpFMul), float_t, k5, k4, c_inv,
                             inst(5, OpVectorTimesScalar), vec_t, k6, site.radiance, k5};
    static_assert(std::size(constants) + std::size(body) == kAddedWords);
    std::vector<uint32_t> result;
    result.reserve(n + kAddedWords);
    result.insert(result.end(), w, w + a.first_function);
    result.insert(result.end(), std::begin(constants), std::end(constants));
    result.insert(result.end(), w + a.first_function, w + sum.off);
    result.insert(result.end(), std::begin(body), std::end(body));
    result.insert(result.end(), w + sum.off, w + n);
    result[3] = a.bound + kNewIds;
    result[sum.off + kAddedWords + site.operand] = k6;

    // J. The post-check: the same matcher on the result finds exactly one sum, and it adds the new product.
    Analysis b;
    bool good = result.size() == n + kAddedWords && b.run(result.data(), result.size(), kMaxId);
    if (good) {
        const std::vector<Site> again = b.sites();
        good = again.size() == 1 && again[0].radiance == k6 && b.recs[again[0].flags].id == flags.id;
    }
    if (!good) return done(I, Verdict::refused, "post-check failed");
    if (out) *out = std::move(result);
    return done(I, Verdict::patched);
}

}  // namespace kui::fog
