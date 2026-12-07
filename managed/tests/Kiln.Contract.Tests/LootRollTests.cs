// SPDX-License-Identifier: MIT
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Xunit;

namespace Kiln.Contract.Tests;

public sealed unsafe class LootRollTests : IDisposable
{
    private readonly IKilnBackend _previousBackend = Backend.Current;
    private readonly ModContext? _previousMod = ModContext.CurrentMod;
    private readonly List<ModContext> _mods = [];
    private static LootRollTests _current = null!;
    private readonly LootNative.Table* _table;
    private readonly List<(ulong Handle, ulong Owner, nint Fn, nint User)> _listeners = [];
    private ulong _next;
    private int _unlistens;
    private bool _installed = true, _tableHere = true, _fireDuringUnlisten;
    private int _statusRc, _listenRc;
    private string _reason = "";
    private readonly List<(ulong Owner, LogLevel Level, string Text)> _logs = [];

    private sealed class FakeBackend(LootRollTests test) : IKilnBackend
    {
        public string Version => "0.2.0-dev.32.2";
        public bool IsTickThread => false;
        public bool HasFeature(string name) => false;
        public void Log(ulong owner, LogLevel level, string text) => test._logs.Add((owner, level, text));
        public nint Service(string name, uint minVersion) => name == "kiln.loot" && test._tableHere ? (nint)test._table : 0;
    }

    public LootRollTests()
    {
        _current = this;
        _table = (LootNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(LootNative.Table));
        _table->Header.Size = (uint)sizeof(LootNative.Table);
        _table->Header.Version = 1;
        _table->Listen = &Listen;
        _table->Unlisten = &Unlisten;
        _table->GetStatus = &Status;
        Backend.Current = new FakeBackend(this);
        ModContext.CurrentMod = null;
        Capabilities.Reset();
    }

    public void Dispose()
    {
        foreach (var mod in _mods) mod.Retire();
        ModContext.CurrentMod = _previousMod;
        Backend.Current = _previousBackend;
        Capabilities.Reset();
        NativeMemory.Free(_table);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Listen(ulong owner, delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void> fn, void* user, ulong* handle)
    {
        if (_current._listenRc != 0) return _current._listenRc;
        *handle = ++_current._next;
        _current._listeners.Add((*handle, owner, (nint)fn, (nint)user));
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Unlisten(ulong handle)
    {
        _current._unlistens++;
        if (_current._fireDuringUnlisten)
        {
            var stale = _current._listeners.Single(l => l.Handle == handle);
            var roll = new LootNative.Roll { Size = 36, Kind = 1, BaseLevel = 12 };
            ((delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)stale.Fn)(&roll, (void*)stale.User);
        }
        return _current._listeners.RemoveAll(l => l.Handle == handle) > 0 ? 0 : 2;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Status(LootNative.Status* status)
    {
        status->Available = 1;  // resolved alone is not installed
        status->Installed = _current._installed ? (byte)1 : (byte)0;
        var text = Encoding.UTF8.GetBytes(_current._reason);
        for (var i = 0; i < Math.Min(text.Length, 127); i++) status->Reason[i] = text[i];
        return _current._statusRc;
    }

    private ModContext Mod(ulong owner)
    {
        var mod = HostAccess.CreateContext(new ModInfo("loot-" + owner, "Loot", "1", Path.GetTempPath()), owner, Path.GetTempPath());
        _mods.Add(mod);
        return mod;
    }

    private static IDisposable Subscribe(ModContext mod, LootRollHandler handler)
    {
        var outer = ModContext.CurrentMod;
        try { ModContext.CurrentMod = mod; return Content.OnRoll(handler); }
        finally { ModContext.CurrentMod = outer; }
    }

    private const byte Canary = 0xEE;

    // A v1 core's record: Size 36. The four bytes after it are not part of the record; they hold a canary so a test can
    // see that Kiln never reads them as the count and never writes them.
    private LootNative.Roll Fire(float level = 12, uint opener = 7, float offset = -3, float min = -2, float max = 4)
    {
        var roll = new LootNative.Roll { Size = 36, Source = 42, Opener = opener, SceneNode = 123, Kind = 1,
            BaseLevel = level, LevelOffset = offset, RangeMin = min, RangeMax = max,
            SlotsMin = Canary, SlotsMax = Canary, SlotsCap = Canary, Players = Canary };
        foreach (var listener in _listeners.ToArray())
            ((delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)listener.Fn)(&roll, (void*)listener.User);
        return roll;
    }

    // A v2 core's record: Size 40 with the game's item-count inputs (a silver chest: 1..2, 8 slots, one player).
    private LootNative.Roll FireV2(byte slotsMin = 1, byte slotsMax = 2, byte slotsCap = 8, byte players = 1)
    {
        var roll = new LootNative.Roll { Size = 40, Source = 42, Opener = 7, SceneNode = 123, Kind = 1,
            BaseLevel = 12, LevelOffset = -3, RangeMin = -2, RangeMax = 4,
            SlotsMin = slotsMin, SlotsMax = slotsMax, SlotsCap = slotsCap, Players = players };
        foreach (var listener in _listeners.ToArray())
            ((delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)listener.Fn)(&roll, (void*)listener.User);
        return roll;
    }

    private static (byte, byte, byte, byte) Counts(LootNative.Roll roll) =>
        (roll.SlotsMin, roll.SlotsMax, roll.SlotsCap, roll.Players);

    private static (float, float, float, float) Values(LootNative.Roll roll) =>
        (roll.BaseLevel, roll.LevelOffset, roll.RangeMin, roll.RangeMax);
    private static (float, float, float, float) Values(LootRoll roll) =>
        (roll.BaseLevel, roll.LevelOffset, roll.RangeMin, roll.RangeMax);

    [Fact]
    public void AbiMatchesNativeAndValuesPropagateWithoutTickThreadCalls()
    {
        Assert.Equal(40, sizeof(LootNative.Roll));  // v2; a v1 core's record is the first 36 bytes
        Assert.Equal(36, (int)LootNative.V1Size);
        Assert.Equal(40, (int)LootNative.V2Size);
        Assert.Equal(36, (int)Marshal.OffsetOf<LootNative.Roll>(nameof(LootNative.Roll.SlotsMin)));
        Assert.Equal(39, (int)Marshal.OffsetOf<LootNative.Roll>(nameof(LootNative.Roll.Players)));
        Assert.Equal(176, sizeof(LootNative.Status));
        Assert.Equal(32, sizeof(LootNative.Table));
        Assert.Equal(20, (int)Marshal.OffsetOf<LootNative.Roll>(nameof(LootNative.Roll.BaseLevel)));
        Assert.Equal(48, (int)Marshal.OffsetOf<LootNative.Status>(nameof(LootNative.Status.Reason)));
        Assert.Equal(1u, (uint)LootRollKind.Container);
        LootRoll seen = default;
        using var sub = Subscribe(Mod(71), (ref LootRoll roll) => { seen = roll; roll.SetExactLevel(25); });
        Assert.Equal(71ul, Assert.Single(_listeners).Owner);
        var result = Fire();
        Assert.Equal((25f, 0f, 0f, 0f), Values(result));
        Assert.Equal((12f, -3f, -2f, 4f), Values(seen));
        Assert.Equal(new EntityId(42), seen.Source);
        Assert.Equal(new EntityId(7), seen.Opener);
        Assert.Equal(123u, seen.SceneNode);
        Assert.Equal(LootRollKind.Container, seen.Kind);
        Assert.Equal((42u, 7u, 123u, 1u), (result.Source, result.Opener, result.SceneNode, result.Kind));
        Fire(opener: 0);
        Assert.Equal(EntityId.None, seen.Opener);
    }

    [Fact]
    public void TwoHandlersSeeAcceptedValuesInOrderAndCannotReplaceNativeIdentity()
    {
        var seen = new List<float>();
        using var first = Subscribe(Mod(72), (ref LootRoll roll) => { seen.Add(roll.BaseLevel); roll = default; roll.BaseLevel = 20; });
        using var second = Subscribe(Mod(73), (ref LootRoll roll) =>
        {
            seen.Add(roll.BaseLevel);
            Assert.Equal(new EntityId(42), roll.Source);
            Assert.Equal(new EntityId(7), roll.Opener);
            Assert.Equal(123u, roll.SceneNode);
            Assert.Equal(LootRollKind.Container, roll.Kind);
            roll.SetExactLevel(30);
        });
        var result = Fire();
        Assert.Equal(new[] { 12f, 20f }, seen);
        Assert.Equal((30f, 0f, 0f, 0f), Values(result));
        Assert.Equal((42u, 7u, 123u, 1u), (result.Source, result.Opener, result.SceneNode, result.Kind));
    }

    [Fact]
    public void ItemCountIsReadableAndSlotsMinAndMaxAreWritableOnAV2Record()
    {
        LootRoll seen = default;
        using var sub = Subscribe(Mod(171), (ref LootRoll roll) =>
        {
            seen = roll;
            roll.SlotsMin = 2;
            roll.SlotsMax = 2;
        });
        var result = FireV2();
        Assert.True(seen.HasSlots);
        Assert.Equal((byte)1, seen.SlotsMin);
        Assert.Equal((byte)2, seen.SlotsMax);
        Assert.Equal((byte)8, seen.SlotsCap);
        Assert.Equal((byte)1, seen.Players);
        // min and max went back to the game; cap and players are what the game built; the floats were not touched.
        Assert.Equal(((byte)2, (byte)2, (byte)8, (byte)1), Counts(result));
        Assert.Equal((12f, -3f, -2f, 4f), Values(result));
        Assert.Equal((42u, 7u, 123u, 1u), (result.Source, result.Opener, result.SceneNode, result.Kind));
    }

    [Fact]
    public void ItemCountComposesInRegistrationOrderAndAFaultKeepsTheValuesFromBefore()
    {
        var mod = Mod(172);
        var seen = new List<(byte, byte)>();
        using var first = Subscribe(mod, (ref LootRoll roll) => { seen.Add((roll.SlotsMin, roll.SlotsMax)); roll.SlotsMin = 3; roll.SlotsMax = 3; });
        using var broken = Subscribe(mod, (ref LootRoll roll) =>
        {
            seen.Add((roll.SlotsMin, roll.SlotsMax));
            roll.SlotsMin = 9;
            roll.SlotsMax = 9;
            roll.BaseLevel = 99;
            throw new InvalidOperationException("count fault");
        });
        using var last = Subscribe(Mod(173), (ref LootRoll roll) => { seen.Add((roll.SlotsMin, roll.SlotsMax)); roll.SlotsMax = 5; });
        var result = FireV2();
        Assert.Equal(new[] { ((byte)1, (byte)2), ((byte)3, (byte)3), ((byte)3, (byte)3) }, seen);
        Assert.Equal(((byte)3, (byte)5, (byte)8, (byte)1), Counts(result));
        Assert.Equal((12f, -3f, -2f, 4f), Values(result));
    }

    [Fact]
    public void KilnClampsNoItemCount()
    {
        // Mechanism, not policy: a min above the cap (no random items at all in the game), a max below the min, 0 and 255.
        using var sub = Subscribe(Mod(174), (ref LootRoll roll) => { roll.SlotsMin = 9; roll.SlotsMax = 0; });
        Assert.Equal(((byte)9, (byte)0, (byte)8, (byte)1), Counts(FireV2()));
        sub.Dispose();
        using var wide = Subscribe(Mod(175), (ref LootRoll roll) => { roll.SlotsMin = 255; roll.SlotsMax = 255; });
        Assert.Equal(((byte)255, (byte)255, (byte)0, (byte)1), Counts(FireV2(slotsCap: 0)));  // cap stays what the game built
    }

    [Fact]
    public void ReplacingTheRecordWithDefaultLeavesTheItemCountAlone()
    {
        // The v1 behaviour of `roll = default` (a handler that resets every value) must not turn into "0 items".
        using var sub = Subscribe(Mod(176), (ref LootRoll roll) => { roll = default; roll.BaseLevel = 20; });
        var result = FireV2();
        Assert.Equal((20f, 0f, 0f, 0f), Values(result));
        Assert.Equal(((byte)1, (byte)2, (byte)8, (byte)1), Counts(result));
    }

    [Fact]
    public void AV1RecordHasNoItemCountAndTheCountIsRefusedCleanly()
    {
        var checks = 0;
        using var sub = Subscribe(Mod(177), (ref LootRoll roll) =>
        {
            Assert.False(roll.HasSlots);
            // Every access refuses with a message that names HasSlots; nothing past the 36 bytes is read.
            var copy = roll;
            Assert.Contains("HasSlots", Assert.Throws<NotSupportedException>(() => copy.SlotsMin).Message);
            Assert.Throws<NotSupportedException>(() => copy.SlotsMin = 2);
            Assert.Throws<NotSupportedException>(() => copy.SlotsMax = 2);
            Assert.Throws<NotSupportedException>(() => copy.SlotsMax);
            Assert.Throws<NotSupportedException>(() => copy.SlotsCap);
            Assert.Throws<NotSupportedException>(() => copy.Players);
            checks++;
            roll.SetExactLevel(25);  // the levels still work on an older core
        });
        var result = Fire();
        Assert.Equal(1, checks);
        Assert.Equal((25f, 0f, 0f, 0f), Values(result));
        Assert.Equal((Canary, Canary, Canary, Canary), Counts(result));  // the bytes after the record stayed as they were
        // A handler that ignores HasSlots and writes the count loses only its own changes (the exception is logged once).
        sub.Dispose();
        var mod = Mod(178);
        using var careless = Subscribe(mod, (ref LootRoll roll) => { roll.SetExactLevel(30); roll.SlotsMin = 2; });
        Assert.Equal((12f, -3f, -2f, 4f), Values(Fire()));
        Assert.Contains("HasSlots", Assert.Single(_logs, l => l.Level == LogLevel.Error && l.Owner == 178).Text);
    }

    [Fact]
    public void AV1RecordWithADefaultedHandlerRecordWritesNothingPastIt()
    {
        using var sub = Subscribe(Mod(179), (ref LootRoll roll) => { roll = default; roll.BaseLevel = 20; });
        var result = Fire();
        Assert.Equal((20f, 0f, 0f, 0f), Values(result));
        Assert.Equal((Canary, Canary, Canary, Canary), Counts(result));
    }

    [Fact]
    public void ARecordShorterThanV1IsIgnoredAndAV2CoreTableStillServesV1Handlers()
    {
        var calls = 0;
        using var sub = Subscribe(Mod(180), (ref LootRoll roll) => { calls++; roll.SetExactLevel(25); });
        var shorter = new LootNative.Roll { Size = 32, Kind = 1, BaseLevel = 12 };
        foreach (var listener in _listeners.ToArray())
            ((delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)listener.Fn)(&shorter, (void*)listener.User);
        Assert.Equal(0, calls);
        Assert.Equal(12f, shorter.BaseLevel);
        // The core's table says version 2 now; the managed side asks for version 1, so an old OnRoll caller is unchanged.
        _table->Header.Version = 2;
        Assert.Equal((25f, 0f, 0f, 0f), Values(Fire()));
        Assert.Equal(1, calls);
        Assert.Equal((25f, 0f, 0f, 0f), Values(FireV2()));
    }

    [Fact]
    public void ExceptionsKeepAllPreviousValuesAndLogOncePerMod()
    {
        var mod = Mod(74);
        using var first = Subscribe(mod, (ref LootRoll roll) => roll.SetExactLevel(25));
        using var broken = Subscribe(mod, (ref LootRoll roll) => { roll.SetExactLevel(99); throw new InvalidOperationException("test fault"); });
        using var another = Subscribe(mod, (ref LootRoll roll) => throw new InvalidOperationException("another fault"));
        Assert.Equal((25f, 0f, 0f, 0f), Values(Fire()));
        Assert.Equal((25f, 0f, 0f, 0f), Values(Fire()));
        var log = Assert.Single(_logs, l => l.Level == LogLevel.Error);
        Assert.Equal(74ul, log.Owner);
        Assert.Contains("test fault", log.Text);
    }

    [Theory]
    [InlineData(float.NaN)]
    [InlineData(float.PositiveInfinity)]
    [InlineData(float.NegativeInfinity)]
    public void SettersAndHelpersRefuseNonfiniteWithoutPartialChanges(float invalid)
    {
        var roll = default(LootRoll);
        roll.SetExactLevel(12);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.BaseLevel = invalid);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.LevelOffset = invalid);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.RangeMin = invalid);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.RangeMax = invalid);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.SetExactLevel(invalid));
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.SetFloor(invalid));
        Assert.Equal((12f, 0f, 0f, 0f), Values(roll));
        using var sub = Subscribe(Mod(75), (ref LootRoll value) => { value.BaseLevel = 99; value.RangeMax = invalid; });
        Assert.Equal((12f, -3f, -2f, 4f), Values(Fire()));
    }

    [Theory]
    [InlineData(12, -3, -2, 4, 25, 30)]
    [InlineData(12, -3, 4, -2, 25, 30)]
    [InlineData(40, -3, -2, 4, 25, 40)]
    [InlineData(12, 5, 2, 7, 25, 18)]
    [InlineData(-10, -3, -2, 4, -5, 0)]
    [InlineData(12, 0, 0, 0, 12, 12)]
    public void FloorUsesOffsetAndBothRangeEndpoints(float level, float offset, float min, float max, float floor, float want)
    {
        using var sub = Subscribe(Mod(76), (ref LootRoll roll) => roll.SetFloor(floor));
        var result = Fire(level, offset: offset, min: min, max: max);
        Assert.Equal((want, offset, min, max), Values(result));
        Assert.True((double)result.BaseLevel + offset + Math.Min(min, max) >= floor);
    }

    [Fact]
    public void FloorRoundsUpAndUnrepresentableFloorLeavesTheRecordAlone()
    {
        var roll = default(LootRoll);
        roll.LevelOffset = -0.3f;
        roll.SetFloor(1);
        Assert.True((double)roll.BaseLevel + roll.LevelOffset >= 1);
        roll.BaseLevel = 12;
        roll.LevelOffset = -float.MaxValue;
        roll.RangeMin = -float.MaxValue;
        var before = Values(roll);
        Assert.Throws<ArgumentOutOfRangeException>(() => roll.SetFloor(float.MaxValue));
        Assert.Equal(before, Values(roll));
        roll.SetExactLevel(-5);
        Assert.Equal((-5f, 0f, 0f, 0f), Values(roll));
    }

    [Theory]
    [InlineData(1e20f, -1e20f, 25f, 25f)]
    [InlineData(-1e20f, 1e20f, 25f, 25f)]
    [InlineData(-float.Epsilon, 0f, 1f, 1.0000001f)]
    public void FloorPreservesSmallTermsAndRoundsUp(float offset, float min, float floor, float want)
    {
        var roll = default(LootRoll);
        roll.LevelOffset = offset;
        roll.RangeMin = roll.RangeMax = min;
        roll.SetFloor(floor);
        Assert.Equal(want, roll.BaseLevel);
        Assert.Equal((want, offset, min, min), Values(roll));
    }

    [Fact]
    public void FloorMatchesExactArithmeticAcrossFiniteFloatInputs()
    {
        // Every finite float is an integer multiple of 2^-149. Keep that exact integer in the test oracle,
        // independently of the helper's floating-point evaluation and its order of additions.
        static BigInteger Exact(float value)
        {
            var bits = BitConverter.SingleToInt32Bits(value);
            var exponent = (bits >> 23) & 255;
            var mantissa = (bits & 0x7fffff) | (exponent == 0 ? 0 : 0x800000);
            var scaled = new BigInteger(mantissa) << Math.Max(0, exponent - 1);
            return bits < 0 ? -scaled : scaled;
        }
        var random = new Random(13);
        float Next() => BitConverter.Int32BitsToSingle((int)random.NextInt64(int.MinValue, int.MaxValue + 1L));
        var cases = new List<(float Base, float Offset, float Min, float Floor)>
        {
            (float.MaxValue, -float.Epsilon, 0, float.MaxValue),
            (30, 1e20f, -1e20f, 25),
            (0, -1e20f, 25, -1e20f),
        };
        while (cases.Count < 2000)
        {
            var entry = (Base: Next(), Offset: Next(), Min: Next(), Floor: Next());
            if (float.IsFinite(entry.Base) && float.IsFinite(entry.Offset) &&
                float.IsFinite(entry.Min) && float.IsFinite(entry.Floor)) cases.Add(entry);
        }
        foreach (var (level, offset, min, floor) in cases)
        {
            var roll = default(LootRoll);
            roll.BaseLevel = level;
            roll.LevelOffset = offset;
            roll.RangeMin = roll.RangeMax = min;
            var required = Exact(floor) - Exact(offset) - Exact(min);
            var before = Values(roll);
            if (required > Exact(float.MaxValue))
            {
                Assert.Throws<ArgumentOutOfRangeException>(() => roll.SetFloor(floor));
                Assert.Equal(before, Values(roll));
                continue;
            }
            roll.SetFloor(floor);
            if (required <= Exact(level)) Assert.Equal(before, Values(roll));
            else
            {
                Assert.True(Exact(roll.BaseLevel) >= required, $"base {level}, offset {offset}, range {min}, floor {floor}");
                var previous = MathF.BitDecrement(roll.BaseLevel);
                Assert.True(float.IsNegativeInfinity(previous) || Exact(previous) < required);
            }
        }
    }

    [Fact]
    public void DisposeClosesAdmissionBeforeNativeUnlistenAndStaleCallbacksDoNothing()
    {
        var calls = 0;
        var sub = Subscribe(Mod(77), (ref LootRoll roll) => calls++);
        var stale = Assert.Single(_listeners);
        _fireDuringUnlisten = true;
        sub.Dispose();
        sub.Dispose();
        Assert.Empty(_listeners);
        Assert.Equal(1, _unlistens);
        var roll = new LootNative.Roll { Size = 36, Kind = 1, BaseLevel = 12 };
        ((delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)stale.Fn)(&roll, (void*)stale.User);
        Assert.Equal(0, calls);
        Assert.Equal(12, roll.BaseLevel);
    }

    [Fact]
    public void UnloadClosesAdmissionAndRemovesEverySubscription()
    {
        var mod = Mod(78);
        using var first = Subscribe(mod, (ref LootRoll roll) => roll.SetExactLevel(25));
        using var second = Subscribe(mod, (ref LootRoll roll) => roll.SetExactLevel(30));
        Assert.Null(mod.BeginUnload());
        Assert.Equal((12f, -3f, -2f, 4f), Values(Fire()));
        mod.Retire();
        Assert.Empty(_listeners);
        Assert.Equal(2, _unlistens);
        Assert.Throws<InvalidOperationException>(() => Subscribe(mod, (ref LootRoll roll) => { }));
    }

    [Fact]
    public void JobCallbackRestoresItsModsContext()
    {
        var mod = Mod(79);
        ModContext? inside = null;
        using var sub = Subscribe(mod, (ref LootRoll roll) => inside = ModContext.CurrentMod);
        var outer = Mod(80);
        ModContext? restored = null;
        var worker = new Thread(() =>
        {
            ModContext.CurrentMod = outer;
            try { Fire(); restored = ModContext.CurrentMod; }
            finally { ModContext.CurrentMod = null; }
        }) { IsBackground = true };
        worker.Start();
        Assert.True(worker.Join(TimeSpan.FromSeconds(5)));
        Assert.Same(mod, inside);
        Assert.Same(outer, restored);
    }

    [Fact]
    public void CapabilityRequiresInstalledAndThrowsWithItsReason()
    {
        _installed = false;
        _reason = "loot context seam changed on this build";
        LootNative.ReportCapability();
        Assert.False(Capabilities.Is("content.loot_roll"));
        var error = Assert.Throws<NotSupportedException>(() => Content.OnRoll((ref LootRoll roll) => { }));
        Assert.Contains(_reason, error.Message);
        Assert.Empty(_listeners);
        _installed = true;
        LootNative.ReportCapability();
        Assert.True(Capabilities.Is("content.loot_roll"));
    }

    [Theory]
    [InlineData("missing")]
    [InlineData("old")]
    [InlineData("short")]
    [InlineData("incomplete")]
    [InlineData("status")]
    [InlineData("listen")]
    public void UnavailableNativeTablesNeverPublishASubscription(string failure)
    {
        if (failure == "missing") _tableHere = false;
        if (failure == "old") _table->Header.Version = 0;
        if (failure == "short") _table->Header.Size = 8;
        if (failure == "incomplete") _table->Unlisten = null;
        if (failure == "status") _statusRc = 3;
        if (failure == "listen") _listenRc = 3;
        Assert.Throws<NotSupportedException>(() => Content.OnRoll((ref LootRoll roll) => { }));
        Assert.Empty(_listeners);
    }

    [Fact]
    public void InflightCallbackDefersHostUnloadUntilItReturns()
    {
        var mod = Mod(81);
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        var calls = 0;
        using var sub = Subscribe(mod, (ref LootRoll roll) =>
        {
            Interlocked.Increment(ref calls);
            entered.Set();
            if (!release.Wait(TimeSpan.FromSeconds(10))) throw new TimeoutException();
            roll.SetExactLevel(25);
        });
        LootNative.Roll result = default;
        var worker = new Thread(() => result = Fire()) { IsBackground = true };
        worker.Start();
        try
        {
            Assert.True(entered.Wait(TimeSpan.FromSeconds(5), TestContext.Current.CancellationToken));
            Assert.Contains("kiln.loot", mod.BeginUnload());
            Assert.Contains("kiln.loot", mod.UnloadWaitsFor());
            Assert.Equal((12f, -3f, -2f, 4f), Values(Fire()));
            Assert.Equal(1, Volatile.Read(ref calls));
        }
        finally
        {
            release.Set();
            Assert.True(worker.Join(TimeSpan.FromSeconds(5)));
        }
        Assert.Equal((25f, 0f, 0f, 0f), Values(result));
        Assert.Null(mod.UnloadWaitsFor());
        mod.Retire();
        Assert.Empty(_listeners);
    }

    [Fact]
    public void SuccessfulDispatchDoesNotAllocate()
    {
        using var sub = Subscribe(Mod(82), (ref LootRoll roll) =>
        {
            roll.SetExactLevel(0);
            roll.LevelOffset = -0.3f;
            roll.SetFloor(25);
        });
        var listener = Assert.Single(_listeners);
        var fn = (delegate* unmanaged[Cdecl]<LootNative.Roll*, void*, void>)listener.Fn;
        var roll = new LootNative.Roll { Size = 36, Kind = 1, BaseLevel = 12 };
        for (var i = 0; i < 1000; i++) fn(&roll, (void*)listener.User);
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var i = 0; i < 10000; i++) fn(&roll, (void*)listener.User);
        Assert.Equal(0, GC.GetAllocatedBytesForCurrentThread() - before);
    }

#pragma warning disable xUnit1051 // Both workers must finish every barrier phase even when the test is cancelled.
    [Fact]
    public void FirstRegistrationRacingUnloadNeverAdmitsCallsAfterUnload()
    {
        const int iterations = 20000;
        using var barrier = new Barrier(3);
        ModContext mod = null!;
        IDisposable? subscription = null;
        Exception? error = null;
        var calls = 0;
        var lateCalls = 0;
        var register = new Thread(() =>
        {
            for (var i = 0; i < iterations; i++)
            {
                barrier.SignalAndWait();
                try { subscription = Subscribe(mod, (ref LootRoll roll) => calls++); }
                catch (InvalidOperationException) { }
                catch (Exception e) { error = e; }
                barrier.SignalAndWait();
            }
        }) { IsBackground = true };
        var unload = new Thread(() =>
        {
            for (var i = 0; i < iterations; i++)
            {
                barrier.SignalAndWait();
                try { mod.BeginUnload(); }
                catch (Exception e) { error = e; }
                barrier.SignalAndWait();
            }
        }) { IsBackground = true };
        register.Start();
        unload.Start();
        for (var i = 0; i < iterations; i++)
        {
            mod = Mod((ulong)(1000 + i));
            subscription = null;
            calls = 0;
            barrier.SignalAndWait();
            barrier.SignalAndWait();
            Fire();
            lateCalls += calls;
            mod.Retire();
            subscription?.Dispose();
        }
        Assert.True(register.Join(TimeSpan.FromSeconds(5)));
        Assert.True(unload.Join(TimeSpan.FromSeconds(5)));
        Assert.Null(error);
        Assert.Equal(0, lateCalls);
    }
#pragma warning restore xUnit1051

    [Fact]
    public void NullHandlerIsRejected()
    {
        Assert.Throws<ArgumentNullException>(() => Content.OnRoll(null!));
        Assert.Empty(_listeners);
    }
}
