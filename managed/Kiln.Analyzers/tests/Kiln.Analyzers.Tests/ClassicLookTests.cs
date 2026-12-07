// SPDX-License-Identifier: MIT
using System.Reflection;
using Xunit;
using static Kiln.Analyzers.Tests.Harness;

namespace Kiln.Analyzers.Tests;

/// <summary>KILN150: a Ui.Window or Ui.Screen of a mod built for mod API 0.2.35 or later (the game look) that says nothing about
/// ClassicLook. Auto Loot 0.2.31 and More Flame Altars 0.5.8 were rebuilt on the 0.2.48 SDK (0.2.0-dev.32.24), their windows (sized from the font
/// size) switched to the game look and came out about twice as large. A warning, never an error.</summary>
public sealed class ClassicLookTests
{
    private static readonly ClassicLookAnalyzer Built49 = new("0.2.49");

    // ClassicLook is KILNX033 (experimental): the mod opts in, as the docs say
    private static string Mod(string body) => $$"""
        #pragma warning disable KILNX033
        public sealed class M : Mod
        {
            public override void OnLoad()
            {
                {{body}}
            }
        }
        """;

    [Theory]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Width = 300 });", "Ui.Window")]
    [InlineData("Ui.Window(\"Panel\", ui => { });", "Ui.Window")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, null);", "Ui.Window")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions());", "Ui.Window")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, options: new UiWindowOptions { AutoResize = true, Style = UiStyle.Game });", "Ui.Window")]
    [InlineData("Ui.Screen(\"Panel\", ui => { }, new UiScreenOptions { Width = 600 });", "Ui.Screen")]
    [InlineData("Ui.Screen(\"Panel\", ui => { });", "Ui.Screen")]
    public async Task A_window_or_screen_that_does_not_say_ClassicLook_is_warned_at_0_2_49(string body, string call)
    {
        var d = await Run(Built49, Mod(body));
        var one = Assert.Single(d);
        Assert.Equal("KILN150", one.Id);
        Assert.Equal(Microsoft.CodeAnalysis.DiagnosticSeverity.Warning, one.Severity);
        Assert.Equal(call, one.At());
        Assert.Contains("0.2.49", one.GetMessage());
        Assert.Contains("ClassicLook = true", one.GetMessage());
        Assert.Contains("ui.Scale", one.GetMessage());
        Assert.EndsWith("analyzers.md#kiln150", one.Descriptor.HelpLinkUri);
    }

    [Theory]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Width = 300, ClassicLook = true });")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { ClassicLook = false });")]  // said on purpose: the game look
    [InlineData("Ui.Screen(\"Panel\", ui => { }, new UiScreenOptions { ClassicLook = true, Width = 600 });")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Style = UiStyle.Kiln });")]  // ClassicLook is ignored there
    [InlineData("Ui.Screen(\"Panel\", ui => { }, new UiScreenOptions { Style = UiStyle.Kiln, Width = 600 });")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Theme = null });")]  // a Theme says the look was chosen
    public async Task A_window_that_chose_its_look_is_not(string body) => Assert.Empty(await Run(Built49, Mod(body)));

    [Fact]
    public async Task Options_that_are_not_written_in_the_call_are_left_alone()
    {
        var d = await Run(Built49, Mod("""
            var o = new UiWindowOptions { Width = 300 };
            Ui.Window("Panel", ui => { }, o);
            Ui.Window("Panel", ui => { }, Make());
            Ui.Window("Panel", ui => { }, o with { Width = 400 });
            UiWindowOptions Make() => new();
            """));
        Assert.Empty(d);
    }

    [Theory]  // the syntax shapes: named arguments in any order, target-typed new, default, a cast null, using static
    [InlineData("Ui.Window(draw: ui => { }, options: new() { Width = 300 }, title: \"Panel\");")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new() { Width = 300 });")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, default);")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, (UiWindowOptions?)null);")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Style = (UiStyle)1 });")]  // UiStyle.Game as a number
    public async Task The_shapes_of_a_call_that_does_not_say_it_are_warned(string body) => Ids(await Run(Built49, Mod(body)), "KILN150");

    [Theory]
    [InlineData("Ui.Window(options: new() { ClassicLook = true }, title: \"Panel\", draw: ui => { });")]
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Width = 300 } with { ClassicLook = true });")]  // a with: not looked into
    [InlineData("var s = UiStyle.Game; Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Style = s });")]  // a Style from a variable
    [InlineData("Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Style = (UiStyle)0 });")]  // UiStyle.Kiln as a number
    [InlineData("Ui.Window(\"Panel\", ui => { }, true ? new UiWindowOptions() : null);")]  // a conditional: not looked into
    public async Task The_shapes_of_a_call_that_says_it_or_is_not_read_are_not(string body) => Assert.Empty(await Run(Built49, Mod(body)));

    [Fact]
    public async Task A_mod_built_before_0_2_35_is_not_warned_and_0_2_35_is()
    {
        const string body = "Ui.Window(\"Panel\", ui => { }, new UiWindowOptions { Width = 300 });";
        Assert.Empty(await Run(new ClassicLookAnalyzer("0.2.34"), Mod(body)));
        Assert.Empty(await Run(new ClassicLookAnalyzer("0.1.99"), Mod(body)));
        Ids(await Run(new ClassicLookAnalyzer("0.2.35"), Mod(body)), "KILN150");
        Ids(await Run(new ClassicLookAnalyzer("0.3.0"), Mod(body)), "KILN150");
        Assert.Empty(await Run(new ClassicLookAnalyzer((string?)null), Mod(body)));  // the API the mod is built for is not known: nothing is said
    }

    [Fact]
    public async Task It_is_a_warning_the_usual_pragma_silences()
    {
        var d = await Run(Built49, "#pragma warning disable KILN150\n" + Mod("Ui.Window(\"Panel\", ui => { });"));
        Assert.Empty(d);
    }

    [Fact]
    public async Task A_window_in_a_dedicated_helper_is_found_where_it_is_created()
    {
        var d = await Run(Built49, """
            public sealed class M : Mod
            {
                private UiWindow? _w;
                public override void OnLoad() => _w = Ui.Window("Panel", Draw, new UiWindowOptions { Width = 320, Height = 180 });
                private static void Draw(UiDraw ui) => ui.Text("hello");
            }
            """);
        Ids(d, "KILN150");
        Assert.Equal(3, d[0].Location.GetLineSpan().StartLinePosition.Line);
    }

    // ---- what the mod is built for: the Kiln.Api it compiles against (kilnBuild.api), else the floor of its apiVersion

    [Theory]
    [InlineData("0.2.49", "0.2.20", "0.2.49")]    // a stamped Kiln.Api wins over a lower apiVersion: Kiln.Host reads kilnBuild.api first
    [InlineData("0.2.49-dev", null, "0.2.49")]    // a pre-release counts as its release
    [InlineData(null, "0.2.49", "0.2.49")]
    [InlineData(null, "0.2", "0.2.0")]
    [InlineData(null, "^0.2.35", "0.2.35")]
    [InlineData(null, ">=0.2.20 <0.3", "0.2.20")]
    [InlineData(null, "~0.2.40", "0.2.40")]
    [InlineData(null, "0.2.x", "0.2.0")]
    [InlineData(null, "0.2.20 || 0.2.40", "0.2.20")]
    [InlineData(null, "0.2.10 - 0.2.40", "0.2.10")]
    [InlineData(null, " >= 0.2.35 ", "0.2.35")]
    [InlineData(null, "[0.2.35,)", null)]         // a Maven interval, or text that is no version: not known, nothing is said
    [InlineData(null, "latest", null)]
    [InlineData(null, "", null)]
    [InlineData(null, null, null)]
    public void The_API_a_mod_is_built_for(string? stamped, string? declared, string? expected) =>
        Assert.Equal(expected, ClassicLookAnalyzer.BuiltFor(stamped, declared)?.ToString());

    private static bool KilnApiIsStamped() => typeof(Mod).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>().Any(a => a.Key == "Kiln.Build");

    [Fact]
    public async Task The_real_Kiln_Api_the_mod_compiles_against_says_0_2_49_whatever_the_declared_range()
    {
        // Kiln.Api's Mods.ApiVersion is a const copied into the mod; with the Kiln.Build stamp (a build from git) that is kilnBuild.api.
        Assert.SkipUnless(KilnApiIsStamped(), "Kiln.Api was built without git: no Kiln.Build stamp");
        var d = await Run(new ClassicLookAnalyzer(), Mod("Ui.Window(\"Panel\", ui => { });"), Props(("KilnApiVersion", "0.2.20")));
        Ids(d, "KILN150");
        Assert.Contains(typeof(Mods).GetField("ApiVersion")!.GetRawConstantValue()!.ToString()!, d[0].GetMessage());
    }

    [Fact]
    public async Task Without_a_stamp_the_declared_apiVersion_decides()
    {
        var src = Mod("Ui.Window(\"Panel\", ui => { });");
        var unstamped = new ClassicLookAnalyzer((string?)null);  // a Kiln.Api built without git: no kilnBuild.api
        Assert.Empty(await Run(unstamped, src, Props(("KilnApiVersion", "0.2.20"))));
        Ids(await Run(unstamped, src, Props(("KilnApiVersion", "0.2.49"))), "KILN150");
        // the project's own kiln.mod.json wins over the property, as it does in the SDK's manifest task
        Ids(await Run(unstamped, src, Props(("KilnApiVersion", "0.2.20")), manifest: """{ "id": "m", "apiVersion": "^0.2.40" }"""), "KILN150");
        Assert.Empty(await Run(unstamped, src, Props(("KilnApiVersion", "0.2.49")), manifest: """{ "id": "m", "apiVersion": "0.2.10" }"""));
        Assert.Empty(await Run(unstamped, src));  // no SDK build at all: nothing is known
        // a stamped Kiln.Api decides whatever the declared range says
        Ids(await Run(new ClassicLookAnalyzer("0.2.49"), src, Props(("KilnApiVersion", "0.2.20"))), "KILN150");
    }
}
