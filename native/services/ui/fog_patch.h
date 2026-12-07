// SPDX-License-Identifier: MIT
// kiln.ui: the fog shader patch's SPIR-V matcher and rewriter (kiln#203; docs/kiln/render.md "The fog shader patch").
//
// The game's VolumetricFog3ViewVolumePopulate compute shader sums every visible point light's radiance into a froxel's
// in-scattered light and ignores the light's flags word except for bit 0 (shadowed) and bit 1 (spot). Kiln's cooked lights
// (kiln_light) can put a fog cut into bits 8-15 of that word: round((1 - fog) * 255) (kiln_vfx_params.h KL_FOG_SHIFT).
// This file finds the one place in that shader where a light's radiance is added to the sum, by its structure and with no
// per-build data, and returns a copy of the module that scales that radiance by (255 - cut) / 255 first. At the default
// (cut 0) the scale is exactly 1.0, so every number the game computes today is unchanged.
//
// Plain C++20: no windows.h, no Vulkan, no game memory. fog_shader.cpp (the Vulkan hooks) calls it on a copy of the
// game's code; the host tests (tests/fog_patch_test.cpp) run it under the sanitizers.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kui::fog {

// Bumped when the matcher or the inserted code changes. Part of a shader's record in kiln/state/fog-patch.off, so a Kiln
// update tries a shader again that an older patch crashed the game on.
constexpr uint32_t kPatchVersion = 1;

// PointLightData, as the game's shaders index it: 52-byte records, the flags word at +44.
// kiln-game-value: kept: the shape fog_patch.cpp looks for in the game's SPIR-V ((i * 52 + 44) >> 2), never an offset into game
//   memory; a build that changes them stops matching, one log line says so and the shader stays as the game made it (the design of
//   the fog shader patch, DESIGN.md section 2, picked by the owner for 32.28; release review (rel3228 integrator, 2026-12-07):
//   kept, the 52-byte records and the flags word at +44 match docs/re/vfx.md section 3.3, which the docs-light-fog review checked against the client's SPIR-V; fog_patch_test.cpp's fixtures pin the shape)
constexpr uint32_t kLightStride = 52, kFlagsOffset = 44;
// Kiln's own fog cut: bits 8-15 of a cooked light's flags word, which the game's shaders never read beyond bits 0 and 1. They
// must agree with kiln_vfx_params.h's KL_FOG_SHIFT / KL_FOG_MASK >> KL_FOG_SHIFT (tests/fog_patch_test.cpp checks it at compile
// time once that header has them).
// kiln-game-value: not a game value: Kiln's own bit field, written by the vfx cook and read back by the patched shader
constexpr uint32_t kFogShift = 8, kFogMask = 0xff;

// float32 bits of 1/255, the factor the inserted code multiplies the (255 - cut) count by.
constexpr uint32_t kInverse255Bits = 0x3B808081;

// What patch() found. not_candidate: not the fog volume's populate shader (the answer for all but one of the game's shaders,
// never logged). patched: `out` holds the new module. no_site / ambiguous / reserved_bits / malformed / refused: it looked
// like it, but the module is left as the game made it.
enum class Verdict : uint8_t { not_candidate, patched, no_site, ambiguous, reserved_bits, malformed, refused };

struct Info {
    Verdict verdict = Verdict::not_candidate;
    uint32_t sites = 0;                 // light sums found (patched: 1)
    uint32_t set = UINT32_MAX;          // the lights buffer's descriptor set and binding, for the log only (UINT32_MAX: none)
    uint32_t binding = UINT32_MAX;
    uint32_t sum_id = 0;                // the OpFAdd that was changed, and the flags word it follows (ids of the input)
    uint32_t flags_id = 0;
    char why[96] = "";                  // for the log line, when the verdict is not patched
};

const char* verdict_name(Verdict v);

// A cheap test of the header and preamble only (before the first OpFunction): one compute entry point "cs_main", a 3D
// storage image, the int32 constants 52 and 44. No allocation, never reads past `w[n - 1]`.
bool candidate(const uint32_t* w, size_t n);

// The whole job. `out` is only written on Verdict::patched (it then holds the input plus 41 words). `info` may be null.
// Never throws except std::bad_alloc; never reads outside `w[0, n)`.
Verdict patch(const uint32_t* w, size_t n, std::vector<uint32_t>* out, Info* info);

}  // namespace kui::fog
