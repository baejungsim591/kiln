// SPDX-License-Identifier: MIT
// Managed face of kiln.players (native/core/abi/services/kiln_players.h). Usage: docs/kiln/services/players.md.
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln;

/// <summary>The rights of a player's user group (<c>enshrouded_server.json</c> "userGroups"), as the game prints them
/// after "logged in with Permissions:".</summary>
[Flags]
public enum PlayerPermissions : uint
{
    /// <summary>No rights (also what is reported when the rights are unknown: see <see cref="Player.PermissionsKnown"/>).</summary>
    None = 0,
    /// <summary>Kick and ban other players.</summary>
    KickBan = 0x01,
    /// <summary>Open other players' inventories.</summary>
    AccessInventories = 0x02,
    /// <summary>Edit the base.</summary>
    EditBase = 0x04,
    /// <summary>Edit the world.</summary>
    EditWorld = 0x08,
    /// <summary>Extend the base.</summary>
    ExtendBase = 0x10,
    /// <summary>Receive experience.</summary>
    ReceiveExp = 0x20,
}

/// <summary>Where a player is in joining and leaving.</summary>
public enum PlayerState
{
    /// <summary>Connected and loading; no player entity yet.</summary>
    Joining = 1,
    /// <summary>Logged in; the player entity exists.</summary>
    InGame = 2,
    /// <summary>Being removed (disconnect, kick, shutdown).</summary>
    Leaving = 3,
}

/// <summary>Where kiln.players gets its data on this game build.</summary>
public enum PlayerSource
{
    /// <summary>Nothing works (the service is unavailable).</summary>
    None = 0,
    /// <summary>The game server's player records: every field.</summary>
    Records = 1,
    /// <summary>Only the game log (fallback): names, Steam ids, join/leave; no account id, user group or admin bit.</summary>
    GameLog = 2,
}

/// <summary>A player as kiln.players saw them at the last server-world step.</summary>
public sealed partial record Player
{
    /// <summary>The player's entity (1..16 on this build: slot + 1).</summary>
    public EntityId Entity { get; init; }
    /// <summary>The platform name (what the chat and the game log show).</summary>
    public string Name { get; init; } = "";
    /// <summary>SteamID64, from the game log; 0 when unknown.</summary>
    public ulong SteamId { get; init; }
    /// <summary>The game's own admin bit (it gates the admin client's actions). False when unknown; see
    /// <see cref="IsAdminKnown"/>. For server rights use <see cref="Permissions"/>. To let this bit choose a write (an
    /// admin command, a grant), also check <c>Capabilities.Is("players.admin_rights")</c> (since 0.2.0-dev.32.9).</summary>
    public bool IsAdmin { get; init; }
    /// <summary>Where the player stands (metres), as of the last step; null when unknown.</summary>
    public WorldPosition? Position { get; init; }

    /// <summary>The game's player slot (0..15).</summary>
    public int Slot { get; init; }
    /// <summary>Whether the player is joining, in game or leaving.</summary>
    public PlayerState State { get; init; }
    /// <summary>The user group's rights; <see cref="PlayerPermissions.None"/> when unknown (see
    /// <see cref="PermissionsKnown"/>).</summary>
    public PlayerPermissions Permissions { get; init; }
    /// <summary>True when <see cref="Permissions"/> was read from the game's player record. False: it is
    /// <see cref="PlayerPermissions.None"/> because it is unknown (the game-log source has no user group).</summary>
    public bool PermissionsKnown { get; init; }
    /// <summary>True when <see cref="IsAdmin"/> was read from the game. False: it is false because it is unknown.</summary>
    public bool IsAdminKnown { get; init; }
    /// <summary>The game's user-group id (raw); 0 when unknown.</summary>
    public uint UserGroupId { get; init; }
    /// <summary>The game's account id for the player; 0 when unknown.</summary>
    public ulong AccountId { get; init; }
    /// <summary>The game's connection handle (slot | generation &lt;&lt; 6); 0 when unknown.</summary>
    public uint Handle { get; init; }
    /// <summary>Server-world step when Kiln saw the join; 0 if they were in game before Kiln watched.</summary>
    public ulong JoinedStep { get; init; }
    /// <summary>The player's game finished loading and plays (the game's own ready flag, read at the last server-world
    /// step). False when unknown; see <see cref="IsInGameplayKnown"/>. No event fires when it changes: read it each step
    /// (since 0.2.0-dev.32.17).</summary>
    public bool IsInGameplay { get; init; }
    /// <summary>True when <see cref="IsInGameplay"/> was read for this player at the last scan: an in-game player of the
    /// game's records, on a build where <see cref="Players.InGameplayAvailable"/> is true. False: it is false because it is
    /// unknown (since 0.2.0-dev.32.17).</summary>
    public bool IsInGameplayKnown { get; init; }

    /// <summary>The player is logged in: <see cref="State"/> is <see cref="PlayerState.InGame"/>.</summary>
    public bool InGame => State == PlayerState.InGame;
    /// <summary>True when the player's user group has every right in <paramref name="p"/> (see <see cref="PermissionsKnown"/>).</summary>
    public bool Can(PlayerPermissions p) => (Permissions & p) == p;
    /// <summary>The player's name, entity and Steam id, for a log line.</summary>
    public override string ToString() => $"{Name} (entity {Entity}{(SteamId != 0 ? $", steam {SteamId}" : "")})";
}

/// <summary>A join or leave seen by kiln.players.</summary>
/// <param name="Sequence">kiln.players' running event number.</param>
/// <param name="Joined">True for a join, false for a leave.</param>
/// <param name="Step">The server-world step the event was seen in.</param>
/// <param name="Player">The player, as they were at that moment.</param>
public sealed record PlayerEvent(ulong Sequence, bool Joined, ulong Step, Player Player);

/// <summary>What kiln.players can do on this build, and what it saw last.</summary>
/// <param name="Source">Where the player data comes from on this build.</param>
/// <param name="Records">The game's player records were found (the layout resolved and the singleton was captured).</param>
/// <param name="AdminBit">The game's BasicPlayerInfos was found, so <see cref="Player.IsAdmin"/> can be read.</param>
/// <param name="Positions">Positions work (the entity transform and the server world resolved).</param>
/// <param name="GameLog">kiln.players follows the game log.</param>
/// <param name="SingletonMapAgrees">The world's singleton map gives the same objects the registration hook saw.</param>
/// <param name="LayoutConsistent">The last scan found every record consistent.</param>
/// <param name="Slots">How many player slots the game has (16 on this build).</param>
/// <param name="InGame">How many players were in game at the last scan.</param>
/// <param name="Connected">How many records were in use at the last scan: joining, in game and leaving.</param>
/// <param name="LastSequence">The newest event number (0: none yet).</param>
/// <param name="Scans">How many scans were done.</param>
/// <param name="LogLines">How many game log lines were seen.</param>
/// <param name="LogLinesMatched">How many log lines the log tracker understood.</param>
/// <param name="WorldCaptured">The server world object was captured.</param>
/// <param name="ServerPlayersCaptured">The game's <c>ServerPlayers</c> singleton (the first player record) was captured.</param>
/// <param name="BasicPlayerInfosCaptured">The game's <c>BasicPlayerInfos</c> singleton was captured.</param>
/// <param name="Simulated">The lab simulation is on: players are replayed from a log file.</param>
public sealed record PlayersStatus(
    PlayerSource Source, bool Records, bool AdminBit, bool Positions, bool GameLog, bool SingletonMapAgrees,
    bool LayoutConsistent, int Slots, int InGame, int Connected, ulong LastSequence, ulong Scans, ulong LogLines,
    ulong LogLinesMatched, bool WorldCaptured, bool ServerPlayersCaptured, bool BasicPlayerInfosCaptured, bool Simulated);

/// <summary>One raw player record and its BasicPlayerInfos entry (diagnostics).</summary>
/// <param name="Handle">The record's connection handle.</param>
/// <param name="Peer">The machine (peer) handle of the connection.</param>
/// <param name="State">The record's state: 0 free, 1 loading, 2 waiting for login, 3 in game, 4 removing entity, 5 removing, 6 failed.</param>
/// <param name="UserGroup">The record's user group id.</param>
/// <param name="Permissions">The record's permission bits (see <see cref="PlayerPermissions"/>).</param>
/// <param name="Entity">The player entity (0 until it is spawned).</param>
/// <param name="NameLength">The length of the name in the record.</param>
/// <param name="AccountId">The record's account id.</param>
/// <param name="InfoEntity">The entity in the BasicPlayerInfos entry of this slot.</param>
/// <param name="InfoHandle">The handle in the BasicPlayerInfos entry of this slot.</param>
/// <param name="InfoAdminByte">The whole admin byte of the BasicPlayerInfos entry.</param>
/// <param name="InfoNonZeroBytes">How many bytes of the BasicPlayerInfos entry are not zero.</param>
public readonly record struct PlayerSlotRaw(
    uint Handle, uint Peer, uint State, uint UserGroup, uint Permissions, uint Entity, uint NameLength, ulong AccountId,
    uint InfoEntity, uint InfoHandle, uint InfoAdminByte, uint InfoNonZeroBytes);

/// <summary>Who is on the server (kiln.players).</summary>
/// <remarks>
/// <para>Reads (<see cref="All"/>, <see cref="Find(string)"/>, ...) work from any thread: they return the snapshot the
/// service took at the start of the current (or last) server-world step. <see cref="PositionOf"/> reads live on the
/// tick thread.</para>
/// <para><see cref="Joined"/> and <see cref="Left"/> are raised on the tick thread, at the start of the step after the
/// change, inside your mod's tick (an exception counts as a fault of your mod). Subscribe from your mod's code on the
/// tick thread (e.g. <c>OnLoad</c>); handlers are dropped when your mod unloads. Players already in game when you
/// subscribe raise no <see cref="Joined"/>: read <see cref="All"/> first, or use <see cref="JoinedOrPresent"/> (since
/// 0.2.0-dev.31.33), which passes over them once and then raises every join.</para>
/// </remarks>
[ServerOnly]
public static unsafe partial class Players
{
    // ---- native mirror (kiln_players.h) ----
    [StructLayout(LayoutKind.Sequential)]
    internal struct NativePlayer
    {
        public uint Size, Entity, Slot, State, Flags, Permissions, UserGroup, Handle;
        public byte IsAdmin;
        public fixed byte Reserved8[7];
        public ulong AccountId, SteamId;
        public double X, Y, Z;
        public ulong JoinedStep;
        public uint NameLen;
        public fixed byte Name[NameMax];
        public uint Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeEvent
    {
        public ulong Seq;
        public uint Kind, Reserved;
        public ulong Step;
        public NativePlayer Player;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeStatus
    {
        public uint Size, Source;
        public byte Records, Admin, Positions, Log, MapOk, LayoutOk, Simulated, R1;
        public uint Slots, InGame, Connected, Reserved;
        public ulong LastSeq, Scans, LogLines, LogMatched;
        public nuint World, ServerPlayers, BasicInfos;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeSlotRaw
    {
        public uint Size, Handle, Peer, State, UserGroup, Permissions, Entity, NameLen;
        public ulong AccountId;
        public uint InfoEntity, InfoHandle, InfoAdmin, InfoNonzero;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Vec3
    {
        public double X, Y, Z;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<NativeStatus*, int> Status;
        public delegate* unmanaged[Cdecl]<uint, NativePlayer*, uint, uint*, int> List;
        public delegate* unmanaged[Cdecl]<uint, NativePlayer*, int> Get;
        public delegate* unmanaged[Cdecl]<NativeStr, NativePlayer*, int> FindName;
        public delegate* unmanaged[Cdecl]<ulong, NativePlayer*, int> FindSteamId;
        public delegate* unmanaged[Cdecl]<uint, Vec3*, int> Position;
        public delegate* unmanaged[Cdecl]<ulong, NativeEvent*, uint, uint*, int> Events;
        public delegate* unmanaged[Cdecl]<ulong> LastSeq;
        public delegate* unmanaged[Cdecl]<ulong, nint, nint, ulong*, int> Subscribe;
        public delegate* unmanaged[Cdecl]<ulong, int> Unsubscribe;
        public delegate* unmanaged[Cdecl]<uint, NativeSlotRaw*, int> RawSlot;
        public delegate* unmanaged[Cdecl]<NativeStr*, uint, NativePlayer*, uint, uint*, NativeEvent*, uint, uint*, int> ReplayLog;
        public delegate* unmanaged[Cdecl]<uint, Vec3*, int> ProbePosition;
    }

    internal const int NameMax = 128;
    private const int Ok = 0, NotFound = 2, Unavailable = 3, BufferTooSmall = 5;
    private const uint HasPosition = 0x01, HasSteamId = 0x02, HasAdmin = 0x04, HasPermissions = 0x08;
    // kiln-game-value: not a game value: Kiln's own C ABI flag bits (KILN_PLAYER_HAS_GAMEPLAY / KILN_PLAYER_IN_GAMEPLAY, kiln_players.h)
    private const uint HasGameplay = 0x40, InGameplay = 0x80;  // since 0.2.0-dev.32.17

    private static Table* _table;
    private static bool _looked;

    /// <summary>Forgets a remembered miss, so the next use looks for the table again (ServiceCaps.WhenFound: the refresh
    /// found it after all).</summary>
    internal static void LookAgain()
    {
        if (_table == null) _looked = false;
    }

    private static Table* T
    {
        get
        {
            if (_table != null || _looked) return _table;
            _looked = true;
            if (sizeof(NativePlayer) != 224 || sizeof(NativeEvent) != 248 || sizeof(NativeStatus) != 88 ||
                sizeof(NativeSlotRaw) != 56)
                return null; // layout drift between this assembly and the header: refuse rather than misread
            _table = Services.Get<Table>("kiln.players", 1);
            return _table;
        }
    }

    // a KilnUnavailableException is a NotSupportedException: a catch written before dev.27 still catches it
    private static Table* Require(string api) =>
        T != null ? T : throw PlayersCaps.Off(PlayersCaps.Service, $"Players.{api}: kiln.players is unavailable on this server");

    /// <summary>The table is here (the rows; no lookup after the first).</summary>
    internal static bool TableHere => T != null;

    /// <summary>Whether kiln.players reads positions now, and the server world it reads (0: none).</summary>
    internal static (bool Positions, nuint World) PositionsNow()
    {
        var s = ReadStatus();
        return (s.Positions != 0, s.World);
    }

    /// <summary>True when kiln.players is loaded and works on this game build (capability <c>kiln.players</c>).</summary>
    [AnyThread]
    public static bool Available => T != null && Source != PlayerSource.None;

    /// <summary>True when kiln.players reads each in-game player's ready flag (<see cref="Player.IsInGameplay"/>): the
    /// capability row <c>players.gameplay</c>, pending until a server world ran (since 0.2.0-dev.32.17).</summary>
    [AnyThread]
    public static bool InGameplayAvailable => T != null && Capabilities.Is(PlayersCaps.Gameplay);

    /// <summary>Where the data comes from on this build.</summary>
    [AnyThread]
    public static PlayerSource Source => T == null ? PlayerSource.None : (PlayerSource)ReadStatus().Source;

    /// <summary>Players in game, in slot order.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static IReadOnlyList<Player> All => InGameNow(nameof(All));

    /// <summary>Every connection: joining, in game and leaving.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static IReadOnlyList<Player> Connected => List(1, nameof(Connected));

    /// <summary>How many players are in game.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static int Count
    {
        get
        {
            Require(nameof(Count));
            return (int)ReadStatus().InGame;
        }
    }

    /// <summary>The player with this entity id (any state), or null. A player slot's id goes to the next player who
    /// joins: to find a person you kept from an earlier step, use <see cref="FindPerson"/>.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static Player? Find(EntityId entity)
    {
        var t = Require(nameof(Find));
        NativePlayer p;
        return Check(t->Get(entity.Value, &p), nameof(Find)) ? Convert(&p) : null;
    }

    /// <summary>The player with this name, or null. Exact match first, then case-insensitive (ASCII); an in-game
    /// player wins over a joining or leaving one.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static Player? Find(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        var t = Require(nameof(Find));
        if (name.Length == 0) return null;
        var bytes = Encoding.UTF8.GetBytes(name);
        NativePlayer p;
        fixed (byte* b = bytes)
        {
            var s = new NativeStr { Ptr = b, Len = (nuint)bytes.Length };
            return Check(t->FindName(s, &p), nameof(Find)) ? Convert(&p) : null;
        }
    }

    /// <summary>The player with this SteamID64, or null.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static Player? FindBySteamId(ulong steamId)
    {
        var t = Require(nameof(FindBySteamId));
        NativePlayer p;
        return steamId != 0 && Check(t->FindSteamId(steamId, &p), nameof(FindBySteamId)) ? Convert(&p) : null;
    }

    /// <summary>The person <paramref name="person"/> as a player in game now (their current session, whatever slot it
    /// has), or null while they are offline. Unlike <see cref="Find(EntityId)"/> with an id kept from an earlier step,
    /// this never answers with another player who took the slot since. Tick thread.</summary>
    /// <exception cref="KilnUnavailableException"><c>kiln.players</c> is off, or no player source is registered
    /// (<c>identity.players</c>).</exception>
    [TickThreadOnly]
    [RequiresCapability(PlayersCaps.Service)]
    [RequiresCapability("identity.players")]
    public static Player? FindPerson(PlayerRef person)
    {
        if (person.SteamId == 0 && person.CharacterId == Guid.Empty) return null;
        var now = person.Resolve();
        return now.Entity.IsNone ? null : Find(now.Entity) is { InGame: true } p ? p : null;
    }

    /// <summary>True if the entity is a player in game.</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    public static bool IsPlayer(EntityId entity) => Find(entity) is { InGame: true };

    /// <summary>The player's position now (tick thread) or at the last step (other threads); null if the entity is
    /// not a player in game or has no transform. Throws <see cref="KilnUnavailableException"/> (a
    /// <see cref="NotSupportedException"/>) naming <c>players.positions</c> when positions do not work now (no server
    /// world yet, or this build).</summary>
    [AnyThread]
    [RequiresCapability(PlayersCaps.Service)]
    [RequiresCapability(PlayersCaps.Positions)]
    public static WorldPosition? PositionOf(EntityId entity)
    {
        var t = Require(nameof(PositionOf));
        Vec3 v;
        var rc = t->Position(entity.Value, &v);
        if (rc == Unavailable) throw PlayersCaps.Off(PlayersCaps.Positions, "Players.PositionOf: positions are unavailable on this build");
        return rc == Ok ? new WorldPosition(v.X, v.Y, v.Z) : null;
    }

    // ---- events ----
    private sealed class ModState(ModContext context)
    {
        public readonly ModContext Context = context;
        public Action<Player>? Joined, Left;
        public ulong Cursor;
        public TickHandler? Pump;
        public readonly List<Arrivals> Present = [];
    }

    // One JoinedOrPresent handler: its pass over who is in game, then the joins after it. A session is (entity, joined
    // step): a join the pass already covered is not raised again, a rejoin is a new session.
    private sealed class Arrivals(Action<Player> handler)
    {
        public readonly Action<Player> Handler = handler;
        public bool Passed;
        public ulong After;  // the newest event when the pass ran: older ones are in it
        public long Session;  // the server world of Seen: ids and steps start again in the next one (a hosted game)
        public readonly HashSet<(uint Entity, ulong Step)> Seen = [];
    }

    private static readonly Dictionary<ModContext, ModState> _mods = new();
    private static readonly object _lock = new();

    /// <summary>A player logged in (their entity exists). Raised on the tick thread in your mod's tick.</summary>
    [RequiresCapability(PlayersCaps.Service)]
    public static event Action<Player> Joined
    {
        add => Attach(nameof(Joined)).Joined += value;
        remove { if (Existing() is { } s) s.Joined -= value; }
    }

    /// <summary>A player left (disconnect, kick, shutdown). <see cref="Player"/> is as they were last seen in game.</summary>
    [RequiresCapability(PlayersCaps.Service)]
    public static event Action<Player> Left
    {
        add => Attach(nameof(Left)).Left += value;
        remove { if (Existing() is { } s) s.Left -= value; }
    }

    /// <summary>Every player in game, once: first those already in game when you subscribe (a hot reload, a mod that
    /// starts late, a world its players reached first), at the start of the next step, then each player who logs in, as
    /// <see cref="Joined"/> raises them. One join is raised once, never by both; a player who leaves and comes back is
    /// raised again. Raised on the tick thread in your mod's tick; each handler gets its own pass, so one subscribed later
    /// still sees everyone. Dropped when your mod unloads. Since 0.2.0-dev.31.33 (Living Legends #28).
    /// <para>The pass is what you opt into by subscribing here: nothing else replays. <see cref="Joined"/>,
    /// <see cref="Left"/>, <see cref="PlayerJoinedEvent"/> and Kiln's other events (a base visit, for one) never raise
    /// anything for what happened before you subscribed.</para></summary>
    [RequiresCapability(PlayersCaps.Service)]
    public static event Action<Player> JoinedOrPresent
    {
        add
        {
            if (value is null) return;
            var s = Attach(nameof(JoinedOrPresent));
            lock (_lock) s.Present.Add(new Arrivals(value));
        }
        remove
        {
            if (value is null || Existing() is not { } s) return;
            lock (_lock)
            {
                var i = s.Present.FindLastIndex(a => a.Handler == value);
                if (i >= 0) s.Present.RemoveAt(i);
            }
        }
    }

    private static ModState? Existing()
    {
        var ctx = ModContext.CurrentMod;
        if (ctx == null) return null;
        lock (_lock) return _mods.GetValueOrDefault(ctx);
    }

    private static ModState Attach(string api)
    {
        var t = Require(api);
        var ctx = ModContext.CurrentMod ?? throw new InvalidOperationException(
            $"Players.{api}: subscribe from your mod's code on the tick thread (OnLoad, a tick handler, Scheduler.Post)");
        lock (_lock)
        {
            if (_mods.TryGetValue(ctx, out var existing)) return existing;
            var s = new ModState(ctx) { Cursor = t->LastSeq() };
            s.Pump = (in TickInfo _) => Pump(s);
            ctx.Tick.Pre += s.Pump;
            ctx.Retiring += () =>
            {
                lock (_lock)
                {
                    _mods.Remove(ctx);
                    s.Present.Clear();
                }
                s.Joined = s.Left = null;
                s.Pump = null;
            };
            _mods[ctx] = s;
            return s;
        }
    }

    private static void Pump(ModState s)
    {
        var t = T;
        if (t == null) return;
        Arrivals[] present;
        lock (_lock) present = s.Present.Count == 0 ? [] : s.Present.ToArray();
        var session = Lifecycle.ServerSession;
        foreach (var a in present)
        {
            if (!a.Passed) Pass(t, s, a);
            else if (a.Session != session)
            {
                a.Seen.Clear();  // another world: its players arrive with their joins
                a.Session = session;
            }
        }
        if (s.Joined == null && s.Left == null && present.Length == 0) return;
        if (t->LastSeq() <= s.Cursor) return;
        var buf = stackalloc NativeEvent[8];
        for (var round = 0; round < 8; round++)
        {
            uint n = 0;
            if (t->Events(s.Cursor, buf, 8, &n) != Ok || n == 0) return;
            for (var i = 0; i < n; i++)
            {
                var e = &buf[i];
                if (e->Seq <= s.Cursor) continue;
                s.Cursor = e->Seq;
                var p = Convert(&e->Player);
                if (e->Kind == 1) s.Joined?.Invoke(p);
                else if (e->Kind == 2) s.Left?.Invoke(p);
                foreach (var a in present)
                {
                    if (!a.Passed || e->Seq <= a.After) continue;
                    if (e->Kind == 1)
                    {
                        if (a.Seen.Add((p.Entity.Value, p.JoinedStep)) && Live(s, a)) a.Handler(p);
                    }
                    else if (e->Kind == 2) a.Seen.Remove((p.Entity.Value, p.JoinedStep));
                }
            }
            if (n < 8) return;
        }
    }

    // A JoinedOrPresent handler's pass over who is in game now (the snapshot of this step).
    private static void Pass(Table* t, ModState s, Arrivals a)
    {
        a.Passed = true;
        a.After = t->LastSeq();
        a.Session = Lifecycle.ServerSession;
        foreach (var p in List(0, nameof(JoinedOrPresent)))
            if (p.InGame && a.Seen.Add((p.Entity.Value, p.JoinedStep)) && Live(s, a)) a.Handler(p);
    }

    // still subscribed (an earlier handler of this step may have removed it)
    private static bool Live(ModState s, Arrivals a)
    {
        lock (_lock) return s.Present.Contains(a);
    }

    // ---- for the event bus (PlayerEvents.cs) ----
    internal static ulong LastSequence => T != null ? T->LastSeq() : 0;

    /// <summary>Up to <paramref name="max"/> events after <paramref name="cursor"/>, converted.</summary>
    internal static List<PlayerEvent> EventsAfter(ulong cursor, int max)
    {
        var list = new List<PlayerEvent>();
        var t = T;
        if (t == null) return list;
        var buf = stackalloc NativeEvent[8];
        while (list.Count < max)
        {
            uint n = 0;
            if (t->Events(cursor, buf, 8, &n) != Ok || n == 0) break;
            for (var i = 0; i < n; i++)
            {
                var e = &buf[i];
                if (e->Seq <= cursor) continue;
                cursor = e->Seq;
                if (e->Kind is 1 or 2) list.Add(new PlayerEvent(e->Seq, e->Kind == 1, e->Step, Convert(&e->Player)));
            }
            if (n < 8) break;
        }
        return list;
    }

    // ---- diagnostics ----
    /// <summary>Diagnostics and testing: status, raw records, the log tracker.</summary>
    public static class Diagnostics
    {
        /// <summary>What the service can do and saw last; null when kiln.players is not loaded.</summary>
        public static PlayersStatus? Status
        {
            get
            {
                if (T == null) return null;
                var s = ReadStatus();
                return new PlayersStatus((PlayerSource)s.Source, s.Records != 0, s.Admin != 0, s.Positions != 0,
                    s.Log != 0, s.MapOk != 0, s.LayoutOk != 0, (int)s.Slots, (int)s.InGame, (int)s.Connected,
                    s.LastSeq, s.Scans, s.LogLines, s.LogMatched, s.World != 0, s.ServerPlayers != 0, s.BasicInfos != 0,
                    s.Simulated != 0);
            }
        }

        /// <summary>One player record as the game holds it. Tick thread. Null when the records are unavailable or the
        /// slot is out of range.</summary>
        [TickThreadOnly]
        public static PlayerSlotRaw? RawSlot(int slot)
        {
            var t = Require(nameof(RawSlot));
            Services.RequireTickThread("Players.Diagnostics.RawSlot");
            if (slot < 0) return null;
            NativeSlotRaw r = default;
            r.Size = (uint)sizeof(NativeSlotRaw);
            if (t->RawSlot((uint)slot, &r) != Ok) return null;
            return new PlayerSlotRaw(r.Handle, r.Peer, r.State, r.UserGroup, r.Permissions, r.Entity, r.NameLen,
                r.AccountId, r.InfoEntity, r.InfoHandle, r.InfoAdmin, r.InfoNonzero);
        }

        /// <summary>The position path used for players (GetEntityTransform on the captured server world), for any
        /// entity: checks it on a server with no players. Tick thread; null if there is no such entity.</summary>
        [TickThreadOnly]
        public static WorldPosition? ProbePosition(EntityId entity)
        {
            var t = Require(nameof(ProbePosition));
            Services.RequireTickThread("Players.Diagnostics.ProbePosition");
            Vec3 v;
            return t->ProbePosition(entity.Value, &v) == Ok ? new WorldPosition(v.X, v.Y, v.Z) : null;
        }

        /// <summary>Runs a fresh copy of the service's game-log tracker over <paramref name="messages"/> (one game log
        /// message each; "\n" inside one is fine; the log file's "[I hh:mm:ss,mmm] " prefix is accepted) and returns
        /// the players it ends with (any state) and the events it raised. Touches no game state; any thread.</summary>
        public static (IReadOnlyList<Player> Players, IReadOnlyList<PlayerEvent> Events) ReplayLog(IReadOnlyList<string> messages)
        {
            ArgumentNullException.ThrowIfNull(messages);
            var t = Require(nameof(ReplayLog));
            var handles = new GCHandle[messages.Count];
            var strs = new NativeStr[messages.Count];
            try
            {
                for (var i = 0; i < messages.Count; i++)
                {
                    var b = Encoding.UTF8.GetBytes(messages[i] ?? "");
                    handles[i] = GCHandle.Alloc(b, GCHandleType.Pinned);
                    strs[i] = new NativeStr { Ptr = (byte*)handles[i].AddrOfPinnedObject(), Len = (nuint)b.Length };
                }
                var players = new NativePlayer[64];
                var events = new NativeEvent[256];
                uint np = 0, ne = 0;
                fixed (NativeStr* s = strs)
                fixed (NativePlayer* p = players)
                fixed (NativeEvent* e = events)
                {
                    var rc = t->ReplayLog(s, (uint)strs.Length, p, (uint)players.Length, &np, e, (uint)events.Length, &ne);
                    if (rc != Ok && rc != BufferTooSmall) throw new InvalidOperationException($"replay_log failed ({rc})");
                    var outPlayers = new List<Player>();
                    for (var i = 0; i < Math.Min(np, (uint)players.Length); i++) outPlayers.Add(Convert(&p[i]));
                    var outEvents = new List<PlayerEvent>();
                    for (var i = 0; i < Math.Min(ne, (uint)events.Length); i++)
                        outEvents.Add(new PlayerEvent(e[i].Seq, e[i].Kind == 1, e[i].Step, Convert(&e[i].Player)));
                    return (outPlayers, outEvents);
                }
            }
            finally
            {
                foreach (var h in handles)
                    if (h.IsAllocated) h.Free();
            }
        }
    }

    // ---- helpers ----
    private static NativeStatus ReadStatus()
    {
        NativeStatus s = default;
        s.Size = (uint)sizeof(NativeStatus);
        return T != null && T->Status(&s) == Ok ? s : default;
    }

    private static bool Check(int rc, string api) => rc switch
    {
        Ok => true,
        NotFound => false,
        // the table is here and answers "unavailable" (no source on this build, or the test kit switched it off): a plain
        // NotSupportedException still, since the test kit's tests check that exact type (Kiln.TestKit.Tests PlayersTests)
        Unavailable => throw new NotSupportedException($"Players.{api}: kiln.players is unavailable on this build"),
        _ => throw new InvalidOperationException($"Players.{api}: kiln.players returned {rc}"),
    };

    // ---- the in-game list, copied from native once per snapshot ----
    // Native rows change only at a scan (Scans advances) or session end (a nonempty roster becomes empty). Keep the
    // private raw copy, not Player instances: each call must still return fresh Players and names, as List does. Raw
    // rows are never changed after publication, so concurrent readers need only the volatile cache reference.
    private sealed class InGameCache(nint table, NativeStatus status, NativePlayer[] rows, int count)
    {
        public readonly nint Table = table;
        public readonly NativeStatus Status = status;
        public readonly NativePlayer[] Rows = rows;
        public readonly int Count = count;
    }

    private static volatile InGameCache? _inGame;

    private static IReadOnlyList<Player> InGameNow(string api)
    {
        var t = Require(api);
        var before = StatusOf(t);
        // the service answers "unavailable" (or no status): the full read throws or answers exactly as before
        if (before is not { } key || key.Source == 0) return List(0, api);
        var c = _inGame;
        if (c is not null && c.Table == (nint)t && SameSnapshot(c.Status, key)) return ConvertRows(c.Rows, c.Count);
        var (rows, count) = ReadRows(0, api);
        // remembered only when no scan or session end came between the two status reads (another thread's call)
        if (StatusOf(t) is { } after && SameSnapshot(key, after))
            _inGame = new InGameCache((nint)t, key, rows, count);
        return ConvertRows(rows, count);
    }

    private static NativeStatus? StatusOf(Table* t)
    {
        NativeStatus s = default;
        s.Size = (uint)sizeof(NativeStatus);
        return t->Status != null && t->Status(&s) == Ok ? s : null;
    }

    // Every status field the list's rows and its availability can depend on (not the log line counters, which move
    // with every game log line).
    private static bool SameSnapshot(in NativeStatus a, in NativeStatus b) =>
        a.Source == b.Source && a.Records == b.Records && a.Admin == b.Admin && a.Positions == b.Positions && a.Log == b.Log &&
        a.MapOk == b.MapOk && a.LayoutOk == b.LayoutOk && a.Simulated == b.Simulated && a.Slots == b.Slots &&
        a.InGame == b.InGame && a.Connected == b.Connected && a.LastSeq == b.LastSeq && a.Scans == b.Scans &&
        a.World == b.World && a.ServerPlayers == b.ServerPlayers && a.BasicInfos == b.BasicInfos;

    private static IReadOnlyList<Player> List(uint flags, string api)
    {
        var (rows, count) = ReadRows(flags, api);
        return ConvertRows(rows, count);
    }

    private static (NativePlayer[] Rows, int Count) ReadRows(uint flags, string api)
    {
        var t = Require(api);
        var cap = 16u;
        while (true)
        {
            var buf = new NativePlayer[cap];
            uint n = 0;
            int rc;
            fixed (NativePlayer* p = buf) rc = t->List(flags, p, cap, &n);
            if (rc == BufferTooSmall && cap < 1024)
            {
                cap = Math.Max(cap * 2, n);
                continue;
            }
            Check(rc == BufferTooSmall ? Ok : rc, api);
            return (buf, (int)Math.Min(n, cap));
        }
    }

    private static IReadOnlyList<Player> ConvertRows(NativePlayer[] rows, int count)
    {
        var list = new List<Player>(count);
        fixed (NativePlayer* p = rows)
            for (var i = 0; i < count; i++) list.Add(Convert(&p[i]));
        return list;
    }

    internal static Player Convert(NativePlayer* p) => new()
    {
        Entity = new EntityId(p->Entity),
        Name = Encoding.UTF8.GetString(p->Name, (int)Math.Min(p->NameLen, NameMax - 1)),
        SteamId = (p->Flags & HasSteamId) != 0 ? p->SteamId : 0,
        IsAdmin = (p->Flags & HasAdmin) != 0 && p->IsAdmin != 0,
        IsAdminKnown = (p->Flags & HasAdmin) != 0,
        Position = (p->Flags & HasPosition) != 0 ? new WorldPosition(p->X, p->Y, p->Z) : null,
        Slot = (int)p->Slot,
        State = (PlayerState)p->State,
        Permissions = (p->Flags & HasPermissions) != 0 ? (PlayerPermissions)p->Permissions : PlayerPermissions.None,
        PermissionsKnown = (p->Flags & HasPermissions) != 0,
        UserGroupId = p->UserGroup,
        AccountId = p->AccountId,
        Handle = p->Handle,
        JoinedStep = p->JoinedStep,
        IsInGameplay = (p->Flags & HasGameplay) != 0 && (p->Flags & InGameplay) != 0,
        IsInGameplayKnown = (p->Flags & HasGameplay) != 0,
    };
}
