// SPDX-License-Identifier: MIT
using System.IO.Compression;
using System.Text;
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

public sealed class PackageFilesTests : ModsFixture
{
    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Directory_views_read_regular_files_with_both_link_policies(bool followLinks)
    {
        var folder = Directory.CreateDirectory(Path.Combine(Root, "directory-view")).FullName;
        File.WriteAllText(Path.Combine(folder, "value"), "content");
        // Runs on Windows too, without requiring permission to create a symbolic link.
        using var view = ModFileDirectory.Open(Root, "directory-view", followLinks);
        Assert.NotNull(view);
        Assert.True(view.Named("value", directory: false));
        using var reader = new StreamReader(view.Read("value")!);
        Assert.Equal("content", reader.ReadToEnd());
    }

    [Fact]
    public void Windows_open_parameters_keep_pins_strict_and_identity_opens_shared()
    {
        // follow mode is backup semantics only; strict also opens the reparse point itself (int3223 had them inverted)
        Assert.Equal(0x02000000u, ModFileDirectory.OpenFlags(followLinks: true));
        Assert.Equal(0x02200000u, ModFileDirectory.OpenFlags(followLinks: false));
        // a real pin lists its directory and refuses delete sharing, so a lookup's directory cannot be renamed under it
        Assert.Equal(0x81u, ModFileDirectory.PinAccess);
        Assert.Equal(FileShare.Read, ModFileDirectory.PinShare);
        // an identity-only open reads attributes alone and blocks nothing
        Assert.Equal(0x80u, ModFileDirectory.IdentityAccess);
        Assert.Equal(FileShare.Read | FileShare.Write | FileShare.Delete, ModFileDirectory.IdentityShare);
        Assert.Equal(0x80000000u, ModFileDirectory.FileReadAccess);
        Assert.Equal(FileShare.Read | FileShare.Write | FileShare.Delete, ModFileDirectory.FileReadShare);
    }

    [Fact]
    public void File_id_info_matches_the_windows_abi()
    {
        // FILE_ID_128 is 16 bytes at offset 8, not a 16-byte-aligned field at offset 16.
        Assert.Equal(24, System.Runtime.InteropServices.Marshal.SizeOf<ModFileDirectory.FileIdInfo>());
        Assert.Equal((nint)0, System.Runtime.InteropServices.Marshal.OffsetOf<ModFileDirectory.FileIdInfo>("Volume"));
        Assert.Equal((nint)8, System.Runtime.InteropServices.Marshal.OffsetOf<ModFileDirectory.FileIdInfo>("Low"));
        Assert.Equal((nint)16, System.Runtime.InteropServices.Marshal.OffsetOf<ModFileDirectory.FileIdInfo>("High"));
    }

    [Fact]
    public void File_identity_prefers_the_128_bit_id_and_falls_back_only_where_it_is_unsupported()
    {
        var legacyCalls = 0;
        string Legacy() { legacyCalls++; return ModFileDirectory.LegacyIdentity(0x1234u, 7u, 9u); }
        // ReFS: two directories whose 128-bit ids share their low 64 bits are still told apart
        var a = new ModFileDirectory.FileIdInfo { Volume = 0x00000000DEADBEEF, Low = 0x55, High = 0x1 };
        var b = new ModFileDirectory.FileIdInfo { Volume = 0x00000000DEADBEEF, Low = 0x55, High = 0x2 };
        Assert.Equal("00000000deadbeef:00000000000000010000000000000055", ModFileDirectory.ChooseIdentity(a, 0, Legacy, "a"));
        Assert.NotEqual(ModFileDirectory.ChooseIdentity(a, 0, Legacy, "a"), ModFileDirectory.ChooseIdentity(b, 0, Legacy, "b"));
        Assert.Equal(0, legacyCalls);
        // the 64-bit fallback keeps its old Volume:IndexHigh:IndexLow form, which the 128-bit form can never equal
        Assert.Equal("4660:7:9", ModFileDirectory.ChooseIdentity(null, 87, Legacy, "fat"));
        foreach (var unsupported in new[] { 1, 50, 87, 120, 124 })
            Assert.Equal("4660:7:9", ModFileDirectory.ChooseIdentity(null, unsupported, Legacy, "x"));
        // a redirector that answers with no id at all is not trusted either
        Assert.Equal("4660:7:9", ModFileDirectory.ChooseIdentity(new ModFileDirectory.FileIdInfo { Volume = 1 }, 0, Legacy, "smb"));
        // a real failure (access denied, a lost share) is an error, never a quiet switch to the other identity
        var calls = legacyCalls;
        Assert.Throws<IOException>(() => ModFileDirectory.ChooseIdentity(null, 5, Legacy, "denied"));
        Assert.Throws<IOException>(() => ModFileDirectory.ChooseIdentity(null, 64, Legacy, "gone"));
        Assert.Equal(calls, legacyCalls);
    }

    [Fact]
    public void Identity_only_lookup_agrees_with_the_pinned_identity()
    {
        var dir = Directory.CreateDirectory(Path.Combine(Root, "identity")).FullName;
        File.WriteAllText(Path.Combine(dir, "file"), "x");
        using (var pin = ModFileDirectory.Open(dir, "", followLinks: true)!)
        {
            Assert.Equal(pin.Identity(), ModFileDirectory.IdentityOf(dir, followLinks: true));
            Assert.Equal(pin.Identity(), ModFileDirectory.IdentityOf(dir, followLinks: false));
        }
        Assert.Null(ModFileDirectory.IdentityOf(Path.Combine(dir, "missing"), followLinks: true));
        Assert.Null(ModFileDirectory.IdentityOf(Path.Combine(dir, "file"), followLinks: true));
        Assert.NotEqual(ModFileDirectory.IdentityOf(dir, true), ModFileDirectory.IdentityOf(Root, true));
    }

    [Fact]
    public void Identity_only_lookups_follow_folder_links_but_refuse_strict_root_links()
    {
        var target = Directory.CreateDirectory(Path.Combine(Root, "identity-target")).FullName;
        var alias = Path.Combine(Root, "identity-alias");
        try { Directory.CreateSymbolicLink(alias, target); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
        { Assert.Skip("this platform or account cannot create links: " + e.Message); }
        Assert.Equal(ModFileDirectory.IdentityOf(target, true), ModFileDirectory.IdentityOf(alias, true));
        Assert.Throws<IOException>(() => ModFileDirectory.IdentityOf(alias, false));
    }

    [Fact]
    public void An_identity_only_handle_does_not_block_a_rename()
    {
        if (!OperatingSystem.IsWindows()) Assert.Skip("Windows share modes");
        var dir = Directory.CreateDirectory(Path.Combine(Root, "renamed")).FullName;
        using (var handle = ModFileDirectory.OpenIdentityHandle(dir, followLinks: true))
        {
            Assert.NotNull(handle);
            Directory.Move(dir, dir + "-moved");
        }
        Assert.True(Directory.Exists(dir + "-moved"));
    }

    [Fact]
    public void A_cache_view_is_found_by_its_owner_identity_without_pinning_the_owner()
    {
        var owner = Directory.CreateDirectory(Path.Combine(DataDir, "cached")).FullName;
        var physical = Directory.CreateDirectory(Path.Combine(owner, ".kiln-content", "hash")).FullName;
        var package = new ModFiles(Path.Combine(ModsDir, "cached.kiln"), "cached", _ => Stream.Null) { PhysicalDirectory = physical };
        package.Register();
        var alias = Path.Combine(DataDir, "cached-alias");
        try { Directory.CreateSymbolicLink(alias, owner); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
        { Assert.Skip("this platform or account cannot create links: " + e.Message); }
        // another spelling of the owner (a junction to the game, say) reaches the same strict cache view
        Assert.Equal(physical, ModFiles.ContentDirectory(Path.Combine(alias, ".kiln-content", "hash"), out var follow));
        Assert.False(follow);
        GC.KeepAlive(package);
    }

    [Fact]
    public void A_folder_replacing_a_package_source_does_not_inherit_its_cache_view()
    {
        var path = Path.Combine(ModsDir, "dev.kiln");
        var package = new ModFiles(path, "old", _ => Stream.Null) { PhysicalDirectory = Path.Combine(DataDir, "old") };
        package.Register();
        var folder = new ModFiles(path, "new");
        folder.Register();
        Assert.Equal(path, ModFiles.ContentDirectory(path));
        Assert.Equal(package.PhysicalDirectory, ModFiles.ContentDirectory(package.PhysicalDirectory));
        GC.KeepAlive(package);
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void An_unresolvable_folder_mod_link_is_not_a_file(bool loop)
    {
        var link = Path.Combine(ModsDir, "missing");
        File.CreateSymbolicLink(link, loop ? link : Path.Combine(Root, "missing-target"));
        var files = new ModFiles(ModsDir, "folder");
        Assert.False(files.Exists("missing"));
        Assert.Empty(files.Enumerate());
    }

    [Fact]
    public void Folder_enumeration_keeps_sibling_aliases_but_not_cycles_below_an_alias()
    {
        var dir = Directory.CreateDirectory(Path.Combine(Root, "folder")).FullName;
        var checkout = Directory.CreateDirectory(Path.Combine(Root, "checkout")).FullName;
        var sub = Directory.CreateDirectory(Path.Combine(checkout, "sub")).FullName;
        File.WriteAllText(Path.Combine(sub, "value"), "yes");
        Directory.CreateSymbolicLink(Path.Combine(sub, "again"), sub);
        Directory.CreateSymbolicLink(Path.Combine(dir, "a"), checkout);
        Directory.CreateSymbolicLink(Path.Combine(dir, "b"), checkout);
        var files = new ModFiles(dir, "folder");
        Assert.Equal(["a/sub/value", "b/sub/value"], files.Enumerate());
    }

    [Fact]
    public void Folder_view_follows_root_directory_and_file_links()
    {
        var folder = Directory.CreateDirectory(Path.Combine(Root, "files")).FullName;
        var target = Directory.CreateDirectory(Path.Combine(Root, "other")).FullName;
        File.WriteAllText(Path.Combine(target, "value"), "test");
        var files = new ModFiles(folder, "test");
        try
        {
            Directory.CreateSymbolicLink(Path.Combine(folder, "linked"), target);
            File.CreateSymbolicLink(Path.Combine(folder, "file"), Path.Combine(target, "value"));
            Directory.CreateSymbolicLink(Path.Combine(target, "loop"), target);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
        { Assert.Skip("this platform or account cannot create links: " + e.Message); }
        Assert.Equal("test", files.ReadText("linked/value"));
        Assert.Equal("test", files.ReadText("file"));
        Assert.True(files.Exists("file"));
        Assert.Empty(files.Enumerate("missing"));
        Assert.Equal(["file", "linked/value"], files.Enumerate());
        Directory.Delete(folder, true);
        Directory.CreateSymbolicLink(folder, target);
        Assert.Equal("test", files.ReadText("value"));
        Assert.Equal(["value"], files.Enumerate());
        Assert.Throws<ArgumentException>(() => files.Open("../other/value"));
        Assert.Throws<ArgumentException>(() => files.Open(Path.Combine(target, "value")));
    }

    [Fact]
    public void Directory_lookup_pins_the_parent_until_the_file_is_open()
    {
        var sub = Directory.CreateDirectory(Path.Combine(Root, "tree")).FullName;
        File.WriteAllText(Path.Combine(sub, "value"), "original");
        using var pin = ModFileDirectory.Open(Root, "tree")!;
        if (OperatingSystem.IsWindows()) Assert.Throws<IOException>(() => Directory.Move(sub, sub + "-moved"));
        else
        {
            Directory.Move(sub, sub + "-moved");
            Directory.CreateDirectory(sub);
            File.WriteAllText(Path.Combine(sub, "value"), "replacement");
        }
        using var reader = new StreamReader(pin.Read("value")!);
        Assert.Equal("original", reader.ReadToEnd());
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Folder_and_package_files_have_the_same_read_only_relative_view(bool package)
    {
        var folder = WriteManifest("files", """{"id":"files","version":"1.0.0","apiVersion":"0.2"}""");
        Directory.CreateDirectory(Path.Combine(folder, "blocks", "nested"));
        File.WriteAllText(Path.Combine(folder, "blocks", "nested", "value.json"), "content");
        if (package) { ZipFile.CreateFromDirectory(folder, folder + ".kiln"); Directory.Delete(folder, true); }
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        var context = Assert.Single(mods.Mods).ModContext;
        Assert.Equal("content", Encoding.UTF8.GetString(context.Files.ReadAllBytes("blocks/nested/value.json")));
        Assert.True(context.Files.Exists("blocks/nested/value.json"));
        Assert.False(context.Files.Exists("missing"));
        Assert.False(context.Files.Exists("BLOCKS/nested/value.json"));
        Assert.Throws<FileNotFoundException>(() => context.Files.Open("missing/child"));
        Assert.Throws<FileNotFoundException>(() => context.Files.Open("blocks"));
        Assert.Throws<ArgumentException>(() => context.Files.Open("value.json. "));
        Assert.Equal("content", Encoding.UTF8.GetString(context.Files.ReadAllBytes(@"blocks\nested\value.json")));
        Assert.Equal(["blocks/nested/value.json"], context.Files.Enumerate("blocks"));
        using var stream = context.Files.Open("blocks/nested/value.json");
        Assert.False(stream.CanWrite);
        Parallel.For(0, 8, _ => {
            Assert.Equal(["blocks/nested/value.json"], context.Files.Enumerate("blocks"));
            Assert.Equal("content", Encoding.UTF8.GetString(context.Files.ReadAllBytes("blocks/nested/value.json")));
        });
        Assert.Throws<ArgumentException>(() => context.Files.Open("../outside"));
        Assert.Throws<ArgumentException>(() => context.Files.Exists("C:/outside"));
        Assert.False(string.IsNullOrEmpty(context.Files.DisplayName));
        Assert.Equal(Path.Combine(DataDir, "files"), context.DataDirectory);
        Directory.CreateDirectory(context.DataDirectory);
        File.WriteAllText(Path.Combine(context.DataDirectory, "state"), "saved");
        Assert.False(context.Files.Exists("state"));
    }
}
