// SPDX-License-Identifier: MIT
// Minimal stand-in for the game's VolumetricFog3ViewVolumePopulate light loop (the fog shader patch's fixture, kiln#203). The
// loop has the populate pass's shape: a bitmask of visible lights, 52-byte records read from a ByteAddressBuffer, the flags
// word at +44, and a float3 sum of each light's radiance. g_result is the GPU test's readback (tests/fog_patch_gpu.py).
// Four builds (fixtures/build.sh): plain; -DFOG_TWO_LOOPS (a second light loop: two sums, the patcher must refuse);
// -DFOG_HIGH_BITS (the shader itself reads flag bit 8, the patcher must refuse); -DFOG_FLAGS_IN_BRANCH (the flags word is read
// inside the branch only, so its block does not dominate the sum: no site, the patcher must refuse).
[[vk::binding(31, 2)]] ByteAddressBuffer g_visibleLightBits;
[[vk::binding(33, 2)]] ByteAddressBuffer g_lightData;
[[vk::binding(0, 1)]] RWTexture3D<float4> g_out;
[[vk::binding(1, 1)]] RWByteAddressBuffer g_result;
[numthreads(4, 4, 4)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    float3 sum = float3(0, 0, 0);
    uint bits = g_visibleLightBits.Load(0);
    [loop] while (bits != 0) {
        uint b = firstbitlow(bits);
        bits ^= 1u << b;
        uint base = b * 52;
        float3 pos = asfloat(g_lightData.Load3(base));
#ifndef FOG_FLAGS_IN_BRANCH
        uint flags = g_lightData.Load(base + 44);
#endif
        float3 radiance = float3(0, 0, 0);
        float d2 = dot(pos - float3(id), pos - float3(id));
        if (d2 < 100.0) {
#ifdef FOG_FLAGS_IN_BRANCH
            uint flags = g_lightData.Load(base + 44);
#endif
            radiance = asfloat(g_lightData.Load3(base + 16)) / (d2 + 0.125);
            if ((flags & 2) != 0) radiance *= 0.5;
#ifdef FOG_HIGH_BITS
            if ((flags & 0x100) != 0) radiance *= 0.25;
#endif
        }
        sum += radiance;
    }
#ifdef FOG_TWO_LOOPS
    float3 sum2 = float3(0, 0, 0);
    uint bits2 = g_visibleLightBits.Load(4);
    [loop] while (bits2 != 0) {
        uint b2 = firstbitlow(bits2);
        bits2 ^= 1u << b2;
        uint base2 = b2 * 52;
        uint flags2 = g_lightData.Load(base2 + 44);
        float3 radiance2 = asfloat(g_lightData.Load3(base2 + 16));
        if ((flags2 & 1) != 0) radiance2 *= 0.5;
        sum2 += radiance2;
    }
    sum += sum2;
#endif
    g_out[id] = float4(sum, 1);
    if (all(id == 0)) g_result.Store3(0, asuint(sum));
}
