// SPDX-License-Identifier: MIT
namespace Kiln.Host;

/// <summary>Host-owned native file view. Only this subtree is replaced; never the mod's other data or config.</summary>
internal static class ModPackageCache
{
    internal const string Folder = ".kiln-content";

    // Serialize publication, repair and retirement for this mod, including between processes. A shared
    // file handle additionally pins each published hash while a native reader may still use its path.
    private sealed class CacheLock : IDisposable
    {
        private readonly Mutex _mutex;
        public CacheLock(string parent)
        {
            var key = Path.GetFullPath(parent);
            if (OperatingSystem.IsWindows()) key = key.ToUpperInvariant();
            _mutex = new Mutex(false, "kiln-cache-" + Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(key))));
            try { _mutex.WaitOne(); } catch (AbandonedMutexException) { } // previous publisher died; validate the tree below
        }
        public void Dispose() { _mutex.ReleaseMutex(); _mutex.Dispose(); }
    }

    public static FileStream Materialize(ModPackage package, string root)
    {
        var parent = Path.GetDirectoryName(root)!;
        using var gate = new CacheLock(parent);
        NoLinks(parent, parent);
        Directory.CreateDirectory(parent);
        NoLinks(root + ".use", parent);
        if (!Complete(package, root))
        {
            var staging = Path.Combine(parent, ".tmp-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(staging);
            try
            {
                Populate(package, staging);
                // Never expose a partially populated tree. Move a damaged one aside only once staging is complete.
                var damaged = staging + ".old";
                if (Directory.Exists(root)) Directory.Move(root, damaged);
                else if (File.Exists(root) || new FileInfo(root).LinkTarget is not null) File.Delete(root);
                NoLinks(staging, parent);
                Directory.Move(staging, root);
                if (Directory.Exists(damaged)) Delete(damaged);
            }
            finally { if (Directory.Exists(staging)) Delete(staging); }
        }
        return new FileStream(root + ".use", FileMode.OpenOrCreate, FileAccess.Read, FileShare.Read);
    }

    internal static void Populate(ModPackage package, string staging)
    {
        var parent = Path.GetDirectoryName(staging)!;
        NoLinks(staging, parent);
        foreach (var name in package.Names)
        {
            var path = Path.Combine(staging, name.Replace('/', Path.DirectorySeparatorChar));
            NoLinks(Path.TrimEndingDirectorySeparator(path), parent);
            if (name.EndsWith('/')) { Directory.CreateDirectory(path); continue; }
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            using (var source = package.Open(name))
            using (var target = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None)) source.CopyTo(target);
            File.SetAttributes(path, File.GetAttributes(path) | FileAttributes.ReadOnly);
        }
    }

    private static bool Complete(ModPackage package, string root)
    {
        if (!Directory.Exists(root) || (File.GetAttributes(root) & FileAttributes.ReparsePoint) != 0) return false;
        var expected = new HashSet<string>(StringComparer.Ordinal);
        foreach (var name in package.Names)
        {
            var key = name.TrimEnd('/');
            while (expected.Add(key) && key.LastIndexOf('/') is var i && i >= 0) key = key[..i];
        }
        var pending = new Stack<DirectoryInfo>();
        pending.Push(new DirectoryInfo(root));
        while (pending.TryPop(out var directory))
            foreach (var info in directory.EnumerateFileSystemInfos())
            {
                var name = Path.GetRelativePath(root, info.FullName).Replace(Path.DirectorySeparatorChar, '/');
                if ((info.Attributes & FileAttributes.ReparsePoint) != 0) return false;
                if (!expected.Remove(name))
                {
                    // What the launcher's cook (or kiln cook) made here: assets/cooked is made on each machine, never part of the
                    // package (docs/kiln/modding/cooking.md); kiln.assets loads only what a cook receipt lists. Kept, links refused.
                    if (!CookOutput(name, info is DirectoryInfo)) return false;
                    if (info is DirectoryInfo made) pending.Push(made);
                    continue;
                }
                if (info is DirectoryInfo dir) { if (package.Exists(name)) return false; pending.Push(dir); }
                else
                {
                    if ((info.Attributes & FileAttributes.ReadOnly) == 0) return false;
                    using var file = File.OpenRead(info.FullName);
                    if (!package.Matches(name, file)) return false;
                }
            }
        return expected.Count == 0;
    }

    // The same rule as kiln-manage's mod_package::Content::complete: assets/cooked and what is in it, and the assets folder
    // around it for a package without one. The package's own entries there are checked like any other.
    private static bool CookOutput(string name, bool directory) =>
        (name == "assets" && directory) || name == "assets/cooked" || name.StartsWith("assets/cooked/", StringComparison.Ordinal);

    public static void RetireOtherHashes(string root)
    {
        var parent = Path.GetDirectoryName(root)!;
        using var gate = new CacheLock(parent);
        NoLinks(parent, parent);
        foreach (var old in Directory.EnumerateDirectories(parent))
        {
            var name = Path.GetFileName(old);
            if (old == root || name.Length != 64 || !name.All(Uri.IsHexDigit)) continue;
            NoLinks(old + ".use", parent);
            try { using var exclusive = new FileStream(old + ".use", FileMode.OpenOrCreate, FileAccess.Read, FileShare.None); }
            catch (IOException) { continue; } // another host is still serving this hash
            Delete(old);
            File.Delete(old + ".ready"); // previous cache format
            File.Delete(old + ".use");
        }
    }

    private static void NoLinks(string path, string cacheFolder)
    {
        var boundary = Path.GetFullPath(cacheFolder);
        var comparison = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        for (var at = Path.GetFullPath(path); at is not null; at = Path.GetDirectoryName(at))
        {
            FileSystemInfo info = Directory.Exists(at) ? new DirectoryInfo(at) : new FileInfo(at);
            if (info.LinkTarget is not null || (info.Exists && (info.Attributes & FileAttributes.ReparsePoint) != 0))
                throw new IOException("the host's package cache crosses a link: " + at);
            // Kiln owns .kiln-content and its children, not the game's data directory or its ancestors.
            if (string.Equals(at, boundary, comparison)) break;
        }
    }

    internal static void Delete(string path)
    {
        var info = new DirectoryInfo(path);
        if ((info.Attributes & FileAttributes.ReparsePoint) != 0) { info.Delete(); return; }
        foreach (var entry in info.EnumerateFileSystemInfos())
        {
            if ((entry.Attributes & FileAttributes.Directory) != 0) Delete(entry.FullName);
            else
            {
                if ((entry.Attributes & FileAttributes.ReparsePoint) == 0) entry.Attributes &= ~FileAttributes.ReadOnly;
                entry.Delete();
            }
        }
        info.Delete();
    }
}
