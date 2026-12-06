// SPDX-License-Identifier: MIT
using System.Reflection;
using System.Text.Json.Nodes;
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

/// <summary>A mod built against a newer Kiln than the runtime: named before it loads (its kilnBuild stamp), and said plainly when
/// it fails on a Kiln member the runtime lacks.</summary>
public sealed class NewerRuntimeTests : ModsFixture
{
    private static readonly KilnBuild Old = new("0.2.0-dev+20261106.10a0d37", "2026-11-06T10:54:02Z");
    private static readonly KilnBuild New = new("0.2.0-dev+20261106.0f0a3f6", "2026-11-06T12:12:16Z");

    [Fact]
    public void Builds_order_by_version_then_commit_time_then_day()
    {
        Assert.True(New.IsNewerThan(Old));
        Assert.False(Old.IsNewerThan(New));
        Assert.False(New.IsNewerThan(New));
        // same day, no time on one side: can't tell, so not newer
        Assert.False(new KilnBuild("0.2.0-dev+20261106.0f0a3f6", null).IsNewerThan(Old));
        Assert.True(new KilnBuild("0.2.0-dev+20261107.0f0a3f6", null).IsNewerThan(Old));
        Assert.True(new KilnBuild("0.2.1-dev+20261101.0f0a3f6", "2026-11-01T00:00:00Z").IsNewerThan(Old));
        Assert.False(new KilnBuild("0.2.0-dev+20261201.0f0a3f6", "2026-12-01T00:00:00Z").IsNewerThan(new KilnBuild("0.3.0", null)));
        Assert.Null(KilnBuild.From("not a version", null));
        Assert.Null(KilnBuild.From("0.2.0", "yesterday")!.Created);
    }

    /// <summary>32.23's runtime was built at 8fdcec3 (06:59Z) and its SDK at 2fc1f50 (07:55Z): every mod built with that SDK was
    /// named as needing a newer Kiln on the 32.23 runtime. One numbered release is one build, whatever its commit times.
    /// crates/kiln-manage/src/manifest.rs has the same cases.</summary>
    [Fact]
    public void A_numbered_release_is_one_build_whatever_its_commit_times()
    {
        var runtime = new KilnBuild("0.2.0-dev.32.23+20261206.8fdcec3", "2026-12-06T06:59:00Z");
        var sdk = new KilnBuild("0.2.0-dev.32.23+20261206.2fc1f50", "2026-12-06T07:55:00Z");
        Assert.False(sdk.IsNewerThan(runtime));
        Assert.False(runtime.IsNewerThan(sdk));
        Assert.False(new KilnBuild("0.2.0-dev.32.23+20261207.2fc1f50", null).IsNewerThan(new KilnBuild("0.2.0-dev.32.23+20261206.8fdcec3", null)));
        Assert.False(new KilnBuild("0.3.0+20270102.2fc1f50", "2027-01-02T00:00:00Z").IsNewerThan(new KilnBuild("0.3.0+20270101.8fdcec3", "2027-01-01T00:00:00Z")));
        // the release number still orders: a later release, a quick fix
        Assert.True(new KilnBuild("0.2.0-dev.32.24+20261206.1111111", "2026-12-06T01:00:00Z").IsNewerThan(runtime));
        Assert.True(new KilnBuild("0.2.0-dev.32.23.1+20261206.1111111", "2026-12-06T01:00:00Z").IsNewerThan(runtime));
        // a dev build of a working version (VERSION's 0.2.0-dev, 0.0.0-unknown) still orders by its time, then its day
        Assert.True(new KilnBuild("0.0.0-unknown+20261107.0f0a3f6", null).IsNewerThan(new KilnBuild("0.0.0-unknown+20261106.0f0a3f6", null)));
    }

    // Keep these cases in sync with manifest.rs build_stamp_version_shapes_and_metadata.
    [Theory]
    [InlineData("0.2.0", true)]
    [InlineData("0.2.0-dev.32", true)]
    [InlineData("0.2.0-dev.32.23", true)]
    [InlineData("0.2.0-dev.32.23.1", true)]
    [InlineData("0.2.0-1", true)]
    [InlineData("0.2.0-0", true)]
    [InlineData("0.2.0-beta.1", true)]
    [InlineData("0.2.0-dev.local.20261206.123456", true)]
    [InlineData("0.2.0-dev.999999999999999999999999999999", true)]
    [InlineData(" V0.2-dev.32.23 \t", true)]
    [InlineData("0.2.0-dev", false)]
    [InlineData("0.0.0-unknown", false)]
    [InlineData("0.2.0-dev.local", false)]
    [InlineData("0.2.0-beta1", false)]
    [InlineData("0.2.0-dev.32.23-test", false)]
    public void Build_stamp_version_shapes_and_metadata(string version, bool numbered)
    {
        // Metadata is not the release identity (including beta update IDs). The stamp parser only validates the core.
        foreach (var suffix in new[] { "", "+20261206.old", "+beta.1", "+arbitrary.metadata", "+", "+20261206.old+extra" })
        foreach (var created in new[] { " 2026-12-06T10:00:00Z\n", null, "yesterday" })
        {
            var old = KilnBuild.From(version + suffix, created)!;
            var newer = KilnBuild.From(version + "+20261207.new", "2026-12-07T10:00:00Z")!;
            var canOrder = old.Created != null || suffix.StartsWith("+20261206.", StringComparison.Ordinal);
            Assert.Equal(!numbered && canOrder, newer.IsNewerThan(old));
            Assert.False(old.IsNewerThan(newer));
        }
        Assert.Equal("2026-12-06T10:00:00Z", KilnBuild.From(version, " 2026-12-06T10:00:00Z\n")!.Created);
    }

    [Theory]
    [InlineData("0.2.0-dev.01")]
    [InlineData("0.2.0-01")]
    [InlineData("0.2.0-dev.32.00")]
    [InlineData("0.2.0-dev.32.")]
    [InlineData("0.2.0-dev.١")]
    public void Invalid_build_stamp_versions_are_ignored(string version) => Assert.Null(KilnBuild.From(version, null));

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("yesterday")]
    [InlineData("2026-12-06T10:00:00+00:00")]
    [InlineData("2026-12-06T10:00:00.000Z")]
    [InlineData("٢026-12-06T10:00:00Z")]
    [InlineData("2026-12-06T10:00:0٠Z")]
    public void Invalid_created_times_use_the_day_in_both_implementations(string? created)
    {
        var sameDay = KilnBuild.From("0.2.0-dev+20261106.new", created)!;
        Assert.False(sameDay.IsNewerThan(Old));
        Assert.Null(sameDay.Created);
        Assert.True(KilnBuild.From("0.2.0-dev+20261107.new", created)!.IsNewerThan(Old));
    }

    [Fact]
    public void Kiln_Api_carries_its_build()
    {
        // managed/Directory.Build.targets stamps it from git; a tree without git has none
        if (KilnBuild.Of(typeof(Kiln.Mod).Assembly) is not { } b) return;
        Assert.StartsWith(Kiln.Mods.RuntimeApiVersion.Split('.')[0] + ".", b.Version);
        Assert.Matches(@"\+\d{8}\.[0-9a-f]{7,40}$", b.Version);
        Assert.NotNull(b.Created);
    }

    [Fact]
    public void Manifest_reads_the_stamp_and_never_refuses_for_it()
    {
        const string head = "{\"id\": \"m\", \"version\": \"1.0.0\", \"apiVersion\": \"0.2\", \"entryAssembly\": \"M.dll\", ";
        var m = Manifest.Parse(head + "\"kilnBuild\": {\"version\": \"0.2.0-dev+20261106.0f0a3f6\", \"created\": \"2026-11-06T12:12:16Z\"}}");
        Assert.Equal(New, m.BuiltWith);
        Assert.Empty(m.Warnings);
        var bad = Manifest.Parse(head + "\"kilnBuild\": \"0.2.0\"}");
        Assert.Null(bad.BuiltWith);
        Assert.Contains(bad.Warnings, w => w.StartsWith("kilnBuild must be", StringComparison.Ordinal));
    }

    [Theory]
    [InlineData("Field", "Kiln.StatusLook.Fire")]
    [InlineData("Method", "Kiln.Blocks.Define(System.String, Kiln.VfxBlock)")]
    [InlineData("Wrapped", "Kiln.StatusLook.Fire")]
    [InlineData("Type", "Kiln.NoSuchType")]
    [InlineData("Assembly", "Kiln.NewService.dll")]
    [InlineData("OwnMethod", null)]
    [InlineData("Other", null)]
    public void Finds_the_Kiln_member_the_runtime_lacks(string kind, string? member)
    {
        Exception e = kind switch
        {
            "Field" => new MissingFieldException("Kiln.StatusLook", "Fire"),
            "Method" => new MissingMethodException("Method not found: 'Void Kiln.Blocks.Define(System.String, Kiln.VfxBlock)'."),
            "Wrapped" => new TargetInvocationException(new TypeInitializationException("M", new MissingFieldException("Kiln.StatusLook", "Fire"))),
            "Type" => Record.Exception(() => typeof(Kiln.Mod).Assembly.GetType("Kiln.NoSuchType", throwOnError: true))!,
            "Assembly" => new FileNotFoundException("Could not load file or assembly", "Kiln.NewService, Version=0.2.0.0, Culture=neutral, PublicKeyToken=null"),
            // a mod's own API that takes a Kiln parameter is not Kiln's member
            "OwnMethod" => new MissingMethodException("Method not found: 'Void OtherMod.Api.Use(Kiln.TickInfo)'."),
            _ => new InvalidOperationException("Field not found: 'Kiln.StatusLook.Fire'."),
        };
        Assert.Equal(member, NewerRuntime.MissingKilnMember(e));
    }

    private string FaultyNeedingANewerKiln()
    {
        var dir = Install("SampleFaulty", "sample-faulty");
        Directory.CreateDirectory(Path.Combine(DataDir, "sample-faulty"));
        File.WriteAllText(Path.Combine(DataDir, "sample-faulty", "missing-member"), "");
        // the stamp as Kiln.Sdk writes it: the Kiln build the mod compiled against
        var manifest = Path.Combine(dir, Manifest.FileName);
        var json = JsonNode.Parse(File.ReadAllText(manifest))!.AsObject();
        json["kilnBuild"] = new JsonObject { ["version"] = New.Version, ["created"] = New.Created };
        File.WriteAllText(manifest, json.ToJsonString());
        return dir;
    }

    [Fact]
    public void OnLoad_failing_on_a_missing_Kiln_member_says_update_Kiln()
    {
        FaultyNeedingANewerKiln();
        var host = new FakeHost();
        using var mods = NewManager(host, new ModManagerOptions
        {
            KilnVersion = "0.2.0-dev", KilnBuild = Old, StateFile = Path.Combine(LogsDir, "mods.txt"),
        });
        mods.LoadAll();
        Assert.Empty(mods.Mods);
        const string said = "sample-faulty needs a newer Kiln runtime (it uses Kiln.StatusLook.Fire, which runtime 0.2.0-dev+20261106.10a0d37 " +
                            "doesn't have; it was built against 0.2.0-dev+20261106.0f0a3f6): update Kiln on the launcher's Runtime page";
        // before it loads: the stamp is newer than this runtime
        Assert.True(host.Has("Warn: mod sample-faulty 0.1.0 was built against Kiln 0.2.0-dev+20261106.0f0a3f6, newer than this runtime " +
                             "(0.2.0-dev+20261106.10a0d37): if it fails, update Kiln on the launcher's Runtime page"), host.Dump());
        Assert.True(host.Has("Error: " + said), host.Dump());
        var entry = Kiln.Mods.Get("sample-faulty")!;
        Assert.Equal(ModState.Failed, entry.State);
        Assert.Equal(said, entry.Error);
        Assert.Contains("sample-faulty 0.1.0 [failed]: " + said, File.ReadAllText(Path.Combine(LogsDir, "mods.txt")));
    }

    [Fact]
    public void Without_stamps_the_runtime_is_named_by_its_version()
    {
        FaultyNeedingANewerKiln();
        var host = new FakeHost();
        using var mods = NewManager(host, new ModManagerOptions { KilnVersion = "0.2.0-dev" });
        mods.LoadAll();
        Assert.False(host.Has("was built against Kiln"), host.Dump());  // no runtime stamp: nothing to compare
        Assert.StartsWith("sample-faulty needs a newer Kiln runtime (it uses Kiln.StatusLook.Fire, which runtime 0.2.0-dev doesn't have",
            Kiln.Mods.Get("sample-faulty")!.Error);
    }

    [Theory]
    [InlineData("0.2.0-dev.32.23", false)]
    [InlineData("0.2.0-dev.32.24", true)]
    public void Preload_warning_only_names_a_newer_release(string version, bool warns)
    {
        var path = Path.Combine(InstallHello(), Manifest.FileName);
        var json = JsonNode.Parse(File.ReadAllText(path))!.AsObject();
        json["kilnBuild"] = new JsonObject { ["version"] = version + "+20261206.2fc1f50", ["created"] = "2026-12-06T07:55:00Z" };
        File.WriteAllText(path, json.ToJsonString());
        var host = new FakeHost();
        using var mods = NewManager(host, new ModManagerOptions
        {
            KilnBuild = KilnBuild.From("0.2.0-dev.32.23+20261206.8fdcec3", "2026-12-06T06:59:00Z"),
        });
        mods.LoadAll();
        Assert.Single(mods.Mods);  // the stamp warns, never refuses
        Assert.Equal(warns, host.Has("was built against Kiln"));
    }

    [Fact]
    public void A_mod_built_against_this_runtime_or_an_older_one_is_not_named()
    {
        InstallHello();  // stamped with the Kiln.Api these tests run on
        var host = new FakeHost();
        using var mods = NewManager(host, new ModManagerOptions { KilnVersion = "0.2.0-dev", KilnBuild = KilnBuild.Of(typeof(Kiln.Mod).Assembly) ?? New });
        mods.LoadAll();
        Assert.Single(mods.Mods);
        Assert.False(host.Has("was built against Kiln"), host.Dump());
    }
}
