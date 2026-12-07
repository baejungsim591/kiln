// SPDX-License-Identifier: MIT
using System.Globalization;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln.Admin;

internal sealed class StagingError(string message) : Exception(message);

/// <summary>Staged updates (docs/kiln/staged-updates.md): the update_* ops' side. Kiln.Admin only stages (an update, or a mod
/// folder's removal), cancels, requests
/// a rollback and lists; the next start applies (the proxy for Kiln, kiln-core for mods: native/core/src/staged.cpp,
/// whose path rules these mirror). A source is a folder the caller prepared under kiln/staged/incoming (the web mod
/// downloads and checks the signature first); it is copied, never moved or changed, and every file is hashed as it is
/// copied. A staged unit appears at once or not at all: it is built in kiln/staged/.stage-&lt;random&gt; with its
/// staged.json written last, then renamed into place. Nothing here reads or writes kiln/data. Plain System.* code (and
/// Kiln.Api's internal ModPackageReader for a .kiln, 0.2.0-dev.32.25), so a test project links this file as it is.
/// A mod unit names its entry in kiln/mods: a folder, or a package file (&lt;name&gt;.kiln; switched off, it sits in
/// kiln/disabled/kiln). A staged mod replaces every copy of its id, so the next start leaves exactly one.</summary>
internal static class Staging
{
    public const int Format = 1, MaxFiles = 20000, MaxRelPath = 240, ResultsListed = 20, MaxReplaced = 16;
    private static readonly object Gate = new();  // one change of kiln/staged at a time

    /// <summary>Tests only: called at named points of a staging ("manifest": kiln-runtime.json was read; "copy": the files are
    /// about to be copied), so a test can change the source in between. Null in Kiln.</summary>
    internal static Action<string>? TestStep { get; set; }

    /// <summary>Tests only: the free bytes of the volume holding a folder. Null in Kiln: the volume is asked.</summary>
    internal static Func<string, long>? TestFreeSpace { get; set; }

    /// <summary>What a staging leaves free after its copy, besides the size of the world's savegame folder, so the world's
    /// next save still fits (native/core/src/staged.h kFreeHeadroom: the start asks the same before it applies).</summary>
    public const long FreeHeadroom = 2L << 30;

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true, EntryPoint = "GetDiskFreeSpaceExW")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetDiskFreeSpaceEx(string directory, out ulong freeToCaller, out ulong total, out ulong totalFree);

    /// <summary>The bytes free to this process on the volume holding <paramref name="dir"/> (its nearest folder that
    /// exists: a folder mounted elsewhere, or under Wine another Linux filesystem, counts as its own volume); -1 when the
    /// volume cannot be asked.</summary>
    public static long FreeBytes(string dir)
    {
        var d = Path.GetFullPath(dir);
        while (!Directory.Exists(d) && Path.GetDirectoryName(d) is { } up) d = up;
        if (TestFreeSpace is { } test) return test(d);
        try
        {
            if (OperatingSystem.IsWindows())
                return GetDiskFreeSpaceEx(d, out var free, out _, out _) ? (long)Math.Min(free, long.MaxValue) : -1;
            return new DriveInfo(d).AvailableFreeSpace;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
        {
            return -1;
        }
    }

    /// <summary>The world's savegame folder, as the game and Kiln.Saves find it: enshrouded_server.json
    /// <c>saveDirectory</c>, else &lt;game&gt;/savegame.</summary>
    internal static string SaveFolderOf(string game)
    {
        var dir = Path.Combine(game, "savegame");
        if (ReadObject(Path.Combine(game, "enshrouded_server.json")) is { } cfg && Text(cfg, "saveDirectory") is { Length: > 0 } d)
            dir = Path.IsPathRooted(d) ? d : Path.Combine(game, d);
        return Path.GetFullPath(dir);
    }

    private static long FolderBytes(string dir)
    {
        if (!Directory.Exists(dir)) return 0;
        long n = 0;
        try
        {
            var options = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = FileAttributes.ReparsePoint };
            foreach (var f in new DirectoryInfo(dir).EnumerateFiles("*", options)) n += f.Length;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
        }
        return n;
    }

    private static string Bytes(long n) => n >= 1L << 30
        ? string.Create(CultureInfo.InvariantCulture, $"{n} bytes ({n / 1073741824.0:0.00} GiB)")
        : string.Create(CultureInfo.InvariantCulture, $"{n} bytes ({n / 1048576.0:0.0} MiB)");

    /// <summary>A copy of <paramref name="copy"/> bytes into kiln/staged must leave <see cref="FreeHeadroom"/> plus the
    /// world's savegame folder free on that volume: a full disk would cost the world its next save. A volume that cannot
    /// be asked holds nothing back.</summary>
    private static void RoomFor(Layout p, long copy)
    {
        var free = FreeBytes(p.Staged);
        if (free < 0) return;
        var saves = FolderBytes(SaveFolderOf(p.Game));
        var need = copy + FreeHeadroom + saves;
        if (free >= need) return;
        throw new StagingError($"not enough free space on the volume of kiln/staged: {Bytes(need)} needed (the copy, {Bytes(copy)}, then 2 GiB " +
                               $"plus the world's savegame folder, {Bytes(saves)}, left free), {Bytes(free)} free");
    }

    /// <summary>The folders the start renames through (kiln/, kiln/staged and its parts) are plain folders: a link or a
    /// junction there puts the staged files somewhere else, where the start's renames land outside the server folder or
    /// fail across volumes (the start refuses such a unit too: staged.cpp run_unit).</summary>
    private static void PlainStaged(Layout p)
    {
        foreach (var dir in new[]
                 {
                     p.Kiln, p.Staged, Path.Combine(p.Staged, "mods"), Path.Combine(p.Staged, "kiln"), Path.Combine(p.Staged, "tx"),
                     Path.Combine(p.Staged, "previous"), Path.Combine(p.Staged, "previous", "mods"), Path.Combine(p.Staged, "rollback"),
                 })
        {
            var info = new DirectoryInfo(dir);
            if (File.Exists(dir) || (info.Exists && IsLink(info)))
                throw new StagingError($"{dir} is a link, a junction or a file: staged updates need kiln/staged as a plain folder in the server folder");
        }
    }

    /// <summary>The longest full path a Windows start may use (MAX_PATH less its terminator): the proxy and kiln-core run in
    /// the game's process, whose file calls take no longer paths. Wine has no such limit. Tests set it.</summary>
    internal static int? TestMaxPath { get; set; }

    private static readonly Lazy<bool> UnderWine = new(() =>
        OperatingSystem.IsWindows() && NativeLibrary.TryLoad("ntdll.dll", out var ntdll) && NativeLibrary.TryGetExport(ntdll, "wine_get_version", out _));

    private static int? MaxPath => TestMaxPath ?? (OperatingSystem.IsWindows() && !UnderWine.Value ? 259 : null);

    /// <summary>Every full path the start will use for these files (the staged copy, the kept copy in tx/ and previous/,
    /// the target) fits Windows' MAX_PATH; refused at once otherwise, rather than failing three starts in a row.</summary>
    private static void PathsFit(Layout p, string unit, IEnumerable<string> rels)
    {
        if (MaxPath is not { } max) return;
        var kiln = unit == "kiln";
        foreach (var rel in rels)
        {
            var native = rel.Replace('/', Path.DirectorySeparatorChar);
            var paths = kiln
                ? new[] { Path.Combine(p.StagedDir(unit), "files", native), Path.Combine(p.TxDir(unit), "prev", "files", native),
                          Path.Combine(p.PreviousDir(unit), "files", native), Path.Combine(p.Game, native) }
                : new[] { Path.Combine(p.StagedDir(unit), "files", native), Path.Combine(p.TxDir(unit), "prev", "files", native),
                          Path.Combine(p.PreviousDir(unit), "files", native), Path.Combine(p.Mods, unit["mod.".Length..], native) };
            var longest = paths.MaxBy(x => x.Length)!;
            if (longest.Length > max)
                throw new StagingError($"{rel}: the start would use {longest} ({longest.Length} characters), longer than Windows' {max}: " +
                                       "move the server to a shorter folder");
        }
    }

    /// <summary>The gate for an op on the tick thread (cancel, rollback): taken at once or refused, never waited for, so
    /// a staging copy in progress on a pool thread can't stall the server's step.</summary>
    private readonly struct Turn : IDisposable
    {
        private Turn(bool taken) => Taken = taken;
        private bool Taken { get; }
        public static Turn Now()
        {
            if (!Monitor.TryEnter(Gate)) throw new StagingError("an update is being staged right now; try again when it is done");
            return new Turn(true);
        }
        public void Dispose()
        {
            if (Taken) Monitor.Exit(Gate);
        }
    }
    /// <summary>Kiln's own folders, which the manual update of a server pack install replaces whole
    /// (docs/kiln/dedicated-servers.md, "Updating Kiln").</summary>
    internal static readonly string[] PackFolders = ["kiln/dotnet/", "kiln/host/", "kiln/services/", "kiln/sigdb/"];
    private static readonly string[] OwnFolders =
        ["kiln/staged", "kiln/data", "kiln/config", "kiln/logs", "kiln/state", "kiln/backups", "kiln/control", "kiln/crash-reports"];

    /// <summary>The server's folders as Kiln.Admin sees them.</summary>
    internal sealed class Layout(string kiln)
    {
        public string Kiln { get; } = Path.TrimEndingDirectorySeparator(Path.GetFullPath(kiln));
        public string Game => Path.GetDirectoryName(Kiln)!;
        public string Staged => Path.Combine(Kiln, "staged");
        public string Incoming => Path.Combine(Staged, "incoming");
        public string Mods => Path.Combine(Kiln, "mods");
        public string Disabled => Path.Combine(Kiln, "disabled", "kiln");  // packages switched off (the launcher, Kilnwarden)
        public string Receipt => Path.Combine(Kiln, ".install.json");
        public string StagedDir(string unit) => unit == "kiln" ? Path.Combine(Staged, "kiln") : Path.Combine(Staged, "mods", Folder(unit));
        public string PreviousDir(string unit) => unit == "kiln" ? Path.Combine(Staged, "previous", "kiln") : Path.Combine(Staged, "previous", "mods", Folder(unit));
        public string RollbackFile(string unit) => Path.Combine(Staged, "rollback", unit + ".json");
        public string ProbationFile(string unit) => Path.Combine(Staged, "probation", unit + ".json");
        public string TxDir(string unit) => Path.Combine(Staged, "tx", unit);
        public string AttemptsFile(string unit) => Path.Combine(Staged, "attempts", unit);
        private static string Folder(string unit) => unit["mod.".Length..];
    }

    /// <summary>Staging and rollback requests on a dedicated server only: a game client never applies kiln/staged (Kiln.Admin
    /// may run on a client that hosts a session).</summary>
    public static void ServerOnly(bool dedicatedServer)
    {
        if (!dedicatedServer)
            throw new StagingError("staged updates are for a dedicated server: a game client never applies kiln/staged");
    }

    /// <summary>The kiln folder next to the server's exe: where the proxy and kiln-core apply kiln/staged. Kiln.Admin's data
    /// directory does not say where that is (a profile may keep the mods' data in kiln/profiles/&lt;id&gt;/data or the
    /// launcher's library); its grandparent only when the process path is unknown.</summary>
    public static string KilnFolderOf(string? processPath, string dataDirectory) =>
        !string.IsNullOrEmpty(processPath) && Path.GetDirectoryName(Path.GetFullPath(processPath)) is { Length: > 0 } exeDir
            ? Path.Combine(exeDir, "kiln")
            : Path.GetFullPath(Path.Combine(dataDirectory, "..", ".."));

    // ---- path rules (native/core/src/staged.cpp rel_path_ok, kiln_path_ok, mod_folder_ok) ----
    public static bool RelPathOk(string rel, out string why)
    {
        why = "";
        string Fail(string text) => $"path {JsonSerializer.Serialize(rel)}: {text}";
        if (rel.Length == 0) { why = Fail("empty"); return false; }
        int bytes;
        try { bytes = new UTF8Encoding(false, true).GetByteCount(rel); }
        catch (EncoderFallbackException) { why = Fail("not UTF-8"); return false; }
        if (bytes > MaxRelPath) { why = Fail($"longer than {MaxRelPath} bytes"); return false; }
        foreach (var c in rel)
        {
            if (c < 0x20 || c == 0x7F) { why = Fail("a control character"); return false; }
            if (c == '\\') { why = Fail("a backslash (paths use /)"); return false; }
            if (":*?\"<>|".Contains(c)) { why = Fail($"the character {c}"); return false; }
        }
        if (rel[0] == '/') { why = Fail("absolute"); return false; }
        foreach (var seg in rel.Split('/'))
        {
            if (seg.Length == 0) { why = Fail("an empty segment"); return false; }
            if (seg is "." or "..") { why = Fail("a . or .. segment"); return false; }
            if (seg[^1] is '.' or ' ') { why = Fail("a segment ending in a dot or a space"); return false; }
            if (DeviceName(seg)) { why = Fail("a device name"); return false; }
        }
        return true;
    }

    private static bool DeviceName(string segment)
    {
        var dot = segment.IndexOf('.');
        var b = Lower(dot < 0 ? segment : segment[..dot]).TrimEnd(' ');
        if (b is "con" or "prn" or "aux" or "nul" or "conin$" or "conout$") return true;
        var port = b.StartsWith("com", StringComparison.Ordinal) || b.StartsWith("lpt", StringComparison.Ordinal);
        return port && b.Length == 4 && (char.IsAsciiDigit(b[3]) || b[3] is '¹' or '²' or '³');
    }

    private static string Lower(string s)
    {
        var chars = s.ToCharArray();
        for (var i = 0; i < chars.Length; i++)
            if (chars[i] is >= 'A' and <= 'Z') chars[i] = (char)(chars[i] + 32);
        return new string(chars);
    }

    public static bool KilnPathOk(string rel, out string why)
    {
        if (!RelPathOk(rel, out why)) return false;
        var l = Lower(rel);
        if (l == "dinput8.dll") return true;
        if (!l.StartsWith("kiln/", StringComparison.Ordinal))
        {
            why = $"path {JsonSerializer.Serialize(rel)}: outside kiln/ (a Kiln update writes dinput8.dll and kiln/... only)";
            return false;
        }
        foreach (var own in OwnFolders)
        {
            if (l == own || l.StartsWith(own + "/", StringComparison.Ordinal))
            {
                why = $"path {JsonSerializer.Serialize(rel)}: under {own}, which holds the server's own files";
                return false;
            }
        }
        return true;
    }

    public static bool ModFolderOk(string folder) =>
        RelPathOk(folder, out _) && !folder.Contains('/') && Encoding.UTF8.GetByteCount(folder) <= 64 && folder[0] != '.';

    /// <summary>"kiln" or "mod.&lt;folder&gt;", checked.</summary>
    public static string Unit(string? unit)
    {
        if (unit == "kiln") return unit;
        if (unit is not null && unit.StartsWith("mod.", StringComparison.Ordinal) && ModFolderOk(unit["mod.".Length..])) return unit;
        throw new StagingError("unit must be \"kiln\" or \"mod.<folder>\" (a folder under kiln/mods)");
    }

    // ---- files ----
    private static bool IsLink(FileSystemInfo i) => (i.Attributes & FileAttributes.ReparsePoint) != 0 || i.LinkTarget is not null;

    /// <summary>The source folder (or .kiln file): under kiln/staged/incoming, a real folder or file, no link on the way.</summary>
    private static string Source(Layout p, string? source, bool file = false)
    {
        var what = file ? "a .kiln file" : "a folder";
        if (string.IsNullOrWhiteSpace(source)) throw new StagingError($"source required ({what} under kiln/staged/incoming)");
        var incoming = Path.GetFullPath(p.Incoming);
        var full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(Path.IsPathRooted(source) ? source : Path.Combine(incoming, source)));
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        if (!full.StartsWith(incoming + Path.DirectorySeparatorChar, cmp))
            throw new StagingError($"source must be {what} under {incoming} (sources are copied from there only)");
        if (file && (!File.Exists(full) || IsLink(new FileInfo(full)))) throw new StagingError($"source {full} does not exist or is a link");
        for (var d = file ? new FileInfo(full).Directory : new DirectoryInfo(full);
             d is not null && !string.Equals(d.FullName.TrimEnd(Path.DirectorySeparatorChar), incoming, cmp); d = d.Parent)
        {
            if (!d.Exists) throw new StagingError($"source {full} does not exist");
            if (IsLink(d)) throw new StagingError($"source {full} leads through a link ({d.FullName})");
        }
        return full;
    }

    internal sealed record FileEntry(string Path, string Sha256, long Size);

    /// <summary>Every regular file under <paramref name="root"/> (relative, '/'), links and other kinds refused.</summary>
    private static List<(string Rel, string Full)> Walk(string root)
    {
        var found = new List<(string, string)>();
        var stack = new Stack<DirectoryInfo>([new DirectoryInfo(root)]);
        while (stack.Count > 0)
        {
            var dir = stack.Pop();
            foreach (var entry in dir.EnumerateFileSystemInfos())
            {
                var rel = System.IO.Path.GetRelativePath(root, entry.FullName).Replace('\\', '/');
                if (IsLink(entry)) throw new StagingError($"the source holds a link: {rel}");
                if (entry is DirectoryInfo d) stack.Push(d);
                else
                {
                    if (!RelPathOk(rel, out var why)) throw new StagingError(why);
                    if (found.Count >= MaxFiles) throw new StagingError($"more than {MaxFiles} files");
                    found.Add((rel, entry.FullName));
                }
            }
        }
        found.Sort((a, b) => string.CompareOrdinal(a.Item1, b.Item1));
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var (rel, _) in found)
            if (!seen.Add(Lower(rel))) throw new StagingError($"{rel} is in the source twice (letter case does not count on Windows)");
        return found;
    }

    private static string Hex(byte[] hash) => Convert.ToHexStringLower(hash);

    /// <summary>The SHA-256 of a file, or null when it cannot be read.</summary>
    internal static string? Sha256Of(string file)
    {
        try
        {
            using var s = File.OpenRead(file);
            return Hex(SHA256.HashData(s));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>Copies one file, hashing what it copies, flushed to the disk.</summary>
    private static FileEntry Copy(string from, string to, string rel, CancellationToken ct)
    {
        Directory.CreateDirectory(System.IO.Path.GetDirectoryName(to)!);
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        long size = 0;
        using (var src = new FileStream(from, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16))
        using (var dst = new FileStream(to, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1 << 16))
        {
            var buffer = new byte[1 << 16];
            int n;
            while ((n = src.Read(buffer, 0, buffer.Length)) > 0)
            {
                ct.ThrowIfCancellationRequested();
                hash.AppendData(buffer, 0, n);
                dst.Write(buffer, 0, n);
                size += n;
            }
            dst.Flush(flushToDisk: true);
        }
        return new FileEntry(rel, Hex(hash.GetHashAndReset()), size);
    }

    private static void WriteFlushed(string file, string text)
    {
        using var s = new FileStream(file, FileMode.CreateNew, FileAccess.Write, FileShare.None);
        var bytes = Encoding.UTF8.GetBytes(text);
        s.Write(bytes);
        s.Flush(flushToDisk: true);
    }

    private static void WriteAtomic(string file, string text)
    {
        Directory.CreateDirectory(System.IO.Path.GetDirectoryName(file)!);
        var tmp = file + ".tmp";
        File.Delete(tmp);
        WriteFlushed(tmp, text);
        File.Move(tmp, file, overwrite: true);
    }

    private static void TryDeleteTree(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // a stale .stage-* folder is removed by kiln-core at the next start
        }
    }

    private static string NewStageDir(Layout p) => Path.Combine(p.Staged, ".stage-" + Convert.ToHexStringLower(RandomNumberGenerator.GetBytes(8)));

    private static readonly JsonDocumentOptions Lenient = new() { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true };

    private static JsonObject? ReadObject(string file, bool lenient = false)
    {
        try
        {
            return File.Exists(file) ? JsonNode.Parse(File.ReadAllText(file), documentOptions: lenient ? Lenient : default) as JsonObject : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }

    /// <summary>kiln-runtime.json, parsed from the bytes it was hashed from.</summary>
    private static (JsonObject Manifest, string Sha256) ReadManifest(string file)
    {
        try
        {
            var bytes = File.ReadAllBytes(file);
            using var reader = new StreamReader(new MemoryStream(bytes), Encoding.UTF8, detectEncodingFromByteOrderMarks: true);
            if (JsonNode.Parse(reader.ReadToEnd()) is JsonObject o) return (o, Hex(SHA256.HashData(bytes)));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
        }
        throw new StagingError("the source has no readable kiln-runtime.json");
    }

    private static string? Text(JsonNode? o, string key) => o is JsonObject j && j[key] is JsonValue v && v.TryGetValue<string>(out var s) ? s : null;

    private static string Now() => DateTime.UtcNow.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'");

    private static JsonArray FilesJson(IEnumerable<FileEntry> files) =>
        new([.. files.Select(f => (JsonNode)new JsonObject { ["path"] = f.Path, ["sha256"] = f.Sha256, ["size"] = f.Size })]);

    /// <summary>The caller's own list (from the archive it checked the signature of) must be exactly what was copied.</summary>
    private static void Expect(IReadOnlyDictionary<string, string>? expect, IReadOnlyList<FileEntry> files)
    {
        if (expect is null) return;
        var got = files.ToDictionary(f => f.Path, f => f.Sha256, StringComparer.Ordinal);
        foreach (var (path, sha) in expect)
        {
            if (!got.TryGetValue(path, out var have)) throw new StagingError($"files: {path} is not in the source");
            if (!string.Equals(have, sha, StringComparison.OrdinalIgnoreCase))
                throw new StagingError($"files: {path} is {have} in the source, the list says {sha}");
        }
        foreach (var f in files)
            if (!expect.ContainsKey(f.Path)) throw new StagingError($"files: the source has {f.Path}, which the list does not name");
    }

    private static void RefuseBusy(Layout p, string unit, string name)
    {
        if (Directory.Exists(p.TxDir(unit)) && File.Exists(Path.Combine(p.TxDir(unit), "journal.json")))
            throw new StagingError($"a change of {name} is still open from an earlier start; restart the server first");
        if (ReadObject(Path.Combine(p.StagedDir(unit), "staged.json")) is { } s)
            throw new StagingError($"an update of {name} to {Text(s, "version")} is staged already; cancel it first (update_cancel)");
        if (File.Exists(p.RollbackFile(unit))) throw new StagingError($"a rollback of {name} is requested; cancel it first (update_cancel)");
    }

    /// <summary>No other unit's staged change replaces this unit's entry (its staged.json <c>replaces</c>): a removal or a
    /// rollback of it now would make the start refuse that change and drop it (staged.cpp other_busy). A package's entry
    /// is the same unit on or off, and letter case does not count (Windows).</summary>
    private static void RefuseReplaced(Layout p, string unit)
    {
        var staged = Path.Combine(p.Staged, "mods");
        if (unit == "kiln" || !Directory.Exists(staged)) return;
        var name = unit["mod.".Length..];
        foreach (var d in Directory.EnumerateDirectories(staged))
        {
            var other = "mod." + Path.GetFileName(d);
            if (other == unit || ReadObject(Path.Combine(d, "staged.json")) is not { } s || s["replaces"] is not JsonArray replaces) continue;
            foreach (var r in replaces)
                if (Text(r, "path") is { } path && string.Equals(path[(path.LastIndexOf('/') + 1)..], name, StringComparison.OrdinalIgnoreCase))
                    throw new StagingError($"the change of mod {Text(s, "id")} staged as {other} replaces {path}; cancel it first (update_cancel)");
        }
    }

    // Puts a built .stage-* folder in place (one rename) and clears the attempts of an earlier staged change.
    private static void Commit(Layout p, string unit, string stage)
    {
        var target = p.StagedDir(unit);
        Directory.CreateDirectory(Path.GetDirectoryName(target)!);
        if (Directory.Exists(target)) Directory.Delete(target, recursive: true);  // a leftover without staged.json (RefuseBusy saw none)
        Directory.Move(stage, target);
        if (File.Exists(p.AttemptsFile(unit))) File.Delete(p.AttemptsFile(unit));
    }

    // ---- a mod ----
    /// <summary>Stages <paramref name="source"/> (a mod folder with kiln.mod.json) as the next version of
    /// kiln/mods/&lt;folder&gt;: the folder that holds that id now, else the id.</summary>
    public static JsonObject StageMod(string kiln, string? source, string? id, string? folder, IReadOnlyDictionary<string, string>? expect,
        string? label, string by, CancellationToken ct = default)
    {
        if (PackageSource(new Layout(kiln), source))
        {
            if (folder is not null) throw new StagingError("folder is not taken for a .kiln: it goes to kiln/mods/<id>.kiln");
            return StagePackage(kiln, source, id, expect, label, by, ct);
        }
        lock (Gate)
        {
            var p = new Layout(kiln);
            var src = Source(p, source);
            var manifest = ReadObject(Path.Combine(src, "kiln.mod.json"), lenient: true)
                           ?? throw new StagingError("the source has no readable kiln.mod.json at its root");
            var mid = Text(manifest, "id");
            var version = Text(manifest, "version");
            if (string.IsNullOrEmpty(mid) || string.IsNullOrEmpty(version)) throw new StagingError("kiln.mod.json has no id or no version");
            if (id is not null && id != mid) throw new StagingError($"kiln.mod.json says id {mid}, not {id}");
            folder ??= FolderOf(p, mid) ?? mid;
            if (!ModFolderOk(folder)) throw new StagingError($"{JsonSerializer.Serialize(folder)} cannot be a folder under kiln/mods (pass folder)");
            if (IsPackageName(folder)) throw new StagingError($"{folder} is a package's name: a mod folder's name may not end in .kiln");
            var unit = "mod." + folder;
            PlainStaged(p);
            if (OtherName(p.Mods, folder))
                throw new StagingError($"kiln/mods/{folder} is another folder there by its Windows short name: pass the folder's own name");
            if (KilnOwns(p, $"kiln/mods/{folder}/"))
                throw new StagingError($"kiln/mods/{folder} is part of Kiln (its install receipt lists it); it is updated with Kiln");
            RefuseBusy(p, unit, $"mod folder {folder}");
            // the mod's packages go when its folder comes (0.2.0-dev.32.25): one copy of the mod after the start
            var replaced = CopiesOf(p, mid).Where(c => c.Package).ToList();
            Replaceable(p, unit, mid, replaced);
            var sources = Walk(src);
            PathsFit(p, unit, sources.Select(f => f.Rel));
            Fits(replaced.SelectMany(c => CopyPaths(p, unit, c)));
            RoomFor(p, sources.Sum(f => new FileInfo(f.Full).Length));
            var stage = NewStageDir(p);
            try
            {
                var files = sources.Select(f => Copy(f.Full, Path.Combine(stage, "files", f.Rel), f.Rel, ct)).ToList();
                Expect(expect, files);
                var from = Text(ReadObject(Path.Combine(p.Mods, folder, "kiln.mod.json"), lenient: true), "version") ?? Effective(replaced);
                var doc = new JsonObject
                {
                    ["format"] = Format, ["kind"] = "mod", ["folder"] = folder, ["id"] = mid, ["version"] = version, ["from"] = from,
                    ["staged"] = Now(), ["by"] = by, ["label"] = label, ["files"] = FilesJson(files),
                };
                if (replaced.Count > 0) doc["replaces"] = ReplacesJson(replaced, mid);
                WriteFlushed(Path.Combine(stage, "staged.json"), doc.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
                Commit(p, unit, stage);
                return new JsonObject { ["unit"] = unit, ["staged"] = StagedSummary(doc), ["note"] = "applied at the next start of the server" };
            }
            catch
            {
                TryDeleteTree(stage);
                throw;
            }
        }
    }

    // ---- a .kiln package (0.2.0-dev.32.25) ----
    internal static bool IsPackageName(string name) => name.EndsWith(".kiln", StringComparison.OrdinalIgnoreCase);

    // a .kiln-named source that is not a folder is a package (Kilnwarden may still stage a package's files as a folder)
    private static bool PackageSource(Layout p, string? source) =>
        !string.IsNullOrWhiteSpace(source) && IsPackageName(Path.TrimEndingDirectorySeparator(source)) &&
        !Directory.Exists(Path.IsPathRooted(source) ? source : Path.Combine(p.Incoming, source));

    private static string Rel(Layout p, string full) => Path.GetRelativePath(p.Game, full).Replace('\\', '/');

    /// <summary>Where Staging's one warning goes (Kiln.Admin's log: its ops set it when they register). Null: nowhere, as in a
    /// test that does not look; the warning is then still to come.</summary>
    internal static Action<string>? Warn { get; set; }

    private static int _noReaderWarned;

    /// <summary>A package's id and version, by Kiln.Host's own reader (never extracted); refused with the reader's reason.</summary>
    private static (string Id, string Version) ReadPackage(string file, string shown)
    {
        var read = global::Kiln.ModPackageReader.Read;
        if (read is null)
        {
            // Kiln.Host sets the reader before any mod loads, so this does not happen in Kiln. Without it every installed
            // package is left out of update_list and out of the copies a staged change replaces (TryReadPackage answers
            // null), and nothing would say why: one line, the first time.
            if (Warn is { } warn && Interlocked.Exchange(ref _noReaderWarned, 1) == 0)
                warn("staged updates cannot read the installed .kiln packages: Kiln.Host's package reader is not set, so they are left out of update_list and of the copies an update replaces");
            throw new StagingError("this Kiln cannot read .kiln packages (no Kiln.Host)");
        }
        try
        {
            return read(file);
        }
        catch (Exception e) when (e is InvalidDataException or IOException or UnauthorizedAccessException or JsonException or FormatException or ArgumentException)
        {
            throw new StagingError($"{shown} is not a valid .kiln package: {e.Message}");
        }
    }

    private static (string Id, string Version)? TryReadPackage(string file)
    {
        try
        {
            return ReadPackage(file, Path.GetFileName(file));
        }
        catch (StagingError)
        {
            return null;  // unreadable: no copy of any mod (the loader does not load it either)
        }
    }

    /// <summary>An installed copy of a mod: <paramref name="Path"/> from the server folder (kiln/mods/&lt;name&gt; or
    /// kiln/disabled/kiln/&lt;name&gt;), its full path, version, and a package's SHA-256 (the start checks it again).</summary>
    internal sealed record ModCopy(string Path, bool Package, string Full, string? Version, string? Sha256);

    /// <summary>Every copy of mod <paramref name="id"/> there now: folders in kiln/mods whose kiln.mod.json says it, packages
    /// in kiln/mods and kiln/disabled/kiln whose manifest says it.</summary>
    private static List<ModCopy> CopiesOf(Layout p, string id)
    {
        var list = new List<ModCopy>();
        if (Directory.Exists(p.Mods))
            foreach (var d in Directory.EnumerateDirectories(p.Mods))
                if (ReadObject(Path.Combine(d, "kiln.mod.json"), lenient: true) is { } m && Text(m, "id") == id)
                    list.Add(new ModCopy(Rel(p, d), false, d, Text(m, "version"), null));
        foreach (var dir in new[] { p.Mods, p.Disabled })
            if (Directory.Exists(dir))
                foreach (var f in Directory.EnumerateFiles(dir).Where(f => IsPackageName(f)))
                    if (TryReadPackage(f) is { } read && read.Id == id)
                        list.Add(new ModCopy(Rel(p, f), true, f, read.Version, Sha256Of(f)));
        return [.. list.OrderBy(c => c.Path, StringComparer.Ordinal)];
    }

    /// <summary>The version that loads now, by the folder-wins rule: a folder's, else a switched-on package's, else any.</summary>
    private static string? Effective(List<ModCopy> copies) =>
        copies.OrderBy(c => c.Package).ThenBy(c => c.Path.StartsWith("kiln/disabled/", StringComparison.Ordinal)).FirstOrDefault()?.Version;

    private static JsonArray ReplacesJson(List<ModCopy> copies, string id) => new([.. copies.Select(c =>
    {
        var o = new JsonObject { ["path"] = c.Path, ["id"] = id, ["version"] = c.Version };
        if (c.Sha256 is { } sha) o["sha256"] = sha;
        return (JsonNode)o;
    })]);

    /// <summary>The copies a staged change of <paramref name="unit"/> replaces can be: no link, no short name, not part of
    /// Kiln, their own units quiet; and no other staged change of the same id (each would replace the other's copies).</summary>
    private static void Replaceable(Layout p, string unit, string id, List<ModCopy> copies)
    {
        if (copies.Count > MaxReplaced) throw new StagingError($"mod {id} is installed {copies.Count} times; remove the extra copies first");
        foreach (var c in copies)
        {
            var name = Path.GetFileName(c.Full);
            if (!ModFolderOk(name) || OtherName(Path.GetDirectoryName(c.Full)!, name))
                throw new StagingError($"{c.Path} cannot be replaced by a staged update (its name): remove it by hand while the server is stopped");
            if (IsLink(c.Package ? new FileInfo(c.Full) : new DirectoryInfo(c.Full)))
                throw new StagingError($"{c.Path} is a link or a junction: remove it by hand while the server is stopped");
            // the start refuses (and drops) a change whose package copy is on and off at once (staged.cpp locate)
            if (c.Package && File.Exists(Path.Combine(p.Mods, name)) && File.Exists(Path.Combine(p.Disabled, name)))
                throw new StagingError($"kiln/mods/{name} and kiln/disabled/kiln/{name} are both there (one mod switched on and off): remove one");
            if (!c.Package && KilnOwns(p, c.Path + "/")) throw new StagingError($"{c.Path} is part of Kiln (its install receipt lists it); it is updated with Kiln");
            if ("mod." + name != unit) RefuseBusy(p, "mod." + name, (c.Package ? "mod package " : "mod folder ") + name);
        }
        var staged = Path.Combine(p.Staged, "mods");
        if (Directory.Exists(staged))
            foreach (var d in Directory.EnumerateDirectories(staged))
                if ("mod." + Path.GetFileName(d) != unit && Text(ReadObject(Path.Combine(d, "staged.json")), "id") == id)
                    throw new StagingError($"a change of mod {id} is staged already (mod.{Path.GetFileName(d)}); cancel it first (update_cancel)");
    }

    // The paths a mod entry's kept copy takes at the start (tx/<unit>/prev/entries/<entry>/..., previous/mods/<name>/entries/...).
    private static IEnumerable<string> EntryPaths(Layout p, string unit, string entry, IEnumerable<string> inner)
    {
        foreach (var rel in inner.DefaultIfEmpty(""))
        {
            var tail = (rel.Length == 0 ? entry : entry + "/" + rel).Replace('/', Path.DirectorySeparatorChar);
            yield return Path.Combine(p.TxDir(unit), "prev", "entries", tail);
            yield return Path.Combine(p.PreviousDir(unit), "entries", tail);
        }
    }

    private static IEnumerable<string> CopyPaths(Layout p, string unit, ModCopy c) => EntryPaths(p, unit, c.Path, c.Package ? Enumerable.Empty<string>() :
        new DirectoryInfo(c.Full).EnumerateFiles("*", new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = FileAttributes.ReparsePoint })
            .Take(MaxFiles).Select(f => Path.GetRelativePath(c.Full, f.FullName).Replace('\\', '/')));

    private static void Fits(IEnumerable<string> paths)
    {
        if (MaxPath is not { } max) return;
        var longest = paths.MaxBy(x => x.Length);
        if (longest is not null && longest.Length > max)
            throw new StagingError($"the start would use {longest} ({longest.Length} characters), longer than Windows' {max}: move the server to a shorter folder");
    }

    /// <summary>Stages a .kiln (update_stage with a .kiln source, 0.2.0-dev.32.25) as kiln/mods/&lt;id&gt;.kiln for the next
    /// start. The file is copied and hashed, then the copy is checked with Kiln.Host's reader (never extracted): the bytes
    /// checked are the bytes the start puts in place. Every copy of that id (folders, packages on or off) is listed in
    /// staged.json <c>replaces</c>: the start moves them all into the kept version, so one rollback brings them back, and
    /// places the package on or off as the folder-wins rule has the mod now.</summary>
    public static JsonObject StagePackage(string kiln, string? source, string? id, IReadOnlyDictionary<string, string>? expect,
        string? label, string by, CancellationToken ct = default)
    {
        lock (Gate)
        {
            var p = new Layout(kiln);
            var src = Source(p, source, file: true);
            var shown = Path.GetFileName(src);
            PlainStaged(p);
            RoomFor(p, new FileInfo(src).Length);
            var stage = NewStageDir(p);
            try
            {
                var copied = Path.Combine(stage, "files", "package.kiln");
                var entry = Copy(src, copied, shown, ct);
                Expect(expect, [entry]);
                var (mid, version) = ReadPackage(copied, shown);
                if (id is not null && id != mid) throw new StagingError($"{shown}'s kiln.mod.json says id {mid}, not {id}");
                var name = mid + ".kiln";
                if (!ModFolderOk(name)) throw new StagingError($"mod id {mid} cannot name a package file in kiln/mods");
                var unit = "mod." + name;
                var on = Path.Combine(p.Mods, name);
                var off = Path.Combine(p.Disabled, name);
                foreach (var at in new[] { on, off })
                {
                    if (Directory.Exists(at)) throw new StagingError($"{Rel(p, at)} is a folder: a package cannot go there");
                    if (OtherName(Path.GetDirectoryName(at)!, name)) throw new StagingError($"{Rel(p, at)} is another file there by its Windows short name");
                    if (File.Exists(at) && TryReadPackage(at) is { } held && held.Id != mid) throw new StagingError($"{Rel(p, at)} holds mod {held.Id}, not {mid}");
                }
                if (File.Exists(on) && File.Exists(off))
                    throw new StagingError($"kiln/mods/{name} and kiln/disabled/kiln/{name} are both there (one mod switched on and off): remove one");
                RefuseBusy(p, unit, $"mod package {name}");
                var copies = CopiesOf(p, mid);
                Replaceable(p, unit, mid, copies);
                Fits(copies.SelectMany(c => CopyPaths(p, unit, c)).Concat(EntryPaths(p, unit, "kiln/mods/" + name, []))
                    .Concat(EntryPaths(p, unit, "kiln/disabled/kiln/" + name, [])).Append(Path.Combine(p.StagedDir(unit), "files", name)));
                File.Move(copied, Path.Combine(stage, "files", name));
                var doc = new JsonObject
                {
                    ["format"] = Format, ["kind"] = "mod", ["package"] = true, ["folder"] = name, ["id"] = mid, ["version"] = version,
                    ["from"] = Effective(copies), ["staged"] = Now(), ["by"] = by, ["label"] = label, ["files"] = FilesJson([entry with { Path = name }]),
                    ["replaces"] = ReplacesJson(copies.Where(c => c.Path != "kiln/mods/" + name && c.Path != "kiln/disabled/kiln/" + name).ToList(), mid),
                };
                WriteFlushed(Path.Combine(stage, "staged.json"), doc.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
                Commit(p, unit, stage);
                return new JsonObject
                {
                    ["unit"] = unit, ["staged"] = StagedSummary(doc),
                    ["note"] = "applied at the next start of the server, in place of every other copy of the mod (kept for one rollback)",
                };
            }
            catch
            {
                TryDeleteTree(stage);
                throw;
            }
        }
    }

    /// <summary>The mods op (0.2.0-dev.32.25): whether a mod's source is a .kiln, and the unit (mod.&lt;name&gt;) that
    /// manages it when it sits in this server's kiln/mods (null: a profile's or the launcher's Library copy).</summary>
    public static (bool Package, string? Unit) EntryOf(string kiln, string? directory)
    {
        if (string.IsNullOrEmpty(directory)) return (false, null);
        var full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(directory));
        var name = Path.GetFileName(full);
        var mods = Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(kiln)), "mods");
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        return (IsPackageName(name) && !Directory.Exists(full), string.Equals(Path.GetDirectoryName(full), mods, cmp) && ModFolderOk(name) ? "mod." + name : null);
    }

    /// <summary>Stages the removal of kiln/mods/&lt;folder&gt; for the next start (update_remove, 0.2.0-dev.31.31): the start
    /// moves the folder into the kept version, so one rollback puts it back. Nothing is removed now: the server may have the
    /// mod loaded. staged.json says <c>"remove": true</c>, lists no files and has the version "" (not installed after the
    /// change); its <c>from</c> is the version removed. Refused: a folder that is not there, a link, a folder another one's
    /// Windows short name reaches, a folder Kiln's receipt lists, a change of that folder waiting or open, an id that is not
    /// its kiln.mod.json's, a file path the kept copy would make too long for Windows.</summary>
    public static JsonObject StageRemove(string kiln, string? folder, string? id, string? label, string by)
    {
        lock (Gate)
        {
            var p = new Layout(kiln);
            if (folder is null || !ModFolderOk(folder)) throw new StagingError("folder must be the name of a folder under kiln/mods");
            var unit = "mod." + folder;
            PlainStaged(p);
            var doc = IsPackageName(folder) ? PackageRemoval(p, unit, folder, id, by, label) : null;
            if (doc is not null) return CommitRemoval(p, unit, doc);
            var dir = new DirectoryInfo(Path.Combine(p.Mods, folder));
            if (File.Exists(dir.FullName)) throw new StagingError($"kiln/mods/{folder} is a file, not a mod folder");
            if (!dir.Exists) throw new StagingError($"kiln/mods/{folder} is not there (nothing to remove)");
            if (IsLink(dir)) throw new StagingError($"kiln/mods/{folder} is a link or a junction: remove it by hand while the server is stopped");
            if (OtherName(p.Mods, folder))
                throw new StagingError($"kiln/mods/{folder} is another folder there by its Windows short name: pass the folder's own name");
            if (KilnOwns(p, $"kiln/mods/{folder}/"))
                throw new StagingError($"kiln/mods/{folder} is part of Kiln (its install receipt lists it); it goes with Kiln");
            var manifest = ReadObject(Path.Combine(dir.FullName, "kiln.mod.json"), lenient: true);
            var mid = Text(manifest, "id");
            if (id is not null && id != mid)
                throw new StagingError(mid is null ? $"kiln/mods/{folder} has no readable kiln.mod.json, so it is not mod {id}" : $"kiln/mods/{folder} holds mod {mid}, not {id}");
            RefuseBusy(p, unit, $"mod folder {folder}");
            RefuseReplaced(p, unit);
            // the start renames the folder whole, but its files then sit deeper (tx/, previous/) for the rollback
            var options = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = FileAttributes.ReparsePoint };
            PathsFit(p, unit, dir.EnumerateFiles("*", options).Take(MaxFiles).Select(f => Path.GetRelativePath(dir.FullName, f.FullName).Replace('\\', '/')));
            return CommitRemoval(p, unit, new JsonObject
            {
                ["format"] = Format, ["kind"] = "mod", ["folder"] = folder, ["id"] = string.IsNullOrEmpty(mid) ? folder : mid, ["version"] = "",
                ["from"] = Text(manifest, "version"), ["remove"] = true, ["staged"] = Now(), ["by"] = by, ["label"] = label, ["files"] = new JsonArray(),
            });
        }
    }

    /// <summary>A package's removal (update_remove {folder: "x.kiln"}, 0.2.0-dev.32.25), wherever it sits (on or off).</summary>
    private static JsonObject PackageRemoval(Layout p, string unit, string name, string? id, string by, string? label)
    {
        var on = Path.Combine(p.Mods, name);
        var off = Path.Combine(p.Disabled, name);
        if (Directory.Exists(on)) throw new StagingError($"kiln/mods/{name} is a folder, not a .kiln package");
        if (File.Exists(on) && File.Exists(off))
            throw new StagingError($"kiln/mods/{name} and kiln/disabled/kiln/{name} are both there (one mod switched on and off): remove one by hand");
        var full = File.Exists(on) ? on : File.Exists(off) ? off : throw new StagingError($"kiln/mods/{name} is not there (nothing to remove)");
        var rel = Rel(p, full);
        if (IsLink(new FileInfo(full))) throw new StagingError($"{rel} is a link: remove it by hand while the server is stopped");
        if (OtherName(Path.GetDirectoryName(full)!, name)) throw new StagingError($"{rel} is another file there by its Windows short name: pass its own name");
        var read = TryReadPackage(full);
        if (id is not null && read?.Id != id)
            throw new StagingError(read is { } r ? $"{rel} holds mod {r.Id}, not {id}" : $"{rel} cannot be read as a .kiln package, so it is not mod {id}");
        RefuseBusy(p, unit, $"mod package {name}");
        RefuseReplaced(p, unit);
        Fits(EntryPaths(p, unit, rel, []));
        return new JsonObject
        {
            ["format"] = Format, ["kind"] = "mod", ["package"] = true, ["folder"] = name, ["id"] = read?.Id ?? name[..^".kiln".Length], ["version"] = "",
            ["from"] = read?.Version, ["remove"] = true, ["staged"] = Now(), ["by"] = by, ["label"] = label, ["files"] = new JsonArray(),
        };
    }

    private static JsonObject CommitRemoval(Layout p, string unit, JsonObject doc)
    {
        var stage = NewStageDir(p);
        try
        {
            Directory.CreateDirectory(stage);
            WriteFlushed(Path.Combine(stage, "staged.json"), doc.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
            Commit(p, unit, stage);
        }
        catch
        {
            TryDeleteTree(stage);
            throw;
        }
        return new JsonObject
        {
            ["unit"] = unit, ["staged"] = StagedSummary(doc),
            ["note"] = "removed at the next start of the server; the removed version is kept for one rollback",
        };
    }

    /// <summary>The kiln/mods folder whose kiln.mod.json says <paramref name="id"/> (the only one), if any.</summary>
    private static string? FolderOf(Layout p, string id)
    {
        if (!Directory.Exists(p.Mods)) return null;
        var hits = Directory.EnumerateDirectories(p.Mods)
            .Where(d => Text(ReadObject(Path.Combine(d, "kiln.mod.json"), lenient: true), "id") == id)
            .Select(d => Path.GetFileName(d)!).ToList();
        return hits.Count switch
        {
            0 => null,
            1 => hits[0],
            _ => throw new StagingError($"mod {id} is in more than one folder ({string.Join(", ", hits)}); pass folder"),
        };
    }

    /// <summary>Windows reaches an existing file or folder by its 8.3 short name too (KILN-A~1 for kiln-admin-console): true
    /// when <paramref name="name"/> exists in <paramref name="dir"/> but no entry there has that name (letter case aside).
    /// The native side refuses such a path at the start as well (staged.cpp own_name).</summary>
    internal static bool OtherName(string dir, string name)
    {
        var path = Path.Combine(dir, name);
        if (!Directory.Exists(path) && !File.Exists(path)) return false;
        return !Directory.EnumerateFileSystemEntries(dir).Any(e => string.Equals(Path.GetFileName(e), name, StringComparison.OrdinalIgnoreCase));
    }

    private static bool KilnOwns(Layout p, string prefix)
    {
        if (ReadObject(p.Receipt)?["files"] is not JsonArray files) return false;
        return files.Any(f => Text(f, "path") is { } path && Lower(path).StartsWith(Lower(prefix), StringComparison.Ordinal));
    }

    // ---- Kiln ----
    /// <summary>Stages a Kiln runtime bundle (its files under <paramref name="source"/> laid out from the game folder, with
    /// kiln-runtime.json at the root) as an update of this install: the components its receipt (kiln/.install.json) has, as
    /// kilnctl's upgrade picks them (kiln_manage::install::resolve_components), only the files that change, the files the
    /// new version no longer has (removed only when unchanged), the player's config files kept, and the new receipt last.
    /// A server pack install has no receipt: then the server's default components (what the pack holds), and what the
    /// manual update in dedicated-servers.md does: Kiln's own folders (<see cref="PackFolders"/>) end up exactly the new
    /// version's, nothing else is removed, and a receipt is written so the next update knows the install.</summary>
    /// <param name="running">The Kiln version this server runs (Game.KilnVersion): the version replaced, when no receipt says it.</param>
    public static JsonObject StageKiln(string kiln, string? source, IReadOnlyDictionary<string, string>? expect, string? label,
        string? bundleSha256, string by, CancellationToken ct = default, string? running = null)
    {
        lock (Gate)
        {
            var p = new Layout(kiln);
            var src = Source(p, source);
            PlainStaged(p);
            RefuseBusy(p, "kiln", "Kiln");
            // read once: the bytes the list is checked on are the bytes the plan is made from
            var (manifest, manifestSha) = ReadManifest(Path.Combine(src, "kiln-runtime.json"));
            TestStep?.Invoke("manifest");
            if (expect is not null && (!expect.TryGetValue("kiln-runtime.json", out var listedManifest) ||
                                       !string.Equals(listedManifest, manifestSha, StringComparison.OrdinalIgnoreCase)))
                throw new StagingError("files: kiln-runtime.json is not the one the list names");
            var version = Text(manifest, "version");
            if (string.IsNullOrEmpty(version)) throw new StagingError("kiln-runtime.json has no version");
            // no receipt: a server pack install (unzipped by hand); it gets one with this update
            var hasReceipt = File.Exists(p.Receipt);
            var receiptBytes = hasReceipt ? File.ReadAllBytes(p.Receipt) : null;
            JsonObject receipt;
            try
            {
                receipt = hasReceipt ? JsonNode.Parse(receiptBytes) as JsonObject ?? throw new StagingError("kiln/.install.json is not a JSON object")
                    : new JsonObject
                    {
                        ["format"] = 1, ["installId"] = Guid.NewGuid().ToString("D"), ["installed"] = Now(), ["side"] = "server",
                        ["runtime"] = new JsonObject { ["components"] = new JsonArray() }, ["files"] = new JsonArray(), ["replaced"] = new JsonArray(),
                    };
            }
            catch (JsonException)
            {
                throw new StagingError("kiln/.install.json is not JSON");
            }
            if (Text(receipt, "side") != "server") throw new StagingError("kiln/.install.json is not a server install");
            if (expect is not null)
                Expect(expect, Walk(src).Select(f => new FileEntry(f.Rel, Sha256Of(f.Full) ?? "", new FileInfo(f.Full).Length)).ToList());

            var components = ResolveComponents(manifest, receipt, out var deselected);
            var selected = new List<JsonObject>();
            var selectedPaths = new HashSet<string>(StringComparer.Ordinal);
            foreach (var f in manifest["files"] as JsonArray ?? throw new StagingError("kiln-runtime.json has no files"))
            {
                if (f is not JsonObject fo || !components.Contains(Text(fo, "component") ?? "")) continue;
                var path = Text(fo, "path") ?? "";
                if (!KilnPathOk(path, out var why)) throw new StagingError("kiln-runtime.json: " + why);
                if (!selectedPaths.Add(Lower(path))) throw new StagingError($"kiln-runtime.json: {path} twice");
                selected.Add(fo);
            }
            if (selected.Count == 0) throw new StagingError("the bundle has no files for this install's components");

            var receiptFiles = (receipt["files"] as JsonArray ?? []).OfType<JsonObject>().ToList();
            string? ReceiptSha(string path) => receiptFiles.Where(r => Lower(Text(r, "path") ?? "") == Lower(path)).Select(r => Text(r, "sha256")).FirstOrDefault();

            // the files that change (the ones this install has already, and the player's config files, are left out)
            var plan = new List<(string Path, string Want, string From)>();
            foreach (var f in selected)
            {
                ct.ThrowIfCancellationRequested();
                var path = Text(f, "path")!;
                var want = Text(f, "sha256") ?? "";
                var target = Path.Combine(p.Game, path);
                var config = f["config"] is JsonValue cv && cv.TryGetValue<bool>(out var isConfig) && isConfig;
                if (File.Exists(target) && (config || string.Equals(Sha256Of(target), want, StringComparison.OrdinalIgnoreCase))) continue;
                if (Lower(path) == "dinput8.dll" && File.Exists(target) &&
                    (hasReceipt ? !string.Equals(Sha256Of(target), ReceiptSha(path), StringComparison.OrdinalIgnoreCase) : !IsKilnProxy(target)))
                    throw new StagingError("dinput8.dll is not the one Kiln installed (another loader, or a changed file): update Kiln with kilnctl or the launcher");
                var from = Path.Combine(src, path);
                var info = new FileInfo(from);
                if (!info.Exists || IsLink(info)) throw new StagingError($"the bundle has no file {path}");
                plan.Add((path, want, from));
            }
            PathsFit(p, "kiln", plan.Select(x => x.Path).Append("kiln/.install.json"));
            RoomFor(p, plan.Sum(x => new FileInfo(x.From).Length));
            var stage = NewStageDir(p);
            TestStep?.Invoke("copy");
            try
            {
                var writes = new List<FileEntry>();
                foreach (var (path, want, from) in plan)
                {
                    ct.ThrowIfCancellationRequested();
                    var copied = Copy(from, Path.Combine(stage, "files", path), path, ct);
                    // the bytes copied, not only the ones hashed for the list a moment ago
                    if (expect is not null && (!expect.TryGetValue(path, out var listed) || !string.Equals(copied.Sha256, listed, StringComparison.OrdinalIgnoreCase)))
                        throw new StagingError($"files: {path} changed while it was staged (the copy is {copied.Sha256})");
                    if (!string.Equals(copied.Sha256, want, StringComparison.OrdinalIgnoreCase))
                        throw new StagingError($"the bundle's {path} is not what kiln-runtime.json says (sha256 {copied.Sha256}, listed {want})");
                    writes.Add(copied);
                }
                var removes = new JsonArray();
                foreach (var r in receiptFiles)
                {
                    var path = Text(r, "path") ?? "";
                    var isConfig = r["config"] is JsonValue rv && rv.TryGetValue<bool>(out var c) && c;
                    if (isConfig || selectedPaths.Contains(Lower(path)) || !KilnPathOk(path, out _) || Text(r, "sha256") is not { Length: 64 } sha) continue;
                    if (File.Exists(Path.Combine(p.Game, path))) removes.Add(new JsonObject { ["path"] = path, ["sha256"] = sha });
                }
                if (!hasReceipt)  // a server pack install: Kiln's own folders become exactly the new version's
                {
                    foreach (var folder in PackFolders)
                    {
                        var dir = Path.Combine(p.Game, folder.TrimEnd('/'));
                        if (!Directory.Exists(dir)) continue;
                        foreach (var file in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
                        {
                            var rel = Path.GetRelativePath(p.Game, file).Replace('\\', '/');
                            if (selectedPaths.Contains(Lower(rel)) || !KilnPathOk(rel, out _) || IsLink(new FileInfo(file))) continue;
                            if (Sha256Of(file) is { } sha) removes.Add(new JsonObject { ["path"] = rel, ["sha256"] = sha });
                        }
                    }
                }
                PathsFit(p, "kiln", removes.Select(r => Text(r, "path") ?? ""));  // kept in tx/ and previous/ as well
                var installed = Text(receipt["runtime"], "version") ?? running;
                if (writes.Count == 0 && removes.Count == 0 && installed == version) throw new StagingError($"Kiln {version} is installed already");

                // the new receipt, written last by the start that applies it
                var next = (JsonObject)receipt.DeepClone();
                var runtime = next["runtime"] as JsonObject ?? new JsonObject();
                next["runtime"] = runtime;
                runtime["version"] = version;
                if (bundleSha256 is { Length: 64 }) runtime["sha256"] = bundleSha256.ToLowerInvariant();
                else runtime.Remove("sha256");
                runtime["components"] = new JsonArray([.. components.Order(StringComparer.Ordinal).Select(c => (JsonNode)c)]);
                runtime["deselected"] = new JsonArray([.. deselected.Select(c => (JsonNode)c)]);
                next["updated"] = Now();
                next["installer"] = $"kiln-admin (staged update, {by})";
                next["files"] = new JsonArray([.. selected.Select(f => (JsonNode)new JsonObject
                {
                    ["path"] = Text(f, "path"), ["sha256"] = Text(f, "sha256"), ["size"] = f["size"]?.DeepClone(),
                    ["component"] = Text(f, "component"), ["config"] = f["config"]?.DeepClone() ?? false,
                })]);
                var receiptText = next.ToJsonString(new JsonSerializerOptions { WriteIndented = true });
                var receiptFile = Path.Combine(stage, "files", "kiln", ".install.json");
                Directory.CreateDirectory(Path.GetDirectoryName(receiptFile)!);
                WriteFlushed(receiptFile, receiptText);
                var receiptEntryBytes = Encoding.UTF8.GetBytes(receiptText);
                writes.RemoveAll(w => Lower(w.Path) == "kiln/.install.json");
                writes.Add(new FileEntry("kiln/.install.json", Hex(SHA256.HashData(receiptEntryBytes)), receiptEntryBytes.Length));

                var doc = new JsonObject
                {
                    ["format"] = Format, ["kind"] = "kiln", ["version"] = version, ["from"] = installed, ["staged"] = Now(), ["by"] = by,
                    ["label"] = label, ["bundleSha256"] = bundleSha256,
                    ["base"] = new JsonObject { ["receipt"] = receiptBytes is null ? null : Hex(SHA256.HashData(receiptBytes)) },
                    ["files"] = FilesJson(writes), ["remove"] = removes,
                };
                WriteFlushed(Path.Combine(stage, "staged.json"), doc.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
                Commit(p, "kiln", stage);
                return new JsonObject
                {
                    ["unit"] = "kiln", ["staged"] = StagedSummary(doc),
                    ["note"] = hasReceipt ? "applied at the next start of the server"
                        : "applied at the next start of the server; this install had no receipt (a server pack), so Kiln's own folders " +
                          string.Join(", ", PackFolders.Select(f => f.TrimEnd('/'))) + " are made exactly the new version's and kiln/.install.json is written",
                };
            }
            catch
            {
                TryDeleteTree(stage);
                throw;
            }
        }
    }

    /// <summary>kilnctl's choice for an upgrade (kiln_manage::install::resolve_components, no explicit request): the
    /// installed components the bundle still has for the server, plus every server default the player did not turn off,
    /// with what they require; the turned-off list stays as it was.</summary>
    internal static HashSet<string> ResolveComponents(JsonObject manifest, JsonObject receipt, out List<string> deselected)
    {
        const string side = "server";
        var comps = manifest["components"] as JsonObject ?? throw new StagingError("kiln-runtime.json has no components");
        bool ForServer(string name) => comps[name] is JsonObject c && c["sides"] is JsonArray s && s.Any(x => x?.GetValue<string>() == side);
        bool IsDefault(string name) => comps[name] is JsonObject c && c["default"] is JsonValue d && d.TryGetValue<bool>(out var b) && b;
        static List<string> Strings(JsonNode? n) => n is JsonArray a ? [.. a.Select(x => x is JsonValue v && v.TryGetValue<string>(out var s) ? s : null).OfType<string>()] : [];
        var before = Strings(receipt["runtime"]?["deselected"]);
        var want = Strings(receipt["runtime"]?["components"]).Where(c => !before.Contains(c) && ForServer(c)).ToList();
        foreach (var (name, _) in comps)
            if (IsDefault(name) && ForServer(name) && !before.Contains(name) && !want.Contains(name)) want.Add(name);
        for (var i = 0; i < want.Count; i++)
        {
            foreach (var r in Strings(comps[want[i]]?["requires"]))
            {
                if (want.Contains(r)) continue;
                if (comps[r] is null) throw new StagingError($"component {want[i]} requires unknown {r}");
                if (!ForServer(r)) throw new StagingError($"component {want[i]} requires {r}, which is not for the server side");
                want.Add(r);
            }
        }
        deselected = [.. before.Order(StringComparer.Ordinal)];
        return [.. want];
    }

    /// <summary>The file carries a Kiln proxy's marker ("KilnProxy/&lt;abi&gt; &lt;version&gt;", kiln_manage::pe).</summary>
    private static bool IsKilnProxy(string file)
    {
        try
        {
            var bytes = File.ReadAllBytes(file);
            return bytes.AsSpan().IndexOf("KilnProxy/"u8) >= 0;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    // ---- cancel, rollback, list ----
    public static JsonObject Cancel(string kiln, string? unitArg)
    {
        using (Turn.Now())
        {
            var p = new Layout(kiln);
            var unit = Unit(unitArg);
            var canceled = new JsonArray();
            var staged = p.StagedDir(unit);
            if (Directory.Exists(staged))
            {
                var gone = NewStageDir(p);  // one rename takes it out of the next start's sight; the rest is tidying up
                Directory.Move(staged, gone);
                TryDeleteTree(gone);
                canceled.Add("update");
            }
            if (File.Exists(p.RollbackFile(unit)))
            {
                File.Delete(p.RollbackFile(unit));
                canceled.Add("rollback");
            }
            if (canceled.Count == 0) throw new StagingError($"nothing is staged or requested for {unit}");
            return new JsonObject { ["unit"] = unit, ["canceled"] = canceled };
        }
    }

    public static JsonObject Rollback(string kiln, string? unitArg, string by)
    {
        using (Turn.Now())
        {
            var p = new Layout(kiln);
            var unit = Unit(unitArg);
            PlainStaged(p);
            var kept = ReadObject(Path.Combine(p.PreviousDir(unit), "kept.json"))
                       ?? throw new StagingError($"no earlier version of {unit} is kept (only a change made by a staged update can be rolled back)");
            RefuseBusy(p, unit, unit);
            RefuseReplaced(p, unit);
            // the kept version holds only the files its change changed: over a Kiln that kilnctl or the launcher installed
            // since (another receipt), it would make a mix of two versions (the start refuses it too: staged.cpp plan_rollback)
            if (unit == "kiln" && Text(kept, "receipt") is { } keptReceipt &&
                !string.Equals(File.Exists(p.Receipt) ? Sha256Of(p.Receipt) ?? "" : "", keptReceipt, StringComparison.OrdinalIgnoreCase))
                throw new StagingError($"Kiln changed since this version was kept (kiln/.install.json is not the one the change to {Text(kept, "replacedBy")} " +
                                       "left; kilnctl or the launcher installed Kiln since): a rollback would mix two versions");
            WriteAtomic(p.RollbackFile(unit), new JsonObject { ["format"] = Format, ["unit"] = unit, ["requested"] = Now(), ["by"] = by }.ToJsonString());
            return new JsonObject
            {
                ["unit"] = unit, ["requested"] = true, ["to"] = Text(kept, "version") ?? "", ["from"] = Text(kept, "replacedBy") ?? "",
                ["note"] = "rolled back at the next start of the server",
            };
        }
    }

    private static JsonObject StagedSummary(JsonObject doc)
    {
        var files = doc["files"] as JsonArray ?? [];
        return new JsonObject
        {
            ["version"] = Text(doc, "version"), ["from"] = Text(doc, "from"), ["staged"] = Text(doc, "staged"), ["by"] = Text(doc, "by"),
            ["label"] = Text(doc, "label"), ["files"] = files.Count,
            ["bytes"] = files.Sum(f => f?["size"] is JsonValue v && v.TryGetValue<long>(out var n) ? n : 0),
            ["remove"] = (doc["remove"] as JsonArray)?.Count,
            // a mod folder's removal (update_remove): the folder goes at the next start
            ["removal"] = doc["remove"] is JsonValue r && r.TryGetValue<bool>(out var removal) && removal,
            // a .kiln, and the other copies of the mod it replaces (0.2.0-dev.32.25)
            ["package"] = doc["package"] is JsonValue pv && pv.TryGetValue<bool>(out var package) && package,
            ["replaces"] = doc["replaces"] is JsonArray ra ? new JsonArray([.. ra.Select(x => (JsonNode?)Text(x, "path"))]) : null,
        };
    }

    public static JsonObject List(string kiln)
    {
        var p = new Layout(kiln);
        var units = new SortedSet<string>(StringComparer.Ordinal);
        void Folders(string dir, string prefix)
        {
            if (!Directory.Exists(dir)) return;
            foreach (var d in Directory.EnumerateDirectories(dir))
                if (Path.GetFileName(d) is { } n && ModFolderOk(n)) units.Add(prefix + n);
        }
        void Names(string dir, string ext)
        {
            if (!Directory.Exists(dir)) return;
            foreach (var f in Directory.EnumerateFileSystemEntries(dir))
            {
                var n = Path.GetFileName(f);
                if (ext.Length > 0) n = n.EndsWith(ext, StringComparison.Ordinal) ? n[..^ext.Length] : "";
                if (n == "kiln" || (n.StartsWith("mod.", StringComparison.Ordinal) && ModFolderOk(n[4..]))) units.Add(n);
            }
        }
        foreach (var dir in new[] { p.Mods, p.Disabled })  // every installed package is a unit (0.2.0-dev.32.25)
            if (Directory.Exists(dir))
                foreach (var f in Directory.EnumerateFiles(dir).Select(Path.GetFileName).OfType<string>())
                    if (IsPackageName(f) && ModFolderOk(f)) units.Add("mod." + f);
        Folders(Path.Combine(p.Staged, "mods"), "mod.");
        Folders(Path.Combine(p.Staged, "previous", "mods"), "mod.");
        if (Directory.Exists(Path.Combine(p.Staged, "kiln")) || Directory.Exists(Path.Combine(p.Staged, "previous", "kiln"))) units.Add("kiln");
        Names(Path.Combine(p.Staged, "rollback"), ".json");
        Names(Path.Combine(p.Staged, "probation"), ".json");
        Names(Path.Combine(p.Staged, "tx"), "");
        var list = new JsonArray();
        foreach (var unit in units)
        {
            var kilnUnit = unit == "kiln";
            var folder = kilnUnit ? null : unit[4..];
            var staged = ReadObject(Path.Combine(p.StagedDir(unit), "staged.json"));
            var kept = ReadObject(Path.Combine(p.PreviousDir(unit), "kept.json"));
            var rollback = ReadObject(p.RollbackFile(unit));
            var probation = ReadObject(p.ProbationFile(unit));
            // a mod: its folder's manifest, or a package's (read as the loader reads it), on or off
            var package = !kilnUnit && IsPackageName(folder!);
            var at = kilnUnit ? null : !package ? Path.Combine(p.Mods, folder!) : new[] { Path.Combine(p.Mods, folder!), Path.Combine(p.Disabled, folder!) }.FirstOrDefault(File.Exists);
            var read = package && at is not null ? TryReadPackage(at) : null;
            var manifest = kilnUnit || package ? null : ReadObject(Path.Combine(at!, "kiln.mod.json"), true);
            var current = kilnUnit ? Text(ReadObject(p.Receipt)?["runtime"], "version") : package ? read?.Version : Text(manifest, "version");
            bool? enabled = kilnUnit ? null : package ? (at is null ? null : at.StartsWith(p.Mods + Path.DirectorySeparatorChar, StringComparison.Ordinal))
                : Directory.Exists(at) ? !File.Exists(Path.Combine(at!, ".disabled")) : null;
            list.Add(new JsonObject
            {
                ["unit"] = unit, ["kind"] = kilnUnit ? "kiln" : "mod", ["folder"] = folder,
                ["id"] = kilnUnit ? null : (package ? read?.Id : Text(manifest, "id")) ?? Text(staged, "id"),
                ["package"] = kilnUnit ? null : package, ["enabled"] = enabled,
                ["current"] = current is null ? null : new JsonObject { ["version"] = current },
                ["staged"] = staged is null ? null : StagedSummary(staged),
                ["previous"] = kept is null ? null : new JsonObject
                {
                    ["version"] = Text(kept, "version"), ["replacedBy"] = Text(kept, "replacedBy"), ["kept"] = Text(kept, "kept"), ["reason"] = Text(kept, "reason"),
                },
                ["rollback"] = rollback is null ? null : new JsonObject { ["requested"] = Text(rollback, "requested"), ["by"] = Text(rollback, "by") },
                ["probation"] = probation is null ? null : new JsonObject
                {
                    ["state"] = Text(probation, "state"), ["version"] = Text(probation, "version"), ["error"] = Text(probation, "error"),
                },
                ["open"] = File.Exists(Path.Combine(p.TxDir(unit), "journal.json")),
            });
        }
        var results = new JsonArray();
        var resultsDir = Path.Combine(p.Staged, "results");
        if (Directory.Exists(resultsDir))
            foreach (var f in Directory.EnumerateFiles(resultsDir, "*.json").OrderByDescending(f => Path.GetFileName(f), StringComparer.Ordinal).Take(ResultsListed))
                if (ReadObject(f) is { } r) results.Add(r);
        return new JsonObject { ["units"] = list, ["results"] = results, ["incoming"] = p.Incoming };
    }
}
