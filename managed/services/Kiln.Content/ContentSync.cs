// SPDX-License-Identifier: MIT
// Server -> client content sync (Forge: registry sync at login, server data packs on the client). A Kiln server sends
// its effective content changes (every changed item / recipe field and recipe list, from data packs and mods' code
// layers: kiln.content's export_changes) to Kiln clients when they join and whenever they change; a client in a joined
// game applies them to its own registries as one owner layer ("server sync") on top of its own, and takes them off
// on leave. A hosting player needs nothing (one process, the same item data). Channel "kiln:content" v1, not required.
// Protocol, limits and checks: docs/kiln/sync.md.
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln;

/// <summary>Client side of the content sync, for status displays.</summary>
public enum ContentSyncState
{
    /// <summary>Not connected to a Kiln server with content sync.</summary>
    Off = 0,
    /// <summary>Receiving, or waiting for this game's registries to load.</summary>
    Waiting = 1,
    /// <summary>The server's changes are applied.</summary>
    Applied = 2,
    /// <summary>Hosting: the server is this process; nothing to apply.</summary>
    Hosting = 3,
    /// <summary>The server's content could not be used (too big, bad data, kiln.content unavailable here).</summary>
    Failed = 4,
}

/// <summary>Result of <see cref="ContentSync.CheckRoundTrip"/>.</summary>
/// <param name="Ok">True when every check passed.</param>
/// <param name="Fields">How many changes this process's state exported.</param>
/// <param name="Applied">How many of them were applied again with no change in the state.</param>
/// <param name="Reset">How many were put back to the game's original to match a vanilla server.</param>
/// <param name="Milliseconds">How long the check took.</param>
/// <param name="Problems">What differed, one message each; empty when it passed.</param>
public sealed record ContentRoundTrip(bool Ok, int Fields, int Applied, int Reset, double Milliseconds, IReadOnlyList<string> Problems)
{
    /// <summary>Whether it passed, the counts, the time and the problems.</summary>
    public override string ToString() =>
        $"{(Ok ? "ok" : "FAILED")}: {Fields} change(s) exported, {Applied} re-applied unchanged, {Reset} put back for a vanilla server, " +
        $"{Milliseconds:F1} ms{(Problems.Count > 0 ? "; " + string.Join("; ", Problems) : "")}";
}

/// <summary>Client side of the content sync, as of now.</summary>
/// <param name="State">Where the sync stands.</param>
/// <param name="StateId">The server's content state (the hash of its document); 0 when there is none.</param>
/// <param name="ServerFields">How many changes the server sent.</param>
/// <param name="Applied">How many of them were applied to this game's registries.</param>
/// <param name="Reset">How many fields this game had changed on its own that were put back to the game's original to
/// match the server.</param>
/// <param name="Errors">How many errors the application had.</param>
/// <param name="Bytes">The size of the server's document, uncompressed.</param>
/// <param name="CompressedBytes">The size of the server's document as it was sent.</param>
/// <param name="AppliedAt">When the changes were applied (UTC); null when they have not been.</param>
/// <param name="Detail">A short text: how many changes came from the server, or why it failed.</param>
public readonly record struct ContentSyncStatus(ContentSyncState State, uint StateId, int ServerFields, int Applied,
    int Reset, int Errors, int Bytes, int CompressedBytes, DateTime? AppliedAt, string Detail)
{
    /// <summary>Server side: connected peers whose balance is not synchronized because they have not announced native balance
    /// support. No automatic kick; a mod may use these ids to choose its policy. Since 0.2.0-dev.32.2.</summary>
    public IReadOnlyList<uint> BalanceNotSynchronizedPeers { get; init; } = [];
}

/// <summary>
/// Client: a Kiln server's content changes were applied to this game's registries (<see cref="Restored"/> false), or
/// taken off again after leaving (true). Fires on the tick thread (the client's main thread in a joined game) after
/// the registries changed. Not cancelable; nothing to change. Code that caches registry values (max stacks, recipe
/// lists) should re-read them here.
/// </summary>
public sealed class ContentSyncedEvent : KilnEvent
{
    internal ContentSyncedEvent(bool restored, int applied, int reset, IReadOnlyList<string> errors, uint stateId)
    {
        Restored = restored;
        Applied = applied;
        Reset = reset;
        Errors = errors;
        StateId = stateId;
    }

    /// <summary>False when the server's changes were applied; true when they were taken off again after
    /// leaving.</summary>
    public bool Restored { get; }

    /// <summary>Field / list changes taken from the server (on restore: fields put back).</summary>
    public int Applied { get; }

    /// <summary>Fields this game had changed on its own that were put back to the game's original to match the server.</summary>
    public int Reset { get; }

    /// <summary>What went wrong while applying, one message each; empty when it all went in.</summary>
    public IReadOnlyList<string> Errors { get; }

    /// <summary>The server's content state (hash of its document).</summary>
    public uint StateId { get; }
}

/// <summary>Kiln's content sync (runs by itself with Kiln.Content and Kiln.Network).</summary>
public static unsafe class ContentSync
{
    /// <summary>The name of the Kiln.Network channel the sync uses.</summary>
    public const string ChannelName = "kiln:content";
    /// <summary>The version of the sync protocol on that channel.</summary>
    public const string ChannelVersion = "1";
    internal const ushort Format = 1;
    internal const byte CodecDeflate = 1;
    private const ushort MsgPart = 0, MsgAck = 1, MsgResend = 2, MsgMissing = 3;
    // Compressed bytes per message at most. The server cuts parts to fit one kiln.net frame (its max frame minus the
    // headers), so the state never depends on Kiln.Network's fragmentation; up to PartBytes a client accepts any size.
    internal const int PartBytes = 96 * 1024;
    internal const int MaxParts = 4096;
    // items, recipes and (kiln.gamedata, when the build has it) its sections and item config paths
    private const uint Kinds = (1u << (int)ContentKind.Items) | (1u << (int)ContentKind.Recipes) | (1u << 16);
    private static readonly string[] ResetSections = ["items", "recipes", "templates", "arsenals", "sequences", "buffs", "perks", "skills", "itemdata", "balance"];

    /// <summary>One message: part <c>Part</c> of <c>Parts</c> of the server's compressed document. Parts = 0: the
    /// server does not sync its content (Data is the reason, UTF-8).</summary>
    internal sealed record PartMsg(ushort Format, uint StateId, ulong Generation, uint RawLength, uint Fields, ushort Part,
        ushort Parts, byte Codec, byte[] Data)
    {
        public void Encode(NetWriter w) =>
            w.UInt16(Format).UInt32(StateId).UInt64(Generation).UInt32(RawLength).UInt32(Fields).UInt16(Part).UInt16(Parts)
                .Byte(Codec).Bytes(Data);

        public static PartMsg Decode(ref NetReader r) =>
            new(r.UInt16(), r.UInt32(), r.UInt64(), r.UInt32(), r.UInt32(), r.UInt16(), r.UInt16(), r.Byte(), r.Bytes(PartBytes + 1024));
    }

    /// <summary>Client to server: what the client did with a state. Result 0 applied, 1 failed, 2 hosting (skipped),
    /// 3 refused (too big / disabled, no added-buff room), 4 deferred (<see cref="AckDeferred"/>).</summary>
    internal sealed record AckMsg(uint StateId, byte Result, uint Applied, uint Reset, uint Errors, uint Millis, string Detail)
    {
        public void Encode(NetWriter w) =>
            w.UInt32(StateId).Byte(Result).VarUInt(Applied).VarUInt(Reset).VarUInt(Errors).VarUInt(Millis).String(Detail);

        public static AckMsg Decode(ref NetReader r) =>
            new(r.UInt32(), r.Byte(), (uint)r.VarUInt(), (uint)r.VarUInt(), (uint)r.VarUInt(), (uint)r.VarUInt(), r.String(4096));
    }

    /// <summary>Client to server (since 0.2.0-dev.32.1): the parts of a state that never arrived, to be sent again. Only to a server
    /// whose WELCOME has <see cref="ResendProperty"/>; an older server has no handler for message 2 and ignores it.</summary>
    internal sealed record ResendMsg(uint StateId, ushort Parts, IReadOnlyList<ushort> Missing)
    {
        public void Encode(NetWriter w)
        {
            w.UInt32(StateId).UInt16(Parts).VarUInt((ulong)Missing.Count);
            foreach (var part in Missing) w.VarUInt(part);
        }

        public static ResendMsg Decode(ref NetReader r)
        {
            var id = r.UInt32();
            var parts = r.UInt16();
            var n = r.VarUInt();
            if (n > MaxParts) throw new NetFormatException($"{n} missing parts");
            var missing = new List<ushort>((int)n);
            for (var i = 0UL; i < n; i++)
            {
                var part = r.VarUInt();
                if (part >= MaxParts) throw new NetFormatException($"part {part}");
                missing.Add((ushort)part);
            }
            return new ResendMsg(id, parts, missing);
        }
    }

    /// <summary>Client to server (null-item): the item ids this client's game lacks, which it shows as Kiln's "Missing mod item".
    /// <c>Flags</c>: 1 = Answering (kiln-content answers an unknown id with the null item), 2 = Overflow (more than
    /// <see cref="MaxMissing"/> ids lack: the list is cut and the server treats the client as one that shows none). <c>Ids</c> are
    /// sorted and distinct. Only to a server whose WELCOME has <see cref="MissingItemsProperty"/>; an older server has no handler for
    /// message 3 and ignores it.</summary>
    internal sealed record MissingItemsMsg(byte Flags, uint StateId, IReadOnlyList<uint> Ids)
    {
        internal const int MaxMissing = 2048;
        internal const byte FlagAnswering = 1, FlagOverflow = 2;

        public void Encode(NetWriter w)
        {
            w.Byte(Flags).UInt32(StateId).VarUInt((ulong)Ids.Count);
            foreach (var id in Ids) w.UInt32(id);
        }

        public static MissingItemsMsg Decode(ref NetReader r)
        {
            var flags = r.Byte();
            var state = r.UInt32();
            var n = r.VarUInt();
            if (n > MaxMissing) throw new NetFormatException($"{n} missing items");
            var ids = new List<uint>((int)n);
            for (var i = 0UL; i < n; i++)
            {
                var id = r.UInt32();
                if (ids.Count > 0 && id <= ids[^1]) throw new NetFormatException($"item {id:x8} after {ids[^1]:x8}: not sorted or repeated");
                ids.Add(id);
            }
            return new MissingItemsMsg(flags, state, ids);
        }
    }

    /// <summary>Handshake property, value "1" (null-item), on both sides. A server's WELCOME: it takes <see cref="MissingItemsMsg"/>,
    /// so a client that shows the items it lacks tells it which, and the server stops hiding them from it. A client's HELLO carries it
    /// too (Kiln's properties go both ways); the server does not read it.</summary>
    internal const string MissingItemsProperty = "kiln.content.missing-items";

    /// <summary>Handshake property, value "1" (since 0.2.0-dev.32.1): a server's WELCOME says it takes <see cref="ResendMsg"/>, so a
    /// client asks it for the parts it lacks; a client's HELLO carries it too (Kiln's properties go both ways).</summary>
    internal const string ResendProperty = "kiln.content.resend";

    /// <summary>Server: how long a peer may take to answer a state whose parts all went to kiln.net before they go again, and
    /// how often a state goes to one peer at most (the first time included). A client that answers while held (0.2.0-dev.30 and
    /// later) answers the moment the state is whole, or once it applied it in its world; an older one only once its world runs,
    /// so it gets longer. Whatever the timer: the client's own <see cref="ResendMsg"/> and its answer settle it sooner.</summary>
    internal static readonly TimeSpan AnswerWaitHeld = TimeSpan.FromSeconds(10), AnswerWaitOlder = TimeSpan.FromSeconds(45);
    internal const int MaxSends = 4;
    /// <summary>Server: <see cref="ResendMsg"/>s honoured per peer and state, so a client can make the server send a state a
    /// bounded number of times only.</summary>
    internal const int MaxResendRequests = 16;

    /// <summary>Client: a part missing below the highest one that came (kiln.net keeps a channel's order, so a gap is a lost
    /// frame) is asked for at once; parts missing at the end are asked for when nothing came for <see cref="AskIdle"/>. Asks of
    /// one state are at least <see cref="AskEvery"/> apart and at most <see cref="MaxAsks"/>. A state that got no part for
    /// <see cref="IncompleteDrop"/> is dropped (the server sends it again when it gets no answer).</summary>
    internal static readonly TimeSpan AskIdle = TimeSpan.FromSeconds(3), AskEvery = TimeSpan.FromSeconds(2), IncompleteDrop = TimeSpan.FromSeconds(60);
    internal const int MaxAsks = 12;

    /// <summary>Ack result: a client that cannot apply the state yet (its world does not run: a server holds it at the join,
    /// and a joining game's registries load only in its world's steps) received it and applies it once its world runs. That
    /// later ack decides (a failure refuses it then). Since 0.2.0-dev.30, sent only to a server whose WELCOME has
    /// <see cref="HeldAnswerProperty"/>: an older server reads any result but 0 and 2 as a failure.</summary>
    internal const byte AckDeferred = 4;

    /// <summary>Handshake property, value "1", on both sides. A client's HELLO: it answers a content state while the server
    /// holds it at the join (<see cref="AckDeferred"/> or a refusal); a server holds only such clients for its added-buff
    /// check (an older client answers once its world runs, which the hold prevents: every join was refused after 25 s). A
    /// server's WELCOME: it takes that answer.</summary>
    internal const string HeldAnswerProperty = "kiln.content.held-answer";

    private static readonly object Lock = new();
    /// <summary>The time the delivery's and the reassembly's timers read (tests set it).</summary>
    internal static Func<DateTime> Clock = static () => DateTime.UtcNow;
    private static NetChannel? _channel;
    private static int _started;
    private static ulong _owner;

    // ---- server role (tick thread) ----
    internal sealed class Export
    {
        public required uint StateId;   // what clients see: the document's hash (another value when it is not sent)
        public required uint RawId;     // the document's hash
        public required ulong Generation;
        public required int Changed;
        public required uint Fields;
        public required int RawLength;
        public required byte[][] Parts;
        public string? NotSynced;
        public int MaxKiB;
        public bool SendContent;
        public uint KilnTemplates;      // Kiln-only templates when it was built: what a client that acks it can have
    }

    private static Export? _export, _withoutBalance;
    private static bool _hasBalanceChanges;
    private static readonly Dictionary<uint, NetPeer> BalanceUnsynced = new();
    private static readonly HashSet<NetPeer> BalanceWarned = [];
    internal const string BalanceProperty = "contentBalance";
    private static string _announcedBalance = "";
    private static DateTime _balanceCheckAt;
    // host10s (0.2.0-dev.32.17): when the served document was last built (ContentSync.Clock). Value-only changes go out once
    // ExportGap has passed since then; until 32.17 the server built the whole document again every 10 s whatever happened.
    private static DateTime _exportAt;
    internal static readonly TimeSpan ExportGap = TimeSpan.FromSeconds(10);
    // What the served document was built from, read just before it was built: kiln-content's export revision (null: none, or
    // no build yet), the machine-local marks' version. A change made while it was built moves past these and goes next.
    private static ulong? _exportRevisionBuilt;
    private static int _marksBuilt = -1;
    private static HashSet<string>? _eligibleBuilt;  // managed-only input of @definitions, sampled exactly as used by the build
    // when managed eligibility and the programs named by the document were last checked (not in kiln-content's revision)
    private static DateTime _sourcesAt;
    // documents built for a moved revision that came out the same, in a row (a revision that moves without a change: logged once)
    private static int _sameBuilds;
    private static bool _sameBuildsLogged;

    /// <summary>kiln.internal.registry v5/v6 (native/services/content/include/kiln_registry_host.h; Kiln-internal, this build's
    /// kiln-content.dll only), read by offset: <c>balance_revision</c> at 88 moves once per store batch that changed a value of
    /// gamedata section 8 (restoration and sync included), live-balance 4d; v6's <c>export_revision</c> at 96 moves whenever what
    /// kiln-content exports (or the definitions sent with it) may have changed, host10s.</summary>
    [StructLayout(LayoutKind.Explicit, Size = 104)]
    internal struct BalanceRevisionTable
    {
        [FieldOffset(0)] public uint Size;
        [FieldOffset(4)] public uint Version;
        [FieldOffset(88)] public delegate* unmanaged[Cdecl]<ulong> BalanceRevision;
        [FieldOffset(96)] public delegate* unmanaged[Cdecl]<ulong> ExportRevision;

        public const string Name = "kiln.internal.registry";
        public const uint Version5 = 5, SizeV5 = 96, Version6 = 6, SizeV6 = 104;
    }

    private static BalanceRevisionTable* _balanceTable;
    // The revision the served export has (read just before it was built), the one the last step read, and when the next prompt
    // balance export may go (at most one a second: a mod changing balance every step cannot flood the peers).
    private static ulong _balanceExported, _balanceSeen;
    private static DateTime _balancePromptAt;
    // A state is delivered to a peer when the peer answers it (any ack, a deferral or a refusal too), not when kiln.net took its
    // parts: kiln.net drops a frame the game refused for 2 s, and a game can lose one (EMBER #2). Until then the server sends it
    // again (AnswerWait*, MaxSends) and sends the parts the client asks for (ResendMsg). All under the Sent lock.
    private static readonly Dictionary<uint, uint> Sent = new();      // peer -> state id whose every part kiln.net took
    private static readonly Dictionary<uint, (uint StateId, int Next)> Sending = new();  // peer -> parts sent so far
    private static readonly Dictionary<uint, Delivery> Deliveries = new();  // peer -> the served state on its way to it, or answered
    private const int PartsPerTick = 48;  // per peer and server tick (~1 s): about 380 KB/s with 8 KB parts

    /// <summary>One state toward one connection (the <see cref="NetPeer"/> object: the game gives a peer id to the next
    /// connection again): the export it carries, when its parts last all went to kiln.net, how often, what the peer asked for
    /// since, and whether it answered it (any answer: its game has the state whole).</summary>
    internal sealed class Delivery(NetPeer peer, Export served)
    {
        public readonly NetPeer Peer = peer;
        public readonly uint StateId = served.StateId;
        /// <summary>The export this delivery sends: the one <c>ExportFor(Peer)</c> chose (the whole document, or the one without
        /// balance for a peer without <c>contentBalance: 1</c>), its latest build of this state. Its answer is checked against
        /// this one, not the global export nor the one the peer would get now (live-balance on 0.2.0-dev.32.1's deliveries).</summary>
        public Export Served = served;
        public DateTime HandedAt;
        public int Sends;
        public int Requests;
        public bool GaveUp, Answered, Applied;
        public readonly SortedSet<ushort> Asked = new();
    }

    // ---- client role (main thread; received data under Lock) ----
    private sealed class Incoming(uint stateId, ushort parts)
    {
        public readonly uint StateId = stateId;
        public readonly byte[]?[] Parts = new byte[]?[parts];
        public int Have, PackedBytes;
        public int High = -1;  // the highest part that came
        public readonly DateTime Started = Clock();
        public DateTime LastPartAt = Clock();
        public DateTime AskedAt = DateTime.MinValue;
        public int Asks;

        public List<ushort> Missing(int below)
        {
            var list = new List<ushort>();
            for (var i = 0; i < Math.Min(below, Parts.Length); i++)
                if (Parts[i] is null) list.Add((ushort)i);
            return list;
        }
    }

    private static Incoming? _incoming;
    // this connection: the last state that came whole, and the last answer this game gave (sent again when the server sends that
    // state again: it did not get the answer). Under Lock.
    private static uint? _refusedSizeState;
    private static AckMsg? _lastAnswer;
    private static DateTime _answeredAgainAt;
    private static (uint StateId, string Json, uint Fields, int Compressed)? _pending;
    private static uint _appliedState;
    private static ulong _appliedGeneration;
    private static volatile bool _dirty, _leavePending;
    private static ContentSyncStatus _status = new(ContentSyncState.Off, 0, 0, 0, 0, 0, 0, 0, null, "");

    /// <summary>Client side: what the content sync did last.</summary>
    public static ContentSyncStatus Status
    {
        get { lock (Sent) return _status with { BalanceNotSynchronizedPeers = BalanceUnsynced.Keys.ToArray() }; }
    }

    /// <summary>The content state id this connection applied (its delivery answered as applied), or null (Kiln.Replication's
    /// item remap: a peer that has not acked the state served now lacks its Kiln-only items). Null too while this connection's
    /// balance is not synchronized (<see cref="ContentSyncStatus.BalanceNotSynchronizedPeers"/>): what it applied lacks the
    /// server's balance changes.</summary>
    internal static uint? AckedStateOf(NetPeer peer)
    {
        lock (Sent) return BalanceUnsyncedLocked(peer) ? null : AppliedStateLocked(peer);
    }

    /// <summary>The state this connection's delivery was answered as applied, balance or not. Under the Sent lock.</summary>
    private static uint? AppliedStateLocked(NetPeer peer) =>
        Deliveries.TryGetValue(peer.Id, out var d) && ReferenceEquals(d.Peer, peer) && d.Applied ? d.StateId : null;

    /// <summary>Whether this connection (not an earlier one under its id) is flagged balance-unsynchronized. Under the Sent lock.</summary>
    private static bool BalanceUnsyncedLocked(NetPeer peer) => BalanceUnsynced.TryGetValue(peer.Id, out var p) && ReferenceEquals(p, peer);

    /// <summary>Server side: the content state being served, or null when none is (not a server, nothing exported yet):
    /// its id (the document's hash, as clients see it), its field count, the uncompressed document's length in bytes and
    /// the number of parts it is sent in.</summary>
    public static (uint StateId, uint Fields, int Bytes, int Parts)? Serving =>
        _export is { } e && ServerRole ? (e.StateId, e.Fields, e.RawLength, e.Parts.Length) : null;

    /// <summary>Started by Kiln.Content's initialisation (service autostart). Idempotent.</summary>
    internal static void Start()
    {
        if (Interlocked.CompareExchange(ref _started, 1, 0) != 0) return;
        try
        {
            var prev = ModContext.CurrentMod;
            ModContext.CurrentMod = null;  // Kiln's own channel and handlers
            try
            {
                _channel = Network.Channel(ChannelName, ChannelVersion, required: false, maxMessageBytes: PartBytes + 4096)
                    .Register<PartMsg>(MsgPart, static (m, w) => m.Encode(w), static (ref NetReader r) => PartMsg.Decode(ref r), OnPart, NetDirection.ToClient)
                    .Register<AckMsg>(MsgAck, static (m, w) => m.Encode(w), static (ref NetReader r) => AckMsg.Decode(ref r), OnAck, NetDirection.ToServer)
                    .Register<ResendMsg>(MsgResend, static (m, w) => m.Encode(w), static (ref NetReader r) => ResendMsg.Decode(ref r), OnResend, NetDirection.ToServer)
                    .Register<MissingItemsMsg>(MsgMissing, static (m, w) => m.Encode(w), static (ref NetReader r) => MissingItemsMsg.Decode(ref r), MissingItems.OnMissing, NetDirection.ToServer);
                Network.Disconnected += _ => OnLeave("left the server");
                Network.ServerReady += _ => { OnLeave(null); EnsureContentAdmission(); };
                Network.SetHandshakeProperty(HeldAnswerProperty, static () => "1");
                Network.SetHandshakeProperty(ResendProperty, static () => "1");
                Network.SetHandshakeProperty(MissingItemsProperty, static () => "1");
                Network.SetHandshakeProperty(BalanceProperty, BalanceCapability);
                EnsureContentAdmission();
            }
            finally
            {
                ModContext.CurrentMod = prev;
            }
            _owner = CreateOwner("content-sync");
            if (Content.T != null && _owner != 0)
            {
                using var s = new ContentNative.Utf8("server sync");
                Content.T->LabelOwner(_owner, s.Str);
            }
            ServiceTick.Add("kiln content sync", Tick);
        }
        catch (Exception e)
        {
            Log(LogLevel.Warn, $"content sync unavailable: {e.Message}");
        }
    }

    private static void Log(LogLevel level, string text) => Backend.Current.Log(0, level, "sync: " + text);

    /// <summary>A native owner for the sync layer (Kiln's own, never revoked).</summary>
    private static ulong CreateOwner(string id)
    {
        try
        {
            return Backend.Current.OwnerCreate(id);
        }
        catch (Exception e)
        {
            Log(LogLevel.Warn, $"no owner for the content sync layer: {e.Message}");
            return 0;
        }
    }

    private static bool HasExport => Content.T != null && Content.T->Header.Version >= 2 && Content.T->ExportChanges != null;

    private static void Tick(in TickInfo tick)
    {
        if (_leavePending) Leave("left the server");
        if (_dirty || tick.Step % 25 == 0) ClientTick();
        MissingTick();
        // live-balance 4d: a balance change goes out at the next step instead of the 10-second periodic export
        if (BalanceMoved() || tick.Step % 25 == 0) ServerTick(tick.Step);
    }

    /// <summary>While this process serves content: one read of kiln-content's balance revision per step. True when it moved
    /// since the served export was built and a prompt balance export may go now.</summary>
    private static bool BalanceMoved()
    {
        var t = _balanceTable;
        if (!_serving || t == null) return false;
        _balanceSeen = t->BalanceRevision();
        return _balanceSeen != _balanceExported && Clock() >= _balancePromptAt;
    }

    /// <summary>kiln.internal.registry v5 or later when this build's kiln-content.dll publishes it (v5 of 96 bytes or v6 and later of 104), else null: without it balance changes keep the periodic export's timing. Looked up at server ticks only.</summary>
    private static BalanceRevisionTable* BalanceTable()
    {
        if (_balanceTable != null) return _balanceTable;
        var t = (BalanceRevisionTable*)Backend.Current.Service(BalanceRevisionTable.Name, BalanceRevisionTable.Version5);
        // v5 of its size, or v6 and later of v6's: the table only grows at its tail (v6 adds export_revision, v7 the missing_*
        // members: MissingNative), and each later member is read only when its own version and size are there
        if (t != null && t->BalanceRevision != null &&
            ((t->Version == BalanceRevisionTable.Version5 && t->Size >= BalanceRevisionTable.SizeV5) ||
             (t->Version >= BalanceRevisionTable.Version6 && t->Size >= BalanceRevisionTable.SizeV6)))
            _balanceTable = t;
        return _balanceTable;
    }

    /// <summary>kiln-content's export revision (kiln.internal.registry v6), or null without it (an older kiln-content.dll: the
    /// document is built again every <see cref="ExportGap"/>, as before 0.2.0-dev.32.17). Call after <see cref="BalanceTable"/>.</summary>
    private static ulong? ExportRevision()
    {
        var t = _balanceTable;
        return t != null && t->Version >= BalanceRevisionTable.Version6 && t->Size >= BalanceRevisionTable.SizeV6 && t->ExportRevision != null
            ? t->ExportRevision()
            : null;
    }

    /// <summary>host10s: whether the served document may be out of date though its generation, field count and settings are the
    /// same (a value-only change), asked once <see cref="ExportGap"/> has passed since it was built. Without kiln-content's export
    /// revision: always (the periodic export). With it: when the revision or the machine-local marks moved since the build, or,
    /// looked at once per gap, a program the document names or managed definition eligibility changed.</summary>
    private static bool ExportMayHaveChanged(DateTime now)
    {
        if (ExportRevision() is not { } revision || _exportRevisionBuilt is not { } built) return true;
        if (revision != built || Marked.Version != _marksBuilt) return true;
        if (now - _sourcesAt < ExportGap) return false;
        _sourcesAt = now;
        return SyncPrograms.NamedMoved() || _eligibleBuilt is null || !_eligibleBuilt.SetEquals(EligibleMods());
    }

    // ------------------------------------------------------------------------------------------------- server ----

    // The server role: a dedicated server, or a client while it hosts (its server world runs here). A client in the
    // menu or joined to another machine (REMOTE) has no server world: its only peer is the remote server, never a
    // client of ours. The hosted server world's session number tells hosted games apart.
    internal static bool RequiresBuffAdmission()
    {
        if (!Content.GameDataAvailable) return false;
        try
        {
            var room = Content.Buffs.GetBudget();
            if (room.Ok) return room.Budget.KilnUsed != 0 || room.Budget.Reserved != 0;
        }
        catch (KilnUnavailableException) { }
        return Content.Buffs.Definitions().Count != 0;
    }

    internal static TimeSpan ContentAdmissionDeadline => NetAdmission.MaxDeadline;
    private static IDisposable? _contentAdmission;
    private static readonly Dictionary<uint, AdmissionHold> ContentHolds = new();
    /// <summary>The decider lives only while added buffs need the join check: any decider puts the gate in "hold all"
    /// (every Kiln client held until Kiln.Network lets it in), which a server without added buffs has no need for.</summary>
    private static void EnsureContentAdmission()
    {
        if (!ServerRole || ((NetNative.ReadStatus()?.Roles ?? 0) & NetNative.RoleServer) == 0) return;
        bool required;
        try
        {
            required = RequiresBuffAdmission();
        }
        catch (Exception)
        {
            required = true;  // cannot tell: keep the check, as before
        }
        if (!required)
        {
            if (_contentAdmission != null && Game.IsTickThread) DropContentAdmission();
            return;
        }
        if (_contentAdmission != null) return;
        _contentAdmission = NetAdmission.OnJoin("kiln.content", DecideJoin);
    }

    internal const string HoldReason = "Waiting for this game's answer to the server's content and added-buff check";
    internal const string HoldTimeoutRefusal = "Your game did not answer this server's content and added-buff check in time. " +
                                               "Try joining again; if it happens again, update Kiln on your game and on the server.";

    /// <summary>The join decision (tick thread): a Kiln client that answers while held (<see cref="HeldAnswerProperty"/>) is held
    /// until its answer: a refusal refuses it at the join, a deferral or an applied state lets it in. An older client is not
    /// held: it applies the state once its world runs and could not answer before (a hold on it only ended at its deadline,
    /// refused); a failure of that later apply refuses it then (<see cref="OnAck"/>).</summary>
    internal static AdmissionHold? DecideJoin(NetPeer peer)
    {
        if (!peer.HasChannel(ChannelName) || !RequiresBuffAdmission()) return null;
        if (ContentHolds.Remove(peer.Id, out var previous)) previous.End();
        if (!AnswersWhileHeld(peer))
        {
            Log(LogLevel.Info, $"{peer.Name} (0x{peer.Id:x}): its Kiln answers the content and added-buff check only once its world runs: " +
                               "not held for it; a failure then refuses it");
            return null;
        }
        var hold = NetAdmission.HoldPeer(peer, "kiln.content", HoldReason, ContentAdmissionDeadline, HoldTimeoutRefusal);
        if (!hold.Ended) ContentHolds[peer.Id] = hold;
        return hold;
    }

    internal static bool AnswersWhileHeld(NetPeer peer) => peer.Properties.TryGetValue(HeldAnswerProperty, out var v) && v == "1";

    private static string BalanceCapability()
    {
        var table = Content.GD;
        if (table == null || table->Status == null) return "";
        try
        {
            using var doc = JsonDocument.Parse(Content.GameDataStatus());
            var root = doc.RootElement;
            return root.TryGetProperty("ready", out var ready) && ready.ValueKind == JsonValueKind.True &&
                   root.TryGetProperty("sections", out var sections) && sections.TryGetProperty("balance", out var balance) &&
                   balance.TryGetProperty("available", out var available) && available.ValueKind == JsonValueKind.True &&
                   balance.TryGetProperty("count", out var count) && count.TryGetInt32(out var n) && n == 1 ? "1" : "";
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException) { return ""; }
    }

    private static bool BalanceUnsupported(NetPeer peer) => _hasBalanceChanges && peer.Properties.GetValueOrDefault(BalanceProperty) != "1";
    private static Export? ExportFor(NetPeer peer) => peer.Properties.GetValueOrDefault(BalanceProperty) == "1" ? _export : _withoutBalance;
    private static uint _serverSession;
    private static bool _serving;

    /// <summary>Whether this process serves content states now (dedicated server, or a hosting client).</summary>
    internal static bool ServerRole => !Kiln.Client.IsClient || Kiln.Client.IsHosting;

    /// <summary>Drops everything the server side holds (the state, which peer has which parts). Under no lock.</summary>
    /// <summary>The join decider and its holds go (tick thread).</summary>
    private static void DropContentAdmission()
    {
        _contentAdmission?.Dispose(); _contentAdmission = null;
        foreach (var hold in ContentHolds.Values) hold.End();
        ContentHolds.Clear();
    }

    private static void ResetServer(string why)
    {
        DropContentAdmission();

        int peers;
        lock (Sent)
        {
            peers = Sent.Count + Sending.Count;
            ClearPeersLocked();
        }
        var had = _export != null;
        _export = _withoutBalance = null;
        _hasBalanceChanges = false;
        _exportAt = default;
        _exportRevisionBuilt = null;
        _marksBuilt = -1;
        _eligibleBuilt = null;
        _sameBuilds = 0;
        _balancePromptAt = default;
        if (had || peers > 0) Log(LogLevel.Info, $"content sync: {why}: the served state and {peers} peer record(s) dropped");
    }

    private static void ServerTick(ulong step)
    {
        var role = ServerRole;
        var session = Kiln.Client.IsClient ? Kiln.Client.ServerWorldSession : 0u;
        if (!role || session != _serverSession)
        {
            if (_serving || session != _serverSession)
                ResetServer(!role ? "no server world here (menu or joined to another server)" : "a new hosted world");
            _serverSession = session;
            _serving = role;
            if (!role) return;
        }
        _serving = true;
        // A balance change seen at this step is due now, at most once a second (armed here: an early return below waits too)
        var balanceDue = BalanceTable() != null && _balanceSeen != _balanceExported && Clock() >= _balancePromptAt;
        if (balanceDue) _balancePromptAt = Clock().AddSeconds(1);
        EnsureContentAdmission();
        var peers = Network.Peers;
        MissingItems.Prune(peers);  // what a connection said it lacks ends with the connection
        foreach (var entry in ContentHolds.ToArray())
            if (entry.Value.Ended || !peers.Any(p => p.Id == entry.Key))
            {
                ContentHolds.Remove(entry.Key);
                entry.Value.End();
            }
        if (_channel is null || peers.Count == 0 || !peers.Any(p => p.State is NetPeerState.Ready or NetPeerState.Vanilla))
        {
            lock (Sent) ClearPeersLocked();
            return;
        }
        if (!Content.Available || !HasExport) return;
        var st = Content.Status();
        if (st is not { Ready: true }) return;  // the registries are not loaded yet (players cannot be in game either)
        var settings = SyncSettings.Current;
        // A Kiln-only template added (a hot load) is due at once: until a client acks a state built after it, kiln.net keeps
        // that template's entities from it (docs/kiln/network.md "Clients without Kiln").
        var templates = NetEngine.KilnTemplateCount;
        // value-only changes (no new field, same generation) go out once 10 s passed since the last build, and only when kiln-content's
        // export revision says the export changed (host10s; without the revision: every 10 s, as before); a balance change
        // (kiln-content's balance revision moved) at once, coalesced to one export per step and at most one a second
        var lookAt = Clock();
        var prompt = _export is null || _export.Generation != st.Generation || _export.Changed != st.Changed ||
                     _export.MaxKiB != settings.MaxContentKiB || _export.SendContent != settings.SendContent ||
                     _export.KilnTemplates != templates || balanceDue;
        var due = prompt || (lookAt - _exportAt >= ExportGap && ExportMayHaveChanged(lookAt));
        if (due)
        {
            _exportAt = _sourcesAt = lookAt;
            // Read before the export: a change made while it is built moves the revision past this one and goes next.
            // A failed build has not served this revision: keep it pending for the next rate-capped retry.
            var balanceRevision = _balanceTable != null ? _balanceSeen = _balanceTable->BalanceRevision() : _balanceSeen;
            var exportRevision = ExportRevision();
            var marks = Marked.Version;
            var before = _export;
            if (Build(st, templates))
            {
                _balanceExported = balanceRevision;
                _exportRevisionBuilt = exportRevision;
                _marksBuilt = marks;
                if (!prompt) NoteSameBuild(before, exportRevision);
            }
        }
        var e = _export;
        if (e is null) return;
        var host = Kiln.Client.IsClient && Kiln.Client.IsHosting ? Kiln.Client.LocalPlayer : EntityId.None;
        var now = Clock();
        lock (Sent)
        {
            foreach (var p in peers)
            {
                if (p.State is not (NetPeerState.Ready or NetPeerState.Vanilla)) continue;
                if (!host.IsNone && p.Player == host)
                {
                    BalanceUnsynced.Remove(p.Id);
                    Sent[p.Id] = e.StateId;  // the host's own client shares this process's registries
                    DeliveryLocked(p, e, Clock()).Answered = true;
                    continue;
                }
                if (BalanceUnsupported(p))
                {
                    BalanceUnsynced[p.Id] = p;
                    if (BalanceWarned.Add(p)) Log(LogLevel.Warn, $"content sync: {p.Name} (0x{p.Id:x}): balance not synchronized: this peer did not announce {BalanceProperty}: 1; balance changes are not sent (no automatic kick)");
                }
                else BalanceUnsynced.Remove(p.Id);
                if (p.State == NetPeerState.Ready && p.HasChannel(ChannelName) && ExportFor(p) is { } served) DeliverLocked(p, served, now);
            }
            foreach (var gone in Sent.Keys.Where(k => !peers.Any(p => p.Id == k)).ToList()) Sent.Remove(gone);
            foreach (var gone in Sending.Keys.Where(k => !peers.Any(p => p.Id == k)).ToList()) Sending.Remove(gone);
            foreach (var gone in Deliveries.Keys.Where(k => !peers.Any(p => p.Id == k)).ToList()) Deliveries.Remove(gone);
            foreach (var gone in BalanceUnsynced.Keys.Where(k => !peers.Any(p => p.Id == k && ReferenceEquals(p, BalanceUnsynced[k]))).ToList()) BalanceUnsynced.Remove(gone);
            BalanceWarned.RemoveWhere(p => !peers.Any(current => ReferenceEquals(current, p)));
        }
    }

    private static void ClearPeersLocked()
    {
        Sent.Clear();
        Sending.Clear();
        Deliveries.Clear();
        BalanceUnsynced.Clear();
        BalanceWarned.Clear();
        MissingItems.Clear();
    }

    /// <summary>The delivery of export <paramref name="e"/> (its state) to this connection, made when there is none. A new
    /// connection under a peer id an earlier one had starts over: what kiln.net took for the earlier one is not this one's. Under
    /// the Sent lock.</summary>
    private static Delivery DeliveryLocked(NetPeer p, Export e, DateTime now)
    {
        if (Deliveries.TryGetValue(p.Id, out var d) && ReferenceEquals(d.Peer, p) && d.StateId == e.StateId)
        {
            d.Served = e;  // the same document; a later build of it may count more Kiln-only templates
            return d;
        }
        if (d is not null && !ReferenceEquals(d.Peer, p))
        {
            Sent.Remove(p.Id);
            Sending.Remove(p.Id);
        }
        return Deliveries[p.Id] = new Delivery(p, e) { HandedAt = now };
    }

    /// <summary>One server tick of the served state <paramref name="e"/> toward <paramref name="p"/>: its next parts until
    /// kiln.net took them all; then, until the peer answers it, the parts it asked for, and the whole state again when no answer
    /// came in time (at most <see cref="MaxSends"/> sends). Under the Sent lock, tick thread.</summary>
    private static void DeliverLocked(NetPeer p, Export e, DateTime now)
    {
        var d = DeliveryLocked(p, e, now);
        if (d.Answered)
        {
            Sending.Remove(p.Id);
            Sent[p.Id] = e.StateId;  // answered: what kiln.net still has to take of it is not needed
            return;
        }
        if (!Sent.TryGetValue(p.Id, out var have) || have != e.StateId)
        {
            if (!Send(p, e, d.Sends)) return;
            Sent[p.Id] = e.StateId;
            d.HandedAt = now;
            d.Sends++;
            return;  // parts asked for meanwhile (ones that went before the rest) go at the next tick
        }
        if (d.Asked.Count > 0)
        {
            SendAsked(p, e, d);
            return;
        }
        var wait = AnswersWhileHeld(p) ? AnswerWaitHeld : AnswerWaitOlder;
        if (now - d.HandedAt < wait || d.GaveUp) return;
        if (d.Sends >= MaxSends)
        {
            d.GaveUp = true;
            Log(LogLevel.Warn, $"content state {e.StateId:x8}: {p.Name} (0x{p.Id:x}) did not answer it after {d.Sends} send(s), {wait.TotalSeconds:0} s apart: " +
                               "not sent again (a request from its game, a new state or a new connection sends it again)");
            return;
        }
        Log(LogLevel.Warn, $"content state {e.StateId:x8}: no answer from {p.Name} (0x{p.Id:x}) {wait.TotalSeconds:0} s after its {e.Parts.Length} part(s) went: " +
                           $"sending it again ({d.Sends + 1} of at most {MaxSends})");
        Sent.Remove(p.Id);
        Sending.Remove(p.Id);
        d.Asked.Clear();  // every part goes again
        if (Send(p, e, d.Sends))
        {
            Sent[p.Id] = e.StateId;
            d.HandedAt = now;
            d.Sends++;
        }
    }

    /// <summary>The parts <paramref name="p"/> asked for (at most PartsPerTick per call). Under the Sent lock.</summary>
    private static void SendAsked(NetPeer p, Export e, Delivery d)
    {
        var sent = 0;
        while (d.Asked.Count > 0 && sent < PartsPerTick)
        {
            var i = d.Asked.Min;
            if (i >= e.Parts.Length)
            {
                d.Asked.Remove(i);
                continue;
            }
            if (!_channel!.SendTo(p, PartOf(e, i)))
            {
                Log(LogLevel.Warn, $"content state {e.StateId:x8}: sending part {i + 1}/{e.Parts.Length} again to {p.Name} failed; retrying at the next tick");
                return;
            }
            d.Asked.Remove(i);
            sent++;
        }
        d.HandedAt = Clock();  // its answer is due from now
        if (d.Asked.Count == 0) Log(LogLevel.Info, $"content state {e.StateId:x8}: the part(s) {p.Name} asked for went again");
    }

    private static PartMsg PartOf(Export e, int i) =>
        new(Format, e.StateId, e.Generation, (uint)e.RawLength, e.Fields, (ushort)i, (ushort)e.Parts.Length, CodecDeflate, e.Parts[i]);

    /// <summary>A client's request for the parts of a state it lacks (tick thread): queued when it is the state served now, the
    /// parts that went already (those still on their way come anyway), at most <see cref="MaxResendRequests"/> per state.</summary>
    private static void OnResend(ResendMsg m, NetContext ctx)
    {
        var p = ctx.Sender;
        if (ExportFor(p) is not { } e || e.StateId != m.StateId || e.NotSynced != null || m.Parts != e.Parts.Length) return;
        lock (Sent)
        {
            // while its parts still go, the ones already sent can be asked for (they go once the rest went); later ones come anyway
            var whole = Sent.TryGetValue(p.Id, out var have) && have == e.StateId;
            var next = Sending.TryGetValue(p.Id, out var prog) && prog.StateId == e.StateId ? prog.Next : -1;
            if (!whole && next < 0) return;
            if (!Deliveries.TryGetValue(p.Id, out var d) || !ReferenceEquals(d.Peer, p) || d.StateId != e.StateId) return;  // not this connection's
            if (d.Requests >= MaxResendRequests)
            {
                if (d.Requests++ == MaxResendRequests)
                    Log(LogLevel.Warn, $"content state {e.StateId:x8}: {p.Name} (0x{p.Id:x}) asked for parts again {MaxResendRequests} times: further requests ignored");
                return;
            }
            d.Requests++;
            var before = d.Asked.Count;
            foreach (var part in m.Missing)
                if (part < e.Parts.Length && (whole || part < next)) d.Asked.Add(part);
            d.GaveUp = false;
            d.Answered = false;  // it lacks parts: what it answered was not of this state whole
            if (d.Asked.Count > before)
                Log(LogLevel.Info, $"content state {e.StateId:x8}: {p.Name} (0x{p.Id:x}) lacks {m.Missing.Count} of its {e.Parts.Length} part(s) " +
                                   $"({Ranges(m.Missing)}): sending them again");
        }
    }

    /// <summary>"3-5, 9": part numbers (1-based, as the logs count them) as ranges, the first few.</summary>
    internal static string Ranges(IEnumerable<ushort> parts)
    {
        var list = parts.Distinct().OrderBy(x => x).ToList();
        var outp = new List<string>();
        var i = 0;
        while (i < list.Count && outp.Count < 8)
        {
            var j = i;
            while (j + 1 < list.Count && list[j + 1] == list[j] + 1) j++;
            outp.Add(i == j ? $"{list[i] + 1}" : $"{list[i] + 1}-{list[j] + 1}");
            i = j + 1;
        }
        return string.Join(", ", outp) + (i < list.Count ? ", ..." : "");
    }

    /// <summary>A build for a moved export revision whose document came out the same costs what every periodic export cost before
    /// host10s: logged once per session after six in a row, so a player's log shows a revision that keeps moving.</summary>
    private static void NoteSameBuild(Export? before, ulong? exportRevision)
    {
        if (exportRevision is null || before is null || _export is null) return;
        _sameBuilds = before.RawId == _export.RawId && before.StateId == _export.StateId ? _sameBuilds + 1 : 0;
        if (_sameBuilds < 6 || _sameBuildsLogged) return;
        _sameBuildsLogged = true;
        Log(LogLevel.Info, "content sync: kiln-content's export revision moved 6 times in a row without changing the document (a value " +
                           "set and set back, or a definition defined again as it was); each move costs one build of the document (logged once)");
    }

    private static bool Build(ContentStatus st, uint templates)
    {
        var sw = System.Diagnostics.Stopwatch.StartNew();
        var json = ExportJson(Kinds, out var rc);
        if (json is null)
        {
            Log(LogLevel.Warn, $"content export failed: {ContentNative.Message(rc)}");
            return false;
        }
        json = WithoutMachineLocal(json, MachineLocal(), out _);
        var eligible = EligibleMods();
        json = WithDefinitions(json, eligible, out var defCount);
        json = WithPrograms(json, out var programCount);
        json = WithItemIndex(json);  // last: the one part a client can go without, left out when it alone passes maxContentKiB
        var filtered = WithoutBalance(json, out var balanceFields);
        _export = BuildExport(json, st, templates, _export, defCount, programCount, sw);
        _hasBalanceChanges = balanceFields != 0;
        _withoutBalance = filtered != json ? BuildExport(filtered, st, templates, _withoutBalance, defCount, programCount, sw) : _export;
        _eligibleBuilt = eligible;
        return true;
    }

    // Same wire format and delivery machinery for both peer views; unsupported peers get only the non-balance content.
    private static Export BuildExport(string json, ContentStatus st, uint templates, Export? previous, int defCount, int programCount,
        System.Diagnostics.Stopwatch sw)
    {
        var exportMs = sw.Elapsed.TotalMilliseconds;
        var raw = Encoding.UTF8.GetBytes(json);
        var settings = SyncSettings.Current;
        var id = Fnv(raw);
        if (previous is { } old && old.RawId == id && old.MaxKiB == settings.MaxContentKiB && old.SendContent == settings.SendContent)
        {
            var unchanged = new Export
            {
                StateId = old.StateId, RawId = id, Generation = st.Generation, Changed = st.Changed, Fields = old.Fields,
                RawLength = old.RawLength, Parts = old.Parts, NotSynced = old.NotSynced, MaxKiB = old.MaxKiB, SendContent = old.SendContent,
                KilnTemplates = templates,
            };
            // The same document with more Kiln-only templates: they came from a mod the server sends nothing of (a client has
            // it or not). A client that acked this document has all it can get.
            if (templates != old.KilnTemplates) ClearAcked(old.StateId, templates);
            return unchanged;
        }
        uint fields = 0;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("@fields", out var f)) fields = f.GetUInt32();
        }
        catch (JsonException)
        {
        }
        string? notSynced = null;
        byte[][] parts = [];
        if (!settings.SendContent) notSynced = "the server does not send its content (sendContent is off)";
        else if (raw.Length > settings.MaxContentKiB * 1024)
            notSynced = $"the server's content changes are {raw.Length / 1024} KiB, over its limit of {settings.MaxContentKiB} KiB (maxContentKiB)";
        else
        {
            var packed = Compress(raw);
            var partBytes = PartSize();
            var n = (packed.Length + partBytes - 1) / partBytes;
            if (n > MaxParts) notSynced = $"the server's content changes are too big ({packed.Length / 1024} KiB compressed)";
            else
            {
                n = Math.Max(1, n);
                parts = new byte[n][];
                for (var i = 0; i < n; i++)
                {
                    var off = i * partBytes;
                    parts[i] = packed.AsSpan(off, Math.Min(partBytes, packed.Length - off)).ToArray();
                }
            }
        }
        var built = new Export
        {
            StateId = notSynced is null ? id : id ^ 0x5EED5EEDu, RawId = id, Generation = st.Generation, Changed = st.Changed,
            Fields = fields, RawLength = raw.Length, Parts = parts, NotSynced = notSynced, MaxKiB = settings.MaxContentKiB,
            SendContent = settings.SendContent, KilnTemplates = templates,
        };
        var compressed = parts.Sum(p => p.Length);
        Log(notSynced is null ? LogLevel.Info : LogLevel.Warn,
            $"content state {built.StateId:x8}: {fields} change(s), {defCount} definition(s), {programCount} program(s) (generation {st.Generation}), {raw.Length / 1024.0:F1} KiB JSON -> " +
            $"{compressed / 1024.0:F1} KiB deflate in {parts.Length} part(s); export {exportMs:F1} ms, total {sw.Elapsed.TotalMilliseconds:F1} ms" +
            (notSynced is null ? "" : $"; NOT SENT: {notSynced}"));
        return built;
    }

    private static string WithoutBalance(string json, out int fields)
    {
        fields = 0;
        using var doc = JsonDocument.Parse(json);
        var root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("balance", out var balance) ||
            balance.ValueKind != JsonValueKind.Object) return json;
        foreach (var entry in balance.EnumerateObject())
            if (entry.Value.ValueKind == JsonValueKind.Object)
                fields += entry.Value.EnumerateObject().Count(p => !p.Name.StartsWith('@'));
        // Native export and WithDefinitions/WithPrograms produce compact JSON. Keep every other property's raw value:
        // reserializing it would escape UTF-8 names/HTML and change unsupported peers' hashes on balance-only edits.
        using var bytes = new MemoryStream();
        using (var writer = new Utf8JsonWriter(bytes))
        {
            writer.WriteStartObject();
            foreach (var property in root.EnumerateObject())
            {
                if (property.NameEquals("balance")) continue;
                writer.WritePropertyName(property.Name);
                if (property.NameEquals("@fields")) writer.WriteNumberValue(Math.Max(0, property.Value.GetInt32() - fields));
                else writer.WriteRawValue(property.Value.GetRawText(), skipInputValidation: true);
            }
            writer.WriteEndObject();
        }
        return Encoding.UTF8.GetString(bytes.GetBuffer(), 0, (int)bytes.Length);
    }

    // ---- machine-local fields: a clone's fields only the machine that draws reads ----

    private static readonly MachineLocalFields Marked = new();

    /// <summary>Marks one field of a clone as machine-local: only the machine that draws reads it, so each machine keeps its own value. The server leaves it
    /// out of what it sends, and a client's matchServer does not put its own back; the clone's other fields sync as any. Kiln.Blocks marks the model and
    /// the graph of a held model with moving parts, which only a machine that cooked has (Items/AnimatedHeld.cs). Nothing else is marked.</summary>
    internal static void MarkMachineLocal(string section, Guid clone, string path) => Marked.Add(section, clone, path);

    /// <summary>What is marked now (a copy).</summary>
    internal static MachineLocalFields MachineLocal() => Marked.Copy();

    /// <summary>Server: the exported document without the machine-local fields (an entry left with nothing is left out, and <c>@fields</c> follows).
    /// With none of them in it, the document is returned as it was, byte for byte. Pure (tests).
    /// A clone's definition in a section's <c>add</c> list keeps the fields: a definition only gives a clone its fields while the client has none of its
    /// own, and stripped it would leave a clone the server defined first with its base's values until the client's mod defines it.</summary>
    internal static string WithoutMachineLocal(string json, MachineLocalFields marks, out int removed)
    {
        removed = 0;
        if (marks.IsEmpty || JsonNode.Parse(json) is not JsonObject doc) return json;
        foreach (var (section, node) in doc.ToList())
        {
            if (node is not JsonObject sec) continue;
            foreach (var (id, body) in sec.ToList())
            {
                if (body is not JsonObject b) continue;
                foreach (var key in b.Select(x => x.Key).Where(k => !k.StartsWith('@') && marks.Has(section, id, k)).ToList())
                {
                    b.Remove(key);
                    removed++;
                }
                if (b.All(x => x.Key.StartsWith('@'))) sec.Remove(id);
            }
        }
        if (removed == 0) return json;
        if (doc["@fields"] is JsonValue f && f.TryGetValue<int>(out var n)) doc["@fields"] = Math.Max(0, n - removed);
        return doc.ToJsonString();
    }

    // ---- definitions (A5): new items / recipes of mods with "clients": "kiln" (and placeholders) ----

    private static readonly Dictionary<string, (string Dir, bool Kiln)> ClientsCache = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>The mod's manifest says <c>"clients": "kiln"</c>: Kiln clients get its definitions from the server and
    /// do not need the mod. (Default from <c>side</c>: server -> none, client / both -> mod.)</summary>
    internal static bool ClientsKiln(string? modId)
    {
        if (string.IsNullOrEmpty(modId)) return false;
        var e = Kiln.Mods.All.FirstOrDefault(m => string.Equals(m.Id, modId, StringComparison.OrdinalIgnoreCase));
        if (e is null) return false;
        if (ClientsCache.TryGetValue(modId, out var c) && c.Dir == e.Directory) return c.Kiln;
        var kiln = false;
        try
        {
            // ModInfo.Clients once the manifest field reaches Kiln.Api; until then the manifest itself
            var prop = e.Info?.GetType().GetProperty("Clients");
            if (prop?.GetValue(e.Info) is { } v) kiln = string.Equals(v.ToString(), "kiln", StringComparison.OrdinalIgnoreCase);
            else
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(Path.Combine(ModFiles.ContentDirectory(e.Directory), "kiln.mod.json")),
                    new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
                kiln = doc.RootElement.TryGetProperty("clients", out var cl) && cl.ValueKind == JsonValueKind.String &&
                       string.Equals(cl.GetString(), "kiln", StringComparison.OrdinalIgnoreCase);
            }
        }
        catch (Exception)
        {
            kiln = false;
        }
        ClientsCache[modId] = (e.Directory, kiln);
        return kiln;
    }

    /// <summary>The current managed definition eligibility, copied once for the whole build.</summary>
    private static HashSet<string> EligibleMods()
    {
        var eligible = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (NewContent.Available)
            foreach (var mod in Kiln.Mods.All)
                if (ClientsKiln(mod.Id)) eligible.Add(mod.Id);
        return eligible;
    }

    /// <summary>Server: adds <c>"@definitions"</c> using the eligibility snapshot this build records.</summary>
    private static string WithDefinitions(string json, IReadOnlySet<string> eligible, out int count)
    {
        count = 0;
        if (!NewContent.Available) return json;
        var send = NewContent.Definitions()
            .Where(d => d.State != "orphaned" && d.DefinitionJson != null && d.Worlds.Contains("server") && (d.IsPlaceholder || d.Mod is { } mod && eligible.Contains(mod)))
            .ToList();
        if (send.Count == 0) return json;
        if (JsonNode.Parse(json) is not JsonObject doc) return json;
        var arr = new JsonArray();
        foreach (var d in send)
        {
            if (JsonNode.Parse(d.DefinitionJson!) is not JsonObject body) continue;
            // a PNG icon is a file on the server: clients show the base's (or the item:<name>) icon
            if (body["icon"] is JsonValue iv && iv.TryGetValue<string>(out var icon) && icon.EndsWith(".png", StringComparison.OrdinalIgnoreCase))
                body.Remove("icon");
            arr.Add(new JsonObject { ["kind"] = d.Kind == ContentKind.Items ? "item" : "recipe", ["mod"] = d.Mod, ["definition"] = body });
        }
        count = arr.Count;
        doc["@definitions"] = arr;
        return doc.ToJsonString();
    }

    private static bool _indexCapLogged, _indexRoomLogged;

    /// <summary>Server (null-item): adds <c>"@kilnItems"</c>, the index of the items this server defines, which a Kiln client lacking one
    /// answers with the null item on the real item's own base and names in its tooltip (<see cref="ItemIndex"/>).</summary>
    private static string WithItemIndex(string json)
    {
        if (!NewContent.Available) return json;
        var index = ItemIndex.Build(NewContent.Definitions(), ItemCatalog.Ships,
            static name => Items.Lookup(name) is { } i && string.Equals(i.Name, name, StringComparison.OrdinalIgnoreCase) ? i.Id.Value : null,
            static id => Kiln.Mods.Get(id)?.Name, out var dropped);
        if (dropped > 0 && !_indexCapLogged)
        {
            _indexCapLogged = true;
            Log(LogLevel.Warn, $"content sync: the server defines {dropped + ItemIndex.MaxRows} items; the item index lists the first {ItemIndex.MaxRows} (clients show the rest without a name)");
        }
        var max = (long)SyncSettings.Current.MaxContentKiB * 1024;
        var result = WithIndexInRoom(json, index, max, out var left);
        if (left && !_indexRoomLogged)
        {
            _indexRoomLogged = true;
            Log(LogLevel.Warn, $"content sync: the item index would take the document over maxContentKiB ({max / 1024} KiB): it is left out, and clients " +
                               "show the items they lack without their names (logged once)");
        }
        return result;
    }

    /// <summary>The document with <paramref name="index"/> as <c>"@kilnItems"</c>, unless that takes it over <paramref name="maxBytes"/>
    /// (UTF-8, the content limit BuildExport checks). The index is the one part a client can go without (its missing items then show
    /// without their names, on a sword), so it never makes a server's content too big to send where the document alone fits.
    /// <paramref name="left"/>: the index was left out of a document that fits without it.</summary>
    internal static string WithIndexInRoom(string json, JsonObject? index, long maxBytes, out bool left)
    {
        left = false;
        if (index is null || JsonNode.Parse(json) is not JsonObject doc) return json;
        doc[ItemIndex.Key] = index;
        var with = doc.ToJsonString();
        if (Encoding.UTF8.GetByteCount(with) <= maxBytes) return with;
        left = Encoding.UTF8.GetByteCount(json) <= maxBytes;
        return json;
    }

    /// <summary>Server: adds <c>"@programs"</c>, the new Impact programs the document's definitions name (SyncPrograms).</summary>
    private static string WithPrograms(string json, out int count)
    {
        count = 0;
        if (JsonNode.Parse(json) is not JsonObject doc) return json;
        count = SyncPrograms.Add(doc);
        return count > 0 ? doc.ToJsonString() : json;
    }

    /// <summary>Client: defines the server's definitions as the sync owner (skipping GUIDs this game defines itself).</summary>
    private static (int Defined, int Local, List<string> Errors) DefineFromServer(JsonObject server)
    {
        var errors = new List<string>();
        var t = Content.T;
        if (!ContentNative.Has(t, 4) || t->UndefineOwner == null) return (0, 0, errors);
        t->UndefineOwner(_owner);  // the previous server state's definitions are set aside, the current ones adopted again
        if (server["@definitions"] is not JsonArray arr || arr.Count == 0) return (0, 0, errors);
        var local = NewContent.Definitions().Where(d => d.Owner != "server sync" && d.State != "orphaned").Select(d => d.Guid).ToHashSet();
        int defined = 0, skipped = 0;
        foreach (var n in arr.OfType<JsonObject>().OrderBy(o => (string?)o["kind"] == "item" ? 0 : 1))
        {
            if (n["definition"] is not JsonObject body || !Guid.TryParse((string?)body["guid"], out var g)) continue;
            if (local.Contains(g))
            {
                skipped++;
                continue;
            }
            try
            {
                NewContent.Define((string?)n["kind"] == "recipe" ? ContentKind.Recipes : ContentKind.Items, (JsonObject)body.DeepClone(), _owner);
                defined++;
            }
            catch (Exception e) when (e is ArgumentException or NotSupportedException)
            {
                errors.Add($"definition {(string?)body["name"]}: {e.Message}");
            }
        }
        return (defined, skipped, errors);
    }

    /// <summary>Compressed bytes per part: one frame (kiln.net's max frame minus the DATA and part headers).</summary>
    private static int PartSize()
    {
        var max = (int)Math.Max(1024, Network.Status.MaxFrame);
        return Math.Clamp(max - 64, 512, PartBytes);
    }

    /// <summary>Sends the next parts of <paramref name="e"/> to <paramref name="p"/> (at most PartsPerTick per call);
    /// true when kiln.net took every part (the peer has the state once it answers it). <paramref name="sends"/>: how often
    /// the state went to this peer before. Under the Sent lock.</summary>
    private static bool Send(NetPeer p, Export e, int sends)
    {
        NetEngine.PeerAwaitsDefinitions(p);
        if (e.NotSynced is { } why)
            return _channel!.SendTo(p, new PartMsg(Format, e.StateId, e.Generation, (uint)e.RawLength, e.Fields, 0, 0, 0, Encoding.UTF8.GetBytes(why)));
        var from = Sending.TryGetValue(p.Id, out var prog) && prog.StateId == e.StateId ? prog.Next : 0;
        var to = Math.Min(e.Parts.Length, from + PartsPerTick);
        for (var i = from; i < to; i++)
            if (!_channel!.SendTo(p, PartOf(e, i)))
            {
                Log(LogLevel.Warn, $"content state {e.StateId:x8}: sending part {i + 1}/{e.Parts.Length} to {p.Name} failed; retrying at the next tick");
                Sending[p.Id] = (e.StateId, i);
                return false;
            }
        if (to < e.Parts.Length)
        {
            Sending[p.Id] = (e.StateId, to);
            return false;
        }
        Sending.Remove(p.Id);
        Log(LogLevel.Info, $"content state {e.StateId:x8} ({e.Fields} change(s), {e.Parts.Sum(x => x.Length)} bytes in {e.Parts.Length} part(s)) " +
                           $"{(sends == 0 ? "sent" : "sent again")} to {p.Name}: delivered once its game answers");
        return true;
    }

    /// <summary>The one error a Kiln client before 0.2.0-dev.30 reports for a state with programs (a StatusBlock's, any
    /// clone with a program) although it applied the state whole: kiln.abilities' program_refresh answers WRONG_THREAD (4)
    /// on a joined client, which runs no Impact programs (<see cref="SyncPrograms.RefreshProblem"/>).</summary>
    internal const string OlderClientProgramRefresh = "kiln.abilities did not register the programs (4)";

    /// <summary>An older Kiln client's failed ack whose only error is <see cref="OlderClientProgramRefresh"/>: its apply
    /// was whole (any other error, or a native apply failure, adds an error of its own), so it counts as applied. Without
    /// this a client before 0.2.0-dev.30 was refused by a server with a StatusBlock, at the join or at a hot load. Pure (tests).</summary>
    internal static bool OlderClientAppliedWhole(AckMsg a, NetPeer sender) =>
        a.Result == 1 && a.Errors == 1 && a.Detail == OlderClientProgramRefresh && !AnswersWhileHeld(sender);

    private static void OnAck(AckMsg a, NetContext ctx)
    {
        Export current;
        lock (Sent)
        {
            // An answer of this connection's delivery, checked against the export that delivery carries (the per-peer one: with
            // or without balance) while it is still served; not the global export, nor the one the peer would get now.
            if (!Deliveries.TryGetValue(ctx.Sender.Id, out var d) || !ReferenceEquals(d.Peer, ctx.Sender) || d.StateId != a.StateId ||
                !ServedNow(d.Served)) return;
            current = d.Served;
            d.Answered = true;
            if (a.Result != AckDeferred) d.Applied = a.Result is 0 or 2 || OlderClientAppliedWhole(a, ctx.Sender);
        }
        if (OlderClientAppliedWhole(a, ctx.Sender))
        {
            Log(LogLevel.Info, $"{ctx.Sender.Name}: content state {a.StateId:x8}: its older Kiln reports \"{a.Detail}\", " +
                               "which a joined game answers for programs it never runs: taken as applied");
            a = a with { Result = 0, Errors = 0, Detail = "" };
        }
        var what = a.Result switch
        {
            0 => _export is { } full && full.StateId != current.StateId ? "applied (balance omitted)" : "applied", 1 => "FAILED", 2 => "skipped (hosting)", 3 => "refused", AckDeferred => "received while joining (applied once its world runs)",
            _ => $"result {a.Result}",
        };
        Log(a.Result is 0 or 2 or AckDeferred ? LogLevel.Info : LogLevel.Warn,
            $"{ctx.Sender.Name}: content state {a.StateId:x8} {what}: {a.Applied} change(s), {a.Reset} local reset, {a.Errors} error(s) in {a.Millis} ms" +
            (a.Detail.Length > 0 ? $"; {a.Detail}" : ""));
        if (a.Result == AckDeferred)
        {
            // held at the join: its world cannot run before it is let in, nor its registries load. Its apply then decides.
            if (ContentHolds.Remove(ctx.Sender.Id, out var held)) held.End();
            return;
        }
        if (a.Result is not (0 or 2))
        {
            var required = RequiresBuffAdmission();
            if (ContentHolds.Remove(ctx.Sender.Id, out var refused))
            {
                if (required) refused.Refuse(a.Detail); else refused.End();
            }
            else if (required) NetAdmission.RefusePeer(ctx.Sender, a.Detail, "kiln.content");
            return;
        }
        if (ContentHolds.Remove(ctx.Sender.Id, out var accepted)) accepted.End();
        NetEngine.PeerHasDefinitions(ctx.Sender, current.KilnTemplates);
    }

    /// <summary>Clears the clients whose last ack was of <paramref name="stateId"/>, now that it is known to cover
    /// <paramref name="templates"/> Kiln-only templates. Tick thread.</summary>
    private static void ClearAcked(uint stateId, uint templates)
    {
        foreach (var p in Network.Peers)
        {
            if (p.State != NetPeerState.Ready) continue;
            uint? applied;
            lock (Sent) applied = AppliedStateLocked(p);  // a peer without balance applied its document too: it has its templates
            if (applied == stateId) NetEngine.PeerHasDefinitions(p, templates);
        }
    }

    /// <summary>Whether <paramref name="e"/>'s state is one served now: the whole document or the one without balance.</summary>
    private static bool ServedNow(Export e) => e.StateId == _export?.StateId || e.StateId == _withoutBalance?.StateId;

    // ------------------------------------------------------------------------------------------------- client ----

    private static void OnPart(PartMsg m, NetContext ctx)
    {
        if (m.Format != Format)
        {
            Log(LogLevel.Warn, $"content format {m.Format} from the server is not supported ({Format}); ignored");
            return;
        }
        if (Kiln.Client.IsClient && Kiln.Client.IsHosting)
        {
            if (m.Part == 0) Answer(new AckMsg(m.StateId, 2, 0, 0, 0, 0, "hosting: same process"));
            _status = _status with { State = ContentSyncState.Hosting, StateId = m.StateId, Detail = "hosting: the server's content is this game's" };
            return;
        }
        if (m.Parts == 0)
        {
            var why = Encoding.UTF8.GetString(m.Data);
            Log(LogLevel.Warn, $"the server's content is not synced: {why}");
            lock (Lock)
            {
                _incoming = null;
                _pending = null;
                _heldAnswered = 0;
                _refusedSizeState = null;
            }
            _status = _status with { State = ContentSyncState.Failed, StateId = m.StateId, Detail = why };
            Answer(new AckMsg(m.StateId, 3, 0, 0, 0, 0, "server: " + why));
            return;
        }
        if (m.Parts > MaxParts || m.Part >= m.Parts || m.Codec != CodecDeflate) return;
        ResendMsg? ask = null;
        AckMsg? again = null;
        var completed = false;
        lock (Lock)
        {
            if ((m.StateId == _pending?.StateId || m.StateId == _refusedSizeState) && (_incoming is null || _incoming.StateId != m.StateId))
            {
                // Repeat a previous answer when the server retries a complete or size-refused state. A server before
                // 0.2.0-dev.32.1 (no kiln.content.resend) never retries one and does not stop at an answer: the parts after
                // the first of a state refused at its first part are the rest of that one send, not a retry.
                var now = Clock();
                var retry = m.StateId != _refusedSizeState || ServerTakesResends;
                if (retry && _lastAnswer is { } last && last.StateId == m.StateId && now - _answeredAgainAt >= AskEvery)
                {
                    _answeredAgainAt = now;
                    again = last;
                }
            }
            else
            {
                _refusedSizeState = null;
                if (_incoming is null || _incoming.StateId != m.StateId || _incoming.Parts.Length != m.Parts) _incoming = new Incoming(m.StateId, m.Parts);
                var inc = _incoming;
                var limit = Math.Clamp(SyncSettings.Current.MaxContentKiB, 16, 65536) * 1024;
                // Allow Deflate block overhead for incompressible input. Count a retransmitted part only once.
                var newBytes = inc.Parts[m.Part] is null ? m.Data.Length : 0;
                if (m.RawLength > limit || inc.PackedBytes + newBytes > limit + limit / 8 + 1024)
                {
                    _incoming = null;
                    _refusedSizeState = m.StateId;
                    _answeredAgainAt = Clock();
                    var why = $"content exceeds this game's limit of {limit / 1024} KiB (maxContentKiB)";
                    RefuseIncoming(m.StateId, why);
                    return;
                }
                if (inc.Parts[m.Part] is null)
                {
                    inc.Parts[m.Part] = m.Data;
                    inc.PackedBytes += newBytes;
                    inc.Have++;
                    inc.LastPartAt = Clock();
                }
                inc.High = Math.Max(inc.High, m.Part);
                _status = _status with { State = ContentSyncState.Waiting, StateId = m.StateId, Detail = $"receiving {inc.Have}/{m.Parts}" };
                if (inc.Have < inc.Parts.Length)
                {
                    // a part missing below one that came was lost (kiln.net keeps a channel's order): asked for at once
                    if (inc.Have < inc.High + 1) ask = AskLocked(inc, inc.High, inc.LastPartAt);
                }
                else
                {
                    _incoming = null;
                    completed = Complete(inc, m);
                }
            }
        }
        if (again is { } a)
        {
            Log(LogLevel.Info, $"content state {m.StateId:x8}: the server retried; sending the previous answer ({AckWhat(a.Result)}) again");
            _channel?.SendToServer(a);
            return;
        }
        if (ask is { } r) _channel?.SendToServer(r);
        if (!completed) return;
        _dirty = true;
        if (Game.IsTickThread) ClientTick();
        AnswerWhileWaiting();
    }

    // ---- null-item, client side: the server's item index in, the lacking set out ----

    private static volatile bool _finalAnswerGiven;       // this connection answered a state as applied, failed or refused (not deferred)
    private static DateTime _missingAt;                    // the next time MissingTick looks (once a second)
    private static ulong _missingSent = ulong.MaxValue;    // the native state word the last report was made from

    /// <summary>The server's WELCOME says it takes <see cref="MissingItemsMsg"/> (a build with the null item or later).</summary>
    private static bool ServerTakesMissing => Network.Server is { } server && server.Properties.TryGetValue(MissingItemsProperty, out var v) && v == "1";

    /// <summary>The server's item index (<c>@kilnItems</c>, built by the server's WithItemIndex) out of the document and into kiln-content, which
    /// builds each missing item's answer on its real kind and names it and its mod in the tooltip. An older kiln-content.dll (no v7
    /// table) has no use for it; the key is removed in every case, as the other <c>@</c> keys are.</summary>
    private static void TakeItemIndex(JsonObject server)
    {
        if (!server.TryGetPropertyValue(ItemIndex.Key, out var index)) return;
        server.Remove(ItemIndex.Key);
        if (index is null || !MissingNative.Available) return;
        if (!MissingNative.SetIndex(index.ToJsonString())) Log(LogLevel.Warn, "content sync: kiln-content did not take the server's item index; missing items show without their names");
        MissingNative.Prepare();
    }

    /// <summary>Tells the server which items this game lacks and shows as "Missing mod item" (client, tick thread, at most once a
    /// second). Only after this connection's first final content answer: before it, every item the server defines is missing and the
    /// server would block them all; in that window the server remaps this client as it does a vanilla one. Only to a server that
    /// takes it, from a kiln-content.dll that has the state (v7), and when the state changed since the last report (a client that does
    /// not answer says so once). It waits for the native lacking set to be made once (generation above 0).</summary>
    internal static void MissingTick()
    {
        if (!_finalAnswerGiven || (Kiln.Client.IsClient && Kiln.Client.IsHosting)) return;
        if (Network.Server is not { State: NetPeerState.Ready } || !ServerTakesMissing) return;
        var now = Clock();
        if (now < _missingAt) return;
        _missingAt = now.AddSeconds(1);
        if (MissingNative.State() is not { } state) return;
        var answering = (state & MissingNative.Answering) != 0;
        if (answering) MissingNative.Prepare();  // the set follows the registry and the game's asks: made again each second
        if (answering && state >> 32 == 0) return;  // not made yet: the next second
        if (state == _missingSent) return;
        var ids = answering ? MissingNative.List() : [];
        uint stateId;
        lock (Lock) stateId = _lastAnswer?.StateId ?? _appliedState;
        var flags = (byte)((answering ? MissingItemsMsg.FlagAnswering : 0) | ((state & MissingNative.Overflow) != 0 ? MissingItemsMsg.FlagOverflow : 0));
        _channel?.SendToServer(new MissingItemsMsg(flags, stateId, ids));
        _missingSent = state;
        Log(LogLevel.Info, answering
            ? $"this game lacks {ids.Length}{((state & MissingNative.Overflow) != 0 ? "+" : "")} of the server's item(s) and shows them as Missing mod item: told the server"
            : "this game does not answer items it lacks: told the server");
    }

    /// <summary>The server's WELCOME says it takes <see cref="ResendMsg"/> (a 0.2.0-dev.32.1 server or later).</summary>
    private static bool ServerTakesResends => Network.Server is { } server && server.Properties.TryGetValue(ResendProperty, out var v) && v == "1";

    /// <summary>The request for the parts of <paramref name="inc"/> missing below part <paramref name="below"/> + 1, or null when
    /// the server takes none, nothing is missing there, or the last ask was too recent or the asks are used up. Under Lock.</summary>
    private static ResendMsg? AskLocked(Incoming inc, int below, DateTime now)
    {
        if (!ServerTakesResends || inc.Asks >= MaxAsks || now - inc.AskedAt < AskEvery) return null;
        var missing = inc.Missing(below + 1);
        if (missing.Count == 0) return null;
        inc.Asks++;
        inc.AskedAt = now;
        Log(LogLevel.Warn, $"content state {inc.StateId:x8}: {missing.Count} of its {inc.Parts.Length} part(s) did not arrive ({Ranges(missing)}): " +
                           $"asked the server for them ({inc.Asks} of at most {MaxAsks})");
        return new ResendMsg(inc.StateId, (ushort)inc.Parts.Length, missing);
    }

    private static string AckWhat(byte result) => result switch
    {
        0 => "applied", 1 => "failed", 2 => "hosting", 3 => "refused", AckDeferred => "deferred", _ => $"result {result}",
    };

    /// <summary>A state whose parts all came: checked and kept as the pending state (false: refused, answered). Under Lock.</summary>
    private static bool Complete(Incoming inc, PartMsg m)
    {
        var packed = new byte[inc.PackedBytes];
        var off = 0;
        foreach (var p in inc.Parts)
        {
            p!.CopyTo(packed, off);
            off += p.Length;
        }
        string? error = null;
        byte[]? raw = null;
        try
        {
            raw = Decompress(packed, (int)m.RawLength);
            if (raw.Length != m.RawLength) error = $"the document is {raw.Length} bytes, not {m.RawLength}";
            else if (Fnv(raw) != m.StateId) error = "the document does not match its id";
        }
        catch (Exception e) when (e is InvalidDataException or IOException)
        {
            error = "bad compressed data: " + e.Message;
        }
        if (error is not null || raw is null)
        {
            RefuseIncoming(m.StateId, error ?? "invalid document");
            return false;
        }
        _pending = (m.StateId, Encoding.UTF8.GetString(raw), m.Fields, packed.Length);
        Log(LogLevel.Info, $"content state {m.StateId:x8} from the server: {m.Fields} change(s), {raw.Length / 1024.0:F1} KiB ({packed.Length / 1024.0:F1} KiB compressed, {m.Parts} part(s))" +
                           (inc.Asks > 0 ? $"; whole after {inc.Asks} request(s) for lost parts" : ""));
        return true;
    }

    // Under Lock. Leave still owns cleanup of any changes already applied to the world.
    private static void RefuseIncoming(uint stateId, string why)
    {
        _pending = null;
        _heldAnswered = 0;
        _status = _status with { State = ContentSyncState.Failed, StateId = stateId, Detail = why };
        Log(LogLevel.Warn, $"content state {stateId:x8} from the server refused: {why}");
        Answer(new AckMsg(stateId, 3, 0, 0, 0, 0, why));
    }

    /// <summary>Every answer to the server goes through here: the last one is sent again if the server sends that state again
    /// (it did not get the answer; EMBER #2).</summary>
    private static void Answer(AckMsg a)
    {
        lock (Lock) _lastAnswer = a;
        if (a.Result is not (AckDeferred or 2) && !_finalAnswerGiven)
        {
            // applied, failed or refused: MissingTick may report, a second from now. By then kiln-content's step (once a second, after
            // the registry took this answer's definitions) has made the lacking set again: one made before would still count the ids
            // the join asked for that this content then defined, and the server would refuse them for a moment.
            _missingAt = Clock().AddSeconds(1);
            _finalAnswerGiven = true;
        }
        _channel?.SendToServer(a);
    }

    private static uint _heldAnswered;  // the state this game answered before it could apply it

    /// <summary>Client, any thread: a state this game cannot apply yet because its registries are not loaded (a joining game
    /// loads them in its world's steps, and a server holding it at the join sends it no world data until it answers) is
    /// answered at once, once per state: refused when this game's added-buff room is known and too small, else deferred
    /// (<see cref="AckDeferred"/>). It is applied once the world runs, and that ack decides.</summary>
    private static void AnswerWhileWaiting()
    {
        (uint StateId, string Json, uint Fields, int Compressed) p;
        lock (Lock)
        {
            // _appliedState is the last connection's while the Leave of a new handshake still waits for a step
            if (_pending is not { } pp || _heldAnswered == pp.StateId || (!_leavePending && _appliedState == pp.StateId && _lastAnswer?.StateId == pp.StateId)) return;
            p = pp;
        }
        if (Kiln.Client.IsClient && Kiln.Client.IsHosting) return;
        // No Kiln tick runs in a held game (its world does not step and kiln.ui.tick's menu tick waits while a world is
        // there), so ClientTick cannot answer what needs no registries either: answered here, as ClientTick would.
        AckMsg ack;
        if (!SyncSettings.Current.AcceptContent) ack = new AckMsg(p.StateId, 3, 0, 0, 0, 0, AcceptContentOff);
        else if (!Content.Available || !HasExport || _owner == 0) ack = new AckMsg(p.StateId, 1, 0, 0, 0, 0, ContentUnavailable);
        else if (Content.Status() is { Ready: true }) return;  // ClientTick applies it
        else ack = HeldAnswerNow(p.StateId, p.Json);
        // a deferral only to a server whose WELCOME takes it (an older one reads any result but 0 and 2 as a failure); a
        // refusal is an answer every Kiln server reads, and there it gives the player its reason before the hold's deadline
        if (ack.Result == AckDeferred && !ServerTakesHeldAnswers) return;
        lock (Lock)
        {
            if (_heldAnswered == p.StateId || _pending?.StateId != p.StateId) return;  // answered, or left meanwhile
            _heldAnswered = p.StateId;
        }
        if (ack.Result == AckDeferred)
        {
            Log(LogLevel.Info, $"content state {p.StateId:x8}: this game's registries load once its world runs: told the server, applied then");
            _status = _status with { State = ContentSyncState.Waiting, StateId = p.StateId, Detail = "applies once this game's world runs" };
        }
        else
        {
            Log(LogLevel.Warn, $"content state {p.StateId:x8} refused while joining: {ack.Detail}");
            _status = _status with { State = ContentSyncState.Failed, StateId = p.StateId, Detail = ack.Detail };
        }
        Answer(ack);
    }

    internal const string AcceptContentOff = "client: this game does not take a server's content (acceptContent is off in its kiln/config/sync.json)";
    internal const string ContentUnavailable = "client: kiln.content is not available in this game (update or repair Kiln)";

    /// <summary>The answer to a state this game cannot apply yet (<see cref="HeldAnswer"/>), from this game's buff room now.</summary>
    private static AckMsg HeldAnswerNow(uint stateId, string json)
    {
        AckMsg ack;
        try
        {
            var server = JsonNode.Parse(json) as JsonObject;
            CapacityInfo? room = null;
            IReadOnlySet<Guid> existing = new HashSet<Guid>();
            if (server?["buffs"] is JsonObject { } buffs && buffs["add"] is JsonArray { Count: > 0 })
            {
                var budget = Content.Buffs.GetBudget();
                if (budget.Budget is { Ready: true } known)
                {
                    room = known;
                    existing = Content.Buffs.Definitions().Where(d => d.State is "registered" or "orphaned").Select(d => d.Guid).ToHashSet();
                }
            }
            ack = HeldAnswer(stateId, server, room, existing);
        }
        catch (Exception)
        {
            ack = HeldAnswer(stateId, null, null, new HashSet<Guid>());  // what cannot be checked now is checked when it applies
        }
        return ack;
    }

    internal const string DeferredDetail = "client: this game applies the server's content once its world runs";

    /// <summary>The server this game joined said in its WELCOME that it takes an answer while it holds this game.</summary>
    private static bool ServerTakesHeldAnswers => Network.Server is { } server && AnswersWhileHeld(server);

    /// <summary>The answer to a state this game cannot apply yet: refused (3) with the numbers when its added-buff room
    /// (<paramref name="room"/>, null when not known yet) cannot hold the server's added buffs, else deferred. Pure (tests).</summary>
    internal static AckMsg HeldAnswer(uint stateId, JsonObject? server, CapacityInfo? room, IReadOnlySet<Guid> existing)
    {
        if (server is not null && room is { Ready: true } r && BuffRoomRefusal(server, r, existing) is { } reason)
            return new AckMsg(stateId, 3, 0, 0, 1, 0, reason);
        return new AckMsg(stateId, AckDeferred, 0, 0, 0, 0, DeferredDetail);
    }

    /// <summary>Applies a received state once this game's registries are ready (tick thread).</summary>
    private static void ClientTick()
    {
        if (!Game.IsTickThread) return;
        if (Network.Server is { State: NetPeerState.Ready } && Clock() >= _balanceCheckAt)
        {
            _balanceCheckAt = Clock().AddSeconds(1);
            var capability = BalanceCapability();
            if (capability != _announcedBalance)
            {
                _announcedBalance = capability;
                NetEngine.RefreshHandshake();
            }
        }
        _dirty = false;
        (uint StateId, string Json, uint Fields, int Compressed) p;
        ResendMsg? ask = null;
        lock (Lock)
        {
            if (_incoming is { } inc)
            {
                var now = Clock();
                if (now - inc.LastPartAt > IncompleteDrop)
                {
                    var missing = inc.Missing(inc.Parts.Length);
                    Log(LogLevel.Warn, $"content state {inc.StateId:x8}: {inc.Have}/{inc.Parts.Length} part(s), no new one for {IncompleteDrop.TotalSeconds:0} s " +
                                       $"(missing {Ranges(missing)}; asked {inc.Asks} time(s)): dropped; the server sends it again when it gets no answer");
                    _incoming = null;
                }
                else if (now - inc.LastPartAt > AskIdle) ask = AskLocked(inc, inc.Parts.Length - 1, now);  // the parts at its end too
            }
        }
        if (ask is { } r) _channel?.SendToServer(r);
        lock (Lock)
        {
            if (_pending is not { } pp) return;
            p = pp;
        }
        if (Kiln.Client.IsClient && Kiln.Client.IsHosting) return;
        if (!SyncSettings.Current.AcceptContent)
        {
            if (_appliedState != p.StateId || _lastAnswer?.StateId != p.StateId)
            {
                _appliedState = p.StateId;
                Log(LogLevel.Info, "the server's content changes are not used (acceptContent is off in kiln/config/sync.json)");
                Answer(new AckMsg(p.StateId, 3, 0, 0, 0, 0, AcceptContentOff));
                _status = _status with { State = ContentSyncState.Failed, Detail = "acceptContent is off" };
            }
            return;
        }
        if (!Content.Available || !HasExport || _owner == 0)
        {
            if (_status.State != ContentSyncState.Failed)
            {
                Log(LogLevel.Warn, "kiln.content (v2) is not available in this game: the server's content changes cannot be applied");
                Answer(new AckMsg(p.StateId, 1, 0, 0, 0, 0, ContentUnavailable));
                _status = _status with { State = ContentSyncState.Failed, Detail = "kiln.content unavailable" };
            }
            return;
        }
        var st = Content.Status();
        if (st is not { Ready: true })
        {
            _status = _status with { State = ContentSyncState.Waiting, StateId = p.StateId, Detail = "waiting for this game's registries" };
            return;
        }
        if (_appliedState == p.StateId && _appliedGeneration == st.Generation && _lastAnswer?.StateId == p.StateId) return;
        try
        {
            Apply(p.StateId, p.Json, p.Fields, p.Compressed, st.Generation);
        }
        catch (Exception e)
        {
            // never silent: a server that holds this game, or waits for its content ack, gets the reason
            _appliedState = p.StateId;
            _appliedGeneration = st.Generation;
            var why = $"client: applying the server's content failed: {e.GetType().Name}: {e.Message}";
            Log(LogLevel.Warn, $"content state {p.StateId:x8}: {why}");
            _status = _status with { State = ContentSyncState.Failed, StateId = p.StateId, Detail = why };
            Answer(new AckMsg(p.StateId, 1, 0, 0, 1, 0, why));
        }
    }

    internal static string? BuffRoomRefusal(JsonObject server, CapacityInfo room, IReadOnlySet<Guid> existing)
    {
        if (server["buffs"] is not JsonObject section || section["add"] is not JsonArray adds || adds.Count == 0) return null;
        var guids = adds.OfType<JsonObject>().Select(x => Guid.TryParse((string?)x["guid"], out var g) ? g : Guid.Empty).ToHashSet();
        if (guids.Contains(Guid.Empty)) return "This server sent an invalid added buff GUID; update the server's mods.";
        if (!room.Ready || room.Available is not { } available) return "This game's added-buff room is not ready; rejoin after content loads.";
        var needed = guids.Count(g => !existing.Contains(g));
        return needed <= available ? null : $"This server uses {guids.Count} added buffs; this game has room for {room.Capacity} " +
            $"({available} slots free). Restart the game to retry its larger reservation, or use fewer buff mods on the server.";
    }
    internal static bool ApplySucceeded(int rc, IReadOnlyList<string> errors) => rc == ContentNative.Ok && errors.Count == 0;

    private static void Apply(uint stateId, string json, uint fields, int compressed, ulong generation)
    {
        var sw = System.Diagnostics.Stopwatch.StartNew();
        var t = Content.T;
        JsonObject server;
        try
        {
            server = JsonNode.Parse(json) as JsonObject ?? throw new JsonException("not an object");
        }
        catch (JsonException e)
        {
            Log(LogLevel.Warn, $"content state {stateId:x8}: not JSON ({e.Message})");
            Answer(new AckMsg(stateId, 1, 0, 0, 1, 0, "client: not JSON"));
            _status = _status with { State = ContentSyncState.Failed, Detail = "bad document" };
            _appliedState = stateId;
            _appliedGeneration = generation;
            return;
        }
        TakeItemIndex(server);
        if (server["buffs"] is JsonObject buffs && buffs["add"] is JsonArray { Count: > 0 })
        {
            var reason = BuffRoomRefusal(server, Content.Buffs.GetBudget().Budget,
                Content.Buffs.Definitions().Where(d => d.State is "registered" or "orphaned").Select(d => d.Guid).ToHashSet());
            if (reason is not null)
            {
                _status = _status with { State = ContentSyncState.Failed, StateId = stateId, Detail = reason };
                Answer(new AckMsg(stateId, 3, 0, 0, 1, 0, reason));
                return;
            }
        }
        t->RevertOwner(_owner);
        // the programs the definitions name first: kiln.gamedata checks a clone's program reference against what is served
        var (programs, localPrograms, programErrors) = SyncPrograms.Serve(server, _owner);
        if (programs > 0 || localPrograms > 0)
            Log(LogLevel.Info, $"content state {stateId:x8}: {programs} program(s) from the server served here" +
                               (localPrograms > 0 ? $" ({localPrograms} this game has itself)" : ""));
        server.Remove("@programs");
        var (defined, localDefs, defErrors) = DefineFromServer(server);
        if (defined > 0 || localDefs > 0)
            Log(LogLevel.Info, $"content state {stateId:x8}: {defined} new item / recipe definition(s) from the server" +
                               (localDefs > 0 ? $" ({localDefs} defined by this game's own mods)" : ""));
        server.Remove("@definitions");
        var reset = SyncSettings.Current.MatchServer ? AddResets(server, MachineLocal()) : 0;
        // Load sequences and their effective rules first. No item may select them until this client's registry/graph accepts them.
        var nonSlots = server.DeepClone().AsObject();
        nonSlots.Remove("itemdata");
        var (applied, errors, rc) = ApplyJson(nonSlots.ToJsonString(), "server sync");
        SyncedMoves.Filter(server, Content.GameDataDefinitions(), Content.SequenceRegistrationReader(), SyncedMoves.ReadStates,
            AnimationGraphReferences.Find, text => Log(LogLevel.Warn, text));
        if (server["itemdata"] is { } slots)
        {
            var slotDocument = new JsonObject { ["format"] = 1, ["itemdata"] = slots.DeepClone() };
            var (slotApplied, slotErrors, slotRc) = ApplyJson(slotDocument.ToJsonString(), "server sync");
            applied += slotApplied;
            errors.AddRange(slotErrors);
            if (rc == ContentNative.Ok) rc = slotRc;
        }
        errors.InsertRange(0, defErrors);
        errors.InsertRange(0, programErrors);
        _appliedState = stateId;
        _appliedGeneration = Content.Status()?.Generation ?? generation;
        var ms = (uint)sw.ElapsedMilliseconds;
        var ack = MakeApplyAck(stateId, rc, applied, reset, errors, ms);
        var ok = ack.Result == 0;
        var examples = Examples(server, 4);
        Log(errors.Count == 0 && ok ? LogLevel.Info : LogLevel.Warn,
            $"content state {stateId:x8} applied: {applied} change(s) from the server ({fields} sent{(reset > 0 ? $", {reset} local-only change(s) put back" : "")}), " +
            $"{errors.Count} error(s), in {ms} ms{(examples.Length > 0 ? "; e.g. " + examples : "")}");
        foreach (var e in errors.Take(8)) Log(LogLevel.Warn, "content sync: " + e);
        _status = new ContentSyncStatus(ok ? ContentSyncState.Applied : ContentSyncState.Failed, stateId, (int)fields, applied, reset,
            errors.Count, Encoding.UTF8.GetByteCount(json), compressed, DateTime.UtcNow,
            ok ? $"{applied} change(s) from the server" : ContentNative.Message(rc));
        Answer(ack);
        if (Events.HasSubscribers<ContentSyncedEvent>()) Events.Post(new ContentSyncedEvent(false, applied, reset, errors, stateId));
    }

    /// <summary>Match the server: what this game changed on its own (local packs and mods; the sync layer must be off)
    /// and the server did not goes back to the game's original ({"mul": 1} = the original value / list) in the
    /// server's document. Returns how many entries were added.</summary>
    private static int AddResets(JsonObject server, MachineLocalFields? keep = null)
    {
        if (ExportJson(Kinds, out _) is not { } localJson || JsonNode.Parse(localJson) is not JsonObject local) return 0;
        return AddResets(server, local, keep);
    }

    /// <summary><see cref="AddResets(JsonObject, MachineLocalFields?)"/> on this game's exported document: pure (tests). A machine-local field
    /// (<paramref name="keep"/>) stays as this game has it.</summary>
    internal static int AddResets(JsonObject server, JsonObject local, MachineLocalFields? keep = null)
    {
        var reset = 0;
        foreach (var section in ResetSections)
        {
            if (local[section] is not JsonObject ls) continue;
            foreach (var (id, body) in ls)
            {
                if (body is not JsonObject lb) continue;
                foreach (var (key, _) in lb)
                {
                    if (key.StartsWith('@') || keep?.Has(section, id, key) == true) continue;
                    if (server[section]?[id]?[key] is not null) continue;
                    if (server[section] is not JsonObject ss) server[section] = ss = new JsonObject();
                    if (ss[id] is not JsonObject sb) ss[id] = sb = new JsonObject { ["@name"] = lb["@name"]?.DeepClone() };
                    sb[key] = new JsonObject { ["mul"] = 1 };
                    reset++;
                }
            }
        }
        return reset;
    }

    /// <summary>
    /// A self-check of the sync format on this process's own registries (tick thread; a lab / diagnostic tool, also
    /// usable on a server): (1) applies this process's exported state as the sync layer on top and checks the effective
    /// state is unchanged; (2) applies an empty server state with "match the server" and checks that every change is
    /// gone (what a client with local-only changes gets from a vanilla server); (3) takes the layer off and checks the
    /// state is back. Everything happens inside this call: the game sees no step in between.
    /// </summary>
    [TickThreadOnly]
    [RequiresCapability("kiln.content")]
    public static ContentRoundTrip CheckRoundTrip()
    {
        Content.Require("ContentSync.CheckRoundTrip");
        if (_owner == 0 || !HasExport) return new ContentRoundTrip(false, 0, 0, 0, 0, ["content sync is not available"]);
        var problems = new List<string>();
        var sw = System.Diagnostics.Stopwatch.StartNew();
        var t = Content.T;
        t->RevertOwner(_owner);
        var e1 = ExportJson(Kinds, out _) ?? "";
        var fields = JsonNode.Parse(e1)?["@fields"]?.GetValue<int>() ?? 0;
        var (a1, err1, rc1) = ApplyJson(e1, "sync round-trip: same state");
        var e2 = ExportJson(Kinds, out _) ?? "";
        if (rc1 != ContentNative.Ok || err1.Count > 0) problems.Add($"applying the exported state: {string.Join("; ", err1.Take(4))}");
        if (e2 != e1) problems.Add($"the state changed when applied on top: {Difference(e1, e2)}");
        t->RevertOwner(_owner);
        var empty = new JsonObject { ["format"] = 1 };
        var reset = AddResets(empty);
        var (a2, err2, _) = ApplyJson(empty.ToJsonString(), "sync round-trip: vanilla server");
        var e3 = ExportJson(Kinds, out _) ?? "";
        var left = JsonNode.Parse(e3)?["@fields"]?.GetValue<int>() ?? -1;
        if (err2.Count > 0) problems.Add($"matching a vanilla server: {string.Join("; ", err2.Take(4))}");
        if (left != 0) problems.Add($"matching a vanilla server left {left} change(s): {Difference("{\"format\":1}", Unadded(e3))}");
        t->RevertOwner(_owner);
        var e4 = ExportJson(Kinds, out _) ?? "";
        if (e4 != e1) problems.Add($"taking the layer off did not restore the state: {Difference(e1, e4)}");
        var r = new ContentRoundTrip(problems.Count == 0, fields, a1, reset, sw.Elapsed.TotalMilliseconds, problems);
        Log(r.Ok ? LogLevel.Info : LogLevel.Warn, $"round trip: {r}");
        return r;
    }

    // What differs between two exported documents, by path ("templates.<name>.<field>: a -> b"), the first few; the text's first difference when
    // they do not parse. The "add" lists of definitions come first in a document and hide the field that changed.
    private static string Difference(string a, string b)
    {
        JsonNode? x, y;
        try
        {
            x = JsonNode.Parse(a);
            y = JsonNode.Parse(b);
        }
        catch (System.Text.Json.JsonException)
        {
            return FirstDifference(a, b);
        }
        var found = new List<string>();
        void Walk(string path, JsonNode? p, JsonNode? q)
        {
            if (found.Count >= 4) return;
            if (p is JsonObject po && q is JsonObject qo)
            {
                foreach (var k in po.Select(e => e.Key).Union(qo.Select(e => e.Key)))
                    if (k != "@fields") Walk(path.Length == 0 ? k : $"{path}.{k}", po[k], qo[k]);
                return;
            }
            if (p is JsonArray pa && q is JsonArray qa && pa.Count == qa.Count)
            {
                for (var i = 0; i < pa.Count; i++) Walk($"{path}[{i}]", pa[i], qa[i]);
                return;
            }
            var ps = p?.ToJsonString() ?? "(none)";
            var qs = q?.ToJsonString() ?? "(none)";
            if (ps != qs) found.Add($"{path}: {Cut(ps)} -> {Cut(qs)}");
        }
        static string Cut(string s) => s.Length <= 160 ? s : s[..160] + "...";
        Walk("", x, y);
        return found.Count > 0 ? string.Join("; ", found) : FirstDifference(a, b);
    }

    // A document without its definitions' "add" lists and its options: the changes it holds.
    private static string Unadded(string doc)
    {
        if (JsonNode.Parse(doc) is not JsonObject o) return doc;
        o.Remove("options");
        foreach (var (name, section) in o.ToList())
            if (section is JsonObject s)
            {
                s.Remove("add");
                if (s.Count == 0) o.Remove(name);
            }
        return o.ToJsonString();
    }

    private static string FirstDifference(string a, string b)
    {
        var n = Math.Min(a.Length, b.Length);
        var i = 0;
        while (i < n && a[i] == b[i]) i++;
        if (i == n && a.Length == b.Length) return "none";
        var from = Math.Max(0, i - 60);
        return $"at {i}: '{a.Substring(from, Math.Min(120, a.Length - from))}' vs '{b.Substring(from, Math.Min(120, b.Length - from))}'";
    }

    /// <summary>"Material_T1_Wood_Logs.maxStackSize 250 -> 1000": a few changes as this game had them before.</summary>
    private static string Examples(JsonObject doc, int max)
    {
        var list = new List<string>();
        foreach (var (section, kind) in new[] { ("items", ContentKind.Items), ("recipes", ContentKind.Recipes) })
        {
            if (doc[section] is not JsonObject s) continue;
            foreach (var (id, body) in s)
            {
                if (list.Count >= max) break;
                if (body is not JsonObject b) continue;
                var name = b["@name"]?.GetValue<string>() ?? id;
                foreach (var (key, val) in b)
                {
                    if (key.StartsWith('@') || list.Count >= max) continue;
                    if (val is JsonObject) continue;  // a reset
                    try
                    {
                        var e = Content.Registry(kind).Get(id);
                        if (key is "inputs" or "outputs")
                        {
                            var stacks = key == "inputs" ? e?.Inputs : e?.Outputs;
                            list.Add($"{name}.{key} = {(stacks is null ? "?" : string.Join(", ", stacks.Select(x => x.ToString())))}");
                        }
                        else
                            list.Add($"{name}.{key} {e?.Original(key)} -> {e?.Get(key)}");
                    }
                    catch (Exception)
                    {
                        list.Add($"{name}.{key} = {val?.ToJsonString()}");
                    }
                }
            }
        }
        return string.Join(", ", list);
    }

    private static void OnLeave(string? why)
    {
        lock (Lock)
        {
            _incoming = null;
            _pending = null;
            // the next connection's state is answered again. Leave() runs at the next Kiln tick, which a game held at its
            // next join may not get first (no menu tick without kiln.ui.tick, nor while a world is there)
            _heldAnswered = 0;
            _refusedSizeState = null;
            _lastAnswer = null;
            _answeredAgainAt = DateTime.MinValue;
            _finalAnswerGiven = false;  // the next connection reports after its own first final answer
            _missingSent = ulong.MaxValue;
            _missingAt = default;
        }
        if (Game.IsTickThread) Leave(why);
        else _leavePending = true;
    }

    private static void Leave(string? why)
    {
        _leavePending = false;
        _announcedBalance = "";
        _balanceCheckAt = default;
        var had = _appliedState != 0;
        _appliedState = 0;
        _appliedGeneration = 0;
        var n = 0;
        if (had && _owner != 0 && Content.T != null)
        {
            n = (int)Content.T->RevertOwner(_owner);
            if (ContentNative.Has(Content.T, 4) && Content.T->UndefineOwner != null) Content.T->UndefineOwner(_owner);
        }
        SyncPrograms.Release(_owner);
        if (had)
        {
            Log(LogLevel.Info, $"content sync: {why ?? "a new server"}: {n} field(s) back to this game's own values");
            if (Events.HasSubscribers<ContentSyncedEvent>()) Events.Post(new ContentSyncedEvent(true, n, 0, [], _status.StateId));
        }
        _status = new ContentSyncStatus(ContentSyncState.Off, 0, 0, 0, 0, 0, 0, 0, null, why ?? "");
    }

    // ------------------------------------------------------------------------------------------------- native ----

    /// <summary>kiln.content's export_changes (null on failure; <paramref name="rc"/> = the native result).</summary>
    internal static string? ExportJson(uint kinds, out int rc)
    {
        var t = Content.Require("ContentSync.Export");
        if (t->Header.Version < 2 || t->ExportChanges == null)
        {
            rc = ContentNative.Unavailable;
            return null;
        }
        var cap = 1 << 20;
        for (var attempt = 0; attempt < 3; attempt++)
        {
            var buf = (byte*)NativeMemory.Alloc((nuint)cap);
            try
            {
                nuint len = 0;
                rc = t->ExportChanges(kinds, buf, (nuint)cap, &len);
                if (rc == ContentNative.Ok) return Encoding.UTF8.GetString(buf, (int)len);
                if (rc != ContentNative.BufferTooSmall) return null;
                cap = (int)Math.Min(len + 1024, int.MaxValue / 2);
            }
            finally
            {
                NativeMemory.Free(buf);
            }
        }
        rc = ContentNative.BufferTooSmall;
        return null;
    }

    internal static AckMsg MakeApplyAck(uint stateId, int rc, int applied, int reset, IReadOnlyList<string> errors, uint millis) =>
        new(stateId, ApplySucceeded(rc, errors) ? (byte)0 : (byte)1, (uint)applied, (uint)reset, (uint)errors.Count, millis,
            string.Join("; ", errors.Take(4)));

    internal static (int Applied, List<string> Errors, int Rc) ApplyJson(string json, string source)
    {
        var t = Content.Require("ContentSync.Apply");
        const int cap = 1 << 16;
        var buf = new byte[cap];
        nuint len = 0;
        int rc;
        using (var j = new ContentNative.Utf8(json))
        using (var s = new ContentNative.Utf8(source))
            fixed (byte* b = buf)
                rc = t->ApplyJson(_owner, j.Str, s.Str, b, cap, &len);
        var (applied, errors) = ReadApplyReport(Encoding.UTF8.GetString(buf, 0, (int)Math.Min(len, (nuint)(cap - 1))));
        if (rc != ContentNative.Ok && errors.Count == 0) errors.Add(ContentNative.Message(rc));
        return (applied, errors, rc);
    }

    internal static (int Applied, List<string> Errors) ReadApplyReport(string text)
    {
        var errors = new List<string>();
        var applied = 0;
        try
        {
            using var doc = JsonDocument.Parse(text);
            if (doc.RootElement.ValueKind != JsonValueKind.Object ||
                !doc.RootElement.TryGetProperty("applied", out var count) || count.ValueKind != JsonValueKind.Number || !count.TryGetInt32(out applied) || applied < 0 ||
                !doc.RootElement.TryGetProperty("errors", out var entries) || entries.ValueKind != JsonValueKind.Array)
                throw new JsonException("invalid content apply report");
            foreach (var entry in entries.EnumerateArray())
            {
                if (entry.ValueKind != JsonValueKind.String) throw new JsonException("invalid content error entry");
                errors.Add(entry.GetString() ?? "");
            }
        }
        catch (JsonException)
        {
            applied = 0;
            errors.Add("The native content apply report is incomplete or invalid; update Kiln and rejoin.");
        }
        return (applied, errors);
    }

    // ------------------------------------------------------------------------------------------------- codec -----

    internal static uint Fnv(ReadOnlySpan<byte> data)
    {
        var h = 2166136261u;
        foreach (var b in data) h = (h ^ b) * 16777619u;
        return h == 0 ? 1 : h;
    }

    internal static byte[] Compress(byte[] raw)
    {
        using var ms = new MemoryStream(raw.Length / 4 + 64);
        using (var z = new DeflateStream(ms, CompressionLevel.Optimal, leaveOpen: true)) z.Write(raw);
        return ms.ToArray();
    }

    internal static byte[] Decompress(byte[] packed, int expected)
    {
        using var z = new DeflateStream(new MemoryStream(packed), CompressionMode.Decompress);
        var out_ = new byte[expected];
        var off = 0;
        while (off < expected)
        {
            var n = z.Read(out_, off, expected - off);
            if (n == 0) break;
            off += n;
        }
        if (off < expected) return out_.AsSpan(0, off).ToArray();
        if (z.ReadByte() >= 0) throw new InvalidDataException("more data than announced");
        return out_;
    }
}

/// <summary>Machine-local fields of clones, by section, clone GUID and path (<see cref="ContentSync.MarkMachineLocal"/>). Any thread.</summary>
internal sealed class MachineLocalFields
{
    private readonly object _gate = new();
    private readonly HashSet<(string Section, Guid Clone, string Path)> _set = new();

    private int _version;

    public void Add(string section, Guid clone, string path)
    {
        lock (_gate)
            if (_set.Add((section, clone, path))) _version++;
    }

    /// <summary>+1 per field marked (host10s: the server builds its document again when it moved).</summary>
    public int Version
    {
        get { lock (_gate) return _version; }
    }

    public bool IsEmpty
    {
        get { lock (_gate) return _set.Count == 0; }
    }

    /// <summary>The export's entry key is the clone's GUID (<c>"&lt;guid&gt;#k"</c> for a sub-sequence of it).</summary>
    public bool Has(string section, string entry, string path)
    {
        var hash = entry.IndexOf('#');
        if (!Guid.TryParse(hash < 0 ? entry : entry[..hash], out var g)) return false;
        lock (_gate) return _set.Contains((section, g, path));
    }

    public MachineLocalFields Copy()
    {
        var c = new MachineLocalFields();
        lock (_gate) c._set.UnionWith(_set);
        return c;
    }
}
