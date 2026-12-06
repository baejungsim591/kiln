// SPDX-License-Identifier: MIT
// The stats stream's reducers (chapter 05b section 4.4) with a fake clock and a fake transport: parts, digests,
// atomic publication, deltas, removals, overflow, nonces, retries, the carry offer, and the client's read policy.
using System.Text;
using System.Text.Json;
using Kiln;
using Xunit;

namespace ModValuesTests;

public sealed class StreamTests
{
    private sealed class Events : ISyncedEvents
    {
        public readonly List<ModValueSyncedEvent> Synced = [];
        public readonly List<ModValuesSnapshotPublishedEvent> Published = [];
        void ISyncedEvents.Synced(ModValueSyncedEvent e) => Synced.Add(e);
        void ISyncedEvents.Published(ModValuesSnapshotPublishedEvent e) => Published.Add(e);
    }

    private sealed class Pair
    {
        public DateTime Now = new(2026, 11, 20, 12, 0, 0, DateTimeKind.Utc);
        public readonly LedgerTests.Rig Rig = new();
        public readonly CharacterKey A;
        public readonly ServerSession Server;
        public readonly ClientStream Client;
        public readonly Events Ev = new();
        public readonly List<object> ToClient = [], ToServer = [];
        public bool AutoDeliver = true;

        public Pair(Action<LedgerTests.Rig> define)
        {
            define(Rig);
            A = Rig.Join(1);
            Rig.Ledger.Dirty += (c, k) => Server?.MarkDirty(k.ToString());
            Server = new ServerSession(A, Rig.Store.World, Now);
            Client = new ClientStream(() => Now, m => ToServer.Add(m), Ev);
            Client.OnHello(Server.Hello());
        }

        public void Pump(int steps = 1)
        {
            for (var i = 0; i < steps; i++)
            {
                Server.Pump(Now, () => Rig.Ledger.Visible(A), m => ToClient.Add(m));
                if (AutoDeliver) Deliver();
                Now += TimeSpan.FromMilliseconds(500);
            }
        }

        public void Deliver()
        {
            foreach (var m in ToClient.ToArray())
            {
                ToClient.Remove(m);
                switch (m)
                {
                    case ModValuesWire.Hello h: Client.OnHello(h); break;
                    case ModValuesWire.StatePart p: Client.OnPart(p); break;
                }
            }
            foreach (var m in ToServer.ToArray())
            {
                ToServer.Remove(m);
                switch (m)
                {
                    case ModValuesWire.Ack a: Server.OnAck(a); break;
                    case ModValuesWire.Resync r: Server.OnResync(r); break;
                }
            }
        }

        public long Raw(string key) => Client.State.Snapshot(key)?.Value ?? -1;
    }

    private static readonly ModValueOptions Coins = new(ModValueKind.Currency, "Coins");
    private static ModValueKey K(string s) => ModValueKey.TryParse(s, out var k) ? k : throw new ArgumentException(s);

    private static ModValuesWire.Payload Payload(ModValuesWire.StatePart part)
    {
        Assert.Equal(1, part.Parts);
        return JsonSerializer.Deserialize<ModValuesWire.Payload>(Convert.FromBase64String(part.PayloadB64), ModValuesWire.Options)!;
    }

    private static void Many(LedgerTests.Rig r)
    {
        for (var i = 0; i < 100; i++)
            r.Define("bulk", $"v{i:d3}", new ModValueOptions(ModValueKind.Counter, UiText.Of(("en", "A rather long label to make the state big " + i), ("de", "Eine ziemlich lange Beschriftung " + i)),
                Initial: 9007199254740993, Sync: ModValueSyncPolicy.Readers, ReadPolicy: ModValueReadPolicy.Public));
    }

    [Fact]
    public void OwnerGetsAFullStreamFirstAndExactValues()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins));
        p.Pump();
        Assert.Equal(1ul, p.Client.State.Seq);
        Assert.Equal(0, p.Raw("fish:coins"));
        Assert.Single(p.Ev.Published, e => e.Full && e.Sequence == 1);
        p.Rig.Ledger.Change("fish", p.A, K("fish:coins"), ChangeOp.Add, 11, null, 0);
        p.Pump();
        Assert.Equal(11, p.Raw("fish:coins"));
        Assert.Equal(2ul, p.Client.State.Seq);
        Assert.Contains(p.Ev.Synced, e => e.After?.Value == 11 && e.Before?.Value == 0);
    }

    [Theory]
    [InlineData(ModValuePersistence.World)]
    [InlineData(ModValuePersistence.Carried)]
    public void AHiddenKeyWriteResendsTheVisibleSiblingsPartitionRevision(ModValuePersistence persistence)
    {
        var options = new ModValueOptions(ModValueKind.Counter, "Progress", Initial: 3,
            Persistence: persistence, TrustClientImports: persistence == ModValuePersistence.Carried);
        var otherPartition = persistence == ModValuePersistence.World ? ModValuePersistence.Carried : ModValuePersistence.World;
        var p = new Pair(r =>
        {
            r.Define("fish", "visible", options);
            r.Define("fish", "hidden", options with { Sync = ModValueSyncPolicy.None });
            r.Define("fish", "separate", options with { Persistence = otherPartition, TrustClientImports = otherPartition == ModValuePersistence.Carried });
            r.Define("hunt", "visible", options);
        });
        p.Pump();
        var before = p.Client.State.Snapshot("fish:visible")!;
        var separate = p.Client.State.Snapshot("fish:separate");
        var otherOwner = p.Client.State.Snapshot("hunt:visible");
        Assert.DoesNotContain("fish:hidden", p.Client.State.Definitions.Keys);
        p.Ev.Synced.Clear();
        p.Rig.Dirty.Clear();
        Assert.True(p.Rig.Ledger.Change("fish", p.A, K("fish:hidden"), ChangeOp.Add, 11, null, 0).Ok);
        Assert.Equal((p.A, K("fish:hidden")), Assert.Single(p.Rig.Dirty));
        p.AutoDeliver = false;
        p.Pump();

        var part = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.Equal((false, "2", "1"), (part.Full, part.Seq, part.BaseSeq));
        var delta = Payload(part);
        Assert.Empty(delta.Definitions);
        Assert.Empty(delta.Removed);
        var value = Assert.Single(delta.Values);
        Assert.Equal(("fish:visible", "3", ModValuesWire.U64(before.ValueRevision), ModValuesWire.U64(before.PartitionRevision + 1)),
            (value.Key, value.Raw, value.ValueRevision, value.PartitionRevision));
        p.Deliver();
        var after = p.Client.State.Snapshot("fish:visible");
        Assert.Equal(before with { PartitionRevision = before.PartitionRevision + 1 }, after);
        Assert.Equal(separate, p.Client.State.Snapshot("fish:separate"));
        Assert.Equal(otherOwner, p.Client.State.Snapshot("hunt:visible"));
        Assert.DoesNotContain("fish:hidden", p.Client.State.Definitions.Keys);
        Assert.DoesNotContain("fish:hidden", p.Client.State.Values.Keys);
        var synced = Assert.Single(p.Ev.Synced);
        Assert.Equal(K("fish:visible"), synced.Key);
        Assert.Equal(before, synced.Before);
        Assert.Equal(after, synced.After);
    }

    [Theory]
    [InlineData(ModValuePersistence.World)]
    [InlineData(ModValuePersistence.Carried)]
    public void APartitionMoveResendsSiblingsFromBothTheOldAndNewPartition(ModValuePersistence from)
    {
        var world = new ModValueOptions(ModValueKind.Counter, "World", Initial: 3);
        var carried = new ModValueOptions(ModValueKind.Counter, "Carried", Initial: 7,
            Persistence: ModValuePersistence.Carried, TrustClientImports: true);
        var moving = new ModValueOptions(ModValueKind.Counter, "P", Persistence: from, TrustClientImports: from == ModValuePersistence.Carried);
        var to = from == ModValuePersistence.World ? ModValuePersistence.Carried : ModValuePersistence.World;
        var p = new Pair(r =>
        {
            r.Define("fish", "world", world);
            r.Define("fish", "carried", carried);
            r.Define("fish", "p", moving);
            r.Define("hunt", "other", world);
        });
        Assert.True(p.Rig.Ledger.Change("fish", p.A, K("fish:p"), ChangeOp.Add, 40, null, 0).Ok);
        p.Pump();
        var worldBefore = p.Client.State.Snapshot("fish:world")!;
        var carriedBefore = p.Client.State.Snapshot("fish:carried")!;
        var movedBefore = p.Client.State.Snapshot("fish:p")!;
        var otherOwner = p.Client.State.Snapshot("hunt:other");
        p.Ev.Synced.Clear();
        p.Rig.Defs.Retire("fish");
        p.Rig.Define("fish", "world", world);
        p.Rig.Define("fish", "carried", carried);
        p.Rig.Define("fish", "p", moving with
        {
            Persistence = to, TrustClientImports = to == ModValuePersistence.Carried, Version = 2, AllowPartitionMove = true,
        });
        p.AutoDeliver = false;
        p.Pump();  // exercise the session's delta comparison without rotating away its acknowledged baseline

        var part = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.Equal((false, "2", "1"), (part.Full, part.Seq, part.BaseSeq));
        var delta = Payload(part);
        Assert.Equal(["fish:carried", "fish:p", "fish:world"], delta.Values.Select(v => v.Key).ToArray());
        var definition = Assert.Single(delta.Definitions);
        Assert.Equal(("fish:p", (uint)to, 2u), (definition.Key, definition.Persistence, definition.Version));
        Assert.Empty(delta.Removed);
        p.Deliver();
        Assert.Equal(worldBefore with { PartitionRevision = worldBefore.PartitionRevision + 1 }, p.Client.State.Snapshot("fish:world"));
        Assert.Equal(carriedBefore with { PartitionRevision = carriedBefore.PartitionRevision + 1 }, p.Client.State.Snapshot("fish:carried"));
        var destinationBefore = to == ModValuePersistence.World ? worldBefore : carriedBefore;
        Assert.Equal(movedBefore with
        {
            Persistence = to, DefinitionVersion = 2, ValueRevision = movedBefore.ValueRevision + 1,
            PartitionRevision = destinationBefore.PartitionRevision + 1,
        }, p.Client.State.Snapshot("fish:p"));
        Assert.Equal(otherOwner, p.Client.State.Snapshot("hunt:other"));
        Assert.Equal(["fish:carried", "fish:p", "fish:world"], p.Ev.Synced.Select(e => e.Key.ToString()).ToArray());
    }

    [Fact]
    public void StateOverSixteenKiBTravelsInPartsUnderTheMessageLimit()
    {
        var p = new Pair(Many) { AutoDeliver = false };
        p.Server.Pump(p.Now, () => p.Rig.Ledger.Visible(p.A), m => p.ToClient.Add(m));
        for (var i = 0; i < 40 && p.Server.InFlight && p.ToClient.Count(m => m is ModValuesWire.StatePart) < ((ModValuesWire.StatePart)p.ToClient[0]).Parts; i++)
        {
            p.Now += TimeSpan.FromSeconds(1);
            p.Server.Pump(p.Now, () => p.Rig.Ledger.Visible(p.A), m => p.ToClient.Add(m));
        }
        var parts = p.ToClient.OfType<ModValuesWire.StatePart>().ToList();
        Assert.True(parts.Count > 2, $"{parts.Count} parts");
        Assert.True(parts[0].TotalBytes > 16 * 1024);
        foreach (var part in parts) Assert.True(JsonSerializer.SerializeToUtf8Bytes(part, ModValuesWire.Options).Length <= ModValuesWire.MaxMessageBytes);
        // reversed: nothing is published before the last part, then all at once
        foreach (var part in Enumerable.Reverse(parts).SkipLast(1))
        {
            p.Client.OnPart(part);
            Assert.Empty(p.Client.State.Values);
        }
        p.Client.OnPart(parts[0]);
        Assert.Equal(100, p.Client.State.Values.Count);
        Assert.Equal(9007199254740993, p.Raw("bulk:v042"));
        Assert.Single(p.Ev.Published, e => e.Sequence == 1);
    }

    [Fact]
    public void DuplicatePartsAreIgnoredConflictingOnesResync()
    {
        var p = new Pair(Many) { AutoDeliver = false };
        for (var i = 0; i < 20; i++)
        {
            p.Server.Pump(p.Now, () => p.Rig.Ledger.Visible(p.A), m => p.ToClient.Add(m));
            p.Now += TimeSpan.FromSeconds(1);
        }
        var all = p.ToClient.OfType<ModValuesWire.StatePart>().ToList();
        var parts = all.Take(all[0].Parts).ToList();  // the first round (the server retried the unacknowledged transfer)
        p.Client.OnPart(parts[0]);
        p.Client.OnPart(parts[0]);
        Assert.Empty(p.ToServer);
        p.Client.OnPart(parts[0] with { PayloadB64 = Convert.ToBase64String(Encoding.UTF8.GetBytes("wrong")) });
        Assert.IsType<ModValuesWire.Resync>(Assert.Single(p.ToServer));
        foreach (var part in parts.Skip(1)) p.Client.OnPart(part);
        Assert.Empty(p.Client.State.Values);  // the assembly was dropped: never half a state
    }

    [Fact]
    public void ADeltaOnAnotherBaseIsNeverPublished()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins));
        p.Pump();
        var s = p.Client.State;
        var doc = JsonSerializer.SerializeToUtf8Bytes(new ModValuesWire.Payload { Values = [new ModValuesWire.Value { Key = "fish:coins", Raw = "999" }] }, ModValuesWire.Options);
        p.Client.OnPart(new ModValuesWire.StatePart(s.Nonce!, "5", "5", "4", false, 0, 1, doc.Length, ModValuesWire.Sha(doc), Convert.ToBase64String(doc)));
        Assert.Equal(0, p.Raw("fish:coins"));
        Assert.IsType<ModValuesWire.Resync>(Assert.Single(p.ToServer));
    }

    [Fact]
    public void AnotherNonceIsDroppedAndANewHelloClearsTheCopy()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins));
        p.Pump();
        var doc = JsonSerializer.SerializeToUtf8Bytes(new ModValuesWire.Payload(), ModValuesWire.Options);
        p.Client.OnPart(new ModValuesWire.StatePart(new string('b', 32), "1", "1", "0", true, 0, 1, doc.Length, ModValuesWire.Sha(doc), Convert.ToBase64String(doc)));
        Assert.Equal(0, p.Raw("fish:coins"));
        Assert.Empty(p.ToServer);
        p.Client.OnHello(p.Server.Rotate());
        Assert.Empty(p.Client.State.Values);  // cleared before the next frame can show it
        p.Pump();
        Assert.Equal(0, p.Raw("fish:coins"));
    }

    [Fact]
    public void RemovalAndRetiredDefinitions()
    {
        var p = new Pair(r => { r.Define("fish", "coins", Coins); r.Define("fish", "tokens", Coins); });
        p.Pump();
        Assert.Equal(2, p.Client.State.Values.Count);
        p.Rig.Defs.Retire("fish");
        p.Rig.Define("fish", "coins", Coins);
        p.Server.MarkDirty("fish:tokens");
        p.Pump();
        Assert.Equal(["fish:coins"], p.Client.State.Values.Keys);
        Assert.Contains(p.Ev.Synced, e => e.Key.Id == "tokens" && e.After is null);
    }

    [Fact]
    public void DirtyOverflowMakesTheNextTransferFull()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins));
        p.Pump();
        for (var i = 0; i < ServerSession.DirtyLimit + 5; i++) p.Server.MarkDirty($"x:k{i}");
        p.AutoDeliver = false;
        p.Pump();
        Assert.True(Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient)).Full);
    }

    [Fact]
    public void LostAcksRetryTwiceThenAFullAfterTenSeconds()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins)) { AutoDeliver = false };
        p.Pump();
        Assert.Single(p.ToClient);
        p.ToClient.Clear();
        for (var i = 0; i < 2; i++)
        {
            p.Now += ServerSession.AckTimeout;
            p.Pump();
            var again = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
            Assert.Equal("1", again.Seq);  // the same transfer, sequence and digest
            p.ToClient.Clear();
        }
        p.Now += ServerSession.AckTimeout;
        p.Pump();
        Assert.Empty(p.ToClient);  // given up
        Assert.False(p.Server.InFlight);
        p.Now += ServerSession.RetryFullAfter;
        p.Pump();
        var full = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.True(full.Full);
        Assert.Equal("2", full.Seq);
    }

    [Fact]
    public void AWithheldAckRetriesIdenticalBytesAndALaterMutationFollowsAsADelta()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins)) { AutoDeliver = false };
        p.Pump();
        var first = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.Equal((true, "1", "0"), (first.Full, first.Seq, first.BaseSeq));
        p.ToClient.Clear();
        p.Client.OnPart(first);  // apply the full, but retain its ACK on the fake transport
        var before = p.Client.State.Snapshot("fish:coins")!;
        Assert.Equal(0L, before.Value);
        var ack = Assert.IsType<ModValuesWire.Ack>(Assert.Single(p.ToServer));
        Assert.Equal(("1", "1"), (ack.Seq, ack.Transfer));
        Assert.Equal(0ul, p.Server.LastAcked);
        Assert.True(p.Server.InFlight);
        var commits = p.Client.Commits;
        var synced = p.Ev.Synced.Count;
        var published = p.Ev.Published.Count;

        Assert.True(p.Rig.Ledger.Change("fish", p.A, K("fish:coins"), ChangeOp.Add, 11, null, 0).Ok);
        p.Pump();
        Assert.Empty(p.ToClient);  // dirty state cannot replace the unacknowledged flight
        Assert.Equal(before, p.Client.State.Snapshot("fish:coins"));
        p.Now += ServerSession.AckTimeout;
        p.Pump();
        var retry = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.Equal(JsonSerializer.SerializeToUtf8Bytes(first, ModValuesWire.Options),
            JsonSerializer.SerializeToUtf8Bytes(retry, ModValuesWire.Options));
        Assert.Equal(0ul, p.Server.LastAcked);
        p.ToClient.Clear();
        p.Client.OnPart(retry);
        Assert.Equal(2, p.ToServer.Count);
        Assert.All(p.ToServer, m => Assert.Equal(ack, Assert.IsType<ModValuesWire.Ack>(m)));
        Assert.Equal(commits, p.Client.Commits);
        Assert.Equal(synced, p.Ev.Synced.Count);
        Assert.Equal(published, p.Ev.Published.Count);
        Assert.Equal(before, p.Client.State.Snapshot("fish:coins"));

        p.Deliver();  // only now may the captured full become the server's acknowledged baseline
        Assert.Equal(1ul, p.Server.LastAcked);
        Assert.False(p.Server.InFlight);
        p.Pump();
        var next = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        Assert.Equal((false, "2", "1"), (next.Full, next.Seq, next.BaseSeq));
        var delta = Payload(next);
        Assert.Empty(delta.Definitions);
        Assert.Empty(delta.Removed);
        var value = Assert.Single(delta.Values);
        Assert.Equal(("fish:coins", "11", ModValuesWire.U64(before.ValueRevision + 1), ModValuesWire.U64(before.PartitionRevision + 1)),
            (value.Key, value.Raw, value.ValueRevision, value.PartitionRevision));
        p.Deliver();
        Assert.Equal(2ul, p.Server.LastAcked);
        Assert.False(p.Server.InFlight);
        Assert.Equal(11, p.Raw("fish:coins"));
        Assert.Equal(commits + 1, p.Client.Commits);
        Assert.Equal(synced + 1, p.Ev.Synced.Count);
        Assert.Equal(published + 1, p.Ev.Published.Count);
        Assert.Equal(before, p.Ev.Synced[^1].Before);
        Assert.Equal(p.Client.State.Snapshot("fish:coins"), p.Ev.Synced[^1].After);
        p.Pump();
        Assert.Empty(p.ToClient);
    }

    [Fact]
    public void ADuplicateTransferIsAcknowledgedAgainWithoutReapplying()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins)) { AutoDeliver = false };
        p.Pump();
        var part = Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient));
        p.Client.OnPart(part);
        p.Client.OnPart(part);
        Assert.Equal(2, p.ToServer.OfType<ModValuesWire.Ack>().Count());
        Assert.Equal(1, p.Client.Commits);
        Assert.Single(p.Ev.Published, e => e.Sequence == 1);
    }

    [Fact]
    public void ClientReadPolicy()
    {
        var p = new Pair(r =>
        {
            r.Define("fish", "own", Coins);
            r.Define("fish", "pub", Coins with { Sync = ModValueSyncPolicy.Readers, ReadPolicy = ModValueReadPolicy.Public });
            r.Define("fish", "ownermod", Coins with { Sync = ModValueSyncPolicy.OwnerMod, ReadPolicy = ModValueReadPolicy.Public });
            r.Define("fish", "list", Coins with { Sync = ModValueSyncPolicy.Readers, ReadPolicy = ModValueReadPolicy.AllowList, ReadMods = ["friend"] });
            r.Define("fish", "secret", Coins with { Sync = ModValueSyncPolicy.None });
        });
        p.Pump();
        var s = p.Client.State;
        Assert.True(ModValuesClient.Read(s, "fish", K("fish:own")).Ok);
        Assert.Equal(ModValueReasons.AccessDenied, ModValuesClient.Read(s, "other", K("fish:own")).Reason);
        Assert.True(ModValuesClient.Read(s, "other", K("fish:pub")).Ok);
        Assert.True(ModValuesClient.Read(s, null, K("fish:pub")).Ok);
        Assert.Equal(ModValueReasons.AccessDenied, ModValuesClient.Read(s, "other", K("fish:ownermod")).Reason);
        Assert.True(ModValuesClient.Read(s, "friend", K("fish:list")).Ok);
        Assert.Equal(ModValueReasons.AccessDenied, ModValuesClient.Read(s, "other", K("fish:list")).Reason);
        Assert.Equal(ModValueReasons.NotSynced, ModValuesClient.Read(s, "fish", K("fish:secret")).Reason);
        p.Client.Clear();
        Assert.Equal(ModValueReasons.NotSynced, ModValuesClient.Read(p.Client.State, "fish", K("fish:own")).Reason);
    }

    [Fact]
    public void ASecondDifferentOfferIsRefusedARepeatGetsTheCachedResult()
    {
        var p = new Pair(r => r.Define("fish", "cx", new ModValueOptions(ModValueKind.Experience, "XP", Thresholds: [0, 10], Persistence: ModValuePersistence.Carried, TrustClientImports: true)));
        p.Pump();
        var proj = "{\"schema\":1,\"partitionRevision\":\"3\",\"entries\":{\"cx\":{\"raw\":\"40\",\"valueRevision\":\"3\",\"definitionVersion\":1,\"kind\":\"experience\",\"scale\":0,\"carryEpoch\":1}}}";
        var parts = p.Client.Offer(3, new Dictionary<string, string> { ["fish"] = proj });
        var part = Assert.Single(parts);
        Assert.Empty(p.Client.Offer(3, new Dictionary<string, string> { ["fish"] = proj }));  // once per nonce
        var sent = new List<object>();
        var doc = p.Server.OnOfferPart(part, p.Now, sent.Add);
        Assert.NotNull(doc);
        var result = p.Server.OfferDone(part.Transfer, part.Sha256, p.Rig.Ledger.Import(p.A, ServerSession.ParseOffer(doc!)!));
        Assert.Equal((true, 1), (result.Ok, result.Applied));
        Assert.Equal(40, p.Rig.Ledger.Read("fish", p.A, K("fish:cx")).Value!.Value);
        Assert.Null(p.Server.OnOfferPart(part, p.Now, sent.Add));
        Assert.Same(result, Assert.Single(sent));  // the cached summary, not a second merge
        Assert.Null(p.Server.OnOfferPart(part with { Transfer = "2", Sha256 = new string('0', 64) }, p.Now, sent.Add));
        var refused = Assert.IsType<ModValuesWire.CarryResult>(sent[^1]);
        Assert.False(refused.Ok);
        Assert.Equal(40, p.Rig.Ledger.Read("fish", p.A, K("fish:cx")).Value!.Value);
        p.Pump(2);
        Assert.Equal(40, p.Raw("fish:cx"));  // the applied offer forced a new full
    }

    [Fact]
    public void WireNumbersAreCanonicalStrings()
    {
        Assert.True(ModValuesWire.TryU64("18446744073709551615", out var max) && max == ulong.MaxValue);
        Assert.False(ModValuesWire.TryU64("01", out _));
        Assert.False(ModValuesWire.TryU64("-1", out _));
        Assert.False(ModValuesWire.TryU64("18446744073709551616", out _));
        Assert.True(ModValuesWire.TryI64("-9223372036854775808", out var min) && min == long.MinValue);
        Assert.False(ModValuesWire.TryI64("-0", out _));
        Assert.False(ModValuesWire.TryI64("+1", out _));
        Assert.False(ModValuesWire.TryI64("1e3", out _));
    }

    // ---- review round 1: malformed offers (12) and Resync pacing on the server (13) ----

    [Fact]
    public void AnOfferPartWithoutPayloadIsRefusedCleanly()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins));
        p.Pump();
        var sent = new List<object>();
        var bad = new ModValuesWire.CarryOfferPart(p.Server.Nonce, "1", 0, 1, 10, new string('0', 64), null!);
        Assert.Null(p.Server.OnOfferPart(bad, p.Now, sent.Add));
        Assert.False(Assert.IsType<ModValuesWire.CarryResult>(Assert.Single(sent)).Ok);
        Assert.Null(p.Server.OnOfferPart(bad with { Transfer = null!, Sha256 = null! }, p.Now, sent.Add));
        p.Client.OnPart(new ModValuesWire.StatePart(p.Client.State.Nonce!, "2", "2", "1", false, 0, 1, 10, new string('0', 64), null!));
        Assert.Equal(0, p.Raw("fish:coins"));
    }

    [Fact]
    public void ResyncsAreRateLimitedOnTheServer()
    {
        var p = new Pair(r => r.Define("fish", "coins", Coins)) { AutoDeliver = false };
        p.Pump();
        p.ToClient.Clear();
        var resync = new ModValuesWire.Resync(p.Server.Nonce, "0", "test");
        p.Server.OnResync(resync);
        p.Pump();
        Assert.Equal("2", Assert.IsType<ModValuesWire.StatePart>(Assert.Single(p.ToClient)).Seq);
        p.ToClient.Clear();
        for (var i = 0; i < 3; i++)
        {
            p.Server.OnResync(resync);  // a flood within 2 s: ignored, the transfer in flight stays
            p.Pump();
        }
        Assert.Empty(p.ToClient);
        Assert.True(p.Server.InFlight);
    }
}
