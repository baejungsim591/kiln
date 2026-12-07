// SPDX-License-Identifier: MIT
using System.Collections.Concurrent;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Contract.Tests;

/// <summary>EMBER #2 (JaceTheGrayOne, 2026-11-30): a joining client logged "content state 81ff0037: 2/7 part(s) in 60 s; dropped"
/// and played on the game's values. The server had marked the state sent when kiln.net took its parts (ContentSync.cs:432 in
/// 0.2.0-dev.31.33), kiln.net dropped the frames the game refused for 2 s (counted only), and nothing asked for them again. A
/// state is delivered when the client answers it: the server sends it again when no answer comes, the client asks for the parts
/// it lacks, and a client that answered and is sent the state again answers again.
/// <para>One process plays both roles over a loopback, as ContentJoinTests do; the loop can lose frames the way kiln.net's retry
/// queue or the game's own receive loop did: the sender's kiln.net took them, the other side never gets them.</para></summary>
public sealed unsafe class ContentSyncDeliveryTests : FakeTableTest
{
    private const uint Peer = 0x81;
    private const string ResendProperty = "kiln.content.resend";

    private readonly Gate _gate = new();
    private readonly Loop _loop = new();
    private readonly bool _modsLoaded = Lifecycle.ModsLoaded;
    private DateTime _now = DateTime.UtcNow;
    private static string? _registryExport;
    private static ulong _registryGeneration;
    private static int _applies;
    private static bool _balanceReady;
    private static ulong _balanceRevision;  // kiln.internal.registry v5's balance_revision (live-balance 4d)
    private static int _balanceReads;
    private static ulong _balanceRevisionAfterStatus;
    private static readonly List<string> AppliedDocuments = [];
    private const string BalanceGuid = "82706b40-61b1-4b8f-8b23-dcec6971bda1";

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeGameDataStatus(byte* buffer, nuint cap, nuint* length)
    {
        var json = new JsonObject { ["ready"] = true, ["sections"] = new JsonObject {
            ["balance"] = new JsonObject { ["available"] = _balanceReady, ["count"] = _balanceReady ? 1 : 0 } } };
        return CopyJson(json.ToJsonString(), buffer, cap, length);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static ulong FakeBalanceRevision()
    {
        _balanceReads++;
        return _balanceRevision;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeDefinitions(byte* buffer, nuint cap, nuint* length) => CopyJson("[]", buffer, cap, length);

    private static int CopyJson(string json, byte* buffer, nuint cap, nuint* length)
    {
        var bytes = Encoding.UTF8.GetBytes(json);
        *length = (nuint)bytes.Length;
        if (cap <= *length) return ContentNative.BufferTooSmall;
        bytes.CopyTo(new Span<byte>(buffer, (int)cap)); buffer[bytes.Length] = 0;
        return 0;
    }

    private sealed class Gate : NetAdmission.IGate
    {
        public uint Mode = uint.MaxValue;
        public int Set(uint mode)
        {
            Mode = mode;
            return NetNative.Ok;
        }
        public int Release(uint peer) => NetNative.Ok;
        public NetNative.GateInfo Read() => new() { Caps = NetNative.GateCanHold | NetAdmission.GateCanHoldAll, Mode = Mode };
        public int Kick(uint peer, uint reason) => NetNative.Ok;
    }

    /// <summary>The loopback. <see cref="Lose"/>: a frame it returns true for is taken (Send answers Ok, as kiln.net does for a
    /// frame it queues) and never delivered.</summary>
    private sealed class Loop : INetTransport
    {
        public readonly ConcurrentQueue<(uint From, byte[] Frame)> Inbox = new();
        public readonly List<(uint To, byte[] Frame)> Sent = new();
        public Func<uint, byte[], bool>? Lose;

        public int Send(uint peer, byte[] frame)
        {
            lock (Sent) Sent.Add((peer, frame));
            if (Lose?.Invoke(peer, frame) == true) return NetNative.Ok;
            if (peer == NetNative.PeerServer) Inbox.Enqueue((Peer, frame));           // client role -> server role
            else if (peer == Peer) Inbox.Enqueue((NetNative.PeerServer, frame));      // server role -> client role
            return NetNative.Ok;
        }

        public NetNative.Status Status() => new() { Roles = NetNative.RoleServer | NetNative.RoleClient, MaxFrame = 1200 };
        public NetNative.PeerInfo? Info(uint peer) => new NetNative.PeerInfo { Peer = peer, Flags = peer == Peer ? NetNative.PeerProved : 0 };
        public int Kick(uint peer, uint reason) => NetNative.Ok;

        public void Pump()
        {
            for (var i = 0; i < 64 && !Inbox.IsEmpty; i++)
                while (Inbox.TryDequeue(out var f))
                    NetEngine.OnFrame(f.From, f.Frame);
        }
    }

    // ---- kiln.content: loaded, its registries ready ----
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(ContentNative.Status* s)
    {
        s->Ready = 1;
        s->Generation = _registryGeneration;
        if (_balanceRevisionAfterStatus != 0)
        {
            _balanceRevision = _balanceRevisionAfterStatus;
            _balanceRevisionAfterStatus = 0;
        }
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeExport(uint kinds, byte* buf, nuint cap, nuint* len)
    {
        if (_registryExport is null) { *len = 0; return 3; }
        var bytes = Encoding.UTF8.GetBytes(_registryExport);
        *len = (nuint)bytes.Length;
        if (cap <= *len) return ContentNative.BufferTooSmall;
        bytes.CopyTo(new Span<byte>(buf, (int)cap)); buf[bytes.Length] = 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeFind(uint kind, NativeStr key, ContentNative.Entry* entry) => ContentNative.NotFound;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeApply(ulong owner, NativeStr document, NativeStr source, byte* report, nuint cap, nuint* len)
    {
        _applies++;
        AppliedDocuments.Add(document.ToString());
        var bytes = Encoding.UTF8.GetBytes("{\"applied\":2,\"errors\":[]}");
        *len = (nuint)bytes.Length;
        bytes.CopyTo(new Span<byte>(report, (int)cap)); report[bytes.Length] = 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint FakeRevert(ulong owner) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint FakeUndefine(ulong owner) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeLabel(ulong owner, NativeStr label) => 0;

    public ContentSyncDeliveryTests()
    {
        _registryExport = null; _registryGeneration = 1; _applies = 0; _balanceReady = true; _balanceRevision = 0; AppliedDocuments.Clear();
        _balanceReads = 0; _balanceRevisionAfterStatus = 0;
        _missingState = 0; _missingIds = []; MissingIndexes.Clear(); _missingPrepares = 0;
        NetNative.TestTransport = _loop;
        NetEngine.TestServerRole = true;
        NetAdmission.TestGate = _gate;
        Lifecycle.ModsLoaded = true;

        var content = Alloc<ContentNative.Table>();
        content->Header = new ServiceHeader { Size = (uint)sizeof(ContentNative.Table), Version = 4 };
        content->GetStatus = &FakeStatus;
        content->ExportChanges = &FakeExport;
        content->ApplyJson = &FakeApply;
        content->Find = &FakeFind;
        content->RevertOwner = &FakeRevert;
        content->UndefineOwner = &FakeUndefine;
        content->LabelOwner = &FakeLabel;
        Swap(typeof(Content), "_table", Box(content));

        var gameData = Alloc<GameDataNative.Table>();
        gameData->Header = new ServiceHeader { Size = (uint)sizeof(GameDataNative.Table), Version = GameDataNative.Version };
        gameData->Status = &FakeGameDataStatus;
        gameData->Definitions = &FakeDefinitions;
        Serve(GameDataNative.Service, gameData, typeof(Content), "_gd");
        Swap(typeof(Content), "_gdTried", false);

        // kiln.internal.registry v5 (96 bytes), written by offset as kiln-content.dll publishes it: balance_revision at 88
        var registryHost = (byte*)Alloc<RegistryHostV5>();
        *(uint*)registryHost = 96;
        *(uint*)(registryHost + 4) = 5;
        *(delegate* unmanaged[Cdecl]<ulong>*)(registryHost + 88) = &FakeBalanceRevision;
        Backend.Tables["kiln.internal.registry"] = (nint)registryHost;
        Swap(typeof(ContentSync), "_balanceTable", Box((ContentSync.BalanceRevisionTable*)null));

        ContentSync.Start();  // once per process: the kiln:content channel and its handlers
        NetAdmission.ResetForTests();
        Swap(typeof(ContentSync), "_owner", 77UL);
        Swap(typeof(ContentSync), "_appliedState", 0u);
        Swap(typeof(ContentSync), "_contentAdmission", null);
        // the delivery's and the reassembly's timers read this test's clock (absent before EMBER #2: nothing to set then)
        typeof(ContentSync).GetField("Clock", BindingFlags.Static | BindingFlags.NonPublic)?.SetValue(null, (Func<DateTime>)(() => _now));
    }

    public override void Dispose()
    {
        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(Peer, false);
        typeof(ContentSync).GetMethod("ResetServer", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, ["delivery test ended"]);
        typeof(ContentSync).GetField("Clock", BindingFlags.Static | BindingFlags.NonPublic)?.SetValue(null, (Func<DateTime>)(static () => DateTime.UtcNow));
        _registryExport = null;
        NetAdmission.ResetForTests();
        NetAdmission.TestGate = null;
        NetEngine.UseConfigForTests(new NetworkConfig());
        NetNative.TestTransport = null;
        NetEngine.TestServerRole = null;
        Lifecycle.ModsLoaded = _modsLoaded;
        HostAccess.Current = null;
        Network.SetHandshakeProperty(ResendProperty, static () => "1");
        Network.SetHandshakeProperty(MissingProperty, static () => "1");
        MissingItems.Clear();
        MissingItems.ServerHas = static id => Items.Get(new ItemId(id)) is not null;
        MissingItems.IsGameItem = static id => ItemCatalog.Ships(id);
        typeof(ContentSync).GetMethod("OnLeave", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, [null]);
        base.Dispose();
    }

    private static NetChannel ContentChannel => Network.Channels.Single(c => c.Name == ContentSync.ChannelName);

    /// <summary>A Kiln client joins (HELLO from the game's UI frame, WELCOME back). Returns the server's record of it.</summary>
    private NetPeer Join()
    {
        NetEngine.OnPeer(Peer, true);
        var p = NetEngine.ServerPeers().Single(x => x.Id == Peer);
        NetEngine.RefreshInfo(p);
        NetEngine.OnPeer(NetNative.PeerServer, true);
        NetEngine.ServerLink!.NextHelloAt = DateTime.UtcNow.AddSeconds(-1);
        for (var frame = 0; frame < 3; frame++)
        {
            NetEngine.ClientUiFrame();
            _loop.Pump();
        }
        Assert.Equal(NetPeerState.Ready, p.State);
        Assert.Equal(NetPeerState.Ready, NetEngine.ServerLink!.State);
        return p;
    }

    private static void ServerTick(ulong step) =>
        typeof(ContentSync).GetMethod("ServerTick", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, [step]);

    private static void ClientTick() =>
        typeof(ContentSync).GetMethod("ClientTick", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, null);

    /// <summary>The server's content: <paramref name="items"/> items whose names do not compress, so the state takes several
    /// parts of the loop's 1200-byte frames.</summary>
    private static string State(int items, int seed = 7)
    {
        var rng = new Random(seed);
        var doc = new JsonObject { ["format"] = 1, ["@fields"] = items };
        var section = new JsonObject();
        for (var i = 0; i < items; i++)
        {
            var name = new StringBuilder();
            for (var c = 0; c < 24; c++) name.Append("0123456789abcdef"[rng.Next(16)]);
            section[$"0x{0x1000 + i:x8}"] = new JsonObject { ["@name"] = name.ToString(), ["maxStackSize"] = rng.Next(1, 9999) };
        }
        doc["items"] = section;
        return doc.ToJsonString();
    }

    /// <summary>A kiln:content frame of message <paramref name="message"/> (0 part, 1 ack, 2 resend request): its body reader.</summary>
    private static bool IsContent(byte[] frame, ushort message, out NetReader body)
    {
        body = default;
        if (!Wire.TryHeader(frame, out var t) || t != Wire.Type.Data) return false;
        var r = new NetReader(frame.AsSpan(Wire.HeaderSize));
        if (r.UInt16() != ContentChannel.ServerId || r.UInt16() != message) return false;
        body = r;
        return true;
    }

    private static int PartIndex(byte[] frame)
    {
        if (!IsContent(frame, 0, out var r)) return -1;
        return ContentSync.PartMsg.Decode(ref r).Part;
    }

    /// <summary>Part frames the server sent the client so far (sends again included).</summary>
    private int PartsSent()
    {
        lock (_loop.Sent) return _loop.Sent.Count(s => s.To == Peer && PartIndex(s.Frame) >= 0);
    }

    private List<ContentSync.AckMsg> Acks()
    {
        var list = new List<ContentSync.AckMsg>();
        lock (_loop.Sent)
            foreach (var (to, frame) in _loop.Sent)
                if (to == NetNative.PeerServer && IsContent(frame, 1, out var r)) list.Add(ContentSync.AckMsg.Decode(ref r));
        return list;
    }

    private List<JsonNode> SentDocuments() => SentDocumentBytes().Select(b => JsonNode.Parse(b)!).ToList();

    private List<byte[]> SentDocumentBytes()
    {
        var parts = new List<ContentSync.PartMsg>();
        lock (_loop.Sent)
            foreach (var (to, frame) in _loop.Sent)
                if (to == Peer && IsContent(frame, 0, out var reader))
                {
                    var part = ContentSync.PartMsg.Decode(ref reader);
                    if (part.Parts > 0) parts.Add(part);
                }
        var documents = new List<byte[]>();
        foreach (var state in parts.GroupBy(p => p.StateId))
        {
            var complete = state.GroupBy(p => p.Part).Select(g => g.First()).OrderBy(p => p.Part).ToArray();
            Assert.Equal(complete[0].Parts, complete.Length);
            documents.Add(ContentSync.Decompress(complete.SelectMany(p => p.Data).ToArray(), (int)complete[0].RawLength));
        }
        return documents;
    }

    private int ResendRequests()
    {
        lock (_loop.Sent) return _loop.Sent.Count(s => s.To == NetNative.PeerServer && IsContent(s.Frame, 2, out _));
    }

    private void Later(double seconds) => _now = _now.AddSeconds(seconds);

    /// <summary>A server tick, the frames, a client tick, the frames.</summary>
    private void Round(ulong step)
    {
        ServerTick(step);
        _loop.Pump();
        ClientTick();
        _loop.Pump();
    }

    private static int Parts(string json) =>
        (ContentSync.Compress(Encoding.UTF8.GetBytes(json)).Length + 1135) / 1136;  // PartSize(): the loop's 1200-byte frame minus 64

    private bool Lines(string text)
    {
        lock (Backend.Lines) return Backend.Lines.Any(l => l.Contains(text, StringComparison.Ordinal));
    }

    private static string BalanceState() => new JsonObject {
        ["format"] = 1, ["@fields"] = 3,
        ["items"] = new JsonObject { ["0x00000111"] = new JsonObject { ["maxStackSize"] = 90 } },
        ["balance"] = new JsonObject { [BalanceGuid] = new JsonObject {
            ["@name"] = "Balance", ["playerLevelCap"] = 60, ["experienceNeedPerLevel[2]"] = 1234 } }
    }.ToJsonString();

    private static IReadOnlyList<uint> BalanceNotSynchronizedPeers() =>
        typeof(ContentSyncStatus).GetProperty("BalanceNotSynchronizedPeers")?.GetValue(ContentSync.Status) as IReadOnlyList<uint> ?? [];

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public void Balance_capability_requires_discovered_native_section_8(bool ready)
    {
        _balanceReady = ready;
        var peer = Join();
        Assert.Equal(ready ? "1" : "", peer.Properties.GetValueOrDefault("contentBalance", ""));
    }

    [Fact]
    public void The_managed_assembly_alone_does_not_announce_balance()
    {
        Swap(typeof(Content), "_gd", Box((GameDataNative.Table*)null));
        Swap(typeof(Content), "_gdTried", true);
        Assert.Equal("", Join().Properties.GetValueOrDefault("contentBalance", ""));
    }

    [Fact]
    public void Discovery_after_join_reannounces_balance_and_clears_the_mismatch()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState();
        Round(25);
        _balanceReady = true;
        Later(2);
        ClientTick(); _loop.Pump(); Round(50);
        Assert.Equal("1", peer.Properties.GetValueOrDefault("contentBalance", ""));
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Contains(AppliedDocuments, j => JsonNode.Parse(j)!["balance"] is not null);
    }

    [Fact]
    public void A_capable_peer_receives_balance_leaves_and_an_unchanged_resend_is_not_applied_twice()
    {
        var peer = Join();
        _registryExport = BalanceState();
        var acks = 0;
        _loop.Lose = (to, frame) => to == NetNative.PeerServer && IsContent(frame, 1, out _) && acks++ == 0;
        Round(25);
        Assert.Equal("1", peer.Properties.GetValueOrDefault("contentBalance", ""));
        var applied = Assert.Single(AppliedDocuments.Select(j => JsonNode.Parse(j)!), j => j["balance"] is not null);
        Assert.Equal(1234, applied["balance"]![BalanceGuid]!["experienceNeedPerLevel[2]"]!.GetValue<int>());
        Assert.Empty(BalanceNotSynchronizedPeers());
        var count = _applies;
        var id = ContentSync.Status.StateId;
        Later(11); Round(50);
        Assert.Equal(count, _applies);
        Assert.Equal(id, ContentSync.AckedStateOf(peer));
    }

    [Fact]
    public void A_peer_without_balance_support_gets_only_other_content_and_never_acks_balance_as_applied()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState();
        Round(25);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
        var sent = Assert.Single(SentDocuments());
        Assert.Null(sent["balance"]);
        Assert.NotNull(sent["items"]);
        Assert.Equal(1, sent["@fields"]!.GetValue<int>());
        Assert.Null(ContentSync.AckedStateOf(peer));
        // An old receiver can ACK success after silently ignoring an unknown section; that proves no balance support.
        ContentChannel.SendToServer(new ContentSync.AckMsg(ContentSync.Serving!.Value.StateId, 0, 3, 0, 0, 0, ""));
        _loop.Pump();
        Assert.Null(ContentSync.AckedStateOf(peer));
        _registryGeneration++;
        Round(50); Round(75);
        lock (Backend.Lines) Assert.Single(Backend.Lines, l => l.Contains("balance", StringComparison.Ordinal) && l.Contains("not synchronized", StringComparison.Ordinal));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_peer_without_the_content_channel_is_also_flagged_without_sending_it_balance(bool vanilla)
    {
        _balanceReady = false;
        var peer = Join();
        peer.Channels.Clear();
        if (vanilla) peer.State = NetPeerState.Vanilla;
        _registryExport = BalanceState();
        ServerTick(25);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
        Assert.Equal(0, PartsSent());
    }

    [Fact]
    public void Removing_the_servers_balance_changes_clears_the_flag_without_reapplying_an_identical_filtered_state()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState(); Round(25);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
        var count = _applies;
        var document = JsonNode.Parse(_registryExport)!.AsObject();
        document.Remove("balance"); document["@fields"] = 1;
        _registryExport = document.ToJsonString();
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);  // periodic server export, not a client-native generation change
        Round(50);
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Equal(ContentSync.Serving!.Value.StateId, ContentSync.AckedStateOf(peer));
        Assert.Equal(count, _applies);
    }

    [Fact]
    public void Balance_only_changes_preserve_the_exact_document_served_to_an_unsupported_peer()
    {
        _balanceReady = false;
        Join();
        // Native json::dump emits UTF-8 names, literal HTML characters and floating-point spellings unchanged.
        const string original = """{"@fields":1,"format":1,"items":{"0x00000111":{"@name":"Épée <rare>","damageSetup.dmgMod":1.0}}}""";
        _registryExport = original;
        Round(25);
        Assert.Equal(Encoding.UTF8.GetBytes(original), Assert.Single(SentDocumentBytes()));
        var applies = _applies;
        var parts = PartsSent();

        _registryExport = original.Replace("\"@fields\":1", "\"@fields\":2,\"balance\":{\"" + BalanceGuid + "\":{\"playerLevelCap\":60}}");
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);  // do not change the shared client-native generation
        Round(50);
        Assert.Equal(Encoding.UTF8.GetBytes(original), SentDocumentBytes().Last());
        Assert.Equal(parts, PartsSent());
        Assert.Equal(applies, _applies);

        _registryExport = original;
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);
        Round(75);
        Assert.Equal(Encoding.UTF8.GetBytes(original), Assert.Single(SentDocumentBytes()));
        Assert.Equal(parts, PartsSent());
        Assert.Equal(applies, _applies);
    }

    [Fact]
    public void A_peer_without_balance_support_has_no_mismatch_when_the_server_has_no_balance_changes()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = State(1);
        Round(25);
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Equal(ContentSync.Status.StateId, ContentSync.AckedStateOf(peer));
    }

    [Fact]
    public void MatchServer_resets_client_local_balance_leaves_the_server_does_not_have()
    {
        var server = new JsonObject { ["format"] = 1 };
        var local = JsonNode.Parse(BalanceState())!.AsObject();
        local.Remove("items");
        Assert.Equal(2, ContentSync.AddResets(server, local));
        Assert.Equal(1, server["balance"]![BalanceGuid]!["playerLevelCap"]!["mul"]!.GetValue<int>());
        Assert.Equal(1, server["balance"]![BalanceGuid]!["experienceNeedPerLevel[2]"]!["mul"]!.GetValue<int>());
    }

    [Fact]
    public void A_state_kiln_net_took_but_that_never_arrived_goes_again_when_no_answer_comes()
    {
        var peer = Join();
        _registryExport = State(200);
        Assert.True(Parts(_registryExport) >= 3);
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) >= 0;  // every part: the game refused them for 2 s, dropped
        Round(25);
        Assert.NotEqual(ContentSyncState.Applied, ContentSync.Status.State);
        Assert.Empty(Acks());

        _loop.Lose = null;
        Later(11);
        Round(50);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        var id = ContentSync.Status.StateId;
        Assert.Contains(Acks(), a => a.StateId == id && a.Result == 0);
        Assert.Equal(id, ContentSync.AckedStateOf(peer));
        Assert.True(Lines("sending it again"));

        // answered: never again
        var parts = PartsSent();
        Later(120);
        Round(75);
        Later(120);
        Round(100);
        Assert.Equal(parts, PartsSent());
    }

    [Fact]
    public void A_part_lost_in_the_middle_is_asked_for_at_once_and_sent_again()
    {
        Join();
        _registryExport = State(200);
        var lost = 0;
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) == 1 && lost++ == 0;  // part 2, once
        Round(25);   // the client asks for part 2 when part 3 comes
        Round(26);   // the server sends what was asked for at its next tick
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        Assert.Equal(1, ResendRequests());
        Assert.Contains(Acks(), a => a.StateId == ContentSync.Status.StateId && a.Result == 0);
        Assert.Equal(Parts(_registryExport) + 1, PartsSent());  // only the lost part went twice
    }

    [Fact]
    public void A_part_lost_while_a_big_state_still_goes_is_asked_for_and_sent_after_the_rest()
    {
        Join();
        _registryExport = State(3000);
        Assert.True(Parts(_registryExport) > 48);  // more than one server tick's parts
        var lost = 0;
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) == 1 && lost++ == 0;
        Round(25);   // the first 48 parts; the client asks for part 2 while the rest still waits
        Assert.Equal(1, ResendRequests());
        for (ulong step = 26; step < 40 && ContentSync.Status.State != ContentSyncState.Applied; step++) Round(step);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        Assert.Equal(1, ResendRequests());
        Assert.Equal(Parts(_registryExport) + 1, PartsSent());
    }

    [Fact]
    public void A_state_whose_last_parts_never_came_asks_for_them_when_nothing_more_arrives()
    {
        Join();
        _registryExport = State(200);
        var n = Parts(_registryExport);
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) == n - 1 && _loop.Sent.Count(s => PartIndex(s.Frame) == n - 1) == 1;
        Round(25);
        Assert.NotEqual(ContentSyncState.Applied, ContentSync.Status.State);
        Later(4);  // no gap below the highest part that came: the client asks once nothing came for 3 s
        Round(26);
        Round(27);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        Assert.Equal(1, ResendRequests());
    }

    [Fact]
    public void An_answer_lost_on_its_way_is_given_again_when_the_server_sends_the_state_again()
    {
        var peer = Join();
        _registryExport = State(200);
        var acks = 0;
        _loop.Lose = (to, frame) => to == NetNative.PeerServer && IsContent(frame, 1, out _) && acks++ == 0;  // the first ack
        Round(25);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        var id = ContentSync.Status.StateId;
        Assert.Null(ContentSync.AckedStateOf(peer));

        Later(11);
        Round(50);
        Assert.Equal(id, ContentSync.AckedStateOf(peer));
        Assert.Equal(2, Acks().Count(a => a.StateId == id && a.Result == 0));  // applied once, answered twice
        var parts = PartsSent();
        Later(120);
        Round(75);
        Assert.Equal(parts, PartsSent());
    }

    [Fact]
    public void A_state_sent_again_to_a_game_that_has_it_is_not_applied_again()
    {
        Join();
        _registryExport = State(200);
        var acks = 0;
        _loop.Lose = (to, frame) => to == NetNative.PeerServer && IsContent(frame, 1, out _) && acks++ == 0;
        Round(25);
        var applies = _applies;
        Later(11);
        Round(50);
        Assert.Equal(applies, _applies);
    }

    [Fact]
    public void A_new_connection_under_a_peer_id_that_answered_gets_the_state_at_once()
    {
        Join();
        _registryExport = State(40);
        Round(25);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        var parts = PartsSent();

        // the player leaves and joins again before the next server tick; the game gives the new connection the same id
        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(Peer, false);
        var returning = Join();
        Assert.Null(ContentSync.AckedStateOf(returning));
        ServerTick(26);
        Assert.Null(ContentSync.AckedStateOf(returning)); // the returning player has not received any parts yet
        Round(26);
        Assert.True(PartsSent() > parts, "the new connection got no content state");
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
    }

    [Fact]
    public void Turning_content_sync_back_on_answers_the_unchanged_document()
    {
        var peer = Join();
        var settings = SyncSettings.Current;
        var previous = settings.SendContent;
        try
        {
            _registryExport = State(40);
            Round(25);
            var id = ContentSync.Status.StateId;
            settings.SendContent = false;
            Round(50);
            Assert.Equal(ContentSyncState.Failed, ContentSync.Status.State);
            settings.SendContent = true;
            Round(75);
            Assert.Equal(id, ContentSync.AckedStateOf(peer));
            Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
        }
        finally { settings.SendContent = previous; }
    }

    [Fact]
    public void Refusing_a_new_document_does_not_apply_or_acknowledge_the_old_one_again()
    {
        Join();
        _registryExport = State(40);
        Round(25);
        var oldApplies = _applies;
        var settings = SyncSettings.Current;
        var previous = settings.MaxContentKiB;
        try
        {
            _registryExport = State(300);
            _registryGeneration++;
            ServerTick(50);
            settings.MaxContentKiB = 16;
            _loop.Pump();
            ClientTick();
            Assert.Equal(ContentSyncState.Failed, ContentSync.Status.State);
            Assert.Equal(oldApplies, _applies);
        }
        finally { settings.MaxContentKiB = previous; }
    }

    [Fact]
    public void The_client_refuses_a_document_over_its_limit_on_the_first_part()
    {
        Join();
        var settings = SyncSettings.Current;
        var previous = settings.MaxContentKiB;
        try
        {
            _registryExport = State(300);
            _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) > 0;
            ServerTick(25);
            settings.MaxContentKiB = 16;
            _loop.Pump();
            Assert.Contains(Acks(), a => a.Result == 3 && a.Detail.Contains("maxContentKiB"));
        }
        finally { settings.MaxContentKiB = previous; }
    }

    [Fact]
    public void The_rest_of_an_older_servers_send_of_a_refused_document_is_not_answered_again()
    {
        // A server before 0.2.0-dev.32.1 sends every part once and does not stop at an answer.
        HostAccess.Current = null;
        Network.SetHandshakeProperty(ResendProperty, static () => "0");
        HostAccess.Current = Mod;
        Join();
        var settings = SyncSettings.Current;
        var previous = settings.MaxContentKiB;
        try
        {
            _registryExport = State(300);
            _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) > 0;
            ServerTick(25);
            settings.MaxContentKiB = 16;
            _loop.Pump();
            var id = Assert.Single(Acks(), a => a.Result == 3).StateId;
            List<byte[]> rest;
            lock (_loop.Sent) rest = _loop.Sent.Where(s => s.To == Peer && PartIndex(s.Frame) > 0).Select(s => s.Frame).ToList();
            Assert.NotEmpty(rest);
            foreach (var frame in rest)
            {
                Later(3);
                NetEngine.OnFrame(NetNative.PeerServer, frame);
            }
            _loop.Pump();
            Assert.Single(Acks(), a => a.StateId == id);
        }
        finally { settings.MaxContentKiB = previous; }
    }

    [Fact]
    public void A_refusal_lost_on_its_way_is_given_again_when_the_server_sends_the_document_again()
    {
        var peer = Join();
        var settings = SyncSettings.Current;
        var previous = settings.MaxContentKiB;
        try
        {
            _registryExport = State(300);
            var acks = 0;
            _loop.Lose = (to, frame) => to == NetNative.PeerServer && IsContent(frame, 1, out _) && acks++ == 0;  // the first ack
            ServerTick(25);
            var id = ContentSync.Serving!.Value.StateId;
            settings.MaxContentKiB = 16;  // this game's limit; the server's export was made under the default
            _loop.Pump();
            settings.MaxContentKiB = previous;
            Assert.Single(Acks(), a => a.StateId == id && a.Result == 3);

            Later(11);
            ServerTick(50);  // no answer came: the whole document again
            settings.MaxContentKiB = 16;
            _loop.Pump();
            settings.MaxContentKiB = previous;
            Assert.Equal(2, Acks().Count(a => a.StateId == id && a.Result == 3));
            Assert.Null(ContentSync.AckedStateOf(peer));
            var parts = PartsSent();
            Later(120);
            ServerTick(75);
            _loop.Pump();
            Assert.Equal(parts, PartsSent());  // answered: not sent again
        }
        finally { settings.MaxContentKiB = previous; }
    }

    [Fact]
    public void A_late_refusal_for_an_older_state_does_not_revoke_the_current_ack()
    {
        var peer = Join();
        _registryExport = State(40);
        Round(25);
        var oldState = ContentSync.Status.StateId;
        _registryExport = State(40, seed: 8);
        _registryGeneration++;
        Round(50);
        var current = ContentSync.Status.StateId;
        Assert.NotEqual(oldState, current);

        var late = new ContentSync.AckMsg(oldState, 3, 0, 0, 1, 0, "older state refused");
        Assert.True(ContentChannel.SendToServer(late));
        _loop.Pump();
        Assert.Equal(current, ContentSync.AckedStateOf(peer));
    }

    [Fact]
    public void A_client_that_never_answers_gets_the_state_a_bounded_number_of_times()
    {
        Join();
        _registryExport = State(40);
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) >= 0;
        var n = Parts(_registryExport);
        for (ulong step = 25; step < 25 * 20; step += 25)
        {
            Round(step);
            Later(11);
        }
        Assert.Equal(4 * n, PartsSent());  // ContentSync.MaxSends
        Assert.True(Lines("did not answer it after"));
    }

    [Fact]
    public void A_game_asks_only_a_server_that_takes_requests()
    {
        HostAccess.Current = null;
        Network.SetHandshakeProperty(ResendProperty, static () => "0");  // as a server before 0.2.0-dev.32.1: no such property
        HostAccess.Current = Mod;
        Join();
        _registryExport = State(200);
        var lost = 0;
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) == 1 && lost++ == 0;
        Round(25);
        Later(4);
        Round(26);
        Assert.Equal(0, ResendRequests());
        Later(11);  // that server's own timer sends it again (its game never answered)
        Round(50);
        Assert.Equal(ContentSyncState.Applied, ContentSync.Status.State);
    }

    [Fact]
    public void A_half_received_state_is_dropped_after_a_minute_without_a_new_part_and_the_log_names_what_was_missing()
    {
        HostAccess.Current = null;
        Network.SetHandshakeProperty(ResendProperty, static () => "0");
        HostAccess.Current = Mod;
        Join();
        _registryExport = State(200);
        _loop.Lose = (to, frame) => to == Peer && PartIndex(frame) is 1 or 2;
        Round(25);
        Later(61);
        ClientTick();
        Assert.True(Lines("missing 2-3"), string.Join("\n", Backend.Lines.TakeLast(5)));
    }

    // ---- live-balance 4d: a balance change goes out at the next step, not at the 10-second periodic export ----

    // room for v6 (104 bytes): a test that says v6 gets a zero export_revision at 96 (none: the periodic export stays)
    [StructLayout(LayoutKind.Sequential, Size = 104)]
    private struct RegistryHostV5 { private readonly byte _first; }

    private static void Tick(ulong step) =>
        typeof(ContentSync).GetMethod("Tick", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, [new TickInfo(step, 0, 0, 0, 0)]);

    /// <summary>One world step as the service tick runs it (Tick: the client role when due, the server role when due), the frames
    /// both ways, and the client's apply of what came.</summary>
    private void Step(ulong step)
    {
        Tick(step);
        _loop.Pump();
        ClientTick();
        _loop.Pump();
    }

    private static string Balanced(int cap, int item = 90) => new JsonObject {
        ["format"] = 1, ["@fields"] = 2,
        ["items"] = new JsonObject { ["0x00000111"] = new JsonObject { ["maxStackSize"] = item } },
        ["balance"] = new JsonObject { [BalanceGuid] = new JsonObject { ["@name"] = "Balance", ["playerLevelCap"] = cap } }
    }.ToJsonString();

    private static int? LastAppliedCap() => AppliedDocuments.Select(j => JsonNode.Parse(j)!["balance"]?[BalanceGuid]?["playerLevelCap"])
        .LastOrDefault(n => n is JsonValue)?.GetValue<int>();  // a matchServer reset ({"mul": 1}) is not a server value

    private int StatesSent()
    {
        lock (_loop.Sent)
            return _loop.Sent.Where(s => s.To == Peer && PartIndex(s.Frame) >= 0)
                .Select(s => { IsContent(s.Frame, 0, out var r); return ContentSync.PartMsg.Decode(ref r).StateId; }).Distinct().Count();
    }

    /// <summary>A joined capable client applied the server's first state (cap 50) at step 25.</summary>
    private NetPeer JoinedWithBalance(bool capable = true)
    {
        _balanceReady = capable;
        var peer = Join();
        _registryExport = Balanced(50);
        _balanceRevision = 1;
        Step(25);
        Assert.Equal(capable ? 50 : null, LastAppliedCap());
        return peer;
    }

    [Fact]
    public void A_balance_value_change_reaches_a_joined_client_at_the_next_step()
    {
        JoinedWithBalance();
        _registryExport = Balanced(60);  // value only: same generation, same field count
        _balanceRevision++;
        Later(2);
        Step(26);
        Assert.Equal(60, LastAppliedCap());
    }

    [Fact]
    public void A_serving_step_reads_once_and_an_export_rereads_after_status()
    {
        JoinedWithBalance();
        var reads = _balanceReads;
        Step(26);
        Assert.Equal(reads + 1, _balanceReads);
        Later(2);
        _registryExport = Balanced(60);
        _balanceRevision++;
        _balanceRevisionAfterStatus = _balanceRevision + 1;  // another change between the step's read and its build
        Step(27);
        Assert.Equal(reads + 3, _balanceReads);  // one step read, then the pre-build reread
        Assert.Equal(60, LastAppliedCap());
        Later(2);
        Step(28);
        Assert.Equal(reads + 4, _balanceReads);  // the build captured the newer revision: no second export
    }

    [Fact]
    public void A_failed_prompt_export_keeps_the_balance_revision_pending_for_retry()
    {
        JoinedWithBalance();
        Later(2);
        _registryExport = null;  // a transient native export failure, not an empty document
        _balanceRevision++;
        Step(26);
        Assert.Equal(50, LastAppliedCap());
        _registryExport = Balanced(60);
        Later(1);
        Step(27);  // before the periodic export: retry the still-pending balance revision
        Assert.Equal(60, LastAppliedCap());
    }

    [Theory]
    [InlineData(4u, 88u, false)]
    [InlineData(5u, 88u, false)]
    [InlineData(6u, 96u, false)]
    [InlineData(5u, 96u, true)]
    [InlineData(5u, 104u, true)]
    [InlineData(6u, 104u, true)]  // host10s (0.2.0-dev.32.17): v6 adds export_revision at 96
    [InlineData(7u, 112u, true)]  // a table only grows at its tail: v5's member is read from any later table of at least v5's size
    public void Balance_revision_requires_v5_of_96_bytes_or_a_later_table_of_at_least_that_size(uint version, uint size, bool prompt)
    {
        var table = (byte*)Backend.Tables["kiln.internal.registry"];
        *(uint*)table = size;
        *(uint*)(table + 4) = version;
        JoinedWithBalance();
        _registryExport = Balanced(60);
        _balanceRevision++;
        Later(2);
        Step(26);
        Assert.Equal(prompt ? 60 : 50, LastAppliedCap());
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);
        Step(50);
        Assert.Equal(60, LastAppliedCap());  // incompatible tables keep the periodic fallback
    }

    [Fact]
    public void A_non_balance_value_change_still_waits_for_the_periodic_export()
    {
        JoinedWithBalance();
        var applies = _applies;
        var states = StatesSent();
        _registryExport = Balanced(50, item: 91);  // an item's value only; the balance revision does not move
        Later(2);
        for (ulong step = 26; step <= 50; step++) Step(step);
        Assert.Equal(states, StatesSent());
        Assert.Equal(applies, _applies);
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);  // the periodic export
        Step(75);
        Assert.Equal(states + 1, StatesSent());
    }

    [Fact]
    public void Several_balance_changes_inside_one_step_make_one_export()
    {
        JoinedWithBalance();
        var states = StatesSent();
        _registryExport = Balanced(61); _balanceRevision++;
        _registryExport = Balanced(62); _balanceRevision++;
        _registryExport = Balanced(63); _balanceRevision++;
        Later(2);
        Step(26);
        Step(27);
        Assert.Equal(states + 1, StatesSent());
        Assert.Equal(63, LastAppliedCap());
    }

    [Fact]
    public void Prompt_balance_exports_are_capped_at_one_a_second_and_later_changes_ride_the_next()
    {
        JoinedWithBalance();
        Later(2);
        _registryExport = Balanced(61); _balanceRevision++;
        Step(26);
        Assert.Equal(61, LastAppliedCap());
        var states = StatesSent();
        for (ulong step = 27; step < 37; step++)  // a mod changing balance every step, inside the same second
        {
            _registryExport = Balanced(60 + (int)step); _balanceRevision++;
            Later(0.04);
            Step(step);
        }
        Assert.Equal(states, StatesSent());
        Assert.Equal(61, LastAppliedCap());
        Later(1);
        Step(37);
        Assert.Equal(states + 1, StatesSent());
        Assert.Equal(96, LastAppliedCap());  // the last change of that second
    }

    [Fact]
    public void A_peer_without_balance_support_gets_nothing_new_from_a_prompt_balance_export()
    {
        var peer = JoinedWithBalance(capable: false);
        var parts = PartsSent();
        var applies = _applies;
        _registryExport = Balanced(60);
        _balanceRevision++;
        Later(2);
        Step(26);
        Step(27);
        Assert.Equal(parts, PartsSent());
        Assert.Equal(applies, _applies);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
    }

    // ---- lb-sync: live-balance's per-peer exports on 0.2.0-dev.32.1's Deliveries (a delivery carries the export it sends) ----

    /// <summary>This connection's delivery (ContentSync.Deliveries, by peer id), or null.</summary>
    private static ContentSync.Delivery? DeliveryOf(NetPeer peer)
    {
        var all = (System.Collections.IDictionary)typeof(ContentSync).GetField("Deliveries", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        return all[peer.Id] is ContentSync.Delivery d && ReferenceEquals(d.Peer, peer) ? d : null;
    }

    [Fact]
    public void A_peer_without_balance_support_answers_the_document_without_balance_it_was_sent()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState();
        Round(25);
        var ack = Assert.Single(Acks());
        Assert.Equal(0, ack.Result);
        Assert.NotEqual(ContentSync.Serving!.Value.StateId, ack.StateId);  // it applied the document without balance, not the served one
        Assert.True(DeliveryOf(peer) is { Answered: true, Applied: true } d && d.StateId == ack.StateId, "its answer delivered that document");
        Assert.Null(ContentSync.AckedStateOf(peer));  // applied, but its balance is not synchronized
        var parts = PartsSent();
        Later(11);   // past the wait for an answer (AnswerWaitHeld)
        Round(50);
        Later(46);   // and past AnswerWaitOlder
        Round(75);
        Assert.Equal(parts, PartsSent());  // answered: never sent again
        Assert.Single(Acks());
    }

    [Fact]
    public void An_answer_counts_for_the_document_its_delivery_sent_even_after_the_peer_announces_balance()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState();
        ServerTick(25);  // the document without balance goes to it
        var sent = DeliveryOf(peer)!.StateId;
        Assert.NotEqual(ContentSync.Serving!.Value.StateId, sent);
        // its HELLO update (contentBalance: 1) reaches the server before its answer of that document
        peer.Properties = new Dictionary<string, string>(peer.Properties) { [ContentSync.BalanceProperty] = "1" };
        _loop.Pump();
        ClientTick();
        _loop.Pump();
        Assert.Equal(sent, Assert.Single(Acks()).StateId);
        Assert.True(DeliveryOf(peer) is { Answered: true, Applied: true } d && d.StateId == sent, "the answer counts for the delivery it answers");
        Round(26);  // now capable: the document with balance goes to it, and its answer acks the served state
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Equal(ContentSync.Serving!.Value.StateId, ContentSync.AckedStateOf(peer));
        Assert.Contains(AppliedDocuments, j => JsonNode.Parse(j)!["balance"] is not null);
    }

    [Fact]
    public void A_peer_whose_balance_is_not_synchronized_is_not_acked_although_it_applied_the_document_it_has()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = State(1);
        Round(25);
        var applied = ContentSync.Serving!.Value.StateId;
        Assert.Equal(applied, ContentSync.AckedStateOf(peer));  // no balance changes on the server: no mismatch
        var parts = PartsSent();

        // the server gets balance changes: its document without balance is still the one this peer applied
        var withBalance = JsonNode.Parse(_registryExport)!.AsObject();
        withBalance["balance"] = new JsonObject { [BalanceGuid] = new JsonObject { ["playerLevelCap"] = 60 } };
        withBalance["@fields"] = 2;
        _registryExport = withBalance.ToJsonString();
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);  // the periodic export
        Round(50);
        Assert.NotEqual(applied, ContentSync.Serving!.Value.StateId);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
        Assert.Equal(parts, PartsSent());  // nothing new goes to it
        Assert.True(DeliveryOf(peer) is { Applied: true } d && d.StateId == applied);
        Assert.Null(ContentSync.AckedStateOf(peer));

        // the balance changes go again: the same document, acked again without a send
        _registryExport = State(1);
        Swap(typeof(ContentSync), "_exportAt", DateTime.MinValue);
        Round(75);
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Equal(applied, ContentSync.AckedStateOf(peer));
        Assert.Equal(parts, PartsSent());
    }

    [Fact]
    public void A_connection_drop_clears_its_delivery_and_its_balance_flag()
    {
        _balanceReady = false;
        var peer = Join();
        _registryExport = BalanceState();
        Round(25);
        Assert.Contains(peer.Id, BalanceNotSynchronizedPeers());
        Assert.NotNull(DeliveryOf(peer));

        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(Peer, false);
        ServerTick(26);
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Null(DeliveryOf(peer));
        Assert.Null(ContentSync.AckedStateOf(peer));

        // the same id joins again, with native balance now: that connection starts with nothing acked and nothing flagged
        _balanceReady = true;
        var returning = Join();
        Assert.Null(ContentSync.AckedStateOf(returning));
        Round(27);
        Assert.Empty(BalanceNotSynchronizedPeers());
        Assert.Equal(ContentSync.Serving!.Value.StateId, ContentSync.AckedStateOf(returning));
        Assert.Null(ContentSync.AckedStateOf(peer));
    }

    // ---- null-item: the client's report of the items it lacks, and the server's item index in ----

    private const string MissingProperty = "kiln.content.missing-items";
    private static ulong _missingState;                  // kiln.internal.registry v7's missing_state: bit 0 answering, bit 1 overflow, bits 32-63 generation
    private static uint[] _missingIds = [];
    private static readonly List<string> MissingIndexes = [];
    private static int _missingPrepares;

    // room for v7 (136 bytes): balance_revision at 88, the four missing_* members at 104
    [StructLayout(LayoutKind.Sequential, Size = 136)]
    private struct RegistryHostV7 { private readonly byte _first; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static ulong FakeMissingState() => _missingState;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeMissingIndex(NativeStr json)
    {
        MissingIndexes.Add(json.ToString());
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeMissingPrepare()
    {
        _missingPrepares++;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeMissingList(uint* ids, uint cap, uint* count)
    {
        *count = (uint)_missingIds.Length;
        if (_missingIds.Length > cap) return ContentNative.BufferTooSmall;
        for (var i = 0; i < _missingIds.Length; i++) ids[i] = _missingIds[i];
        return 0;
    }

    /// <summary>kiln-content.dll's table as v7 publishes it, by offset (a version below 7 is a table without the missing_* members).</summary>
    private void InstallRegistryTable(uint version)
    {
        var size = version >= 7 ? 136u : 104u;
        var t = (byte*)Alloc<RegistryHostV7>();
        *(uint*)t = size;
        *(uint*)(t + 4) = version;
        *(delegate* unmanaged[Cdecl]<ulong>*)(t + 88) = &FakeBalanceRevision;
        if (version >= 7)
        {
            *(delegate* unmanaged[Cdecl]<ulong>*)(t + 104) = &FakeMissingState;
            *(delegate* unmanaged[Cdecl]<NativeStr, int>*)(t + 112) = &FakeMissingIndex;
            *(delegate* unmanaged[Cdecl]<int>*)(t + 120) = &FakeMissingPrepare;
            *(delegate* unmanaged[Cdecl]<uint*, uint, uint*, int>*)(t + 128) = &FakeMissingList;
        }
        Backend.Tables["kiln.internal.registry"] = (nint)t;
    }

    private static ulong Answering(uint generation) => 1UL | ((ulong)generation << 32);

    /// <summary>The reports the client sent the server (message 3), in order.</summary>
    private List<ContentSync.MissingItemsMsg> Reports()
    {
        var list = new List<ContentSync.MissingItemsMsg>();
        lock (_loop.Sent)
            foreach (var (to, frame) in _loop.Sent)
                if (to == NetNative.PeerServer && IsContent(frame, 3, out var r)) list.Add(ContentSync.MissingItemsMsg.Decode(ref r));
        return list;
    }

    /// <summary>A joined client that answered the server's first state (final answer given), with the v7 table and an answering
    /// native state of generation 1 that lacks two ids the server has.</summary>
    private NetPeer JoinedAnswering(uint table = 7)
    {
        InstallRegistryTable(table);
        _missingState = Answering(1);
        _missingIds = [0x0badf00d, 0xd115f667];
        MissingItems.ServerHas = static id => id is 0x0badf00d or 0xd115f667 or 0x77;
        MissingItems.IsGameItem = static _ => false;
        var peer = Join();
        _registryExport = Balanced(50);
        _balanceRevision = 1;
        Step(25);
        Assert.Equal(50, LastAppliedCap());
        return peer;
    }

    [Fact]
    public void A_client_reports_what_it_lacks_after_its_first_final_answer_and_not_before()
    {
        InstallRegistryTable(7);
        _missingState = Answering(1);
        _missingIds = [0x0badf00d];
        var peer = Join();
        ContentSync.MissingTick();
        Assert.Empty(Reports());  // no state answered yet: every item the server defines is still missing here
        _registryExport = Balanced(50);
        Step(25);
        Assert.NotEmpty(Acks());
        Later(1.1);
        ContentSync.MissingTick();
        _loop.Pump();
        var report = Assert.Single(Reports());
        Assert.Equal(ContentSync.MissingItemsMsg.FlagAnswering, report.Flags);
        Assert.Equal(new uint[] { 0x0badf00d }, report.Ids);
        Assert.Equal(Acks().Last().StateId, report.StateId);
        Assert.NotNull(peer);
    }

    [Fact]
    public void The_first_report_waits_a_second_after_the_final_answer_for_a_lacking_set_made_with_what_it_applied()
    {
        JoinedAnswering();          // answered at this time: the set the native side has may be older than what that answer applied
        _missingIds = [0x0badf00d, 0xd115f667];
        ContentSync.MissingTick();
        Later(0.5);
        ContentSync.MissingTick();
        Assert.Empty(Reports());    // not yet: kiln-content makes its set at most once a second
        _missingState = Answering(2);
        _missingIds = [0xd115f667];  // made again after the registry took the definitions: one of the two is there now
        Later(0.6);
        ContentSync.MissingTick();
        _loop.Pump();
        var report = Assert.Single(Reports());
        Assert.Equal(new uint[] { 0xd115f667 }, report.Ids);
    }

    [Fact]
    public void A_report_is_made_when_the_native_state_changed_and_at_most_once_a_second()
    {
        JoinedAnswering();
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());  // nothing changed since the last one
        _missingState = Answering(2);
        _missingIds = [0xd115f667];
        ContentSync.MissingTick();  // changed, but not a second since the last look
        Assert.Single(Reports());
        Later(1.1);
        ContentSync.MissingTick();
        _loop.Pump();
        var reports = Reports();
        Assert.Equal(2, reports.Count);
        Assert.Equal(new uint[] { 0xd115f667 }, reports[1].Ids);
    }

    [Fact]
    public void A_client_that_answers_no_unknown_ids_says_so_once_and_the_overflow_flag_goes_with_a_cut_list()
    {
        JoinedAnswering();
        _missingState = 0;  // the hook is off (no-unknown-items, no symbol, failed self-check)
        Later(1.1);
        ContentSync.MissingTick();
        var first = Assert.Single(Reports());
        Assert.Equal(0, first.Flags);
        Assert.Empty(first.Ids);
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());
        _missingState = Answering(5) | 2;
        _missingIds = [5, 6, 7];  // the native side cut its list at MaxMissing (the wire test holds the full size); the flag rides with it
        Later(1.1);
        ContentSync.MissingTick();
        var last = Reports().Last();
        Assert.Equal(ContentSync.MissingItemsMsg.FlagAnswering | ContentSync.MissingItemsMsg.FlagOverflow, last.Flags);
        Assert.Equal(new uint[] { 5, 6, 7 }, last.Ids);
    }

    [Fact]
    public void A_report_waits_for_the_first_lacking_set_and_asks_the_native_side_for_it()
    {
        JoinedAnswering();
        _missingState = Answering(0);  // answering, but the set has not been made since the registry began to answer
        _missingPrepares = 0;
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Empty(Reports());
        Assert.Equal(1, _missingPrepares);  // asked once a second while answering
        _missingState = Answering(1);
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());
    }

    [Fact]
    public void No_report_goes_to_a_server_that_does_not_take_it()
    {
        Network.SetHandshakeProperty(MissingProperty, static () => "0");  // the WELCOME says no
        JoinedAnswering();
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Empty(Reports());
    }

    [Fact]
    public void No_report_comes_from_a_kiln_content_without_the_v7_table_and_one_with_it_reports()
    {
        JoinedAnswering(6);  // a kiln-content.dll before the null item
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Empty(Reports());
        InstallRegistryTable(7);
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());
    }

    [Fact]
    public void A_new_connection_reports_again_only_after_its_own_first_final_answer()
    {
        JoinedAnswering();
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Single(Reports());
        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(Peer, false);
        typeof(ContentSync).GetMethod("OnLeave", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, ["left the server"]);
        var sent = Reports().Count;
        Join();
        Later(1.1);
        ContentSync.MissingTick();
        Assert.Equal(sent, Reports().Count);
    }

    [Fact]
    public void Apply_takes_the_item_index_out_of_the_document_and_gives_it_to_kiln_content()
    {
        InstallRegistryTable(7);
        _missingPrepares = 0;
        MissingIndexes.Clear();
        var index = new JsonObject {
            ["format"] = 1,
            ["mods"] = new JsonArray(new JsonObject { ["id"] = "kiln-shaper", ["name"] = "Kiln Shaper" }),
            ["items"] = new JsonArray(new JsonArray(3507877479u, 0, "Frost Wand", 12648430))
        };
        var document = new JsonObject {
            ["format"] = 1, ["@fields"] = 1, ["@kilnItems"] = index,
            ["items"] = new JsonObject { ["0x00000111"] = new JsonObject { ["maxStackSize"] = 90 } }
        };
        typeof(ContentSync).GetMethod("Apply", BindingFlags.Static | BindingFlags.NonPublic)!
            .Invoke(null, [0x1234u, document.ToJsonString(), 1u, 100, 1UL]);
        var applied = Assert.Single(AppliedDocuments);
        Assert.DoesNotContain("@kilnItems", applied, StringComparison.Ordinal);
        Assert.Contains("maxStackSize", applied, StringComparison.Ordinal);
        var given = Assert.Single(MissingIndexes);
        Assert.Equal(3507877479u, (uint)JsonNode.Parse(given)!["items"]![0]![0]!.GetValue<long>());
        Assert.Equal("Kiln Shaper", (string?)JsonNode.Parse(given)!["mods"]![0]!["name"]);
        Assert.True(_missingPrepares >= 1);
    }

    [Fact]
    public void Apply_without_the_table_still_removes_the_item_index()
    {
        InstallRegistryTable(6);
        MissingIndexes.Clear();
        var document = new JsonObject {
            ["format"] = 1, ["@fields"] = 1, ["@kilnItems"] = new JsonObject { ["format"] = 1, ["mods"] = new JsonArray(), ["items"] = new JsonArray() },
            ["items"] = new JsonObject { ["0x00000111"] = new JsonObject { ["maxStackSize"] = 90 } }
        };
        typeof(ContentSync).GetMethod("Apply", BindingFlags.Static | BindingFlags.NonPublic)!
            .Invoke(null, [0x1235u, document.ToJsonString(), 1u, 100, 1UL]);
        Assert.DoesNotContain("@kilnItems", Assert.Single(AppliedDocuments), StringComparison.Ordinal);
        Assert.Empty(MissingIndexes);
    }

    [Fact]
    public void The_server_keeps_the_ids_it_has_and_that_are_no_game_items_and_forgets_a_connection_that_left()
    {
        var peer = JoinedAnswering();
        _missingIds = [0x77, 0x1234, 0x0badf00d, 0xd115f667];  // sorted; 0x1234: the server lacks it too (another loader's item)
        _missingState = Answering(2);
        MissingItems.IsGameItem = static id => id == 0x77;      // 0x77 is a game item: a client cannot lack one
        var before = MissingItems.Generation;
        Later(1.1);
        ContentSync.MissingTick();
        _loop.Pump();
        Assert.True(MissingItems.ShowsMissingItems(peer));
        Assert.True(MissingItems.Any);
        Assert.True(MissingItems.Lacks(peer, 0x0badf00d));
        Assert.True(MissingItems.Lacks(peer, 0xd115f667));
        Assert.False(MissingItems.Lacks(peer, 0x77));
        Assert.False(MissingItems.Lacks(peer, 0x1234));
        Assert.True(MissingItems.Generation > before);
        Assert.True(Lines("shows 2 Kiln item(s) it lacks"));
        // a connection that left: its entry goes at the next server tick, and a connection under the same id starts clean
        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(Peer, false);
        var gen = MissingItems.Generation;
        ServerTick(50);
        Assert.False(MissingItems.Any);
        Assert.True(MissingItems.Generation > gen);
        var returning = Join();
        Assert.False(MissingItems.ShowsMissingItems(returning));
        Assert.False(MissingItems.Lacks(returning, 0x0badf00d));
    }

    [Fact]
    public void A_report_that_answers_no_unknown_ids_is_not_a_peer_the_remap_may_skip()
    {
        var peer = JoinedAnswering();
        _missingState = 0;
        Later(1.1);
        ContentSync.MissingTick();
        _loop.Pump();
        Assert.False(MissingItems.ShowsMissingItems(peer));
        Assert.False(MissingItems.Any);
        Assert.True(Lines("answers no unknown ids"));
    }
}
