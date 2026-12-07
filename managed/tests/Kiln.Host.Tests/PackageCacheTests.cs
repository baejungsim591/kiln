// SPDX-License-Identifier: MIT
using System.IO.Compression;
using System.Text.Json;
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

public sealed class PackageCacheTests : ModsFixture
{
    private string Package(string version = "1.0.0", string value = "one", System.Text.Encoding? encoding = null)
    {
        var source = WriteManifest("stage", $$"""{"id":"cache-test","version":"{{version}}","apiVersion":"0.2","side":"both"}""");
        Directory.CreateDirectory(Path.Combine(source, "locales"));
        File.WriteAllText(Path.Combine(source, "locales", "en.json"), $$"""{"greeting":"{{value}}"}""", encoding ?? new System.Text.UTF8Encoding(false));
        Directory.CreateDirectory(Path.Combine(source, "assets", "cooked"));
        File.WriteAllText(Path.Combine(source, "assets", "assets.json"), "{}");
        File.WriteAllText(Path.Combine(source, "assets", "cooked", "model.bin"), value);
        var path = Path.Combine(ModsDir, "cache-test.kiln");
        if (File.Exists(path)) File.Delete(path);
        ZipFile.CreateFromDirectory(source, path);
        Directory.Delete(source, true);
        return path;
    }

    private static void LinkDirectory(string path, string target)
    {
        try { Directory.CreateSymbolicLink(path, target); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
        { Assert.Skip("this platform or account cannot create directory links: " + e.Message); }
    }

    [Theory]
    [InlineData("")]
    [InlineData("assets")]
    public void Extraction_refuses_a_link_in_its_staging_tree(string component)
    {
        var package = ModPackage.Read(Package());
        var cache = Directory.CreateDirectory(Path.Combine(DataDir, ModPackageCache.Folder)).FullName;
        var staging = Path.Combine(cache, ".tmp-test");
        var target = Directory.CreateDirectory(Path.Combine(Root, "unused")).FullName;
        if (component.Length != 0) Directory.CreateDirectory(staging);
        LinkDirectory(Path.Combine(staging, component), target);
        Assert.Throws<IOException>(() => ModPackageCache.Populate(package, staging));
        Assert.Empty(Directory.GetFileSystemEntries(target));
    }

    [Fact]
    public void Cache_under_a_linked_ancestor_can_materialize_read_and_retire_hashes()
    {
        var real = Directory.CreateDirectory(Path.Combine(Root, "real")).FullName;
        var linked = Path.Combine(Root, "linked");
        LinkDirectory(linked, real);
        var parent = Path.Combine(linked, "data", "cache-test", ModPackageCache.Folder);
        var first = ModPackage.Read(Package());
        var old = Path.Combine(parent, first.Hash);
        using (ModPackageCache.Materialize(first, old))
            Assert.Equal("one", File.ReadAllText(Path.Combine(old, "assets", "cooked", "model.bin")));

        var next = ModPackage.Read(Package("1.1.0", "two"));
        var root = Path.Combine(parent, next.Hash);
        using var lease = ModPackageCache.Materialize(next, root);
        using var warm = ModPackageCache.Materialize(next, root);
        ModPackageCache.RetireOtherHashes(root);
        Assert.False(Directory.Exists(old));
        Assert.False(File.Exists(old + ".use"));
        Assert.Equal("two", File.ReadAllText(Path.Combine(root, "assets", "cooked", "model.bin")));
        Assert.Equal("two", new ModFiles(root, "cache-test").ReadText("assets/cooked/model.bin"));
        Assert.Equal("two", File.ReadAllText(Path.Combine(real, "data", "cache-test", ModPackageCache.Folder,
            next.Hash, "assets", "cooked", "model.bin")));
    }

    [Fact]
    public void Cache_folder_link_is_rejected()
    {
        var package = ModPackage.Read(Package());
        var parent = Path.Combine(DataDir, ModPackageCache.Folder);
        var target = Directory.CreateDirectory(Path.Combine(Root, "other-cache")).FullName;
        LinkDirectory(parent, target);
        var root = Path.Combine(parent, package.Hash);
        Assert.Contains(parent, Assert.Throws<IOException>(() => ModPackageCache.Materialize(package, root)).Message);
        Assert.Contains(parent, Assert.Throws<IOException>(() => ModPackageCache.RetireOtherHashes(root)).Message);
        Assert.Empty(Directory.EnumerateFileSystemEntries(target));
    }

    [Fact]
    public void Cache_use_link_is_rejected_during_materialization_and_retirement()
    {
        var package = ModPackage.Read(Package());
        var parent = Directory.CreateDirectory(Path.Combine(DataDir, ModPackageCache.Folder)).FullName;
        var root = Path.Combine(parent, package.Hash);
        Directory.CreateDirectory(root);
        var target = Directory.CreateDirectory(Path.Combine(Root, "other-use")).FullName;
        var use = root + ".use";
        LinkDirectory(use, target);
        Assert.Contains(use, Assert.Throws<IOException>(() => ModPackageCache.Materialize(package, root)).Message);
        var current = Path.Combine(parent, new string('a', 64));
        Assert.Contains(use, Assert.Throws<IOException>(() => ModPackageCache.RetireOtherHashes(current)).Message);
        Assert.True(Directory.Exists(root));
        Assert.Empty(Directory.EnumerateFileSystemEntries(target));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Cache_content_links_are_replaced_without_reading_or_deleting_their_targets(bool rootLink)
    {
        var package = ModPackage.Read(Package());
        var root = Path.Combine(DataDir, ModPackageCache.Folder, package.Hash);
        using (ModPackageCache.Materialize(package, root)) { }
        var target = Directory.CreateDirectory(Path.Combine(Root, "outside-content")).FullName;
        var outside = Path.Combine(target, "model.bin");
        File.WriteAllText(outside, "outside");
        var content = Path.Combine(root, "assets", "cooked", "model.bin");
        if (rootLink)
        {
            ModPackageCache.Delete(root);
            LinkDirectory(root, target);
        }
        else
        {
            File.SetAttributes(content, FileAttributes.Normal);
            File.Delete(content);
            try { File.CreateSymbolicLink(content, outside); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
            { Assert.Skip("this platform or account cannot create links: " + e.Message); }
        }
        using var lease = ModPackageCache.Materialize(package, root);
        Assert.Equal("one", File.ReadAllText(content));
        Assert.Equal("outside", File.ReadAllText(outside));
        Assert.Equal(0, (int)(File.GetAttributes(root) & FileAttributes.ReparsePoint));
        Assert.Equal(0, (int)(File.GetAttributes(content) & FileAttributes.ReparsePoint));
    }

    [Fact]
    public void Preflight_prepares_native_files_without_loading_any_mod_code()
    {
        var folder = InstallHello();
        ZipFile.CreateFromDirectory(folder, folder + ".kiln");
        Directory.Delete(folder, true);
        var host = new FakeHost();
        PackageContentBootstrap.Prepare(host, ModsDir, DataDir, HostProfile.Legacy);
        Assert.Empty(host.OwnerIds);
        Assert.False(host.Has("Hello"));
        using var index = JsonDocument.Parse(File.ReadAllText(Path.Combine(Root, "state", $"mod-files-{Environment.ProcessId}.json")));
        var row = Assert.Single(index.RootElement.GetProperty("mods").EnumerateArray());
        Assert.True(File.Exists(Path.Combine(row.GetProperty("directory").GetString()!, "Hello.dll")));
    }

    [Fact]
    public void Warm_cache_checks_contents_and_unexpected_files()
    {
        Package();
        string root;
        using (var first = NewManager(new FakeHost())) root = Assert.Single(first.BootCandidates()).Directory;
        var file = Path.Combine(root, "assets", "cooked", "model.bin");
        File.SetAttributes(file, FileAttributes.Normal);
        File.WriteAllText(file, "two"); // same size and original attributes
        File.SetAttributes(file, FileAttributes.ReadOnly);
        File.WriteAllText(Path.Combine(root, "extra"), "not in the archive");
        using var next = NewManager(new FakeHost());
        Assert.Equal(root, Assert.Single(next.BootCandidates()).Directory);
        Assert.Equal("one", File.ReadAllText(file));
        Assert.False(File.Exists(Path.Combine(root, "extra")));
    }

    [Fact]
    public void Warm_cache_keeps_what_a_cook_made_in_assets_cooked()
    {
        Package();
        string root;
        using (var first = NewManager(new FakeHost())) root = Assert.Single(first.BootCandidates()).Directory;
        // the launcher's cook writes the package's cooked files here (not read-only, not in the package)
        var made = Path.Combine(root, "assets", "cooked", "models", "ledger.blob");
        Directory.CreateDirectory(Path.GetDirectoryName(made)!);
        File.WriteAllText(made, "cooked on this PC");
        using (var next = NewManager(new FakeHost())) Assert.Equal(root, Assert.Single(next.BootCandidates()).Directory);
        Assert.Equal("cooked on this PC", File.ReadAllText(made));
        Assert.Equal("one", File.ReadAllText(Path.Combine(root, "assets", "cooked", "model.bin")));
        // anything else the package does not hold is not kept: the folder is unpacked again, the cook's files with it
        File.WriteAllText(Path.Combine(root, "assets", "extra.json"), "{}");
        using (var again = NewManager(new FakeHost())) Assert.Equal(root, Assert.Single(again.BootCandidates()).Directory);
        Assert.False(File.Exists(Path.Combine(root, "assets", "extra.json")));
        Assert.False(File.Exists(made));
    }

    // Only assets/cooked itself and what is below it are a cook's: a name that merely starts like it, the set-aside a
    // cook that did not end well leaves, or a link below assets/cooked make the folder be unpacked again.
    [Theory]
    [InlineData("assets/cookedx/model.bin")]
    [InlineData("assets/cooked.bin")]
    [InlineData("cooked/model.bin")]
    [InlineData("assets/.kiln-cooked-prev-0a1b/cooked/model.bin")]
    [InlineData("assets/cooked/link")]
    public void Warm_cache_keeps_nothing_beside_assets_cooked_and_no_link_in_it(string extra)
    {
        Package();
        string root;
        using (var first = NewManager(new FakeHost())) root = Assert.Single(first.BootCandidates()).Directory;
        var path = Path.Combine(root, extra.Replace('/', Path.DirectorySeparatorChar));
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        if (extra.EndsWith("/link"))
        {
            try { File.CreateSymbolicLink(path, Path.Combine(root, "assets", "cooked", "model.bin")); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or PlatformNotSupportedException)
            { Assert.Skip("this platform or account cannot create links: " + e.Message); }
        }
        else File.WriteAllText(path, "made elsewhere");
        using (var next = NewManager(new FakeHost())) Assert.Equal(root, Assert.Single(next.BootCandidates()).Directory);
        Assert.False(File.Exists(path) || new FileInfo(path).LinkTarget is not null);
        Assert.Equal("one", File.ReadAllText(Path.Combine(root, "assets", "cooked", "model.bin")));
    }

    [Fact]
    public void Update_does_not_retire_a_hash_in_use_by_another_host()
    {
        Package();
        using var other = NewManager(new FakeHost());
        var root = Assert.Single(other.BootCandidates()).Directory;
        Package("1.1.0", "two");
        using var current = NewManager(new FakeHost());
        current.LoadAll();
        Assert.True(File.Exists(Path.Combine(root, Manifest.FileName)));
    }

    [Fact]
    public void Folder_locales_keep_existing_linked_file_support()
    {
        if (OperatingSystem.IsWindows()) return; // making a link requires a privilege on Windows
        var folder = WriteManifest("linked", """{"id":"linked","version":"1.0.0","apiVersion":"0.2"}""");
        Directory.CreateDirectory(Path.Combine(folder, "locales"));
        var target = Path.Combine(Root, "shared-locale.json");
        File.WriteAllText(target, """{"greeting":"linked text"}""");
        File.CreateSymbolicLink(Path.Combine(folder, "locales", "en.json"), target);
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        Assert.Equal("linked text", Assert.Single(mods.Mods).ModContext.Locale.GetIn("en", "greeting"));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Package_locale_preserves_BOM_encoding_support(bool utf16)
    {
        Package(encoding: utf16 ? System.Text.Encoding.Unicode : new System.Text.UTF8Encoding(true));
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        Assert.Equal("one", Assert.Single(mods.Mods).ModContext.Locale.GetIn("en", "greeting"));
    }

    [Fact]
    public void Native_cache_is_hash_keyed_read_only_and_published_before_boot_readers()
    {
        var path = Package();
        using var mods = NewManager(new FakeHost());
        mods.PrepareGameplayHooks();
        var boot = Assert.Single(mods.BootCandidates());
        Assert.True(Directory.Exists(boot.Directory));
        Assert.StartsWith(Path.Combine(DataDir, "cache-test", ".kiln-content"), boot.Directory);
        Assert.Equal(64, Path.GetFileName(boot.Directory).Length);
        Assert.Equal(FileAttributes.ReadOnly, File.GetAttributes(Path.Combine(boot.Directory, "assets", "assets.json")) & FileAttributes.ReadOnly);
        using var index = JsonDocument.Parse(File.ReadAllText(Path.Combine(Root, "state", $"mod-files-{Environment.ProcessId}.json")));
        Assert.Equal(Environment.ProcessId, index.RootElement.GetProperty("pid").GetInt32());
        var row = Assert.Single(index.RootElement.GetProperty("mods").EnumerateArray());
        Assert.Equal(path, row.GetProperty("source").GetString());
        Assert.Equal(boot.Directory, row.GetProperty("directory").GetString());
        mods.LoadAll();
        var context = Assert.Single(mods.Mods).ModContext;
        Assert.Equal("one", context.Locale.GetIn("en", "greeting"));
        Assert.Equal(boot.Directory, ModFiles.ContentDirectory(path));
        Assert.Equal(path, context.Info.Directory);
    }

    [Fact]
    public void Updated_cache_replaces_old_hash_without_touching_mod_state()
    {
        Package();
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        var first = Assert.Single(mods.Mods).ModContext;
        var old = first.Files.PhysicalDirectory;
        Directory.CreateDirectory(first.DataDirectory);
        var state = Path.Combine(first.DataDirectory, "state.json");
        File.WriteAllText(state, "saved");
        Package("1.1.0", "two");
        Assert.True(mods.Reload("cache-test", out var error), error);
        var next = Assert.Single(mods.Mods).ModContext;
        Assert.NotEqual(old, next.Files.PhysicalDirectory);
        Assert.False(Directory.Exists(old));
        Assert.Equal("saved", File.ReadAllText(state));
        Assert.Equal("two", next.Locale.GetIn("en", "greeting"));
        Assert.Contains("one", first.Files.ReadText("locales/en.json"));
    }
}
