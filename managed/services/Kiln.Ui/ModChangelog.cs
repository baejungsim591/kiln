// SPDX-License-Identifier: MIT
// "What's new" after a Kiln mod updates (docs/kiln/modding/manifest.md "changelog"; docs/kiln/kiln-menu.md). A mod's own
// kiln.mod.json carries its notes per version (ModInfo.Changelog). When a mod that counts now has a higher version than the
// one the player last saw and the notes have entries in between, the main menu shows them once, in one window for every mod
// that updated (ModChangelogScreen). Three parts, none of which needs a game to be tested:
//  - ModChangelogPlan: which mods count and what each says (pure; docs/design "The plan");
//  - ModChangelogSeen: the seen-state file, <game>/kiln/state/mod-changelog.json (per game install, not per launcher
//    profile), read and written on a worker, the render thread reads a copy of the mutes;
//  - ModChangelogNotice: armed once per process like ModStartNotice (at the first main menu, once the start's mods have
//    loaded), it records what needs no window, and opens the window when nothing else of Kiln's is up and the game is at its
//    main menu; never in a world. Kiln's setting and each mod's mute are read again just before the window opens.
// A first start of this Kiln makes a silent baseline for every mod, so it shows nothing: Kiln cannot tell a mod just
// installed from one that was always there, and the Mods page has every entry whenever the player wants them.
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using Kiln.Host;

namespace Kiln;

/// <summary>One mod as the plan sees it: <see cref="ModInfo"/> read once, off the game's list (the seam the tests fill).</summary>
internal sealed record ModChangelogInput(string Id, string Name, string Version, IReadOnlyList<ModChangelogEntry> Changelog, ModState State,
    string? Error)
{
    /// <summary>The input for a mod of <see cref="Mods.All"/>; null when its manifest could not be read (no <see cref="ModInfo"/>:
    /// no version of its own to compare, and no notes).</summary>
    internal static ModChangelogInput? Of(string id, string name, ModState state, string? error, ModInfo? info) =>
        info is null ? null : new ModChangelogInput(id, string.IsNullOrWhiteSpace(name) ? id : name.Trim(), info.Version, info.Changelog, state, error);
}

/// <summary>What the seen-state file holds for one mod: the version whose notes the player has had, whether they asked not to see
/// this mod's updates again, and when (Unix seconds) the record was last written.</summary>
internal readonly record struct ModChangelogRecord(string Seen, bool Muted, long At);

/// <summary>A change to one mod's record. <paramref name="Muted"/> null keeps what the record says.</summary>
internal readonly record struct ModChangelogChange(string Id, string Seen, bool? Muted = null);

/// <summary>One mod in the window: what it went from and to, its new entries newest first (at most
/// <see cref="ModChangelogPlan.MaxEntriesPerMod"/>) and how many older new ones were left out.</summary>
internal sealed record ModChangelogShow(string Id, string Name, string From, string To, IReadOnlyList<ModChangelogEntry> Entries, int Older);

/// <summary>The plan's answer: the mods to show, and the records to write now without showing anything (id to the version seen).</summary>
internal sealed record ModChangelogPlanResult(IReadOnlyList<ModChangelogShow> Show, IReadOnlyDictionary<string, string> SilentUpdates);

internal static class ModChangelogPlan
{
    /// <summary>The most entries one mod shows in the window; the others are counted ("and 4 older versions").</summary>
    internal const int MaxEntriesPerMod = 10;

    /// <summary>Why Kiln.Host leaves a client's <c>side: "server"</c> mod <see cref="ModState.Skipped"/> until the player's own
    /// world starts: the mod is installed and will run, so it counts (Kiln.Api's HostedReasons, which tests cannot see).</summary>
    internal const string HostedWaiting = HostedReasons.Waiting;

    /// <summary>A mod counts when it runs, or waits for the player's own world to run. A failed, disabled, unloaded or skipped
    /// one is not looked at and its record is not changed: it is compared when it next counts.</summary>
    internal static bool Counts(ModChangelogInput m) =>
        m.State == ModState.Loaded || (m.State == ModState.Skipped && m.Error == HostedWaiting);

    /// <summary>What the window shows and what is recorded at once, from the mods, the records and Kiln's setting.</summary>
    internal static ModChangelogPlanResult Make(IEnumerable<ModChangelogInput> mods, IReadOnlyDictionary<string, ModChangelogRecord> seen, bool globalOn)
    {
        var show = new List<ModChangelogShow>();
        var silent = new Dictionary<string, string>(StringComparer.Ordinal);
        var done = new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in mods)
        {
            if (!Counts(m) || !SemVersion.TryParse(m.Version, out var current) || !done.Add(m.Id)) continue;
            var now = current.ToString();
            // no record, or one that says nothing: a baseline (a first start shows nothing, a mod new to the player too)
            if (!seen.TryGetValue(m.Id, out var record) || !SemVersion.TryParse(record.Seen, out var before))
            {
                silent[m.Id] = now;
                continue;
            }
            // the same version, or a lower one (a profile switch, a rollback): the higher one stays recorded
            if (current.CompareTo(before) <= 0) continue;
            if (record.Muted || !globalOn)
            {
                silent[m.Id] = now;
                continue;
            }
            var entries = new List<(SemVersion Version, ModChangelogEntry Entry)>();
            foreach (var e in m.Changelog)
                if (SemVersion.TryParse(e.Version, out var v) && v.CompareTo(before) > 0 && v.CompareTo(current) <= 0) entries.Add((v, e));
            if (entries.Count == 0)
            {
                silent[m.Id] = now;
                continue;
            }
            var newest = entries.OrderByDescending(x => x.Version).Select(x => x.Entry).ToList();
            show.Add(new ModChangelogShow(m.Id, m.Name, before.ToString(), now, newest.Take(MaxEntriesPerMod).ToArray(),
                Math.Max(0, newest.Count - MaxEntriesPerMod)));
        }
        show.Sort(static (a, b) =>
        {
            var c = StringComparer.CurrentCultureIgnoreCase.Compare(a.Name, b.Name);
            return c != 0 ? c : string.CompareOrdinal(a.Id, b.Id);
        });
        return new ModChangelogPlanResult(show, silent);
    }
}

/// <summary>The seen-state file: <c>&lt;game&gt;/kiln/state/mod-changelog.json</c> (<see cref="KilnPaths.State"/>, one per game
/// install: a mod in two launcher profiles must not say the same news twice), written by Kiln.Ui only:
/// <c>{"format": 1, "mods": {"time-weather": {"seen": "1.4.0", "at": 1797000000}, "loud-mod": {"seen": "2.0.1", "muted": true, "at": 1797000000}}}</c>.
/// Read once on a worker, then kept in memory; a write puts a whole new file in place (a temporary file in the same folder
/// moved over the old one) and a write that fails is tried again by the next one. A file that is no JSON, or over 1 MiB, is set
/// aside as <c>mod-changelog.json.bad</c> and Kiln starts empty (which is silent baselines, never a flood); a file of a newer
/// format is read for what this Kiln understands and never written over this start. At most 4,096 mods are kept, the least
/// recently written dropped first. The render thread asks only <see cref="IsMuted"/>, which never touches the disk.</summary>
internal sealed class ModChangelogSeen
{
    internal const string FileName = "mod-changelog.json";
    internal const int FormatVersion = 1, MaxMods = 4096, MaxBytes = 1 << 20;

    private readonly Func<string?> _path;
    private readonly Func<long> _clock;
    private readonly object _lock = new(), _loadLock = new(), _writeLock = new();
    private Dictionary<string, ModChangelogRecord> _records = new(StringComparer.Ordinal);
    // mutes asked for and not yet in a record (the worker has not read the file, or there is no record to put them in)
    private readonly Dictionary<string, bool> _overlay = new(StringComparer.Ordinal);
    private string? _file;
    private bool _loaded, _readOnly, _dirty;
    private int _wanted;

    /// <summary>The store of this game: the file in <see cref="KilnPaths.State"/>.</summary>
    internal static ModChangelogSeen Shared { get; } = new(DefaultFile);

    internal ModChangelogSeen(Func<string?> path, Func<long>? clock = null)
    {
        _path = path;
        _clock = clock ?? (() => DateTimeOffset.UtcNow.ToUnixTimeSeconds());
    }

    private static string? DefaultFile()
    {
        try
        {
            return Path.Combine(KilnPaths.State, FileName);
        }
        catch (Exception)
        {
            return null;
        }
    }

    /// <summary>A mod id as kiln.mod.json allows it (<c>^[a-z0-9][a-z0-9._-]{0,63}$</c>); any other is neither read nor written.</summary>
    internal static bool ValidId(string? id)
    {
        if (string.IsNullOrEmpty(id) || id.Length > 64) return false;
        for (var i = 0; i < id.Length; i++)
        {
            var c = id[i];
            var ok = c is >= 'a' and <= 'z' or >= '0' and <= '9' || (i > 0 && c is '.' or '_' or '-');
            if (!ok) return false;
        }
        return true;
    }

    /// <summary>The file was left as it is this start (a newer Kiln wrote it, or it could not be read): nothing is written to it.</summary>
    internal bool ReadOnly
    {
        get
        {
            lock (_lock) return _readOnly;
        }
    }

    /// <summary>A copy of the records (read the file first: <see cref="EnsureLoaded"/>).</summary>
    internal IReadOnlyDictionary<string, ModChangelogRecord> Records
    {
        get
        {
            lock (_lock) return new Dictionary<string, ModChangelogRecord>(_records, StringComparer.Ordinal);
        }
    }

    /// <summary>Reads the file once. A worker, never the render thread.</summary>
    internal void EnsureLoaded()
    {
        lock (_loadLock)
        {
            lock (_lock)
                if (_loaded) return;
            var file = _path();
            var (records, readOnly) = Read(file);
            lock (_lock)
            {
                _file = file;
                _records = records;
                _readOnly = readOnly;
                _loaded = true;
            }
        }
    }

    /// <summary>Starts the one read of the file on a worker when it has not happened (the Mods page asks every frame; it never
    /// waits). Until it lands <see cref="IsMuted"/> answers false.</summary>
    internal void Want()
    {
        bool loaded;
        lock (_lock) loaded = _loaded;
        if (loaded || Interlocked.Exchange(ref _wanted, 1) != 0) return;
        _ = Task.Run(() =>
        {
            try
            {
                EnsureLoaded();
            }
            catch (Exception e)
            {
                UiEngine.Log(LogLevel.Warn, "mod changelog: the seen file could not be read: " + e.Message);
            }
        });
    }

    /// <summary>The player asked not to see this mod's updates again (the render thread: memory only).</summary>
    internal bool IsMuted(string id)
    {
        lock (_lock)
            return _overlay.TryGetValue(id, out var asked) ? asked : _records.TryGetValue(id, out var r) && r.Muted;
    }

    /// <summary>Records the changes (<c>at</c> now) and writes the file. True when the file now says them; false when it could not
    /// be written (the next write tries again) or must not be (a newer format: it stays as it is, this start remembers in memory).
    /// A worker.</summary>
    internal bool Update(IEnumerable<ModChangelogChange> changes)
    {
        EnsureLoaded();
        var now = _clock();
        lock (_lock)
        {
            foreach (var c in changes)
            {
                if (!ValidId(c.Id) || string.IsNullOrEmpty(c.Seen)) continue;
                var muted = c.Muted ?? (_records.TryGetValue(c.Id, out var old) && old.Muted);
                _records[c.Id] = new ModChangelogRecord(c.Seen, muted, now);
                if (c.Muted is not null) _overlay.Remove(c.Id);
                _dirty = true;
            }
            Trim(_records);
        }
        return Flush();
    }

    /// <summary>The check box of a mod's "Show after updates" switch: <paramref name="muted"/> shows at once, and is written on a
    /// worker (the mod's <c>seen</c> is never changed; a mod with no record gets one at <paramref name="version"/>, its current
    /// version, which is what a start would have made). The task ends when the file does.</summary>
    internal Task SetMuted(string id, bool muted, string? version)
    {
        if (!ValidId(id)) return Task.CompletedTask;
        lock (_lock) _overlay[id] = muted;
        return Task.Run(() =>
        {
            try
            {
                EnsureLoaded();
                lock (_lock)
                {
                    if (_records.TryGetValue(id, out var r)) _records[id] = r with { Muted = muted, At = _clock() };
                    else if (muted && SemVersion.TryParse(version, out var v)) _records[id] = new ModChangelogRecord(v.ToString(), true, _clock());
                    else return;  // un-muting what was never recorded, or a version that is none: the choice stays in memory only
                    _overlay.Remove(id);
                    _dirty = true;
                }
                Flush();
            }
            catch (Exception e)
            {
                UiEngine.Log(LogLevel.Warn, "mod changelog: the choice could not be saved: " + e.Message);
            }
        });
    }

    private bool Flush()
    {
        lock (_writeLock)
        {
            string? file;
            KeyValuePair<string, ModChangelogRecord>[] copy;
            lock (_lock)
            {
                if (_readOnly || _file is null) return false;
                if (!_dirty) return true;
                _dirty = false;
                file = _file;
                copy = [.. _records];
            }
            if (Write(file, copy)) return true;
            lock (_lock) _dirty = true;
            return false;
        }
    }

    // the oldest records (by "at", then id) go when there are more than MaxMods
    private static void Trim(Dictionary<string, ModChangelogRecord> records)
    {
        if (records.Count <= MaxMods) return;
        var drop = records.OrderBy(r => r.Value.At).ThenBy(r => r.Key, StringComparer.Ordinal).Take(records.Count - MaxMods).Select(r => r.Key).ToArray();
        foreach (var id in drop) records.Remove(id);
    }

    private static (Dictionary<string, ModChangelogRecord> Records, bool ReadOnly) Read(string? file)
    {
        var records = new Dictionary<string, ModChangelogRecord>(StringComparer.Ordinal);
        if (file is null) return (records, false);
        string text;
        try
        {
            if (!File.Exists(file)) return (records, false);
            if (new FileInfo(file).Length > MaxBytes)
            {
                SetAside(file, "larger than 1 MiB");
                return (records, false);
            }
            text = File.ReadAllText(file);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // writing it later would put this start's few records over what the file holds
            UiEngine.Log(LogLevel.Warn, $"{file}: {e.Message} (no What's new this start; the file is left as it is)");
            return (records, true);
        }
        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(text, new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
        }
        catch (JsonException e)
        {
            SetAside(file, e.Message);
            return (records, false);
        }
        var readOnly = false;
        using (doc)
        {
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
            {
                SetAside(file, "not a JSON object");
                return (records, false);
            }
            if (root.TryGetProperty("format", out var format) &&
                !(format.ValueKind == JsonValueKind.Number && format.TryGetDouble(out var f) && f <= FormatVersion))
            {
                readOnly = true;
                UiEngine.Log(LogLevel.Warn, $"{file}: written by a newer Kiln (format {format.GetRawText()}): its records are used, the file is left as it is this start");
            }
            if (!root.TryGetProperty("mods", out var mods) || mods.ValueKind != JsonValueKind.Object) return (records, readOnly);
            foreach (var m in mods.EnumerateObject())
            {
                try
                {
                    if (!ValidId(m.Name) || m.Value.ValueKind != JsonValueKind.Object) continue;
                    if (!m.Value.TryGetProperty("seen", out var seen) || seen.ValueKind != JsonValueKind.String || string.IsNullOrEmpty(seen.GetString())) continue;
                    var muted = m.Value.TryGetProperty("muted", out var mu) && mu.ValueKind == JsonValueKind.True;
                    var at = m.Value.TryGetProperty("at", out var a) && a.ValueKind == JsonValueKind.Number && a.TryGetInt64(out var l) ? l : 0;
                    records[m.Name] = new ModChangelogRecord(seen.GetString()!, muted, at);
                }
                catch (InvalidOperationException)
                {
                    // a name or "seen" that is no text (half a surrogate pair: JSON, but no string): that mod starts from a baseline
                }
            }
        }
        Trim(records);
        return (records, readOnly);
    }

    private static void SetAside(string file, string why)
    {
        try
        {
            File.Move(file, file + ".bad", overwrite: true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // the warning below still says what happened
        }
        UiEngine.Log(LogLevel.Warn, $"{file}: {why} (kept as {FileName}.bad; every mod starts from a silent baseline)");
    }

    private static bool Write(string file, KeyValuePair<string, ModChangelogRecord>[] records)
    {
        var temp = file + ".tmp";
        try
        {
            var mods = new JsonObject();
            foreach (var (id, r) in records.OrderBy(r => r.Key, StringComparer.Ordinal))
            {
                var o = new JsonObject { ["seen"] = r.Seen };
                if (r.Muted) o["muted"] = true;
                o["at"] = r.At;
                mods[id] = o;
            }
            var root = new JsonObject { ["format"] = FormatVersion, ["mods"] = mods };
            Directory.CreateDirectory(Path.GetDirectoryName(file)!);
            File.WriteAllText(temp, root.ToJsonString(new JsonSerializerOptions { WriteIndented = true, Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping }));
            File.Move(temp, file, overwrite: true);
            return true;
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Warn, $"saving {file}: {e.Message}");
            try
            {
                File.Delete(temp);
            }
            catch (Exception)
            {
                // a temporary file left behind is overwritten by the next write
            }
            return false;
        }
    }
}

/// <summary>The window of "What's new" as the notice drives it (<see cref="ModChangelogScreen"/>; the tests' fake).</summary>
internal interface IChangelogWindow : IDisposable
{
    bool IsOpen { get; }

    /// <summary>The window closed, by the player or by <see cref="Close"/>.</summary>
    event Action? Closed;

    void Open();

    void Close();

    /// <summary>The "Don't show this mod's updates again" boxes by mod id, as they stand.</summary>
    IReadOnlyDictionary<string, bool> Muted { get; }
}

/// <summary>What the notice reads of the game's screens.</summary>
/// <param name="ScreensKnown">Kiln reads this game build's screens (<c>Ui.Screens.Available</c>); where it does not, the window never opens by itself.</param>
/// <param name="Kind">The screen the player is at.</param>
/// <param name="MenuOpen">The Kiln menu is open.</param>
/// <param name="OpenScreens">How many screens of Kiln's or a mod's are open.</param>
/// <param name="DrawingOff">Why Kiln's overlay does not draw (null: it does).</param>
internal readonly record struct ModChangelogSurface(Func<bool> ScreensKnown, Func<ScreenKind> Kind, Func<bool> MenuOpen, Func<int> OpenScreens,
    Func<string?> DrawingOff);

/// <summary>Everything <see cref="ModChangelogNotice"/> reaches outside itself, so the tests give it fakes.</summary>
internal sealed class ModChangelogSeams
{
    public required ModChangelogSeen Store { get; init; }
    /// <summary>The game's mods, as the plan reads them.</summary>
    public required Func<IReadOnlyList<ModChangelogInput>> Mods { get; init; }
    /// <summary>Kiln's setting "modChangelogs" (kiln/config/menus-client.json), read when the notice is armed and again just before
    /// the window opens.</summary>
    public Func<bool> GlobalOn { get; init; } = () => true;
    /// <summary>The start's mods have loaded (<c>Lifecycle.ModsLoaded</c>).</summary>
    public Func<bool> ModsLoaded { get; init; } = () => true;
    public required ModChangelogSurface Surface { get; init; }
    public required Func<IReadOnlyList<ModChangelogShow>, IChangelogWindow> Window { get; init; }
    /// <summary>Registers what checks about twice a second until it is disposed (a service tick).</summary>
    public required Func<Action, IDisposable> AddTick { get; init; }
    /// <summary>Runs a write on a worker.</summary>
    public Action<Action> Work { get; init; } = static a => _ = Task.Run(a);
    /// <summary>How long the notice waits for the start's mods to finish loading; after that it says nothing.</summary>
    public TimeSpan WaitForMods { get; init; } = TimeSpan.FromMinutes(3);
    public Action<LogLevel, string> Log { get; init; } = static (level, text) => UiEngine.Log(level, text);
}

internal sealed class ModChangelogNotice
{
    private readonly ModChangelogSeams _s;
    private readonly object _lock = new();
    private int _armed;
    private IReadOnlyList<ModChangelogShow> _pending = [];
    private IChangelogWindow? _window;
    private IDisposable? _tick;
    private bool _done, _autoClosing;

    internal ModChangelogNotice(ModChangelogSeams seams) => _s = seams;

    /// <summary>The notice of this game start (Kiln.Ui's own seams).</summary>
    private static readonly Lazy<ModChangelogNotice> Instance = new(() => new ModChangelogNotice(new ModChangelogSeams
    {
        Store = ModChangelogSeen.Shared,
        Mods = () => [.. Kiln.Mods.All.Select(m => ModChangelogInput.Of(m.Id, m.Name, m.State, m.Error, m.Info)).OfType<ModChangelogInput>()],
        GlobalOn = () => GameMenuEntries.ChangelogsShown,
        ModsLoaded = () => Lifecycle.ModsLoaded,
        Surface = new ModChangelogSurface(() => Ui.Screens.Available, () => Ui.Screens.Current.Kind, () => Ui.MenuOpen,
            () => UiEngine.OpenScreens().Count, () => UiNative.DrawingOffReason),
        Window = ModChangelogScreen.Create,
        AddTick = Throttled,
    }));

    private const long CheckEveryMs = 500;

    private static IDisposable Throttled(Action check)
    {
        long last = long.MinValue;
        return ServiceTick.Add("kiln mod changelog", (in TickInfo _) =>
        {
            var now = Environment.TickCount64;
            if (last != long.MinValue && now - last < CheckEveryMs) return;
            last = now;
            check();
        });
    }

    /// <summary>Kiln.Ui started (UiEngine.EnsureStarted, beside <see cref="ModStartNotice.Start"/>): at the main menu already (or
    /// on a game build whose screens Kiln does not read), the notice is armed now; otherwise the first arrival there arms it.</summary>
    public static void Start()
    {
        try
        {
            if (ModStartNotice.AtStart(Ui.Screens.Available, Ui.Screens.Current.Kind)) _ = Instance.Value.Arm();
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Warn, "mod changelog: " + e.Message);
        }
    }

    /// <summary>The game's screen changed (game UI thread): the first arrival at the main menu arms the notice.</summary>
    public static void ScreenChanged(GameScreen before, GameScreen now)
    {
        try
        {
            if (ModStartNotice.Arrives(before.Kind, now.Kind)) _ = Instance.Value.Arm();
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Warn, "mod changelog: " + e.Message);
        }
    }

    /// <summary>Once per process (one game start): waits on a worker until the start's mods have loaded, reads the seen file and
    /// the mod list, records what needs no window, and, when anything is left to show, registers the check that opens the window.
    /// The task ends when that is done (the tests wait for it).</summary>
    internal Task Arm()
    {
        if (Interlocked.Exchange(ref _armed, 1) != 0) return Task.CompletedTask;
        return Task.Run(async () =>
        {
            try
            {
                var until = DateTime.UtcNow + _s.WaitForMods;
                var step = TimeSpan.FromMilliseconds(Math.Clamp(_s.WaitForMods.TotalMilliseconds / 20, 10, 250));
                while (!_s.ModsLoaded() && DateTime.UtcNow < until) await Task.Delay(step).ConfigureAwait(false);
                if (!_s.ModsLoaded())
                {
                    _s.Log(LogLevel.Info, "mod changelog: the mods did not finish loading in time; nothing shown");
                    return;
                }
                Prepare();
            }
            catch (Exception e)
            {
                _s.Log(LogLevel.Warn, "mod changelog: the mod list or the seen file could not be read: " + e.Message);
            }
        });
    }

    private void Prepare()
    {
        _s.Store.EnsureLoaded();
        var plan = ModChangelogPlan.Make(_s.Mods(), _s.Store.Records, _s.GlobalOn());
        if (plan.SilentUpdates.Count > 0) _s.Store.Update(plan.SilentUpdates.Select(u => new ModChangelogChange(u.Key, u.Value)));
        if (plan.Show.Count == 0) return;
        lock (_lock) _pending = plan.Show;
        var tick = _s.AddTick(Check);
        lock (_lock)
        {
            if (_done) tick.Dispose();
            else _tick = tick;
        }
        _s.Log(LogLevel.Info, $"mod changelog: {plan.Show.Count} mod(s) updated with notes; shown at the main menu");
    }

    private bool AtMainMenu() => _s.Surface.ScreensKnown() && _s.Surface.Kind() == ScreenKind.MainMenu;

    // Opens only when all hold: the game is at its main menu, no Kiln menu or other screen is up, and the overlay draws.
    private bool CanOpen() => AtMainMenu() && !_s.Surface.MenuOpen() && _s.Surface.OpenScreens() == 0 && _s.Surface.DrawingOff() is null;

    /// <summary>Twice a second: opens the window when it may, and shuts it (not read) when the game leaves the main menu.</summary>
    internal void Check()
    {
        IChangelogWindow? window;
        lock (_lock)
        {
            if (_done) return;
            window = _window;
        }
        try
        {
            if (window is { IsOpen: true })
            {
                if (AtMainMenu()) return;
                // the game left the main menu: shut it without counting it as read, it opens again at the next arrival
                lock (_lock) _autoClosing = true;
                try
                {
                    window.Close();
                }
                finally
                {
                    lock (_lock) _autoClosing = false;
                }
                return;
            }
            if (!CanOpen()) return;
            if (window is null)
            {
                if (StillShown() is not { } show) return;
                window = _s.Window(show);
                window.Closed += OnClosed;
                lock (_lock) _window = window;
            }
            window.Open();
        }
        catch (Exception e)
        {
            // never again this start: a broken window must not be tried twice a second
            _s.Log(LogLevel.Warn, "mod changelog: the window could not be shown: " + e.Message);
            Finish(window);
        }
    }

    // The mods to show when the window is first made: Kiln's setting and each mod's mute as they stand now, not as the plan read
    // them (the player may have changed either in the Kiln menu at the main menu since, and the plan may have run before Kiln's
    // config was read from its file). What is off now is read without a window, as the plan does it (a mute stays as it is). Null:
    // nothing is left to show, and the notice is done.
    private IReadOnlyList<ModChangelogShow>? StillShown()
    {
        IReadOnlyList<ModChangelogShow> pending;
        lock (_lock) pending = _pending;
        var on = _s.GlobalOn();
        ModChangelogShow[] show = on ? [.. pending.Where(p => !_s.Store.IsMuted(p.Id))] : [];
        if (show.Length == pending.Count) return pending;
        var quiet = pending.Where(p => !show.Contains(p)).Select(p => new ModChangelogChange(p.Id, p.To)).ToArray();
        if (show.Length == 0)
        {
            Finish(null, quiet);
            return null;
        }
        lock (_lock) _pending = show;
        _s.Work(() =>
        {
            try
            {
                _s.Store.Update(quiet);
            }
            catch (Exception e)
            {
                _s.Log(LogLevel.Warn, "mod changelog: the seen file could not be written: " + e.Message);
            }
        });
        return show;
    }

    private void OnClosed()
    {
        IChangelogWindow? window;
        IReadOnlyList<ModChangelogShow> shown;
        lock (_lock)
        {
            if (_autoClosing || _done) return;
            window = _window;
            shown = _pending;
        }
        var boxes = window?.Muted ?? new Dictionary<string, bool>();
        // a ticked box mutes the mod; one left unticked keeps the mute as it is (the window lists no muted mod, so only a mute made
        // while it was open, on the Mods page, is left, and that one stays)
        var changes = shown.Select(s => new ModChangelogChange(s.Id, s.To, boxes.TryGetValue(s.Id, out var muted) && muted ? true : (bool?)null)).ToArray();
        Finish(window, changes);
    }

    // The window will not come back this start. With changes: the player read them, written on a worker with the window's
    // removal (a screen is not taken out of the engine's list from inside its own draw).
    private void Finish(IChangelogWindow? window, ModChangelogChange[]? changes = null)
    {
        IDisposable? tick;
        lock (_lock)
        {
            if (_done) return;
            _done = true;
            tick = _tick;
            _tick = null;
        }
        try
        {
            tick?.Dispose();
        }
        catch (Exception e)
        {
            _s.Log(LogLevel.Warn, "mod changelog: " + e.Message);
        }
        _s.Work(() =>
        {
            try
            {
                if (changes is not null) _s.Store.Update(changes);
            }
            catch (Exception e)
            {
                _s.Log(LogLevel.Warn, "mod changelog: the seen file could not be written: " + e.Message);
            }
            try
            {
                window?.Dispose();
            }
            catch (Exception e)
            {
                _s.Log(LogLevel.Warn, "mod changelog: " + e.Message);
            }
        });
    }
}
