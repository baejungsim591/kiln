// SPDX-License-Identifier: MIT
// kiln.mod.json "changelog" reaches mods as ModInfo.Changelog (Kiln.Api's ModChangelogEntry): normalized versions, newest first,
// dates as written, notes as written; a mod without notes has an empty list (never null); a mod that does not load (its entry's
// Info comes from the manifest alone) carries the same list. The reader's rules are in ManifestTests and the shared fixtures
// (schema/fixtures/manifest/changelog*.json).
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

public sealed class ModChangelogInfoTests : ModsFixture
{
    private const string Notes = """
        "changelog":[
          {"version":"1.1","notes":["Older."]},
          {"version":"v1.2.0","date":"2026-12-07","notes":["Newer one.","And a second line.\nWith a break."]}
        ]
        """;

    [Fact]
    public void A_loaded_mods_ModInfo_has_its_notes_newest_first_and_normalized()
    {
        WriteManifest("cl", $$"""{"id":"cl","version":"1.2.0","apiVersion":"0.2",{{Notes}}}""");
        var host = new FakeHost();
        using var mods = NewManager(host);
        mods.LoadAll();
        var info = Kiln.Mods.Get("cl")!.Info!;
        Assert.Equal(ModState.Loaded, Kiln.Mods.Get("cl")!.State);
        Assert.Equal(["1.2.0", "1.1.0"], info.Changelog.Select(e => e.Version));
        Assert.Equal(["2026-12-07", null], info.Changelog.Select(e => e.Date));
        Assert.Equal(["Newer one.", "And a second line.\nWith a break."], info.Changelog[0].Notes);
        Assert.Equal(["Older."], info.Changelog[1].Notes);
    }

    [Fact]
    public void A_mod_without_notes_has_an_empty_list_never_null()
    {
        WriteManifest("plain", """{"id":"plain","version":"1.0.0","apiVersion":"0.2"}""");
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        Assert.Empty(Kiln.Mods.Get("plain")!.Info!.Changelog);
    }

    [Fact]
    public void A_mod_that_does_not_load_still_carries_its_notes()
    {
        WriteManifest("failed", $$"""{"id":"failed","version":"1.2.0","apiVersion":"0.2","features":["no.such.feature"],{{Notes}}}""");
        using var mods = NewManager(new FakeHost());
        mods.LoadAll();
        var entry = Kiln.Mods.Get("failed")!;
        Assert.Equal(ModState.Failed, entry.State);
        Assert.Equal(["1.2.0", "1.1.0"], entry.Info!.Changelog.Select(e => e.Version));
    }

    [Fact]
    public void Notes_that_are_not_read_leave_the_mod_loaded_with_an_empty_list_and_the_reason_in_the_log()
    {
        WriteManifest("odd", """{"id":"odd","version":"1.0.0","apiVersion":"0.2","changelog":"CHANGELOG.md"}""");
        var host = new FakeHost();
        using var mods = NewManager(host);
        mods.LoadAll();
        Assert.Equal(ModState.Loaded, Kiln.Mods.Get("odd")!.State);
        Assert.Empty(Kiln.Mods.Get("odd")!.Info!.Changelog);
        Assert.True(host.Has("\"changelog\" is not read"), host.Dump());
    }
}
