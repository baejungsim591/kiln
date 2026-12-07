// SPDX-License-Identifier: MIT
// MapActions (GitHub issue 154): the server half of a map menu entry. A mod declares an action on the server world (a
// dedicated server, or the hosting client's own) with a permission check it chooses; a client runs it with a click's
// context, and gets ok, refused (with the reason) or failed back. Kiln carries it: Kiln.Network's channel kiln:map from a
// joined client (the server sees the sender's identity from its connection, never from the message), or a direct call
// on the hosting client's server world (the same process). No mod writes networking for it.
using System.Text;

namespace Kiln;

/// <summary>How a map action ended. Since mod API 0.2.29 (dev.32).</summary>
public enum MapActionStatus
{
    /// <summary>It ran and did what it does.</summary>
    Ok = 0,

    /// <summary>Not done: the permission check or the action said no (<see cref="MapActionResult.Reason"/>).</summary>
    Refused = 1,

    /// <summary>Not done: it could not run (no server with Kiln, no such action, no answer, an error).</summary>
    Failed = 2,
}

/// <summary>A map action's answer. Since mod API 0.2.29 (dev.32).</summary>
/// <param name="Status">Ok, refused or failed.</param>
/// <param name="Reason">Why it was refused or failed, in words for the player; null when ok.</param>
public sealed record MapActionResult(MapActionStatus Status, string? Reason) : IKilnResult
{
    /// <summary>It ran (<see cref="MapActionStatus.Ok"/>).</summary>
    public bool Ok => Status == MapActionStatus.Ok;

    /// <summary>A line the action sends back with an ok (shown by the mod's <see cref="MapMenuEntry.OnResult"/>), or
    /// null. A joined client gets at most 512 UTF-8 bytes of it and of a <see cref="Reason"/> (cut at a whole character):
    /// the size of those fields in kiln:map v1's answer, which every Kiln game reads.</summary>
    public string? Message { get; init; }

    /// <summary>Done, with an optional message for the player.</summary>
    public static MapActionResult Done(string? message = null) => new(MapActionStatus.Ok, null) { Message = message };

    /// <summary>Refused, with the reason the player sees.</summary>
    public static MapActionResult Refuse(string reason) => new(MapActionStatus.Refused, reason);

    /// <summary>Failed, with the reason.</summary>
    public static MapActionResult Fail(string reason) => new(MapActionStatus.Failed, reason);
}

/// <summary>A map action as the server got it: who asked, and the click's context. Since mod API 0.2.29 (dev.32).</summary>
/// <param name="Action">The action's id.</param>
/// <param name="Mod">The mod the action is of (the one that registered it, and whose entry asked).</param>
/// <param name="Player">The player who asked: the sender's own player entity on the server world (from its connection,
/// never from the message).</param>
/// <param name="PlayerName">The player's name.</param>
/// <param name="AccountId">The game's account id of the player (0 when unknown).</param>
/// <param name="Position">The clicked world position (height 0 unless <see cref="Height"/> is known).</param>
/// <param name="Marker">The Kiln marker that was under the cursor, or null. Its id and owner are what the client sent: a
/// mod that keeps its own records checks them there.</param>
/// <param name="Argument">The entry's <see cref="MapMenuEntry.Argument"/>, or null.</param>
public sealed record MapActionRequest(string Action, string Mod, EntityId Player, string PlayerName, ulong AccountId,
    WorldPosition Position, MapMarkerRef? Marker, string? Argument)
{
    /// <summary>The asking player's SteamID64, 0 when unknown (kiln.players cannot say, or the player has no entry yet). Kiln
    /// reads it from the same connection as <see cref="Player"/> at the moment the request is built, before the permission
    /// check and the handler run, so it stays right when the player leaves while the handler waits (a later
    /// <c>Players.Find(request.Player)</c> then finds nobody). Since the release after 0.2.0-dev.32.27.</summary>
    public ulong SteamId { get; init; }

    /// <summary>The height the client knew there (a marker's), or null.</summary>
    public double? Height { get; init; }

    /// <summary>The game is hosted by the player who asked: client and server are this process.</summary>
    public bool Hosted { get; init; }

    /// <summary>Kiln asks whether to offer the action to this player (<see cref="MapActions.Offer"/>), not to run it: there is
    /// no click yet, so <see cref="Position"/> is the origin, <see cref="Marker"/> null and <see cref="Argument"/> the
    /// offer's. A permission that depends on the click can let the offer through here: the run checks it again with the
    /// click. Since 0.2.0-dev.32.17.</summary>
    public bool OfferCheck { get; init; }

    /// <summary>How long the client still waits for the answer (its limit is 10 seconds from the request, less a second's
    /// margin for the network here); zero once it has given up, and then an answer only reaches nobody while the action's
    /// effects still happen. Budget a handler that waits (loads, teleports) with it. Since mod API 0.2.29 (dev.32).</summary>
    public TimeSpan TimeLeft => DeadlineMs == 0
        ? TimeSpan.FromMilliseconds(MapActionClient.TimeoutMs)
        : TimeSpan.FromMilliseconds(Math.Max(0, DeadlineMs - MapRuntime.Transport.NowMs));

    /// <summary>The transport's clock when the client stops waiting (0: not served by Kiln).</summary>
    internal long DeadlineMs { get; init; }

    internal IMapGroundWorld? GroundWorld { get; init; }

    /// <summary>The first downward air-to-solid voxel crossing below <paramref name="fromHeight"/>, down to Y=-200.
    /// An occupied origin is not a surface: the search visits lower cells until it reaches air and can hit a floor.
    /// A roof counts; no headroom or collider check is made. Null when no crossing exists in that range, a relevant
    /// segment is unresolved (not loaded, outside the ray grid, or over budget), or the services are unavailable.
    /// Unresolved upper segments never authorize a lower hit. Tick thread. <see cref="FindGroundAsync"/> can load and retry.</summary>
    public WorldPosition? FindGround(double fromHeight = 1500)
    {
        var search = new MapGroundSearch(Position, fromHeight, GroundWorld ?? new MapGroundWorld());
        search.Scan();
        return search.Ground;
    }

    /// <summary><see cref="FindGround"/>, with a load and retries when the column is unresolved. Clear columns return
    /// null without loading. Budget-exhausted searches resume on later mod steps; missing data asks <c>Build.Load</c>
    /// once, then retries the rays' cell cache on each mod step until it answers or <paramref name="timeout"/> (default
    /// <see cref="TimeLeft"/>, including the initial scan) runs out: Kiln sets no retry count (before 0.2.0-dev.32.18
    /// it gave up after 50 retries). <see cref="Timeout.InfiniteTimeSpan"/> searches without a deadline, as in .NET's own
    /// waits, and hands no deadline on to <c>Build.Load</c> (since 0.2.0-dev.32.18; before, it returned null at once, as
    /// any other negative timeout still does). Null at that deadline or when no crossing exists. No ray starts after the deadline;
    /// a native ray already in flight cannot be cancelled, but a late result is discarded. Each null writes one debug-level line with its reason (no coordinates). Tick thread, from a mod's handler.</summary>
    public async Task<WorldPosition?> FindGroundAsync(double fromHeight = 1500, TimeSpan? timeout = null) =>
        (await MapGroundFinder.FindAsync(Position, fromHeight, timeout ?? TimeLeft, GroundWorld ?? new MapGroundWorld())).Ground;
}

/// <summary>Who may run a map action: the check runs on the server before the handler, on the tick thread. Kiln provides
/// these; it never picks one for a mod (<see cref="MapActions.Handle(string, MapPermission, Func{MapActionRequest, MapActionResult})"/>
/// takes one, without a default). Since mod API 0.2.29 (dev.32).</summary>
public abstract record MapPermission
{
    private protected MapPermission() { }

    /// <summary>Null when <paramref name="request"/> may run, else the reason the player sees.</summary>
    public abstract string? Check(MapActionRequest request);

    /// <summary>Every player.</summary>
    public static MapPermission AnyPlayer { get; } = new Fn(_ => null, "any player");

    /// <summary>Server admins only (Kiln.Permissions: <c>Permissions.IsAdmin</c> of the player).</summary>
    public static MapPermission Admin { get; } = new Fn(r =>
        Permissions.IsAdmin(PermissionSubject.ForPlayer(r.Player)) ? null : "only an admin may do this", "admin");

    /// <summary>Players who hold the permission node <paramref name="node"/> (Kiln.Permissions; register it with
    /// <c>Permissions.Register</c>).</summary>
    public static MapPermission Node(string node)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(node);
        return new Fn(r => Permissions.Has(r.Player, node) ? null : $"you need the permission {node}", $"node {node}");
    }

    /// <summary>The owner of the marker the click was on: <paramref name="ownerOf"/> says who owns it (the mod knows: a
    /// base's owner, its own records), or null for nobody. Refused off a marker, for a marker without an owner, and for
    /// everyone else. At an offer check (<see cref="MapActionRequest.OfferCheck"/>: no click, no marker yet) it lets the
    /// offer through; the run checks the marker (since 0.2.0-dev.32.17).</summary>
    public static MapPermission MarkerOwner(Func<MapActionRequest, EntityId?> ownerOf)
    {
        ArgumentNullException.ThrowIfNull(ownerOf);
        return new Fn(r =>
        {
            if (r.OfferCheck && r.Marker is null) return null;  // nothing to check before the click: the run checks it
            if (r.Marker is null) return "this needs a marker";
            var owner = ownerOf(r);
            return owner is { } o && o == r.Player ? null : "only its owner may do this";
        }, "marker owner");
    }

    /// <summary>The mod's own check: <paramref name="check"/> returns null to allow, else the reason.</summary>
    public static MapPermission Custom(Func<MapActionRequest, string?> check)
    {
        ArgumentNullException.ThrowIfNull(check);
        return new Fn(check, "custom");
    }

    /// <summary>Allowed when every one of <paramref name="all"/> allows (the first refusal's reason).</summary>
    /// <exception cref="ArgumentException">No check: an empty AllOf would allow everyone.</exception>
    /// <exception cref="ArgumentNullException">A check is null.</exception>
    public static MapPermission AllOf(params MapPermission[] all)
    {
        var list = Checks(all, nameof(all), "AllOf");
        return new Fn(r => list.Select(p => p.Check(r)).FirstOrDefault(x => x is not null), "all of");
    }

    /// <summary>Allowed when any one of <paramref name="any"/> allows (else the first refusal's reason).</summary>
    /// <exception cref="ArgumentException">No check.</exception>
    /// <exception cref="ArgumentNullException">A check is null.</exception>
    public static MapPermission AnyOf(params MapPermission[] any)
    {
        var list = Checks(any, nameof(any), "AnyOf");
        return new Fn(r =>
        {
            string? first = null;
            foreach (var p in list)
            {
                var why = p.Check(r);
                if (why is null) return null;
                first ??= why;
            }
            return first ?? "not allowed";
        }, "any of");
    }

    private static MapPermission[] Checks(MapPermission[] checks, string param, string what)
    {
        ArgumentNullException.ThrowIfNull(checks, param);
        if (checks.Length == 0) throw new ArgumentException($"MapPermission.{what} needs at least one check (Kiln picks none)", param);
        foreach (var c in checks) ArgumentNullException.ThrowIfNull(c, param);
        return checks.ToArray();
    }

    private sealed record Fn(Func<MapActionRequest, string?> F, string Name) : MapPermission
    {
        public override string? Check(MapActionRequest request) => F(request);
        public override string ToString() => Name;
    }
}

/// <summary>Map actions: the server half of a map menu entry. The server declares an action with its permission check
/// (<see cref="Handle(string, MapPermission, Func{MapActionRequest, MapActionResult})"/>); a client runs it with a click
/// (<see cref="Run"/>, or <see cref="MapMenuEntry.Action"/>). The same mod registers both halves (a mod with side
/// <c>both</c>), or a server mod offers the entry itself (<see cref="Offer"/>, since 0.2.0-dev.32.17): Kiln's game shows it
/// to the players the action's permission lets through, without the mod installed there. Kiln carries the request and the
/// answer: from a joined client over the channel <c>kiln:map</c>, in a hosted game directly. Since mod API 0.2.29
/// (dev.32).</summary>
/// <remarks>
/// <para>The server knows the sender from its connection: <see cref="MapActionRequest.Player"/> is never taken from the
/// message. The marker, position and argument are what the client sent: check what matters (the mod's own records, the
/// distance) in the handler.</para>
/// <para>Kiln does not limit how many actions a mod declares (since 0.2.0-dev.32.17; 64 before). What kiln:map v1's
/// request carries: ids of 1 to 48 of <c>A-Z a-z 0-9 _ . - :</c> and arguments up to 512 UTF-8 bytes. Against a remote
/// player's flood: 20 requests a player per 10 seconds (more are refused). The player's game waits 10 seconds for an answer
/// (then failed).</para>
/// <para>Threads: the permission check and the handler run on the server world's tick thread. <see cref="Run"/> any thread;
/// its task completes on the client's main thread.</para>
/// </remarks>
public static partial class MapActions
{
    /// <summary>The most UTF-8 bytes of <see cref="MapMenuEntry.Argument"/>: the size of that field in the request a
    /// player's game sends (kiln:map v1).</summary>
    public const int MaxArgumentBytes = 512;

    /// <summary>Not used since 0.2.0-dev.32.17: Kiln does not limit how many map actions a mod declares. Before, the most
    /// actions one mod could declare.</summary>
    [Obsolete("Kiln no longer limits how many map actions a mod declares (since 0.2.0-dev.32.17): this value is not used.")]
    public const int MaxActionsPerMod = 64;

    /// <summary>Declares the map action <paramref name="id"/> of the calling mod on the server: <paramref name="permission"/>
    /// is checked first, then <paramref name="handler"/> runs (tick thread). A handler that throws answers failed. Removed
    /// when the mod unloads or the returned handle is disposed. A dedicated server, or the hosting client's server
    /// world.</summary>
    /// <exception cref="ArgumentException">A bad id, or the mod already declared it.</exception>
    /// <exception cref="InvalidOperationException">Not called from a mod's code.</exception>
    [ServerOnly, AnyThread]
    public static IDisposable Handle(string id, MapPermission permission, Func<MapActionRequest, MapActionResult> handler)
    {
        ArgumentNullException.ThrowIfNull(handler);
        return MapActionServer.Add(id, permission, r => Task.FromResult(handler(r)));
    }

    /// <summary>Like <see cref="Handle(string, MapPermission, Func{MapActionRequest, MapActionResult})"/> for a handler
    /// that waits (a teleport): its task's result is the answer (the 10-second limit still applies on the client).</summary>
    [ServerOnly, AnyThread]
    public static IDisposable Handle(string id, MapPermission permission, Func<MapActionRequest, Task<MapActionResult>> handler)
    {
        ArgumentNullException.ThrowIfNull(handler);
        return MapActionServer.Add(id, permission, handler);
    }

    /// <summary>Runs the calling mod's map action <paramref name="id"/> on the server with <paramref name="click"/>'s
    /// context. Game client only. The task always completes (never throws for the server's answers): ok, refused or
    /// failed.</summary>
    /// <exception cref="ArgumentException">A bad id, or an argument longer than <see cref="MaxArgumentBytes"/>.</exception>
    /// <exception cref="InvalidOperationException">Not called from a mod's code.</exception>
    [ClientOnly, AnyThread]
    public static Task<MapActionResult> Run(string id, MapClick click, string? argument = null)
    {
        ValidateId(id, nameof(id));
        ArgumentNullException.ThrowIfNull(click);
        if (argument is not null && Encoding.UTF8.GetByteCount(argument) > MaxArgumentBytes)
            throw new ArgumentException($"a map action's argument is at most {MaxArgumentBytes} UTF-8 bytes", nameof(argument));
        var mod = MapActionServer.CallerId(nameof(Run));
        return MapActionClient.Run(mod, id, click, argument);
    }

    internal static void ValidateId(string id, string param)
    {
        ArgumentNullException.ThrowIfNull(id, param);
        if (id.Length is 0 or > 48 || !id.All(c => c is (>= 'a' and <= 'z') or (>= 'A' and <= 'Z') or (>= '0' and <= '9') or '_' or '.' or '-' or ':'))
            throw new ArgumentException($"a map action id is 1 to 48 of A-Z a-z 0-9 _ . - : ('{MapMenuModel.Quote(id)}')", param);
    }
}
