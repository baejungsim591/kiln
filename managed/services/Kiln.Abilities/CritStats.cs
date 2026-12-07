// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>A caster's resolved critical-hit attributes, read by <see cref="Abilities.Crit"/>.
/// Since 0.2.0-dev.32.2.</summary>
/// <param name="Chance">Generic critical chance, already clamped by the game to its maximum before the adders.
/// Since 0.2.0-dev.32.2.</param>
/// <param name="MeleeAdder">Additional chance for a melee hit. Since 0.2.0-dev.32.2.</param>
/// <param name="RangedAdder">Additional chance for a ranged hit. Since 0.2.0-dev.32.2.</param>
/// <param name="MagicAdder">Additional chance for a magic hit. Since 0.2.0-dev.32.2.</param>
/// <param name="VsSoakedAdder">Additional chance against a soaked target. Since 0.2.0-dev.32.2.</param>
/// <param name="DamageMod">The game's generic raw critical factor, not a multiplier of the final hit.
/// Since 0.2.0-dev.32.2.</param>
/// <param name="DamageModVsSoaked">Additional raw critical factor against a soaked target. Since 0.2.0-dev.32.2.</param>
public readonly record struct CritStats(float Chance, float MeleeAdder, float RangedAdder, float MagicAdder,
    float VsSoakedAdder, float DamageMod, float DamageModVsSoaked)
{
    /// <summary>Adds the independently selected category and soaked bonuses to <see cref="Chance"/>, without clamping.
    /// For an eligible hit the roll succeeds when this sum is greater than or equal to the game's roll: 1 or more
    /// always passes, negative never passes, and zero passes only on a zero roll. A successful roll need not produce
    /// a damaging critical hit. <see cref="Chance"/> itself is already clamped by the game to its maximum.
    /// The float additions run in the game's order (its crit helper, server 27054986 0x189750): the chance, the soaked
    /// adder, then melee, ranged and magic; since 0.2.0-dev.32.25 (before, the soaked adder came last, which could differ
    /// by one rounding step). Since 0.2.0-dev.32.2.</summary>
    public float ChanceFor(bool melee, bool ranged, bool magic, bool soaked)
    {
        var c = Chance;
        if (soaked) c += VsSoakedAdder;
        if (melee) c += MeleeAdder;
        if (ranged) c += RangedAdder;
        if (magic) c += MagicAdder;
        return c;
    }

    /// <summary>The game's raw critical factor: <see cref="DamageMod"/> plus <see cref="DamageModVsSoaked"/> when soaked.
    /// A critical hit adds (factor - 1) times the hit's reference damage, so this is NOT a multiplier of the final hit.
    /// Since 0.2.0-dev.32.2.</summary>
    public float FactorFor(bool soaked) => DamageMod + (soaked ? DamageModVsSoaked : 0);
}
