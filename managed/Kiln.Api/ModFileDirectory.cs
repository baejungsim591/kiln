// SPDX-License-Identifier: MIT
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Kiln;

// Pin the directory during lookup. Checking the attributes of successive path strings alone lets a
// rename between the check and the open redirect the operation. This wrapper is used only by ModFiles.
internal sealed class ModFileDirectory : IDisposable
{
    private readonly List<SafeFileHandle> _dirs = [];
    private string _path = "";
    private readonly bool _followLinks;
    private ModFileDirectory(bool followLinks) => _followLinks = followLinks;
    private SafeFileHandle Handle => _dirs[^1];
    private string Listing => OperatingSystem.IsWindows() ? _path :
        (OperatingSystem.IsMacOS() ? "/dev/fd/" : "/proc/self/fd/") + Handle.DangerousGetHandle();
    private static readonly EnumerationOptions Options = new() { AttributesToSkip = 0, IgnoreInaccessible = false,
        MatchCasing = MatchCasing.CaseSensitive };

    internal static ModFileDirectory? Open(string root, string relative, bool followLinks = false)
    {
        var view = new ModFileDirectory(followLinks);
        try
        {
            if (!followLinks && new DirectoryInfo(root).LinkTarget is not null) throw new IOException("mod file root is a link: " + root);
            if (!view.Enter(Path.GetFullPath(root))) { view.Dispose(); return null; }
            foreach (var part in relative.Split('/', StringSplitOptions.RemoveEmptyEntries))
                if (!view.Named(part, directory: true) || !view.Enter(part)) { view.Dispose(); return null; }
            return view;
        }
        catch { view.Dispose(); throw; }
    }

    // The identity of the opened directory, not the spelling used to reach it (an ancestor can be a link).
    // In-memory only (loop detection in ModFiles.Enumerate, ModFiles' cache-view keys): nothing persists it.
    internal string Identity()
    {
        if (OperatingSystem.IsWindows()) return HandleIdentity(Handle, _path);
        var p = realpath(_path, 0);
        if (p == 0) throw Error(Marshal.GetLastPInvokeError(), _path);
        try { return Marshal.PtrToStringUTF8(p)!; }
        finally { free(p); }
    }

    // The identity of a directory without pinning it: Windows opens it for its attributes only (IdentityAccess), sharing
    // read, write and delete, so a folder whose ACL allows traversal but not listing still answers, and a rename is not
    // blocked. Elsewhere this is Open(path).Identity(). null: missing, or not a directory.
    internal static string? IdentityOf(string path, bool followLinks)
    {
        if (!OperatingSystem.IsWindows())
        {
            using var dir = Open(path, "", followLinks);
            return dir?.Identity();
        }
        if (!followLinks && new DirectoryInfo(path).LinkTarget is not null) throw new IOException("mod file root is a link: " + path);
        using var h = OpenIdentityHandle(path, followLinks);
        if (h is null) return null;
        if (!GetFileInformationByHandleEx(h, 9, out TagInfo info, 8)) throw Error(Marshal.GetLastPInvokeError(), path);
        if (!followLinks && (info.Attributes & FileAttributes.ReparsePoint) != 0) throw new IOException("mod file root is a link: " + path);
        return (info.Attributes & FileAttributes.Directory) != 0 ? HandleIdentity(h, path) : null;
    }

    // Windows only: the identity-only handle IdentityOf reads. null when the path is missing.
    internal static SafeFileHandle? OpenIdentityHandle(string path, bool followLinks)
    {
        var h = CreateFileW(LongPath(Path.GetFullPath(path)), IdentityAccess, IdentityShare, 0, 3, OpenFlags(followLinks), 0);
        if (!h.IsInvalid) return h;
        var e = Marshal.GetLastPInvokeError();
        h.Dispose();
        return MissingOrThrow(e, path);
    }

    // CreateFileW parameters. A pin lists its directory and refuses delete sharing (an attributes-only handle does not
    // enforce it), so the directory cannot be renamed under a lookup; an identity-only handle reads attributes and shares
    // everything; a file is read with replacement shared. Folder mods open through links (backup semantics only); strict
    // package views also open the reparse point itself (FILE_FLAG_OPEN_REPARSE_POINT), so a link there is seen and refused.
    internal const uint PinAccess = 0x81;             // FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES
    internal const uint IdentityAccess = 0x80;        // FILE_READ_ATTRIBUTES
    internal const uint FileReadAccess = 0x80000000;  // GENERIC_READ
    internal const FileShare PinShare = FileShare.Read;
    internal const FileShare IdentityShare = FileShare.ReadWrite | FileShare.Delete;
    internal const FileShare FileReadShare = FileShare.ReadWrite | FileShare.Delete;
    internal static uint OpenFlags(bool followLinks) => followLinks ? 0x02000000u : 0x02200000u;

    // A handle's file identity: the 128-bit FILE_ID_INFO (volume serial + FILE_ID_128) where the file system gives it, as
    // ReFS (Dev Drive) does not keep the 64-bit file index unique; the 64-bit GetFileInformationByHandle index otherwise.
    private static string HandleIdentity(SafeFileHandle h, string name)
    {
        var ok = GetFileInformationByHandleEx(h, 18, out FileIdInfo id, 24); // FileIdInfo
        var error = ok ? 0 : Marshal.GetLastPInvokeError();
        return ChooseIdentity(ok ? id : null, error, () =>
        {
            if (!GetFileInformationByHandle(h, out var info)) throw Error(Marshal.GetLastPInvokeError(), name);
            return LegacyIdentity(info.Volume, info.IndexHigh, info.IndexLow);
        }, name);
    }

    // Which identity a handle gets. A FILE_ID_INFO answer wins unless its id is all zero (a redirector that has none); a
    // file system without FileIdInfo falls back to the 64-bit index; any other failure is an error, never a silent
    // fallback (a handle must not get one identity now and the other later). The two formats cannot collide.
    internal static string ChooseIdentity(FileIdInfo? id, int error, Func<string> legacy, string name)
    {
        if (id is { } v && (v.Low | v.High) != 0) return FileIdIdentity(v);
        if (id is null && !FileIdUnsupported(error)) throw Error(error, name);
        return legacy();
    }
    // ERROR_INVALID_FUNCTION, ERROR_NOT_SUPPORTED, ERROR_INVALID_PARAMETER, ERROR_CALL_NOT_IMPLEMENTED, ERROR_INVALID_LEVEL
    internal static bool FileIdUnsupported(int error) => error is 1 or 50 or 87 or 120 or 124;
    internal static string FileIdIdentity(FileIdInfo id) => $"{id.Volume:x16}:{id.High:x16}{id.Low:x16}";
    internal static string LegacyIdentity(uint volume, uint high, uint low) => $"{volume}:{high}:{low}";

    private static string LongPath(string path) => path.StartsWith(@"\\?\", StringComparison.Ordinal) ? path :
        path.StartsWith(@"\\", StringComparison.Ordinal) ? @"\\?\UNC\" + path[2..] : @"\\?\" + path;

    internal static ModFileDirectory? OpenPackage(string root, string relative)
    {
        var parent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(root));
        if (parent is null || !Path.GetFileName(parent).Equals(".kiln-content", OperatingSystem.IsWindows() ?
            StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal)) return Open(root, relative);
        var name = Path.GetFileName(Path.TrimEndingDirectorySeparator(root));
        return Open(parent, relative.Length == 0 ? name : name + "/" + relative);
    }

    private bool HasTarget(FileSystemInfo entry)
    {
        if (!_followLinks || (entry.Attributes & FileAttributes.ReparsePoint) == 0 || entry.LinkTarget is null) return true;
        try { return entry.ResolveLinkTarget(true) is { Exists: true }; }
        catch (IOException) { return false; } // e.g. a symlink pointing back to itself has no readable target
    }

    internal bool Named(string part, bool directory)
    {
        foreach (var entry in new DirectoryInfo(Listing).EnumerateFileSystemInfos(part, Options))
        {
            if (entry.Name != part) continue;
            if (!_followLinks && (entry.Attributes & FileAttributes.ReparsePoint) != 0) throw new IOException("mod file path crosses a link: " + part);
            return HasTarget(entry) && ((entry.Attributes & FileAttributes.Directory) != 0) == directory;
        }
        return false;
    }

    internal IEnumerable<(string Name, FileAttributes Attributes)> Entries() => new DirectoryInfo(Listing)
        .EnumerateFileSystemInfos("*", Options).Where(HasTarget).Select(f => (f.Name, f.Attributes));

    private bool Enter(string part)
    {
        var dir = OpenHandle(part, directory: true);
        if (dir is null) return false;
        _dirs.Add(dir);
        _path = Path.Combine(_path, part);
        return true;
    }

    internal Stream? Read(string name)
    {
        if (!Named(name, directory: false)) return null;
        var handle = OpenHandle(name, directory: false);
        if (handle is null) return null;
        try { return new FileStream(handle, FileAccess.Read); }
        catch { handle.Dispose(); throw; }
    }

    private SafeFileHandle? OpenHandle(string name, bool directory)
    {
        if (OperatingSystem.IsWindows())
        {
            // Folder mods may follow deployment links. Strict package views open the reparse point itself.
            // Opened directories stay pinned against rename; the actual file remains shareable for replacement.
            var h = CreateFileW(LongPath(Path.Combine(_path, name)), directory ? PinAccess : FileReadAccess,
                directory ? PinShare : FileReadShare, 0, 3, OpenFlags(_followLinks), 0);
            if (h.IsInvalid) { var e = Marshal.GetLastPInvokeError(); h.Dispose(); return MissingOrThrow(e, name); }
            try
            {
                if (!GetFileInformationByHandleEx(h, 9, out TagInfo info, 8)) throw Error(Marshal.GetLastPInvokeError(), name);
                if (!_followLinks && (info.Attributes & FileAttributes.ReparsePoint) != 0) throw new IOException("mod file path crosses a link: " + name);
                if (((info.Attributes & FileAttributes.Directory) != 0) == directory) return h;
                h.Dispose(); return null;
            }
            catch { h.Dispose(); throw; }
        }
        // Resolve against the pinned directory. Only strict package views use O_NOFOLLOW; folder mods
        // follow their links. O_CLOEXEC keeps these short-lived descriptors out of child processes.
        var mac = OperatingSystem.IsMacOS();
        var flags = mac ? 0x1000000 : 0x80000; // O_CLOEXEC
        if (!_followLinks) flags |= mac ? 0x100 : 0x20000; // O_NOFOLLOW
        if (directory) flags |= mac ? 0x100000 : 0x10000; // O_DIRECTORY
        var fd = openat(_dirs.Count == 0 ? (mac ? -2 : -100) : (int)Handle.DangerousGetHandle(), name, flags);
        if (fd >= 0) return new SafeFileHandle(fd, ownsHandle: true);
        return MissingOrThrow(Marshal.GetLastPInvokeError(), name);
    }

    private static SafeFileHandle? MissingOrThrow(int error, string name) =>
        (OperatingSystem.IsWindows() ? error is 2 or 3 or 267 : error is 2 or 20) ? null : throw Error(error, name);
    private static IOException Error(int error, string name) => new($"mod file {name}: {new Win32Exception(error).Message}");

    public void Dispose() { foreach (var dir in _dirs) dir.Dispose(); }
    [StructLayout(LayoutKind.Sequential)] private struct TagInfo { public FileAttributes Attributes; public uint Tag; }
    [DllImport("kernel32", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    private static extern SafeFileHandle CreateFileW(string path, uint access, FileShare share, nint security, uint disposition, uint flags, nint template);
    [DllImport("kernel32", ExactSpelling = true, SetLastError = true)]
    private static extern bool GetFileInformationByHandleEx(SafeFileHandle handle, int kind, out TagInfo info, uint bytes);
    // FILE_ID_INFO: ULONGLONG VolumeSerialNumber; FILE_ID_128 FileId (16 bytes, read here as two little-endian halves).
    [StructLayout(LayoutKind.Sequential)] internal struct FileIdInfo { public ulong Volume, Low, High; }
    [DllImport("kernel32", ExactSpelling = true, SetLastError = true)]
    private static extern bool GetFileInformationByHandleEx(SafeFileHandle handle, int kind, out FileIdInfo info, uint bytes);
    [StructLayout(LayoutKind.Sequential)] private struct FileInfoByHandle
    {
        public uint Attributes;
        public System.Runtime.InteropServices.ComTypes.FILETIME Created, Accessed, Written;
        public uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
    }
    [DllImport("kernel32", ExactSpelling = true, SetLastError = true)]
    private static extern bool GetFileInformationByHandle(SafeFileHandle handle, out FileInfoByHandle info);
    [DllImport("libc", SetLastError = true)] private static extern nint realpath(string path, nint resolved);
    [DllImport("libc")] private static extern void free(nint pointer);
    [DllImport("libc", SetLastError = true)] private static extern int openat(int dir, string path, int flags);
}
