// SPDX-License-Identifier: MIT
// Paired fixtures for ServerSession's partition cache (PartitionCache.cs). The reference endpoint pumps the released way
// (a Visible delegate and Build); the candidate pumps from the ledger. Frames, client replies, ACK and wake state, the
// client's state and its events must be identical after every step.
using System.Reflection;
using System.Text.Json;
using Kiln;
using Xunit;

namespace ModValuesTests;

public sealed class PartitionCacheTests
{
    private static readonly ModValueOptions Counter = new(ModValueKind.Counter, "Value");
    private static readonly ModValueOptions Carried = Counter with { Persistence = ModValuePersistence.Carried, TrustClientImports = true };
    private static ModValueKey K(string key) => ModValueKey.TryParse(key, out var k) ? k : throw new ArgumentException(key);
    private static string Json(object value) => JsonSerializer.Serialize(value, value.GetType(), ModValuesWire.Options);

    private sealed class Endpoint : ISyncedEvents
    {
        internal readonly LedgerTests.Rig Rig = new();
        internal readonly CharacterKey Character;
        internal readonly ServerSession Server;
        internal readonly ClientStream Client;
        internal readonly List<object> Frames = [], Replies = [];
        internal readonly List<(ModValueKey Key, ModValueSnapshot? Before, ModValueSnapshot? After, string Nonce, ulong Seq)> Changes = [];
        internal readonly List<(string Nonce, ulong Seq, bool Full)> Publications = [];
        internal Ledger Ledger;
        private readonly Pair _pair;
        private readonly bool _candidate;

        internal Endpoint(Pair pair, bool candidate, Action<LedgerTests.Rig> define, bool cache = true)
        {
            _pair = pair;
            _candidate = candidate;
            Rig.Store.World = Guid.Parse("aaaabbbb-cccc-4ddd-8000-000000000001");
            define(Rig);
            Character = Rig.Join(1);
            Ledger = Rig.Ledger;
            var nonce = 0;
            Server = new ServerSession(Character, Rig.Store.World, pair.Now, () => (++nonce).ToString("x32"))
            {
                PartitionCacheEnabled = candidate && cache,
            };
            Ledger.Dirty += (_, key) => Server.MarkDirty(key.ToString());
            Client = new ClientStream(() => pair.Now, Replies.Add, this);
            Client.OnHello(Server.Hello());
        }

        internal void Pump()
        {
            Frames.Clear();
            if (_candidate) Server.PumpLedger(_pair.Now, Ledger, Frames.Add);
            else Server.Pump(_pair.Now, () => Ledger.Visible(Character), Frames.Add);
        }

        internal void Deliver()
        {
            foreach (var frame in Frames)
                switch (frame)
                {
                    case ModValuesWire.Hello hello: Client.OnHello(hello); break;
                    case ModValuesWire.StatePart part: Client.OnPart(part); break;
                }
        }

        internal void Ack()
        {
            foreach (var reply in Replies)
                switch (reply)
                {
                    case ModValuesWire.Ack ack: Server.OnAck(ack); break;
                    case ModValuesWire.Resync resync: Server.OnResync(resync); break;
                }
            Replies.Clear();
        }

        void ISyncedEvents.Synced(ModValueSyncedEvent e) => Changes.Add((e.Key, e.Before, e.After, e.Nonce, e.Sequence));
        void ISyncedEvents.Published(ModValuesSnapshotPublishedEvent e) => Publications.Add((e.Nonce, e.Sequence, e.Full));
    }

    private sealed class Pair : IDisposable
    {
        internal DateTime Now = new(2026, 11, 20, 12, 0, 0, DateTimeKind.Utc);
        internal readonly Endpoint Reference, Candidate;
        // cache: false pumps the candidate from the ledger with the switch off (KILN_MODVALUES_PARTITIONS=0).
        internal Pair(Action<LedgerTests.Rig> define, bool cache = true)
        {
            Reference = new Endpoint(this, false, define);
            Candidate = new Endpoint(this, true, define, cache);
        }

        internal void Both(Action<Endpoint> action)
        {
            action(Reference);
            action(Candidate);
        }

        internal void Change(string key, long amount = 1) => Both(e =>
            Assert.True(e.Ledger.Change(K(key).Mod, e.Character, K(key), ChangeOp.Add, amount, null, 0).Ok));
        internal void Wake(string key) => Both(e => e.Server.MarkDirty(key));

        internal object[] Step(bool deliver = true, bool ack = true)
        {
            Reference.Pump();
            Candidate.Pump();
            // Includes every part's nonce, base/sequence, digest, cut, Base64 and document bytes, not just values.
            Assert.Equal(Reference.Frames.Select(Json).ToArray(), Candidate.Frames.Select(Json).ToArray());
            if (deliver) Both(e => e.Deliver());
            Assert.Equal(Reference.Replies.Select(Json).ToArray(), Candidate.Replies.Select(Json).ToArray());
            if (ack) Both(e => e.Ack());
            Assert.Equal((Reference.Server.LastAcked, Reference.Server.InFlight, Reference.Server.TooLarge),
                (Candidate.Server.LastAcked, Candidate.Server.InFlight, Candidate.Server.TooLarge));
            Assert.Equal(WakeState(Reference.Server), WakeState(Candidate.Server));
            Assert.Equal(Json(Reference.Client.State), Json(Candidate.Client.State));
            Assert.Equal(Reference.Changes.ToArray(), Candidate.Changes.ToArray());
            Assert.Equal(Reference.Publications.ToArray(), Candidate.Publications.ToArray());
            Now += TimeSpan.FromMilliseconds(500);
            return Candidate.Frames.ToArray();
        }

        internal void Drain()
        {
            for (var i = 0; i < 256; i++)
            {
                Step();
                if (!Candidate.Server.InFlight) return;
            }
            Assert.Fail("The transfer did not finish in 256 owning steps.");
        }

        public void Dispose() => Both(e => e.Server.ReleasePartitionCache());
    }

    private static (bool Changed, bool NeedFull, string Dirty) WakeState(ServerSession server)
    {
        const BindingFlags flags = BindingFlags.Instance | BindingFlags.NonPublic;
        var type = typeof(ServerSession);
        return ((bool)type.GetField("_changed", flags)!.GetValue(server)!,
            (bool)type.GetField("_needFull", flags)!.GetValue(server)!,
            string.Join(',', ((HashSet<string>)type.GetField("_dirty", flags)!.GetValue(server)!).Order(StringComparer.Ordinal)));
    }

    private static ModValuesWire.Payload Payload(IEnumerable<object> frames)
    {
        var parts = frames.OfType<ModValuesWire.StatePart>().OrderBy(p => p.Part).ToArray();
        Assert.NotEmpty(parts);
        Assert.Equal(parts[0].Parts, parts.Length);
        var bytes = parts.SelectMany(p => Convert.FromBase64String(p.PayloadB64)).ToArray();
        Assert.Equal(parts[0].Sha256, ModValuesWire.Sha(bytes));
        return JsonSerializer.Deserialize<ModValuesWire.Payload>(bytes, ModValuesWire.Options)!;
    }

    private static void Partitions(LedgerTests.Rig r)
    {
        r.Define("fish", "visible", Counter);
        r.Define("fish", "sibling", Counter);
        r.Define("fish", "hidden", Counter with { Sync = ModValueSyncPolicy.None });
        r.Define("fish", "carried", Carried);
        r.Define("other", "value", Counter);
    }

    [Fact]
    public void TheSwitchIsReadOnceAndOnlyKILN_MODVALUES_PARTITIONS_0TurnsTheDefaultOff()
    {
        var env = Environment.GetEnvironmentVariable("KILN_MODVALUES_PARTITIONS")?.Trim();
        var off = env is not null && (env == "0" || env.Equals("false", StringComparison.OrdinalIgnoreCase) || env.Equals("off", StringComparison.OrdinalIgnoreCase));
        Assert.Equal(!off, ServerSession.PartitionCacheDefault);
        var session = new ServerSession(CharacterKey.None, Guid.NewGuid(), DateTime.UtcNow);
        Assert.Equal(ServerSession.PartitionCacheDefault, session.PartitionCacheEnabled);
    }

    [Fact]
    public void KillSwitchParsingAcceptsOperatorSpellingsWithoutDisablingOtherValues()
    {
        var off = typeof(ServerSession).GetMethod("Off", BindingFlags.Static | BindingFlags.NonPublic)!
            .CreateDelegate<Func<string?, bool>>();
        foreach (var value in new string?[] { null, "", "1", "true", "on", "no", "00" }) Assert.False(off(value));
        foreach (var value in new[] { "0", " 0 ", "false", "FaLsE", " off ", "OFF" }) Assert.True(off(value));
    }

    [Fact]
    public void WithTheSwitchOffALedgerPumpIsTheReferenceBuildAndRetainsNothing()
    {
        using var p = new Pair(Partitions, cache: false);
        Assert.False(p.Candidate.Server.PartitionCacheEnabled);
        p.Step();
        p.Change("fish:hidden");
        p.Step();
        p.Both(e => Assert.True(e.Ledger.Change("fish", e.Character, K("fish:visible"), ChangeOp.Add, 3, null, 0).Ok));
        p.Step();
        p.Wake("fish:visible");
        p.Step();
        p.Drain();
        Assert.Equal(default, p.Candidate.Server.PartitionCacheWork); // no cache object, no reads or rows of its own
    }

    [Fact]
    public void FullAndHiddenWriteDeltaAreIdenticalWhileCleanPartitionsSkipSerialization()
    {
        using var p = new Pair(Partitions);
        var full = p.Step();
        Assert.True(Assert.Single(full.OfType<ModValuesWire.StatePart>()).Full);
        Assert.Equal(4, Payload(full).Values.Count);
        var work = p.Candidate.Server.PartitionCacheWork;
        Assert.Equal((3L, 3L, 0L, 4L), (work.Reads, work.Rebuilds, work.Reuses, work.ValueSerializations));
        var before = p.Candidate.Client.State.Snapshot("fish:visible")!;
        p.Change("fish:hidden");
        var delta = p.Step();
        Assert.False(Assert.Single(delta.OfType<ModValuesWire.StatePart>()).Full);
        Assert.Equal(new[] { "fish:sibling", "fish:visible" }, Payload(delta).Values.Select(v => v.Key).ToArray());
        var after = p.Candidate.Client.State.Snapshot("fish:visible")!;
        Assert.Equal(before.Value, after.Value);
        Assert.Equal(before.ValueRevision, after.ValueRevision);
        Assert.True(after.PartitionRevision > before.PartitionRevision);
        var next = p.Candidate.Server.PartitionCacheWork;
        Assert.Equal((3L, 1L, 2L, 2L), (next.Reads - work.Reads, next.Rebuilds - work.Rebuilds,
            next.Reuses - work.Reuses, next.ValueSerializations - work.ValueSerializations));
        Assert.Equal(1, next.Watermarks); // survived send/dirty clearing and ACK
        p.Wake("fish:visible");
        Assert.Empty(p.Step()); // clean wake: identical baseline, no new sequence
        Assert.Equal(2ul, p.Candidate.Server.LastAcked);
        Assert.Equal(next.Rebuilds, p.Candidate.Server.PartitionCacheWork.Rebuilds);
        var idle = p.Candidate.Server.PartitionCacheWork;
        Assert.Empty(p.Step()); // no eligible capture at all when settled
        Assert.Equal(idle, p.Candidate.Server.PartitionCacheWork);
    }

    [Fact]
    public void MovesInvalidateSourceAndDestinationAndRegistryRotationRemainsExplicit()
    {
        using var p = new Pair(Partitions);
        p.Step();
        p.Change("fish:visible", 7);
        p.Step();
        p.Both(e =>
        {
            e.Rig.Defs.Retire("fish");
            e.Rig.Define("fish", "sibling", Counter);
            e.Rig.Define("fish", "carried", Carried);
            e.Rig.Define("fish", "visible", Carried with { Version = 2, AllowPartitionMove = true });
        });
        // Intentionally no Rotate here: exercise a two-partition delta. Production still rotates on registry version.
        var delta = Payload(p.Step());
        Assert.Contains(delta.Values, v => v.Key == "fish:sibling");
        Assert.Contains(delta.Values, v => v.Key == "fish:carried");
        Assert.Single(delta.Values, v => v.Key == "fish:visible");
        Assert.Equal(ModValuePersistence.Carried, p.Candidate.Client.State.Snapshot("fish:visible")!.Persistence);
        Assert.Equal(7, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        p.Both(e =>
        {
            e.Rig.Defs.Retire("fish");
            e.Rig.Define("fish", "sibling", Counter);
            e.Rig.Define("fish", "carried", Carried);
            e.Rig.Define("fish", "visible", Counter with { Version = 3, AllowPartitionMove = true });
            e.Client.OnHello(e.Server.Rotate());
        });
        var full = p.Step();
        Assert.True(Assert.Single(full.OfType<ModValuesWire.StatePart>()).Full);
        Assert.Equal(ModValuePersistence.World, p.Candidate.Client.State.Snapshot("fish:visible")!.Persistence);
        Assert.Equal(7, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
    }

    [Fact]
    public void ExternalEditsWithUnchangedRevisionPreserveMissingHeldCorruptAndTombstoneSemantics()
    {
        using var p = new Pair(Partitions);
        p.Step();
        var original = p.Candidate.Rig.Store.Read(Partition.World, p.Candidate.Character, "fish")!;
        p.Both(e =>
        {
            var record = e.Ledger.Load(Partition.World, e.Character, "fish")!;
            record.Entries.Remove("visible"); // no revision bump, no Ledger.Save, no dirty notification
            e.Rig.Store.Write(Partition.World, e.Character, "fish", JsonSerializer.Serialize(record, Ledger.Json));
        });
        p.Wake("fish:visible"); // like the reference, external edits are observed at the next eligible capture
        var removed = Payload(p.Step());
        Assert.Equal(new[] { "fish:visible" }, removed.Removed);
        Assert.Contains(removed.Definitions, d => d.Key == "fish:visible"); // remove + redefine, not a value-only removal
        Assert.DoesNotContain(removed.Values, v => v.Key == "fish:visible");
        Assert.Contains("fish:visible", p.Candidate.Client.State.Definitions.Keys);
        Assert.DoesNotContain("fish:visible", p.Candidate.Client.State.Values.Keys);
        p.Both(e => e.Rig.Store.Write(Partition.World, e.Character, "fish", "{not-json"));
        p.Wake("fish:sibling");
        var corrupt = Payload(p.Step());
        Assert.Equal(new[] { "fish:sibling", "fish:visible" }, corrupt.Removed);
        Assert.Equal("{not-json", p.Candidate.Rig.Store.Read(Partition.World, p.Candidate.Character, "fish"));
        p.Both(e =>
        {
            var record = JsonSerializer.Deserialize<ValueRecord>(original, Ledger.Json)!;
            record.Entries["sibling"].DefinitionFingerprint = "held";
            e.Rig.Store.Write(Partition.World, e.Character, "fish", JsonSerializer.Serialize(record, Ledger.Json));
        });
        p.Wake("fish:visible");
        p.Step();
        Assert.NotNull(p.Candidate.Client.State.Snapshot("fish:visible"));
        Assert.DoesNotContain("fish:sibling", p.Candidate.Client.State.Definitions.Keys);
        Assert.True(p.Candidate.Server.PartitionCacheWork.Reuses >= 6); // unrelated partitions stayed clean throughout
    }

    [Fact]
    public void MigrationHeldPolicyRemovalAndCarriedEpochOrImportMatchTheReference()
    {
        using var p = new Pair(Partitions);
        p.Step();
        p.Change("fish:carried", 30);
        p.Step();
        p.Both(e =>
        {
            e.Rig.Defs.Retire("fish");
            e.Rig.Define("fish", "visible", Counter with { Scale = 1 }); // same version: held, not silently migrated
            e.Rig.Define("fish", "sibling", Counter with { Sync = ModValueSyncPolicy.None });
            e.Rig.Define("fish", "carried", Carried with { CarryEpoch = 2 });
        });
        p.Wake("fish:visible");
        var held = Payload(p.Step());
        Assert.Contains("fish:visible", held.Removed);
        Assert.Contains("fish:sibling", held.Removed);
        Assert.Equal(0, p.Candidate.Client.State.Snapshot("fish:carried")!.Value);
        p.Both(e =>
        {
            e.Rig.Defs.Retire("fish");
            e.Rig.Define("fish", "visible", Counter with { Scale = 1, Version = 2 });
            e.Rig.Define("fish", "carried", Carried with { CarryEpoch = 2 });
            Assert.Equal(1, e.Ledger.Import(e.Character, [new OfferEntry("fish:carried", 90, ModValueKind.Counter, 0, 1, 2)]).Applied);
        });
        p.Step();
        Assert.Equal(1, p.Candidate.Client.State.Snapshot("fish:visible")!.Scale);
        Assert.Equal(90, p.Candidate.Client.State.Snapshot("fish:carried")!.Value);
    }

    [Fact]
    public void WritesDuringUnacknowledgedFlightLeaveRetryBytesAndAckBaselineImmutable()
    {
        using var p = new Pair(Partitions);
        var first = p.Step(ack: false);
        Assert.Equal(0ul, p.Candidate.Server.LastAcked);
        p.Change("fish:hidden");
        p.Change("fish:visible", 9);
        p.Change("fish:visible", 4);
        p.Both(e =>
        {
            e.Server.OnAck(new ModValuesWire.Ack(e.Server.Nonce, "1", "wrong"));
            e.Server.OnAck(new ModValuesWire.Ack(new string('f', 32), "1", "1"));
        });
        Assert.Equal(0ul, p.Candidate.Server.LastAcked);
        p.Now += ServerSession.AckTimeout;
        var retry = p.Step(ack: false);
        Assert.Equal(first.Select(Json).ToArray(), retry.Select(Json).ToArray());
        Assert.Equal(1, p.Candidate.Client.Commits); // duplicate transfer only ACKs again
        p.Both(e => e.Ack());
        var delta = Payload(p.Step());
        Assert.Contains(delta.Values, v => v.Key == "fish:visible" && v.Raw == "13");
        Assert.Contains(delta.Values, v => v.Key == "fish:sibling");
        Assert.Equal(2ul, p.Candidate.Server.LastAcked);
        Assert.Equal(13, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        p.Both(e => e.Server.OnAck(new ModValuesWire.Ack(e.Server.Nonce, "1", "1")));
        Assert.Equal(2ul, p.Candidate.Server.LastAcked); // late/duplicate ACK never promotes the wrong flight
    }

    private static void Many(LedgerTests.Rig r)
    {
        for (var i = 0; i < 100; i++)
            r.Define("bulk", $"v{i:d3}", Counter with { Label = new UiText(new string('x', 100)) });
    }

    [Fact]
    public void EarlyAckFeatureToggleAndOldFullAfterNewHelloKeepMultipartParity()
    {
        using var p = new Pair(Many);
        var first = p.Step(ack: false);
        var part = Assert.Single(first.OfType<ModValuesWire.StatePart>());
        Assert.True(part.Parts > 1);
        p.Both(e => e.Server.OnAck(new ModValuesWire.Ack(e.Server.Nonce, "1", "1")));
        Assert.Equal(0ul, p.Candidate.Server.LastAcked); // not fully transmitted
        p.Change("bulk:v000", 8);
        p.Candidate.Server.PartitionCacheEnabled = false;
        p.Step(ack: false);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.RetainedBytes);
        p.Candidate.Server.PartitionCacheEnabled = true;
        for (var i = 0; i < 100 && p.Candidate.Client.State.Seq == 0; i++) p.Step(ack: false);
        Assert.Equal(1ul, p.Candidate.Client.State.Seq);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.Rebuilds); // no capture while flight remained unacknowledged
        p.Both(e => e.Ack());
        p.Drain();
        Assert.Equal(8, p.Candidate.Client.State.Snapshot("bulk:v000")!.Value);
        p.Both(e =>
        {
            e.Client.OnHello(e.Server.Rotate());
            e.Client.OnPart(part); // old nonce, after new Hello
        });
        Assert.Empty(p.Candidate.Client.State.Values);
        p.Drain();
        Assert.Equal(8, p.Candidate.Client.State.Snapshot("bulk:v000")!.Value);
    }

    [Fact]
    public void LostAcksAndResyncRetainReleasedPacingAndEventuallyMakeProgress()
    {
        using var p = new Pair(Partitions);
        var first = p.Step(deliver: false);
        for (var i = 0; i < ServerSession.MaxRetries; i++)
        {
            p.Now += ServerSession.AckTimeout;
            Assert.Equal(first.Select(Json).ToArray(), p.Step(deliver: false).Select(Json).ToArray());
        }
        p.Now += ServerSession.AckTimeout;
        Assert.Empty(p.Step(deliver: false));
        Assert.False(p.Candidate.Server.InFlight);
        p.Change("fish:visible", 5);
        p.Now += ServerSession.RetryFullAfter;
        var full = p.Step();
        Assert.True(Assert.Single(full.OfType<ModValuesWire.StatePart>()).Full);
        Assert.Equal(5, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        p.Both(e => e.Server.OnResync(new ModValuesWire.Resync(e.Server.Nonce, "0", "test")));
        Assert.True(Assert.Single(p.Step().OfType<ModValuesWire.StatePart>()).Full);
        p.Both(e => e.Server.OnResync(new ModValuesWire.Resync(e.Server.Nonce, "0", "flood")));
        Assert.Empty(p.Step()); // same resync rate limit, no implicit reliability change
    }

    [Fact]
    public void DirtyOverflowUnknownInvalidationAndWatermarkOverflowFallBackThenRecover()
    {
        using var p = new Pair(Partitions);
        p.Step();
        for (var i = 0; i < ServerSession.DirtyLimit + 1; i++) p.Wake($"unknown:k{i}");
        Assert.True(Assert.Single(p.Step().OfType<ModValuesWire.StatePart>()).Full);
        Assert.Equal(1, p.Candidate.Server.PartitionCacheWork.Fallbacks);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.RetainedBytes);
        p.Change("fish:visible");
        p.Step();
        Assert.True(p.Candidate.Server.PartitionCacheWork.RetainedBytes > 0);
        p.Wake("not a qualified key");
        Assert.Empty(p.Step());
        Assert.Equal(2, p.Candidate.Server.PartitionCacheWork.Fallbacks);
        // More canonical associations than the bounded journal can represent, including writes hidden from the wire.
        p.Both(e =>
        {
            for (var i = 0; i < ServerSession.DirtyLimit + 1; i++)
                e.Rig.Define($"hidden{i}", "value", Counter with { Sync = ModValueSyncPolicy.None });
        });
        p.Step();
        Assert.Equal(3, p.Candidate.Server.PartitionCacheWork.Fallbacks);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.Watermarks);
        p.Change("fish:visible");
        p.Step();
        Assert.Equal(2, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(1)]
    public void ExhaustedCacheBudgetFallsBackSynchronouslyAndRecoversWithoutLosingWrites(int limit)
    {
        using var p = new Pair(Partitions);
        p.Candidate.Server.PartitionCacheByteLimit = limit;
        p.Step();
        p.Change("fish:visible", 6);
        p.Step();
        Assert.Equal(2ul, p.Candidate.Server.LastAcked);
        Assert.Equal(6, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        Assert.Equal(2, p.Candidate.Server.PartitionCacheWork.Fallbacks);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.RetainedBytes);
        p.Candidate.Server.PartitionCacheByteLimit = 4 * 1024 * 1024;
        p.Change("fish:visible");
        p.Step();
        Assert.True(p.Candidate.Server.PartitionCacheWork.RetainedBytes > 0);
        Assert.Equal(7, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
    }

    [Fact]
    public void SnapshotTooLargeRecoversAtReleasedRetryDeadlineWithoutTruncation()
    {
        using var p = new Pair(r =>
        {
            for (var owner = 0; owner < 9; owner++)
                for (var i = 0; i < 128; i++) r.Define($"pack{owner}", $"v{i:d3}", Counter);
        });
        Assert.IsType<ModValuesWire.Hello>(Assert.Single(p.Step()));
        Assert.True(p.Candidate.Server.TooLarge);
        p.Both(e => e.Rig.Defs.Retire("pack8"));
        p.Wake("pack8:v000");
        Assert.Empty(p.Step());
        p.Now += ServerSession.RetryFullAfter;
        var recovery = p.Step();
        Assert.Contains(recovery, m => m is ModValuesWire.Hello { Status: ModValuesWire.Ready });
        p.Drain();
        Assert.False(p.Candidate.Server.TooLarge);
        Assert.Equal(1024, p.Candidate.Client.State.Values.Count);
    }

    [Fact]
    public void TeardownAndLedgerReplacementEvictOnlyCacheAndUnsubscribeBeforeClientContinues()
    {
        using var p = new Pair(Partitions);
        p.Step(ack: false);
        Assert.True(p.Candidate.Server.PartitionCacheWork.RetainedBytes > 0);
        var client = p.Candidate.Client.State;
        p.Both(e => e.Server.ReleasePartitionCache()); // departure, same-Guid world reload, or hosted-server stop
        Assert.Same(client, p.Candidate.Client.State);
        Assert.True(p.Candidate.Server.InFlight);
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.RetainedBytes);
        Assert.Null(typeof(Ledger).GetField("CanonicalSaved", BindingFlags.Instance | BindingFlags.NonPublic)!.GetValue(p.Candidate.Ledger));
        p.Change("fish:visible", 2); // while evicted and the old flight remains unacknowledged
        p.Both(e => e.Ack());
        p.Step();
        Assert.Equal(2, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        p.Both(e =>
        {
            e.Ledger = new Ledger(e.Rig.Defs, e.Rig.Store, _ => true, e.Rig.Events);
            e.Ledger.Dirty += (_, key) => e.Server.MarkDirty(key.ToString());
        });
        p.Change("fish:visible", 3);
        p.Step();
        Assert.Equal(5, p.Candidate.Client.State.Snapshot("fish:visible")!.Value);
        Assert.Null(typeof(Ledger).GetField("CanonicalSaved", BindingFlags.Instance | BindingFlags.NonPublic)!.GetValue(p.Candidate.Rig.Ledger));
        var retained = p.Candidate.Server.PartitionCacheWork.RetainedBytes;
        Assert.True(retained > 0);
        // Wrong world is never used as a cache scope. As in production, the association is replaced by its caller.
        p.Both(e => e.Rig.Store.World = Guid.NewGuid());
        p.Step(); // settled Pump does not capture, so world/nonce bytes do not change here
        Assert.Equal(0, p.Candidate.Server.PartitionCacheWork.RetainedBytes);
    }

    private static long ProcessCacheBytes() => (long)typeof(ServerSession)
        .GetNestedType("CanonicalPartitions", BindingFlags.NonPublic)!
        .GetField("_processBytes", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;

    [Fact]
    public void ProcessBudgetExhaustionFallsBackAndEvictionAllowsTheNextFullToCacheAgain()
    {
        var before = ProcessCacheBytes();
        var rig = new LedgerTests.Rig();
        for (var i = 0; i < 100; i++)
            rig.Define("bulk", $"v{i:d3}", Counter with { Label = new UiText(new string('x', 950)) });
        var character = rig.Join(1);
        var now = new DateTime(2026, 11, 20, 12, 0, 0, DateTimeKind.Utc);
        var sessions = new List<ServerSession>();
        var frames = new List<object>();
        try
        {
            ServerSession? exhausted = null;
            for (var i = 0; i < 128 && exhausted is null; i++)
            {
                var server = new ServerSession(character, rig.Store.World, now) { PartitionCacheEnabled = true };
                sessions.Add(server);
                frames.Clear();
                server.PumpLedger(now, rig.Ledger, frames.Add);
                Assert.NotEmpty(frames.OfType<ModValuesWire.StatePart>()); // progress even when no cache lease fits
                if (server.PartitionCacheWork.Fallbacks > 0) exhausted = server;
            }
            Assert.NotNull(exhausted);
            Assert.Equal(0, exhausted!.PartitionCacheWork.RetainedBytes);
            Assert.True(ProcessCacheBytes() <= 16 * 1024 * 1024);
            var digest = frames.OfType<ModValuesWire.StatePart>().First().Sha256;
            sessions[0].ReleasePartitionCache();
            exhausted.OnResync(new ModValuesWire.Resync(exhausted.Nonce, "0", "retry after eviction"));
            frames.Clear();
            exhausted.PumpLedger(now + TimeSpan.FromSeconds(1), rig.Ledger, frames.Add);
            Assert.True(exhausted.PartitionCacheWork.RetainedBytes > 0);
            Assert.Equal(digest, frames.OfType<ModValuesWire.StatePart>().First().Sha256);
        }
        finally
        {
            foreach (var server in sessions) server.ReleasePartitionCache();
        }
        Assert.Equal(before, ProcessCacheBytes());
    }

    private sealed class FailingStore : IValueStore
    {
        internal readonly MemoryValueStore Inner = new();
        internal bool Fail;
        public Guid World => Inner.World;
        public string? Read(Partition p, CharacterKey c, string owner) => Inner.Read(p, c, owner);
        public void Write(Partition p, CharacterKey c, string owner, string json)
        {
            if (Fail) throw new IOException("fixture refused the canonical save");
            Inner.Write(p, c, owner, json);
        }
        public IReadOnlyList<(CharacterKey Character, string Owner)> Find(Partition p) => Inner.Find(p);
    }

    private sealed class CallbackEvents : IValueEvents
    {
        internal Action? OnChanged;
        public void Changed(ModValueChangedEvent e) => OnChanged?.Invoke();
        public void Imported(ModValueImportedEvent e) { }
        public string? Importing(ModValueImportingEvent e) => null;
    }

    [Fact]
    public void OnlySuccessfulCanonicalSavesInvalidateAndTheyDoSoBeforeOutwardNotifications()
    {
        var rig = new LedgerTests.Rig();
        rig.Define("fish", "visible", Counter);
        var character = rig.Join(1);
        var store = new FailingStore();
        var events = new CallbackEvents();
        var ledger = new Ledger(rig.Defs, store, _ => true, events);
        ledger.Touch(character);
        var now = new DateTime(2026, 11, 20, 12, 0, 0, DateTimeKind.Utc);
        var server = new ServerSession(character, store.World, now) { PartitionCacheEnabled = true };
        try
        {
            server.PumpLedger(now, ledger, _ => { });
            var work = server.PartitionCacheWork;
            events.OnChanged = () => Assert.Equal(1, server.PartitionCacheWork.Watermarks);
            ledger.Dirty += (_, _) => Assert.Equal(1, server.PartitionCacheWork.Watermarks);
            store.Fail = true;
            var error = Assert.Throws<IOException>(() => ledger.Change("fish", character, K("fish:visible"), ChangeOp.Add, 1, null, 0));
            Assert.Equal("fixture refused the canonical save", error.Message);
            Assert.Equal(work, server.PartitionCacheWork);
            store.Fail = false;
            Assert.True(ledger.Change("fish", character, K("fish:visible"), ChangeOp.Add, 0, null, 0).Ok);
            Assert.Equal(work, server.PartitionCacheWork); // no-op has no canonical save either
            Assert.True(ledger.Change("fish", character, K("fish:visible"), ChangeOp.Add, 1, null, 0).Ok);
            Assert.Equal(1, server.PartitionCacheWork.Watermarks);
        }
        finally { server.ReleasePartitionCache(); }
    }
}
