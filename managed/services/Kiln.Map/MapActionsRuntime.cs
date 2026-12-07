// SPDX-License-Identifier: MIT
// Map actions' runtime (MapActions' internals): the server's registrations and its one entry point (Serve), the client's
// pending requests, the wire of kiln:map v1 and the transport (Kiln.Network, or a fake in tests).
using System.Collections.Concurrent;
using System.Text;

namespace Kiln;

/// <summary>A request as the wire carries it (no identity: the server takes that from the connection).</summary>
internal sealed record MapActionWire(uint Request, string Mod, string Action, double X, double Z, double? Height, byte Button,
    byte Mods, MapMarkerRef? Marker, string? Argument)
{
    public const ushort Id = 1;

    public void Encode(NetWriter w)
    {
        w.UInt32(Request).String(Mod).String(Action).Double(X).Double(Z).Bool(Height.HasValue).Double(Height ?? 0)
            .Byte(Button).Byte(Mods);
        EncodeMarker(w, Marker);
        w.Bool(Argument is not null);
        if (Argument is not null) w.String(Argument);
    }

    /// <summary>The marker under the cursor as kiln:map carries it (also kiln:map.offers' menu requests).</summary>
    internal static void EncodeMarker(NetWriter w, MapMarkerRef? marker)
    {
        w.Bool(marker is not null);
        if (marker is { } m)
            w.String(m.Id).String(m.Owner).Byte((byte)m.Source).UInt32(m.Icon.Id).Position(m.Position);
    }

    internal static MapMarkerRef? DecodeMarker(ref NetReader r)
    {
        if (!r.Bool()) return null;
        var id = r.String(64);
        var owner = r.String(64);
        var source = (MarkerSource)r.Byte();
        var icon = r.UInt32();
        var pos = r.Position3();
        if (!Finite(pos.X) || !Finite(pos.Y) || !Finite(pos.Z)) throw new NetFormatException("kiln:map: a marker position is not finite");
        return new MapMarkerRef(id, owner, source, new MarkerIcon(icon), pos);
    }

    public static MapActionWire Decode(ref NetReader r)
    {
        var req = r.UInt32();
        var mod = r.String(64);
        var action = r.String(48);
        var x = r.Double();
        var z = r.Double();
        var hasH = r.Bool();
        var h = r.Double();
        var button = r.Byte();
        var mods = r.Byte();
        var marker = DecodeMarker(ref r);
        string? arg = r.Bool() ? r.String(MapActions.MaxArgumentBytes) : null;
        if (!Finite(x) || !Finite(z) || (hasH && !Finite(h))) throw new NetFormatException("kiln:map: a position is not finite");
        return new MapActionWire(req, mod, action, x, z, hasH ? h : null, button, mods, marker, arg);
    }

    internal static bool Finite(double v) => double.IsFinite(v) && Math.Abs(v) < 1e7;
}

/// <summary>The server's answer.</summary>
internal sealed record MapAnswerWire(uint Request, byte Status, string Reason, string Message)
{
    public const ushort Id = 2;

    /// <summary>The most UTF-8 bytes of the reason and of the message (the server cuts to it, the client reads with it).</summary>
    public const int MaxText = 512;

    public void Encode(NetWriter w) => w.UInt32(Request).Byte(Status).String(Reason).String(Message);

    public static MapAnswerWire Decode(ref NetReader r) => new(r.UInt32(), r.Byte(), r.String(MaxText), r.String(MaxText));

    public MapActionResult Result => Status switch
    {
        0 => MapActionResult.Done(Message.Length > 0 ? Message : null),
        1 => MapActionResult.Refuse(Reason.Length > 0 ? Reason : "refused"),
        _ => MapActionResult.Fail(Reason.Length > 0 ? Reason : "failed"),
    };
}

/// <summary>Who sent a request, as the server knows it from the connection (or the hosting client's own player).</summary>
internal readonly record struct MapSender(EntityId Player, string Name, ulong AccountId, object? Peer, bool Hosted);

/// <summary>What the server knows about a request's player beyond the connection: their SteamID64, read from kiln.players
/// when a <see cref="MapActionRequest"/> is built (the player is there then; a handler that waits cannot ask later).</summary>
internal static class MapIdentity
{
    /// <summary>Replaces kiln.players (tests); null: kiln.players.</summary>
    internal static Func<EntityId, ulong>? SteamLookup { get; set; }

    /// <summary><paramref name="player"/>'s SteamID64; 0 when there is no player, kiln.players is not here or cannot say, or it
    /// has no such player.</summary>
    internal static ulong Steam(EntityId player)
    {
        if (player.IsNone) return 0;
        try
        {
            if (SteamLookup is { } lookup) return lookup(player);
            return Players.Available ? Players.Find(player)?.SteamId ?? 0 : 0;
        }
        catch (Exception e) when (e is NotSupportedException or InvalidOperationException)
        {
            return 0;  // KilnUnavailableException is a NotSupportedException
        }
    }
}

/// <summary>kiln:map's transport: Kiln.Network in the game, a fake in tests.</summary>
internal interface IMapTransport
{
    bool ServerHasKiln { get; }
    bool IsHosting { get; }
    EntityId LocalPlayer { get; }
    /// <summary>Opens the channel; requests reach <paramref name="onRequest"/> on the server's tick thread, answers reach
    /// <paramref name="onAnswer"/> on the client's main thread.</summary>
    void Open(Action<MapActionWire, MapSender> onRequest, Action<MapAnswerWire> onAnswer);
    bool SendToServer(MapActionWire request);
    bool Answer(MapSender to, MapAnswerWire answer);
    /// <summary>Runs <paramref name="work"/> on the client's main thread (Client.Post).</summary>
    void PostClient(Action work);
    /// <summary>Runs <paramref name="work"/> on the server world's tick thread as <paramref name="mod"/>'s work.</summary>
    void PostServer(ModContext? mod, Action work);
    long NowMs { get; }
}

internal static class MapActionServer
{
    internal sealed class Action_
    {
        public required string Mod;
        public required string Id;
        public required MapPermission Permission;
        public required Func<MapActionRequest, Task<MapActionResult>> Handler;
        public ModContext? Owner;
        public volatile bool Live = true;
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<(string, string), Action_> Actions = new();
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);
    private static readonly Dictionary<EntityId, Queue<long>> Recent = new();
    internal const int RatePer10s = 20;

    /// <summary>The margin <see cref="MapActionRequest.TimeLeft"/> keeps for the way here and back.</summary>
    internal const int DeadlineMarginMs = 1000;

    internal static string CallerId(string api)
    {
        if (MapMenuModel.TestCaller is { } t) return t.Id;
        var mod = ModContext.CurrentMod ?? throw new InvalidOperationException($"MapActions.{api} must be called from a mod's code");
        if (!mod.Alive) throw new InvalidOperationException($"MapActions.{api}: the mod {mod.Info.Id} is unloading");
        return mod.Info.Id;
    }

    internal static IDisposable Add(string id, MapPermission permission, Func<MapActionRequest, Task<MapActionResult>> handler)
    {
        MapActions.ValidateId(id, nameof(id));
        ArgumentNullException.ThrowIfNull(permission);
        var modId = CallerId("Handle");
        var owner = MapMenuModel.TestCaller is null ? ModContext.CurrentMod : null;
        var a = new Action_ { Mod = modId, Id = id, Permission = permission, Handler = handler, Owner = owner };
        lock (Lock)
        {
            if (Actions.ContainsKey((modId, id))) throw new ArgumentException($"{modId} already declared the map action {id}", nameof(id));
            Actions[(modId, id)] = a;
        }
        MapOfferServer.Changed();  // an offer of this action can go out now
        if (owner is not null)
        {
            bool watch;
            lock (Lock) watch = Watched.Add(owner);
            if (watch) owner.Retiring += () => RemoveOwnedBy(owner);
        }
        MapRuntime.EnsureStarted();
        return new Handle(a);
    }

    private sealed class Handle(Action_ a) : IDisposable
    {
        public void Dispose()
        {
            a.Live = false;
            lock (Lock)
                if (Actions.TryGetValue((a.Mod, a.Id), out var cur) && ReferenceEquals(cur, a)) Actions.Remove((a.Mod, a.Id));
            MapOfferServer.Changed();
        }
    }

    private static void RemoveOwnedBy(ModContext mod)
    {
        lock (Lock)
        {
            foreach (var k in Actions.Where(kv => ReferenceEquals(kv.Value.Owner, mod)).Select(kv => kv.Key).ToList())
            {
                Actions[k].Live = false;
                Actions.Remove(k);
            }
            Watched.Remove(mod);
        }
        MapOfferServer.Changed();
    }

    internal static Action_? Find(string mod, string id)
    {
        lock (Lock) return Actions.TryGetValue((mod, id), out var a) && a.Live ? a : null;
    }

    /// <summary>The server's one entry point: rate, the action, its permission, its handler. Tick thread. Every outcome is
    /// an answer; nothing throws.</summary>
    internal static async Task<MapActionResult> Serve(MapActionWire w, MapSender from, long nowMs)
    {
        if (from.Player.IsNone) return MapActionResult.Refuse("you have no character in this world yet");
        if (!Admit(from.Player, nowMs)) return MapActionResult.Refuse("too many map actions; wait a moment");
        var a = Find(w.Mod, w.Action);
        if (a is null && MapNativeActions.Serve(w, from) is { } native) return native;
        if (a is null) return MapActionResult.Fail($"this server has no map action {w.Mod}:{w.Action} (is the mod installed on it?)");
        var req = new MapActionRequest(w.Action, w.Mod, from.Player, from.Name, from.AccountId, new WorldPosition(w.X, w.Height ?? 0, w.Z),
            w.Marker, w.Argument)
        {
            SteamId = MapIdentity.Steam(from.Player), Height = w.Height, Hosted = from.Hosted,
            DeadlineMs = nowMs + MapActionClient.TimeoutMs - DeadlineMarginMs,
        };
        string? refusal = null;
        Task<MapActionResult>? run = null;
        var ok = MapCalls.Invoke(a.Owner, () =>
        {
            refusal = a.Permission.Check(req);
            if (refusal is null) run = a.Handler(req);
        }, $"the map action {a.Id}", a.Mod);
        if (!ok) return MapActionResult.Fail("the map action failed on the server (its log says why)");
        if (refusal is not null) return MapActionResult.Refuse(refusal);
        try
        {
            var result = run is null ? MapActionResult.Fail("the map action returned nothing") : await run.ConfigureAwait(true);
            return result ?? MapActionResult.Fail("the map action returned nothing");
        }
        catch (Exception e)
        {
            if (a.Owner is { } m) m.Log.Error(e, $"the map action {a.Id} threw");
            else MapCalls.Log(LogLevel.Error, $"{a.Mod}: the map action {a.Id} threw: {e}");
            return MapActionResult.Fail("the map action failed on the server (its log says why)");
        }
    }

    private static bool Admit(EntityId player, long now) => Admit(Recent, player, now);

    /// <summary>Anti-abuse (a remote player's requests, not a limit on mods): at most <see cref="RatePer10s"/> of one kind of
    /// request a player per 10 seconds.</summary>
    internal static bool Admit(Dictionary<EntityId, Queue<long>> recent, EntityId player, long now)
    {
        lock (Lock)
        {
            if (!recent.TryGetValue(player, out var q)) recent[player] = q = new Queue<long>();
            while (q.Count > 0 && now - q.Peek() >= 10_000) q.Dequeue();
            if (q.Count >= RatePer10s) return false;
            q.Enqueue(now);
            if (recent.Count > 512) foreach (var k in recent.Where(kv => kv.Value.Count == 0).Select(kv => kv.Key).ToList()) recent.Remove(k);
            return true;
        }
    }

    /// <summary>A request that came in over the network: served on the tick thread, answered to its sender.</summary>
    internal static void OnRequest(MapActionWire w, MapSender from)
    {
        var t = MapRuntime.Transport;
        _ = Answer(w, from, t);
    }

    private static async Task Answer(MapActionWire w, MapSender from, IMapTransport t)
    {
        MapActionResult r;
        try { r = await Serve(w, from, t.NowMs).ConfigureAwait(true); }
        catch (Exception e)
        {
            MapCalls.Log(LogLevel.Error, $"serving a map action failed: {e}");
            r = MapActionResult.Fail("the server could not serve the map action");
        }
        t.Answer(from, new MapAnswerWire(w.Request, (byte)r.Status, Fit(r.Reason, MapAnswerWire.MaxText),
            Fit(r.Message, MapAnswerWire.MaxText)));
    }

    /// <summary><paramref name="s"/> cut to at most <paramref name="maxBytes"/> UTF-8 bytes, at a whole character (the
    /// client reads each text of an answer with that limit and drops an answer that exceeds it).</summary>
    internal static string Fit(string? s, int maxBytes)
    {
        if (string.IsNullOrEmpty(s)) return "";
        if (Encoding.UTF8.GetByteCount(s) <= maxBytes) return s;
        int i = 0, bytes = 0;
        while (i < s.Length)
        {
            var n = char.IsHighSurrogate(s[i]) && i + 1 < s.Length && char.IsLowSurrogate(s[i + 1]) ? 2 : 1;
            var b = Encoding.UTF8.GetByteCount(s.AsSpan(i, n));
            if (bytes + b > maxBytes) break;
            bytes += b;
            i += n;
        }
        return s[..i];
    }

    internal static void ResetForTests()
    {
        lock (Lock)
        {
            Actions.Clear();
            Watched.Clear();
            Recent.Clear();
        }
    }
}

internal static class MapActionClient
{
    internal const int TimeoutMs = 10_000;
    private const string TimeoutReason = "no answer from the server";
    private static readonly ConcurrentDictionary<uint, (TaskCompletionSource<MapActionResult> Tcs, long At)> Pending = new();
    private static int _next;

    internal static Task<MapActionResult> Run(string mod, string id, MapClick click, string? argument)
    {
        // on a game client also the client step that fails a request after the limit (Expire): a mod may run actions
        // without ever touching the map's menu or clicks (a chat command, a key)
        MapRuntime.EnsureClient();
        var t = MapRuntime.Transport;
        var req = (uint)Interlocked.Increment(ref _next);
        var w = new MapActionWire(req, mod, id, click.Position.X, click.Position.Z, click.Height, (byte)click.Button,
            (byte)click.Mods, click.Marker, argument);
        if (t.IsHosting)
        {
            // a hosted game: the server world is this process; the asker is the host's own player
            // (it waits like a network request: a step that never comes, or a mod that unloads first, fails it after 10 s)
            var tcs = new TaskCompletionSource<MapActionResult>(TaskCreationOptions.RunContinuationsAsynchronously);
            var sentAt = t.NowMs;
            Pending[req] = (tcs, sentAt);
            var owner = MapActionServer.Find(mod, id)?.Owner;
            var from = new MapSender(t.LocalPlayer, "host", 0, null, true);
            t.PostServer(owner, () =>
            {
                if (tcs.Task.IsCompleted) return;
                if (t.NowMs - sentAt >= TimeoutMs)
                {
                    t.PostClient(() => OnAnswer(req, MapActionResult.Fail(TimeoutReason)));
                    return;
                }
                MapActionServer.Serve(w, from, sentAt).ContinueWith(task =>
                {
                    var r = task.IsCompletedSuccessfully ? task.Result : MapActionResult.Fail("the map action failed");
                    t.PostClient(() => OnAnswer(req, r));
                }, TaskScheduler.Default);
            });
            return tcs.Task;
        }
        if (!t.ServerHasKiln) return Task.FromResult(MapActionResult.Fail("this server runs no Kiln: map actions need Kiln on the server"));
        var pending = new TaskCompletionSource<MapActionResult>(TaskCreationOptions.RunContinuationsAsynchronously);
        Pending[req] = (pending, t.NowMs);
        if (!t.SendToServer(w))
        {
            Pending.TryRemove(req, out _);
            return Task.FromResult(MapActionResult.Fail("the request could not be sent to the server"));
        }
        return pending.Task;
    }

    internal static void OnAnswer(MapAnswerWire a) => OnAnswer(a.Request, a.Result);

    private static void OnAnswer(uint request, MapActionResult r)
    {
        if (Pending.TryRemove(request, out var p)) p.Tcs.TrySetResult(r);
    }

    /// <summary>Requests older than the timeout fail (main thread, each client step).</summary>
    internal static void Expire(long now)
    {
        foreach (var kv in Pending)
            if (now - kv.Value.At >= TimeoutMs && Pending.TryRemove(kv.Key, out var p))
                p.Tcs.TrySetResult(MapActionResult.Fail(TimeoutReason));
    }

    /// <summary>The client world went: nothing will answer.</summary>
    internal static void FailAll(string why)
    {
        foreach (var kv in Pending)
            if (Pending.TryRemove(kv.Key, out var p)) p.Tcs.TrySetResult(MapActionResult.Fail(why));
    }

    internal static int PendingCount => Pending.Count;

    internal static void ResetForTests()
    {
        Pending.Clear();
        _next = 0;
    }
}

/// <summary>kiln:map over Kiln.Network (the game).</summary>
internal sealed class NetworkMapTransport : IMapTransport
{
    internal const string ChannelName = "kiln:map";
    private NetChannel? _channel;

    public bool ServerHasKiln => Network.ServerHasKiln && Network.Server is { } s && s.HasChannel(ChannelName);
    public bool IsHosting => Client.Available && Client.IsHosting;
    public EntityId LocalPlayer => Client.Available ? Client.LocalPlayer : EntityId.None;
    public long NowMs => Environment.TickCount64;

    public void Open(Action<MapActionWire, MapSender> onRequest, Action<MapAnswerWire> onAnswer)
    {
        if (_channel is not null || !Network.Available) return;
        _channel = Network.Channel(ChannelName, "1", required: false, maxMessageBytes: 4096);
        _channel.Register<MapActionWire>(MapActionWire.Id, static (m, w) => m.Encode(w), static (ref NetReader r) => MapActionWire.Decode(ref r),
            (m, ctx) => onRequest(m, new MapSender(ctx.Player, ctx.Sender.Name, ctx.Sender.AccountId, ctx.Sender, false)), NetDirection.ToServer);
        _channel.Register<MapAnswerWire>(MapAnswerWire.Id, static (m, w) => m.Encode(w), static (ref NetReader r) => MapAnswerWire.Decode(ref r),
            (m, _) => onAnswer(m), NetDirection.ToClient);
    }

    public bool SendToServer(MapActionWire request) => _channel?.SendToServer(request) ?? false;

    public bool Answer(MapSender to, MapAnswerWire answer) => to.Peer is NetPeer p && _channel is { } c && c.SendTo(p, answer);

    public void PostClient(Action work) => Client.Post(work);

    public void PostServer(ModContext? mod, Action work)
    {
        if (mod is not null) mod.Scheduler.Post(work);
        else NativeMapActionsRuntime.PostServer(work);
    }
}
