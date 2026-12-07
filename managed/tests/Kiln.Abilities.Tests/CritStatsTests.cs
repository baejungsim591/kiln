// SPDX-License-Identifier: MIT
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class CritStatsTests
{
    [Theory]
    [InlineData(false, false, false, false, 0.05f)]
    [InlineData(true, false, false, false, 0.15f)]
    [InlineData(false, true, false, false, 0.25f)]
    [InlineData(false, false, true, false, 0.35f)]
    [InlineData(false, false, false, true, 0.45f)]
    [InlineData(true, true, true, true, 1.05f)]
    public void ChanceAddsEachSelectedFlagIndependently(bool melee, bool ranged, bool magic, bool soaked, float expected)
    {
        var stats = new CritStats(0.05f, 0.1f, 0.2f, 0.3f, 0.4f, 1.5f, 0.6f);
        Assert.Equal(expected, stats.ChanceFor(melee, ranged, magic, soaked), 6);
    }

    // kiln#166: the game's crit helper (server 27054986 0x189750) adds in float order chance, then the soaked adder, then
    // melee, ranged and magic; (0.05 + 0.05) + 0.25 is 0.35f, (0.05 + 0.25) + 0.05 is 0.35000002f
    [Fact]
    public void ChanceAddsInTheGamesOrderSoakedFirst()
    {
        var stats = new CritStats(0.05f, 0, 0, 0.25f, 0.05f, 1.5f, 0);
        var game = (0.05f + 0.05f) + 0.25f;
        Assert.Equal(BitConverter.SingleToInt32Bits(game), BitConverter.SingleToInt32Bits(stats.ChanceFor(false, false, true, true)));
        Assert.NotEqual(BitConverter.SingleToInt32Bits((0.05f + 0.25f) + 0.05f), BitConverter.SingleToInt32Bits(game));
    }

    [Theory]
    [InlineData(-0.5f, 0.1f, -0.4f)]
    [InlineData(0.75f, 0.5f, 1.25f)]
    public void ChanceDoesNotClampTheSum(float chance, float magicAdder, float expected)
    {
        var stats = new CritStats(chance, 0, 0, magicAdder, 0, 1.5f, 0);
        Assert.Equal(expected, stats.ChanceFor(false, false, true, false));
    }

    [Theory]
    [InlineData(false, 1.5f)]
    [InlineData(true, 2.1f)]
    public void FactorOnlyAddsTheSoakedModifierWhenSelected(bool soaked, float expected)
    {
        var stats = new CritStats(0.05f, 0.1f, 0.2f, 0.3f, 0.4f, 1.5f, 0.6f);
        Assert.Equal(expected, stats.FactorFor(soaked));
    }

    [Fact]
    public void FloatBitsAreReinterpretedNotConverted() =>
        Assert.Equal(0.05f, Abilities.Attributes.FloatFromBits(BitConverter.SingleToInt32Bits(0.05f)));

    [Fact]
    public void NaNBitsStayNaN() =>
        Assert.True(float.IsNaN(Abilities.Attributes.FloatFromBits(unchecked((int)0x7fc01234))));
}

// As in ItemUseTests, exercise the managed reader on a fake kiln.abilities table, not the game.
public sealed unsafe class CritAttributeTests : IDisposable
{
    private static readonly FieldInfo TableField = typeof(AbilitiesNative).GetField("_t", BindingFlags.Static | BindingFlags.NonPublic)!;
    private readonly object? _previousTable = TableField.GetValue(null);
    private readonly IKilnBackend _previousBackend = Backend.Current;
    private readonly AbilitiesNative.Table* _table = (AbilitiesNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(AbilitiesNative.Table));
    private readonly TickBackend _backend = new();
    private static readonly List<(uint Entity, uint Component, uint Attribute)> Reads = [];
    private static uint _missing;

    private sealed class TickBackend : IKilnBackend
    {
        public bool Tick = true;
        public string Version => "0.0.0";
        public bool IsTickThread => Tick;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) { }
        public nint Service(string name, uint minVersion) => 0;
    }

    public CritAttributeTests()
    {
        _table->Header = new ServiceHeader { Size = (uint)sizeof(AbilitiesNative.Table), Version = 1 };
        _table->AttrGet = &ReadAttribute;
        TableField.SetValue(null, Pointer.Box(_table, TableField.FieldType));
        Backend.Current = _backend;
        Reads.Clear();
        _missing = 0;
    }

    public void Dispose()
    {
        TableField.SetValue(null, _previousTable);
        Backend.Current = _previousBackend;
        NativeMemory.Free(_table);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ReadAttribute(uint entity, uint component, uint attribute, int* value)
    {
        Reads.Add((entity, component, attribute));
        if (attribute == _missing) return AbilitiesNative.NotFound;
        var (expectedComponent, number) = attribute switch
        {
            0x67369c1b => ("CritChance", 0.05f),
            0xaca624c1 => ("CritChance", 0.1f),
            0xf07290d0 => ("CritChance", 0.2f),
            0x18f5e41f => ("CritChance", 0.3f),
            0x28eb0ba4 => ("CritChance", 0.4f),
            0x91b73308 => ("CritDamageMod", 1.5f),
            0xb70f3a9f => ("CritDamageMod", 0.6f),
            _ => ("", 0f),
        };
        if (expectedComponent.Length == 0 || component != SpawnComponent.HashOf(expectedComponent))
            return AbilitiesNative.NotFound;
        *value = BitConverter.SingleToInt32Bits(number);
        return AbilitiesNative.Ok;
    }

    [Fact]
    public void CritReadsAllSevenResolvedFloatsFromTheirComponents()
    {
        var stats = Abilities.Crit(new EntityId(7));
        Assert.Equal(new CritStats(0.05f, 0.1f, 0.2f, 0.3f, 0.4f, 1.5f, 0.6f), stats);
        Assert.Equal(7, Reads.Count);
        Assert.All(Reads, read => Assert.Equal(7u, read.Entity));
        Assert.Equal(7, Reads.Select(read => read.Attribute).Distinct().Count());
    }

    [Theory]
    [InlineData(0x67369c1bu)]
    [InlineData(0xaca624c1u)]
    [InlineData(0xf07290d0u)]
    [InlineData(0x18f5e41fu)]
    [InlineData(0x28eb0ba4u)]
    [InlineData(0x91b73308u)]
    [InlineData(0xb70f3a9fu)]
    public void CritIsNullWhenAnyAttributeIsMissing(uint attribute)
    {
        _missing = attribute;
        Assert.Null(Abilities.Crit(new EntityId(7)));
    }

    [Fact]
    public void GetFloatReinterpretsTheSameReadWhileGetKeepsItsRawBits()
    {
        var entity = new EntityId(7);
        Assert.Equal(0.05f, Abilities.Attributes.GetFloat(entity, "CritChance", 0x67369c1b));
        Assert.Equal(BitConverter.SingleToInt32Bits(0.05f), Abilities.Attributes.Get(entity, "CritChance", 0x67369c1b));
    }

    [Fact]
    public void MissingServiceHasNoFloatOrCritSnapshot()
    {
        TableField.SetValue(null, Pointer.Box(null, TableField.FieldType));
        Assert.Null(Abilities.Attributes.GetFloat(new EntityId(7), "CritChance", 0x67369c1b));
        Assert.Null(Abilities.Crit(new EntityId(7)));
        Assert.Empty(Reads);
    }

    [Fact]
    public void FloatAndCritReadsRequireTheTickThread()
    {
        _backend.Tick = false;
        Assert.Throws<InvalidOperationException>(() => Abilities.Attributes.GetFloat(new EntityId(7), "CritChance", 0x67369c1b));
        Assert.Throws<InvalidOperationException>(() => Abilities.Crit(new EntityId(7)));
        Assert.Empty(Reads);
    }
}
