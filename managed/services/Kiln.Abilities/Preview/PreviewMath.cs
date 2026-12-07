// SPDX-License-Identifier: MIT
// kiln#166: the game's own arithmetic for the spell preview, float operation for float operation (evidence with addresses
// per build: out/spell-preview-166/RE.md and docs/re/combat.md "Damage computation"). Pure: the unit tests drive it.
namespace Kiln;

internal static class PreviewMath
{
    /// <summary>Kinds in a damage vector (keen::DamageSetup: cut, pierce, blunt, fire, ice, fog, lightning, healing, poison,
    /// wood, stone, metal, explosion).</summary>
    internal const int Kinds = 13;

    /// <summary>applyDamage's Step (server 27054986 0x1828f0): A[k] += (f - 1) * B[k] for k = 0..6 and 8.</summary>
    internal static void Step(Span<float> a, ReadOnlySpan<float> b, float f)
    {
        var d = f - 1f;
        for (var k = 0; k < 9; k++)
            if (k != 7) a[k] += d * b[k];
    }

    /// <summary>applyDamage's Sum (0x189f00): (0 + v0) + v1 .. v6 + v8 .. v12 in float, |v7| minus that, rounded half away
    /// from zero by adding or taking 0.5 and truncating twice through float. Negative is damage.</summary>
    internal static int Sum(ReadOnlySpan<float> v)
    {
        var s = 0f + v[0];
        for (var k = 1; k < Kinds; k++)
            if (k != 7) s += v[k];
        var h = v[7] > -v[7] ? v[7] : -v[7];
        var r = h - s;
        r = r >= 0f ? r + 0.5f : r - 0.5f;
        return (int)(float)(int)r;
    }

    /// <summary>The stat scale (0x947310): (float)(uint)attribute * damageScalePerAttributePoint + 1.</summary>
    internal static float StatScale(uint attribute, float perPoint) => (float)attribute * perPoint + 1f;

    /// <summary>The magic helper (0x182a60): A[k] = ((MagicDamageMod_type - 1) + (MagicDamageMod - 1)) * B[k] + A[k], k = 0..6.</summary>
    internal static void Magic(Span<float> a, ReadOnlySpan<float> b, float magic, ReadOnlySpan<float> perType)
    {
        var m = magic - 1f;
        for (var k = 0; k < 7; k++) a[k] = (perType[k] - 1f + m) * b[k] + a[k];
    }

    /// <summary>The hit and the critical hit of one applyDamage call on the neutral target, in damage points: the steps
    /// before the hit sum (stat, weapon and attack scales, the player's DamageMod, the magic helper when the category has
    /// the Magic bit), then the crit step on the base. Null scales are not applied (an unconnected input).</summary>
    internal static (int Hit, int Crit) Hit(ReadOnlySpan<float> raw, float? statScale, float? weaponScale, float? attackMod, float damageMod,
        bool magic, float magicMod, ReadOnlySpan<float> magicPerType, float critFactor)
    {
        Span<float> v = stackalloc float[Kinds], a = stackalloc float[Kinds];
        for (var k = 0; k < Kinds; k++) v[k] = MathF.Abs(raw[k]);
        foreach (var f in new[] { statScale, weaponScale, attackMod })
            if (f is { } x && x != 1f) Step(v, v, x);
        v.CopyTo(a);
        if (damageMod != 1f) Step(a, v, damageMod);
        if (magic) Magic(a, v, magicMod, magicPerType);
        var hit = -Sum(a);
        Step(a, v, critFactor);
        return (hit, -Sum(a));
    }

    /// <summary>The engine's float attribute interpreter (server 26430253 0x52800; commands op &lt;&lt; 16 | argument): Load0 1
    /// pushes 0, Load 2 pushes slot n, Add 6, Substract 7, Multiply 8 pop b then a and push a op b, Clamp 12 pops max, min,
    /// value and pushes (min &gt; value ? min : (max &lt; value ? max : value)) when min &lt;= max. Any other command, or an
    /// underflow: null (not evaluated).</summary>
    internal static float? Run(ReadOnlySpan<uint> calc, ReadOnlySpan<float> slots)
    {
        Span<float> st = stackalloc float[16];
        var n = 0;
        foreach (var w in calc)
        {
            var op = w >> 16;
            var arg = (int)(w & 0xffff);
            if (op is 1 or 2)
            {
                if (n == st.Length || (op == 2 && arg >= slots.Length)) return null;
                st[n++] = op == 1 ? 0f : slots[arg];
                continue;
            }
            if (op is 6 or 7 or 8)
            {
                if (n < 2) return null;
                var b = st[--n];
                var a = st[--n];
                st[n++] = op == 6 ? a + b : op == 7 ? a - b : a * b;
                continue;
            }
            if (op != 12 || n < 3) return null;
            var max = st[--n];
            var min = st[--n];
            var v = st[--n];
            if (min > max) return null;  // the interpreter's other branch: no vanilla formula takes it
            st[n++] = min > v ? min : (max < v ? max : v);
        }
        return n == 1 ? st[0] : null;
    }

    /// <summary>Re-runs a group's formulas like the engine's root recalculation: each non-empty slot formula from the last
    /// slot to the first, its result stored in its own slot. False: a formula the interpreter above does not run.</summary>
    internal static bool Recalc(IReadOnlyList<uint[]> formulas, Span<float> slots)
    {
        for (var i = Math.Min(formulas.Count, slots.Length) - 1; i >= 0; i--)
        {
            if (formulas[i].Length == 0) continue;
            if (Run(formulas[i], slots) is not { } r) return false;
            slots[i] = r;
        }
        return true;
    }

    /// <summary>The cast builder's time (server 27054986 0x212f31..0x212fa0): the larger of the weapon's and the ammo's
    /// time in ns, times 1e-9 in double, to float, times the duration attribute in float, to double, times 1e9, truncated.</summary>
    internal static long CastTime(long weaponNs, long ammoNs, float mod)
    {
        var t = Math.Max(weaponNs, ammoNs);
        var seconds = (float)(t * 1e-9);
        return (long)((double)(seconds * mod) * 1e9);
    }
}
