// SPDX-License-Identifier: MIT
// EMF mods' switch on the Kiln menu's Mods page (owner pick 12-06, Nexus 301). Since 0.2.0-dev.32.23 Kiln hosts EMF mods
// itself, so EMF's console and its Mods tab, where players switched EMF mods, do not run under Kiln. The page's Enable /
// Disable (ShroudForge's switch there, PageModsDetail.cs) writes kiln-emf's own switch, `enabled` in
// <configDir>/emf/<id>.ini, for the next start (native/plugins/emf/src/settings.cpp; docs/kiln/emf.md "Which mods load").
// A profile entry the launcher's profile has off stays off whatever the ini says: its switch shows, disabled.
// Threads (as ShroudForgeUi): the page never touches a file on the render thread. The ini is read on a worker at most once
// a second per mod while the page shows it; switches go to one writer thread.
using System.Collections.Concurrent;
using System.Text;

namespace Kiln;

/// <summary>What an EMF mod's switch needs, from kiln-emf's emf.json and the launcher's profile.</summary>
/// <param name="ConfigDir">kiln-emf's config folder (the profile's configDir, else &lt;game&gt;/kiln/config).</param>
/// <param name="Enabled">The mod's switch at this start.</param>
/// <param name="OffInProfile">A profile entry switched off in the launcher's profile: its ini cannot turn it on.</param>
/// <param name="Needs">The ids of the mods it needs (its required dependencies).</param>
internal sealed record EmfFacts(string ConfigDir, bool Enabled, bool OffInProfile, IReadOnlyList<string> Needs);

internal enum EmfSwitchKind
{
    None = 0,
    Switch = 1,
    OffInProfile = 2,
}

/// <summary>The switch of an EMF row (pure: the detail's tests check it per kind of EMF mod).</summary>
internal static class EmfSwitch
{
    public static EmfSwitchKind KindOf(CatalogMod m) =>
        m.Engine != "emf" || m.Emf is not { ConfigDir.Length: > 0 } e || !EmfIni.ValidId(m.Id) ? EmfSwitchKind.None
        : e.OffInProfile ? EmfSwitchKind.OffInProfile : EmfSwitchKind.Switch;

    /// <summary>The ini the switch writes; null without a switch.</summary>
    public static string? IniPath(CatalogMod m) => KindOf(m) == EmfSwitchKind.None ? null : EmfIni.PathOf(m.Emf!.ConfigDir, m.Id);

    /// <summary>The EMF mods switched on that stop when <paramref name="m"/> is off: they need it, or a mod that stops with it
    /// (EMF's Lua host and its scripts). Their names, in the catalog's order.</summary>
    public static IReadOnlyList<string> Dependants(CatalogMod m, CatalogSnapshot s)
    {
        var stopped = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { m.Id };
        var names = new List<string>();
        for (var more = true; more;)
        {
            more = false;
            foreach (var x in s.Mods)
                if (x.Engine == "emf" && x.Emf is { Enabled: true } e && !stopped.Contains(x.Id) && e.Needs.Any(stopped.Contains))
                {
                    stopped.Add(x.Id);
                    names.Add(ModsRules.DisplayName(x));
                    more = true;
                }
        }
        return names;
    }
}

/// <summary>Kiln does not change an EMF mod's ini: why (a text key, else plain words), made when shown (the language may
/// change).</summary>
internal sealed class EmfIniRefused(string file, string why, bool key = true) : Exception
{
    public override string Message
    {
        get
        {
            var words = key ? KilnText.T(why) : why;
            return KilnText.T("emf.switch.refused", ("file", file), ("why", words));
        }
    }
}

/// <summary>`enabled` in kiln-emf's &lt;configDir&gt;/emf/&lt;id&gt;.ini, read as kiln-emf reads it (settings.cpp parse_ini,
/// make_store): a UTF-8 byte order mark skipped; lines trimmed of spaces, tabs and CR; ; and # comments; the first section
/// named the id (any case), and the last `enabled` (any case) in it; 1/true/yes/on, 0/false/no/off. A write changes only
/// that value's bytes; a missing key goes under the section's header, a missing section at the end, a missing file is made
/// with the section. Links, UTF-16 files (the menu leaves their encoding alone) and large files are refused.</summary>
internal static class EmfIni
{
    public const int MaxBytes = 1 << 20;

    private const string Header =
        "; EMF mod settings, kept by Kiln (kiln-emf). Section [<mod>]: enabled=0/1 switches the mod at the next start;\n" +
        "; the other keys are the mod's settings (mod.json). Kiln mirrors this section to <game>/emf/config/<mod>.ini.\n";

    /// <summary>kiln-emf's valid_mod_id: 1-48 of a-z 0-9 _ . - (so never a path).</summary>
    public static bool ValidId(string id) =>
        id.Length is > 0 and <= 48 && id.All(c => c is >= 'a' and <= 'z' or >= '0' and <= '9' or '_' or '.' or '-');

    public static string PathOf(string configDir, string id) => Path.Combine(configDir, "emf", id + ".ini");

    private static bool Space(byte c) => c is (byte)' ' or (byte)'\t' or (byte)'\r';

    private static bool Is(ReadOnlySpan<byte> s, string word) =>
        s.Length == word.Length && Ascii.EqualsIgnoreCase(s, Encoding.ASCII.GetBytes(word));

    private static bool? Bool(ReadOnlySpan<byte> s) =>
        Is(s, "1") || Is(s, "true") || Is(s, "yes") || Is(s, "on") ? true
        : Is(s, "0") || Is(s, "false") || Is(s, "no") || Is(s, "off") ? false : null;

    // Where the id's section and its switch are: the section was found (the offset after its header line, the end of that
    // line), and the switch's value (start, end; -1 without one).
    private static (bool Section, int After, int HeaderEnd, int From, int To) Scan(ReadOnlySpan<byte> b, string id)
    {
        (int, int) Trim(int s, int e, ReadOnlySpan<byte> t)
        {
            while (e > s && Space(t[e - 1])) e--;
            while (s < e && Space(t[s])) s++;
            return (s, e);
        }
        var at = b.StartsWith("\uFEFF"u8) ? 3 : 0;
        bool inside = false;
        int after = -1, headerEnd = -1, from = -1, to = -1;
        while (at < b.Length)
        {
            var nl = b[at..].IndexOf((byte)'\n');
            var stop = nl < 0 ? b.Length : at + nl;
            var (ls, le) = Trim(at, stop, b);
            at = nl < 0 ? b.Length : stop + 1;
            if (ls == le || b[ls] is (byte)';' or (byte)'#') continue;
            if (b[ls] == (byte)'[')
            {
                if (inside) break;  // kiln-emf reads the first section of the name
                var close = b[ls..le].IndexOf((byte)']');
                var (ns, ne) = Trim(ls + 1, close < 0 ? le : ls + close, b);
                if (Is(b[ns..ne], id)) (inside, after, headerEnd) = (true, at, stop);
                continue;
            }
            var eq = b[ls..le].IndexOf((byte)'=');
            if (!inside || eq < 0) continue;
            var (ks, ke) = Trim(ls, ls + eq, b);
            if (Is(b[ks..ke], "enabled")) (from, to) = Trim(ls + eq + 1, le, b);
        }
        return (after >= 0, after, headerEnd, from, to);
    }

    private static bool Wide(ReadOnlySpan<byte> b) => b.StartsWith((ReadOnlySpan<byte>)[0xFF, 0xFE]) || b.StartsWith((ReadOnlySpan<byte>)[0xFE, 0xFF]) || b.Contains((byte)0);

    /// <summary>The switch kiln-emf reads in <paramref name="bytes"/>; null when it has none (the mod's default decides).</summary>
    public static bool? Enabled(ReadOnlySpan<byte> bytes, string id)
    {
        var f = Scan(bytes, id);
        return f.From < 0 ? null : Bool(bytes[f.From..f.To]);
    }

    /// <summary><paramref name="bytes"/> with the switch set (the same array when it already is).</summary>
    public static byte[] SetEnabled(byte[] bytes, string id, bool on)
    {
        var f = Scan(bytes, id);
        var value = on ? "1" : "0";
        var eol = bytes.AsSpan().IndexOf("\r\n"u8) >= 0 ? "\r\n" : "\n";
        if (f.From >= 0)
            return Bool(bytes.AsSpan(f.From, f.To - f.From)) == on ? bytes : [.. bytes[..f.From], .. Encoding.ASCII.GetBytes(value), .. bytes[f.To..]];
        if (f.Section && f.After > f.HeaderEnd)
            return [.. bytes[..f.After], .. Encoding.ASCII.GetBytes("enabled=" + value + eol), .. bytes[f.After..]];
        if (f.Section) return [.. bytes, .. Encoding.ASCII.GetBytes(eol + "enabled=" + value + eol)];
        var gap = bytes.Length == 0 ? "" : bytes[^1] == (byte)'\n' ? eol : eol + eol;
        return [.. bytes, .. Encoding.ASCII.GetBytes(gap + "[" + id + "]" + eol + "enabled=" + value + eol)];
    }

    private static string CheckedPath(string configDir, string id)
    {
        var path = ValidId(id) ? PathOf(configDir, id) : Path.Combine(configDir, "emf", "?.ini");
        if (!ValidId(id)) throw new EmfIniRefused(path, "not an EMF mod id", key: false);
        // Ancestors above configDir belong to the player's layout: linked game folders are supported. Refuse only
        // configDir, its emf child and the ini (the same boundary before creating/opening the sidecar and under its lock).
        foreach (var p in new[] { configDir, Path.Combine(configDir, "emf"), path })
        {
            FileSystemInfo info = p == path ? new FileInfo(p) : new DirectoryInfo(p);
            if (info.LinkTarget is not null || (info.Exists && (info.Attributes & FileAttributes.ReparsePoint) != 0))
                throw new EmfIniRefused(path, "emf.switch.why_link");
        }
        if (Directory.Exists(path)) throw new EmfIniRefused(path, "emf.switch.why_large");
        return path;
    }

    // The ini's bytes (null: no file), after refusing an odd id, a link, a UTF-16, large or non-plain file.
    private static byte[]? Load(string configDir, string id, out string path)
    {
        path = CheckedPath(configDir, id);
        if (!File.Exists(path)) return null;
        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        if (fs.Length > MaxBytes) throw new EmfIniRefused(path, "emf.switch.why_large");
        var bytes = new byte[fs.Length];
        fs.ReadExactly(bytes);
        if (Wide(bytes)) throw new EmfIniRefused(path, "emf.switch.why_wide");
        return bytes;
    }

    /// <summary>The switch the mod's ini has (null: no file, or no switch in it). Worker threads only.</summary>
    public static bool? Read(string configDir, string id) => Load(configDir, id, out _) is { } b ? Enabled(b, id) : null;

    // The same persistent sidecar as kiln-emf's ini_lock.h (CreateFileW share 0). Never delete the sidecar: deleting it
    // would let another writer lock a different file. Contention waits only on this worker, never on the render thread.
    private static FileStream TakeLock(string path)
    {
        var until = Environment.TickCount64 + 2000;
        while (true)
        {
            var info = new FileInfo(path + ".lock");
            if (info.LinkTarget is not null || (info.Exists && (info.Attributes & FileAttributes.ReparsePoint) != 0))
                throw new EmfIniRefused(path, "emf.switch.why_link");
            try { return new FileStream(info.FullName, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None); }
            // FileShare.None reports raw EAGAIN (11) on Linux, not a Win32 sharing-violation HRESULT.
            catch (IOException x) when ((x.HResult & 0xFFFF) is 32 or 33 || (OperatingSystem.IsLinux() && x.HResult == 11))
            {
                if (Environment.TickCount64 >= until) throw new EmfIniRefused(path, "emf.switch.why_busy");
                Thread.Sleep(10);
            }
        }
    }

    /// <summary>Sets the switch in the mod's ini; false when it already was so (nothing written). The file is replaced
    /// whole (a temporary file beside it, renamed over it), under the shared writer lock. Worker threads only.</summary>
    public static bool Write(string configDir, string id, bool on)
    {
        var path = CheckedPath(configDir, id);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        using var held = TakeLock(path);
        var old = Load(configDir, id, out _);
        var bytes = old is null ? Encoding.ASCII.GetBytes(Header + "[" + id + "]\nenabled=" + (on ? "1" : "0") + "\n") : SetEnabled(old, id, on);
        if (ReferenceEquals(bytes, old)) return false;
        var tmp = path + ".kiln-" + Guid.NewGuid().ToString("N")[..8] + ".tmp";
        try
        {
            using (var fs = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                fs.Write(bytes);
                fs.Flush(true);
            }
            File.Move(tmp, path, overwrite: true);
        }
        finally
        {
            try { File.Delete(tmp); }  // (gone after the rename)
            catch (Exception) { }
        }
        return true;
    }
}

/// <summary>The page's side of the switch: what it shows (render thread, no file access) and the writer it queues to.</summary>
internal static class EmfSwitchUi
{
    private sealed class Entry
    {
        public volatile int On = -1;  // the ini's last read: 1, 0, -1 (none: the start's switch)
        public long ReadAtMs;
        public int Reading;
        public long Generation;
    }

    private static readonly ConcurrentDictionary<string, Entry> Files = new(StringComparer.OrdinalIgnoreCase);
    private static readonly object Lock = new();
    private static readonly Dictionary<string, (string ConfigDir, string Id, string Name, bool On)> Pending = new(StringComparer.OrdinalIgnoreCase);
    private static readonly Dictionary<string, (Func<string> Text, bool Ok)> Results = new(StringComparer.OrdinalIgnoreCase);
    private static readonly AutoResetEvent Wake = new(false);
    private static int _writer;

    /// <summary>The switch as saved: one waiting for the writer, else the ini's last read, else the start's; null when the
    /// mod has no working switch here. Starts a read on a worker when the last one is older than a second.</summary>
    public static bool? SwitchOn(CatalogMod m)
    {
        if (EmfSwitch.KindOf(m) != EmfSwitchKind.Switch || EmfSwitch.IniPath(m) is not { } path) return null;
        lock (Lock)
            if (Pending.TryGetValue(path, out var p)) return p.On;
        var e = Files.GetOrAdd(path, _ => new Entry());
        if (Environment.TickCount64 - Interlocked.Read(ref e.ReadAtMs) > 1000 && Interlocked.CompareExchange(ref e.Reading, 1, 0) == 0)
        {
            var (dir, id) = (m.Emf!.ConfigDir, m.Id);
            Task.Run(() => Refresh(dir, id, e));
        }
        return e.On switch { 1 => true, 0 => false, _ => m.Emf!.Enabled };
    }

    private static void Refresh(string dir, string id, Entry e)
    {
        var generation = Interlocked.Read(ref e.Generation);
        var on = -1;
        try { on = EmfIni.Read(dir, id) is { } b ? b ? 1 : 0 : -1; }
        catch (Exception) { }  // a link, a busy file: the start's switch shows; a write says why
        finally
        {
            lock (e)
                if (e.Generation == generation) e.On = on;
            Interlocked.Exchange(ref e.ReadAtMs, Environment.TickCount64);
            Interlocked.Exchange(ref e.Reading, 0);
        }
    }

    /// <summary>Queues the switch of <paramref name="m"/> (a working switch only) for the writer.</summary>
    public static void Set(CatalogMod m, bool on)
    {
        if (EmfSwitch.KindOf(m) != EmfSwitchKind.Switch || EmfSwitch.IniPath(m) is not { } path) return;
        lock (Lock)
        {
            Pending[path] = (m.Emf!.ConfigDir, m.Id, ModsRules.DisplayName(m), on);
            Results.Remove(path);
        }
        if (Interlocked.Exchange(ref _writer, 1) == 0) new Thread(Writer) { IsBackground = true, Name = "kiln emf switch" }.Start();
        Wake.Set();
    }

    private static void Writer()
    {
        while (true)
        {
            KeyValuePair<string, (string ConfigDir, string Id, string Name, bool On)>[] due;
            lock (Lock) due = [.. Pending];
            foreach (var (path, p) in due)
            {
                Func<string> text;
                var ok = true;
                try
                {
                    var wrote = EmfIni.Write(p.ConfigDir, p.Id, p.On);
                    var e = Files.GetOrAdd(path, _ => new Entry());
                    lock (e)
                    {
                        e.Generation++;
                        e.On = p.On ? 1 : 0;
                    }
                    Interlocked.Exchange(ref e.ReadAtMs, Environment.TickCount64);
                    text = () => KilnText.T(p.On ? "emf.switch.saved_on" : "emf.switch.saved_off", ("mod", p.Name));
                    UiEngine.Log(LogLevel.Info, $"EMF mod {p.Id}: switched {(p.On ? "on" : "off")} for the next start in {path}" +
                                                $"{(wrote ? "" : " (it already was)")}, from the Kiln menu");
                }
                catch (Exception x)  // a refusal or a disk error must not end the one writer
                {
                    ok = false;
                    text = x is EmfIniRefused ? () => x.Message : () => KilnText.T("emf.switch.refused", ("file", path), ("why", x.Message));
                    UiEngine.Log(LogLevel.Warn, $"EMF mod {p.Id}: switch not saved: {x.Message}");
                }
                lock (Lock)
                {
                    if (Pending.TryGetValue(path, out var now) && now == p) Pending.Remove(path);  // a newer switch waits its turn
                    Results[path] = (text, ok);
                }
            }
            lock (Lock)
                if (Pending.Count > 0) continue;
            Wake.WaitOne(30_000);
        }
    }

    /// <summary>What the last write of the mod's switch did, in words; null before any.</summary>
    public static (string Text, bool Ok)? Result(CatalogMod m)
    {
        if (EmfSwitch.IniPath(m) is not { } path) return null;
        lock (Lock)
            return Results.TryGetValue(path, out var r) ? (r.Text(), r.Ok) : null;
    }

    /// <summary>Waits until every queued switch is written (tests).</summary>
    internal static void Flush()
    {
        for (var i = 0; i < 400; i++)
        {
            lock (Lock)
                if (Pending.Count == 0) return;
            Wake.Set();
            Thread.Sleep(10);
        }
        throw new TimeoutException("EMF switch writer did not finish");
    }

    /// <summary>The switch's lines in the mod's details: the detail's notes, then what the last write did.</summary>
    public static void Draw(UiDraw ui, CatalogMod m, IReadOnlyList<(string Text, UiTone Tone)> notes, float k)
    {
        using (ui.FontSize(14 * k))
        {
            foreach (var (text, tone) in notes)
                using (ui.PushColor(UiColorSlot.Text, tone == UiTone.Neutral ? GameColors.Muted : GameColors.Warning))
                    ui.TextWrapped(text);
            if (Result(m) is { } r)
                using (ui.PushColor(UiColorSlot.Text, r.Ok ? GameColors.Ok : GameColors.Warning))
                    ui.TextWrapped(r.Text);
        }
    }
}
