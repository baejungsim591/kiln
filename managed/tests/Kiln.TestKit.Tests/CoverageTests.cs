// SPDX-License-Identifier: MIT
using System.Reflection;
using System.Text.RegularExpressions;
using Xunit;

namespace Kiln.TestKit.Tests;

public sealed class CoverageTests
{
    [Fact]
    public void TheEmbeddedServiceNamesAreTheHeaders()
    {
        var repo = typeof(CoverageTests).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>().Single(a => a.Key == "KilnRepository").Value!;
        var headers = Path.Combine(repo, "native");
        Assert.True(Directory.Exists(headers), headers);
        var define = new Regex(@"^#define\s+KILN_\w+_SERVICE\s+""(kiln\.[^""]+)""", RegexOptions.Multiline);
        var all = Directory.GetFiles(headers, "*.h", SearchOption.AllDirectories).SelectMany(f => define.Matches(File.ReadAllText(f)).Select(m => m.Groups[1].Value))
            .Distinct().Order(StringComparer.Ordinal).ToList();
        // Kiln-internal tables ("kiln.internal.*") are build-stamped and never reachable by mods: the kit must not know
        // them. At least one is seen and skipped, so this filter cannot silently hide a renamed public table. The tables
        // between Kiln's own DLLs that the SDK leaves out (kiln.launch, kiln.eml.*, kiln.ui.native_image: Kiln.Sdk.csproj)
        // are internal too.
        Assert.Contains(all, n => n.StartsWith("kiln.internal.", StringComparison.Ordinal));
        static bool Internal(string n) => n.StartsWith("kiln.internal.", StringComparison.Ordinal) ||
            n.StartsWith("kiln.eml.", StringComparison.Ordinal) || n == "kiln.launch" || n == "kiln.ui.native_image";
        var names = all.Where(n => !Internal(n)).ToList();
        Assert.Equal(names, ServiceNames.All.Order(StringComparer.Ordinal));
    }

    [Fact]
    public void EveryServiceHasARowAndTheCoreAreasAreThere()
    {
        var rows = Coverage.All;
        foreach (var s in ServiceNames.All) Assert.Contains(rows, r => r.Capabilities.Contains(s));
        foreach (var area in new[] { "Events", "Scheduler and await", "Config (global)", "Commands (console)", "Inter-mod messages", "Locale files",
                     "Lifecycle", "Mod loading and reload", "Fault policy", "Tests.RunAsync" })
            Assert.Single(rows, r => r.Area == area);
        Assert.Equal(CoverageKind.RecordingFake, rows.Single(r => r.Capabilities.Contains("kiln.abilities")).Kind);  // its natives (dev.29)
        Assert.Equal(CoverageKind.Unavailable, rows.Single(r => r.Area == "kiln.audio").Kind);
        Assert.Equal(CoverageKind.RecordingFake, rows.Single(r => r.Capabilities.Contains("kiln.ui.slots")).Kind);
        Assert.Equal(CoverageKind.RecordingFake, rows.Single(r => r.Area == "Combat").Kind);
        Assert.Equal(CoverageKind.Unavailable, rows.Single(r => r.Area == "Tests.RunAsync").Kind);
        Assert.All(rows, r => Assert.False(string.IsNullOrWhiteSpace(r.Note)));
    }

    [Fact]
    public void TestsRunAsyncIsUnavailableOffline()
    {
        using var kiln = new KilnHarness();
        var e = Assert.ThrowsAny<Exception>(() => kiln.Run(() => Kiln.Testing.Tests.RunAsync("tk-base")).GetAwaiter().GetResult());
        Assert.Equal("Kiln.Host is not running", e.Message);
    }
}
