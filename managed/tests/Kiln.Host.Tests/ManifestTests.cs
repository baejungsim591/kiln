// SPDX-License-Identifier: MIT
using Kiln.Host;
using Xunit;

namespace Kiln.Host.Tests;

public sealed class ManifestTests
{
    [Fact]
    public void Reads_a_v1_manifest_unchanged()
    {
        var m = Manifest.Parse("""{"id":"hello","name":"Hello Kiln","version":"0.1.0","apiVersion":"0.1","entryAssembly":"Hello.dll","side":"server"}""");
        Assert.Equal(("hello", "Hello Kiln", "0.1.0", "Hello.dll"), (m.Id, m.Name, m.Version, m.EntryAssembly));
        Assert.Equal(ManifestSide.Server, m.Side);
        Assert.True(m.ApiRange.Satisfies(SemVersion.Parse(Kiln.Mods.RuntimeApiVersion)), "a 0.1 mod loads on API 0.2");
        Assert.Empty(m.Dependencies);
        Assert.Empty(m.Warnings);
    }

    [Fact]
    public void Reads_every_v2_field()
    {
        var m = Manifest.Parse("""
            {
              // comments and trailing commas are fine
              "id": "my-mod", "name": "My Mod", "version": "1.4.0-beta.2", "description": "d", "authors": ["a", "b"],
              "license": "MIT", "url": "https://example.org", "apiVersion": ">=0.2 <1", "side": "both",
              "dependencies": { "lib": "^1.2", "kiln": ">=0.1", "extra": { "version": "~2.0", "optional": true } },
              "loadBefore": ["late"], "loadAfter": ["early"], "incompatible": { "rival": "<3" },
              "features": ["tick", "log.mirror"], "entryAssembly": "MyMod.dll", "entryType": "My.ModClass",
              "exports": ["MyMod.Api.dll"], "advanced": true, "tests": { "autoRun": true, "timeoutSeconds": 5 },
            }
            """);
        Assert.Equal(ManifestSide.Both, m.Side);
        Assert.Equal(["a", "b"], m.Authors);
        Assert.Equal(3, m.Dependencies.Count);
        Assert.True(m.Dependencies.Single(d => d.Id == "extra").Optional);
        Assert.Equal("^1.2", m.Dependencies[0].RangeText);
        Assert.Equal(["late"], m.LoadBefore);
        Assert.Equal(["early"], m.LoadAfter);
        Assert.True(m.Incompatible.Single().Range.Satisfies(SemVersion.Parse("2.9.0")));
        Assert.Equal(["MyMod.Api.dll"], m.Exports);
        Assert.True(m.Advanced);
        Assert.Equal(new Kiln.Host.ManifestTests(true, 5, null), m.Tests);
        Assert.False(m.ApiRange.Satisfies(SemVersion.Parse("1.0.0")));
    }

    [Fact]
    public void Accepts_the_array_dependency_form_and_warns_on_unknown_keys()
    {
        var m = Manifest.Parse("""
            {"id":"x","version":"1.0.0","apiVersion":"0.2","entryAssembly":"X.dll","dependecies":{},
             "dependencies":[{"id":"a","version":"^1"},{"id":"b","optional":true}],"incompatible":["c"]}
            """);
        Assert.Equal(["a", "b"], m.Dependencies.Select(d => d.Id));
        Assert.Equal("*", m.Dependencies[1].RangeText);
        Assert.True(m.Incompatible[0].Range.IsAny);
        Assert.Contains(m.Warnings, w => w.Contains("dependecies"));
    }

    [Theory]
    [InlineData("server", null, "none")]
    [InlineData("client", null, "mod")]
    [InlineData("both", null, "mod")]
    [InlineData("server", "kiln", "kiln")]
    [InlineData("server", "mod", "mod")]
    [InlineData("both", "none", "none")]
    public void Clients_defaults_from_side_and_can_be_set(string side, string? clients, string expected)
    {
        var extra = clients is null ? "" : $$""","clients":"{{clients}}" """;
        var m = Manifest.Parse($$"""{"id":"c","version":"1.0.0","apiVersion":"0.2","entryAssembly":"C.dll","side":"{{side}}"{{extra}}}""");
        Assert.Equal(expected, Manifest.ClientsName(m.Clients));
        Assert.Empty(m.Warnings);
    }

    // TM2 (owner, review of J1b): "views": "advanced" says a mod reads only advanced views, so the start need not prepare the
    // registry's values for it; the default is "prepare" (what a mod whose code uses RegistryViews gets since J1b)
    [Theory]
    [InlineData(null, nameof(ManifestViews.Prepare))]
    [InlineData("prepare", nameof(ManifestViews.Prepare))]
    [InlineData("advanced", nameof(ManifestViews.Advanced))]
    public void Views_defaults_to_prepare_and_can_say_advanced(string? views, string expected)  // ManifestViews is internal
    {
        var extra = views is null ? "" : $$""","views":"{{views}}" """;
        var m = Manifest.Parse($$"""{"id":"v","version":"1.0.0","apiVersion":"0.2","entryAssembly":"V.dll","side":"server"{{extra}}}""");
        Assert.Equal(expected, m.Views.ToString());
        Assert.Empty(m.Warnings);
    }

    [Theory]
    [InlineData("\"stable\"")]
    [InlineData("true")]
    public void Views_takes_only_prepare_or_advanced(string value)
    {
        var e = Assert.Throws<InvalidDataException>(() =>
            Manifest.Parse($$"""{"id":"v","version":"1.0.0","apiVersion":"0.2","entryAssembly":"V.dll","views":{{value}}}"""));
        Assert.Contains("views", e.Message);
    }

    [Fact]
    public void A_mod_without_entryAssembly_is_a_mod_of_data_only()
    {
        var m = Manifest.Parse("""{"id":"pack-only","version":"1.0.0","apiVersion":"0.2","side":"both","clients":"kiln"}""");
        Assert.Equal("", m.EntryAssembly);
        Assert.False(m.HasCode);
        Assert.Equal(ManifestClients.Kiln, m.Clients);
        Assert.Empty(m.Warnings);
        Assert.True(Manifest.Parse("""{"id":"c","version":"1.0.0","apiVersion":"0.2","entryAssembly":"C.dll"}""").HasCode);
        // an explicit null is the same as no key
        Assert.False(Manifest.Parse("""{"id":"n","version":"1.0.0","apiVersion":"0.2","entryAssembly":null}""").HasCode);
    }

    [Fact]
    public void A_v1_manifest_needs_nothing_on_clients()
    {
        var m = Manifest.Parse("""{"id":"hello","version":"0.1.0","apiVersion":"0.1","entryAssembly":"Hello.dll"}""");
        Assert.Equal(ManifestClients.None, m.Clients);
        Assert.Equal("none", Manifest.ClientsName(m.Clients));
    }

    // The tree above the test binary, or (with --artifacts-path outside the tree) the tree this source file is in.
    private static string Repo([System.Runtime.CompilerServices.CallerFilePath] string self = "")
    {
        for (var dir = AppContext.BaseDirectory; dir is not null; dir = Path.GetDirectoryName(dir))
            if (Directory.Exists(Path.Combine(dir, "managed", "Kiln.Host"))) return dir;
        return Path.GetFullPath(Path.Combine(Path.GetDirectoryName(self)!, "..", "..", ".."));
    }

    [Fact]
    public void Every_manifest_in_the_repository_still_parses()
    {
        var repo = Repo();
        var files = Directory.EnumerateFiles(Path.Combine(repo, "mods"), Manifest.FileName, SearchOption.AllDirectories)
            .Where(f => !f.Contains("sample-bad-manifest") && !f.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}") &&
                        !f.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}"))
            .ToList();
        Assert.True(files.Count >= 10, $"{files.Count} manifests");
        foreach (var f in files)
        {
            var m = Manifest.Parse(File.ReadAllText(f));
            Assert.True(m.Warnings.Count == 0, $"{f}: {string.Join("; ", m.Warnings)}");
        }
    }

    /// <summary>Half a surrogate pair in a <c>"joinEffects"</c> description or its language tag (kiln lint refuses such a file as
    /// JSON, KL001, so this is not a shared fixture; manifest.rs join_effects_with_half_a_surrogate_pair_drop_the_description is the
    /// Rust side): the decoder throws on it, the manifest still loads, the description is not read and the declaration stays.</summary>
    [Theory]
    [InlineData("""{"changes":["characters"],"description":"Wards \uD800 everyone."}""")]
    [InlineData("""{"changes":["characters"],"description":{"en":"Wards.","\uD800":"x"}}""")]
    public void Join_effects_with_half_a_surrogate_pair(string joinEffects)
    {
        var m = Manifest.Parse($$"""{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","joinEffects":{{joinEffects}}}""");
        Assert.NotNull(m.JoinEffects);
        Assert.Equal(["characters"], m.JoinEffects!.Changes);
        Assert.Empty(m.JoinEffects.Description);
        Assert.Equal([Manifest.JoinDescriptionWarning], m.Warnings);
    }

    private static string WithChangelog(string changelog) =>
        $$"""{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","changelog":{{changelog}}}""";

    /// <summary>Half a surrogate pair in a <c>"changelog"</c> note, version or date (kiln lint refuses such a file as JSON, KL001, so
    /// this is not a shared fixture; manifest.rs changelog_with_half_a_surrogate_pair_drops_that_entry is the Rust side): the decoder
    /// throws on it, the manifest still loads, that entry is not read with its warning, and the other entries are.</summary>
    [Theory]
    [InlineData("""{"version":"1.1.0","notes":["Wards \uD800 everyone."]}""", "'notes' must be a list of 1 to 30 texts of 1 to 500 characters with no control or text-direction characters")]
    [InlineData("""{"version":"1.1.0\uD800","notes":["Fine."]}""", "'version' must be a semantic version such as 1.2.0")]
    [InlineData("""{"version":"1.1.0","date":"2026-12-0\uD800","notes":["Fine."]}""", "'date' must be a day such as 2026-12-07")]
    public void Changelog_with_half_a_surrogate_pair_drops_that_entry(string bad, string why)
    {
        var m = Manifest.Parse(WithChangelog($$"""[{{bad}},{"version":"1.2.0","notes":["Kept."]}]"""));
        var kept = Assert.Single(m.Changelog);
        Assert.Equal("1.2.0", kept.Version);
        Assert.Null(kept.Date);
        Assert.Equal(["Kept."], kept.Notes);
        Assert.Equal([Manifest.ChangelogEntryWarning(1, why)], m.Warnings);
    }

    /// <summary>The limits apply from the newest entry down: the first entry that would pass 64 entries or 32768 characters of notes
    /// is dropped with every older one, with one warning. 30 notes of 500 characters are 15000 characters, so two such entries fit
    /// and a third does not; a short entry older than the one that broke the limit is dropped too.</summary>
    [Fact]
    public void Changelog_cuts_to_the_total_of_characters_from_the_newest_down()
    {
        var long500 = new string('x', 500);
        string Entry(string version, int notes) => $$"""{"version":"{{version}}","notes":[{{string.Join(",", Enumerable.Repeat($"\"{long500}\"", notes))}}]}""";
        // written oldest first; 1.0.0 would take the total to 33000 and breaks the limit, 0.9.0 alone would fit but is older
        var m = Manifest.Parse(WithChangelog($"[{Entry("0.9.0", 1)},{Entry("1.0.0", 6)},{Entry("1.1.0", 30)},{Entry("1.2.0", 30)}]"));
        Assert.Equal(["1.2.0", "1.1.0"], m.Changelog.Select(e => e.Version));
        Assert.Equal([Manifest.ChangelogLimitWarning], m.Warnings);
        // two full entries are 30000 characters, within the limit: nothing is cut and nothing is said
        var edge = Manifest.Parse(WithChangelog($"[{Entry("1.2.0", 30)},{Entry("1.1.0", 30)}]"));
        Assert.Equal(["1.2.0", "1.1.0"], edge.Changelog.Select(e => e.Version));
        Assert.Empty(edge.Warnings);
    }

    /// <summary>A <c>"changelog"</c> is never a reason to refuse a mod: whatever it holds, the manifest parses and says why in its warnings.</summary>
    [Theory]
    [InlineData("\"x\"")]
    [InlineData("7")]
    [InlineData("{}")]
    [InlineData("[1,[],null,\"v\",{}]")]
    [InlineData("[{\"version\":\"9.9.9\",\"notes\":[\"a\"]}]")]
    public void Changelog_never_refuses_a_mod(string changelog)
    {
        var m = Manifest.Parse(WithChangelog(changelog));
        Assert.Empty(m.Changelog);
        Assert.NotEmpty(m.Warnings);
        Assert.All(m.Warnings, w => Assert.StartsWith("\"changelog\"", w));
    }

    /// <summary>The key is known: no "unknown key" warning.</summary>
    [Fact]
    public void Changelog_is_a_known_key()
    {
        var m = Manifest.Parse(WithChangelog("""[{"version":"1.2.0","date":"2026-12-07","notes":["a"]}]"""));
        Assert.Empty(m.Warnings);
        Assert.Equal("2026-12-07", Assert.Single(m.Changelog).Date);
    }

    [Theory]
    [InlineData("""{"id":"Bad Id","version":"1","apiVersion":"0.1","entryAssembly":"a.dll"}""", "id")]
    [InlineData("""{"id":"kiln","version":"1","apiVersion":"0.1","entryAssembly":"a.dll"}""", "reserved")]
    [InlineData("""{"id":"native.tools","version":"1","apiVersion":"0.1","entryAssembly":"a.dll"}""", "\"native.\"")]
    [InlineData("""{"id":"native.0123456789abcdef0123456789abcdef","version":"1","apiVersion":"0.1"}""", "reserved")]
    [InlineData("""{"id":"ok","version":"one","apiVersion":"0.1","entryAssembly":"a.dll"}""", "version")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"^^1","entryAssembly":"a.dll"}""", "apiVersion")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"../a.dll"}""", "entryAssembly")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","side":"toaster"}""", "side")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","clients":"all"}""", "clients")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","clients":true}""", "clients")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","dependencies":{"x":"^^1"}}""", "dependency 'x'")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","dependencies":{"ok":"*"}}""", "itself")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","loadAfter":["a"],"loadBefore":["a"]}""", "both")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":"a.dll","exports":["sub/x.dll"]}""", "exports")]
    [InlineData("""{"id":"ok","version":"1","apiVersion":"0.1","entryAssembly":""}""", "entryAssembly")]
    [InlineData("""[1, 2]""", "one JSON object")]
    [InlineData("""{"id":""", "not valid JSON")]
    public void Rejects(string json, string field)
    {
        var e = Assert.Throws<InvalidDataException>(() => Manifest.Parse(json));
        Assert.Contains(field, e.Message);
    }
}
